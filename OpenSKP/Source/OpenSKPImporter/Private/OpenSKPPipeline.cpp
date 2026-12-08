#include "OpenSKPPipeline.h"

#include "InterchangeGenericAssetsPipelineSharedSettings.h"
#include "InterchangeGenericMaterialPipeline.h"
#include "InterchangeGenericMeshPipeline.h"
#include "InterchangeGenericTexturePipeline.h"
#include "InterchangeSourceData.h"
#include "InterchangeTextureFactoryNode.h"
#include "Misc/Paths.h"
#include "Nodes/InterchangeBaseNodeContainer.h"
#include "Nodes/InterchangeFactoryBaseNode.h"
#include "Nodes/InterchangeUserDefinedAttribute.h"
#include "OpenSKPCore/ImportPlan.h"

namespace
{
	FString SanitizedModelFolderName(const TArray<UInterchangeSourceData*>& InSourceDatas)
	{
		for (const UInterchangeSourceData* Source : InSourceDatas)
		{
			if (Source)
			{
				const FString Stem = FPaths::GetBaseFilename(Source->GetFilename());
				if (!Stem.IsEmpty())
				{
					const FTCHARToUTF8 Utf8Stem(*Stem);
					const openskp_unreal::OwnedUtf8String Sanitized = openskp_unreal::SanitizeUnrealAssetNameOwned(
						std::string_view(Utf8Stem.Get(), static_cast<std::size_t>(Utf8Stem.Length())),
						"Model");
					const FUTF8ToTCHAR WideSanitized(Sanitized.c_str(), static_cast<int32>(Sanitized.size()));
					return FString(WideSanitized.Length(), WideSanitized.Get());
				}
			}
		}
		return FString();
	}
}

UOpenSKPPipeline::UOpenSKPPipeline()
{
	PipelineDisplayName = TEXT("OpenSKP Pipeline");
	ApplyFixedSettings();
}

void UOpenSKPPipeline::ApplyFixedSettings()
{
	// Keep each mesh's definition-based asset name even when a file contains a single mesh,
	// and group assets under <file>/StaticMeshes/, Materials/, Textures/ (SPEC sections 5 and 8).
	bUseSourceNameForAsset = false;
	bSceneNameSubFolder = true;
	bAssetTypeSubFolders = true;

	// D-18 fixed geometry settings (SPEC section 3):
	if (CommonMeshesProperties)
	{
		CommonMeshesProperties->bBakeMeshes = false;
		CommonMeshesProperties->bBakePivotMeshes = false;
		CommonMeshesProperties->bRecomputeNormals = false;
		CommonMeshesProperties->bKeepSectionsSeparate = true;
		CommonMeshesProperties->bRemoveDegenerates = false;

		CommonMeshesProperties->FindOrAddPropertyStates(
			GET_MEMBER_NAME_CHECKED(UInterchangeGenericCommonMeshesProperties, bBakeMeshes)).SetPropertyLocked(true);
		CommonMeshesProperties->FindOrAddPropertyStates(
			GET_MEMBER_NAME_CHECKED(UInterchangeGenericCommonMeshesProperties, bRecomputeNormals)).SetPropertyLocked(true);
		CommonMeshesProperties->FindOrAddPropertyStates(
			GET_MEMBER_NAME_CHECKED(UInterchangeGenericCommonMeshesProperties, bKeepSectionsSeparate)).SetPropertyLocked(true);
		CommonMeshesProperties->FindOrAddPropertyStates(
			GET_MEMBER_NAME_CHECKED(UInterchangeGenericCommonMeshesProperties, bRemoveDegenerates)).SetPropertyLocked(true);
	}

	if (MeshPipeline)
	{
		MeshPipeline->bImportStaticMeshes = true;
		MeshPipeline->CombineStaticMeshesBehavior = EInterchangeCombineStaticMeshesBehavior::DoNotCombine;
		MeshPipeline->bBuildNanite = false;
		MeshPipeline->bImportSkeletalMeshes = false;
		MeshPipeline->bImportGeometryCaches = false;

		MeshPipeline->FindOrAddPropertyStates(
			GET_MEMBER_NAME_CHECKED(UInterchangeGenericMeshPipeline, bBuildNanite)).SetPropertyLocked(true);
	}

	if (MaterialPipeline)
	{
		MaterialPipeline->bImportMaterials = true;
		MaterialPipeline->bCreateNewMaterials = true;
		MaterialPipeline->bReuseExistingMaterials = false;
		MaterialPipeline->bIdentifyDuplicateMaterials = false;
		MaterialPipeline->MaterialImport = EInterchangeMaterialImportOption::ImportAsMaterialInstances;
		MaterialPipeline->bCreateMaterialInstanceForParent = false;
		MaterialPipeline->ParentMaterial.Reset();

		MaterialPipeline->FindOrAddPropertyStates(
			GET_MEMBER_NAME_CHECKED(UInterchangeGenericMaterialPipeline, bImportMaterials)).SetPropertyLocked(true);
		MaterialPipeline->FindOrAddPropertyStates(
			GET_MEMBER_NAME_CHECKED(UInterchangeGenericMaterialPipeline, bReuseExistingMaterials)).SetPropertyLocked(true);
		MaterialPipeline->FindOrAddPropertyStates(
			GET_MEMBER_NAME_CHECKED(UInterchangeGenericMaterialPipeline, bIdentifyDuplicateMaterials)).SetPropertyLocked(true);

		if (MaterialPipeline->TexturePipeline)
		{
			MaterialPipeline->TexturePipeline->bImportTextures = true;
			MaterialPipeline->TexturePipeline->bAllowNonPowerOfTwo = true;
			MaterialPipeline->TexturePipeline->bDetectNormalMapTexture = false;

			MaterialPipeline->TexturePipeline->FindOrAddPropertyStates(
				GET_MEMBER_NAME_CHECKED(UInterchangeGenericTexturePipeline, bImportTextures)).SetPropertyLocked(true);
		}
	}

	FindOrAddPropertyStates(
		GET_MEMBER_NAME_CHECKED(UInterchangeGenericAssetsPipeline, bUseSourceNameForAsset)).SetPropertyLocked(true);
	FindOrAddPropertyStates(
		GET_MEMBER_NAME_CHECKED(UInterchangeGenericAssetsPipeline, bSceneNameSubFolder)).SetPropertyLocked(true);
	FindOrAddPropertyStates(
		GET_MEMBER_NAME_CHECKED(UInterchangeGenericAssetsPipeline, bAssetTypeSubFolders)).SetPropertyLocked(true);
}

void UOpenSKPPipeline::PostLoad()
{
	Super::PostLoad();
	ApplyFixedSettings();
}

void UOpenSKPPipeline::PreDialogCleanup(const FName PipelineStackName)
{
	Super::PreDialogCleanup(PipelineStackName);
	ApplyFixedSettings();
}

void UOpenSKPPipeline::AdjustSettingsForContext(const FInterchangePipelineContextParams& ContextParams)
{
	Super::AdjustSettingsForContext(ContextParams);
	ApplyFixedSettings();
}

void UOpenSKPPipeline::ExecutePipeline(
	UInterchangeBaseNodeContainer* InBaseNodeContainer,
	const TArray<UInterchangeSourceData*>& InSourceDatas,
	const FString& ContentBasePath)
{
	ApplyFixedSettings();
	Super::ExecutePipeline(InBaseNodeContainer, InSourceDatas, ContentBasePath);

	if (!InBaseNodeContainer)
	{
		return;
	}

	// Ensure both scene imports and Content Browser asset-task imports place assets
	// under <file>/<AssetTypeSubFolder> (for example <file>/StaticMeshes).
	const FString ModelFolder = SanitizedModelFolderName(InSourceDatas);
	if (ModelFolder.IsEmpty())
	{
		return;
	}

	const FString ExpectedPrefix = ModelFolder + TEXT("/");
	InBaseNodeContainer->IterateNodesOfType<UInterchangeFactoryBaseNode>(
		[InBaseNodeContainer, &ModelFolder, &ExpectedPrefix](const FString& NodeUid, UInterchangeFactoryBaseNode* FactoryNode)
		{
			if (!FactoryNode)
			{
				return;
			}
			if (UInterchangeTextureFactoryNode* TexFactoryNode = Cast<UInterchangeTextureFactoryNode>(FactoryNode))
			{
				FString TranslatedUid;
				if (TexFactoryNode->GetCustomTranslatedTextureNodeUid(TranslatedUid))
				{
					if (const UInterchangeBaseNode* TranslatedNode = InBaseNodeContainer->GetNode(TranslatedUid))
					{
						UInterchangeUserDefinedAttributesAPI::DuplicateAllUserDefinedAttribute(
							TranslatedNode,
							TexFactoryNode,
							/*bAddSourceNodeName=*/false);
					}
				}
			}
			FString SubPath;
			FactoryNode->GetCustomSubPath(SubPath);
			SubPath.ReplaceInline(TEXT("\\"), TEXT("/"));
			while (SubPath.StartsWith(TEXT("/")))
			{
				SubPath.RightChopInline(1);
			}

			if (SubPath.IsEmpty())
			{
				FactoryNode->SetCustomSubPath(ModelFolder);
			}
			else if (!SubPath.Equals(ModelFolder, ESearchCase::IgnoreCase) &&
			         !SubPath.StartsWith(ExpectedPrefix, ESearchCase::IgnoreCase))
			{
				FactoryNode->SetCustomSubPath(ExpectedPrefix + SubPath);
			}
		});
}
