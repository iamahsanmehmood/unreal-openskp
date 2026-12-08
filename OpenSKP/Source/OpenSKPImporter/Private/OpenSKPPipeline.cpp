#include "OpenSKPPipeline.h"

#include "Components/SceneComponent.h"
#include "GameFramework/Actor.h"
#include "InterchangeAssetImportData.h"
#include "InterchangeAssetUserData.h"
#include "InterchangeGenericAssetsPipelineSharedSettings.h"
#include "InterchangeGenericMaterialPipeline.h"
#include "InterchangeGenericMeshPipeline.h"
#include "InterchangeGenericTexturePipeline.h"
#include "InterchangeSourceData.h"
#include "InterchangeTextureFactoryNode.h"
#include "Interfaces/Interface_AssetUserData.h"
#include "Misc/Paths.h"
#include "Nodes/InterchangeBaseNodeContainer.h"
#include "Nodes/InterchangeFactoryBaseNode.h"
#include "Nodes/InterchangeUserDefinedAttribute.h"
#include "OpenSKPCore/ImportPlan.h"
#include "OpenSKPTranslator.h"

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
			// Propagate OpenSKP user-defined attributes (such as OpenSKP.SketchUpName, SPEC section 8)
			// from every translated asset node onto its factory node so UInterchangeAssetImportData
			// and UInterchangeAssetUserData carry them uniformly across meshes, materials, and textures.
			const UInterchangeBaseNode* TranslatedNode = nullptr;
			const FString CandidateTranslatedUid =
				UInterchangeFactoryBaseNode::BuildTranslatedNodeUid(FactoryNode->GetUniqueID());
			if (!CandidateTranslatedUid.IsEmpty())
			{
				TranslatedNode = InBaseNodeContainer->GetNode(CandidateTranslatedUid);
			}
			if (!TranslatedNode)
			{
				if (UInterchangeTextureFactoryNode* TexFactoryNode = Cast<UInterchangeTextureFactoryNode>(FactoryNode))
				{
					FString TranslatedTexUid;
					if (TexFactoryNode->GetCustomTranslatedTextureNodeUid(TranslatedTexUid))
					{
						TranslatedNode = InBaseNodeContainer->GetNode(TranslatedTexUid);
					}
				}
			}
			if (!TranslatedNode)
			{
				TArray<FString> TargetNodeUids;
				FactoryNode->GetTargetNodeUids(TargetNodeUids);
				for (const FString& TargetUid : TargetNodeUids)
				{
					if (const UInterchangeBaseNode* CandidateNode = InBaseNodeContainer->GetNode(TargetUid))
					{
						TranslatedNode = CandidateNode;
						break;
					}
				}
			}
			if (TranslatedNode)
			{
				UInterchangeUserDefinedAttributesAPI::DuplicateAllUserDefinedAttribute(
					TranslatedNode,
					FactoryNode,
					/*bAddSourceNodeName=*/false);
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

void UOpenSKPPipeline::ExecutePostImportPipeline(
	const UInterchangeBaseNodeContainer* BaseNodeContainer,
	const FString& NodeKey,
	UObject* CreatedAsset,
	bool bIsAReimport)
{
	Super::ExecutePostImportPipeline(BaseNodeContainer, NodeKey, CreatedAsset, bIsAReimport);

	if (!BaseNodeContainer || !CreatedAsset)
	{
		return;
	}

	const UInterchangeBaseNode* FactoryNode = BaseNodeContainer->GetNode(NodeKey);
	if (!FactoryNode)
	{
		return;
	}

	if (IInterface_AssetUserData* AssetUserDataIfc = Cast<IInterface_AssetUserData>(CreatedAsset))
	{
		TArray<FInterchangeUserDefinedAttributeInfo> AttrInfos;
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttributeInfos(FactoryNode, AttrInfos);
		if (AttrInfos.Num() > 0)
		{
			UInterchangeAssetUserData* UserData = AssetUserDataIfc->GetAssetUserData<UInterchangeAssetUserData>();
			if (!UserData)
			{
				UserData = NewObject<UInterchangeAssetUserData>(CreatedAsset);
				AssetUserDataIfc->AddAssetUserData(UserData);
			}
			for (const FInterchangeUserDefinedAttributeInfo& Info : AttrInfos)
			{
				FString PayloadKey;
				if (Info.Type == UE::Interchange::EAttributeTypes::String)
				{
					FString StrVal;
					if (UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
						FactoryNode,
						Info.Name,
						StrVal,
						PayloadKey))
					{
						UserData->MetaData.Add(Info.Name, StrVal);
					}
				}
				else if (Info.Type == UE::Interchange::EAttributeTypes::Int32)
				{
					int32 IntVal = 0;
					if (UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Int32(
						FactoryNode,
						Info.Name,
						IntVal,
						PayloadKey))
					{
						UserData->MetaData.Add(Info.Name, FString::FromInt(IntVal));
					}
				}
				else if (Info.Type == UE::Interchange::EAttributeTypes::Bool)
				{
					bool bBoolVal = false;
					if (UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
						FactoryNode,
						Info.Name,
						bBoolVal,
						PayloadKey))
					{
						UserData->MetaData.Add(Info.Name, bBoolVal ? TEXT("true") : TEXT("false"));
					}
				}
			}
		}
	}
}

UOpenSKPLevelPipeline::UOpenSKPLevelPipeline()
{
	PipelineDisplayName = TEXT("OpenSKP Level Pipeline");
	SceneHierarchyType = EInterchangeSceneHierarchyType::CreateLevelActors;
}

void UOpenSKPLevelPipeline::AdjustSettingsForContext(const FInterchangePipelineContextParams& ContextParams)
{
	Super::AdjustSettingsForContext(ContextParams);
	SceneHierarchyType = EInterchangeSceneHierarchyType::CreateLevelActors;
}

void UOpenSKPLevelPipeline::ExecutePipeline(
	UInterchangeBaseNodeContainer* InBaseNodeContainer,
	const TArray<UInterchangeSourceData*>& InSourceDatas,
	const FString& ContentBasePath)
{
	SceneHierarchyType = EInterchangeSceneHierarchyType::CreateLevelActors;
	Super::ExecutePipeline(InBaseNodeContainer, InSourceDatas, ContentBasePath);
}

void UOpenSKPLevelPipeline::ExecutePostImportPipeline(
	const UInterchangeBaseNodeContainer* InBaseNodeContainer,
	const FString& NodeKey,
	UObject* CreatedAsset,
	bool bIsAReimport)
{
	Super::ExecutePostImportPipeline(InBaseNodeContainer, NodeKey, CreatedAsset, bIsAReimport);

	AActor* SpawnedActor = Cast<AActor>(CreatedAsset);
	if (!SpawnedActor)
	{
		return;
	}

	// UInterchangeGenericLevelPipeline sanitizes spaces to underscores when naming spawned actors.
	// Restore the exact SketchUp name from OpenSKP.SketchUpName so actor labels keep spaces and
	// repeated sibling labels unchanged (for example 40 actors all labelled "Deck board"; SPEC section 8).
	FString DesiredLabel;
	bool bFoundLabel = false;

	if (InBaseNodeContainer)
	{
		if (const UInterchangeBaseNode* FactoryNode = InBaseNodeContainer->GetNode(NodeKey))
		{
			FString PayloadKey;
			if (UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
				FactoryNode,
				UOpenSKPTranslator::SketchUpNameAttributeKey,
				DesiredLabel,
				PayloadKey))
			{
				bFoundLabel = true;
			}
		}
	}

	if (!bFoundLabel && SpawnedActor->GetRootComponent())
	{
		if (const UInterchangeAssetUserData* UserData =
			SpawnedActor->GetRootComponent()->GetAssetUserData<UInterchangeAssetUserData>())
		{
			if (const FString* Found = UserData->MetaData.Find(UOpenSKPTranslator::SketchUpNameAttributeKey))
			{
				DesiredLabel = *Found;
				bFoundLabel = true;
			}
		}
	}

	if (bFoundLabel && !DesiredLabel.IsEmpty())
	{
		SpawnedActor->SetActorLabel(DesiredLabel, /*bMarkDirty=*/false);
	}
}
