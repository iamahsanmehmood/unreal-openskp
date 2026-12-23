// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "InterchangeManager.h"
#include "InterchangeSourceData.h"
#include "MeshDescription.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "OpenSKPPipeline.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	FString FindCamerasTestRepoFile(const FString& RelativePath)
	{
		TArray<FString> Candidates;
		Candidates.Add(FPaths::Combine(FPaths::ProjectPluginsDir(), TEXT("OpenSKP"), TEXT(".."), RelativePath));
		Candidates.Add(FPaths::Combine(FPaths::ProjectDir(), TEXT(".."), TEXT(".."), RelativePath));
		Candidates.Add(FPaths::Combine(FPaths::ProjectDir(), RelativePath));
		for (const FString& Candidate : Candidates)
		{
			const FString Full = FPaths::ConvertRelativePathToFull(Candidate);
			if (FPaths::FileExists(Full))
			{
				return Full;
			}
		}
		return FString();
	}

	bool LoadCamerasExpectedJson(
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

	TSet<AActor*> SnapshotCameraTestWorldActors(UWorld* World)
	{
		TSet<AActor*> Result;
		if (!World)
		{
			return Result;
		}
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (AActor* Actor = *It)
			{
				Result.Add(Actor);
			}
		}
		return Result;
	}

	TArray<AActor*> CollectCameraTestSpawnedActors(UWorld* World, const TSet<AActor*>& PreExisting)
	{
		TArray<AActor*> Spawned;
		if (!World)
		{
			return Spawned;
		}
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Actor = *It;
			if (IsValid(Actor) && !PreExisting.Contains(Actor))
			{
				Spawned.Add(Actor);
			}
		}
		return Spawned;
	}

	void ClearCameraTestDirtyPackages(const FString& BaseContentPath)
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

	double AngleDegreesBetween(const FVector& A, const FVector& B)
	{
		const FVector NA = A.GetSafeNormal();
		const FVector NB = B.GetSafeNormal();
		const double Dot = FMath::Clamp(FVector::DotProduct(NA, NB), -1.0, 1.0);
		return FMath::RadiansToDegrees(FMath::Acos(Dot));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPCamerasGardenStudioTest,
	"OpenSKP.Cameras.GardenStudioScenesAndContentBrowser",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPCamerasGardenStudioTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindCamerasTestRepoFile(TEXT("tests/models/garden_studio.skp"));
	const FString JsonPath = FindCamerasTestRepoFile(TEXT("tests/expected/garden_studio.json"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/garden_studio.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	TSharedPtr<FJsonObject> ExpectedRoot;
	if (!LoadCamerasExpectedJson(*this, JsonPath, ExpectedRoot))
	{
		return false;
	}

	UWorld* EditorWorld = (GEditor != nullptr) ? GEditor->GetEditorWorldContext().World() : nullptr;
	TestNotNull(TEXT("Editor world is valid"), EditorWorld);
	if (!EditorWorld)
	{
		return false;
	}

	// 1. D-19: Content Browser import creates NO camera actors, NO Scenes actor, and NO camera assets.
	{
		const FString AssetOnlyPath = TEXT("/Game/OpenSKPTests/CamerasGardenAssetOnly");
		const TSet<AActor*> BeforeAssetImport = SnapshotCameraTestWorldActors(EditorWorld);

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

		const TArray<AActor*> SpawnedByContentBrowser = CollectCameraTestSpawnedActors(EditorWorld, BeforeAssetImport);
		TestEqual(TEXT("D-19: Content Browser import spawns 0 actors (no cameras)"), SpawnedByContentBrowser.Num(), 0);
		ClearCameraTestDirtyPackages(AssetOnlyPath);
	}

	// 2. Import Into Level: spawns "Scenes" under root "garden_studio" with 4 ACameraActors
	// matching tests/expected/garden_studio.json views (Garden, Deck, Inside, Plan).
	const FString SceneContentPath = TEXT("/Game/OpenSKPTests/CamerasGardenScene");
	const TSet<AActor*> PreExisting = SnapshotCameraTestWorldActors(EditorWorld);
	ON_SCOPE_EXIT
	{
		for (AActor* Actor : CollectCameraTestSpawnedActors(EditorWorld, PreExisting))
		{
			if (IsValid(Actor))
			{
				EditorWorld->EditorDestroyActor(Actor, /*bShouldModifyLevel=*/false);
			}
		}
		ClearCameraTestDirtyPackages(SceneContentPath);
	};

	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	Params.ImportLevel = EditorWorld->PersistentLevel;

	TestTrue(
		TEXT("garden_studio.skp ImportScene succeeded"),
		UInterchangeManager::GetInterchangeManager().ImportScene(SceneContentPath, ScopedSource.GetSourceData(), Params));

	const TArray<AActor*> SpawnedActors = CollectCameraTestSpawnedActors(EditorWorld, PreExisting);
	// 1 root + 99 placed parts + 1 "Scenes" + 4 cameras = 105 actors.
	TestEqual(TEXT("garden_studio.skp spawned 105 actors (1 root + 99 parts + Scenes + 4 cameras)"), SpawnedActors.Num(), 105);

	AActor* RootActor = nullptr;
	AActor* ScenesActor = nullptr;
	TArray<ACameraActor*> CameraActors;
	for (AActor* Actor : SpawnedActors)
	{
		if (Actor->GetActorLabel() == TEXT("garden_studio") && Actor->GetAttachParentActor() == nullptr)
		{
			RootActor = Actor;
		}
		else if (Actor->GetActorLabel() == TEXT("Scenes"))
		{
			ScenesActor = Actor;
		}
		if (ACameraActor* Cam = Cast<ACameraActor>(Actor))
		{
			CameraActors.Add(Cam);
		}
	}

	TestNotNull(TEXT("Found root actor 'garden_studio'"), RootActor);
	TestNotNull(TEXT("Found container actor 'Scenes'"), ScenesActor);
	TestEqual(TEXT("Spawned 4 ACameraActor instances for garden_studio"), CameraActors.Num(), 4);
	if (!RootActor || !ScenesActor)
	{
		return false;
	}

	TestTrue(TEXT("'Scenes' is attached directly under root 'garden_studio'"), ScenesActor->GetAttachParentActor() == RootActor);
	TestNull(TEXT("'Scenes' is an empty AActor (not a StaticMeshActor)"), Cast<AStaticMeshActor>(ScenesActor));
	TestEqual(TEXT("'Scenes' has 0 Layers"), ScenesActor->Layers.Num(), 0);

	TMap<FString, ACameraActor*> CamerasByLabel;
	for (ACameraActor* Cam : CameraActors)
	{
		TestTrue(
			FString::Printf(TEXT("Camera '%s' is parented under 'Scenes'"), *Cam->GetActorLabel()),
			Cam->GetAttachParentActor() == ScenesActor);
		TestEqual(
			FString::Printf(TEXT("Camera '%s' has 0 Layers"), *Cam->GetActorLabel()),
			Cam->Layers.Num(),
			0);
		CamerasByLabel.Add(Cam->GetActorLabel(), Cam);
	}

	const TArray<TSharedPtr<FJsonValue>>& ExpectedViews = ExpectedRoot->GetArrayField(TEXT("views"));
	TestEqual(TEXT("Expected views count == 4"), ExpectedViews.Num(), 4);

	for (const TSharedPtr<FJsonValue>& ViewVal : ExpectedViews)
	{
		const TSharedPtr<FJsonObject> ViewObj = ViewVal->AsObject();
		const FString Name = ViewObj->GetStringField(TEXT("name"));
		ACameraActor* CamActor = CamerasByLabel.FindRef(Name);
		TestNotNull(FString::Printf(TEXT("Found ACameraActor labelled '%s'"), *Name), CamActor);
		if (!CamActor)
		{
			continue;
		}

		UCameraComponent* CamComp = CamActor->GetCameraComponent();
		TestNotNull(FString::Printf(TEXT("Camera '%s' has UCameraComponent"), *Name), CamComp);
		if (!CamComp)
		{
			continue;
		}

		const TArray<TSharedPtr<FJsonValue>>& EyeArr = ViewObj->GetArrayField(TEXT("eye_unreal_cm"));
		const TArray<TSharedPtr<FJsonValue>>& TargetArr = ViewObj->GetArrayField(TEXT("target_unreal_cm"));
		const TArray<TSharedPtr<FJsonValue>>& UpArr = ViewObj->GetArrayField(TEXT("up"));
		const FVector ExpectedEye(EyeArr[0]->AsNumber(), EyeArr[1]->AsNumber(), EyeArr[2]->AsNumber());
		const FVector ExpectedTarget(TargetArr[0]->AsNumber(), TargetArr[1]->AsNumber(), TargetArr[2]->AsNumber());
		const FVector ExpectedUp(UpArr[0]->AsNumber(), UpArr[1]->AsNumber(), UpArr[2]->AsNumber());
		const FVector ExpectedFwd = (ExpectedTarget - ExpectedEye).GetSafeNormal();

		const FVector ActualLoc = CamActor->GetActorLocation();
		const double PosErrCm = FVector::Dist(ActualLoc, ExpectedEye);
		TestTrue(
			FString::Printf(TEXT("Camera '%s' location within 0.1 cm (err=%.4f cm)"), *Name, PosErrCm),
			PosErrCm <= 0.1);

		const double FwdErrDeg = AngleDegreesBetween(CamActor->GetActorForwardVector(), ExpectedFwd);
		const double UpErrDeg = AngleDegreesBetween(CamActor->GetActorUpVector(), ExpectedUp);
		TestTrue(
			FString::Printf(TEXT("Camera '%s' forward angle within 0.1 deg (err=%.4f deg)"), *Name, FwdErrDeg),
			FwdErrDeg <= 0.1);
		TestTrue(
			FString::Printf(TEXT("Camera '%s' up angle within 0.1 deg (err=%.4f deg)"), *Name, UpErrDeg),
			UpErrDeg <= 0.1);

		const bool bExpectedParallel = ViewObj->GetBoolField(TEXT("parallel"));
		if (bExpectedParallel)
		{
			TestEqual(
				FString::Printf(TEXT("Camera '%s' is Orthographic"), *Name),
				CamComp->ProjectionMode.GetValue(),
				ECameraProjectionMode::Orthographic);
			const double ExpectedOrthoHeightCm = ViewObj->GetNumberField(TEXT("ortho_height_cm"));
			const double ExpectedOrthoWidthCm = ExpectedOrthoHeightCm * (16.0 / 9.0);
			TestTrue(
				FString::Printf(
					TEXT("Camera '%s' OrthoWidth matches 16:9 height %.3f cm (actual=%.3f, expected=%.3f)"),
					*Name,
					ExpectedOrthoHeightCm,
					CamComp->OrthoWidth,
					ExpectedOrthoWidthCm),
				FMath::IsNearlyEqual(static_cast<double>(CamComp->OrthoWidth), ExpectedOrthoWidthCm, 0.2));
		}
		else
		{
			TestEqual(
				FString::Printf(TEXT("Camera '%s' is Perspective"), *Name),
				CamComp->ProjectionMode.GetValue(),
				ECameraProjectionMode::Perspective);
			const double ExpectedHFov = ViewObj->GetNumberField(TEXT("fov_horizontal_degrees_16_9"));
			TestTrue(
				FString::Printf(
					TEXT("Camera '%s' FieldOfView matches 16:9 horizontal FOV (actual=%.3f, expected=%.3f)"),
					*Name,
					CamComp->FieldOfView,
					ExpectedHFov),
				FMath::IsNearlyEqual(static_cast<double>(CamComp->FieldOfView), ExpectedHFov, 0.1));
		}
	}

	// 3. Verify model bounding box (AStaticMeshActor vertices) does NOT include the cameras
	// (Plan sits at Z = 4000 cm, whereas model max Z is 506.072 cm).
	FBox ModelBounds(ForceInit);
	for (AActor* Actor : SpawnedActors)
	{
		if (AStaticMeshActor* MeshActor = Cast<AStaticMeshActor>(Actor))
		{
			if (UStaticMeshComponent* Comp = MeshActor->GetStaticMeshComponent())
			{
				if (UStaticMesh* Mesh = Comp->GetStaticMesh())
				{
					const FTransform CompToWorld = Comp->GetComponentTransform();
					if (const FMeshDescription* MeshDesc = Mesh->GetMeshDescription(0))
					{
						FStaticMeshConstAttributes Attrs(*MeshDesc);
						const TVertexAttributesConstRef<FVector3f> Positions = Attrs.GetVertexPositions();
						for (const FVertexID VID : MeshDesc->Vertices().GetElementIDs())
						{
							ModelBounds += CompToWorld.TransformPosition(FVector(Positions[VID]));
						}
					}
				}
			}
		}
	}
	const TSharedPtr<FJsonObject> BoundsCm = ExpectedRoot->GetObjectField(TEXT("bounds"))->GetObjectField(TEXT("unreal_cm"));
	const TArray<TSharedPtr<FJsonValue>>& ExpMin = BoundsCm->GetArrayField(TEXT("min"));
	const TArray<TSharedPtr<FJsonValue>>& ExpMax = BoundsCm->GetArrayField(TEXT("max"));
	const FVector ExpectedMin(ExpMin[0]->AsNumber(), ExpMin[1]->AsNumber(), ExpMin[2]->AsNumber());
	const FVector ExpectedMax(ExpMax[0]->AsNumber(), ExpMax[1]->AsNumber(), ExpMax[2]->AsNumber());
	TestTrue(
		TEXT("Model bounding box excludes cameras (min matches expected within 0.1 cm)"),
		FVector::Dist(ModelBounds.Min, ExpectedMin) <= 0.1);
	TestTrue(
		TEXT("Model bounding box excludes cameras (max Z stays ~506.07 cm, not Plan's 4000 cm)"),
		FVector::Dist(ModelBounds.Max, ExpectedMax) <= 0.1);

	// 4. Reimporting into the same level reuses the exact same Scenes + 4 camera actors (no duplicates):
	{
		UE::Interchange::FScopedSourceData ScopedSource2(SkpPath);
		FImportAssetParameters Params2;
		Params2.bIsAutomated = true;
		Params2.bReplaceExisting = true;
		Params2.ImportLevel = EditorWorld->PersistentLevel;
		TestTrue(
			TEXT("garden_studio.skp second ImportScene succeeded"),
			UInterchangeManager::GetInterchangeManager().ImportScene(SceneContentPath, ScopedSource2.GetSourceData(), Params2));

		const TArray<AActor*> AfterReimport = CollectCameraTestSpawnedActors(EditorWorld, PreExisting);
		TestEqual(TEXT("Reimport keeps 105 actors (no duplicate Scenes or cameras)"), AfterReimport.Num(), 105);
		int32 CameraCountAfter = 0;
		for (AActor* Actor : AfterReimport)
		{
			if (ACameraActor* Cam = Cast<ACameraActor>(Actor))
			{
				++CameraCountAfter;
				TestTrue(
					FString::Printf(TEXT("Reimport reused same ACameraActor* for '%s'"), *Cam->GetActorLabel()),
					CamerasByLabel.FindRef(Cam->GetActorLabel()) == Cam);
			}
		}
		TestEqual(TEXT("Reimport keeps exactly 4 ACameraActors"), CameraCountAfter, 4);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPCamerasImportToggleTest,
	"OpenSKP.Cameras.ImportToggleDisabledSkipsCameras",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPCamerasImportToggleTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindCamerasTestRepoFile(TEXT("tests/models/garden_studio.skp"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	if (SkpPath.IsEmpty())
	{
		return false;
	}

	// Default pipeline setting must be ON by default (#13 Done when):
	const UOpenSKPLevelPipeline* DefaultLevelPipeline = GetDefault<UOpenSKPLevelPipeline>();
	TestNotNull(TEXT("UOpenSKPLevelPipeline CDO exists"), DefaultLevelPipeline);
	if (DefaultLevelPipeline)
	{
		TestTrue(TEXT("UOpenSKPLevelPipeline::bImportCameras is true by default"), DefaultLevelPipeline->bImportCameras);
	}

	UWorld* EditorWorld = (GEditor != nullptr) ? GEditor->GetEditorWorldContext().World() : nullptr;
	TestNotNull(TEXT("Editor world is valid"), EditorWorld);
	if (!EditorWorld)
	{
		return false;
	}

	const FString SceneContentPath = TEXT("/Game/OpenSKPTests/CamerasToggleDisabled");
	const TSet<AActor*> PreExisting = SnapshotCameraTestWorldActors(EditorWorld);
	ON_SCOPE_EXIT
	{
		for (AActor* Actor : CollectCameraTestSpawnedActors(EditorWorld, PreExisting))
		{
			if (IsValid(Actor))
			{
				EditorWorld->EditorDestroyActor(Actor, /*bShouldModifyLevel=*/false);
			}
		}
		ClearCameraTestDirtyPackages(SceneContentPath);
	};

	TStrongObjectPtr<UOpenSKPPipeline> AssetsPipeline(NewObject<UOpenSKPPipeline>(GetTransientPackage()));
	TStrongObjectPtr<UOpenSKPLevelPipeline> LevelPipeline(NewObject<UOpenSKPLevelPipeline>(GetTransientPackage()));
	LevelPipeline->bImportCameras = false;

	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	Params.ImportLevel = EditorWorld->PersistentLevel;
	Params.OverridePipelines.Add(FSoftObjectPath(AssetsPipeline.Get()));
	Params.OverridePipelines.Add(FSoftObjectPath(LevelPipeline.Get()));

	TestTrue(
		TEXT("garden_studio.skp ImportScene with bImportCameras=false succeeded"),
		UInterchangeManager::GetInterchangeManager().ImportScene(SceneContentPath, ScopedSource.GetSourceData(), Params));

	const TArray<AActor*> SpawnedActors = CollectCameraTestSpawnedActors(EditorWorld, PreExisting);
	// Only 1 root + 99 placed parts = 100 actors (0 Scenes container, 0 cameras).
	TestEqual(TEXT("bImportCameras=false spawns exactly 100 model actors (no Scenes or cameras)"), SpawnedActors.Num(), 100);

	int32 CameraCount = 0;
	bool bFoundScenesActor = false;
	for (AActor* Actor : SpawnedActors)
	{
		if (Actor->IsA<ACameraActor>())
		{
			++CameraCount;
		}
		if (Actor->GetActorLabel() == TEXT("Scenes"))
		{
			bFoundScenesActor = true;
		}
	}
	TestEqual(TEXT("bImportCameras=false spawns 0 ACameraActors"), CameraCount, 0);
	TestFalse(TEXT("bImportCameras=false spawns no 'Scenes' container actor"), bFoundScenesActor);

	return true;
}
