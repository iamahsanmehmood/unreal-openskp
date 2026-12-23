// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include <string_view>

#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EditorReimportHandler.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "IAssetTools.h"
#include "InterchangeAssetImportData.h"
#include "InterchangeAssetUserData.h"
#include "InterchangeManager.h"
#include "InterchangeMaterialInstanceNode.h"
#include "InterchangeMeshNode.h"
#include "InterchangeResultsContainer.h"
#include "InterchangeSceneNode.h"
#include "InterchangeSourceData.h"
#include "InterchangeTexture2DNode.h"
#include "InterchangeTextureNode.h"
#include "Interfaces/IPluginManager.h"
#include "Interfaces/Interface_AssetUserData.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"
#include "Nodes/InterchangeBaseNode.h"
#include "Nodes/InterchangeBaseNodeContainer.h"
#include "Nodes/InterchangeUserDefinedAttribute.h"
#include "OpenSKPCore/ImportPlan.h"
#include "OpenSKPTranslator.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshResources.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	FString ReimportTestUtf8ToFString(std::string_view Str)
	{
		const FUTF8ToTCHAR Conv(Str.data(), static_cast<int32>(Str.size()));
		return FString(Conv.Length(), Conv.Get());
	}

	FString FindReimportTestRepoFile(const FString& RelativeFromRepoRoot)
	{
		if (const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("OpenSKP")))
		{
			const FString Candidate = FPaths::ConvertRelativePathToFull(
				FPaths::Combine(Plugin->GetBaseDir(), TEXT(".."), RelativeFromRepoRoot));
			if (FPaths::FileExists(Candidate))
			{
				return Candidate;
			}
		}
		return FString();
	}

	bool LoadReimportExpectedJson(
		FAutomationTestBase& Test,
		const FString& JsonFilePath,
		TSharedPtr<FJsonObject>& OutRoot)
	{
		FString JsonText;
		if (!FFileHelper::LoadFileToString(JsonText, *JsonFilePath))
		{
			Test.AddError(FString::Printf(TEXT("Failed to read expected JSON '%s'"), *JsonFilePath));
			return false;
		}
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		if (!FJsonSerializer::Deserialize(Reader, OutRoot) || !OutRoot.IsValid())
		{
			Test.AddError(FString::Printf(TEXT("Failed to parse expected JSON '%s'"), *JsonFilePath));
			return false;
		}
		return true;
	}

	void ClearReimportDirtyPackages(const FString& BaseContentPath)
	{
		FAssetRegistryModule& AssetRegistryModule =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		TArray<FAssetData> CreatedAssets;
		AssetRegistryModule.Get().GetAssetsByPath(FName(*BaseContentPath), CreatedAssets, /*bRecursive=*/true);
		for (const FAssetData& AssetData : CreatedAssets)
		{
			if (UObject* Obj = AssetData.GetAsset())
			{
				if (UPackage* Pkg = Obj->GetOutermost())
				{
					Pkg->SetDirtyFlag(false);
				}
			}
		}
	}

	struct FImportedAssetSnapshot
	{
		TMap<FString, UStaticMesh*> MeshesByName;
		TMap<FString, UMaterialInstanceConstant*> MaterialsByName;
		TMap<FString, UTexture2D*> TexturesByName;
		TMap<FString, UObject*> MeshMaterialTextureObjectsByPath;
		TArray<FString> SortedAssetObjectPaths;
		int32 OtherAssetCount = 0;
	};

	FImportedAssetSnapshot CollectImportedAssetsSnapshot(
		FAutomationTestBase& Test,
		const FString& BaseContentPath,
		const FString& ModelFolder,
		const FString& ContextLabel)
	{
		FImportedAssetSnapshot Snap;
		FAssetRegistryModule& AssetRegistryModule =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		TArray<FAssetData> CreatedAssets;
		AssetRegistryModule.Get().GetAssetsByPath(FName(*BaseContentPath), CreatedAssets, /*bRecursive=*/true);

		const FString ExpectedMeshFolder = BaseContentPath + TEXT("/") + ModelFolder + TEXT("/StaticMeshes");
		const FString ExpectedMaterialFolder = BaseContentPath + TEXT("/") + ModelFolder + TEXT("/Materials");
		const FString ExpectedTextureFolder = BaseContentPath + TEXT("/") + ModelFolder + TEXT("/Textures");

		for (const FAssetData& AssetData : CreatedAssets)
		{
			UObject* Obj = AssetData.GetAsset();
			if (!Obj)
			{
				continue;
			}

			const FString PackagePath = AssetData.PackagePath.ToString();
			const FString ObjectPath = Obj->GetPathName();

			if (UStaticMesh* Mesh = Cast<UStaticMesh>(Obj))
			{
				Test.TestEqual(
					FString::Printf(TEXT("%s: StaticMesh '%s' folder path"), *ContextLabel, *Mesh->GetName()),
					PackagePath,
					ExpectedMeshFolder);
				Snap.MeshesByName.Add(Mesh->GetName(), Mesh);
				Snap.MeshMaterialTextureObjectsByPath.Add(ObjectPath, Mesh);
				Snap.SortedAssetObjectPaths.Add(ObjectPath);
			}
			else if (UMaterialInstanceConstant* MIC = Cast<UMaterialInstanceConstant>(Obj))
			{
				Test.TestEqual(
					FString::Printf(TEXT("%s: MaterialInstance '%s' folder path"), *ContextLabel, *MIC->GetName()),
					PackagePath,
					ExpectedMaterialFolder);
				Snap.MaterialsByName.Add(MIC->GetName(), MIC);
				Snap.MeshMaterialTextureObjectsByPath.Add(ObjectPath, MIC);
				Snap.SortedAssetObjectPaths.Add(ObjectPath);
			}
			else if (UTexture2D* Tex = Cast<UTexture2D>(Obj))
			{
				Test.TestEqual(
					FString::Printf(TEXT("%s: Texture2D '%s' folder path"), *ContextLabel, *Tex->GetName()),
					PackagePath,
					ExpectedTextureFolder);
				Snap.TexturesByName.Add(Tex->GetName(), Tex);
				Snap.MeshMaterialTextureObjectsByPath.Add(ObjectPath, Tex);
				Snap.SortedAssetObjectPaths.Add(ObjectPath);
			}
			else
			{
				++Snap.OtherAssetCount;
			}
		}

		Snap.SortedAssetObjectPaths.Sort();
		return Snap;
	}

	void CollectExpectedPlannedSceneUids(const openskp_unreal::PlannedNode& Node, TSet<FString>& OutSceneUids)
	{
		OutSceneUids.Add(FString::Printf(TEXT("\\Scene\\%s"), *ReimportTestUtf8ToFString(Node.uid)));
		for (const openskp_unreal::PlannedNode& Child : Node.children)
		{
			CollectExpectedPlannedSceneUids(Child, OutSceneUids);
		}
	}

	bool ReadSketchUpNameMetadata(UObject* Asset, FString& OutValue)
	{
		if (!Asset)
		{
			return false;
		}
		if (IInterface_AssetUserData* UserDataIfc = Cast<IInterface_AssetUserData>(Asset))
		{
			if (const UInterchangeAssetUserData* UserData = UserDataIfc->GetAssetUserData<UInterchangeAssetUserData>())
			{
				if (const FString* Found = UserData->MetaData.Find(UOpenSKPTranslator::SketchUpNameAttributeKey))
				{
					OutValue = *Found;
					return true;
				}
			}
		}
		if (const UInterchangeAssetImportData* ImportData = UInterchangeAssetImportData::GetFromObject(Asset))
		{
			if (const UInterchangeBaseNode* StoredNode = ImportData->GetStoredNode(ImportData->NodeUniqueID))
			{
				FString PayloadKey;
				if (UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
					StoredNode,
					UOpenSKPTranslator::SketchUpNameAttributeKey,
					OutValue,
					PayloadKey))
				{
					return true;
				}
			}
		}
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPReimportTranslatorUidsDeterministicTest,
	"OpenSKP.Reimport.TranslatorNodeUidsDeterministic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPReimportTranslatorUidsDeterministicTest::RunTest(const FString& Parameters)
{
	// SPEC section 10: translator node IDs must be built from section-8 asset names (never memory
	// addresses or counters that depend on timing) and must be identical on every import run.
	const TArray<FString> ModelStems = {
		TEXT("garden_studio"),
		TEXT("unpainted"),
		TEXT("nested_levels"),
	};

	for (const FString& Stem : ModelStems)
	{
		const FString SkpPath = FindReimportTestRepoFile(FString::Printf(TEXT("tests/models/%s.skp"), *Stem));
		TestFalse(FString::Printf(TEXT("Located tests/models/%s.skp"), *Stem), SkpPath.IsEmpty());
		if (SkpPath.IsEmpty())
		{
			return false;
		}

		const FTCHARToUTF8 Utf8Path(*SkpPath);
		const openskp_unreal::LoadedImportPlan LoadedPlan = openskp_unreal::LoadedImportPlan::FromFile(
			std::string_view(Utf8Path.Get(), static_cast<std::size_t>(Utf8Path.Length())));
		TestTrue(FString::Printf(TEXT("[%s] LoadedImportPlan::FromFile ok"), *Stem), LoadedPlan.ok());
		if (!LoadedPlan.ok() || LoadedPlan.plan() == nullptr)
		{
			return false;
		}
		const openskp_unreal::ImportPlan& Plan = *LoadedPlan.plan();

		auto TranslateIntoFreshContainer = [&](TStrongObjectPtr<UInterchangeBaseNodeContainer>& OutContainer) -> bool
		{
			TStrongObjectPtr<UInterchangeSourceData> SourceData(UInterchangeManager::CreateSourceData(SkpPath));
			TStrongObjectPtr<UOpenSKPTranslator> Translator(NewObject<UOpenSKPTranslator>(GetTransientPackage()));
			TStrongObjectPtr<UInterchangeResultsContainer> Results(
				NewObject<UInterchangeResultsContainer>(GetTransientPackage()));
			OutContainer.Reset(NewObject<UInterchangeBaseNodeContainer>(GetTransientPackage()));

			Translator->SetResultsContainer(Results.Get());
			Translator->SourceData = SourceData.Get();
			const bool bOk = Translator->Translate(*OutContainer);
			Translator->ReleaseSource();
			return bOk;
		};

		TStrongObjectPtr<UInterchangeBaseNodeContainer> ContainerA;
		TStrongObjectPtr<UInterchangeBaseNodeContainer> ContainerB;
		TestTrue(FString::Printf(TEXT("[%s] First Translate succeeded"), *Stem), TranslateIntoFreshContainer(ContainerA));
		TestTrue(FString::Printf(TEXT("[%s] Second Translate succeeded"), *Stem), TranslateIntoFreshContainer(ContainerB));
		if (!ContainerA.IsValid() || !ContainerB.IsValid())
		{
			return false;
		}

		// Verify every asset node UID is derived strictly from its section-8 asset name:
		for (const openskp_unreal::PlannedTexture& TexPlan : Plan.textures)
		{
			const FString AssetName = ReimportTestUtf8ToFString(TexPlan.asset_name);
			const FString ExpectedUid = UInterchangeTextureNode::MakeNodeUid(AssetName);
			const UInterchangeTexture2DNode* TexA = Cast<UInterchangeTexture2DNode>(ContainerA->GetNode(ExpectedUid));
			const UInterchangeTexture2DNode* TexB = Cast<UInterchangeTexture2DNode>(ContainerB->GetNode(ExpectedUid));
			TestNotNull(FString::Printf(TEXT("[%s] Run A texture node '%s'"), *Stem, *ExpectedUid), TexA);
			TestNotNull(FString::Printf(TEXT("[%s] Run B texture node '%s'"), *Stem, *ExpectedUid), TexB);
		}

		for (const openskp_unreal::PlannedMaterial& MatPlan : Plan.materials)
		{
			const FString AssetName = ReimportTestUtf8ToFString(MatPlan.asset_name);
			const FString ExpectedUid = UInterchangeMaterialInstanceNode::MakeNodeUid(AssetName, FStringView());
			const UInterchangeMaterialInstanceNode* MatA =
				Cast<UInterchangeMaterialInstanceNode>(ContainerA->GetNode(ExpectedUid));
			const UInterchangeMaterialInstanceNode* MatB =
				Cast<UInterchangeMaterialInstanceNode>(ContainerB->GetNode(ExpectedUid));
			TestNotNull(FString::Printf(TEXT("[%s] Run A material node '%s'"), *Stem, *ExpectedUid), MatA);
			TestNotNull(FString::Printf(TEXT("[%s] Run B material node '%s'"), *Stem, *ExpectedUid), MatB);
		}

		for (const openskp_unreal::PlannedMesh& MeshPlan : Plan.meshes)
		{
			const FString AssetName = ReimportTestUtf8ToFString(MeshPlan.asset_name);
			const FString ExpectedUid = FString::Printf(TEXT("\\Mesh\\%s"), *AssetName);
			const UInterchangeMeshNode* MeshA = Cast<UInterchangeMeshNode>(ContainerA->GetNode(ExpectedUid));
			const UInterchangeMeshNode* MeshB = Cast<UInterchangeMeshNode>(ContainerB->GetNode(ExpectedUid));
			TestNotNull(FString::Printf(TEXT("[%s] Run A mesh node '%s'"), *Stem, *ExpectedUid), MeshA);
			TestNotNull(FString::Printf(TEXT("[%s] Run B mesh node '%s'"), *Stem, *ExpectedUid), MeshB);
			if (MeshA && MeshB)
			{
				TMap<FString, FString> SlotsA;
				TMap<FString, FString> SlotsB;
				MeshA->GetSlotMaterialDependencies(SlotsA);
				MeshB->GetSlotMaterialDependencies(SlotsB);
				TestEqual(
					FString::Printf(TEXT("[%s] Mesh '%s' slot dependency count matches across runs"), *Stem, *AssetName),
					SlotsA.Num(),
					SlotsB.Num());
				for (const TPair<FString, FString>& SlotPair : SlotsA)
				{
					const FString* OtherMatUid = SlotsB.Find(SlotPair.Key);
					TestNotNull(
						FString::Printf(TEXT("[%s] Mesh '%s' slot '%s' exists in Run B"), *Stem, *AssetName, *SlotPair.Key),
						OtherMatUid);
					if (OtherMatUid)
					{
						TestEqual(
							FString::Printf(TEXT("[%s] Mesh '%s' slot '%s' material UID identical"), *Stem, *AssetName, *SlotPair.Key),
							*OtherMatUid,
							SlotPair.Value);
					}
				}
			}
		}

		TSet<FString> ExpectedSceneUids;
		CollectExpectedPlannedSceneUids(Plan.root_node, ExpectedSceneUids);
		for (const FString& SceneUid : ExpectedSceneUids)
		{
			const UInterchangeSceneNode* SceneA = Cast<UInterchangeSceneNode>(ContainerA->GetNode(SceneUid));
			const UInterchangeSceneNode* SceneB = Cast<UInterchangeSceneNode>(ContainerB->GetNode(SceneUid));
			TestNotNull(FString::Printf(TEXT("[%s] Run A scene node '%s'"), *Stem, *SceneUid), SceneA);
			TestNotNull(FString::Printf(TEXT("[%s] Run B scene node '%s'"), *Stem, *SceneUid), SceneB);
		}

		// Verify total node sets, classes, labels, and parent UIDs match 1-to-1 between Run A and Run B:
		TMap<FString, const UInterchangeBaseNode*> NodesA;
		TMap<FString, const UInterchangeBaseNode*> NodesB;
		ContainerA->IterateNodes([&NodesA](const FString& NodeUid, UInterchangeBaseNode* Node)
		{
			NodesA.Add(NodeUid, Node);
		});
		ContainerB->IterateNodes([&NodesB](const FString& NodeUid, UInterchangeBaseNode* Node)
		{
			NodesB.Add(NodeUid, Node);
		});

		const int32 ExpectedCameraNodes = Plan.cameras.empty()
			? 0
			: (1 + 2 * static_cast<int32>(Plan.cameras.size())); // Scenes node + camera asset & scene node per camera
		const int32 ExpectedTotalNodes =
			static_cast<int32>(Plan.textures.size() + Plan.materials.size() + Plan.meshes.size())
			+ ExpectedSceneUids.Num()
			+ ExpectedCameraNodes;
		TestEqual(FString::Printf(TEXT("[%s] Run A total node count"), *Stem), NodesA.Num(), ExpectedTotalNodes);
		TestEqual(FString::Printf(TEXT("[%s] Run B total node count"), *Stem), NodesB.Num(), ExpectedTotalNodes);

		for (const TPair<FString, const UInterchangeBaseNode*>& PairA : NodesA)
		{
			const UInterchangeBaseNode* NodeA = PairA.Value;
			const UInterchangeBaseNode* const* FoundB = NodesB.Find(PairA.Key);
			TestNotNull(FString::Printf(TEXT("[%s] Node UID '%s' present in Run B"), *Stem, *PairA.Key), FoundB);
			if (NodeA && FoundB && *FoundB)
			{
				const UInterchangeBaseNode* NodeB = *FoundB;
				TestTrue(
					FString::Printf(TEXT("[%s] Node '%s' UClass identical"), *Stem, *PairA.Key),
					NodeA->GetClass() == NodeB->GetClass());
				TestEqual(
					FString::Printf(TEXT("[%s] Node '%s' DisplayLabel identical"), *Stem, *PairA.Key),
					NodeA->GetDisplayLabel(),
					NodeB->GetDisplayLabel());
				TestEqual(
					FString::Printf(TEXT("[%s] Node '%s' ParentUid identical"), *Stem, *PairA.Key),
					NodeA->GetParentUid(),
					NodeB->GetParentUid());
			}
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPReimportGardenStudioTwiceTest,
	"OpenSKP.Reimport.GardenStudioImportTwiceNoDuplicates",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPReimportGardenStudioTwiceTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindReimportTestRepoFile(TEXT("tests/models/garden_studio.skp"));
	const FString JsonPath = FindReimportTestRepoFile(TEXT("tests/expected/garden_studio.json"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/garden_studio.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	TSharedPtr<FJsonObject> ExpectedRoot;
	if (!LoadReimportExpectedJson(*this, JsonPath, ExpectedRoot))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> CountsObj = ExpectedRoot->GetObjectField(TEXT("counts"));
	const int32 ExpectedMeshes = static_cast<int32>(CountsObj->GetIntegerField(TEXT("meshes")));
	const int32 ExpectedMaterials = static_cast<int32>(CountsObj->GetIntegerField(TEXT("materials")));
	const int32 ExpectedTextures = static_cast<int32>(CountsObj->GetIntegerField(TEXT("textures")));
	const int32 ExpectedSections = static_cast<int32>(CountsObj->GetIntegerField(TEXT("mesh_sections")));
	const int32 ExpectedTriangles = static_cast<int32>(CountsObj->GetIntegerField(TEXT("triangles")));
	const int32 ExpectedTotalAssets = ExpectedMeshes + ExpectedMaterials + ExpectedTextures;

	const FString ContentBrowserBasePath = TEXT("/Game/OpenSKPTests/ReimportGardenCB");
	const FString SceneImportBasePath = TEXT("/Game/OpenSKPTests/ReimportGardenScene");

	ON_SCOPE_EXIT
	{
		ClearReimportDirtyPackages(ContentBrowserBasePath);
		ClearReimportDirtyPackages(SceneImportBasePath);
	};

	// -------------------------------------------------------------------------
	// 1. Content Browser import twice into the same destination path (SPEC section 10):
	// -------------------------------------------------------------------------
	FAssetToolsModule& AssetToolsModule =
		FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));

	auto RunContentBrowserImport = [&](const TCHAR* RunLabel)
	{
		TStrongObjectPtr<UAssetImportTask> ImportTask(NewObject<UAssetImportTask>(GetTransientPackage()));
		ImportTask->Filename = SkpPath;
		ImportTask->DestinationPath = ContentBrowserBasePath;
		ImportTask->bAutomated = true;
		ImportTask->bReplaceExisting = true;
		ImportTask->bReplaceExistingSettings = true;
		ImportTask->bSave = false;
		ImportTask->bAsync = false;

		const double StartSec = FPlatformTime::Seconds();
		AssetToolsModule.Get().ImportAssetTasks({ ImportTask.Get() });
		const double ElapsedSec = FPlatformTime::Seconds() - StartSec;
		AddInfo(FString::Printf(
			TEXT("garden_studio.skp %s completed in %.3f s (%d objects reported)"),
			RunLabel,
			ElapsedSec,
			ImportTask->GetObjects().Num()));
	};

	RunContentBrowserImport(TEXT("ContentBrowser Import #1"));
	const FImportedAssetSnapshot FirstCBSnap = CollectImportedAssetsSnapshot(
		*this,
		ContentBrowserBasePath,
		TEXT("garden_studio"),
		TEXT("CB Import #1"));

	TestEqual(TEXT("CB Import #1 StaticMesh count == 13"), FirstCBSnap.MeshesByName.Num(), ExpectedMeshes);
	TestEqual(TEXT("CB Import #1 MaterialInstance count == 18"), FirstCBSnap.MaterialsByName.Num(), ExpectedMaterials);
	TestEqual(TEXT("CB Import #1 Texture2D count == 4"), FirstCBSnap.TexturesByName.Num(), ExpectedTextures);
	TestEqual(TEXT("CB Import #1 other asset count == 0"), FirstCBSnap.OtherAssetCount, 0);
	TestEqual(TEXT("CB Import #1 total asset count == 35"), FirstCBSnap.SortedAssetObjectPaths.Num(), ExpectedTotalAssets);

	// Mutate Cedar_cladding's BaseColorFactor and cedar_cladding's Source/SRGB in memory before Import #2
	// to prove Import #2 genuinely updates existing materials and textures in place rather than skipping them:
	UMaterialInstanceConstant* CedarBeforeSecondImport = FirstCBSnap.MaterialsByName.FindRef(TEXT("Cedar_cladding"));
	UTexture2D* CedarTexBeforeSecondImport = FirstCBSnap.TexturesByName.FindRef(TEXT("cedar_cladding"));
	TestNotNull(TEXT("CB Import #1 created MaterialInstance 'Cedar_cladding'"), CedarBeforeSecondImport);
	TestNotNull(TEXT("CB Import #1 created Texture2D 'cedar_cladding'"), CedarTexBeforeSecondImport);
	if (CedarBeforeSecondImport)
	{
		FLinearColor OriginalColor(0.0f, 0.0f, 0.0f, 0.0f);
		TestTrue(
			TEXT("Cedar_cladding initially has BaseColorFactor"),
			CedarBeforeSecondImport->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")), OriginalColor));
		TestTrue(
			TEXT("Cedar_cladding initial BaseColorFactor is (1, 1, 1, 1)"),
			OriginalColor.Equals(FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), 1e-4f));

		CedarBeforeSecondImport->SetVectorParameterValueEditorOnly(
			FMaterialParameterInfo(TEXT("BaseColorFactor")),
			FLinearColor(0.2f, 0.4f, 0.6f, 1.0f));

		FLinearColor MutatedColor(0.0f, 0.0f, 0.0f, 0.0f);
		CedarBeforeSecondImport->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")), MutatedColor);
		TestTrue(
			TEXT("Cedar_cladding mutated to (0.2, 0.4, 0.6, 1.0) prior to Import #2"),
			MutatedColor.Equals(FLinearColor(0.2f, 0.4f, 0.6f, 1.0f), 1e-4f));
	}
	int64 InitialCedarWidth = 0;
	int64 InitialCedarHeight = 0;
	if (CedarTexBeforeSecondImport)
	{
		InitialCedarWidth = CedarTexBeforeSecondImport->Source.GetSizeX();
		InitialCedarHeight = CedarTexBeforeSecondImport->Source.GetSizeY();
		TestTrue(TEXT("cedar_cladding initial Source dimensions > 4"), InitialCedarWidth > 4 && InitialCedarHeight > 4);
		CedarTexBeforeSecondImport->SRGB = false;
		CedarTexBeforeSecondImport->Source.Init2DWithMipChain(4, 4, TSF_BGRA8);
		TestEqual(
			TEXT("cedar_cladding mutated Source.GetSizeX() == 4 prior to Import #2"),
			CedarTexBeforeSecondImport->Source.GetSizeX(),
			static_cast<int64>(4));
	}

	// Second import of the exact same garden_studio.skp into ContentBrowserBasePath:
	RunContentBrowserImport(TEXT("ContentBrowser Import #2"));
	const FImportedAssetSnapshot SecondCBSnap = CollectImportedAssetsSnapshot(
		*this,
		ContentBrowserBasePath,
		TEXT("garden_studio"),
		TEXT("CB Import #2"));

	TestEqual(TEXT("CB Import #2 StaticMesh count stays 13 (no duplicates)"), SecondCBSnap.MeshesByName.Num(), ExpectedMeshes);
	TestEqual(TEXT("CB Import #2 MaterialInstance count stays 18 (no duplicates)"), SecondCBSnap.MaterialsByName.Num(), ExpectedMaterials);
	TestEqual(TEXT("CB Import #2 Texture2D count stays 4 (no duplicates)"), SecondCBSnap.TexturesByName.Num(), ExpectedTextures);
	TestEqual(TEXT("CB Import #2 other asset count stays 0"), SecondCBSnap.OtherAssetCount, 0);
	TestEqual(TEXT("CB Import #2 total asset count stays 35"), SecondCBSnap.SortedAssetObjectPaths.Num(), ExpectedTotalAssets);

	// Exact same asset names and package/object paths before and after the second import, updated in place:
	TestEqual(
		TEXT("CB Import #1 and #2 have identical sorted asset object path counts"),
		SecondCBSnap.SortedAssetObjectPaths.Num(),
		FirstCBSnap.SortedAssetObjectPaths.Num());
	for (int32 Idx = 0; Idx < FMath::Min(FirstCBSnap.SortedAssetObjectPaths.Num(), SecondCBSnap.SortedAssetObjectPaths.Num()); ++Idx)
	{
		const FString& Path1 = FirstCBSnap.SortedAssetObjectPaths[Idx];
		const FString& Path2 = SecondCBSnap.SortedAssetObjectPaths[Idx];
		TestEqual(FString::Printf(TEXT("CB asset path[%d] identical after Import #2"), Idx), Path2, Path1);
		TestTrue(
			FString::Printf(TEXT("CB asset '%s' updated in place on the same UObject instance"), *Path1),
			SecondCBSnap.MeshMaterialTextureObjectsByPath.FindRef(Path1) ==
				FirstCBSnap.MeshMaterialTextureObjectsByPath.FindRef(Path1));
	}

	if (CedarBeforeSecondImport)
	{
		FLinearColor RestoredColor(0.0f, 0.0f, 0.0f, 0.0f);
		TestTrue(
			TEXT("Cedar_cladding still has BaseColorFactor after Import #2"),
			CedarBeforeSecondImport->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")), RestoredColor));
		TestTrue(
			TEXT("Import #2 restored Cedar_cladding BaseColorFactor to (1, 1, 1, 1) in place"),
			RestoredColor.Equals(FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), 1e-4f));

		UTexture* LinkedTex = nullptr;
		TestTrue(
			TEXT("Cedar_cladding retains BaseColorTexture after Import #2"),
			CedarBeforeSecondImport->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseColorTexture")), LinkedTex));
		TestTrue(
			TEXT("Cedar_cladding BaseColorTexture points to in-place Texture2D 'cedar_cladding'"),
			LinkedTex == SecondCBSnap.TexturesByName.FindRef(TEXT("cedar_cladding")));
	}
	if (CedarTexBeforeSecondImport)
	{
		TestTrue(TEXT("Import #2 restored cedar_cladding SRGB == true in place"), CedarTexBeforeSecondImport->SRGB);
		TestEqual(
			TEXT("Import #2 restored cedar_cladding Source.GetSizeX() in place"),
			CedarTexBeforeSecondImport->Source.GetSizeX(),
			InitialCedarWidth);
		TestEqual(
			TEXT("Import #2 restored cedar_cladding Source.GetSizeY() in place"),
			CedarTexBeforeSecondImport->Source.GetSizeY(),
			InitialCedarHeight);
	}

	// Verify triangle counts, section counts, material slot bindings, and OpenSKP.SketchUpName survive Import #2:
	int32 TotalSectionsAfterSecondImport = 0;
	int32 TotalTrianglesAfterSecondImport = 0;
	for (const TPair<FString, UStaticMesh*>& MeshPair : SecondCBSnap.MeshesByName)
	{
		UStaticMesh* SM = MeshPair.Value;
		if (!SM)
		{
			continue;
		}
		if (const FMeshDescription* Desc = SM->GetMeshDescription(0))
		{
			TotalTrianglesAfterSecondImport += Desc->Triangles().Num();
		}
		if (SM->GetRenderData() && SM->GetRenderData()->LODResources.Num() > 0)
		{
			TotalSectionsAfterSecondImport += SM->GetRenderData()->LODResources[0].Sections.Num();
		}
		for (const FStaticMaterial& Slot : SM->GetStaticMaterials())
		{
			const FString SlotName = Slot.MaterialSlotName.ToString();
			UMaterialInstanceConstant* ExpectedMIC = SecondCBSnap.MaterialsByName.FindRef(SlotName);
			TestNotNull(
				FString::Printf(TEXT("Mesh '%s' slot '%s' resolves to imported MIC after Import #2"), *SM->GetName(), *SlotName),
				ExpectedMIC);
			TestTrue(
				FString::Printf(TEXT("Mesh '%s' slot '%s' points to in-place MIC after Import #2"), *SM->GetName(), *SlotName),
				Slot.MaterialInterface == ExpectedMIC);
		}
		FString SketchUpName;
		TestTrue(
			FString::Printf(TEXT("Mesh '%s' preserves OpenSKP.SketchUpName after Import #2"), *SM->GetName()),
			ReadSketchUpNameMetadata(SM, SketchUpName));
	}
	TestEqual(TEXT("Total mesh sections after Import #2 == 20"), TotalSectionsAfterSecondImport, ExpectedSections);
	TestEqual(TEXT("Total mesh triangles after Import #2 == 616"), TotalTrianglesAfterSecondImport, ExpectedTriangles);

	// -------------------------------------------------------------------------
	// 2. ImportScene twice into the same BaseContentPath (SPEC section 10: asset update in 0.1):
	// -------------------------------------------------------------------------
	auto RunSceneImportIntoTempWorld = [&](const TCHAR* WorldName, const TCHAR* RunLabel) -> bool
	{
		UWorld* TempWorld = UWorld::CreateWorld(EWorldType::Editor, /*bInformEngineOfWorld=*/false, WorldName);
		if (!TempWorld)
		{
			AddError(TEXT("Failed to create temporary UWorld for ImportScene reimport test"));
			return false;
		}
		ON_SCOPE_EXIT
		{
			TempWorld->DestroyWorld(/*bInformEngineOfWorld=*/false);
		};

		UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
		FImportAssetParameters Params;
		Params.bIsAutomated = true;
		Params.bReplaceExisting = true;
		Params.ImportLevel = TempWorld->PersistentLevel;

		const double StartSec = FPlatformTime::Seconds();
		const bool bOk = UInterchangeManager::GetInterchangeManager().ImportScene(
			SceneImportBasePath,
			ScopedSource.GetSourceData(),
			Params);
		const double ElapsedSec = FPlatformTime::Seconds() - StartSec;
		AddInfo(FString::Printf(TEXT("garden_studio.skp %s completed in %.3f s"), RunLabel, ElapsedSec));
		return bOk;
	};

	TestTrue(
		TEXT("ImportScene #1 succeeded"),
		RunSceneImportIntoTempWorld(TEXT("OpenSKPReimportSceneWorld1"), TEXT("ImportScene #1")));
	const FImportedAssetSnapshot FirstSceneSnap = CollectImportedAssetsSnapshot(
		*this,
		SceneImportBasePath,
		TEXT("garden_studio"),
		TEXT("ImportScene #1"));
	TestEqual(TEXT("ImportScene #1 StaticMesh count == 13"), FirstSceneSnap.MeshesByName.Num(), ExpectedMeshes);
	TestEqual(TEXT("ImportScene #1 MaterialInstance count == 18"), FirstSceneSnap.MaterialsByName.Num(), ExpectedMaterials);
	TestEqual(TEXT("ImportScene #1 Texture2D count == 4"), FirstSceneSnap.TexturesByName.Num(), ExpectedTextures);

	UMaterialInstanceConstant* SceneCedarMIC = FirstSceneSnap.MaterialsByName.FindRef(TEXT("Cedar_cladding"));
	UTexture2D* SceneCedarTex = FirstSceneSnap.TexturesByName.FindRef(TEXT("cedar_cladding"));
	if (SceneCedarMIC)
	{
		SceneCedarMIC->SetVectorParameterValueEditorOnly(
			FMaterialParameterInfo(TEXT("BaseColorFactor")),
			FLinearColor(0.3f, 0.1f, 0.7f, 1.0f));
	}
	int64 SceneInitialCedarWidth = 0;
	if (SceneCedarTex)
	{
		SceneInitialCedarWidth = SceneCedarTex->Source.GetSizeX();
		SceneCedarTex->SRGB = false;
		SceneCedarTex->Source.Init2DWithMipChain(4, 4, TSF_BGRA8);
	}

	TestTrue(
		TEXT("ImportScene #2 succeeded"),
		RunSceneImportIntoTempWorld(TEXT("OpenSKPReimportSceneWorld2"), TEXT("ImportScene #2")));
	const FImportedAssetSnapshot SecondSceneSnap = CollectImportedAssetsSnapshot(
		*this,
		SceneImportBasePath,
		TEXT("garden_studio"),
		TEXT("ImportScene #2"));

	TestEqual(TEXT("ImportScene #2 StaticMesh count stays 13 (no duplicates)"), SecondSceneSnap.MeshesByName.Num(), ExpectedMeshes);
	TestEqual(TEXT("ImportScene #2 MaterialInstance count stays 18 (no duplicates)"), SecondSceneSnap.MaterialsByName.Num(), ExpectedMaterials);
	TestEqual(TEXT("ImportScene #2 Texture2D count stays 4 (no duplicates)"), SecondSceneSnap.TexturesByName.Num(), ExpectedTextures);
	if (SceneCedarMIC)
	{
		FLinearColor SceneRestoredColor(0.0f, 0.0f, 0.0f, 0.0f);
		TestTrue(
			TEXT("ImportScene #2 Cedar_cladding still has BaseColorFactor"),
			SceneCedarMIC->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")), SceneRestoredColor));
		TestTrue(
			TEXT("ImportScene #2 restored Cedar_cladding BaseColorFactor to (1, 1, 1, 1) in place"),
			SceneRestoredColor.Equals(FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), 1e-4f));
	}
	if (SceneCedarTex)
	{
		TestTrue(TEXT("ImportScene #2 restored cedar_cladding SRGB == true in place"), SceneCedarTex->SRGB);
		TestEqual(
			TEXT("ImportScene #2 restored cedar_cladding Source.GetSizeX() in place"),
			SceneCedarTex->Source.GetSizeX(),
			SceneInitialCedarWidth);
	}
	TestEqual(
		TEXT("ImportScene #2 keeps identical sorted asset paths"),
		SecondSceneSnap.SortedAssetObjectPaths,
		FirstSceneSnap.SortedAssetObjectPaths);

	for (const FString& ObjectPath : FirstSceneSnap.SortedAssetObjectPaths)
	{
		TestTrue(
			FString::Printf(TEXT("ImportScene #2 updated '%s' in place on the same UObject"), *ObjectPath),
			SecondSceneSnap.MeshMaterialTextureObjectsByPath.FindRef(ObjectPath) ==
				FirstSceneSnap.MeshMaterialTextureObjectsByPath.FindRef(ObjectPath));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPReimportSingleAssetsInPlaceTest,
	"OpenSKP.Reimport.SingleAssetReimportInPlace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPReimportSingleAssetsInPlaceTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindReimportTestRepoFile(TEXT("tests/models/garden_studio.skp"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	if (SkpPath.IsEmpty())
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/ReimportSingleAssets");
	ON_SCOPE_EXIT
	{
		ClearReimportDirtyPackages(BaseContentPath);
	};

	TStrongObjectPtr<UAssetImportTask> ImportTask(NewObject<UAssetImportTask>(GetTransientPackage()));
	ImportTask->Filename = SkpPath;
	ImportTask->DestinationPath = BaseContentPath;
	ImportTask->bAutomated = true;
	ImportTask->bReplaceExisting = true;
	ImportTask->bReplaceExistingSettings = true;
	ImportTask->bSave = false;
	ImportTask->bAsync = false;

	FAssetToolsModule& AssetToolsModule =
		FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));
	AssetToolsModule.Get().ImportAssetTasks({ ImportTask.Get() });

	const FImportedAssetSnapshot InitialSnap = CollectImportedAssetsSnapshot(
		*this,
		BaseContentPath,
		TEXT("garden_studio"),
		TEXT("Initial Import"));
	TestEqual(TEXT("Initial total asset count == 35"), InitialSnap.SortedAssetObjectPaths.Num(), 35);

	FReimportManager* ReimportMgr = FReimportManager::Instance();
	TestNotNull(TEXT("FReimportManager::Instance() is valid"), ReimportMgr);
	if (!ReimportMgr)
	{
		return false;
	}

	// 1. Reimport a single UStaticMesh ("Roof") in place via FReimportManager:
	UStaticMesh* RoofMesh = InitialSnap.MeshesByName.FindRef(TEXT("Roof"));
	TestNotNull(TEXT("Found imported StaticMesh 'Roof'"), RoofMesh);
	if (RoofMesh)
	{
		TArray<FString> SourceFiles;
		TestTrue(TEXT("FReimportManager::CanReimport('Roof') is true"), ReimportMgr->CanReimport(RoofMesh, &SourceFiles));
		const bool bReimportedMesh = ReimportMgr->Reimport(
			RoofMesh,
			/*bAskForNewFileIfMissing=*/false,
			/*bShowNotification=*/false,
			/*PreferredReimportFile=*/TEXT(""),
			/*SpecifiedReimportHandler=*/nullptr,
			/*SourceFileIndex=*/INDEX_NONE,
			/*bForceNewFile=*/false,
			/*bAutomated=*/true);
		TestTrue(TEXT("FReimportManager::Reimport('Roof') succeeded"), bReimportedMesh);
		if (const FMeshDescription* RoofDesc = RoofMesh->GetMeshDescription(0))
		{
			TestEqual(TEXT("Reimported 'Roof' preserves 12 triangles"), RoofDesc->Triangles().Num(), 12);
		}
		FString RoofSkpName;
		TestTrue(
			TEXT("Reimported 'Roof' preserves OpenSKP.SketchUpName metadata"),
			ReadSketchUpNameMetadata(RoofMesh, RoofSkpName));
		TestEqual(TEXT("Reimported 'Roof' OpenSKP.SketchUpName == 'Roof'"), RoofSkpName, TEXT("Roof"));
	}

	// 2. Mutate and reimport a single UMaterialInstanceConstant ("Cedar_cladding") in place:
	UMaterialInstanceConstant* CedarMIC = InitialSnap.MaterialsByName.FindRef(TEXT("Cedar_cladding"));
	TestNotNull(TEXT("Found imported MaterialInstance 'Cedar_cladding'"), CedarMIC);
	if (CedarMIC)
	{
		TestTrue(TEXT("FReimportManager::CanReimport('Cedar_cladding') is true"), ReimportMgr->CanReimport(CedarMIC));
		CedarMIC->SetVectorParameterValueEditorOnly(
			FMaterialParameterInfo(TEXT("BaseColorFactor")),
			FLinearColor(0.9f, 0.1f, 0.2f, 1.0f));

		const bool bReimportedMat = ReimportMgr->Reimport(
			CedarMIC,
			/*bAskForNewFileIfMissing=*/false,
			/*bShowNotification=*/false,
			/*PreferredReimportFile=*/TEXT(""),
			/*SpecifiedReimportHandler=*/nullptr,
			/*SourceFileIndex=*/INDEX_NONE,
			/*bForceNewFile=*/false,
			/*bAutomated=*/true);
		TestTrue(TEXT("FReimportManager::Reimport('Cedar_cladding') succeeded"), bReimportedMat);

		FLinearColor RestoredColor(0.0f, 0.0f, 0.0f, 0.0f);
		TestTrue(
			TEXT("Reimported 'Cedar_cladding' has BaseColorFactor"),
			CedarMIC->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")), RestoredColor));
		TestTrue(
			TEXT("Reimported 'Cedar_cladding' restored BaseColorFactor to (1, 1, 1, 1) in place"),
			RestoredColor.Equals(FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), 1e-4f));
	}

	// 3. Mutate and reimport a single UTexture2D ("cedar_cladding") in place:
	UTexture2D* CedarTex = InitialSnap.TexturesByName.FindRef(TEXT("cedar_cladding"));
	TestNotNull(TEXT("Found imported Texture2D 'cedar_cladding'"), CedarTex);
	if (CedarTex)
	{
		TestTrue(TEXT("FReimportManager::CanReimport('cedar_cladding') is true"), ReimportMgr->CanReimport(CedarTex));
		const int64 OrigWidth = CedarTex->Source.GetSizeX();
		const int64 OrigHeight = CedarTex->Source.GetSizeY();
		TestTrue(TEXT("'cedar_cladding' initial Source dimensions > 4"), OrigWidth > 4 && OrigHeight > 4);

		CedarTex->SRGB = false;
		CedarTex->Source.Init2DWithMipChain(4, 4, TSF_BGRA8);
		TestEqual(
			TEXT("Mutated 'cedar_cladding' Source.GetSizeX() == 4 before Reimport"),
			CedarTex->Source.GetSizeX(),
			static_cast<int64>(4));

		const bool bReimportedTex = ReimportMgr->Reimport(
			CedarTex,
			/*bAskForNewFileIfMissing=*/false,
			/*bShowNotification=*/false,
			/*PreferredReimportFile=*/TEXT(""),
			/*SpecifiedReimportHandler=*/nullptr,
			/*SourceFileIndex=*/INDEX_NONE,
			/*bForceNewFile=*/false,
			/*bAutomated=*/true);
		TestTrue(TEXT("FReimportManager::Reimport('cedar_cladding') succeeded"), bReimportedTex);
		TestTrue(TEXT("Reimported 'cedar_cladding' restored SRGB == true"), CedarTex->SRGB);
		TestEqual(
			TEXT("Reimported 'cedar_cladding' restored Source.GetSizeX()"),
			CedarTex->Source.GetSizeX(),
			OrigWidth);
		TestEqual(
			TEXT("Reimported 'cedar_cladding' restored Source.GetSizeY()"),
			CedarTex->Source.GetSizeY(),
			OrigHeight);
	}

	// Verify none of the three single-asset reimports created any extra or nested-subfolder assets:
	const FImportedAssetSnapshot PostSingleReimportsSnap = CollectImportedAssetsSnapshot(
		*this,
		BaseContentPath,
		TEXT("garden_studio"),
		TEXT("After Single-Asset Reimports"));
	TestEqual(TEXT("StaticMesh count remains 13 after single-asset reimports"), PostSingleReimportsSnap.MeshesByName.Num(), 13);
	TestEqual(TEXT("MaterialInstance count remains 18 after single-asset reimports"), PostSingleReimportsSnap.MaterialsByName.Num(), 18);
	TestEqual(TEXT("Texture2D count remains 4 after single-asset reimports"), PostSingleReimportsSnap.TexturesByName.Num(), 4);
	TestEqual(TEXT("Other asset count remains 0 after single-asset reimports"), PostSingleReimportsSnap.OtherAssetCount, 0);
	TestEqual(
		TEXT("Asset paths remain identical after single-asset reimports (no nested garden_studio/ folders)"),
		PostSingleReimportsSnap.SortedAssetObjectPaths,
		InitialSnap.SortedAssetObjectPaths);

	return true;
}
