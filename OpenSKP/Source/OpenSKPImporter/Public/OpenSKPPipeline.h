// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#pragma once

#include "CoreMinimal.h"
#include "InterchangeGenericAssetsPipeline.h"
#include "InterchangeGenericScenesPipeline.h"
#include "UObject/WeakObjectPtrTemplates.h"

#include "OpenSKPPipeline.generated.h"

class AActor;
class UInterchangeSceneImportAsset;
class ULevel;
class UMaterialInstanceConstant;

/**
 * Dedicated Interchange assets pipeline for SketchUp (.skp) imports.
 * Locks the geometry-preserving settings of D-18 (SPEC section 3) and places
 * imported assets under <file>/StaticMeshes/, Materials/, and Textures/ (SPEC section 8).
 */
UCLASS(BlueprintType, editinlinenew)
class OPENSKPIMPORTER_API UOpenSKPPipeline : public UInterchangeGenericAssetsPipeline
{
	GENERATED_BODY()

public:
	UOpenSKPPipeline();

	/** Applies and locks the D-18 geometry and folder rules required by SPEC sections 3, 5, and 8. */
	void ApplyFixedSettings();

	virtual void PostLoad() override;
	virtual void PreDialogCleanup(const FName PipelineStackName) override;
	virtual void AdjustSettingsForContext(const FInterchangePipelineContextParams& ContextParams) override;

protected:
	/** Applies the D-18 geometry, material-instance, and texture invariants shared by import and reimport. */
	void ApplyFixedImportRules();

	bool IsReimportPipelineExecution() const;
	bool IsSingleAssetReimportExecution() const;

	virtual void ExecutePipeline(
		UInterchangeBaseNodeContainer* InBaseNodeContainer,
		const TArray<UInterchangeSourceData*>& InSourceDatas,
		const FString& ContentBasePath) override;

	virtual void ExecutePostImportPipeline(
		const UInterchangeBaseNodeContainer* InBaseNodeContainer,
		const FString& NodeKey,
		UObject* CreatedAsset,
		bool bIsAReimport) override;

private:
	TMap<FString, TArray<TWeakObjectPtr<UMaterialInstanceConstant>>> PendingTextureBindingsByTranslatedUid;
};

/**
 * Dedicated Interchange level pipeline for SketchUp (.skp) scene imports (Import Into Level).
 * Spawns level actors under one root actor, restores exact SketchUp names (SPEC section 8),
 * applies SketchUp tags as actor Layers and visibility (SPEC section 9), and reconciles
 * existing level actors in place on reimport or repeated Import Into Level (SPEC section 10).
 */
UCLASS(BlueprintType, editinlinenew)
class OPENSKPIMPORTER_API UOpenSKPLevelPipeline : public UInterchangeGenericLevelPipeline
{
	GENERATED_BODY()

public:
	UOpenSKPLevelPipeline();

	/** Import saved SketchUp scenes as Unreal camera actors grouped under a Scenes actor (on by default). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scene", meta = (DisplayName = "Import Cameras"))
	bool bImportCameras = true;

	virtual void AdjustSettingsForContext(const FInterchangePipelineContextParams& ContextParams) override;

protected:
	virtual bool CanExecuteOnAnyThread(EInterchangePipelineTask PipelineTask) override
	{
		return false;
	}

	virtual void ExecutePipeline(
		UInterchangeBaseNodeContainer* InBaseNodeContainer,
		const TArray<UInterchangeSourceData*>& InSourceDatas,
		const FString& ContentBasePath) override;

	virtual void ExecutePostImportPipeline(
		const UInterchangeBaseNodeContainer* InBaseNodeContainer,
		const FString& NodeKey,
		UObject* CreatedAsset,
		bool bIsAReimport) override;

	virtual void ExecutePostBroadcastPipeline(
		const UInterchangeBaseNodeContainer* InBaseNodeContainer,
		const FString& NodeKey,
		UObject* CreatedAsset,
		bool bIsAReimport) override;

private:
	struct FReconcileNodeSpec
	{
		FString PlacementUid;
		FString ParentPlacementUid;
		FString ActorFactoryNodeUid;
		FString MeshFactoryNodeUid;
		bool bHasMesh = false;
		bool bIsCamera = false;
		bool bIsCameraGroupOrNode = false;
		bool bCameraOrthographic = false;
		float CameraFieldOfView = 90.0f;
		float CameraOrthoWidth = 512.0f;
		float CameraAspectRatio = 16.0f / 9.0f;
		FTransform LocalTransform = FTransform::Identity;
		FString ActorLabel;
		FString SketchUpDefinition;
		bool bNameIsGenerated = false;
		FString SketchUpTag;
		bool bHidden = false;
		bool bTagHidden = false;
		bool bAncestorHidden = false;
		bool bEffectiveVisible = true;
		TMap<FString, FString> SketchUpAttributes;
	};

	void ApplyFixedLevelReimportSettings();
	void ResetPendingReconcileState();
	void RunDeferredLevelReconciliation(const UInterchangeBaseNodeContainer* InBaseNodeContainer);

	FString CurrentSceneImportKey;
	bool bDeferToReconciliation = false;
	TArray<FReconcileNodeSpec> PendingReconcileNodes;
	TArray<FSoftObjectPath> PreviousSceneActorPaths;
	TWeakObjectPtr<UInterchangeSceneImportAsset> PendingSceneImportAsset;
	TWeakObjectPtr<ULevel> PendingTargetLevel;
	TWeakObjectPtr<AActor> PendingRootActor;
};
