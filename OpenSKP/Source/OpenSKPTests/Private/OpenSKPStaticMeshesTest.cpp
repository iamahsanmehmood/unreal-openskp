// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include <string_view>

#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "IAssetTools.h"
#include "InterchangeAssetImportData.h"
#include "InterchangeGenericAssetsPipelineSharedSettings.h"
#include "InterchangeGenericMeshPipeline.h"
#include "InterchangeManager.h"
#include "InterchangeMeshNode.h"
#include "InterchangeProjectSettings.h"
#include "InterchangeResult.h"
#include "InterchangeResultsContainer.h"
#include "InterchangeSceneNode.h"
#include "InterchangeStaticMeshFactoryNode.h"
#include "Interfaces/IPluginManager.h"
#include "MeshDescription.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "OpenSKPCore/ImportPlan.h"
#include "OpenSKPImporterModule.h"
#include "OpenSKPPipeline.h"
#include "OpenSKPTranslator.h"
#include "Runtime/Launch/Resources/Version.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "StaticMeshResources.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	FString Utf8ViewToFString(std::string_view Str)
	{
		const FUTF8ToTCHAR Conv(Str.data(), static_cast<int32>(Str.size()));
		return FString(Conv.Length(), Conv.Get());
	}

	bool FStringAsciiCaseInsensitiveLess(const FString& A, const FString& B)
	{
		const FTCHARToUTF8 Utf8A(*A);
		const FTCHARToUTF8 Utf8B(*B);
		return openskp_unreal::AsciiCaseInsensitiveLess(
			std::string_view(Utf8A.Get(), static_cast<std::size_t>(Utf8A.Length())),
			std::string_view(Utf8B.Get(), static_cast<std::size_t>(Utf8B.Length())));
	}

	FString SanitizeAssetNameFString(const FString& Raw, std::string_view Fallback = "Default")
	{
		const FTCHARToUTF8 Utf8Raw(*Raw);
		const openskp_unreal::OwnedUtf8String Owned = openskp_unreal::SanitizeUnrealAssetNameOwned(
			std::string_view(Utf8Raw.Get(), static_cast<std::size_t>(Utf8Raw.Length())),
			Fallback);
		return Utf8ViewToFString(Owned.view());
	}

	FString FindRepoFile(const FString& RelativeFromRepoRoot)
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

	bool LoadExpectedJsonObject(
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

	bool HasOpenSKPPipelineRegisteredForSettings(const FInterchangeImportSettings& Settings)
	{
		const TSoftClassPtr<UInterchangeTranslatorBase> ExpectedTranslator(UOpenSKPTranslator::StaticClass());
		const FSoftObjectPath ExpectedPipelinePath = FOpenSKPImporterModule::GetDefaultPipelinePath();

		const FInterchangePipelineStack* Stack = Settings.PipelineStacks.Find(Settings.DefaultPipelineStack);
		if (!Stack)
		{
			return false;
		}

		for (const FInterchangeTranslatorPipelines& Entry : Stack->PerTranslatorPipelines)
		{
			if (Entry.Translator == ExpectedTranslator)
			{
				return Entry.Pipelines.Contains(ExpectedPipelinePath);
			}
		}
		return false;
	}

	void ClearPackageDirtyFlagsUnderPath(const FString& BaseContentPath)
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

	void VerifyGardenStudioStaticMeshes(
		FAutomationTestBase& Test,
		const FString& SkpPath,
		const FString& ExpectedJsonPath,
		const FString& BaseContentPath,
		const FString& ContextLabel)
	{
		TSharedPtr<FJsonObject> ExpectedRoot;
		if (!LoadExpectedJsonObject(Test, ExpectedJsonPath, ExpectedRoot))
		{
			return;
		}

		const TSharedPtr<FJsonObject>* CountsObjPtr = nullptr;
		if (!ExpectedRoot->TryGetObjectField(TEXT("counts"), CountsObjPtr) || !CountsObjPtr || !CountsObjPtr->IsValid())
		{
			Test.AddError(TEXT("expected JSON missing 'counts' object"));
			return;
		}
		const int32 ExpectedMeshCount = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("meshes")));
		const int32 ExpectedTotalSections = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("mesh_sections")));
		const int32 ExpectedTotalTriangles = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("triangles")));

		const TArray<TSharedPtr<FJsonValue>>* ExpectedMeshesJson = nullptr;
		if (!ExpectedRoot->TryGetArrayField(TEXT("meshes"), ExpectedMeshesJson) || !ExpectedMeshesJson)
		{
			Test.AddError(TEXT("expected JSON missing 'meshes' array"));
			return;
		}
		Test.TestEqual(
			*(ContextLabel + TEXT(": expected JSON meshes.size == counts.meshes")),
			ExpectedMeshesJson->Num(),
			ExpectedMeshCount);

		// Build the OpenSKPCore ImportPlan so we can cross-check deterministic asset names
		// and A-to-Z sanitized slot names against expected JSON entries.
		const FTCHARToUTF8 Utf8SkpPath(*SkpPath);
		const openskp_unreal::LoadedImportPlan LoadedPlan =
			openskp_unreal::LoadedImportPlan::FromFile(
				std::string_view(Utf8SkpPath.Get(), static_cast<std::size_t>(Utf8SkpPath.Length())));
		Test.TestTrue(*(ContextLabel + TEXT(": LoadedImportPlan::FromFile succeeded")), LoadedPlan.ok());
		if (!LoadedPlan.ok() || LoadedPlan.plan() == nullptr)
		{
			return;
		}
		const openskp_unreal::ImportPlan& Plan = *LoadedPlan.plan();

		TMap<FString, const openskp_unreal::PlannedMesh*> PlannedMeshByAssetName;
		for (const openskp_unreal::PlannedMesh& PM : Plan.meshes)
		{
			PlannedMeshByAssetName.Add(Utf8ViewToFString(PM.asset_name), &PM);
		}

		FAssetRegistryModule& AssetRegistryModule =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		TArray<FAssetData> CreatedAssets;
		AssetRegistryModule.Get().GetAssetsByPath(FName(*BaseContentPath), CreatedAssets, /*bRecursive=*/true);

		const FString ExpectedStaticMeshFolder = BaseContentPath + TEXT("/garden_studio/StaticMeshes");
		TMap<FString, UStaticMesh*> ImportedMeshesByName;

		for (const FAssetData& AssetData : CreatedAssets)
		{
			if (UObject* Obj = AssetData.GetAsset())
			{
				if (UStaticMesh* Mesh = Cast<UStaticMesh>(Obj))
				{
					const FString PackagePath = AssetData.PackagePath.ToString();
					Test.TestEqual(
						FString::Printf(TEXT("%s: mesh '%s' folder path is <file>/StaticMeshes"), *ContextLabel, *Mesh->GetName()),
						PackagePath,
						ExpectedStaticMeshFolder);
					ImportedMeshesByName.Add(Mesh->GetName(), Mesh);
				}
			}
		}

		Test.TestEqual(
			*(ContextLabel + TEXT(": Static Mesh count matches counts.meshes (13, not 99)")),
			ImportedMeshesByName.Num(),
			ExpectedMeshCount);

		int32 ActualTotalSections = 0;
		int32 ActualTotalRenderTriangles = 0;
		int32 ActualTotalMeshDescTriangles = 0;
		int32 AlignedTriangleNormals = 0;
		TArray<bool> MatchedExpectedJsonMesh;
		MatchedExpectedJsonMesh.Init(false, ExpectedMeshesJson->Num());

		for (const TPair<FString, UStaticMesh*>& Pair : ImportedMeshesByName)
		{
			const FString& AssetName = Pair.Key;
			UStaticMesh* StaticMesh = Pair.Value;
			if (!StaticMesh)
			{
				continue;
			}

			const FString MeshLabel = ContextLabel + TEXT(" [") + AssetName + TEXT("]");

			// 1. Pipeline provenance & D-18 build settings on the created UStaticMesh:
			const UInterchangeAssetImportData* InterchangeImportData =
				Cast<UInterchangeAssetImportData>(StaticMesh->GetAssetImportData());
			Test.TestNotNull(*(MeshLabel + TEXT(" has UInterchangeAssetImportData")), InterchangeImportData);
			if (InterchangeImportData)
			{
				bool bFoundOpenSKPPipeline = false;
				for (UObject* PipelineObj : InterchangeImportData->GetPipelines())
				{
					if (const UOpenSKPPipeline* OpenSKPPipeline = Cast<UOpenSKPPipeline>(PipelineObj))
					{
						bFoundOpenSKPPipeline = true;
						if (OpenSKPPipeline->CommonMeshesProperties)
						{
							Test.TestFalse(
								*(MeshLabel + TEXT(" pipeline bBakeMeshes == false")),
								OpenSKPPipeline->CommonMeshesProperties->bBakeMeshes);
							Test.TestFalse(
								*(MeshLabel + TEXT(" pipeline bRecomputeNormals == false")),
								OpenSKPPipeline->CommonMeshesProperties->bRecomputeNormals);
							Test.TestTrue(
								*(MeshLabel + TEXT(" pipeline bKeepSectionsSeparate == true")),
								OpenSKPPipeline->CommonMeshesProperties->bKeepSectionsSeparate);
							Test.TestFalse(
								*(MeshLabel + TEXT(" pipeline bRemoveDegenerates == false")),
								OpenSKPPipeline->CommonMeshesProperties->bRemoveDegenerates);
						}
						if (OpenSKPPipeline->MeshPipeline)
						{
							Test.TestFalse(
								*(MeshLabel + TEXT(" pipeline bBuildNanite == false")),
								OpenSKPPipeline->MeshPipeline->bBuildNanite);
						}
					}
				}
				Test.TestTrue(*(MeshLabel + TEXT(" imported via UOpenSKPPipeline")), bFoundOpenSKPPipeline);
			}

			Test.TestFalse(*(MeshLabel + TEXT(" Nanite is disabled")), StaticMesh->IsNaniteEnabled());
			if (StaticMesh->GetNumSourceModels() > 0)
			{
				const FMeshBuildSettings& BuildSettings = StaticMesh->GetSourceModel(0).BuildSettings;
				Test.TestFalse(*(MeshLabel + TEXT(" BuildSettings.bRecomputeNormals == false")), BuildSettings.bRecomputeNormals);
				Test.TestFalse(*(MeshLabel + TEXT(" BuildSettings.bRemoveDegenerates == false")), BuildSettings.bRemoveDegenerates);
			}

			// 2. Render LOD0 sections & triangles:
			const FStaticMeshRenderData* RenderData = StaticMesh->GetRenderData();
			Test.TestTrue(
				*(MeshLabel + TEXT(" has LOD0 render data")),
				RenderData != nullptr && RenderData->LODResources.Num() > 0);
			if (!RenderData || RenderData->LODResources.Num() == 0)
			{
				continue;
			}

			const FStaticMeshLODResources& LOD0 = RenderData->LODResources[0];
			const int32 NumSections = LOD0.Sections.Num();
			int32 MeshRenderTriangles = 0;
			for (int32 SecIdx = 0; SecIdx < NumSections; ++SecIdx)
			{
				MeshRenderTriangles += static_cast<int32>(LOD0.Sections[SecIdx].NumTriangles);
			}
			ActualTotalSections += NumSections;
			ActualTotalRenderTriangles += MeshRenderTriangles;

			// 3. FMeshDescription triangles & preserved vertex normals vs geometric triangle normals:
			FMeshDescription* SourceMeshDesc = StaticMesh->GetMeshDescription(0);
			Test.TestNotNull(*(MeshLabel + TEXT(" has LOD0 FMeshDescription")), SourceMeshDesc);
			if (SourceMeshDesc)
			{
				const int32 MeshDescTris = SourceMeshDesc->Triangles().Num();
				ActualTotalMeshDescTriangles += MeshDescTris;
				Test.TestEqual(*(MeshLabel + TEXT(" render triangles == FMeshDescription triangles")), MeshRenderTriangles, MeshDescTris);

				FMeshDescription CopyDesc = *SourceMeshDesc;
				FStaticMeshAttributes Attrs(CopyDesc);
				Attrs.RegisterTriangleNormalAndTangentAttributes();
				FStaticMeshOperations::ComputeTriangleTangentsAndNormals(CopyDesc);

				const TTriangleAttributesConstRef<FVector3f> TriNormals = Attrs.GetTriangleNormals();
				const TVertexInstanceAttributesConstRef<FVector3f> VertNormals = Attrs.GetVertexInstanceNormals();
				for (const FTriangleID TriID : CopyDesc.Triangles().GetElementIDs())
				{
					const TArrayView<const FVertexInstanceID> Corners = CopyDesc.GetTriangleVertexInstances(TriID);
					if (Corners.Num() == 3)
					{
						const FVector3f AvgVertNormal =
							(VertNormals[Corners[0]] + VertNormals[Corners[1]] + VertNormals[Corners[2]]).GetSafeNormal();
						if (FVector3f::DotProduct(TriNormals[TriID], AvgVertNormal) > 0.5f)
						{
							++AlignedTriangleNormals;
						}
					}
				}
			}

			// 4. Material slots ordered A to Z & matching PlannedMesh + expected JSON:
			const TArray<FStaticMaterial>& StaticMaterials = StaticMesh->GetStaticMaterials();
			Test.TestEqual(*(MeshLabel + TEXT(" StaticMaterials count == LOD0 section count")), StaticMaterials.Num(), NumSections);

			for (int32 SlotIdx = 1; SlotIdx < StaticMaterials.Num(); ++SlotIdx)
			{
				const FString PrevSlot = StaticMaterials[SlotIdx - 1].MaterialSlotName.ToString();
				const FString CurrSlot = StaticMaterials[SlotIdx].MaterialSlotName.ToString();
				Test.TestTrue(
					FString::Printf(TEXT("%s slot %d ('%s') >= slot %d ('%s') A to Z"),
						*MeshLabel,
						SlotIdx,
						*CurrSlot,
						SlotIdx - 1,
						*PrevSlot),
					!FStringAsciiCaseInsensitiveLess(CurrSlot, PrevSlot));
			}

			const openskp_unreal::PlannedMesh* const* PlannedMeshPtr = PlannedMeshByAssetName.Find(AssetName);
			Test.TestNotNull(*(MeshLabel + TEXT(" matches PlannedMesh by asset_name")), PlannedMeshPtr);
			if (PlannedMeshPtr && *PlannedMeshPtr)
			{
				const openskp_unreal::PlannedMesh& PM = **PlannedMeshPtr;
				Test.TestEqual(
					*(MeshLabel + TEXT(" section count matches PlannedMesh")),
					NumSections,
					static_cast<int32>(PM.sections.size()));
				Test.TestEqual(
					*(MeshLabel + TEXT(" triangle count matches PlannedMesh")),
					MeshRenderTriangles,
					static_cast<int32>(PM.triangle_count));

				const int32 CommonSlots = FMath::Min(StaticMaterials.Num(), static_cast<int32>(PM.sections.size()));
				for (int32 s = 0; s < CommonSlots; ++s)
				{
					const FString ExpectedSlotName = Utf8ViewToFString(PM.sections[static_cast<std::size_t>(s)].slot_name);
					Test.TestEqual(
						FString::Printf(TEXT("%s slot[%d] name"), *MeshLabel, s),
						StaticMaterials[s].MaterialSlotName.ToString(),
						ExpectedSlotName);
				}

				// Match directly against expected["meshes"] JSON entry (read from disk, not hardcoded):
				int32 MatchedJsonIdx = INDEX_NONE;
				for (int32 j = 0; j < ExpectedMeshesJson->Num(); ++j)
				{
					if (MatchedExpectedJsonMesh[j])
					{
						continue;
					}
					const TSharedPtr<FJsonObject> ExpMeshObj = (*ExpectedMeshesJson)[j]->AsObject();
					if (!ExpMeshObj.IsValid())
					{
						continue;
					}
					const FString ExpDefinition = ExpMeshObj->GetStringField(TEXT("definition"));
					const int32 ExpSections = static_cast<int32>(ExpMeshObj->GetIntegerField(TEXT("sections")));
					const int32 ExpTriangles = static_cast<int32>(ExpMeshObj->GetIntegerField(TEXT("triangles")));
					if (ExpDefinition != Utf8ViewToFString(PM.definition_name) ||
						ExpSections != NumSections ||
						ExpTriangles != MeshRenderTriangles)
					{
						continue;
					}

					const TArray<TSharedPtr<FJsonValue>>& ExpMatArray = ExpMeshObj->GetArrayField(TEXT("materials"));
					if (ExpMatArray.Num() != NumSections)
					{
						continue;
					}

					// Convert expected SketchUp material names through SanitizeUnrealAssetNameOwned and sort A-Z
					// to verify slot names directly against the JSON's materials list as well.
					TArray<FString> ExpectedSanitizedSlots;
					ExpectedSanitizedSlots.Reserve(ExpMatArray.Num());
					for (const TSharedPtr<FJsonValue>& MatVal : ExpMatArray)
					{
						const FString RawMat = MatVal->AsString();
						ExpectedSanitizedSlots.Add(
							RawMat.IsEmpty()
								? FString(TEXT("Default"))
								: SanitizeAssetNameFString(RawMat, "Default"));
					}
					ExpectedSanitizedSlots.Sort([](const FString& A, const FString& B)
					{
						return FStringAsciiCaseInsensitiveLess(A, B);
					});

					bool bSlotsMatch = (StaticMaterials.Num() == ExpectedSanitizedSlots.Num());
					for (int32 s = 0; bSlotsMatch && s < StaticMaterials.Num(); ++s)
					{
						if (StaticMaterials[s].MaterialSlotName.ToString() != ExpectedSanitizedSlots[s])
						{
							bSlotsMatch = false;
						}
					}

					if (bSlotsMatch)
					{
						MatchedJsonIdx = j;
						break;
					}
				}

				Test.TestTrue(
					*(MeshLabel + TEXT(" matched entry in tests/expected/garden_studio.json")),
					MatchedJsonIdx != INDEX_NONE);
				if (MatchedJsonIdx != INDEX_NONE)
				{
					MatchedExpectedJsonMesh[MatchedJsonIdx] = true;
				}
			}
		}

		Test.TestEqual(*(ContextLabel + TEXT(": total sections == counts.mesh_sections")), ActualTotalSections, ExpectedTotalSections);
		Test.TestEqual(*(ContextLabel + TEXT(": total render triangles == counts.triangles")), ActualTotalRenderTriangles, ExpectedTotalTriangles);
		Test.TestEqual(*(ContextLabel + TEXT(": total FMeshDescription triangles == counts.triangles")), ActualTotalMeshDescTriangles, ExpectedTotalTriangles);
		Test.TestEqual(*(ContextLabel + TEXT(": all imported vertex normals agree with triangle normals")), AlignedTriangleNormals, ExpectedTotalTriangles);

		ClearPackageDirtyFlagsUnderPath(BaseContentPath);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPPipelineRegistrationTest,
	"OpenSKP.StaticMeshes.RegistrationAndPipelineSettings",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPPipelineRegistrationTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindRepoFile(TEXT("tests/models/garden_studio.skp"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	if (SkpPath.IsEmpty())
	{
		return false;
	}

	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
	UInterchangeSourceData* SourceData = ScopedSource.GetSourceData();
	TestNotNull(TEXT("Created UInterchangeSourceData for .skp"), SourceData);
	if (!SourceData)
	{
		return false;
	}

	UInterchangeManager& Manager = UInterchangeManager::GetInterchangeManager();
	TestTrue(TEXT("Interchange can translate .skp for asset import"), Manager.CanTranslateSourceData(SourceData, /*bSceneImportOnly=*/false));
	TestTrue(TEXT("Interchange can translate .skp for scene import"), Manager.CanTranslateSourceData(SourceData, /*bSceneImportOnly=*/true));

	UInterchangeTranslatorBase* Translator = Manager.GetTranslatorForSourceData(SourceData);
	TestNotNull(TEXT("Resolved translator for .skp"), Translator);
	TestTrue(TEXT("Resolved translator is UOpenSKPTranslator"), Translator != nullptr && Translator->IsA<UOpenSKPTranslator>());
	if (Translator)
	{
		Translator->ReleaseSource();
	}

	// Verify UOpenSKPPipeline is registered for UOpenSKPTranslator in both ContentImportSettings and SceneImportSettings.
	TestTrue(
		TEXT("UOpenSKPPipeline registered in ContentImportSettings"),
		HasOpenSKPPipelineRegisteredForSettings(FInterchangeProjectSettingsUtils::GetDefaultImportSettings(/*bIsSceneImport=*/false)));
	TestTrue(
		TEXT("UOpenSKPPipeline registered in SceneImportSettings"),
		HasOpenSKPPipelineRegisteredForSettings(FInterchangeProjectSettingsUtils::GetDefaultImportSettings(/*bIsSceneImport=*/true)));

	// Verify UOpenSKPPipeline locks all five D-18 settings and restores them if mutated.
	TStrongObjectPtr<UOpenSKPPipeline> TestPipeline(NewObject<UOpenSKPPipeline>(GetTransientPackage()));
	TestNotNull(TEXT("Constructed UOpenSKPPipeline"), TestPipeline.Get());
	if (TestPipeline.IsValid())
	{
		TestPipeline->bUseSourceNameForAsset = true;
		TestPipeline->bSceneNameSubFolder = false;
		TestPipeline->bAssetTypeSubFolders = false;
		if (TestPipeline->CommonMeshesProperties)
		{
			TestPipeline->CommonMeshesProperties->bBakeMeshes = true;
			TestPipeline->CommonMeshesProperties->bRecomputeNormals = true;
			TestPipeline->CommonMeshesProperties->bKeepSectionsSeparate = false;
			TestPipeline->CommonMeshesProperties->bRemoveDegenerates = true;
		}
		if (TestPipeline->MeshPipeline)
		{
			TestPipeline->MeshPipeline->bBuildNanite = true;
		}

		FInterchangePipelineContextParams ContextParams;
		ContextParams.ContextType = EInterchangePipelineContext::AssetImport;
		TestPipeline->AdjustSettingsForContext(ContextParams);

		TestFalse(TEXT("bUseSourceNameForAsset fixed to false"), TestPipeline->bUseSourceNameForAsset);
		TestTrue(TEXT("bSceneNameSubFolder fixed to true"), TestPipeline->bSceneNameSubFolder);
		TestTrue(TEXT("bAssetTypeSubFolders fixed to true"), TestPipeline->bAssetTypeSubFolders);

		TestNotNull(TEXT("CommonMeshesProperties exists"), TestPipeline->CommonMeshesProperties.Get());
		if (TestPipeline->CommonMeshesProperties)
		{
			TestFalse(TEXT("D-18 bBakeMeshes fixed to false"), TestPipeline->CommonMeshesProperties->bBakeMeshes);
			TestFalse(TEXT("D-18 bRecomputeNormals fixed to false"), TestPipeline->CommonMeshesProperties->bRecomputeNormals);
			TestTrue(TEXT("D-18 bKeepSectionsSeparate fixed to true"), TestPipeline->CommonMeshesProperties->bKeepSectionsSeparate);
			TestFalse(TEXT("D-18 bRemoveDegenerates fixed to false"), TestPipeline->CommonMeshesProperties->bRemoveDegenerates);
		}

		TestNotNull(TEXT("MeshPipeline exists"), TestPipeline->MeshPipeline.Get());
		if (TestPipeline->MeshPipeline)
		{
			TestFalse(TEXT("D-18 bBuildNanite fixed to false"), TestPipeline->MeshPipeline->bBuildNanite);
		}

		// Directly verify D-18's bBakeMeshes = false effect when 99 scene placements reference 13 mesh nodes:
		// UOpenSKPPipeline must create 13 UInterchangeStaticMeshFactoryNode assets, never 99.
		TStrongObjectPtr<UInterchangeBaseNodeContainer> NodeContainer(
			NewObject<UInterchangeBaseNodeContainer>(GetTransientPackage()));
		TArray<UInterchangeMeshNode*> MeshNodes;
		for (int32 MeshIdx = 0; MeshIdx < 13; ++MeshIdx)
		{
			const FString MeshName = FString::Printf(TEXT("Mesh_%d"), MeshIdx);
			const FString MeshUid = FString::Printf(TEXT("\\Mesh\\%s"), *MeshName);
			UInterchangeMeshNode* MeshNode = NewObject<UInterchangeMeshNode>(NodeContainer.Get());
			MeshNode->InitializeNode(MeshUid, MeshName, EInterchangeNodeContainerType::TranslatedAsset);
			NodeContainer->AddNode(MeshNode);
			MeshNode->SetPayLoadKey(FString::FromInt(MeshIdx), EInterchangeMeshPayLoadType::STATIC);
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION < 9
			// UE 5.9 deprecated UInterchangeMeshNode::SetSkinnedMesh: static vs skinned mesh is
			// determined by whether UInterchangeMeshBaseNode::SkeletonDependencyUid is set.
			MeshNode->SetSkinnedMesh(false);
#endif
			MeshNodes.Add(MeshNode);
		}
		for (int32 PlacementIdx = 0; PlacementIdx < 99; ++PlacementIdx)
		{
			const FString SceneUid = FString::Printf(TEXT("\\Scene\\Node_%d"), PlacementIdx);
			UInterchangeSceneNode* SceneNode = NewObject<UInterchangeSceneNode>(NodeContainer.Get());
			SceneNode->InitializeNode(SceneUid, FString::Printf(TEXT("Node %d"), PlacementIdx), EInterchangeNodeContainerType::TranslatedScene);
			NodeContainer->AddNode(SceneNode);
			UInterchangeMeshNode* TargetMesh = MeshNodes[PlacementIdx % MeshNodes.Num()];
			SceneNode->SetCustomAssetInstanceUid(TargetMesh->GetUniqueID());
			TargetMesh->SetSceneInstanceUid(SceneUid);
		}
		NodeContainer->ComputeChildrenCache();

		TStrongObjectPtr<UInterchangeResultsContainer> ResultsContainer(
			NewObject<UInterchangeResultsContainer>(GetTransientPackage()));
		TestPipeline->SetResultsContainer(ResultsContainer.Get());

		TArray<UInterchangeSourceData*> Sources = { SourceData };
		TestPipeline->ScriptedExecutePipeline(NodeContainer.Get(), Sources, TEXT("/Game/OpenSKPTests/PipelineCheck"));

		int32 FactoryMeshCount = 0;
		NodeContainer->IterateNodesOfType<UInterchangeStaticMeshFactoryNode>(
			[&FactoryMeshCount](const FString& NodeUid, UInterchangeStaticMeshFactoryNode* FactoryNode)
			{
				if (FactoryNode)
				{
					++FactoryMeshCount;
				}
			});
		TestEqual(
			TEXT("UOpenSKPPipeline produces 13 StaticMesh factory nodes (not 99) across 99 scene placements"),
			FactoryMeshCount,
			13);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPStaticMeshesSceneImportTest,
	"OpenSKP.StaticMeshes.SceneImport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPStaticMeshesSceneImportTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindRepoFile(TEXT("tests/models/garden_studio.skp"));
	const FString ExpectedJsonPath = FindRepoFile(TEXT("tests/expected/garden_studio.json"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/garden_studio.json"), ExpectedJsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || ExpectedJsonPath.IsEmpty())
	{
		return false;
	}

	UWorld* TempWorld = UWorld::CreateWorld(
		EWorldType::Editor,
		/*bInformEngineOfWorld=*/false,
		TEXT("OpenSKPSceneImportMeshTestWorld"));
	TestNotNull(TEXT("Created isolated test world"), TempWorld);
	if (!TempWorld)
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/SceneImport");
	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);

	// Do NOT set Params.OverridePipelines so Interchange selects our registered UOpenSKPPipeline stack.
	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	Params.ImportLevel = TempWorld->PersistentLevel;

	const double StartSec = FPlatformTime::Seconds();
	const bool bImported = UInterchangeManager::GetInterchangeManager().ImportScene(
		BaseContentPath,
		ScopedSource.GetSourceData(),
		Params);
	const double ElapsedSec = FPlatformTime::Seconds() - StartSec;

	AddInfo(FString::Printf(TEXT("garden_studio.skp ImportScene completed in %.3f s"), ElapsedSec));
	TestTrue(TEXT("ImportScene succeeded with registered pipeline stack"), bImported);

	VerifyGardenStudioStaticMeshes(*this, SkpPath, ExpectedJsonPath, BaseContentPath, TEXT("SceneImport"));

	TempWorld->DestroyWorld(/*bInformEngineOfWorld=*/false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPStaticMeshesContentBrowserImportTest,
	"OpenSKP.StaticMeshes.ContentBrowserImport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPStaticMeshesContentBrowserImportTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindRepoFile(TEXT("tests/models/garden_studio.skp"));
	const FString ExpectedJsonPath = FindRepoFile(TEXT("tests/expected/garden_studio.json"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/garden_studio.json"), ExpectedJsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || ExpectedJsonPath.IsEmpty())
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/ContentBrowser");

	// Run a Content Browser style import via IAssetTools::ImportAssetTasks (UAssetImportTask)
	// with no Options / pipeline overrides, exercising ContentImportSettings -> UOpenSKPPipeline.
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

	const double StartSec = FPlatformTime::Seconds();
	AssetToolsModule.Get().ImportAssetTasks({ ImportTask.Get() });
	const double ElapsedSec = FPlatformTime::Seconds() - StartSec;

	AddInfo(FString::Printf(
		TEXT("garden_studio.skp ContentBrowser ImportAssetTasks completed in %.3f s (%d imported objects)"),
		ElapsedSec,
		ImportTask->GetObjects().Num()));

	VerifyGardenStudioStaticMeshes(*this, SkpPath, ExpectedJsonPath, BaseContentPath, TEXT("ContentBrowserImport"));

	// Verify real imported multi-section box mesh Roof (12 triangles, 24 plan vertices across Fascia and Roof_metal)
	// welds all 24 plan vertices across both sections down to 8 shared FVertices, with 0 open boundary edges,
	// 12 hard orthogonal box edges, and 6 soft coplanar quad diagonals.
	if (UStaticMesh* RoofMesh = LoadObject<UStaticMesh>(
		nullptr,
		TEXT("/Game/OpenSKPTests/ContentBrowser/garden_studio/StaticMeshes/Roof.Roof")))
	{
		if (const FMeshDescription* RoofDesc = RoofMesh->GetMeshDescription(0))
		{
			TestEqual(TEXT("Roof welded FVertex count (8 box corners across 2 sections)"), RoofDesc->Vertices().Num(), 8);
			TestEqual(TEXT("Roof preserved FVertexInstance count"), RoofDesc->VertexInstances().Num(), 24);

			FStaticMeshConstAttributes RoofAttrs(*RoofDesc);
			const TEdgeAttributesConstRef<bool> EdgeHardnesses = RoofAttrs.GetEdgeHardnesses();
			int32 HardEdges = 0;
			int32 SoftDiagonalEdges = 0;
			int32 OpenBoundaryEdges = 0;
			for (const FEdgeID EdgeID : RoofDesc->Edges().GetElementIDs())
			{
				if (RoofDesc->GetEdgeConnectedTriangleIDs(EdgeID).Num() < 2)
				{
					++OpenBoundaryEdges;
				}
				else if (EdgeHardnesses[EdgeID])
				{
					++HardEdges;
				}
				else
				{
					++SoftDiagonalEdges;
				}
			}
			TestEqual(TEXT("Roof closed box has 0 open boundary edges"), OpenBoundaryEdges, 0);
			TestEqual(TEXT("Roof has 12 hard box edges (including Fascia/Roof_metal seams)"), HardEdges, 12);
			TestEqual(TEXT("Roof has 6 soft quad diagonals"), SoftDiagonalEdges, 6);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPVertexWeldingAndSkippedTrianglesTest,
	"OpenSKP.StaticMeshes.VertexWeldingEdgeHardnessAndSkippedTriangles",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPVertexWeldingAndSkippedTrianglesTest::RunTest(const FString& Parameters)
{
	// 1. Box mesh split across two material sections: 24 plan vertex instances weld down to 8 FVertices,
	// with 0 open boundary edges, 12 hard orthogonal box edges, and 6 soft coplanar quad diagonals.
	{
		openskp_unreal::PlannedMesh BoxPlan;
		BoxPlan.asset_name = "Test_box";

		auto AddQuadToSection = [](
			openskp_unreal::PlannedSection& Sec,
			const openskp_unreal::Vec3f& P0,
			const openskp_unreal::Vec3f& P1,
			const openskp_unreal::Vec3f& P2,
			const openskp_unreal::Vec3f& P3,
			const openskp_unreal::Vec3f& Normal)
		{
			const std::uint32_t Base = static_cast<std::uint32_t>(Sec.positions_cm.size());
			Sec.positions_cm.push_back(P0);
			Sec.positions_cm.push_back(P1);
			Sec.positions_cm.push_back(P2);
			Sec.positions_cm.push_back(P3);
			for (int32 k = 0; k < 4; ++k)
			{
				Sec.normals.push_back(Normal);
				Sec.uvs.push_back(openskp_unreal::Vec2f{ 0.0f, 0.0f });
			}
			// Clockwise from outside in Unreal's left-handed frame: (P2 - P0) x (P1 - P0) points along Normal.
			Sec.indices.push_back(Base + 0);
			Sec.indices.push_back(Base + 2);
			Sec.indices.push_back(Base + 1);
			Sec.indices.push_back(Base + 0);
			Sec.indices.push_back(Base + 3);
			Sec.indices.push_back(Base + 2);
		};

		const openskp_unreal::Vec3f C000{ 0.0f, -0.0f, 0.0f }; // include -0.0f to verify negative-zero welding
		const openskp_unreal::Vec3f C100{ 100.0f, 0.0f, 0.0f };
		const openskp_unreal::Vec3f C110{ 100.0f, 100.0f, 0.0f };
		const openskp_unreal::Vec3f C010{ 0.0f, 100.0f, 0.0f };
		const openskp_unreal::Vec3f C001{ 0.0f, 0.0f, 100.0f };
		const openskp_unreal::Vec3f C101{ 100.0f, 0.0f, 100.0f };
		const openskp_unreal::Vec3f C111{ 100.0f, 100.0f, 100.0f };
		const openskp_unreal::Vec3f C011{ 0.0f, 100.0f, 100.0f };

		openskp_unreal::PlannedSection SecA;
		SecA.slot_name = "Mat_A";
		AddQuadToSection(SecA, C001, C101, C111, C011, { 0.0f, 0.0f, 1.0f });  // +Z top
		AddQuadToSection(SecA, C010, C110, C100, C000, { 0.0f, 0.0f, -1.0f }); // -Z bottom
		AddQuadToSection(SecA, C100, C110, C111, C101, { 1.0f, 0.0f, 0.0f });  // +X

		openskp_unreal::PlannedSection SecB;
		SecB.slot_name = "Mat_B";
		AddQuadToSection(SecB, C010, C000, C001, C011, { -1.0f, 0.0f, 0.0f }); // -X
		AddQuadToSection(SecB, C110, C010, C011, C111, { 0.0f, 1.0f, 0.0f });  // +Y
		AddQuadToSection(SecB, C000, C100, C101, C001, { 0.0f, -1.0f, 0.0f }); // -Y

		BoxPlan.sections.push_back(std::move(SecA));
		BoxPlan.sections.push_back(std::move(SecB));
		BoxPlan.vertex_count = 24;
		BoxPlan.triangle_count = 12;

		FMeshDescription BoxDesc;
		int32 BoxSkipped = -1;
		TStrongObjectPtr<UInterchangeResultsContainer> CleanResults(
			NewObject<UInterchangeResultsContainer>(GetTransientPackage()));
		UOpenSKPTranslator::PopulateMeshDescriptionFromPlannedMesh(
			BoxPlan,
			BoxDesc,
			CleanResults.Get(),
			TEXT("box.skp"),
			&BoxSkipped);

		TestEqual(TEXT("Box skipped 0 triangles"), BoxSkipped, 0);
		TestEqual(TEXT("Clean box emitted 0 Interchange results/warnings"), CleanResults->GetResults().Num(), 0);
		TestEqual(TEXT("Box welds 24 plan vertices across 2 sections into 8 FVertices"), BoxDesc.Vertices().Num(), 8);
		TestEqual(TEXT("Box keeps 24 FVertexInstances"), BoxDesc.VertexInstances().Num(), 24);
		TestEqual(TEXT("Box keeps 12 triangles"), BoxDesc.Triangles().Num(), 12);

		FStaticMeshConstAttributes BoxAttrs(BoxDesc);
		const TEdgeAttributesConstRef<bool> BoxHardnesses = BoxAttrs.GetEdgeHardnesses();
		int32 BoundaryEdges = 0;
		int32 HardInteriorEdges = 0;
		int32 SoftInteriorEdges = 0;
		for (const FEdgeID EdgeID : BoxDesc.Edges().GetElementIDs())
		{
			if (BoxDesc.GetEdgeConnectedTriangleIDs(EdgeID).Num() < 2)
			{
				++BoundaryEdges;
			}
			else if (BoxHardnesses[EdgeID])
			{
				++HardInteriorEdges;
			}
			else
			{
				++SoftInteriorEdges;
			}
		}
		TestEqual(TEXT("Closed box has 0 open boundary edges"), BoundaryEdges, 0);
		TestEqual(TEXT("Closed box marks all 12 corner edges hard"), HardInteriorEdges, 12);
		TestEqual(TEXT("Closed box marks all 6 flat quad diagonals soft"), SoftInteriorEdges, 6);
	}

	// 2. Smooth curved surface (4-segment cylindrical arc split across 2 material sections):
	// adjacent curved quads share smooth radial vertex normals at seam vertices, so every
	// interior edge (including curved segment seams across sections!) comes out soft.
	{
		openskp_unreal::PlannedMesh CurvedPlan;
		CurvedPlan.asset_name = "Smooth_arch";

		openskp_unreal::PlannedSection CurvedSecA;
		CurvedSecA.slot_name = "Mat_A";
		openskp_unreal::PlannedSection CurvedSecB;
		CurvedSecB.slot_name = "Mat_B";

		constexpr int32 NumSegments = 4;
		constexpr float RadiusCm = 100.0f;
		constexpr float HeightCm = 80.0f;

		for (int32 Seg = 0; Seg < NumSegments; ++Seg)
		{
			const float Angle0 = FMath::DegreesToRadians(static_cast<float>(Seg) * 22.5f);
			const float Angle1 = FMath::DegreesToRadians(static_cast<float>(Seg + 1) * 22.5f);
			const openskp_unreal::Vec3f N0{ FMath::Cos(Angle0), FMath::Sin(Angle0), 0.0f };
			const openskp_unreal::Vec3f N1{ FMath::Cos(Angle1), FMath::Sin(Angle1), 0.0f };

			const openskp_unreal::Vec3f P0Low{ RadiusCm * N0.x, RadiusCm * N0.y, 0.0f };
			const openskp_unreal::Vec3f P1Low{ RadiusCm * N1.x, RadiusCm * N1.y, 0.0f };
			const openskp_unreal::Vec3f P1High{ RadiusCm * N1.x, RadiusCm * N1.y, HeightCm };
			const openskp_unreal::Vec3f P0High{ RadiusCm * N0.x, RadiusCm * N0.y, HeightCm };

			openskp_unreal::PlannedSection& TargetSec = (Seg < 2) ? CurvedSecA : CurvedSecB;
			const std::uint32_t Base = static_cast<std::uint32_t>(TargetSec.positions_cm.size());

			TargetSec.positions_cm.push_back(P0Low);
			TargetSec.positions_cm.push_back(P1Low);
			TargetSec.positions_cm.push_back(P1High);
			TargetSec.positions_cm.push_back(P0High);

			TargetSec.normals.push_back(N0);
			TargetSec.normals.push_back(N1);
			TargetSec.normals.push_back(N1);
			TargetSec.normals.push_back(N0);

			TargetSec.uvs.push_back({ static_cast<float>(Seg) * 0.25f, 1.0f });
			TargetSec.uvs.push_back({ static_cast<float>(Seg + 1) * 0.25f, 1.0f });
			TargetSec.uvs.push_back({ static_cast<float>(Seg + 1) * 0.25f, 0.0f });
			TargetSec.uvs.push_back({ static_cast<float>(Seg) * 0.25f, 0.0f });

			TargetSec.indices.push_back(Base + 0);
			TargetSec.indices.push_back(Base + 1);
			TargetSec.indices.push_back(Base + 2);
			TargetSec.indices.push_back(Base + 0);
			TargetSec.indices.push_back(Base + 2);
			TargetSec.indices.push_back(Base + 3);
		}

		CurvedPlan.sections.push_back(std::move(CurvedSecA));
		CurvedPlan.sections.push_back(std::move(CurvedSecB));
		CurvedPlan.vertex_count = 16;
		CurvedPlan.triangle_count = 8;

		FMeshDescription CurvedDesc;
		UOpenSKPTranslator::PopulateMeshDescriptionFromPlannedMesh(CurvedPlan, CurvedDesc);

		// 5 arc columns * 2 heights = 10 distinct welded FVertices across the 4 quads (16 vertex instances).
		TestEqual(TEXT("Curved arch welds 16 plan vertices across 2 sections into 10 FVertices"), CurvedDesc.Vertices().Num(), 10);
		TestEqual(TEXT("Curved arch keeps 16 FVertexInstances"), CurvedDesc.VertexInstances().Num(), 16);
		TestEqual(TEXT("Curved arch keeps 8 triangles"), CurvedDesc.Triangles().Num(), 8);

		FStaticMeshConstAttributes CurvedAttrs(CurvedDesc);
		const TEdgeAttributesConstRef<bool> CurvedHardnesses = CurvedAttrs.GetEdgeHardnesses();
		int32 InteriorEdges = 0;
		int32 SoftInteriorEdges = 0;
		int32 HardInteriorEdges = 0;
		for (const FEdgeID EdgeID : CurvedDesc.Edges().GetElementIDs())
		{
			if (CurvedDesc.GetEdgeConnectedTriangleIDs(EdgeID).Num() >= 2)
			{
				++InteriorEdges;
				if (CurvedHardnesses[EdgeID])
				{
					++HardInteriorEdges;
				}
				else
				{
					++SoftInteriorEdges;
				}
			}
		}
		// 3 shared vertical seams between the 4 segments + 4 quad diagonals = 7 interior edges, all soft.
		TestEqual(TEXT("Curved arch has 7 interior edges (3 curved seams + 4 diagonals)"), InteriorEdges, 7);
		TestEqual(TEXT("Curved arch has 0 hard interior edges"), HardInteriorEdges, 0);
		TestEqual(TEXT("Curved arch marks all 7 interior edges soft"), SoftInteriorEdges, 7);
	}

	// 3. Skipped degenerate / out-of-range triangles emit a warning to Interchange Results naming mesh + count:
	{
		openskp_unreal::PlannedMesh BadPlan;
		BadPlan.asset_name = "Broken_arch";

		openskp_unreal::PlannedSection Sec;
		Sec.slot_name = "Default";
		Sec.positions_cm = {
			{ 0.0f, 0.0f, 0.0f },
			{ 100.0f, 0.0f, 0.0f },
			{ 0.0f, 100.0f, 0.0f },
			{ 100.0f, 0.0f, 0.0f }, // duplicate position of vertex 1
		};
		Sec.normals = {
			{ 0.0f, 0.0f, 1.0f },
			{ 0.0f, 0.0f, 1.0f },
			{ 0.0f, 0.0f, 1.0f },
			{ 0.0f, 0.0f, 1.0f },
		};
		Sec.uvs = {
			{ 0.0f, 0.0f },
			{ 1.0f, 0.0f },
			{ 0.0f, 1.0f },
			{ 1.0f, 1.0f },
		};
		Sec.indices = {
			0, 2, 1,  // valid triangle
			0, 1, 99, // out-of-range index (99 >= 4)
			0, 2, 2,  // repeated index (2 == 2)
			0, 1, 3,  // distinct indices 1 and 3 collapse to identical welded position
		};
		BadPlan.sections.push_back(std::move(Sec));
		BadPlan.vertex_count = 4;
		BadPlan.triangle_count = 4;

		FMeshDescription BadDesc;
		int32 SkippedCount = 0;
		TStrongObjectPtr<UInterchangeResultsContainer> ResultsContainer(
			NewObject<UInterchangeResultsContainer>(GetTransientPackage()));

		UOpenSKPTranslator::PopulateMeshDescriptionFromPlannedMesh(
			BadPlan,
			BadDesc,
			ResultsContainer.Get(),
			TEXT("broken_arch.skp"),
			&SkippedCount);

		TestEqual(TEXT("Kept the 1 valid triangle"), BadDesc.Triangles().Num(), 1);
		TestEqual(TEXT("Counted all 3 skipped triangles"), SkippedCount, 3);

		const TArray<UInterchangeResult*> Results = ResultsContainer->GetResults();
		TestEqual(TEXT("Recorded 1 Interchange warning result"), Results.Num(), 1);
		if (Results.Num() == 1 && Results[0] != nullptr)
		{
			TestEqual(
				TEXT("Result severity is Warning"),
				static_cast<int32>(Results[0]->GetResultType()),
				static_cast<int32>(EInterchangeResultType::Warning));
			const FString Msg = Results[0]->GetText().ToString();
			TestTrue(TEXT("Warning names mesh 'Broken_arch'"), Msg.Contains(TEXT("Broken_arch")));
			TestTrue(TEXT("Warning reports skipped triangle count '3'"), Msg.Contains(TEXT("3")));
		}
	}

	return true;
}
