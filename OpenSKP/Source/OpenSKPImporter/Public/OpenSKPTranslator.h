#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "InterchangeTranslatorBase.h"
#include "Mesh/InterchangeMeshPayload.h"
#include "Mesh/InterchangeMeshPayloadInterface.h"
#include "Templates/SharedPointer.h"

#include "OpenSKPTranslator.generated.h"

class UInterchangeResultsContainer;

namespace openskp_unreal
{
	class LoadedImportPlan;
	struct PlannedMesh;
}

/**
 * Interchange translator for SketchUp (.skp) files.
 * Reads .skp models exclusively through OpenSKPCore's LoadedImportPlan (D-03, D-06)
 * and supplies Static Mesh payloads without recomputing normals or flipping faces (D-09, D-10).
 */
UCLASS(BlueprintType)
class OPENSKPIMPORTER_API UOpenSKPTranslator
	: public UInterchangeTranslatorBase
	, public IInterchangeMeshPayloadInterface
{
	GENERATED_BODY()

public:
	static void PopulateMeshDescriptionFromPlannedMesh(
		const openskp_unreal::PlannedMesh& MeshPlan,
		FMeshDescription& OutMeshDescription,
		UInterchangeResultsContainer* ResultsContainer = nullptr,
		const FString& SourceFilename = FString(),
		int32* OutSkippedTriangles = nullptr);

	// UInterchangeTranslatorBase interface
	virtual EInterchangeTranslatorType GetTranslatorType() const override;
	virtual EInterchangeTranslatorAssetType GetSupportedAssetTypes() const override;
	virtual TArray<FString> GetSupportedFormats() const override;
	virtual bool Translate(UInterchangeBaseNodeContainer& BaseNodeContainer) const override;
	virtual void ReleaseSource() override;
	virtual void ImportFinish() override;

	// IInterchangeMeshPayloadInterface interface
	PRAGMA_DISABLE_DEPRECATION_WARNINGS
	UE_DEPRECATED(5.6, "Use GetMeshPayloadData(const FInterchangeMeshPayLoadKey&, const UE::Interchange::FAttributeStorage&) instead.")
	virtual TOptional<UE::Interchange::FMeshPayloadData> GetMeshPayloadData(
		const FInterchangeMeshPayLoadKey& PayLoadKey,
		const FTransform& MeshGlobalTransform) const override
	{
		UE::Interchange::FAttributeStorage Attributes;
		Attributes.RegisterAttribute(
			UE::Interchange::FAttributeKey{ UE::Interchange::MeshPayload::Attributes::MeshGlobalTransform },
			MeshGlobalTransform);
		return GetMeshPayloadData(PayLoadKey, Attributes);
	}
	PRAGMA_ENABLE_DEPRECATION_WARNINGS

	virtual TOptional<UE::Interchange::FMeshPayloadData> GetMeshPayloadData(
		const FInterchangeMeshPayLoadKey& PayLoadKey,
		const UE::Interchange::FAttributeStorage& PayloadAttributes) const override;

private:
	TSharedPtr<openskp_unreal::LoadedImportPlan, ESPMode::ThreadSafe> EnsurePlanLoaded() const;

	mutable FCriticalSection PlanMutex;
	mutable TSharedPtr<openskp_unreal::LoadedImportPlan, ESPMode::ThreadSafe> CachedPlan;
};
