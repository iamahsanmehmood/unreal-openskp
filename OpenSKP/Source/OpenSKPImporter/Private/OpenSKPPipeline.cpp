// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include "OpenSKPPipeline.h"

#include "Components/SceneComponent.h"
#include "Engine/Level.h"
#include "Engine/Texture2D.h"
#include "GameFramework/Actor.h"
#include "InterchangeActorFactoryNode.h"
#include "InterchangeAssetImportData.h"
#include "InterchangeAssetUserData.h"
#include "InterchangeGenericAssetsPipelineSharedSettings.h"
#include "InterchangeGenericMaterialPipeline.h"
#include "InterchangeGenericMeshPipeline.h"
#include "InterchangeGenericTexturePipeline.h"
#include "InterchangeMaterialFactoryNode.h"
#include "InterchangeMaterialInstanceNode.h"
#include "InterchangeSourceData.h"
#include "InterchangeTexture2DNode.h"
#include "InterchangeTextureFactoryNode.h"
#include "Interfaces/Interface_AssetUserData.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Nodes/InterchangeBaseNodeContainer.h"
#include "Nodes/InterchangeFactoryBaseNode.h"
#include "Nodes/InterchangeUserDefinedAttribute.h"
#include "OpenSKPCore/ImportPlan.h"
#include "OpenSKPImporterModule.h"
#include "OpenSKPTranslator.h"

#if WITH_EDITOR
#include "Editor.h"
#include "Layers/Layer.h"
#include "Layers/LayersSubsystem.h"
#endif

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

	FString FirstSourceFilename(const TArray<UInterchangeSourceData*>& InSourceDatas)
	{
		for (const UInterchangeSourceData* Source : InSourceDatas)
		{
			if (Source && !Source->GetFilename().IsEmpty())
			{
				return Source->GetFilename();
			}
		}
		return FString();
	}

	bool HasAnyTranslatedNodes(const UInterchangeBaseNodeContainer* Container)
	{
		if (!Container)
		{
			return false;
		}
		bool bFoundTranslatedNode = false;
		Container->IterateNodes([&bFoundTranslatedNode](const FString&, UInterchangeBaseNode* Node)
		{
			if (Node && Node->GetNodeContainerType() != EInterchangeNodeContainerType::FactoryData)
			{
				bFoundTranslatedNode = true;
			}
		});
		return bFoundTranslatedNode;
	}

	const UInterchangeBaseNode* FindTranslatedNodeForFactoryNode(
		const UInterchangeBaseNodeContainer* Container,
		const UInterchangeFactoryBaseNode* FactoryNode)
	{
		if (!Container || !FactoryNode)
		{
			return nullptr;
		}
		const FString CandidateTranslatedUid =
			UInterchangeFactoryBaseNode::BuildTranslatedNodeUid(FactoryNode->GetUniqueID());
		if (!CandidateTranslatedUid.IsEmpty())
		{
			if (const UInterchangeBaseNode* Found = Container->GetNode(CandidateTranslatedUid))
			{
				return Found;
			}
		}
		if (const UInterchangeTextureFactoryNode* TexFactoryNode = Cast<UInterchangeTextureFactoryNode>(FactoryNode))
		{
			FString TranslatedTexUid;
			if (TexFactoryNode->GetCustomTranslatedTextureNodeUid(TranslatedTexUid))
			{
				if (const UInterchangeBaseNode* Found = Container->GetNode(TranslatedTexUid))
				{
					return Found;
				}
			}
		}
		TArray<FString> TargetNodeUids;
		FactoryNode->GetTargetNodeUids(TargetNodeUids);
		for (const FString& TargetUid : TargetNodeUids)
		{
			if (const UInterchangeBaseNode* CandidateNode = Container->GetNode(TargetUid))
			{
				return CandidateNode;
			}
		}
		return nullptr;
	}

	void CopyFactoryUserDefinedAttributesToAssetUserData(const UInterchangeBaseNode* FactoryNode, UObject* TargetAsset)
	{
		if (!FactoryNode || !TargetAsset)
		{
			return;
		}
		IInterface_AssetUserData* AssetUserDataIfc = Cast<IInterface_AssetUserData>(TargetAsset);
		if (!AssetUserDataIfc)
		{
			return;
		}

		TArray<FInterchangeUserDefinedAttributeInfo> AttrInfos;
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttributeInfos(FactoryNode, AttrInfos);
		if (AttrInfos.Num() == 0)
		{
			return;
		}

		UInterchangeAssetUserData* UserData = AssetUserDataIfc->GetAssetUserData<UInterchangeAssetUserData>();
		if (!UserData)
		{
			UserData = NewObject<UInterchangeAssetUserData>(TargetAsset);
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

	bool IsOpenSKPImportedAsset(UObject* Obj)
	{
		if (!Obj)
		{
			return false;
		}
		if (const UInterchangeAssetImportData* ImportData = UInterchangeAssetImportData::GetFromObject(Obj))
		{
			for (const UObject* PipelineObj : ImportData->GetPipelines())
			{
				if (Cast<UOpenSKPPipeline>(PipelineObj) != nullptr)
				{
					return true;
				}
			}
		}
		if (IInterface_AssetUserData* UserDataIfc = Cast<IInterface_AssetUserData>(Obj))
		{
			if (const UInterchangeAssetUserData* UserData = UserDataIfc->GetAssetUserData<UInterchangeAssetUserData>())
			{
				if (UserData->MetaData.Contains(UOpenSKPTranslator::SketchUpNameAttributeKey))
				{
					return true;
				}
			}
		}
		return false;
	}

	template <typename TAsset>
	TAsset* FindExistingOpenSKPAssetForFactoryNode(
		const FString& ContentBasePath,
		const UInterchangeFactoryBaseNode* FactoryNode)
	{
		if (ContentBasePath.IsEmpty() || !FactoryNode)
		{
			return nullptr;
		}
		const FString AssetName = FactoryNode->GetAssetName();
		if (AssetName.IsEmpty())
		{
			return nullptr;
		}

		FString SubPath;
		FactoryNode->GetCustomSubPath(SubPath);
		SubPath.ReplaceInline(TEXT("\\"), TEXT("/"));
		while (SubPath.StartsWith(TEXT("/")))
		{
			SubPath.RightChopInline(1);
		}
		while (SubPath.EndsWith(TEXT("/")))
		{
			SubPath.LeftChopInline(1);
		}

		FString BasePath = ContentBasePath;
		while (BasePath.EndsWith(TEXT("/")))
		{
			BasePath.LeftChopInline(1);
		}

		const FString PackageName = SubPath.IsEmpty()
			? FString::Printf(TEXT("%s/%s"), *BasePath, *AssetName)
			: FString::Printf(TEXT("%s/%s/%s"), *BasePath, *SubPath, *AssetName);
		const FString ObjectPath = FString::Printf(TEXT("%s.%s"), *PackageName, *AssetName);

		TAsset* Existing = FindObject<TAsset>(nullptr, *ObjectPath);
		if (!Existing && FPackageName::DoesPackageExist(PackageName))
		{
			Existing = LoadObject<TAsset>(nullptr, *ObjectPath);
		}
		return (Existing && IsOpenSKPImportedAsset(Existing)) ? Existing : nullptr;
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
	// group assets under <file>/StaticMeshes/, Materials/, Textures/ (SPEC sections 5 and 8),
	// and update assets in place when importing again or reimporting (SPEC section 10).
	bSceneNameSubFolder = true;
	bAssetTypeSubFolders = true;
	ReimportStrategy = EReimportStrategyFlags::ApplyPipelineProperties;

	if (MeshPipeline)
	{
		MeshPipeline->bImportStaticMeshes = true;
	}

	if (MaterialPipeline)
	{
		MaterialPipeline->bImportMaterials = true;
		MaterialPipeline->bCreateNewMaterials = true;
		MaterialPipeline->bReuseExistingMaterials = false;

		if (MaterialPipeline->TexturePipeline)
		{
			MaterialPipeline->TexturePipeline->bImportTextures = true;
		}
	}

	ApplyFixedImportRules();
}

void UOpenSKPPipeline::ApplyFixedImportRules()
{
	bUseSourceNameForAsset = false;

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
		MeshPipeline->CombineStaticMeshesBehavior = EInterchangeCombineStaticMeshesBehavior::DoNotCombine;
		MeshPipeline->bBuildNanite = false;
		MeshPipeline->bImportSkeletalMeshes = false;
		MeshPipeline->bImportGeometryCaches = false;

		MeshPipeline->FindOrAddPropertyStates(
			GET_MEMBER_NAME_CHECKED(UInterchangeGenericMeshPipeline, bBuildNanite)).SetPropertyLocked(true);
	}

	if (MaterialPipeline)
	{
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

bool UOpenSKPPipeline::IsReimportPipelineExecution() const
{
	return bIsReimportContext
		|| CacheContextParam.ReimportAsset != nullptr
		|| CacheContextParam.ContextType == EInterchangePipelineContext::AssetReimport
		|| CacheContextParam.ContextType == EInterchangePipelineContext::SceneReimport;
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
	if (IsReimportPipelineExecution()
		|| ContextParams.ReimportAsset != nullptr
		|| ContextParams.ContextType == EInterchangePipelineContext::AssetReimport
		|| ContextParams.ContextType == EInterchangePipelineContext::SceneReimport)
	{
		ApplyFixedImportRules();
	}
	else
	{
		ApplyFixedSettings();
	}
}

void UOpenSKPPipeline::ExecutePipeline(
	UInterchangeBaseNodeContainer* InBaseNodeContainer,
	const TArray<UInterchangeSourceData*>& InSourceDatas,
	const FString& ContentBasePath)
{
	PendingTextureBindingsByTranslatedUid.Reset();

	// SPEC section 11: if UOpenSKPTranslator::Translate failed before making any Interchange node,
	// do not run generic pipeline steps or touch any packages.
	if (!HasAnyTranslatedNodes(InBaseNodeContainer))
	{
		return;
	}

	const bool bReimport = IsReimportPipelineExecution();
	if (bReimport)
	{
		ApplyFixedImportRules();
	}
	else
	{
		ApplyFixedSettings();
	}

	Super::ExecutePipeline(InBaseNodeContainer, InSourceDatas, ContentBasePath);

	if (!InBaseNodeContainer)
	{
		return;
	}

	// Ensure both scene imports and Content Browser asset-task imports place assets
	// under <file>/<AssetTypeSubFolder> (for example <file>/StaticMeshes).
	// On single-asset reimport, ContentBasePath is already the target asset's package folder,
	// so do not prepend <file>/ a second time (SPEC section 10).
	const FString ModelFolder = bReimport ? FString() : SanitizedModelFolderName(InSourceDatas);
	const FString ExpectedPrefix = ModelFolder.IsEmpty() ? FString() : (ModelFolder + TEXT("/"));

	TArray<UInterchangeTextureFactoryNode*> TextureFactoryNodes;
	TArray<UInterchangeMaterialInstanceFactoryNode*> MaterialFactoryNodes;

	InBaseNodeContainer->IterateNodesOfType<UInterchangeFactoryBaseNode>(
		[InBaseNodeContainer, &ModelFolder, &ExpectedPrefix, &TextureFactoryNodes, &MaterialFactoryNodes](
			const FString& NodeUid,
			UInterchangeFactoryBaseNode* FactoryNode)
		{
			if (!FactoryNode)
			{
				return;
			}
			// Propagate OpenSKP user-defined attributes (such as OpenSKP.SketchUpName, SPEC section 8)
			// from every translated asset node onto its factory node so UInterchangeAssetImportData
			// and UInterchangeAssetUserData carry them uniformly across meshes, materials, and textures.
			if (const UInterchangeBaseNode* TranslatedNode = FindTranslatedNodeForFactoryNode(InBaseNodeContainer, FactoryNode))
			{
				UInterchangeUserDefinedAttributesAPI::DuplicateAllUserDefinedAttribute(
					TranslatedNode,
					FactoryNode,
					/*bAddSourceNodeName=*/false);
			}

			if (UInterchangeTextureFactoryNode* TexFactory = Cast<UInterchangeTextureFactoryNode>(FactoryNode))
			{
				TextureFactoryNodes.Add(TexFactory);
			}
			else if (UInterchangeMaterialInstanceFactoryNode* MatFactory =
				Cast<UInterchangeMaterialInstanceFactoryNode>(FactoryNode))
			{
				MaterialFactoryNodes.Add(MatFactory);
			}

			if (ModelFolder.IsEmpty())
			{
				return;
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

#if WITH_EDITOR
	// SPEC section 10: importing the same .skp file again must update meshes, materials, and textures
	// in place without duplicates. On non-ReimportAsset full imports, UE 5.8's built-in StaticMesh
	// factory updates existing UStaticMesh assets in place, whereas Epic's built-in Material and
	// Texture factories skip existing packages (bIsFactorySkipAsset = true). Refresh any pre-existing
	// OpenSKP-imported UTexture2D and UMaterialInstanceConstant assets in place here.
	if (!bReimport && !ContentBasePath.IsEmpty() && !ModelFolder.IsEmpty())
	{
		TMap<FString, UTexture2D*> ExistingTexturesByTranslatedUid;
		TArray<TPair<UInterchangeTextureFactoryNode*, UTexture2D*>> ExistingTexturesToRefresh;

		for (UInterchangeTextureFactoryNode* TexFactoryNode : TextureFactoryNodes)
		{
			if (UTexture2D* ExistingTex =
				FindExistingOpenSKPAssetForFactoryNode<UTexture2D>(ContentBasePath, TexFactoryNode))
			{
				ExistingTexturesToRefresh.Emplace(TexFactoryNode, ExistingTex);
				if (const UInterchangeBaseNode* TranslatedNode =
					FindTranslatedNodeForFactoryNode(InBaseNodeContainer, TexFactoryNode))
				{
					ExistingTexturesByTranslatedUid.Add(TranslatedNode->GetUniqueID(), ExistingTex);
				}
			}
		}

		const FString SourceFilename = FirstSourceFilename(InSourceDatas);
		if (ExistingTexturesToRefresh.Num() > 0 && !SourceFilename.IsEmpty())
		{
			const FTCHARToUTF8 Utf8SourcePath(*SourceFilename);
			const openskp_unreal::LoadedImportPlan LoadedPlan = openskp_unreal::LoadedImportPlan::FromFile(
				std::string_view(Utf8SourcePath.Get(), static_cast<std::size_t>(Utf8SourcePath.Length())));
			if (LoadedPlan.ok() && LoadedPlan.plan() != nullptr)
			{
				const openskp_unreal::ImportPlan& Plan = *LoadedPlan.plan();
				for (const TPair<UInterchangeTextureFactoryNode*, UTexture2D*>& Pair : ExistingTexturesToRefresh)
				{
					UInterchangeTextureFactoryNode* TexFactoryNode = Pair.Key;
					UTexture2D* ExistingTex = Pair.Value;
					const UInterchangeTexture2DNode* TranslatedTexNode =
						Cast<UInterchangeTexture2DNode>(FindTranslatedNodeForFactoryNode(InBaseNodeContainer, TexFactoryNode));
					int32 TexIdx = INDEX_NONE;
					if (TranslatedTexNode && TranslatedTexNode->GetPayLoadKey().IsSet() &&
						LexTryParseString(TexIdx, *TranslatedTexNode->GetPayLoadKey().GetValue()) &&
						TexIdx >= 0 && static_cast<std::size_t>(TexIdx) < Plan.textures.size())
					{
						const TOptional<UE::Interchange::FImportImage> Decoded =
							UOpenSKPTranslator::DecodeTexturePayloadFromPlan(
								Plan,
								static_cast<std::size_t>(TexIdx),
								Results.Get(),
								SourceFilename);
						if (Decoded.IsSet() && Decoded->IsValid())
						{
							ExistingTex->PreEditChange(nullptr);
							ExistingTex->SRGB = Decoded->bSRGB;
							ExistingTex->Source.Init(
								Decoded->SizeX,
								Decoded->SizeY,
								/*NewNumSlices=*/1,
								Decoded->NumMips,
								Decoded->Format,
								static_cast<const uint8*>(Decoded->RawData.GetData()));
							ExistingTex->PostEditChange();
						}
					}
					CopyFactoryUserDefinedAttributesToAssetUserData(TexFactoryNode, ExistingTex);
				}
			}
		}

		for (UInterchangeMaterialInstanceFactoryNode* MatFactoryNode : MaterialFactoryNodes)
		{
			UMaterialInstanceConstant* ExistingMIC =
				FindExistingOpenSKPAssetForFactoryNode<UMaterialInstanceConstant>(ContentBasePath, MatFactoryNode);
			if (!ExistingMIC)
			{
				continue;
			}

			const UInterchangeMaterialInstanceNode* TranslatedMatNode =
				Cast<UInterchangeMaterialInstanceNode>(FindTranslatedNodeForFactoryNode(InBaseNodeContainer, MatFactoryNode));
			if (TranslatedMatNode)
			{
				ExistingMIC->PreEditChange(nullptr);
				ExistingMIC->ClearParameterValuesEditorOnly();

				FString ParentPath;
				if (TranslatedMatNode->GetCustomParent(ParentPath) && !ParentPath.IsEmpty())
				{
					if (UMaterialInterface* ParentMat = LoadObject<UMaterialInterface>(nullptr, *ParentPath))
					{
						ExistingMIC->SetParentEditorOnly(ParentMat);
					}
				}

				FLinearColor BaseColorFactor;
				if (TranslatedMatNode->GetVectorParameterValue(TEXT("BaseColorFactor"), BaseColorFactor))
				{
					ExistingMIC->SetVectorParameterValueEditorOnly(
						FMaterialParameterInfo(TEXT("BaseColorFactor")),
						BaseColorFactor);
				}

				FString TextureUid;
				if (TranslatedMatNode->GetTextureParameterValue(TEXT("BaseColorTexture"), TextureUid) &&
					!TextureUid.IsEmpty())
				{
					if (UTexture2D* ExistingTex = ExistingTexturesByTranslatedUid.FindRef(TextureUid))
					{
						ExistingMIC->SetTextureParameterValueEditorOnly(
							FMaterialParameterInfo(TEXT("BaseColorTexture")),
							ExistingTex);
					}
					else
					{
						PendingTextureBindingsByTranslatedUid.FindOrAdd(TextureUid).Add(ExistingMIC);
					}
				}

				ExistingMIC->PostEditChange();
			}
			CopyFactoryUserDefinedAttributesToAssetUserData(MatFactoryNode, ExistingMIC);
		}
	}
#endif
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

	CopyFactoryUserDefinedAttributesToAssetUserData(FactoryNode, CreatedAsset);

#if WITH_EDITOR
	if (UTexture2D* CreatedTex = Cast<UTexture2D>(CreatedAsset))
	{
		if (const UInterchangeFactoryBaseNode* TexFactoryBase = Cast<UInterchangeFactoryBaseNode>(FactoryNode))
		{
			if (const UInterchangeBaseNode* TranslatedTex =
				FindTranslatedNodeForFactoryNode(BaseNodeContainer, TexFactoryBase))
			{
				if (TArray<TWeakObjectPtr<UMaterialInstanceConstant>>* WaitingMaterials =
					PendingTextureBindingsByTranslatedUid.Find(TranslatedTex->GetUniqueID()))
				{
					for (const TWeakObjectPtr<UMaterialInstanceConstant>& WeakMIC : *WaitingMaterials)
					{
						if (UMaterialInstanceConstant* MIC = WeakMIC.Get())
						{
							MIC->PreEditChange(nullptr);
							MIC->SetTextureParameterValueEditorOnly(
								FMaterialParameterInfo(TEXT("BaseColorTexture")),
								CreatedTex);
							MIC->PostEditChange();
						}
					}
					PendingTextureBindingsByTranslatedUid.Remove(TranslatedTex->GetUniqueID());
				}
			}
		}
	}
#endif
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
	// SPEC section 11: when translation failed before emitting any Interchange nodes, skip
	// UInterchangeGenericLevelPipeline::ExecutePipeline so it does not create an empty
	// SceneImport_<name> asset or cause ImportScene to report success.
	if (!HasAnyTranslatedNodes(InBaseNodeContainer))
	{
		return;
	}

	SceneHierarchyType = EInterchangeSceneHierarchyType::CreateLevelActors;
	Super::ExecutePipeline(InBaseNodeContainer, InSourceDatas, ContentBasePath);

	if (!InBaseNodeContainer)
	{
		return;
	}

	// Ensure all OpenSKP user-defined attributes from translated UInterchangeSceneNode instances
	// are present on their UInterchangeActorFactoryNode counterparts.
	InBaseNodeContainer->IterateNodesOfType<UInterchangeActorFactoryNode>(
		[InBaseNodeContainer](const FString& NodeUid, UInterchangeActorFactoryNode* ActorFactoryNode)
		{
			if (!ActorFactoryNode)
			{
				return;
			}
			FString ExistingTag;
			FString PayloadKey;
			if (UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
				ActorFactoryNode,
				UOpenSKPTranslator::SketchUpTagAttributeKey,
				ExistingTag,
				PayloadKey))
			{
				return;
			}

			const UInterchangeBaseNode* TranslatedNode = nullptr;
			const FString CandidateTranslatedUid =
				UInterchangeFactoryBaseNode::BuildTranslatedNodeUid(ActorFactoryNode->GetUniqueID());
			if (!CandidateTranslatedUid.IsEmpty())
			{
				TranslatedNode = InBaseNodeContainer->GetNode(CandidateTranslatedUid);
			}
			if (!TranslatedNode)
			{
				TArray<FString> TargetNodeUids;
				ActorFactoryNode->GetTargetNodeUids(TargetNodeUids);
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
					ActorFactoryNode,
					/*bAddSourceNodeName=*/false);
			}
		});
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

	const UInterchangeBaseNode* FactoryNode = InBaseNodeContainer ? InBaseNodeContainer->GetNode(NodeKey) : nullptr;
	UInterchangeAssetUserData* RootUserData = nullptr;
	if (USceneComponent* RootComp = SpawnedActor->GetRootComponent())
	{
		RootUserData = RootComp->GetAssetUserData<UInterchangeAssetUserData>();
		if (!RootUserData && FactoryNode)
		{
			RootUserData = NewObject<UInterchangeAssetUserData>(RootComp);
			RootComp->AddAssetUserData(RootUserData);
		}
	}

	auto ReadStringAttr = [&](const TCHAR* Key, FString& OutVal) -> bool
	{
		if (FactoryNode)
		{
			FString PayloadKey;
			if (UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
				FactoryNode,
				Key,
				OutVal,
				PayloadKey))
			{
				if (RootUserData)
				{
					RootUserData->MetaData.Add(Key, OutVal);
				}
				return true;
			}
		}
		if (RootUserData)
		{
			if (const FString* Found = RootUserData->MetaData.Find(Key))
			{
				OutVal = *Found;
				return true;
			}
		}
		return false;
	};

	auto ReadBoolAttr = [&](const TCHAR* Key, bool& OutVal) -> bool
	{
		if (FactoryNode)
		{
			FString PayloadKey;
			if (UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
				FactoryNode,
				Key,
				OutVal,
				PayloadKey))
			{
				if (RootUserData)
				{
					RootUserData->MetaData.Add(Key, OutVal ? TEXT("true") : TEXT("false"));
				}
				return true;
			}
		}
		if (RootUserData)
		{
			if (const FString* Found = RootUserData->MetaData.Find(Key))
			{
				OutVal = Found->Equals(TEXT("true"), ESearchCase::IgnoreCase) || *Found == TEXT("1");
				return true;
			}
		}
		return false;
	};

	// UInterchangeGenericLevelPipeline sanitizes spaces to underscores when naming spawned actors.
	// Restore the exact SketchUp name from OpenSKP.SketchUpName so actor labels keep spaces and
	// repeated sibling labels unchanged (for example 40 actors all labelled "Deck board"; SPEC section 8).
	FString DesiredLabel;
	if (ReadStringAttr(UOpenSKPTranslator::SketchUpNameAttributeKey, DesiredLabel) && !DesiredLabel.IsEmpty())
	{
		SpawnedActor->SetActorLabel(DesiredLabel, /*bMarkDirty=*/false);
	}

	// Ensure string & bool metadata attributes stay mirrored on RootComponent's UInterchangeAssetUserData.
	FString DummyDef;
	ReadStringAttr(UOpenSKPTranslator::SketchUpDefinitionAttributeKey, DummyDef);
	bool bDummyGenerated = false;
	ReadBoolAttr(UOpenSKPTranslator::SketchUpNameIsGeneratedAttributeKey, bDummyGenerated);

	// SPEC section 9 (D-16): register the actor's SketchUp tag as an Unreal Layer and apply visibility.
	FString SketchUpTag;
	const bool bHasTagAttr = ReadStringAttr(UOpenSKPTranslator::SketchUpTagAttributeKey, SketchUpTag);

	bool bInstanceHidden = false;
	const bool bHasHiddenAttr = ReadBoolAttr(UOpenSKPTranslator::SketchUpHiddenAttributeKey, bInstanceHidden);

	bool bTagHidden = false;
	const bool bHasTagHiddenAttr = ReadBoolAttr(UOpenSKPTranslator::SketchUpTagHiddenAttributeKey, bTagHidden);

	bool bAncestorHidden = false;
	const bool bHasAncestorHiddenAttr =
		ReadBoolAttr(UOpenSKPTranslator::SketchUpAncestorHiddenAttributeKey, bAncestorHidden);

	bool bEffectiveVisible = true;
	const bool bHasEffectiveVisibleAttr =
		ReadBoolAttr(UOpenSKPTranslator::EffectiveVisibleAttributeKey, bEffectiveVisible);

	if (bHasTagAttr && !SketchUpTag.IsEmpty())
	{
		const FName LayerFName(*SketchUpTag);
#if WITH_EDITOR
		ULayersSubsystem* LayersSub = GEditor ? GEditor->GetEditorSubsystem<ULayersSubsystem>() : nullptr;
		if (LayersSub && SpawnedActor->GetWorld() && LayersSub->GetWorld() == SpawnedActor->GetWorld())
		{
			if (SpawnedActor->Layers.Contains(LayerFName))
			{
				LayersSub->InitializeNewActorLayers(SpawnedActor);
			}
			else
			{
				LayersSub->AddActorToLayer(SpawnedActor, LayerFName);
			}
			SpawnedActor->Layers.AddUnique(LayerFName);

			if (!LayersSub->IsLayer(LayerFName))
			{
				LayersSub->DisassociateActorFromLayers(SpawnedActor);
				SpawnedActor->Layers.Remove(LayerFName);
				LayersSub->AddActorToLayer(SpawnedActor, LayerFName);
				SpawnedActor->Layers.AddUnique(LayerFName);
			}

			if (ULayer* Layer = LayersSub->GetLayer(LayerFName))
			{
				if (Layer->IsVisible() != !bTagHidden)
				{
					LayersSub->SetLayerVisibility(LayerFName, !bTagHidden);
				}
			}

			bool bSelectionChanged = false;
			bool bActorModified = false;
			LayersSub->UpdateActorVisibility(
				SpawnedActor,
				bSelectionChanged,
				bActorModified,
				/*bNotifySelectionChange=*/false,
				/*bRedrawViewports=*/false);
		}
		else
#endif
		{
			SpawnedActor->Layers.AddUnique(LayerFName);
		}

		// Persist layer visibility metadata on ULevel (since UWorld::Layers is UPROPERTY(Transient) in UE 5.8)
		// so switched-off ULayer states survive Save Level and reopening the map.
		if (ULevel* ActorLevel = SpawnedActor->GetLevel())
		{
			UInterchangeAssetUserData* LevelUserData = ActorLevel->GetAssetUserData<UInterchangeAssetUserData>();
			if (!LevelUserData)
			{
				LevelUserData = NewObject<UInterchangeAssetUserData>(ActorLevel);
				ActorLevel->AddAssetUserData(LevelUserData);
			}
			LevelUserData->MetaData.Add(FOpenSKPImporterModule::ManageLayerVisibilityKey, TEXT("true"));
			const FString ImportedLayerKey = FString(FOpenSKPImporterModule::ImportedLayerKeyPrefix) + SketchUpTag;
			LevelUserData->MetaData.Add(ImportedLayerKey, TEXT("true"));
			const FString HiddenLayerKey = FString(FOpenSKPImporterModule::HiddenLayerKeyPrefix) + SketchUpTag;
			if (bTagHidden)
			{
				LevelUserData->MetaData.Add(HiddenLayerKey, TEXT("true"));
			}
			else
			{
				LevelUserData->MetaData.Remove(HiddenLayerKey);
			}
		}
	}

	if (bHasEffectiveVisibleAttr || bHasHiddenAttr || bHasTagHiddenAttr || bHasAncestorHiddenAttr)
	{
		const bool bHiddenByInstanceOrAncestor =
			bInstanceHidden || bAncestorHidden || (!bEffectiveVisible && !bTagHidden);
#if WITH_EDITOR
		// Persist instance / hidden-group visibility in bHiddenEd (saved on AActor and applied on map load)
		// alongside SetIsTemporarilyHiddenInEditor for the active session, leaving tag-only hidden actors
		// on ULayer visibility (bHiddenEd == false) so switching the Layer on shows them.
		SpawnedActor->bHiddenEd = bHiddenByInstanceOrAncestor;
		SpawnedActor->SetIsTemporarilyHiddenInEditor(bHiddenByInstanceOrAncestor);
		SpawnedActor->SetIsHiddenEdLayer(bTagHidden);
		SpawnedActor->MarkComponentsRenderStateDirty();
#endif
		SpawnedActor->SetActorHiddenInGame(!bEffectiveVisible);
	}
}
