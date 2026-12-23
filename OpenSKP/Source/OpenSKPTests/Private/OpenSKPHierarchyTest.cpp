// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include <cmath>
#include <string_view>

#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/PlatformTime.h"
#include "IAssetTools.h"
#include "InterchangeAssetImportData.h"
#include "InterchangeAssetUserData.h"
#include "InterchangeGenericScenesPipeline.h"
#include "InterchangeManager.h"
#include "InterchangeProjectSettings.h"
#include "Interfaces/IPluginManager.h"
#include "Interfaces/Interface_AssetUserData.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Nodes/InterchangeBaseNode.h"
#include "Nodes/InterchangeUserDefinedAttribute.h"
#include "OpenSKPCore/ImportPlan.h"
#include "OpenSKPImporterModule.h"
#include "OpenSKPTranslator.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	FString HierarchyTestUtf8ToFString(std::string_view Str)
	{
		const FUTF8ToTCHAR Conv(Str.data(), static_cast<int32>(Str.size()));
		return FString(Conv.Length(), Conv.Get());
	}

	FString FindHierarchyRepoFile(const FString& RelativeFromRepoRoot)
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

	bool LoadHierarchyExpectedJson(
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

	void ClearHierarchyDirtyPackages(const FString& BaseContentPath)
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

	TSet<AActor*> SnapshotWorldActors(UWorld* World)
	{
		TSet<AActor*> Out;
		if (World)
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (AActor* Actor = *It)
				{
					Out.Add(Actor);
				}
			}
		}
		return Out;
	}

	TArray<AActor*> CollectNewlySpawnedActors(UWorld* World, const TSet<AActor*>& PreExistingActors)
	{
		TArray<AActor*> Spawned;
		if (World)
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Actor = *It;
				if (IsValid(Actor) && !PreExistingActors.Contains(Actor))
				{
					Spawned.Add(Actor);
				}
			}
		}
		return Spawned;
	}

	bool ReadAssetSketchUpNameAttribute(UObject* Asset, FString& OutValue)
	{
		if (!Asset)
		{
			return false;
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
		return false;
	}

	bool ReadActorSketchUpAttribute(AActor* Actor, const TCHAR* AttrKey, FString& OutValue)
	{
		if (!Actor || !Actor->GetRootComponent())
		{
			return false;
		}
		if (const UInterchangeAssetUserData* UserData =
			Actor->GetRootComponent()->GetAssetUserData<UInterchangeAssetUserData>())
		{
			if (const FString* Found = UserData->MetaData.Find(AttrKey))
			{
				OutValue = *Found;
				return true;
			}
		}
		return false;
	}

	void VerifyActorSubtreeAgainstExpectedJson(
		FAutomationTestBase& Test,
		const FString& ModelStem,
		AActor* ActualActor,
		const TSharedPtr<FJsonObject>& ExpectedNodeJson,
		const TMap<AActor*, TArray<AActor*>>& ChildrenByParent,
		const TMap<FString, UStaticMesh*>& ImportedMeshByResourceId,
		bool bIsRoot,
		const FString& PathLabel)
	{
		Test.TestNotNull(*(PathLabel + TEXT(" actor is valid")), ActualActor);
		if (!ActualActor || !ExpectedNodeJson.IsValid())
		{
			return;
		}

		const FString ExpectedLabel = bIsRoot
			? ModelStem
			: ExpectedNodeJson->GetStringField(TEXT("name"));
		const FString ExpectedDefinition = ExpectedNodeJson->GetStringField(TEXT("definition"));

		// 1. Actor label unchanged (root actor named after the file; child labels keep SketchUp name as-is):
		Test.TestEqual(*(PathLabel + TEXT(" GetActorLabel")), ActualActor->GetActorLabel(), ExpectedLabel);

		// 2. Original SketchUp name & definition stored on the actor via Interchange user-defined attributes:
		FString StoredSketchUpName;
		Test.TestTrue(
			*(PathLabel + TEXT(" has OpenSKP.SketchUpName user-defined attribute")),
			ReadActorSketchUpAttribute(ActualActor, UOpenSKPTranslator::SketchUpNameAttributeKey, StoredSketchUpName));
		Test.TestEqual(*(PathLabel + TEXT(" OpenSKP.SketchUpName")), StoredSketchUpName, ExpectedLabel);

		FString StoredDefinition;
		Test.TestTrue(
			*(PathLabel + TEXT(" has OpenSKP.SketchUpDefinition user-defined attribute")),
			ReadActorSketchUpAttribute(ActualActor, UOpenSKPTranslator::SketchUpDefinitionAttributeKey, StoredDefinition));
		Test.TestEqual(*(PathLabel + TEXT(" OpenSKP.SketchUpDefinition")), StoredDefinition, ExpectedDefinition);

		// 3. Mesh actor vs empty actor check:
		const bool bExpectedHasMesh = ExpectedNodeJson->HasTypedField<EJson::String>(TEXT("mesh"));
		AStaticMeshActor* MeshActor = Cast<AStaticMeshActor>(ActualActor);
		if (bExpectedHasMesh)
		{
			const FString ExpectedMeshId = ExpectedNodeJson->GetStringField(TEXT("mesh"));
			UStaticMesh* const* ExpectedSM = ImportedMeshByResourceId.Find(ExpectedMeshId);
			Test.TestNotNull(*(PathLabel + TEXT(" is an AStaticMeshActor")), MeshActor);
			Test.TestNotNull(*(PathLabel + TEXT(" expected StaticMesh exists for ") + ExpectedMeshId), ExpectedSM);
			if (MeshActor && ExpectedSM)
			{
				UStaticMeshComponent* Comp = MeshActor->GetStaticMeshComponent();
				Test.TestNotNull(*(PathLabel + TEXT(" has StaticMeshComponent")), Comp);
				if (Comp)
				{
					Test.TestTrue(
						*(PathLabel + TEXT(" references shared UStaticMesh asset")),
						Comp->GetStaticMesh() == *ExpectedSM);
				}
			}
		}
		else
		{
			Test.TestNull(*(PathLabel + TEXT(" node without geometry is an empty AActor (not AStaticMeshActor)")), MeshActor);
			Test.TestNotNull(*(PathLabel + TEXT(" empty AActor has RootComponent")), ActualActor->GetRootComponent());
		}

		// 4. Child actors recursively matched under their parent (excluding the root-level
		// "Scenes" camera container actor, which holds SketchUp scene cameras separately from the model):
		const TArray<AActor*>* FoundChildren = ChildrenByParent.Find(ActualActor);
		TArray<AActor*> ActualChildren;
		if (FoundChildren)
		{
			for (AActor* Kid : *FoundChildren)
			{
				if (bIsRoot && Kid && Kid->GetActorLabel() == TEXT("Scenes") && !Kid->IsA<AStaticMeshActor>())
				{
					continue;
				}
				ActualChildren.Add(Kid);
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* ExpectedChildrenPtr = nullptr;
		const int32 ExpectedChildCount =
			(ExpectedNodeJson->TryGetArrayField(TEXT("children"), ExpectedChildrenPtr) && ExpectedChildrenPtr)
				? ExpectedChildrenPtr->Num()
				: 0;

		Test.TestEqual(*(PathLabel + TEXT(" direct child actor count")), ActualChildren.Num(), ExpectedChildCount);
		if (ExpectedChildCount == 0 || !ExpectedChildrenPtr || ActualChildren.Num() != ExpectedChildCount)
		{
			return;
		}

		TArray<bool> UsedActual;
		UsedActual.Init(false, ActualChildren.Num());

		for (int32 ExpIdx = 0; ExpIdx < ExpectedChildCount; ++ExpIdx)
		{
			const TSharedPtr<FJsonObject> ExpChild = (*ExpectedChildrenPtr)[ExpIdx]->AsObject();
			if (!ExpChild.IsValid())
			{
				continue;
			}
			const FString ExpChildName = ExpChild->GetStringField(TEXT("name"));
			const FString ExpChildDef = ExpChild->GetStringField(TEXT("definition"));
			const bool bExpChildHasMesh = ExpChild->HasTypedField<EJson::String>(TEXT("mesh"));
			UStaticMesh* ExpChildMesh = bExpChildHasMesh
				? ImportedMeshByResourceId.FindRef(ExpChild->GetStringField(TEXT("mesh")))
				: nullptr;
			const TArray<TSharedPtr<FJsonValue>>* ExpGrandChildren = nullptr;
			const int32 ExpGrandChildCount =
				(ExpChild->TryGetArrayField(TEXT("children"), ExpGrandChildren) && ExpGrandChildren)
					? ExpGrandChildren->Num()
					: 0;

			int32 MatchedActualIdx = INDEX_NONE;
			for (int32 ActIdx = 0; ActIdx < ActualChildren.Num(); ++ActIdx)
			{
				if (UsedActual[ActIdx])
				{
					continue;
				}
				AActor* Candidate = ActualChildren[ActIdx];
				if (!Candidate || Candidate->GetActorLabel() != ExpChildName)
				{
					continue;
				}
				AStaticMeshActor* CandMeshActor = Cast<AStaticMeshActor>(Candidate);
				const bool bCandHasMesh = (CandMeshActor != nullptr);
				if (bCandHasMesh != bExpChildHasMesh)
				{
					continue;
				}
				if (bCandHasMesh)
				{
					UStaticMesh* CandSM = CandMeshActor->GetStaticMeshComponent()
						? CandMeshActor->GetStaticMeshComponent()->GetStaticMesh()
						: nullptr;
					if (CandSM != ExpChildMesh)
					{
						continue;
					}
				}
				const TArray<AActor*>* CandGrand = ChildrenByParent.Find(Candidate);
				const int32 CandGrandCount = CandGrand ? CandGrand->Num() : 0;
				if (CandGrandCount != ExpGrandChildCount)
				{
					continue;
				}
				FString CandDef;
				if (ReadActorSketchUpAttribute(Candidate, UOpenSKPTranslator::SketchUpDefinitionAttributeKey, CandDef) &&
					CandDef != ExpChildDef)
				{
					continue;
				}
				MatchedActualIdx = ActIdx;
				break;
			}

			const FString ChildPathLabel = FString::Printf(TEXT("%s/%s[%d]"), *PathLabel, *ExpChildName, ExpIdx);
			Test.TestTrue(*(ChildPathLabel + TEXT(" matched spawned child actor")), MatchedActualIdx != INDEX_NONE);
			if (MatchedActualIdx != INDEX_NONE)
			{
				UsedActual[MatchedActualIdx] = true;
				VerifyActorSubtreeAgainstExpectedJson(
					Test,
					ModelStem,
					ActualChildren[MatchedActualIdx],
					ExpChild,
					ChildrenByParent,
					ImportedMeshByResourceId,
					/*bIsRoot=*/false,
					ChildPathLabel);
			}
		}
	}

	struct FSceneImportVerificationResult
	{
		AActor* RootActor = nullptr;
		TArray<AActor*> SpawnedActors;
		TMap<AActor*, TArray<AActor*>> ChildrenByParent;
		TMap<FString, UStaticMesh*> MeshesByName;
		TMap<FString, UMaterialInstanceConstant*> MaterialsByName;
		TMap<FString, UTexture2D*> TexturesByName;
	};

	void VerifySceneImportHierarchyBoundsAndAttributes(
		FAutomationTestBase& Test,
		UWorld* TargetWorld,
		const FString& ModelStem,
		const FString& SkpPath,
		const FString& ExpectedJsonPath,
		const FString& BaseContentPath,
		FSceneImportVerificationResult& OutResult)
	{
		OutResult = FSceneImportVerificationResult{};

		TSharedPtr<FJsonObject> ExpectedRoot;
		if (!LoadHierarchyExpectedJson(Test, ExpectedJsonPath, ExpectedRoot))
		{
			return;
		}

		const TSharedPtr<FJsonObject>* CountsObjPtr = nullptr;
		if (!ExpectedRoot->TryGetObjectField(TEXT("counts"), CountsObjPtr) || !CountsObjPtr || !CountsObjPtr->IsValid())
		{
			Test.AddError(TEXT("expected JSON missing 'counts'"));
			return;
		}
		const int32 ExpectedNonRootNodes = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("nodes")));
		const int32 ExpectedNodesWithMesh = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("nodes_with_mesh")));
		const int32 ExpectedMeshAssets = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("meshes")));
		const int32 ExpectedMaterialAssets = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("materials")));
		const int32 ExpectedTextureAssets = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("textures")));

		const TSharedPtr<FJsonObject>* HierarchyObjPtr = nullptr;
		if (!ExpectedRoot->TryGetObjectField(TEXT("hierarchy"), HierarchyObjPtr) || !HierarchyObjPtr || !HierarchyObjPtr->IsValid())
		{
			Test.AddError(TEXT("expected JSON missing 'hierarchy'"));
			return;
		}
		const bool bRootHasLooseMesh = (*HierarchyObjPtr)->HasTypedField<EJson::String>(TEXT("mesh"));
		const int32 ExpectedTotalMeshActors = ExpectedNodesWithMesh + (bRootHasLooseMesh ? 1 : 0);

		const FTCHARToUTF8 Utf8SkpPath(*SkpPath);
		const openskp_unreal::LoadedImportPlan LoadedPlan =
			openskp_unreal::LoadedImportPlan::FromFile(
				std::string_view(Utf8SkpPath.Get(), static_cast<std::size_t>(Utf8SkpPath.Length())));
		Test.TestTrue(FString::Printf(TEXT("[%s] LoadedImportPlan::FromFile succeeded"), *ModelStem), LoadedPlan.ok());
		if (!LoadedPlan.ok() || LoadedPlan.plan() == nullptr)
		{
			return;
		}
		const openskp_unreal::ImportPlan& Plan = *LoadedPlan.plan();
		const int32 ExpectedCameraActors = Plan.cameras.empty()
			? 0
			: (1 + static_cast<int32>(Plan.cameras.size()));
		const int32 ExpectedTotalActors = ExpectedNonRootNodes + 1 + ExpectedCameraActors;

		const TSet<AActor*> PreExistingActors = SnapshotWorldActors(TargetWorld);

		UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
		FImportAssetParameters Params;
		Params.bIsAutomated = true;
		Params.bReplaceExisting = true;
		Params.ImportLevel = TargetWorld->PersistentLevel;

		const double StartSec = FPlatformTime::Seconds();
		const bool bImported = UInterchangeManager::GetInterchangeManager().ImportScene(
			BaseContentPath,
			ScopedSource.GetSourceData(),
			Params);
		const double ElapsedSec = FPlatformTime::Seconds() - StartSec;

		Test.AddInfo(FString::Printf(TEXT("%s.skp ImportScene completed in %.3f s"), *ModelStem, ElapsedSec));
		Test.TestTrue(FString::Printf(TEXT("[%s] ImportScene succeeded"), *ModelStem), bImported);

		// 1. Collect imported assets & verify OpenSKP.SketchUpName user-defined attributes on every asset:
		FAssetRegistryModule& AssetRegistryModule =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		TArray<FAssetData> CreatedAssets;
		AssetRegistryModule.Get().GetAssetsByPath(FName(*BaseContentPath), CreatedAssets, /*bRecursive=*/true);

		for (const FAssetData& AssetData : CreatedAssets)
		{
			if (UObject* Obj = AssetData.GetAsset())
			{
				if (UStaticMesh* SM = Cast<UStaticMesh>(Obj))
				{
					OutResult.MeshesByName.Add(SM->GetName(), SM);
				}
				else if (UMaterialInstanceConstant* MIC = Cast<UMaterialInstanceConstant>(Obj))
				{
					OutResult.MaterialsByName.Add(MIC->GetName(), MIC);
				}
				else if (UTexture2D* Tex = Cast<UTexture2D>(Obj))
				{
					OutResult.TexturesByName.Add(Tex->GetName(), Tex);
				}
			}
		}

		Test.TestEqual(FString::Printf(TEXT("[%s] StaticMesh asset count"), *ModelStem), OutResult.MeshesByName.Num(), ExpectedMeshAssets);
		Test.TestEqual(FString::Printf(TEXT("[%s] MaterialInstance asset count"), *ModelStem), OutResult.MaterialsByName.Num(), ExpectedMaterialAssets);
		Test.TestEqual(FString::Printf(TEXT("[%s] Texture2D asset count"), *ModelStem), OutResult.TexturesByName.Num(), ExpectedTextureAssets);

		// Map expected["meshes"][j]["id"] (generated by Python OpenSKP, whose mesh_resources list order can
		// differ from C++ OpenSKP; SPEC section 5, openskp#285) to the matching PlannedMesh -> UStaticMesh*.
		TMap<FString, UStaticMesh*> ImportedMeshByResourceId;
		const TArray<TSharedPtr<FJsonValue>>* ExpectedMeshesJson = nullptr;
		ExpectedRoot->TryGetArrayField(TEXT("meshes"), ExpectedMeshesJson);
		TArray<bool> MatchedPlanMesh;
		MatchedPlanMesh.Init(false, static_cast<int32>(Plan.meshes.size()));

		for (std::size_t MeshIdx = 0; MeshIdx < Plan.meshes.size(); ++MeshIdx)
		{
			const openskp_unreal::PlannedMesh& PM = Plan.meshes[MeshIdx];
			const FString AssetName = HierarchyTestUtf8ToFString(PM.asset_name);
			UStaticMesh* SM = OutResult.MeshesByName.FindRef(AssetName);
			if (SM)
			{
				const FString ExpectedOriginalMeshName = HierarchyTestUtf8ToFString(
					PM.is_root_loose_geometry ? Plan.model_name : PM.definition_name);
				FString ActualMeshSketchUpName;
				Test.TestTrue(
					FString::Printf(TEXT("[%s] mesh '%s' has OpenSKP.SketchUpName"), *ModelStem, *AssetName),
					ReadAssetSketchUpNameAttribute(SM, ActualMeshSketchUpName));
				Test.TestEqual(
					FString::Printf(TEXT("[%s] mesh '%s' OpenSKP.SketchUpName"), *ModelStem, *AssetName),
					ActualMeshSketchUpName,
					ExpectedOriginalMeshName);
			}
		}

		if (ExpectedMeshesJson)
		{
			for (int32 j = 0; j < ExpectedMeshesJson->Num(); ++j)
			{
				const TSharedPtr<FJsonObject> ExpMesh = (*ExpectedMeshesJson)[j]->AsObject();
				if (!ExpMesh.IsValid())
				{
					continue;
				}
				const FString ExpId = ExpMesh->GetStringField(TEXT("id"));
				const FString ExpDef = ExpMesh->GetStringField(TEXT("definition"));
				const int32 ExpPlaced = static_cast<int32>(ExpMesh->GetIntegerField(TEXT("placed")));
				const int32 ExpSections = static_cast<int32>(ExpMesh->GetIntegerField(TEXT("sections")));
				const int32 ExpTris = static_cast<int32>(ExpMesh->GetIntegerField(TEXT("triangles")));
				const int32 ExpBackTris = static_cast<int32>(ExpMesh->GetIntegerField(TEXT("back_triangles")));

				TArray<FString> ExpMatNames;
				for (const TSharedPtr<FJsonValue>& Val : ExpMesh->GetArrayField(TEXT("materials")))
				{
					ExpMatNames.Add(Val->AsString());
				}
				ExpMatNames.Sort();

				int32 MatchedIdx = INDEX_NONE;
				for (int32 k = 0; k < static_cast<int32>(Plan.meshes.size()); ++k)
				{
					if (MatchedPlanMesh[k])
					{
						continue;
					}
					const openskp_unreal::PlannedMesh& PM = Plan.meshes[static_cast<std::size_t>(k)];
					if (HierarchyTestUtf8ToFString(PM.definition_name) != ExpDef ||
						static_cast<int32>(PM.placed_count) != ExpPlaced ||
						static_cast<int32>(PM.sections.size()) != ExpSections ||
						static_cast<int32>(PM.triangle_count) != ExpTris ||
						static_cast<int32>(PM.back_triangle_count) != ExpBackTris)
					{
						continue;
					}
					TArray<FString> ActualMatNames;
					for (const openskp_unreal::PlannedSection& Sec : PM.sections)
					{
						ActualMatNames.Add(HierarchyTestUtf8ToFString(Sec.material_source_name));
					}
					ActualMatNames.Sort();
					if (ActualMatNames == ExpMatNames)
					{
						MatchedIdx = k;
						break;
					}
				}

				Test.TestTrue(
					FString::Printf(TEXT("[%s] expected mesh '%s' ('%s') matched PlannedMesh"), *ModelStem, *ExpId, *ExpDef),
					MatchedIdx != INDEX_NONE);
				if (MatchedIdx != INDEX_NONE)
				{
					MatchedPlanMesh[MatchedIdx] = true;
					const FString AssetName = HierarchyTestUtf8ToFString(Plan.meshes[static_cast<std::size_t>(MatchedIdx)].asset_name);
					if (UStaticMesh* SM = OutResult.MeshesByName.FindRef(AssetName))
					{
						ImportedMeshByResourceId.Add(ExpId, SM);
					}
				}
			}
		}

		for (const openskp_unreal::PlannedMaterial& PM : Plan.materials)
		{
			const FString AssetName = HierarchyTestUtf8ToFString(PM.asset_name);
			if (UMaterialInstanceConstant* MIC = OutResult.MaterialsByName.FindRef(AssetName))
			{
				const FString ExpectedOriginalMatName = HierarchyTestUtf8ToFString(PM.source_name);
				FString ActualMatSketchUpName;
				Test.TestTrue(
					FString::Printf(TEXT("[%s] material '%s' has OpenSKP.SketchUpName"), *ModelStem, *AssetName),
					ReadAssetSketchUpNameAttribute(MIC, ActualMatSketchUpName));
				// SPEC section 8: "For a material with no name the stored name is empty."
				Test.TestEqual(
					FString::Printf(TEXT("[%s] material '%s' OpenSKP.SketchUpName"), *ModelStem, *AssetName),
					ActualMatSketchUpName,
					ExpectedOriginalMatName);
			}
		}

		for (const openskp_unreal::PlannedTexture& PT : Plan.textures)
		{
			const FString AssetName = HierarchyTestUtf8ToFString(PT.asset_name);
			if (UTexture2D* Tex = OutResult.TexturesByName.FindRef(AssetName))
			{
				FString ActualTexSketchUpName;
				Test.TestTrue(
					FString::Printf(TEXT("[%s] texture '%s' has OpenSKP.SketchUpName"), *ModelStem, *AssetName),
					ReadAssetSketchUpNameAttribute(Tex, ActualTexSketchUpName));
				Test.TestEqual(
					FString::Printf(TEXT("[%s] texture '%s' OpenSKP.SketchUpName"), *ModelStem, *AssetName),
					ActualTexSketchUpName,
					HierarchyTestUtf8ToFString(PT.filename));
			}
		}

		// 2. Collect spawned actors & verify single root actor + full hierarchy tree:
		OutResult.SpawnedActors = CollectNewlySpawnedActors(TargetWorld, PreExistingActors);
		Test.TestEqual(
			FString::Printf(TEXT("[%s] total spawned actors == counts.nodes + 1 root"), *ModelStem),
			OutResult.SpawnedActors.Num(),
			ExpectedTotalActors);

		TArray<AActor*> RootActors;
		int32 SpawnedStaticMeshActors = 0;
		for (AActor* Actor : OutResult.SpawnedActors)
		{
			if (Actor->IsA<AStaticMeshActor>())
			{
				++SpawnedStaticMeshActors;
			}
			AActor* Parent = Actor->GetAttachParentActor();
			if (!Parent || !OutResult.SpawnedActors.Contains(Parent))
			{
				RootActors.Add(Actor);
			}
			else
			{
				OutResult.ChildrenByParent.FindOrAdd(Parent).Add(Actor);
			}
		}

		Test.TestEqual(
			FString::Printf(TEXT("[%s] spawned StaticMeshActor count"), *ModelStem),
			SpawnedStaticMeshActors,
			ExpectedTotalMeshActors);
		Test.TestEqual(
			FString::Printf(TEXT("[%s] exactly one root actor spawned"), *ModelStem),
			RootActors.Num(),
			1);
		if (RootActors.Num() == 1)
		{
			OutResult.RootActor = RootActors[0];
			VerifyActorSubtreeAgainstExpectedJson(
				Test,
				ModelStem,
				OutResult.RootActor,
				*HierarchyObjPtr,
				OutResult.ChildrenByParent,
				ImportedMeshByResourceId,
				/*bIsRoot=*/true,
				FString::Printf(TEXT("[%s/ROOT]"), *ModelStem));
		}

		// 3. Verify world-placed vertex bounding box matches expected["bounds"]["unreal_cm"] within 0.1 cm:
		const TSharedPtr<FJsonObject>* BoundsObjPtr = nullptr;
		if (ExpectedRoot->TryGetObjectField(TEXT("bounds"), BoundsObjPtr) && BoundsObjPtr && BoundsObjPtr->IsValid())
		{
			const TSharedPtr<FJsonObject>* UnrealCmPtr = nullptr;
			if ((*BoundsObjPtr)->TryGetObjectField(TEXT("unreal_cm"), UnrealCmPtr) && UnrealCmPtr && UnrealCmPtr->IsValid())
			{
				const TArray<TSharedPtr<FJsonValue>>& ExpMin = (*UnrealCmPtr)->GetArrayField(TEXT("min"));
				const TArray<TSharedPtr<FJsonValue>>& ExpMax = (*UnrealCmPtr)->GetArrayField(TEXT("max"));

				FBox PlacedWorldBounds(ForceInit);
				for (AActor* Actor : OutResult.SpawnedActors)
				{
					AStaticMeshActor* MeshActor = Cast<AStaticMeshActor>(Actor);
					if (!MeshActor)
					{
						continue;
					}
					UStaticMeshComponent* Comp = MeshActor->GetStaticMeshComponent();
					UStaticMesh* Mesh = Comp ? Comp->GetStaticMesh() : nullptr;
					if (!Comp || !Mesh)
					{
						continue;
					}
					const FTransform CompToWorld = Comp->GetComponentTransform();
					if (const FMeshDescription* MeshDesc = Mesh->GetMeshDescription(0))
					{
						FStaticMeshConstAttributes Attrs(*MeshDesc);
						const TVertexAttributesConstRef<FVector3f> Positions = Attrs.GetVertexPositions();
						for (const FVertexID VID : MeshDesc->Vertices().GetElementIDs())
						{
							PlacedWorldBounds += CompToWorld.TransformPosition(FVector(Positions[VID]));
						}
					}
				}

				Test.TestTrue(FString::Printf(TEXT("[%s] computed valid placed world bounds"), *ModelStem), static_cast<bool>(PlacedWorldBounds.IsValid));
				if (PlacedWorldBounds.IsValid && ExpMin.Num() == 3 && ExpMax.Num() == 3)
				{
					constexpr double kBoundsToleranceCm = 0.1;
					Test.TestTrue(
						FString::Printf(TEXT("[%s] bounds.min.X (actual=%.3f, expected=%.3f)"), *ModelStem, PlacedWorldBounds.Min.X, ExpMin[0]->AsNumber()),
						FMath::IsNearlyEqual(PlacedWorldBounds.Min.X, ExpMin[0]->AsNumber(), kBoundsToleranceCm));
					Test.TestTrue(
						FString::Printf(TEXT("[%s] bounds.min.Y (actual=%.3f, expected=%.3f)"), *ModelStem, PlacedWorldBounds.Min.Y, ExpMin[1]->AsNumber()),
						FMath::IsNearlyEqual(PlacedWorldBounds.Min.Y, ExpMin[1]->AsNumber(), kBoundsToleranceCm));
					Test.TestTrue(
						FString::Printf(TEXT("[%s] bounds.min.Z (actual=%.3f, expected=%.3f)"), *ModelStem, PlacedWorldBounds.Min.Z, ExpMin[2]->AsNumber()),
						FMath::IsNearlyEqual(PlacedWorldBounds.Min.Z, ExpMin[2]->AsNumber(), kBoundsToleranceCm));

					Test.TestTrue(
						FString::Printf(TEXT("[%s] bounds.max.X (actual=%.3f, expected=%.3f)"), *ModelStem, PlacedWorldBounds.Max.X, ExpMax[0]->AsNumber()),
						FMath::IsNearlyEqual(PlacedWorldBounds.Max.X, ExpMax[0]->AsNumber(), kBoundsToleranceCm));
					Test.TestTrue(
						FString::Printf(TEXT("[%s] bounds.max.Y (actual=%.3f, expected=%.3f)"), *ModelStem, PlacedWorldBounds.Max.Y, ExpMax[1]->AsNumber()),
						FMath::IsNearlyEqual(PlacedWorldBounds.Max.Y, ExpMax[1]->AsNumber(), kBoundsToleranceCm));
					Test.TestTrue(
						FString::Printf(TEXT("[%s] bounds.max.Z (actual=%.3f, expected=%.3f)"), *ModelStem, PlacedWorldBounds.Max.Z, ExpMax[2]->AsNumber()),
						FMath::IsNearlyEqual(PlacedWorldBounds.Max.Z, ExpMax[2]->AsNumber(), kBoundsToleranceCm));
				}
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPHierarchyGardenStudioTest,
	"OpenSKP.Hierarchy.GardenStudioSceneAndContentBrowser",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPHierarchyGardenStudioTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindHierarchyRepoFile(TEXT("tests/models/garden_studio.skp"));
	const FString JsonPath = FindHierarchyRepoFile(TEXT("tests/expected/garden_studio.json"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/garden_studio.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	// Check registered level pipeline in SceneImportSettings vs ContentImportSettings (D-19):
	{
		const FInterchangeImportSettings& SceneSettings =
			FInterchangeProjectSettingsUtils::GetDefaultImportSettings(/*bIsSceneImport=*/true);
		const FInterchangePipelineStack* SceneStack = SceneSettings.PipelineStacks.Find(SceneSettings.DefaultPipelineStack);
		bool bFoundLevelPipeline = false;
		if (SceneStack)
		{
			const TSoftClassPtr<UInterchangeTranslatorBase> ExpectedTranslator(UOpenSKPTranslator::StaticClass());
			for (const FInterchangeTranslatorPipelines& Entry : SceneStack->PerTranslatorPipelines)
			{
				if (Entry.Translator == ExpectedTranslator)
				{
					bFoundLevelPipeline = Entry.Pipelines.Contains(FOpenSKPImporterModule::GetDefaultLevelPipelinePath());
				}
			}
		}
		TestTrue(TEXT("DefaultOpenSKPLevelPipeline registered in SceneImportSettings"), bFoundLevelPipeline);
	}

	UWorld* TempWorld = UWorld::CreateWorld(
		EWorldType::Editor,
		/*bInformEngineOfWorld=*/false,
		TEXT("OpenSKPHierarchyGardenTestWorld"));
	TestNotNull(TEXT("Created isolated test world"), TempWorld);
	if (!TempWorld)
	{
		return false;
	}

	// 1. D-19 check: Content Browser import creates assets only and spawns 0 actors in the open level.
	{
		const FString AssetOnlyPath = TEXT("/Game/OpenSKPTests/HierarchyGardenAssetOnly");
		const TSet<AActor*> BeforeActors = SnapshotWorldActors(TempWorld);

		TStrongObjectPtr<UAssetImportTask> ImportTask(NewObject<UAssetImportTask>(GetTransientPackage()));
		ImportTask->Filename = SkpPath;
		ImportTask->DestinationPath = AssetOnlyPath;
		ImportTask->bAutomated = true;
		ImportTask->bReplaceExisting = true;
		ImportTask->bReplaceExistingSettings = true;
		ImportTask->bSave = false;
		ImportTask->bAsync = false;

		FAssetToolsModule& AssetToolsModule =
			FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));
		AssetToolsModule.Get().ImportAssetTasks({ ImportTask.Get() });

		const TArray<AActor*> NewlySpawned = CollectNewlySpawnedActors(TempWorld, BeforeActors);
		TestEqual(TEXT("D-19: Content Browser import spawns 0 actors in level"), NewlySpawned.Num(), 0);
		ClearHierarchyDirtyPackages(AssetOnlyPath);
	}

	// 2. Import Into Level (ImportScene): 1 root actor "garden_studio", 99 placed StaticMeshActors,
	// 40 actors labelled "Deck board" unchanged, exact bounds (-4000, -3000, 0) to (4000, 4000, 506.072) cm.
	const FString SceneContentPath = TEXT("/Game/OpenSKPTests/HierarchyGardenScene");
	FSceneImportVerificationResult Result;
	VerifySceneImportHierarchyBoundsAndAttributes(
		*this,
		TempWorld,
		TEXT("garden_studio"),
		SkpPath,
		JsonPath,
		SceneContentPath,
		Result);

	int32 DeckBoardLabelCount = 0;
	UStaticMesh* DeckBoardMesh = Result.MeshesByName.FindRef(TEXT("Deck_board"));
	TestNotNull(TEXT("Loaded shared Deck_board StaticMesh"), DeckBoardMesh);
	for (AActor* Actor : Result.SpawnedActors)
	{
		if (Actor && Actor->GetActorLabel() == TEXT("Deck board"))
		{
			++DeckBoardLabelCount;
			AStaticMeshActor* SMA = Cast<AStaticMeshActor>(Actor);
			TestTrue(
				TEXT("Each Deck board actor references the single shared Deck_board StaticMesh"),
				SMA != nullptr && SMA->GetStaticMeshComponent() != nullptr &&
				SMA->GetStaticMeshComponent()->GetStaticMesh() == DeckBoardMesh);
		}
	}
	TestEqual(TEXT("40 actors keep unchanged SketchUp label 'Deck board'"), DeckBoardLabelCount, 40);

	ClearHierarchyDirtyPackages(SceneContentPath);
	TempWorld->DestroyWorld(/*bInformEngineOfWorld=*/false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPHierarchyNestedLevelsTest,
	"OpenSKP.Hierarchy.NestedLevelsAndLooseRootGeometry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPHierarchyNestedLevelsTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindHierarchyRepoFile(TEXT("tests/models/nested_levels.skp"));
	const FString JsonPath = FindHierarchyRepoFile(TEXT("tests/expected/nested_levels.json"));
	TestFalse(TEXT("Located tests/models/nested_levels.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/nested_levels.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	UWorld* TempWorld = UWorld::CreateWorld(
		EWorldType::Editor,
		/*bInformEngineOfWorld=*/false,
		TEXT("OpenSKPHierarchyNestedTestWorld"));
	TestNotNull(TEXT("Created isolated test world"), TempWorld);
	if (!TempWorld)
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/HierarchyNestedLevels");
	FSceneImportVerificationResult Result;
	VerifySceneImportHierarchyBoundsAndAttributes(
		*this,
		TempWorld,
		TEXT("nested_levels"),
		SkpPath,
		JsonPath,
		BaseContentPath,
		Result);

	// Verify 3-level nesting (ROOT "nested_levels" -> Floor -> Room -> Desk/Chair/Rug) and root loose geometry:
	TestNotNull(TEXT("nested_levels root actor exists"), Result.RootActor);
	if (Result.RootActor)
	{
		AStaticMeshActor* RootMeshActor = Cast<AStaticMeshActor>(Result.RootActor);
		TestNotNull(TEXT("nested_levels root actor carries loose root geometry as AStaticMeshActor"), RootMeshActor);
		if (RootMeshActor && RootMeshActor->GetStaticMeshComponent())
		{
			TestTrue(
				TEXT("nested_levels root actor uses StaticMesh named after the file"),
				RootMeshActor->GetStaticMeshComponent()->GetStaticMesh() == Result.MeshesByName.FindRef(TEXT("nested_levels")));
		}

		int32 Depth3LeafActors = 0;
		for (AActor* Actor : Result.SpawnedActors)
		{
			int32 Depth = 0;
			for (AActor* Cur = Actor->GetAttachParentActor();
				 Cur && Result.SpawnedActors.Contains(Cur);
				 Cur = Cur->GetAttachParentActor())
			{
				++Depth;
			}
			if (Depth == 3)
			{
				++Depth3LeafActors;
			}
		}
		// 2 floors * 2 rooms * 4 items (Desk, Chair left, Chair turned, Rug) = 16 depth-3 actors.
		TestEqual(TEXT("nested_levels spawns 16 depth-3 actors"), Depth3LeafActors, 16);
	}

	// Verify unnamed Default material stores empty string "" in OpenSKP.SketchUpName (SPEC section 8):
	if (UMaterialInstanceConstant* DefaultMIC = Result.MaterialsByName.FindRef(TEXT("Default")))
	{
		FString StoredDefaultName = TEXT("NON_EMPTY_SENTINEL");
		TestTrue(TEXT("Default MIC has OpenSKP.SketchUpName attribute"), ReadAssetSketchUpNameAttribute(DefaultMIC, StoredDefaultName));
		TestTrue(TEXT("Default MIC OpenSKP.SketchUpName is empty string"), StoredDefaultName.IsEmpty());
	}

	ClearHierarchyDirtyPackages(BaseContentPath);
	TempWorld->DestroyWorld(/*bInformEngineOfWorld=*/false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPHierarchyMirroredScaledTest,
	"OpenSKP.Hierarchy.MirroredAndScaledPlacements",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPHierarchyMirroredScaledTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindHierarchyRepoFile(TEXT("tests/models/mirrored_scaled.skp"));
	const FString JsonPath = FindHierarchyRepoFile(TEXT("tests/expected/mirrored_scaled.json"));
	TestFalse(TEXT("Located tests/models/mirrored_scaled.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/mirrored_scaled.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	UWorld* TempWorld = UWorld::CreateWorld(
		EWorldType::Editor,
		/*bInformEngineOfWorld=*/false,
		TEXT("OpenSKPHierarchyMirroredTestWorld"));
	TestNotNull(TEXT("Created isolated test world"), TempWorld);
	if (!TempWorld)
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/HierarchyMirroredScaled");
	FSceneImportVerificationResult Result;
	VerifySceneImportHierarchyBoundsAndAttributes(
		*this,
		TempWorld,
		TEXT("mirrored_scaled"),
		SkpPath,
		JsonPath,
		BaseContentPath,
		Result);

	UStaticMesh* LBlockMesh = Result.MeshesByName.FindRef(TEXT("L_block"));
	TestNotNull(TEXT("Loaded single shared L_block StaticMesh"), LBlockMesh);

	auto FindChildByLabel = [&Result](AActor* Parent, const TCHAR* Label) -> AActor*
	{
		if (const TArray<AActor*>* Kids = Result.ChildrenByParent.Find(Parent))
		{
			for (AActor* Kid : *Kids)
			{
				if (Kid && Kid->GetActorLabel() == Label)
				{
					return Kid;
				}
			}
		}
		return nullptr;
	};

	auto CheckActorDeterminantSign = [this, LBlockMesh](
		AActor* Actor,
		const TCHAR* Label,
		bool bExpectNegativeDeterminant,
		bool bExpectLBlockMesh)
	{
		TestNotNull(FString::Printf(TEXT("Found placed actor '%s'"), Label), Actor);
		AStaticMeshActor* SMA = Cast<AStaticMeshActor>(Actor);
		TestNotNull(FString::Printf(TEXT("'%s' is AStaticMeshActor"), Label), SMA);
		if (!SMA || !SMA->GetStaticMeshComponent())
		{
			return;
		}
		UStaticMeshComponent* Comp = SMA->GetStaticMeshComponent();
		if (bExpectLBlockMesh)
		{
			TestTrue(
				FString::Printf(TEXT("'%s' reuses unmodified L_block StaticMesh"), Label),
				Comp->GetStaticMesh() == LBlockMesh);
		}
		const double Det = Comp->GetComponentTransform().ToMatrixWithScale().Determinant();
		if (bExpectNegativeDeterminant)
		{
			TestTrue(
				FString::Printf(TEXT("'%s' world determinant < 0 so Unreal reverses rasterizer culling (det=%.4f)"), Label, Det),
				Det < -0.5);
		}
		else
		{
			TestTrue(
				FString::Printf(TEXT("'%s' world determinant > 0 so Unreal keeps normal culling (det=%.4f)"), Label, Det),
				Det > 0.5);
		}
	};

	if (Result.RootActor)
	{
		CheckActorDeterminantSign(FindChildByLabel(Result.RootActor, TEXT("Original")), TEXT("Original"), false, true);
		CheckActorDeterminantSign(FindChildByLabel(Result.RootActor, TEXT("Mirrored X")), TEXT("Mirrored X"), true, true);
		CheckActorDeterminantSign(FindChildByLabel(Result.RootActor, TEXT("Mirrored Y")), TEXT("Mirrored Y"), true, true);
		CheckActorDeterminantSign(FindChildByLabel(Result.RootActor, TEXT("Scaled 2 1 0.5")), TEXT("Scaled 2 1 0.5"), false, true);
		CheckActorDeterminantSign(FindChildByLabel(Result.RootActor, TEXT("Mirrored and turned")), TEXT("Mirrored and turned"), true, true);
		CheckActorDeterminantSign(FindChildByLabel(Result.RootActor, TEXT("Upside down")), TEXT("Upside down"), true, true);
		CheckActorDeterminantSign(FindChildByLabel(Result.RootActor, TEXT("Mirrored group")), TEXT("Mirrored group"), true, false);

		if (AActor* ScaledActor = FindChildByLabel(Result.RootActor, TEXT("Scaled 2 1 0.5")))
		{
			const FVector Scale3D = ScaledActor->GetActorScale3D();
			TestTrue(TEXT("Scaled 2 1 0.5 X == 2.0"), FMath::IsNearlyEqual(Scale3D.X, 2.0, 1e-4));
			TestTrue(TEXT("Scaled 2 1 0.5 Y == 1.0"), FMath::IsNearlyEqual(Scale3D.Y, 1.0, 1e-4));
			TestTrue(TEXT("Scaled 2 1 0.5 Z == 0.5"), FMath::IsNearlyEqual(Scale3D.Z, 0.5, 1e-4));
		}

		AActor* PairActor = FindChildByLabel(Result.RootActor, TEXT("Pair"));
		TestNotNull(TEXT("Found empty container actor 'Pair'"), PairActor);
		if (PairActor)
		{
			TestNull(TEXT("'Pair' is an empty AActor"), Cast<AStaticMeshActor>(PairActor));
			CheckActorDeterminantSign(FindChildByLabel(PairActor, TEXT("Inner original")), TEXT("Pair/Inner original"), false, true);
			CheckActorDeterminantSign(FindChildByLabel(PairActor, TEXT("Inner mirrored")), TEXT("Pair/Inner mirrored"), true, true);
		}

		AActor* PairMirroredActor = FindChildByLabel(Result.RootActor, TEXT("Pair mirrored"));
		TestNotNull(TEXT("Found empty container actor 'Pair mirrored'"), PairMirroredActor);
		if (PairMirroredActor)
		{
			TestNull(TEXT("'Pair mirrored' is an empty AActor"), Cast<AStaticMeshActor>(PairMirroredActor));
			CheckActorDeterminantSign(
				FindChildByLabel(PairMirroredActor, TEXT("Inner original")),
				TEXT("Pair mirrored/Inner original"),
				/*bExpectNegativeDeterminant=*/true,
				/*bExpectLBlockMesh=*/true);
			// Double mirror (-1 * -1 = +1): parent mirror and child mirror cancel!
			CheckActorDeterminantSign(
				FindChildByLabel(PairMirroredActor, TEXT("Inner mirrored")),
				TEXT("Pair mirrored/Inner mirrored"),
				/*bExpectNegativeDeterminant=*/false,
				/*bExpectLBlockMesh=*/true);
		}
	}

	// Verify across every triangle of every placed StaticMeshActor (424 world-placed triangles total:
	// 10 * 40 on L_block + 1 * 24 on Group1_1) that Unreal's effective rasterizer front-face normal
	// (accounting for reverse culling when ComponentToWorld determinant < 0) agrees with the
	// inverse-transpose world vertex normal: no face is inside out on any mirrored or scaled instance!
	int32 TotalPlacedTriangles = 0;
	int32 PlaneAlignedPlacedTriangles = 0;
	int32 OutwardHemispherePlacedTriangles = 0;

	for (AActor* Actor : Result.SpawnedActors)
	{
		AStaticMeshActor* SMA = Cast<AStaticMeshActor>(Actor);
		UStaticMeshComponent* Comp = SMA ? SMA->GetStaticMeshComponent() : nullptr;
		UStaticMesh* Mesh = Comp ? Comp->GetStaticMesh() : nullptr;
		const FMeshDescription* SourceDesc = Mesh ? Mesh->GetMeshDescription(0) : nullptr;
		if (!Comp || !SourceDesc)
		{
			continue;
		}

		const FMatrix WorldMat = Comp->GetComponentTransform().ToMatrixWithScale();
		const double Det = WorldMat.Determinant();
		const double CullSign = (Det < 0.0) ? -1.0 : 1.0;
		const FMatrix NormalMat = WorldMat.Inverse().GetTransposed();

		FStaticMeshConstAttributes Attrs(*SourceDesc);
		const TVertexAttributesConstRef<FVector3f> Positions = Attrs.GetVertexPositions();
		const TVertexInstanceAttributesConstRef<FVector3f> VertNormals = Attrs.GetVertexInstanceNormals();

		for (const FTriangleID TriID : SourceDesc->Triangles().GetElementIDs())
		{
			const TArrayView<const FVertexInstanceID> Corners = SourceDesc->GetTriangleVertexInstances(TriID);
			if (Corners.Num() != 3)
			{
				continue;
			}
			const FVector P0(Positions[SourceDesc->GetVertexInstanceVertex(Corners[0])]);
			const FVector P1(Positions[SourceDesc->GetVertexInstanceVertex(Corners[1])]);
			const FVector P2(Positions[SourceDesc->GetVertexInstanceVertex(Corners[2])]);

			const FVector W0 = WorldMat.TransformPosition(P0);
			const FVector W1 = WorldMat.TransformPosition(P1);
			const FVector W2 = WorldMat.TransformPosition(P2);

			// Unreal left-handed front face is (W2 - W0) ^ (W1 - W0), negated when bReverseCulling (Det < 0) is active.
			const FVector EffectiveFrontNormal = (((W2 - W0) ^ (W1 - W0)) * CullSign).GetSafeNormal();
			const FVector LocalPlaneNormal = ((P2 - P0) ^ (P1 - P0)).GetSafeNormal();
			const FVector WorldPlaneNormal = NormalMat.TransformVector(LocalPlaneNormal).GetSafeNormal();

			const FVector AvgLocalNormal(
				(VertNormals[Corners[0]] + VertNormals[Corners[1]] + VertNormals[Corners[2]]).GetSafeNormal());
			const FVector WorldVertexNormal = NormalMat.TransformVector(AvgLocalNormal).GetSafeNormal();

			++TotalPlacedTriangles;
			if (FVector::DotProduct(EffectiveFrontNormal, WorldPlaneNormal) > 0.999)
			{
				++PlaneAlignedPlacedTriangles;
			}
			if (FVector::DotProduct(EffectiveFrontNormal, WorldVertexNormal) > 0.0)
			{
				++OutwardHemispherePlacedTriangles;
			}
		}
	}

	TestEqual(TEXT("mirrored_scaled total world-placed triangles inspected"), TotalPlacedTriangles, 424);
	TestEqual(
		TEXT("mirrored_scaled all 424 world-placed triangles match outward plane normal with Unreal reverse culling"),
		PlaneAlignedPlacedTriangles,
		424);
	TestEqual(
		TEXT("mirrored_scaled all 424 world-placed triangles stay in outward vertex-normal hemisphere"),
		OutwardHemispherePlacedTriangles,
		424);

	ClearHierarchyDirtyPackages(BaseContentPath);
	TempWorld->DestroyWorld(/*bInformEngineOfWorld=*/false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPAllModelsSceneImportTest,
	"OpenSKP.AllModels.SceneImportMatchesExpected",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPAllModelsSceneImportTest::RunTest(const FString& Parameters)
{
	const TCHAR* ModelStems[] = {
		TEXT("far_origin"),
		TEXT("garden_studio"),
		TEXT("garden_studio_su2017"),
		TEXT("garden_studio_su2025"),
		TEXT("hidden_tags"),
		TEXT("mirrored_scaled"),
		TEXT("nested_levels"),
		TEXT("two_sided"),
		TEXT("unpainted"),
	};

	for (const TCHAR* StemLiteral : ModelStems)
	{
		const FString ModelStem(StemLiteral);
		const FString SkpPath = FindHierarchyRepoFile(FString::Printf(TEXT("tests/models/%s.skp"), *ModelStem));
		const FString JsonPath = FindHierarchyRepoFile(FString::Printf(TEXT("tests/expected/%s.json"), *ModelStem));
		TestFalse(FString::Printf(TEXT("[%s] located .skp file"), *ModelStem), SkpPath.IsEmpty());
		TestFalse(FString::Printf(TEXT("[%s] located expected .json file"), *ModelStem), JsonPath.IsEmpty());
		if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
		{
			continue;
		}

		TSharedPtr<FJsonObject> ExpectedRoot;
		if (!LoadHierarchyExpectedJson(*this, JsonPath, ExpectedRoot))
		{
			continue;
		}

		const TSharedPtr<FJsonObject>* CountsObjPtr = nullptr;
		if (!ExpectedRoot->TryGetObjectField(TEXT("counts"), CountsObjPtr) || !CountsObjPtr || !CountsObjPtr->IsValid())
		{
			AddError(FString::Printf(TEXT("[%s] expected JSON missing 'counts'"), *ModelStem));
			continue;
		}
		const int32 ExpectedSections = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("mesh_sections")));
		const int32 ExpectedTriangles = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("triangles")));

		const FTCHARToUTF8 Utf8SkpPath(*SkpPath);
		const openskp_unreal::LoadedImportPlan LoadedPlan =
			openskp_unreal::LoadedImportPlan::FromFile(
				std::string_view(Utf8SkpPath.Get(), static_cast<std::size_t>(Utf8SkpPath.Length())));
		TestTrue(FString::Printf(TEXT("[%s] LoadedImportPlan::FromFile ok"), *ModelStem), LoadedPlan.ok());
		if (!LoadedPlan.ok() || LoadedPlan.plan() == nullptr)
		{
			continue;
		}
		const openskp_unreal::ImportPlan& Plan = *LoadedPlan.plan();

		const FString WorldName = FString::Printf(TEXT("OpenSKPAllModelsWorld_%s"), *ModelStem);
		UWorld* ModelWorld = UWorld::CreateWorld(
			EWorldType::Editor,
			/*bInformEngineOfWorld=*/false,
			FName(*WorldName));
		TestNotNull(FString::Printf(TEXT("[%s] created isolated test world"), *ModelStem), ModelWorld);
		if (!ModelWorld)
		{
			continue;
		}

		const FString BaseContentPath = FString::Printf(TEXT("/Game/OpenSKPTests/AllModels/%s"), *ModelStem);
		FSceneImportVerificationResult Result;
		VerifySceneImportHierarchyBoundsAndAttributes(
			*this,
			ModelWorld,
			ModelStem,
			SkpPath,
			JsonPath,
			BaseContentPath,
			Result);

		// Verify StaticMesh sections, triangles, slot materials, and placed actor counts:
		TMap<UStaticMesh*, int32> PlacedCountByMesh;
		for (AActor* Actor : Result.SpawnedActors)
		{
			if (AStaticMeshActor* MeshActor = Cast<AStaticMeshActor>(Actor))
			{
				if (UStaticMeshComponent* Comp = MeshActor->GetStaticMeshComponent())
				{
					if (UStaticMesh* SM = Comp->GetStaticMesh())
					{
						PlacedCountByMesh.FindOrAdd(SM) += 1;
					}
				}
			}
		}

		int32 TotalActualSections = 0;
		int32 TotalActualTriangles = 0;
		for (const openskp_unreal::PlannedMesh& PM : Plan.meshes)
		{
			const FString MeshAssetName = HierarchyTestUtf8ToFString(PM.asset_name);
			UStaticMesh* SM = Result.MeshesByName.FindRef(MeshAssetName);
			TestNotNull(FString::Printf(TEXT("[%s] found StaticMesh '%s'"), *ModelStem, *MeshAssetName), SM);
			if (!SM)
			{
				continue;
			}
			TestEqual(
				FString::Printf(TEXT("[%s] mesh '%s' placed actor count"), *ModelStem, *MeshAssetName),
				PlacedCountByMesh.FindRef(SM),
				static_cast<int32>(PM.placed_count));

			if (const FMeshDescription* MeshDesc = SM->GetMeshDescription(0))
			{
				const int32 SecCount = MeshDesc->PolygonGroups().Num();
				const int32 TriCount = MeshDesc->Triangles().Num();
				TotalActualSections += SecCount;
				TotalActualTriangles += TriCount;
				TestEqual(
					FString::Printf(TEXT("[%s] mesh '%s' section count"), *ModelStem, *MeshAssetName),
					SecCount,
					static_cast<int32>(PM.sections.size()));
				TestEqual(
					FString::Printf(TEXT("[%s] mesh '%s' triangle count"), *ModelStem, *MeshAssetName),
					TriCount,
					static_cast<int32>(PM.triangle_count));
			}

			const TArray<FStaticMaterial>& StaticMats = SM->GetStaticMaterials();
			TestEqual(
				FString::Printf(TEXT("[%s] mesh '%s' material slot count"), *ModelStem, *MeshAssetName),
				StaticMats.Num(),
				static_cast<int32>(PM.sections.size()));
			for (int32 SlotIdx = 0; SlotIdx < FMath::Min(StaticMats.Num(), static_cast<int32>(PM.sections.size())); ++SlotIdx)
			{
				const openskp_unreal::PlannedSection& PSec = PM.sections[static_cast<std::size_t>(SlotIdx)];
				if (PSec.material_index < Plan.materials.size())
				{
					const FString ExpectedMatAssetName =
						HierarchyTestUtf8ToFString(Plan.materials[PSec.material_index].asset_name);
					UMaterialInstanceConstant* ExpectedMIC = Result.MaterialsByName.FindRef(ExpectedMatAssetName);
					TestTrue(
						FString::Printf(TEXT("[%s] mesh '%s' slot %d material == '%s'"), *ModelStem, *MeshAssetName, SlotIdx, *ExpectedMatAssetName),
						ExpectedMIC != nullptr && StaticMats[SlotIdx].MaterialInterface == ExpectedMIC);
				}
			}
		}
		TestEqual(FString::Printf(TEXT("[%s] total mesh sections"), *ModelStem), TotalActualSections, ExpectedSections);
		TestEqual(FString::Printf(TEXT("[%s] total mesh triangles"), *ModelStem), TotalActualTriangles, ExpectedTriangles);

		// Verify MaterialInstance TwoSided, linear BaseColorFactor, and BaseColorTexture bindings:
		for (const openskp_unreal::PlannedMaterial& PM : Plan.materials)
		{
			const FString MatAssetName = HierarchyTestUtf8ToFString(PM.asset_name);
			UMaterialInstanceConstant* MIC = Result.MaterialsByName.FindRef(MatAssetName);
			TestNotNull(FString::Printf(TEXT("[%s] found MaterialInstance '%s'"), *ModelStem, *MatAssetName), MIC);
			if (!MIC)
			{
				continue;
			}
			TestEqual(
				FString::Printf(TEXT("[%s] material '%s' IsTwoSided"), *ModelStem, *MatAssetName),
				MIC->IsTwoSided(),
				PM.double_sided);

			FLinearColor ActualFactor(0.0f, 0.0f, 0.0f, 0.0f);
			TestTrue(
				FString::Printf(TEXT("[%s] material '%s' BaseColorFactor set"), *ModelStem, *MatAssetName),
				MIC->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")), ActualFactor));
			const FLinearColor ExpectedLinear(
				PM.base_color_linear[0],
				PM.base_color_linear[1],
				PM.base_color_linear[2],
				PM.base_color_linear[3]);
			TestTrue(
				FString::Printf(TEXT("[%s] material '%s' BaseColorFactor matches plan"), *ModelStem, *MatAssetName),
				ActualFactor.Equals(ExpectedLinear, 1e-4f));

			if (PM.texture_index.has_value() && *PM.texture_index < Plan.textures.size())
			{
				const FString TexAssetName =
					HierarchyTestUtf8ToFString(Plan.textures[*PM.texture_index].asset_name);
				UTexture2D* ExpectedTex = Result.TexturesByName.FindRef(TexAssetName);
				UTexture* ActualTex = nullptr;
				TestTrue(
					FString::Printf(TEXT("[%s] material '%s' BaseColorTexture set"), *ModelStem, *MatAssetName),
					MIC->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseColorTexture")), ActualTex));
				TestTrue(
					FString::Printf(TEXT("[%s] material '%s' BaseColorTexture == '%s'"), *ModelStem, *MatAssetName, *TexAssetName),
					ExpectedTex != nullptr && ActualTex == ExpectedTex);
			}
		}

		// Verify Texture2D decoded source art validity:
		for (const openskp_unreal::PlannedTexture& PT : Plan.textures)
		{
			const FString TexAssetName = HierarchyTestUtf8ToFString(PT.asset_name);
			UTexture2D* Tex = Result.TexturesByName.FindRef(TexAssetName);
			TestNotNull(FString::Printf(TEXT("[%s] found Texture2D '%s'"), *ModelStem, *TexAssetName), Tex);
			if (Tex)
			{
				TestTrue(
					FString::Printf(TEXT("[%s] texture '%s' has decoded source dimensions > 0"), *ModelStem, *TexAssetName),
					Tex->Source.GetSizeX() > 0 && Tex->Source.GetSizeY() > 0);
			}
		}

		// Verify actor Layer counts against expected["tags"]:
		const TArray<TSharedPtr<FJsonValue>>* ExpectedTagsPtr = nullptr;
		if (ExpectedRoot->TryGetArrayField(TEXT("tags"), ExpectedTagsPtr) && ExpectedTagsPtr)
		{
			TMap<FName, int32> ActorsPerLayer;
			for (AActor* Actor : Result.SpawnedActors)
			{
				if (Actor == Result.RootActor)
				{
					continue;
				}
				for (const FName& LayerName : Actor->Layers)
				{
					ActorsPerLayer.FindOrAdd(LayerName) += 1;
				}
			}

			for (const TSharedPtr<FJsonValue>& TagVal : *ExpectedTagsPtr)
			{
				const TSharedPtr<FJsonObject> TagObj = TagVal->AsObject();
				if (!TagObj.IsValid())
				{
					continue;
				}
				const FString TagName = TagObj->GetStringField(TEXT("name"));
				const int32 ExpectedNodeCount = static_cast<int32>(TagObj->GetIntegerField(TEXT("nodes")));
				const int32 ActualLayerCount = ActorsPerLayer.FindRef(FName(*TagName));
				TestEqual(
					FString::Printf(TEXT("[%s] tag '%s' actor count"), *ModelStem, *TagName),
					ActualLayerCount,
					ExpectedNodeCount);
			}
		}

		ClearHierarchyDirtyPackages(BaseContentPath);
		ModelWorld->DestroyWorld(/*bInformEngineOfWorld=*/false);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPFarOriginHierarchyAndReimportTest,
	"OpenSKP.Hierarchy.FarOriginWithChildAndReimport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPFarOriginHierarchyAndReimportTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindHierarchyRepoFile(TEXT("tests/models/far_origin.skp"));
	const FString JsonPath = FindHierarchyRepoFile(TEXT("tests/expected/far_origin.json"));
	TestFalse(TEXT("Located tests/models/far_origin.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/far_origin.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/HierarchyFarOrigin");

	auto FindActorByLabel = [](const TArray<AActor*>& Actors, const TCHAR* Label) -> AActor*
	{
		for (AActor* Actor : Actors)
		{
			if (Actor && Actor->GetActorLabel() == Label)
			{
				return Actor;
			}
		}
		return nullptr;
	};

	auto ComputeActorWorldBox = [](AActor* Actor) -> FBox
	{
		FBox Box(ForceInit);
		if (AStaticMeshActor* MeshActor = Cast<AStaticMeshActor>(Actor))
		{
			if (UStaticMeshComponent* Comp = MeshActor->GetStaticMeshComponent())
			{
				Comp->UpdateComponentToWorld();
				Comp->UpdateBounds();
				Box = Comp->Bounds.GetBox();
			}
		}
		return Box;
	};

	auto VerifyFarOriginActors = [&](const FSceneImportVerificationResult& Result, const TCHAR* PassLabel)
	{
		AActor* OriginActor = FindActorByLabel(Result.SpawnedActors, TEXT("Origin marker"));
		AActor* FarParentActor = FindActorByLabel(Result.SpawnedActors, TEXT("Far parent"));
		AActor* NestedChildActor = FindActorByLabel(Result.SpawnedActors, TEXT("Nested child"));

		TestNotNull(FString::Printf(TEXT("[%s] found Origin marker actor"), PassLabel), OriginActor);
		TestNotNull(FString::Printf(TEXT("[%s] found Far parent actor"), PassLabel), FarParentActor);
		TestNotNull(FString::Printf(TEXT("[%s] found Nested child actor"), PassLabel), NestedChildActor);
		if (!OriginActor || !FarParentActor || !NestedChildActor)
		{
			return;
		}

		TestTrue(
			FString::Printf(TEXT("[%s] Nested child is parented under Far parent"), PassLabel),
			NestedChildActor->GetAttachParentActor() == FarParentActor);

		// Check Far parent pivot reflects mesh_origin folded into node transform (~600, -200, 200 cm):
		const FVector FarPivot = FarParentActor->GetActorLocation();
		TestTrue(
			FString::Printf(TEXT("[%s] Far parent pivot moved to mesh_origin (%s)"), PassLabel, *FarPivot.ToString()),
			FVector::Dist(FarPivot, FVector(600.0, -200.0, 200.0)) <= 0.1);

		const FBox OriginBox = ComputeActorWorldBox(OriginActor);
		const FBox FarBox = ComputeActorWorldBox(FarParentActor);
		const FBox ChildBox = ComputeActorWorldBox(NestedChildActor);

		TestTrue(
			FString::Printf(TEXT("[%s] Origin marker world box min/max (%s .. %s)"), PassLabel, *OriginBox.Min.ToString(), *OriginBox.Max.ToString()),
			FVector::Dist(OriginBox.Min, FVector(0.0, -100.0, 0.0)) <= 0.1 &&
			FVector::Dist(OriginBox.Max, FVector(100.0, 0.0, 100.0)) <= 0.1);
		TestTrue(
			FString::Printf(TEXT("[%s] Far parent world box min/max (%s .. %s)"), PassLabel, *FarBox.Min.ToString(), *FarBox.Max.ToString()),
			FVector::Dist(FarBox.Min, FVector(400.0, -300.0, 0.0)) <= 0.1 &&
			FVector::Dist(FarBox.Max, FVector(800.0, -100.0, 300.0)) <= 0.1);
		TestTrue(
			FString::Printf(TEXT("[%s] Nested child world box min/max (%s .. %s)"), PassLabel, *ChildBox.Min.ToString(), *ChildBox.Max.ToString()),
			FVector::Dist(ChildBox.Min, FVector(550.0, -250.0, 300.0)) <= 0.1 &&
			FVector::Dist(ChildBox.Max, FVector(650.0, -150.0, 400.0)) <= 0.1);

		FBox Combined(ForceInit);
		Combined += OriginBox;
		Combined += FarBox;
		Combined += ChildBox;
		const FVector CombinedSize = Combined.GetSize();
		TestTrue(
			FString::Printf(TEXT("[%s] overall model size == 800 x 300 x 400 cm (got %s)"), PassLabel, *CombinedSize.ToString()),
			FVector::Dist(CombinedSize, FVector(800.0, 300.0, 400.0)) <= 0.1);
	};

	// Pass 1: initial Import Into Level
	UWorld* World1 = UWorld::CreateWorld(EWorldType::Editor, /*bInformEngineOfWorld=*/false, TEXT("OpenSKPFarOriginWorld1"));
	TestNotNull(TEXT("Created first far_origin test world"), World1);
	if (!World1)
	{
		return false;
	}

	FSceneImportVerificationResult Result1;
	VerifySceneImportHierarchyBoundsAndAttributes(
		*this,
		World1,
		TEXT("far_origin"),
		SkpPath,
		JsonPath,
		BaseContentPath,
		Result1);
	VerifyFarOriginActors(Result1, TEXT("pass1"));
	World1->DestroyWorld(/*bInformEngineOfWorld=*/false);

	// Pass 2: reimport into the exact same Content Browser folder — zero duplicate assets, identical world bounds
	UWorld* World2 = UWorld::CreateWorld(EWorldType::Editor, /*bInformEngineOfWorld=*/false, TEXT("OpenSKPFarOriginWorld2"));
	TestNotNull(TEXT("Created second far_origin test world"), World2);
	if (!World2)
	{
		ClearHierarchyDirtyPackages(BaseContentPath);
		return false;
	}

	FSceneImportVerificationResult Result2;
	VerifySceneImportHierarchyBoundsAndAttributes(
		*this,
		World2,
		TEXT("far_origin"),
		SkpPath,
		JsonPath,
		BaseContentPath,
		Result2);
	VerifyFarOriginActors(Result2, TEXT("reimport"));

	TestEqual(TEXT("[reimport] StaticMesh count unchanged (no duplicates)"), Result2.MeshesByName.Num(), 3);
	TestEqual(TEXT("[reimport] MaterialInstance count unchanged (no duplicates)"), Result2.MaterialsByName.Num(), 3);

	ClearHierarchyDirtyPackages(BaseContentPath);
	World2->DestroyWorld(/*bInformEngineOfWorld=*/false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPHierarchySkewedPartsTest,
	"OpenSKP.Hierarchy.SkewedParts",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPHierarchySkewedPartsTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindHierarchyRepoFile(TEXT("tests/models/skewed.skp"));
	const FString JsonPath = FindHierarchyRepoFile(TEXT("tests/expected/skewed.json"));
	TestFalse(TEXT("Located tests/models/skewed.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/skewed.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	TSharedPtr<FJsonObject> ExpectedRoot;
	if (!LoadHierarchyExpectedJson(*this, JsonPath, ExpectedRoot))
	{
		return false;
	}

	UWorld* EditorWorld = (GEditor != nullptr) ? GEditor->GetEditorWorldContext().World() : nullptr;
	TestNotNull(TEXT("Have editor world for skewed parts test"), EditorWorld);
	if (!EditorWorld)
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/HierarchySkewed");
	const TSet<AActor*> BeforeActors = SnapshotWorldActors(EditorWorld);
	ON_SCOPE_EXIT
	{
		for (AActor* Actor : CollectNewlySpawnedActors(EditorWorld, BeforeActors))
		{
			if (IsValid(Actor))
			{
				EditorWorld->EditorDestroyActor(Actor, /*bShouldModifyLevel=*/false);
			}
		}
		ClearHierarchyDirtyPackages(BaseContentPath);
	};

	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	Params.ImportLevel = EditorWorld->PersistentLevel;

	const double StartSec = FPlatformTime::Seconds();
	const bool bImported = UInterchangeManager::GetInterchangeManager().ImportScene(
		BaseContentPath,
		ScopedSource.GetSourceData(),
		Params);
	const double ElapsedSec = FPlatformTime::Seconds() - StartSec;
	AddInfo(FString::Printf(TEXT("skewed.skp ImportScene completed in %.3f s"), ElapsedSec));
	TestTrue(TEXT("skewed.skp ImportScene succeeded"), bImported);

	const TArray<AActor*> SpawnedActors = CollectNewlySpawnedActors(EditorWorld, BeforeActors);
	// 1 root + 10 model nodes + 1 Scenes container + 2 cameras (Front, Top) = 14 actors.
	TestEqual(TEXT("skewed.skp spawned 14 actors (1 root + 10 nodes + Scenes + 2 cameras)"), SpawnedActors.Num(), 14);

	TMap<FString, AActor*> ActorsByLabel;
	int32 MeshActorCount = 0;
	for (AActor* Actor : SpawnedActors)
	{
		if (Actor)
		{
			ActorsByLabel.Add(Actor->GetActorLabel(), Actor);
			if (Cast<AStaticMeshActor>(Actor) != nullptr)
			{
				++MeshActorCount;
			}
		}
	}
	TestEqual(TEXT("skewed.skp has 5 placed StaticMeshActors"), MeshActorCount, 5);

	// Verify 4 Static Meshes (Block shared by Reference & Aligned block, plus 3 skewed variants
	// because each skewed actor keeps its real rotation and Mirrored turned 30 deg has a distinct
	// negative-scale Unreal world orientation):
	auto GetActorMesh = [&](const TCHAR* Label) -> UStaticMesh*
	{
		if (AStaticMeshActor* SMA = Cast<AStaticMeshActor>(ActorsByLabel.FindRef(Label)))
		{
			return SMA->GetStaticMeshComponent() ? SMA->GetStaticMeshComponent()->GetStaticMesh() : nullptr;
		}
		return nullptr;
	};

	auto CountStaticMeshesUnderPath = [](const FString& RootPath) -> int32
	{
		FAssetRegistryModule& AssetRegistryModule =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		FARFilter Filter;
		Filter.PackagePaths.Add(FName(*RootPath));
		Filter.bRecursivePaths = true;
		Filter.ClassPaths.Add(UStaticMesh::StaticClass()->GetClassPathName());
		TArray<FAssetData> FoundAssets;
		AssetRegistryModule.Get().GetAssets(Filter, FoundAssets);
		return FoundAssets.Num();
	};

	UStaticMesh* RefMesh = GetActorMesh(TEXT("Reference"));
	UStaticMesh* AlignedMesh = GetActorMesh(TEXT("Aligned block"));
	UStaticMesh* Turned30Mesh = GetActorMesh(TEXT("Turned 30 deg"));
	UStaticMesh* Mirrored30Mesh = GetActorMesh(TEXT("Mirrored turned 30 deg"));
	UStaticMesh* Deep40Mesh = GetActorMesh(TEXT("Deep turned 40 deg"));

	TestNotNull(TEXT("Reference has StaticMesh"), RefMesh);
	TestNotNull(TEXT("Aligned block has StaticMesh"), AlignedMesh);
	TestNotNull(TEXT("Turned 30 deg has StaticMesh"), Turned30Mesh);
	TestNotNull(TEXT("Mirrored turned 30 deg has StaticMesh"), Mirrored30Mesh);
	TestNotNull(TEXT("Deep turned 40 deg has StaticMesh"), Deep40Mesh);

	const int32 StaticMeshAssetCountPass1 = CountStaticMeshesUnderPath(BaseContentPath);
	TestEqual(TEXT("skewed.skp creates 4 Static Mesh assets on first import"), StaticMeshAssetCountPass1, 4);

	if (RefMesh && AlignedMesh && Turned30Mesh && Mirrored30Mesh && Deep40Mesh)
	{
		TestTrue(TEXT("Reference and Aligned block share base Block mesh"), RefMesh == AlignedMesh);
		TestEqual(TEXT("Base mesh name == 'Block'"), RefMesh->GetName(), TEXT("Block"));
		TestTrue(TEXT("Turned 30 deg uses a skewed variant distinct from Block"), Turned30Mesh != RefMesh);
		TestTrue(TEXT("Deep turned 40 deg uses its own skewed variant"), Deep40Mesh != RefMesh && Deep40Mesh != Turned30Mesh);
		TestTrue(
			TEXT("Mirrored turned 30 deg uses its own skewed variant"),
			Mirrored30Mesh != RefMesh && Mirrored30Mesh != Turned30Mesh && Mirrored30Mesh != Deep40Mesh);
	}

	// Verify skewed actors keep their real SketchUp rotation (not zeroed to identity):
	auto CheckRelativeYawDeg = [&](const TCHAR* Label, double ExpectedYawDeg)
	{
		AActor* Actor = ActorsByLabel.FindRef(Label);
		TestNotNull(FString::Printf(TEXT("Found actor '%s' for rotation check"), Label), Actor);
		if (Actor && Actor->GetRootComponent())
		{
			const double ActualYaw = Actor->GetRootComponent()->GetRelativeRotation().Yaw;
			TestTrue(
				FString::Printf(TEXT("'%s' keeps relative Yaw %.2f deg (actual %.2f deg)"), Label, ExpectedYawDeg, ActualYaw),
				FMath::IsNearlyEqual(FMath::FindDeltaAngleDegrees(ActualYaw, ExpectedYawDeg), 0.0, 0.1));
		}
	};
	CheckRelativeYawDeg(TEXT("Turned 30 deg"), -30.0);
	CheckRelativeYawDeg(TEXT("Deep turned 40 deg"), -25.0);
	CheckRelativeYawDeg(TEXT("Mirrored turned 30 deg"), -30.0);

	// Verify exact world-placed vertex bounding box matches tests/expected/skewed.json within 0.1 cm,
	// AND verify every placed triangle's world normal aligns with outward vertex normals (no inside-out faces):
	FBox PlacedWorldBounds(ForceInit);
	int32 TotalPlacedTriangles = 0;
	int32 AlignedPlacedTriangles = 0;

	for (AActor* Actor : SpawnedActors)
	{
		AStaticMeshActor* MeshActor = Cast<AStaticMeshActor>(Actor);
		if (!MeshActor)
		{
			continue;
		}
		UStaticMeshComponent* Comp = MeshActor->GetStaticMeshComponent();
		UStaticMesh* Mesh = Comp ? Comp->GetStaticMesh() : nullptr;
		if (!Comp || !Mesh)
		{
			continue;
		}
		Comp->UpdateComponentToWorld();
		const FTransform CompToWorld = Comp->GetComponentTransform();
		const FMatrix WorldMat = CompToWorld.ToMatrixWithScale();
		const FMatrix NormalMat = WorldMat.Inverse().GetTransposed();
		const bool bMirrored = CompToWorld.GetDeterminant() < 0.0;

		if (const FMeshDescription* MeshDesc = Mesh->GetMeshDescription(0))
		{
			FStaticMeshConstAttributes Attrs(*MeshDesc);
			const TVertexAttributesConstRef<FVector3f> Positions = Attrs.GetVertexPositions();
			const TVertexInstanceAttributesConstRef<FVector3f> Normals = Attrs.GetVertexInstanceNormals();

			for (const FVertexID VID : MeshDesc->Vertices().GetElementIDs())
			{
				PlacedWorldBounds += CompToWorld.TransformPosition(FVector(Positions[VID]));
			}

			for (const FTriangleID TID : MeshDesc->Triangles().GetElementIDs())
			{
				const TArrayView<const FVertexInstanceID> TriVIs = MeshDesc->GetTriangleVertexInstances(TID);
				const FVector P0 = CompToWorld.TransformPosition(FVector(Positions[MeshDesc->GetVertexInstanceVertex(TriVIs[0])]));
				const FVector P1 = CompToWorld.TransformPosition(FVector(Positions[MeshDesc->GetVertexInstanceVertex(TriVIs[1])]));
				const FVector P2 = CompToWorld.TransformPosition(FVector(Positions[MeshDesc->GetVertexInstanceVertex(TriVIs[2])]));

				FVector GeoNormal = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
				if (bMirrored)
				{
					GeoNormal = -GeoNormal;
				}

				const FVector LocalVN(Normals[TriVIs[0]]);
				const FVector WorldVN = NormalMat.TransformVector(LocalVN).GetSafeNormal();
				++TotalPlacedTriangles;
				if (FVector::DotProduct(GeoNormal, WorldVN) > 0.999)
				{
					++AlignedPlacedTriangles;
				}
			}
		}
	}

	TestEqual(TEXT("skewed.skp total placed triangles == 60 (5 x 12)"), TotalPlacedTriangles, 60);
	TestEqual(TEXT("skewed.skp all 60 world-placed triangles have outward aligned normals"), AlignedPlacedTriangles, 60);

	const TSharedPtr<FJsonObject> BoundsCm = ExpectedRoot->GetObjectField(TEXT("bounds"))->GetObjectField(TEXT("unreal_cm"));
	const TArray<TSharedPtr<FJsonValue>>& ExpMin = BoundsCm->GetArrayField(TEXT("min"));
	const TArray<TSharedPtr<FJsonValue>>& ExpMax = BoundsCm->GetArrayField(TEXT("max"));
	const FVector ExpectedMin(ExpMin[0]->AsNumber(), ExpMin[1]->AsNumber(), ExpMin[2]->AsNumber());
	const FVector ExpectedMax(ExpMax[0]->AsNumber(), ExpMax[1]->AsNumber(), ExpMax[2]->AsNumber());

	TestTrue(
		FString::Printf(TEXT("skewed.skp world bounds.min (%s) matches expected (%s)"), *PlacedWorldBounds.Min.ToString(), *ExpectedMin.ToString()),
		FVector::Dist(PlacedWorldBounds.Min, ExpectedMin) <= 0.1);
	TestTrue(
		FString::Printf(TEXT("skewed.skp world bounds.max (%s) matches expected (%s)"), *PlacedWorldBounds.Max.ToString(), *ExpectedMax.ToString()),
		FVector::Dist(PlacedWorldBounds.Max, ExpectedMax) <= 0.1);

	// Reimporting skewed.skp into the same level keeps 11 actors AND the exact same Static Mesh asset count (no duplicates):
	{
		UE::Interchange::FScopedSourceData ScopedSource2(SkpPath);
		FImportAssetParameters Params2;
		Params2.bIsAutomated = true;
		Params2.bReplaceExisting = true;
		Params2.ImportLevel = EditorWorld->PersistentLevel;
		TestTrue(
			TEXT("skewed.skp second ImportScene into same level succeeded"),
			UInterchangeManager::GetInterchangeManager().ImportScene(BaseContentPath, ScopedSource2.GetSourceData(), Params2));
		const TArray<AActor*> AfterReimportActors = CollectNewlySpawnedActors(EditorWorld, BeforeActors);
		TestEqual(TEXT("skewed.skp reimport keeps 14 actors (no duplicates)"), AfterReimportActors.Num(), 14);
		const int32 StaticMeshAssetCountPass2 = CountStaticMeshesUnderPath(BaseContentPath);
		TestEqual(
			TEXT("skewed.skp reimport keeps exact same Static Mesh asset count (4, no duplicates)"),
			StaticMeshAssetCountPass2,
			StaticMeshAssetCountPass1);
		CheckRelativeYawDeg(TEXT("Turned 30 deg"), -30.0);
		CheckRelativeYawDeg(TEXT("Deep turned 40 deg"), -25.0);
		CheckRelativeYawDeg(TEXT("Mirrored turned 30 deg"), -30.0);
	}

	return true;
}
