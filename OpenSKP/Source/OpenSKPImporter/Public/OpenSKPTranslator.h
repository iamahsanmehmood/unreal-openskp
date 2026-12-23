// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "InterchangeTranslatorBase.h"
#include "Mesh/InterchangeMeshPayload.h"
#include "Mesh/InterchangeMeshPayloadInterface.h"
#include "Templates/SharedPointer.h"
#include "Texture/InterchangeTexturePayloadData.h"
#include "Texture/InterchangeTexturePayloadInterface.h"

#include "OpenSKPTranslator.generated.h"

class UInterchangeResultsContainer;

namespace openskp_unreal
{
	struct ImportPlan;
	class LoadedImportPlan;
	struct PlannedMesh;
}

/**
 * Interchange translator for SketchUp (.skp) files.
 * Reads .skp models exclusively through OpenSKPCore's LoadedImportPlan (D-03, D-06)
 * and supplies Static Mesh and Texture2D payloads in memory (D-08, D-09, D-10).
 */
UCLASS(BlueprintType)
class OPENSKPIMPORTER_API UOpenSKPTranslator
	: public UInterchangeTranslatorBase
	, public IInterchangeMeshPayloadInterface
	, public IInterchangeTexturePayloadInterface
{
	GENERATED_BODY()

public:
	static constexpr const TCHAR* SketchUpNameAttributeKey = TEXT("OpenSKP.SketchUpName");
	static constexpr const TCHAR* SketchUpDefinitionAttributeKey = TEXT("OpenSKP.SketchUpDefinition");
	static constexpr const TCHAR* SketchUpNameIsGeneratedAttributeKey = TEXT("OpenSKP.NameIsGenerated");
	static constexpr const TCHAR* SketchUpTagAttributeKey = TEXT("OpenSKP.SketchUpTag");
	static constexpr const TCHAR* SketchUpHiddenAttributeKey = TEXT("OpenSKP.SketchUpHidden");
	static constexpr const TCHAR* SketchUpTagHiddenAttributeKey = TEXT("OpenSKP.SketchUpTagHidden");
	static constexpr const TCHAR* SketchUpAncestorHiddenAttributeKey = TEXT("OpenSKP.AncestorHidden");
	static constexpr const TCHAR* EffectiveVisibleAttributeKey = TEXT("OpenSKP.EffectiveVisible");
	static constexpr const TCHAR* PlacementUidAttributeKey = TEXT("OpenSKP.PlacementUid");
	static constexpr const TCHAR* SceneImportKeyAttributeKey = TEXT("OpenSKP.SceneImportKey");
	static constexpr const TCHAR* IsCameraNodeAttributeKey = TEXT("OpenSKP.IsCameraNode");

	static void PopulateMeshDescriptionFromPlannedMesh(
		const openskp_unreal::PlannedMesh& MeshPlan,
		FMeshDescription& OutMeshDescription,
		UInterchangeResultsContainer* ResultsContainer = nullptr,
		const FString& SourceFilename = FString(),
		int32* OutSkippedTriangles = nullptr);

	static TOptional<UE::Interchange::FImportImage> DecodeTexturePayloadFromPlan(
		const openskp_unreal::ImportPlan& Plan,
		std::size_t TexIdx,
		UInterchangeResultsContainer* ResultsContainer = nullptr,
		const FString& SourceFilename = FString());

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

	// IInterchangeTexturePayloadInterface interface
	virtual TOptional<UE::Interchange::FImportImage> GetTexturePayloadData(
		const FString& PayloadKey,
		TOptional<FString>& AlternateTexturePath) const override;

private:
	TSharedPtr<openskp_unreal::LoadedImportPlan, ESPMode::ThreadSafe> EnsurePlanLoaded() const;

	mutable FCriticalSection PlanMutex;
	mutable TSharedPtr<openskp_unreal::LoadedImportPlan, ESPMode::ThreadSafe> CachedPlan;
};
