// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "EditorReimportHandler.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformTime.h"
#include "InterchangeAssetUserData.h"
#include "InterchangeManager.h"
#include "InterchangeSceneImportAsset.h"
#include "InterchangeSourceData.h"
#include "Interfaces/IPluginManager.h"
#include "Layers/Layer.h"
#include "Layers/LayersSubsystem.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"
#include "OpenSKPTranslator.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"

namespace
{
	FString FindLevelReimportRepoFile(const FString& RelativeFromRepoRoot)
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

	bool LoadLevelReimportExpectedJson(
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

	void ClearLevelReimportDirtyPackages(const FString& BaseContentPath)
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

	bool ReadActorMetaString(AActor* Actor, const TCHAR* Key, FString& OutValue)
	{
		if (!IsValid(Actor))
		{
			return false;
		}
		USceneComponent* RootComp = Actor->GetRootComponent();
		if (!RootComp)
		{
			return false;
		}
		const UInterchangeAssetUserData* UserData = RootComp->GetAssetUserData<UInterchangeAssetUserData>();
		if (!UserData)
		{
			return false;
		}
		if (const FString* Found = UserData->MetaData.Find(Key))
		{
			OutValue = *Found;
			return true;
		}
		return false;
	}

	TArray<AActor*> CollectImportedActorsForSceneKey(UWorld* World, const FString& SceneImportKey)
	{
		TArray<AActor*> Result;
		if (!World)
		{
			return Result;
		}
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Actor = *It;
			if (!IsValid(Actor))
			{
				continue;
			}
			FString ActorSceneKey;
			if (ReadActorMetaString(Actor, UOpenSKPTranslator::SceneImportKeyAttributeKey, ActorSceneKey) &&
				ActorSceneKey.Equals(SceneImportKey, ESearchCase::IgnoreCase))
			{
				Result.Add(Actor);
			}
		}
		return Result;
	}

	TMap<FString, AActor*> MapActorsByPlacementUid(const TArray<AActor*>& Actors)
	{
		TMap<FString, AActor*> ByUid;
		for (AActor* Actor : Actors)
		{
			FString PlacementUid;
			if (ReadActorMetaString(Actor, UOpenSKPTranslator::PlacementUidAttributeKey, PlacementUid) &&
				!PlacementUid.IsEmpty())
			{
				ByUid.Add(PlacementUid, Actor);
			}
		}
		return ByUid;
	}

	AActor* FindActorByLabelInList(const TArray<AActor*>& Actors, const TCHAR* Label)
	{
		for (AActor* Actor : Actors)
		{
			if (IsValid(Actor) && Actor->GetActorLabel() == Label)
			{
				return Actor;
			}
		}
		return nullptr;
	}

	AActor* FindRootActorInList(const TArray<AActor*>& Actors)
	{
		for (AActor* Actor : Actors)
		{
			FString PlacementUid;
			if (ReadActorMetaString(Actor, UOpenSKPTranslator::PlacementUidAttributeKey, PlacementUid) &&
				PlacementUid == TEXT("root"))
			{
				return Actor;
			}
		}
		return nullptr;
	}

	UInterchangeSceneImportAsset* FindSceneImportAsset(const FString& BaseContentPath, const FString& ModelFolder)
	{
		const FString AssetName = FString::Printf(TEXT("SceneImport_%s"), *ModelFolder);
		const FString PackagePath = FString::Printf(TEXT("%s/%s/%s"), *BaseContentPath, *ModelFolder, *AssetName);
		const FString ObjectPath = FString::Printf(TEXT("%s.%s"), *PackagePath, *AssetName);
		if (UInterchangeSceneImportAsset* Found = FindObject<UInterchangeSceneImportAsset>(nullptr, *ObjectPath))
		{
			return Found;
		}
		return LoadObject<UInterchangeSceneImportAsset>(nullptr, *ObjectPath);
	}

	FBox ComputePlacedWorldVertexBounds(const TArray<AActor*>& Actors)
	{
		FBox Bounds(ForceInit);
		for (AActor* Actor : Actors)
		{
			AStaticMeshActor* MeshActor = Cast<AStaticMeshActor>(Actor);
			if (!IsValid(MeshActor))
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
			if (const FMeshDescription* MeshDesc = Mesh->GetMeshDescription(0))
			{
				FStaticMeshConstAttributes Attrs(*MeshDesc);
				const TVertexAttributesConstRef<FVector3f> Positions = Attrs.GetVertexPositions();
				for (const FVertexID VID : MeshDesc->Vertices().GetElementIDs())
				{
					Bounds += CompToWorld.TransformPosition(FVector(Positions[VID]));
				}
			}
		}
		return Bounds;
	}

	void VerifyWorldBoundsAgainstExpectedJson(
		FAutomationTestBase& Test,
		const TArray<AActor*>& Actors,
		const TSharedPtr<FJsonObject>& ExpectedRoot,
		const TCHAR* ContextLabel)
	{
		const FBox ActualBounds = ComputePlacedWorldVertexBounds(Actors);
		Test.TestTrue(
			FString::Printf(TEXT("[%s] computed valid placed world bounds"), ContextLabel),
			static_cast<bool>(ActualBounds.IsValid));
		if (!ActualBounds.IsValid || !ExpectedRoot.IsValid())
		{
			return;
		}

		const TSharedPtr<FJsonObject>* BoundsObjPtr = nullptr;
		if (!ExpectedRoot->TryGetObjectField(TEXT("bounds"), BoundsObjPtr) || !BoundsObjPtr || !BoundsObjPtr->IsValid())
		{
			return;
		}
		const TSharedPtr<FJsonObject>* UnrealCmPtr = nullptr;
		if (!(*BoundsObjPtr)->TryGetObjectField(TEXT("unreal_cm"), UnrealCmPtr) || !UnrealCmPtr || !UnrealCmPtr->IsValid())
		{
			return;
		}

		const TArray<TSharedPtr<FJsonValue>>& ExpMin = (*UnrealCmPtr)->GetArrayField(TEXT("min"));
		const TArray<TSharedPtr<FJsonValue>>& ExpMax = (*UnrealCmPtr)->GetArrayField(TEXT("max"));
		if (ExpMin.Num() != 3 || ExpMax.Num() != 3)
		{
			return;
		}

		constexpr double kTolCm = 0.1;
		const FVector ExpectedMin(ExpMin[0]->AsNumber(), ExpMin[1]->AsNumber(), ExpMin[2]->AsNumber());
		const FVector ExpectedMax(ExpMax[0]->AsNumber(), ExpMax[1]->AsNumber(), ExpMax[2]->AsNumber());
		Test.TestTrue(
			FString::Printf(
				TEXT("[%s] bounds.min (%s) matches expected (%s)"),
				ContextLabel,
				*ActualBounds.Min.ToString(),
				*ExpectedMin.ToString()),
			FVector::Dist(ActualBounds.Min, ExpectedMin) <= kTolCm);
		Test.TestTrue(
			FString::Printf(
				TEXT("[%s] bounds.max (%s) matches expected (%s)"),
				ContextLabel,
				*ActualBounds.Max.ToString(),
				*ExpectedMax.ToString()),
			FVector::Dist(ActualBounds.Max, ExpectedMax) <= kTolCm);
	}

	int32 CountImportedAssetClass(const FString& FolderPath, UClass* AssetClass)
	{
		FAssetRegistryModule& AssetRegistryModule =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		TArray<FAssetData> Assets;
		AssetRegistryModule.Get().GetAssetsByPath(FName(*FolderPath), Assets, /*bRecursive=*/true);
		int32 Count = 0;
		for (const FAssetData& Data : Assets)
		{
			if (UObject* Obj = Data.GetAsset())
			{
				if (Obj->IsA(AssetClass))
				{
					++Count;
				}
			}
		}
		return Count;
	}

	bool CopyTestSkpFile(const FString& SrcPath, const FString& DstPath)
	{
		IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
		PlatformFile.CreateDirectoryTree(*FPaths::GetPath(DstPath));
		return PlatformFile.CopyFile(*DstPath, *SrcPath);
	}

	void CleanupLevelActorsAndLayers(
		UWorld* World,
		const TArray<AActor*>& ActorsToDestroy,
		const TSet<FName>& PreExistingLayers,
		const FString& BaseContentPath)
	{
		if (World)
		{
			for (AActor* Actor : ActorsToDestroy)
			{
				if (IsValid(Actor))
				{
					World->EditorDestroyActor(Actor, /*bShouldModifyLevel=*/false);
				}
			}
		}
		if (GEditor)
		{
			if (ULayersSubsystem* LayersSub = GEditor->GetEditorSubsystem<ULayersSubsystem>())
			{
				TArray<FName> CurrentLayers;
				LayersSub->AddAllLayerNamesTo(CurrentLayers);
				for (const FName& LayerName : CurrentLayers)
				{
					if (!PreExistingLayers.Contains(LayerName))
					{
						LayersSub->DeleteLayer(LayerName);
					}
				}
			}
		}
		ClearLevelReimportDirtyPackages(BaseContentPath);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPReimportGardenStudioLevelTwiceTest,
	"OpenSKP.Reimport.GardenStudioLevelTwiceNoDuplicateActors",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPReimportGardenStudioLevelTwiceTest::RunTest(const FString& Parameters)
{
	TestNotNull(TEXT("GEditor is valid"), GEditor);
	if (!GEditor)
	{
		return false;
	}

	struct FGardenVariant
	{
		const TCHAR* ModelStem;
		const TCHAR* ModelRelPath;
		const TCHAR* JsonRelPath;
	};

	const FGardenVariant Variants[] = {
		{ TEXT("garden_studio"), TEXT("tests/models/garden_studio.skp"), TEXT("tests/expected/garden_studio.json") },
		{ TEXT("garden_studio_su2017"), TEXT("tests/models/garden_studio_su2017.skp"), TEXT("tests/expected/garden_studio_su2017.json") },
		{ TEXT("garden_studio_su2025"), TEXT("tests/models/garden_studio_su2025.skp"), TEXT("tests/expected/garden_studio_su2025.json") },
	};

	for (const FGardenVariant& Variant : Variants)
	{
		const FString SkpPath = FindLevelReimportRepoFile(Variant.ModelRelPath);
		const FString JsonPath = FindLevelReimportRepoFile(Variant.JsonRelPath);
		TestFalse(FString::Printf(TEXT("Located %s"), Variant.ModelRelPath), SkpPath.IsEmpty());
		TestFalse(FString::Printf(TEXT("Located %s"), Variant.JsonRelPath), JsonPath.IsEmpty());
		if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
		{
			return false;
		}

		TSharedPtr<FJsonObject> ExpectedRoot;
		if (!LoadLevelReimportExpectedJson(*this, JsonPath, ExpectedRoot))
		{
			return false;
		}

		UWorld* EditorWorld = UEditorLoadingAndSavingUtils::LoadMap(TEXT("/Engine/Maps/Templates/Template_Default"));
		if (!EditorWorld)
		{
			EditorWorld = GEditor->GetEditorWorldContext().World();
		}
		TestNotNull(TEXT("EditorWorld loaded"), EditorWorld);
		if (!EditorWorld)
		{
			return false;
		}

		ULayersSubsystem* LayersSub = GEditor->GetEditorSubsystem<ULayersSubsystem>();
		TArray<FName> PreLayerList;
		if (LayersSub)
		{
			LayersSub->AddAllLayerNamesTo(PreLayerList);
		}
		const TSet<FName> PreExistingLayers(PreLayerList);

		const FString BaseContentPath = FString::Printf(TEXT("/Game/OpenSKPTests/LevelReimport_%s"), Variant.ModelStem);
		const FString SceneKey = FString::Printf(
			TEXT("%s/%s/SceneImport_%s"),
			*BaseContentPath,
			Variant.ModelStem,
			Variant.ModelStem);

		ON_SCOPE_EXIT
		{
			CleanupLevelActorsAndLayers(
				EditorWorld,
				CollectImportedActorsForSceneKey(EditorWorld, SceneKey),
				PreExistingLayers,
				BaseContentPath);
		};

		// 1. First File -> Import Into Level...
		{
			UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
			FImportAssetParameters Params;
			Params.bIsAutomated = true;
			Params.bReplaceExisting = true;
			Params.ImportLevel = EditorWorld->PersistentLevel;

			const double StartSec = FPlatformTime::Seconds();
			const bool bOk = UInterchangeManager::GetInterchangeManager().ImportScene(
				BaseContentPath,
				ScopedSource.GetSourceData(),
				Params);
			const double ElapsedSec = FPlatformTime::Seconds() - StartSec;
			AddInfo(FString::Printf(TEXT("%s.skp ImportScene #1 completed in %.3f s"), Variant.ModelStem, ElapsedSec));
			TestTrue(FString::Printf(TEXT("[%s] ImportScene #1 succeeded"), Variant.ModelStem), bOk);
		}

		const TArray<AActor*> ActorsAfterFirst = CollectImportedActorsForSceneKey(EditorWorld, SceneKey);
		const TMap<FString, AActor*> MapAfterFirst = MapActorsByPlacementUid(ActorsAfterFirst);
		TestEqual(
			FString::Printf(TEXT("[%s] ImportScene #1 actor count == 105 (1 root + 99 placed + Scenes + 4 cameras)"), Variant.ModelStem),
			ActorsAfterFirst.Num(),
			105);
		TestEqual(
			FString::Printf(TEXT("[%s] ImportScene #1 unique placement UIDs == 105"), Variant.ModelStem),
			MapAfterFirst.Num(),
			105);
		VerifyWorldBoundsAgainstExpectedJson(*this, ActorsAfterFirst, ExpectedRoot, Variant.ModelStem);

		// 2. Second File -> Import Into Level... into the SAME level (must keep 99 placed parts, not 198!):
		{
			UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
			FImportAssetParameters Params;
			Params.bIsAutomated = true;
			Params.bReplaceExisting = true;
			Params.ImportLevel = EditorWorld->PersistentLevel;

			const double StartSec = FPlatformTime::Seconds();
			const bool bOk = UInterchangeManager::GetInterchangeManager().ImportScene(
				BaseContentPath,
				ScopedSource.GetSourceData(),
				Params);
			const double ElapsedSec = FPlatformTime::Seconds() - StartSec;
			AddInfo(FString::Printf(TEXT("%s.skp ImportScene #2 (same level) completed in %.3f s"), Variant.ModelStem, ElapsedSec));
			TestTrue(FString::Printf(TEXT("[%s] ImportScene #2 succeeded"), Variant.ModelStem), bOk);
		}

		const TArray<AActor*> ActorsAfterSecond = CollectImportedActorsForSceneKey(EditorWorld, SceneKey);
		const TMap<FString, AActor*> MapAfterSecond = MapActorsByPlacementUid(ActorsAfterSecond);
		TestEqual(
			FString::Printf(TEXT("[%s] ImportScene #2 keeps 105 actors (99 placed + Scenes + 4 cameras, no duplicates)"), Variant.ModelStem),
			ActorsAfterSecond.Num(),
			105);
		for (const TPair<FString, AActor*>& Pair : MapAfterFirst)
		{
			TestTrue(
				FString::Printf(TEXT("[%s] ImportScene #2 reused actor in place for '%s'"), Variant.ModelStem, *Pair.Key),
				MapAfterSecond.FindRef(Pair.Key) == Pair.Value);
		}
		VerifyWorldBoundsAgainstExpectedJson(*this, ActorsAfterSecond, ExpectedRoot, Variant.ModelStem);

		// 3. Reimport via SceneImport_<model> -> Reimport (FReimportManager):
		UInterchangeSceneImportAsset* SceneImportAsset = FindSceneImportAsset(BaseContentPath, Variant.ModelStem);
		TestNotNull(FString::Printf(TEXT("[%s] found SceneImport_%s"), Variant.ModelStem, Variant.ModelStem), SceneImportAsset);
		FReimportManager* ReimportMgr = FReimportManager::Instance();
		if (SceneImportAsset && ReimportMgr)
		{
			const double StartSec = FPlatformTime::Seconds();
			const bool bReimported = ReimportMgr->Reimport(
				SceneImportAsset,
				/*bAskForNewFileIfMissing=*/false,
				/*bShowNotification=*/false,
				/*PreferredReimportFile=*/TEXT(""),
				/*SpecifiedReimportHandler=*/nullptr,
				/*SourceFileIndex=*/INDEX_NONE,
				/*bForceNewFile=*/false,
				/*bAutomated=*/true);
			const double ElapsedSec = FPlatformTime::Seconds() - StartSec;
			AddInfo(FString::Printf(TEXT("%s.skp SceneImport Reimport completed in %.3f s"), Variant.ModelStem, ElapsedSec));
			TestTrue(FString::Printf(TEXT("[%s] SceneImport Reimport succeeded"), Variant.ModelStem), bReimported);

			const TArray<AActor*> ActorsAfterThird = CollectImportedActorsForSceneKey(EditorWorld, SceneKey);
			const TMap<FString, AActor*> MapAfterThird = MapActorsByPlacementUid(ActorsAfterThird);
			TestEqual(
				FString::Printf(TEXT("[%s] SceneImport Reimport keeps 105 actors"), Variant.ModelStem),
				ActorsAfterThird.Num(),
				105);
			for (const TPair<FString, AActor*>& Pair : MapAfterFirst)
			{
				TestTrue(
					FString::Printf(TEXT("[%s] SceneImport Reimport reused actor in place for '%s'"), Variant.ModelStem, *Pair.Key),
					MapAfterThird.FindRef(Pair.Key) == Pair.Value);
			}
			VerifyWorldBoundsAgainstExpectedJson(*this, ActorsAfterThird, ExpectedRoot, Variant.ModelStem);
		}

		// Verify zero duplicate StaticMesh, MaterialInstance, or Texture2D assets:
		const FString ModelFolder = FString::Printf(TEXT("%s/%s"), *BaseContentPath, Variant.ModelStem);
		TestEqual(
			FString::Printf(TEXT("[%s] StaticMesh count stays 13"), Variant.ModelStem),
			CountImportedAssetClass(ModelFolder, UStaticMesh::StaticClass()),
			13);
		TestEqual(
			FString::Printf(TEXT("[%s] MaterialInstance count stays 18"), Variant.ModelStem),
			CountImportedAssetClass(ModelFolder, UMaterialInstanceConstant::StaticClass()),
			18);
		TestEqual(
			FString::Printf(TEXT("[%s] Texture2D count stays 4"), Variant.ModelStem),
			CountImportedAssetClass(ModelFolder, UTexture2D::StaticClass()),
			4);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPReimportLevelUpdates2021AndClassicTest,
	"OpenSKP.Reimport.LevelUpdates2021AndClassic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPReimportLevelUpdates2021AndClassicTest::RunTest(const FString& Parameters)
{
	TestNotNull(TEXT("GEditor is valid"), GEditor);
	if (!GEditor)
	{
		return false;
	}

	UMaterialInterface* CustomOverrideMat = LoadObject<UMaterialInterface>(
		nullptr,
		TEXT("/OpenSKP/Materials/M_OpenSKP_Opaque.M_OpenSKP_Opaque"));
	TestNotNull(TEXT("Loaded custom override material /OpenSKP/Materials/M_OpenSKP_Opaque"), CustomOverrideMat);
	if (!CustomOverrideMat)
	{
		return false;
	}

	struct FReimportCase
	{
		const TCHAR* CaseName;
		const TCHAR* BeforeRelPath;
		const TCHAR* AfterRelPath;
		const TCHAR* BeforeJsonRelPath;
		const TCHAR* AfterJsonRelPath;
		bool bUseSceneImportReimport;
	};

	const FReimportCase Cases[] = {
		{
			TEXT("2021_ImportIntoLevel"),
			TEXT("tests/models/reimport_before_2021.skp"),
			TEXT("tests/models/reimport_after_2021.skp"),
			TEXT("tests/expected/reimport_before_2021.json"),
			TEXT("tests/expected/reimport_after_2021.json"),
			false
		},
		{
			TEXT("2021_SceneImportReimport"),
			TEXT("tests/models/reimport_before_2021.skp"),
			TEXT("tests/models/reimport_after_2021.skp"),
			TEXT("tests/expected/reimport_before_2021.json"),
			TEXT("tests/expected/reimport_after_2021.json"),
			true
		},
		{
			TEXT("Classic_ImportIntoLevel"),
			TEXT("tests/models/reimport_before_classic.skp"),
			TEXT("tests/models/reimport_after_classic.skp"),
			TEXT("tests/expected/reimport_before_classic.json"),
			TEXT("tests/expected/reimport_after_classic.json"),
			false
		},
		{
			TEXT("Classic_SceneImportReimport"),
			TEXT("tests/models/reimport_before_classic.skp"),
			TEXT("tests/models/reimport_after_classic.skp"),
			TEXT("tests/expected/reimport_before_classic.json"),
			TEXT("tests/expected/reimport_after_classic.json"),
			true
		},
	};

	const FString TempDir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OpenSKPReimportTestTemp")));

	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, /*RequireExists=*/false, /*Tree=*/true);
	};

	for (const FReimportCase& Case : Cases)
	{
		const FString BeforePath = FindLevelReimportRepoFile(Case.BeforeRelPath);
		const FString AfterPath = FindLevelReimportRepoFile(Case.AfterRelPath);
		const FString BeforeJsonPath = FindLevelReimportRepoFile(Case.BeforeJsonRelPath);
		const FString AfterJsonPath = FindLevelReimportRepoFile(Case.AfterJsonRelPath);
		TestFalse(FString::Printf(TEXT("[%s] located before .skp"), Case.CaseName), BeforePath.IsEmpty());
		TestFalse(FString::Printf(TEXT("[%s] located after .skp"), Case.CaseName), AfterPath.IsEmpty());
		if (BeforePath.IsEmpty() || AfterPath.IsEmpty() || BeforeJsonPath.IsEmpty() || AfterJsonPath.IsEmpty())
		{
			return false;
		}

		TSharedPtr<FJsonObject> BeforeJson;
		TSharedPtr<FJsonObject> AfterJson;
		if (!LoadLevelReimportExpectedJson(*this, BeforeJsonPath, BeforeJson) ||
			!LoadLevelReimportExpectedJson(*this, AfterJsonPath, AfterJson))
		{
			return false;
		}

		const FString WorkingModelStem = FString::Printf(TEXT("work_%s"), Case.CaseName);
		const FString WorkingSkpPath = FPaths::Combine(TempDir, WorkingModelStem + TEXT(".skp"));
		TestTrue(
			FString::Printf(TEXT("[%s] copied before .skp to temp path"), Case.CaseName),
			CopyTestSkpFile(BeforePath, WorkingSkpPath));

		UWorld* EditorWorld = UEditorLoadingAndSavingUtils::LoadMap(TEXT("/Engine/Maps/Templates/Template_Default"));
		if (!EditorWorld)
		{
			EditorWorld = GEditor->GetEditorWorldContext().World();
		}
		TestNotNull(TEXT("EditorWorld loaded"), EditorWorld);
		if (!EditorWorld)
		{
			return false;
		}

		ULayersSubsystem* LayersSub = GEditor->GetEditorSubsystem<ULayersSubsystem>();
		TArray<FName> PreLayerList;
		if (LayersSub)
		{
			LayersSub->AddAllLayerNamesTo(PreLayerList);
		}
		const TSet<FName> PreExistingLayers(PreLayerList);

		const FString BaseContentPath = FString::Printf(TEXT("/Game/OpenSKPTests/ReimportCase_%s"), Case.CaseName);
		const FString SceneKey = FString::Printf(
			TEXT("%s/%s/SceneImport_%s"),
			*BaseContentPath,
			*WorkingModelStem,
			*WorkingModelStem);

		TArray<AActor*> UserActorsToClean;
		ON_SCOPE_EXIT
		{
			TArray<AActor*> AllToClean = CollectImportedActorsForSceneKey(EditorWorld, SceneKey);
			AllToClean.Append(UserActorsToClean);
			CleanupLevelActorsAndLayers(EditorWorld, AllToClean, PreExistingLayers, BaseContentPath);
		};

		// 1. Initial import of BEFORE model:
		{
			UE::Interchange::FScopedSourceData ScopedSource(WorkingSkpPath);
			FImportAssetParameters Params;
			Params.bIsAutomated = true;
			Params.bReplaceExisting = true;
			Params.ImportLevel = EditorWorld->PersistentLevel;

			const bool bOk = UInterchangeManager::GetInterchangeManager().ImportScene(
				BaseContentPath,
				ScopedSource.GetSourceData(),
				Params);
			TestTrue(FString::Printf(TEXT("[%s] initial import succeeded"), Case.CaseName), bOk);
		}

		const TArray<AActor*> BeforeActors = CollectImportedActorsForSceneKey(EditorWorld, SceneKey);
		TestEqual(FString::Printf(TEXT("[%s] before actor count == 9 (1 root + 5 parts + Scenes + 2 cameras)"), Case.CaseName), BeforeActors.Num(), 9);
		VerifyWorldBoundsAgainstExpectedJson(*this, BeforeActors, BeforeJson, Case.CaseName);

		AActor* RootActor = FindRootActorInList(BeforeActors);
		AActor* BaseActor = FindActorByLabelInList(BeforeActors, TEXT("Base"));
		AActor* MovingBoxActor = FindActorByLabelInList(BeforeActors, TEXT("Moving box"));
		AActor* ShapingBlockActor = FindActorByLabelInList(BeforeActors, TEXT("Shaping block"));
		AActor* OldNameActor = FindActorByLabelInList(BeforeActors, TEXT("Old name"));
		AActor* ToRemoveActor = FindActorByLabelInList(BeforeActors, TEXT("To remove"));

		TestNotNull(FString::Printf(TEXT("[%s] found root actor"), Case.CaseName), RootActor);
		TestNotNull(FString::Printf(TEXT("[%s] found 'Base'"), Case.CaseName), BaseActor);
		TestNotNull(FString::Printf(TEXT("[%s] found 'Moving box'"), Case.CaseName), MovingBoxActor);
		TestNotNull(FString::Printf(TEXT("[%s] found 'Shaping block'"), Case.CaseName), ShapingBlockActor);
		TestNotNull(FString::Printf(TEXT("[%s] found 'Old name'"), Case.CaseName), OldNameActor);
		TestNotNull(FString::Printf(TEXT("[%s] found 'To remove'"), Case.CaseName), ToRemoveActor);
		if (!RootActor || !BaseActor || !MovingBoxActor || !ShapingBlockActor || !OldNameActor || !ToRemoveActor)
		{
			return false;
		}

		const FTransform BaseFileTransform = BaseActor->GetRootComponent()->GetRelativeTransform();
		const FTransform MovingBoxBeforeTransform = MovingBoxActor->GetRootComponent()->GetRelativeTransform();

		// 2. Apply EVERY Unreal-side edit from SPEC section 10 Table 2 before reimporting:
		FActorSpawnParameters UserSpawnParams;
		UserSpawnParams.OverrideLevel = EditorWorld->PersistentLevel;

		// 2a. User-added actor at level root:
		AActor* UserRootMarker = EditorWorld->SpawnActor<AActor>(AActor::StaticClass(), FVector(900.0, 200.0, 50.0), FRotator::ZeroRotator, UserSpawnParams);
		USceneComponent* UserRootMarkerComp = NewObject<USceneComponent>(UserRootMarker, TEXT("UserMarkerRoot"));
		UserRootMarker->SetRootComponent(UserRootMarkerComp);
		UserRootMarker->AddInstanceComponent(UserRootMarkerComp);
		UserRootMarkerComp->RegisterComponent();
		UserRootMarker->SetActorLocation(FVector(900.0, 200.0, 50.0));
		UserRootMarker->SetActorLabel(TEXT("UserRootMarker"), /*bMarkDirty=*/false);
		UserActorsToClean.Add(UserRootMarker);

		// 2b. User-added actor attached under surviving imported actor ('Base'):
		AActor* UserChildUnderBase = EditorWorld->SpawnActor<AActor>(AActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, UserSpawnParams);
		USceneComponent* UserBaseChildComp = NewObject<USceneComponent>(UserChildUnderBase, TEXT("UserBaseChildRoot"));
		UserChildUnderBase->SetRootComponent(UserBaseChildComp);
		UserChildUnderBase->AddInstanceComponent(UserBaseChildComp);
		UserBaseChildComp->RegisterComponent();
		UserChildUnderBase->AttachToActor(BaseActor, FAttachmentTransformRules::KeepRelativeTransform);
		UserChildUnderBase->SetActorRelativeLocation(FVector(10.0, 20.0, 30.0));
		UserChildUnderBase->SetActorLabel(TEXT("UserChildUnderBase"), /*bMarkDirty=*/false);
		UserActorsToClean.Add(UserChildUnderBase);

		// 2c. User-added actor attached under the imported actor that will be DELETED ('To remove'):
		AActor* UserChildUnderDeleted = EditorWorld->SpawnActor<AActor>(AActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, UserSpawnParams);
		USceneComponent* UserDeletedChildComp = NewObject<USceneComponent>(UserChildUnderDeleted, TEXT("UserDeletedChildRoot"));
		UserChildUnderDeleted->SetRootComponent(UserDeletedChildComp);
		UserChildUnderDeleted->AddInstanceComponent(UserDeletedChildComp);
		UserDeletedChildComp->RegisterComponent();
		UserChildUnderDeleted->AttachToActor(ToRemoveActor, FAttachmentTransformRules::KeepRelativeTransform);
		UserChildUnderDeleted->SetActorRelativeLocation(FVector(15.0, 25.0, 35.0));
		UserChildUnderDeleted->SetActorLabel(TEXT("UserChildUnderDeleted"), /*bMarkDirty=*/false);
		const FVector UserChildUnderDeletedWorldPos = UserChildUnderDeleted->GetActorLocation();
		UserActorsToClean.Add(UserChildUnderDeleted);

		// 2d. User-added component on an imported actor ('Moving box'):
		UPointLightComponent* UserLightComp = NewObject<UPointLightComponent>(MovingBoxActor, TEXT("UserAddedLight"));
		UserLightComp->SetupAttachment(MovingBoxActor->GetRootComponent());
		MovingBoxActor->AddInstanceComponent(UserLightComp);
		UserLightComp->RegisterComponent();
		UserLightComp->SetIntensity(2500.0f);

		// 2e. User material override on imported actors ('Base' and 'Moving box'):
		if (AStaticMeshActor* BaseSMA = Cast<AStaticMeshActor>(BaseActor))
		{
			BaseSMA->GetStaticMeshComponent()->SetMaterial(0, CustomOverrideMat);
		}
		if (AStaticMeshActor* MovingSMA = Cast<AStaticMeshActor>(MovingBoxActor))
		{
			MovingSMA->GetStaticMeshComponent()->SetMaterial(0, CustomOverrideMat);
		}

		// 2f. Move an imported actor in Unreal ('Base') -> must snap back to the file on reimport:
		BaseActor->GetRootComponent()->SetMobility(EComponentMobility::Movable);
		BaseActor->SetActorRelativeLocation(BaseFileTransform.GetLocation() + FVector(200.0, 300.0, 50.0));
		BaseActor->GetRootComponent()->SetMobility(EComponentMobility::Static);

		// 3. Overwrite working .skp on disk with AFTER model and reimport!
		TestTrue(
			FString::Printf(TEXT("[%s] overwrote working .skp with after model"), Case.CaseName),
			CopyTestSkpFile(AfterPath, WorkingSkpPath));

		if (Case.bUseSceneImportReimport)
		{
			UInterchangeSceneImportAsset* SceneImportAsset = FindSceneImportAsset(BaseContentPath, WorkingModelStem);
			TestNotNull(FString::Printf(TEXT("[%s] found SceneImport asset"), Case.CaseName), SceneImportAsset);
			FReimportManager* ReimportMgr = FReimportManager::Instance();
			if (!SceneImportAsset || !ReimportMgr)
			{
				return false;
			}
			const bool bReimported = ReimportMgr->Reimport(
				SceneImportAsset,
				/*bAskForNewFileIfMissing=*/false,
				/*bShowNotification=*/false,
				/*PreferredReimportFile=*/TEXT(""),
				/*SpecifiedReimportHandler=*/nullptr,
				/*SourceFileIndex=*/INDEX_NONE,
				/*bForceNewFile=*/false,
				/*bAutomated=*/true);
			TestTrue(FString::Printf(TEXT("[%s] SceneImport Reimport succeeded"), Case.CaseName), bReimported);
		}
		else
		{
			UE::Interchange::FScopedSourceData ScopedSource(WorkingSkpPath);
			FImportAssetParameters Params;
			Params.bIsAutomated = true;
			Params.bReplaceExisting = true;
			Params.ImportLevel = EditorWorld->PersistentLevel;

			const bool bOk = UInterchangeManager::GetInterchangeManager().ImportScene(
				BaseContentPath,
				ScopedSource.GetSourceData(),
				Params);
			TestTrue(FString::Printf(TEXT("[%s] second ImportScene succeeded"), Case.CaseName), bOk);
		}

		// 4. Verify EVERY row of SketchUp Table (SPEC section 10):
		const TArray<AActor*> AfterActors = CollectImportedActorsForSceneKey(EditorWorld, SceneKey);
		TestEqual(
			FString::Printf(TEXT("[%s] after actor count == 9 (1 root + 5 parts + Scenes + 2 cameras, no duplicates)"), Case.CaseName),
			AfterActors.Num(),
			9);
		VerifyWorldBoundsAgainstExpectedJson(*this, AfterActors, AfterJson, Case.CaseName);

		// 4a. Root actor reused in place:
		TestTrue(FString::Printf(TEXT("[%s] root actor reused in place"), Case.CaseName), FindRootActorInList(AfterActors) == RootActor);

		// 4b. 'Base' (unchanged in SketchUp, moved by user in Unreal) -> same actor, snapped back to file transform:
		AActor* AfterBase = FindActorByLabelInList(AfterActors, TEXT("Base"));
		TestTrue(FString::Printf(TEXT("[%s] 'Base' reused same AActor*"), Case.CaseName), AfterBase == BaseActor);
		if (AfterBase)
		{
			const FVector ActualLoc = AfterBase->GetRootComponent()->GetRelativeLocation();
			TestTrue(
				FString::Printf(TEXT("[%s] user-moved 'Base' snapped back to file location (%s vs %s)"),
					Case.CaseName, *ActualLoc.ToString(), *BaseFileTransform.GetLocation().ToString()),
				FVector::Dist(ActualLoc, BaseFileTransform.GetLocation()) <= 0.1);
		}

		// 4c. 'Moving box' (moved & turned in SketchUp) -> same actor gets new transform:
		AActor* AfterMoving = FindActorByLabelInList(AfterActors, TEXT("Moving box"));
		TestTrue(FString::Printf(TEXT("[%s] 'Moving box' reused same AActor*"), Case.CaseName), AfterMoving == MovingBoxActor);
		if (AfterMoving)
		{
			const FTransform AfterTransform = AfterMoving->GetRootComponent()->GetRelativeTransform();
			const FVector DeltaLoc = AfterTransform.GetLocation() - MovingBoxBeforeTransform.GetLocation();
			// SketchUp +0.5 m X, +1.5 m Y, +0.3 m Z -> Unreal (+50, -150, +30) cm:
			TestTrue(
				FString::Printf(TEXT("[%s] 'Moving box' moved by (+50, -150, +30) cm (got %s)"), Case.CaseName, *DeltaLoc.ToString()),
				FVector::Dist(DeltaLoc, FVector(50.0, -150.0, 30.0)) <= 0.2);
			const double AngleDeg = FMath::RadiansToDegrees(
				AfterTransform.GetRotation().AngularDistance(MovingBoxBeforeTransform.GetRotation()));
			TestTrue(
				FString::Printf(TEXT("[%s] 'Moving box' rotated by ~45 deg (got %.2f deg)"), Case.CaseName, AngleDeg),
				FMath::IsNearlyEqual(AngleDeg, 45.0, 0.5));
		}

		// 4d. 'Shaping block' (changed shape in SketchUp) -> same actor, updated Column mesh (20 tris, 2 sections):
		AActor* AfterShaping = FindActorByLabelInList(AfterActors, TEXT("Shaping block"));
		TestTrue(FString::Printf(TEXT("[%s] 'Shaping block' reused same AActor*"), Case.CaseName), AfterShaping == ShapingBlockActor);
		if (AStaticMeshActor* ShapingSMA = Cast<AStaticMeshActor>(AfterShaping))
		{
			UStaticMesh* ColumnMesh = ShapingSMA->GetStaticMeshComponent() ? ShapingSMA->GetStaticMeshComponent()->GetStaticMesh() : nullptr;
			TestNotNull(FString::Printf(TEXT("[%s] 'Shaping block' has StaticMesh"), Case.CaseName), ColumnMesh);
			if (ColumnMesh)
			{
				if (const FMeshDescription* Desc = ColumnMesh->GetMeshDescription(0))
				{
					TestEqual(FString::Printf(TEXT("[%s] 'Column' updated to 20 triangles"), Case.CaseName), Desc->Triangles().Num(), 20);
					TestEqual(FString::Printf(TEXT("[%s] 'Column' updated to 2 polygon groups/sections"), Case.CaseName), Desc->PolygonGroups().Num(), 2);
				}
			}
		}

		// 4e. 'Old name' -> 'New name' (renamed in SketchUp) -> same actor gets new label & metadata:
		AActor* AfterRenamed = FindActorByLabelInList(AfterActors, TEXT("New name"));
		TestTrue(FString::Printf(TEXT("[%s] renamed actor reused same AActor* as 'Old name'"), Case.CaseName), AfterRenamed == OldNameActor);
		TestNull(FString::Printf(TEXT("[%s] no actor remains labelled 'Old name'"), Case.CaseName), FindActorByLabelInList(AfterActors, TEXT("Old name")));
		if (AfterRenamed)
		{
			FString MetaName;
			TestTrue(
				FString::Printf(TEXT("[%s] renamed actor OpenSKP.SketchUpName updated to 'New name'"), Case.CaseName),
				ReadActorMetaString(AfterRenamed, UOpenSKPTranslator::SketchUpNameAttributeKey, MetaName) && MetaName == TEXT("New name"));
		}

		// 4f. 'To remove' (deleted in SketchUp) -> removed, and ONLY that actor removed:
		TestNull(FString::Printf(TEXT("[%s] deleted 'To remove' removed from level"), Case.CaseName), FindActorByLabelInList(AfterActors, TEXT("To remove")));
		TestFalse(FString::Printf(TEXT("[%s] old 'To remove' AActor* is no longer in level"), Case.CaseName), EditorWorld->PersistentLevel->Actors.Contains(ToRemoveActor));

		// 4g. 'Added post' (new in SketchUp) -> spawned under root actor with Post mesh:
		AActor* AddedPost = FindActorByLabelInList(AfterActors, TEXT("Added post"));
		TestNotNull(FString::Printf(TEXT("[%s] new 'Added post' spawned"), Case.CaseName), AddedPost);
		if (AddedPost)
		{
			TestTrue(FString::Printf(TEXT("[%s] 'Added post' attached under root actor"), Case.CaseName), AddedPost->GetAttachParentActor() == RootActor);
			if (AStaticMeshActor* PostSMA = Cast<AStaticMeshActor>(AddedPost))
			{
				UStaticMesh* PostMesh = PostSMA->GetStaticMeshComponent() ? PostSMA->GetStaticMeshComponent()->GetStaticMesh() : nullptr;
				TestNotNull(FString::Printf(TEXT("[%s] 'Added post' references Post StaticMesh"), Case.CaseName), PostMesh);
				if (PostMesh)
				{
					if (const FMeshDescription* PostDesc = PostMesh->GetMeshDescription(0))
					{
						TestEqual(FString::Printf(TEXT("[%s] 'Added post' mesh has 12 triangles"), Case.CaseName), PostDesc->Triangles().Num(), 12);
					}
				}
			}
		}

		// 5. Verify EVERY row of Unreal Table (SPEC section 10):
		// 5a. User-added actors stay (root, under surviving imported actor, AND under deleted imported actor):
		TestTrue(
			FString::Printf(TEXT("[%s] user-added root actor stayed in level"), Case.CaseName),
			IsValid(UserRootMarker) && EditorWorld->PersistentLevel->Actors.Contains(UserRootMarker));
		TestTrue(
			FString::Printf(TEXT("[%s] user-added child under 'Base' stayed attached to 'Base'"), Case.CaseName),
			IsValid(UserChildUnderBase) && UserChildUnderBase->GetAttachParentActor() == BaseActor);
		TestTrue(
			FString::Printf(TEXT("[%s] user-added child under deleted 'To remove' stayed in level"), Case.CaseName),
			IsValid(UserChildUnderDeleted) && EditorWorld->PersistentLevel->Actors.Contains(UserChildUnderDeleted));
		if (IsValid(UserChildUnderDeleted))
		{
			TestTrue(
				FString::Printf(TEXT("[%s] user-added child under deleted actor kept world position"), Case.CaseName),
				FVector::Dist(UserChildUnderDeleted->GetActorLocation(), UserChildUnderDeletedWorldPos) <= 0.1);
		}

		// 5b. User-added component on imported actor stayed:
		TestTrue(
			FString::Printf(TEXT("[%s] user-added UPointLightComponent stayed on 'Moving box'"), Case.CaseName),
			IsValid(UserLightComp) && MovingBoxActor->GetComponents().Contains(UserLightComp) &&
			FMath::IsNearlyEqual(UserLightComp->Intensity, 2500.0f, 0.1f));

		// 5c. User material overrides on imported actors stayed:
		if (AStaticMeshActor* BaseSMA = Cast<AStaticMeshActor>(BaseActor))
		{
			TestTrue(
				FString::Printf(TEXT("[%s] user material override stayed on 'Base'"), Case.CaseName),
				BaseSMA->GetStaticMeshComponent()->GetMaterial(0) == CustomOverrideMat);
		}
		if (AStaticMeshActor* MovingSMA = Cast<AStaticMeshActor>(MovingBoxActor))
		{
			TestTrue(
				FString::Printf(TEXT("[%s] user material override stayed on 'Moving box'"), Case.CaseName),
				MovingSMA->GetStaticMeshComponent()->GetMaterial(0) == CustomOverrideMat);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPReimportTagsAndVisibilityTest,
	"OpenSKP.Reimport.TagsAndVisibilityFollowFile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPReimportTagsAndVisibilityTest::RunTest(const FString& Parameters)
{
	TestNotNull(TEXT("GEditor is valid"), GEditor);
	if (!GEditor)
	{
		return false;
	}

	const FString SkpPath = FindLevelReimportRepoFile(TEXT("tests/models/hidden_tags.skp"));
	TestFalse(TEXT("Located tests/models/hidden_tags.skp"), SkpPath.IsEmpty());
	if (SkpPath.IsEmpty())
	{
		return false;
	}

	UWorld* EditorWorld = UEditorLoadingAndSavingUtils::LoadMap(TEXT("/Engine/Maps/Templates/Template_Default"));
	if (!EditorWorld)
	{
		EditorWorld = GEditor->GetEditorWorldContext().World();
	}
	ULayersSubsystem* LayersSub = GEditor->GetEditorSubsystem<ULayersSubsystem>();
	TestNotNull(TEXT("EditorWorld loaded"), EditorWorld);
	TestNotNull(TEXT("ULayersSubsystem valid"), LayersSub);
	if (!EditorWorld || !LayersSub)
	{
		return false;
	}

	TArray<FName> PreLayerList;
	LayersSub->AddAllLayerNamesTo(PreLayerList);
	const TSet<FName> PreExistingLayers(PreLayerList);

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/ReimportTagsFollow");
	const FString SceneKey = TEXT("/Game/OpenSKPTests/ReimportTagsFollow/hidden_tags/SceneImport_hidden_tags");

	ON_SCOPE_EXIT
	{
		CleanupLevelActorsAndLayers(
			EditorWorld,
			CollectImportedActorsForSceneKey(EditorWorld, SceneKey),
			PreExistingLayers,
			BaseContentPath);
	};

	// 1. Initial import of hidden_tags.skp:
	{
		UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
		FImportAssetParameters Params;
		Params.bIsAutomated = true;
		Params.bReplaceExisting = true;
		Params.ImportLevel = EditorWorld->PersistentLevel;
		TestTrue(
			TEXT("Initial hidden_tags ImportScene succeeded"),
			UInterchangeManager::GetInterchangeManager().ImportScene(BaseContentPath, ScopedSource.GetSourceData(), Params));
	}

	const TArray<AActor*> InitialActors = CollectImportedActorsForSceneKey(EditorWorld, SceneKey);
	TestEqual(TEXT("Initial hidden_tags actor count == 14 (1 root + 10 parts + Scenes + 2 cameras)"), InitialActors.Num(), 14);

	AActor* VisibleCrate = FindActorByLabelInList(InitialActors, TEXT("Visible crate"));
	AActor* HiddenCrate = FindActorByLabelInList(InitialActors, TEXT("Hidden crate"));
	AActor* SwitchedOffCrate = FindActorByLabelInList(InitialActors, TEXT("Crate on a switched-off tag"));
	AActor* PlantOne = FindActorByLabelInList(InitialActors, TEXT("Plant one"));
	TestNotNull(TEXT("Found 'Visible crate'"), VisibleCrate);
	TestNotNull(TEXT("Found 'Hidden crate'"), HiddenCrate);
	TestNotNull(TEXT("Found 'Crate on a switched-off tag'"), SwitchedOffCrate);
	TestNotNull(TEXT("Found 'Plant one'"), PlantOne);
	if (!VisibleCrate || !HiddenCrate || !SwitchedOffCrate || !PlantOne)
	{
		return false;
	}

	// Simulate tag changes and hidden/shown transitions prior to reimport:
	// - Visible crate: had previous SketchUp tag "OldTag" + user layer "UserCustomLayer" + hidden -> must move to "Furniture", keep "UserCustomLayer", drop "OldTag", and become shown.
	const FName OldTagLayer(TEXT("OldTag"));
	const FName UserLayer(TEXT("UserCustomLayer"));
	LayersSub->RemoveActorFromLayer(VisibleCrate, FName(TEXT("Furniture")));
	VisibleCrate->Layers.Remove(FName(TEXT("Furniture")));
	LayersSub->AddActorToLayer(VisibleCrate, OldTagLayer);
	LayersSub->AddActorToLayer(VisibleCrate, UserLayer);
	if (UInterchangeAssetUserData* UD = VisibleCrate->GetRootComponent()->GetAssetUserData<UInterchangeAssetUserData>())
	{
		UD->MetaData.Add(UOpenSKPTranslator::SketchUpTagAttributeKey, TEXT("OldTag"));
	}
	VisibleCrate->bHiddenEd = true;
	VisibleCrate->SetIsTemporarilyHiddenInEditor(true);
	VisibleCrate->SetActorHiddenInGame(true);

	// - Plant one: had previous SketchUp tag "Switched off" -> must move back to "Plants", drop "Switched off", and become shown.
	LayersSub->RemoveActorFromLayer(PlantOne, FName(TEXT("Plants")));
	PlantOne->Layers.Remove(FName(TEXT("Plants")));
	LayersSub->AddActorToLayer(PlantOne, FName(TEXT("Switched off")));
	if (UInterchangeAssetUserData* UD = PlantOne->GetRootComponent()->GetAssetUserData<UInterchangeAssetUserData>())
	{
		UD->MetaData.Add(UOpenSKPTranslator::SketchUpTagAttributeKey, TEXT("Switched off"));
	}
	PlantOne->SetActorHiddenInGame(true);

	// - Hidden crate: shown before reimport -> must become hidden again in editor & game.
	HiddenCrate->bHiddenEd = false;
	HiddenCrate->SetIsTemporarilyHiddenInEditor(false);
	HiddenCrate->SetActorHiddenInGame(false);

	// - Crate on a switched-off tag: tag layer switched ON and actor shown in game -> must follow file and switch OFF again.
	LayersSub->SetLayerVisibility(FName(TEXT("Switched off")), true);
	SwitchedOffCrate->SetActorHiddenInGame(false);

	// 2. Reimport hidden_tags.skp into the same level:
	{
		UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
		FImportAssetParameters Params;
		Params.bIsAutomated = true;
		Params.bReplaceExisting = true;
		Params.ImportLevel = EditorWorld->PersistentLevel;
		TestTrue(
			TEXT("Reimport hidden_tags ImportScene succeeded"),
			UInterchangeManager::GetInterchangeManager().ImportScene(BaseContentPath, ScopedSource.GetSourceData(), Params));
	}

	const TArray<AActor*> AfterActors = CollectImportedActorsForSceneKey(EditorWorld, SceneKey);
	TestEqual(TEXT("Reimport hidden_tags keeps 14 actors"), AfterActors.Num(), 14);

	// Verify tag change, user layer preservation, and hidden->shown:
	TestTrue(TEXT("'Visible crate' moved to SketchUp tag 'Furniture'"), VisibleCrate->Layers.Contains(FName(TEXT("Furniture"))));
	TestFalse(TEXT("'Visible crate' removed previous SketchUp tag 'OldTag'"), VisibleCrate->Layers.Contains(OldTagLayer));
	TestTrue(TEXT("'Visible crate' preserved unrelated user layer 'UserCustomLayer'"), VisibleCrate->Layers.Contains(UserLayer));
	TestFalse(TEXT("'Visible crate' shown in editor after reimport"), VisibleCrate->IsHiddenEd());
	TestFalse(TEXT("'Visible crate' shown in game after reimport"), VisibleCrate->IsHidden());

	// Verify switched-off tag -> visible tag transition:
	TestTrue(TEXT("'Plant one' moved to SketchUp tag 'Plants'"), PlantOne->Layers.Contains(FName(TEXT("Plants"))));
	TestFalse(TEXT("'Plant one' removed previous SketchUp tag 'Switched off'"), PlantOne->Layers.Contains(FName(TEXT("Switched off"))));
	TestFalse(TEXT("'Plant one' shown in editor after moving off switched-off tag"), PlantOne->IsHiddenEd());
	TestFalse(TEXT("'Plant one' shown in game after moving off switched-off tag"), PlantOne->IsHidden());

	// Verify shown -> hidden instance transition:
	TestTrue(TEXT("'Hidden crate' hidden in editor again after reimport"), HiddenCrate->IsHiddenEd());
	TestTrue(TEXT("'Hidden crate' bHiddenEd == true again after reimport"), HiddenCrate->IsHiddenEdAtStartup());
	TestTrue(TEXT("'Hidden crate' hidden in game again after reimport"), HiddenCrate->IsHidden());

	// Verify visible tag -> switched-off tag transition:
	if (ULayer* SwitchedOffLayer = LayersSub->GetLayer(FName(TEXT("Switched off"))))
	{
		TestFalse(TEXT("ULayer 'Switched off' switched back off after reimport"), SwitchedOffLayer->IsVisible());
	}
	TestTrue(TEXT("'Crate on a switched-off tag' hidden in editor again after reimport"), SwitchedOffCrate->IsHiddenEd());
	TestTrue(TEXT("'Crate on a switched-off tag' hidden in game again after reimport"), SwitchedOffCrate->IsHidden());

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPReimportSaveReloadAndSingleUndoTest,
	"OpenSKP.Reimport.SaveReloadAndSingleUndo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPReimportSaveReloadAndSingleUndoTest::RunTest(const FString& Parameters)
{
	TestNotNull(TEXT("GEditor is valid"), GEditor);
	if (!GEditor)
	{
		return false;
	}

	const FString BeforePath = FindLevelReimportRepoFile(TEXT("tests/models/reimport_before_2021.skp"));
	const FString AfterPath = FindLevelReimportRepoFile(TEXT("tests/models/reimport_after_2021.skp"));
	TestFalse(TEXT("Located reimport_before_2021.skp"), BeforePath.IsEmpty());
	TestFalse(TEXT("Located reimport_after_2021.skp"), AfterPath.IsEmpty());
	if (BeforePath.IsEmpty() || AfterPath.IsEmpty())
	{
		return false;
	}

	UMaterialInterface* CustomOverrideMat = LoadObject<UMaterialInterface>(
		nullptr,
		TEXT("/OpenSKP/Materials/M_OpenSKP_Opaque.M_OpenSKP_Opaque"));
	TestNotNull(TEXT("Loaded custom override material"), CustomOverrideMat);
	if (!CustomOverrideMat)
	{
		return false;
	}

	const FString TempDir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OpenSKPReimportSaveReloadTemp")));
	const FString WorkingModelStem = TEXT("save_reload_model");
	const FString WorkingSkpPath = FPaths::Combine(TempDir, WorkingModelStem + TEXT(".skp"));
	TestTrue(TEXT("Copied before model to temp .skp"), CopyTestSkpFile(BeforePath, WorkingSkpPath));

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/ReimportSaveReloadAssets");
	const FString SceneKey = FString::Printf(
		TEXT("%s/%s/SceneImport_%s"),
		*BaseContentPath,
		*WorkingModelStem,
		*WorkingModelStem);
	const FString SavedMapAssetPath = TEXT("/Game/OpenSKPTests/ReimportSaveReloadMap");
	const FString SavedMapDiskFilename =
		FPackageName::LongPackageNameToFilename(SavedMapAssetPath, FPackageName::GetMapPackageExtension());
	const FString SavedAssetsDiskDir =
		FPackageName::LongPackageNameToFilename(BaseContentPath);

	ON_SCOPE_EXIT
	{
		UEditorLoadingAndSavingUtils::NewBlankMap(/*bSaveExistingMap=*/false);
		ClearLevelReimportDirtyPackages(BaseContentPath);
		IFileManager::Get().Delete(*SavedMapDiskFilename, /*RequireExists=*/false, /*EvenReadOnly=*/true, /*Quiet=*/true);
		IFileManager::Get().DeleteDirectory(*SavedAssetsDiskDir, /*RequireExists=*/false, /*Tree=*/true);
		IFileManager::Get().DeleteDirectory(*TempDir, /*RequireExists=*/false, /*Tree=*/true);
	};

	// 1. Create a fresh classic map, import BEFORE model, add user edits, and save the map:
	UWorld* ImportWorld = UEditorLoadingAndSavingUtils::LoadMap(TEXT("/Engine/Maps/Templates/Template_Default"));
	TestNotNull(TEXT("Loaded Template_Default for save+reload test"), ImportWorld);
	if (!ImportWorld)
	{
		return false;
	}

	{
		UE::Interchange::FScopedSourceData ScopedSource(WorkingSkpPath);
		FImportAssetParameters Params;
		Params.bIsAutomated = true;
		Params.bReplaceExisting = true;
		Params.ImportLevel = ImportWorld->PersistentLevel;
		TestTrue(
			TEXT("Initial import before SaveMap succeeded"),
			UInterchangeManager::GetInterchangeManager().ImportScene(BaseContentPath, ScopedSource.GetSourceData(), Params));
	}

	const TArray<AActor*> InitialActors = CollectImportedActorsForSceneKey(ImportWorld, SceneKey);
	TestEqual(TEXT("Pre-save actor count == 9 (1 root + 5 parts + Scenes + 2 cameras)"), InitialActors.Num(), 9);

	AActor* PreSaveBase = FindActorByLabelInList(InitialActors, TEXT("Base"));
	AActor* PreSaveMoving = FindActorByLabelInList(InitialActors, TEXT("Moving box"));
	AActor* PreSaveToRemove = FindActorByLabelInList(InitialActors, TEXT("To remove"));
	TestNotNull(TEXT("Pre-save 'Base' exists"), PreSaveBase);
	TestNotNull(TEXT("Pre-save 'Moving box' exists"), PreSaveMoving);
	TestNotNull(TEXT("Pre-save 'To remove' exists"), PreSaveToRemove);
	if (!PreSaveBase || !PreSaveMoving || !PreSaveToRemove)
	{
		return false;
	}

	const FVector BaseFileLoc = PreSaveBase->GetRootComponent()->GetRelativeLocation();
	const FVector BaseUserMovedLoc = BaseFileLoc + FVector(200.0, 300.0, 50.0);
	const FVector MovingBoxBeforeLoc = PreSaveMoving->GetRootComponent()->GetRelativeLocation();

	// Add user material override, user-moved transform on Base, and user child under To remove:
	if (AStaticMeshActor* BaseSMA = Cast<AStaticMeshActor>(PreSaveBase))
	{
		BaseSMA->GetStaticMeshComponent()->SetMaterial(0, CustomOverrideMat);
	}
	PreSaveBase->GetRootComponent()->SetMobility(EComponentMobility::Movable);
	PreSaveBase->SetActorRelativeLocation(BaseUserMovedLoc);
	PreSaveBase->GetRootComponent()->SetMobility(EComponentMobility::Static);

	FActorSpawnParameters UserSpawnParams;
	UserSpawnParams.OverrideLevel = ImportWorld->PersistentLevel;
	AActor* PreSaveUserChild = ImportWorld->SpawnActor<AActor>(AActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, UserSpawnParams);
	USceneComponent* PreSaveUserChildComp = NewObject<USceneComponent>(PreSaveUserChild, TEXT("SavedUserChildRoot"), RF_Transactional);
	PreSaveUserChild->SetRootComponent(PreSaveUserChildComp);
	PreSaveUserChild->AddInstanceComponent(PreSaveUserChildComp);
	PreSaveUserChildComp->RegisterComponent();
	PreSaveUserChild->AttachToActor(PreSaveToRemove, FAttachmentTransformRules::KeepRelativeTransform);
	PreSaveUserChild->SetActorRelativeLocation(FVector(12.0, 18.0, 24.0));
	PreSaveUserChild->SetActorLabel(TEXT("SavedUserChild"), /*bMarkDirty=*/false);

	// Save the map AND the imported packages (like Save All in Unreal):
	TestTrue(TEXT("SaveMap succeeded"), UEditorLoadingAndSavingUtils::SaveMap(ImportWorld, SavedMapAssetPath));
	TestTrue(TEXT("Saved .umap exists on disk"), FPaths::FileExists(SavedMapDiskFilename));

	// 2. Unload the level completely and reload it from disk:
	UWorld* BlankWorld = UEditorLoadingAndSavingUtils::NewBlankMap(/*bSaveExistingMap=*/false);
	TestNotNull(TEXT("Unloaded saved level into blank map"), BlankWorld);
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);

	UWorld* ReloadedWorld = UEditorLoadingAndSavingUtils::LoadMap(SavedMapAssetPath);
	TestNotNull(TEXT("Reloaded saved level from disk"), ReloadedWorld);
	if (!ReloadedWorld)
	{
		return false;
	}

	const TArray<AActor*> ReloadedBefore = CollectImportedActorsForSceneKey(ReloadedWorld, SceneKey);
	TestEqual(TEXT("Reloaded level has all 9 imported actors before reimport"), ReloadedBefore.Num(), 9);
	AActor* ReloadedBase = FindActorByLabelInList(ReloadedBefore, TEXT("Base"));
	AActor* ReloadedMoving = FindActorByLabelInList(ReloadedBefore, TEXT("Moving box"));
	AActor* ReloadedOldName = FindActorByLabelInList(ReloadedBefore, TEXT("Old name"));
	AActor* ReloadedToRemove = FindActorByLabelInList(ReloadedBefore, TEXT("To remove"));
	AActor* ReloadedUserChild = nullptr;
	for (TActorIterator<AActor> It(ReloadedWorld); It; ++It)
	{
		if (IsValid(*It) && (*It)->GetActorLabel() == TEXT("SavedUserChild"))
		{
			ReloadedUserChild = *It;
			break;
		}
	}
	TestNotNull(TEXT("Reloaded 'Base' found"), ReloadedBase);
	TestNotNull(TEXT("Reloaded 'Moving box' found"), ReloadedMoving);
	TestNotNull(TEXT("Reloaded 'Old name' found"), ReloadedOldName);
	TestNotNull(TEXT("Reloaded 'To remove' found"), ReloadedToRemove);
	TestNotNull(TEXT("Reloaded 'SavedUserChild' found"), ReloadedUserChild);
	if (!ReloadedBase || !ReloadedMoving || !ReloadedOldName || !ReloadedToRemove || !ReloadedUserChild)
	{
		return false;
	}

	// 3. Overwrite .skp with AFTER model, reset Undo history, and reimport into the RELOADED level:
	TestTrue(TEXT("Overwrote working .skp with after model"), CopyTestSkpFile(AfterPath, WorkingSkpPath));

	if (GEditor->Trans)
	{
		GEditor->Trans->Reset(NSLOCTEXT("OpenSKPTests", "ResetBeforeReimport", "Reset before reimport undo test"));
	}
	const int32 QueueBefore = GEditor->Trans ? GEditor->Trans->GetQueueLength() : 0;

	{
		UE::Interchange::FScopedSourceData ScopedSource(WorkingSkpPath);
		FImportAssetParameters Params;
		Params.bIsAutomated = true;
		Params.bReplaceExisting = true;
		Params.ImportLevel = ReloadedWorld->PersistentLevel;
		TestTrue(
			TEXT("Reimport into reloaded level succeeded"),
			UInterchangeManager::GetInterchangeManager().ImportScene(BaseContentPath, ScopedSource.GetSourceData(), Params));
	}

	// Verify updates took effect in place on the reloaded level:
	const TArray<AActor*> ReloadedAfter = CollectImportedActorsForSceneKey(ReloadedWorld, SceneKey);
	TestEqual(TEXT("Reloaded level has 9 imported actors after reimport"), ReloadedAfter.Num(), 9);
	TestTrue(TEXT("Reloaded 'Base' reused same AActor*"), FindActorByLabelInList(ReloadedAfter, TEXT("Base")) == ReloadedBase);
	TestTrue(
		TEXT("Reloaded 'Base' snapped back to file location"),
		FVector::Dist(ReloadedBase->GetRootComponent()->GetRelativeLocation(), BaseFileLoc) <= 0.1);
	if (AStaticMeshActor* BaseSMA = Cast<AStaticMeshActor>(ReloadedBase))
	{
		TestTrue(
			TEXT("Reloaded 'Base' kept user material override after save+reload+reimport"),
			BaseSMA->GetStaticMeshComponent()->GetMaterial(0) == CustomOverrideMat);
	}
	TestTrue(
		TEXT("Reloaded 'Moving box' moved by (+50, -150, +30) cm"),
		FVector::Dist(ReloadedMoving->GetRootComponent()->GetRelativeLocation() - MovingBoxBeforeLoc, FVector(50.0, -150.0, 30.0)) <= 0.2);
	TestTrue(
		TEXT("Reloaded 'Old name' renamed in place to 'New name'"),
		FindActorByLabelInList(ReloadedAfter, TEXT("New name")) == ReloadedOldName);
	TestNull(TEXT("Reloaded 'To remove' deleted"), FindActorByLabelInList(ReloadedAfter, TEXT("To remove")));
	TestNotNull(TEXT("Reloaded 'Added post' added"), FindActorByLabelInList(ReloadedAfter, TEXT("Added post")));
	TestTrue(
		TEXT("Reloaded 'SavedUserChild' survived deletion of 'To remove'"),
		IsValid(ReloadedUserChild) && ReloadedWorld->PersistentLevel->Actors.Contains(ReloadedUserChild));

	// 4. Verify ONE Undo step brings the entire level back (SPEC section 10):
	if (GEditor->Trans)
	{
		const int32 QueueAfter = GEditor->Trans->GetQueueLength();
		TestEqual(
			TEXT("Reimport recorded exactly 1 Undo transaction on the level"),
			QueueAfter - QueueBefore,
			1);
	}
	TestTrue(
		TEXT("GEditor->Trans->CanUndo() is true after reimport"),
		GEditor->Trans != nullptr && GEditor->Trans->CanUndo());
	TestTrue(TEXT("Single GEditor->UndoTransaction() succeeded"), GEditor->UndoTransaction(/*bCanRedo=*/true));

	const TArray<AActor*> AfterSingleUndo = CollectImportedActorsForSceneKey(ReloadedWorld, SceneKey);
	TestEqual(TEXT("After ONE Undo, imported actor count is 9"), AfterSingleUndo.Num(), 9);
	TestNotNull(TEXT("After ONE Undo, deleted 'To remove' is restored"), FindActorByLabelInList(AfterSingleUndo, TEXT("To remove")));
	TestNull(TEXT("After ONE Undo, newly spawned 'Added post' is removed"), FindActorByLabelInList(AfterSingleUndo, TEXT("Added post")));
	TestTrue(
		TEXT("After ONE Undo, renamed actor label reverted to 'Old name'"),
		FindActorByLabelInList(AfterSingleUndo, TEXT("Old name")) == ReloadedOldName);
	TestTrue(
		TEXT("After ONE Undo, 'Moving box' reverted to pre-reimport location"),
		FVector::Dist(ReloadedMoving->GetRootComponent()->GetRelativeLocation(), MovingBoxBeforeLoc) <= 0.1);
	TestTrue(
		TEXT("After ONE Undo, 'Base' reverted to user-moved location"),
		FVector::Dist(ReloadedBase->GetRootComponent()->GetRelativeLocation(), BaseUserMovedLoc) <= 0.1);
	TestTrue(
		TEXT("After ONE Undo, 'SavedUserChild' reattached under restored 'To remove'"),
		IsValid(ReloadedUserChild) && ReloadedUserChild->GetAttachParentActor() == FindActorByLabelInList(AfterSingleUndo, TEXT("To remove")));

	return true;
}
