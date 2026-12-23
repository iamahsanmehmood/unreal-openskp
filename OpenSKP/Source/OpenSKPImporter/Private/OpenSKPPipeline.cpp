// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include "OpenSKPPipeline.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "InterchangeActorFactoryNode.h"
#include "InterchangeAssetImportData.h"
#include "InterchangeAssetUserData.h"
#include "InterchangeCameraFactoryNode.h"
#include "InterchangeGenericAssetsPipelineSharedSettings.h"
#include "InterchangeGenericMaterialPipeline.h"
#include "InterchangeGenericMeshPipeline.h"
#include "InterchangeGenericTexturePipeline.h"
#include "InterchangeMaterialFactoryNode.h"
#include "InterchangeMaterialInstanceNode.h"
#include "InterchangeMeshActorFactoryNode.h"
#include "InterchangeSceneImportAsset.h"
#include "InterchangeSceneImportAssetFactoryNode.h"
#include "InterchangeSceneNode.h"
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
#include "ScopedTransaction.h"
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

bool UOpenSKPPipeline::IsSingleAssetReimportExecution() const
{
	if (CacheContextParam.ContextType == EInterchangePipelineContext::SceneReimport)
	{
		return false;
	}
	if (CacheContextParam.ReimportAsset != nullptr &&
		CacheContextParam.ReimportAsset->IsA<UInterchangeSceneImportAsset>())
	{
		return false;
	}
	return CacheContextParam.ContextType == EInterchangePipelineContext::AssetReimport
		|| CacheContextParam.ReimportAsset != nullptr
		|| bIsReimportContext;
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

	// Ensure both scene imports (including SceneImport_<model> reimport) and Content Browser
	// asset-task imports place assets under <file>/<AssetTypeSubFolder> (for example <file>/StaticMeshes).
	// On single-asset reimport, ContentBasePath is already the target asset's package folder,
	// so do not prepend <file>/ a second time (SPEC section 10).
	const bool bSingleAssetReimport = IsSingleAssetReimportExecution();
	FString ModelFolder;
	if (!bSingleAssetReimport)
	{
		if (const UInterchangeSceneImportAsset* ReimportScene =
			Cast<UInterchangeSceneImportAsset>(CacheContextParam.ReimportAsset))
		{
			FString SceneName = ReimportScene->GetName();
			if (SceneName.StartsWith(TEXT("SceneImport_")))
			{
				SceneName.RightChopInline(12);
			}
			if (!SceneName.IsEmpty())
			{
				const FTCHARToUTF8 Utf8Stem(*SceneName);
				const openskp_unreal::OwnedUtf8String Sanitized = openskp_unreal::SanitizeUnrealAssetNameOwned(
					std::string_view(Utf8Stem.Get(), static_cast<std::size_t>(Utf8Stem.Length())),
					"Model");
				const FUTF8ToTCHAR WideSanitized(Sanitized.c_str(), static_cast<int32>(Sanitized.size()));
				ModelFolder = FString(WideSanitized.Length(), WideSanitized.Get());
			}
		}
		if (ModelFolder.IsEmpty())
		{
			ModelFolder = SanitizedModelFolderName(InSourceDatas);
		}
	}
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
	// SPEC section 10: importing the same .skp file again (or reimporting SceneImport_<model>)
	// must update meshes, materials, and textures in place without duplicates. On full/scene
	// imports, UE's built-in StaticMesh factory updates existing UStaticMesh assets in place,
	// whereas Epic's built-in Material and Texture factories skip existing packages
	// (bIsFactorySkipAsset = true). Refresh any pre-existing OpenSKP-imported UTexture2D and
	// UMaterialInstanceConstant assets in place here.
	if (!bSingleAssetReimport && !ContentBasePath.IsEmpty() && !ModelFolder.IsEmpty())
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

namespace
{
	FString BuildNormalizedPackagePath(
		const FString& ContentBasePath,
		const FString& SubPathIn,
		const FString& AssetName)
	{
		if (ContentBasePath.IsEmpty() || AssetName.IsEmpty())
		{
			return FString();
		}
		FString BasePath = ContentBasePath;
		while (BasePath.EndsWith(TEXT("/")))
		{
			BasePath.LeftChopInline(1);
		}
		FString SubPath = SubPathIn;
		SubPath.ReplaceInline(TEXT("\\"), TEXT("/"));
		while (SubPath.StartsWith(TEXT("/")))
		{
			SubPath.RightChopInline(1);
		}
		while (SubPath.EndsWith(TEXT("/")))
		{
			SubPath.LeftChopInline(1);
		}
		return SubPath.IsEmpty()
			? FString::Printf(TEXT("%s/%s"), *BasePath, *AssetName)
			: FString::Printf(TEXT("%s/%s/%s"), *BasePath, *SubPath, *AssetName);
	}

	bool IsReservedMetadataKeyName(const FString& Key)
	{
		return Key.StartsWith(TEXT("OpenSKP."), ESearchCase::IgnoreCase)
			|| Key.StartsWith(TEXT("Interchange"), ESearchCase::IgnoreCase);
	}

	void CollectSketchUpAttributesFromNode(
		const UInterchangeBaseNode* Node,
		TMap<FString, FString>& OutAttributes)
	{
		OutAttributes.Reset();
		if (!Node)
		{
			return;
		}
		TArray<FInterchangeUserDefinedAttributeInfo> AttrInfos;
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttributeInfos(Node, AttrInfos);
		for (const FInterchangeUserDefinedAttributeInfo& Info : AttrInfos)
		{
			if (IsReservedMetadataKeyName(Info.Name))
			{
				continue;
			}
			FString Val;
			FString PayloadKey;
			if (UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
				Node,
				Info.Name,
				Val,
				PayloadKey))
			{
				OutAttributes.Add(Info.Name, Val);
			}
		}
	}

	void ApplyOpenSKPActorMetadataTagAndVisibility(
		AActor* Actor,
		const FString& SceneImportKey,
		const FString& PlacementUid,
		const FString& DesiredLabel,
		const FString& SketchUpDefinition,
		bool bNameIsGenerated,
		const FString& SketchUpTag,
		bool bHasTagAttr,
		bool bInstanceHidden,
		bool bTagHidden,
		bool bAncestorHidden,
		bool bEffectiveVisible,
		bool bHasVisibilityAttrs,
		const TMap<FString, FString>& SketchUpAttributes,
		bool bSyncSketchUpAttributes)
	{
		if (!Actor)
		{
			return;
		}

		UInterchangeAssetUserData* RootUserData = nullptr;
		FString PreviousSketchUpTag;
		if (USceneComponent* RootComp = Actor->GetRootComponent())
		{
			RootUserData = RootComp->GetAssetUserData<UInterchangeAssetUserData>();
			if (!RootUserData)
			{
				RootUserData = NewObject<UInterchangeAssetUserData>(RootComp, NAME_None, RF_Transactional);
				RootComp->AddAssetUserData(RootUserData);
			}
			else
			{
				if (const FString* PrevTag = RootUserData->MetaData.Find(UOpenSKPTranslator::SketchUpTagAttributeKey))
				{
					PreviousSketchUpTag = *PrevTag;
				}
				RootUserData->SetFlags(RF_Transactional);
				RootUserData->Modify();
			}
		}

		if (RootUserData)
		{
			// Sync SketchUp attribute entries first (removing stale SketchUp keys on reimport
			// while preserving OpenSKP.* and Interchange* entries), then write plugin keys last (#14).
			if (bSyncSketchUpAttributes)
			{
				TArray<FString> KeysToRemove;
				for (const TPair<FString, FString>& ExistingEntry : RootUserData->MetaData)
				{
					if (!IsReservedMetadataKeyName(ExistingEntry.Key))
					{
						KeysToRemove.Add(ExistingEntry.Key);
					}
				}
				for (const FString& StaleKey : KeysToRemove)
				{
					RootUserData->MetaData.Remove(StaleKey);
				}
				for (const TPair<FString, FString>& AttrEntry : SketchUpAttributes)
				{
					if (!IsReservedMetadataKeyName(AttrEntry.Key))
					{
						RootUserData->MetaData.Add(AttrEntry.Key, AttrEntry.Value);
					}
				}
			}

			if (!SceneImportKey.IsEmpty())
			{
				RootUserData->MetaData.Add(UOpenSKPTranslator::SceneImportKeyAttributeKey, SceneImportKey);
			}
			if (!PlacementUid.IsEmpty())
			{
				RootUserData->MetaData.Add(UOpenSKPTranslator::PlacementUidAttributeKey, PlacementUid);
			}
			if (!DesiredLabel.IsEmpty())
			{
				RootUserData->MetaData.Add(UOpenSKPTranslator::SketchUpNameAttributeKey, DesiredLabel);
			}
			RootUserData->MetaData.Add(UOpenSKPTranslator::SketchUpDefinitionAttributeKey, SketchUpDefinition);
			RootUserData->MetaData.Add(
				UOpenSKPTranslator::SketchUpNameIsGeneratedAttributeKey,
				bNameIsGenerated ? TEXT("true") : TEXT("false"));
			if (bHasTagAttr)
			{
				RootUserData->MetaData.Add(UOpenSKPTranslator::SketchUpTagAttributeKey, SketchUpTag);
			}
			if (bHasVisibilityAttrs)
			{
				RootUserData->MetaData.Add(
					UOpenSKPTranslator::SketchUpHiddenAttributeKey,
					bInstanceHidden ? TEXT("true") : TEXT("false"));
				RootUserData->MetaData.Add(
					UOpenSKPTranslator::SketchUpTagHiddenAttributeKey,
					bTagHidden ? TEXT("true") : TEXT("false"));
				RootUserData->MetaData.Add(
					UOpenSKPTranslator::SketchUpAncestorHiddenAttributeKey,
					bAncestorHidden ? TEXT("true") : TEXT("false"));
				RootUserData->MetaData.Add(
					UOpenSKPTranslator::EffectiveVisibleAttributeKey,
					bEffectiveVisible ? TEXT("true") : TEXT("false"));
			}
		}

		// Restore the exact SketchUp name so actor labels keep spaces and repeated sibling labels unchanged (SPEC section 8).
		if (!DesiredLabel.IsEmpty())
		{
			Actor->SetActorLabel(DesiredLabel, /*bMarkDirty=*/false);
		}

#if WITH_EDITOR
		ULayersSubsystem* LayersSub = GEditor ? GEditor->GetEditorSubsystem<ULayersSubsystem>() : nullptr;
		const bool bLayersSubMatchesWorld =
			LayersSub && Actor->GetWorld() && LayersSub->GetWorld() == Actor->GetWorld();

		// When an actor moves to a different SketchUp tag on reimport, remove only the previous
		// SketchUp tag layer while preserving any unrelated Unreal layers added by the user.
		if (bHasTagAttr && !PreviousSketchUpTag.IsEmpty() && PreviousSketchUpTag != SketchUpTag)
		{
			const FName PrevLayerFName(*PreviousSketchUpTag);
			if (bLayersSubMatchesWorld)
			{
				LayersSub->RemoveActorFromLayer(Actor, PrevLayerFName);
			}
			Actor->Layers.Remove(PrevLayerFName);
		}
#else
		if (bHasTagAttr && !PreviousSketchUpTag.IsEmpty() && PreviousSketchUpTag != SketchUpTag)
		{
			Actor->Layers.Remove(FName(*PreviousSketchUpTag));
		}
#endif

		// SPEC section 9 (D-16): register the actor's SketchUp tag as an Unreal Layer and apply visibility.
		if (bHasTagAttr && !SketchUpTag.IsEmpty())
		{
			const FName LayerFName(*SketchUpTag);
#if WITH_EDITOR
			if (bLayersSubMatchesWorld)
			{
				if (Actor->Layers.Contains(LayerFName))
				{
					LayersSub->InitializeNewActorLayers(Actor);
				}
				else
				{
					LayersSub->AddActorToLayer(Actor, LayerFName);
				}
				Actor->Layers.AddUnique(LayerFName);

				if (!LayersSub->IsLayer(LayerFName))
				{
					LayersSub->DisassociateActorFromLayers(Actor);
					Actor->Layers.Remove(LayerFName);
					LayersSub->AddActorToLayer(Actor, LayerFName);
					Actor->Layers.AddUnique(LayerFName);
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
					Actor,
					bSelectionChanged,
					bActorModified,
					/*bNotifySelectionChange=*/false,
					/*bRedrawViewports=*/false);
			}
			else
#endif
			{
				Actor->Layers.AddUnique(LayerFName);
			}

			// Persist layer visibility metadata on ULevel (since UWorld::Layers is UPROPERTY(Transient))
			// so switched-off ULayer states survive Save Level and reopening the map.
			if (ULevel* ActorLevel = Actor->GetLevel())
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

		if (bHasVisibilityAttrs)
		{
			const bool bHiddenByInstanceOrAncestor =
				bInstanceHidden || bAncestorHidden || (!bEffectiveVisible && !bTagHidden);
#if WITH_EDITOR
			// Persist instance / hidden-group visibility in bHiddenEd (saved on AActor and applied on map load)
			// alongside SetIsTemporarilyHiddenInEditor for the active session, leaving tag-only hidden actors
			// on ULayer visibility (bHiddenEd == false) so switching the Layer on shows them.
			Actor->bHiddenEd = bHiddenByInstanceOrAncestor;
			Actor->SetIsTemporarilyHiddenInEditor(bHiddenByInstanceOrAncestor);
			Actor->SetIsHiddenEdLayer(bTagHidden);
			Actor->MarkComponentsRenderStateDirty();
#endif
			Actor->SetActorHiddenInGame(!bEffectiveVisible);
		}
	}

	bool ReadActorOpenSKPKeys(AActor* Actor, FString& OutSceneImportKey, FString& OutPlacementUid)
	{
		if (!Actor)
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
		const FString* FoundUid = UserData->MetaData.Find(UOpenSKPTranslator::PlacementUidAttributeKey);
		if (!FoundUid || FoundUid->IsEmpty())
		{
			return false;
		}
		OutPlacementUid = *FoundUid;
		if (const FString* FoundSceneKey = UserData->MetaData.Find(UOpenSKPTranslator::SceneImportKeyAttributeKey))
		{
			OutSceneImportKey = *FoundSceneKey;
		}
		return true;
	}
}

UOpenSKPLevelPipeline::UOpenSKPLevelPipeline()
{
	PipelineDisplayName = TEXT("OpenSKP Level Pipeline");
	ApplyFixedLevelReimportSettings();
}

void UOpenSKPLevelPipeline::ApplyFixedLevelReimportSettings()
{
	SceneHierarchyType = EInterchangeSceneHierarchyType::CreateLevelActors;
	// OpenSKP performs its own single-transaction level reconciliation in ExecutePostImportPipeline
	// so user material overrides, user components, user child actors, and tag/transform updates
	// all follow SPEC section 10 cleanly.
	ReimportPropertyStrategy = EReimportStrategyFlags::ApplyNoProperties;
	bDeleteMissingActors = false;
	bDeleteMissingAssets = false;
	bForceReimportDeletedActors = false;
	bForceReimportDeletedAssets = false;
	// Keep standard ACameraActor for both perspective (horizontal 16:9 FOV) and
	// orthographic scenes instead of converting perspective scenes to ACineCameraActor.
	bUsePhysicalInsteadOfStandardPerspectiveCamera = false;
}

void UOpenSKPLevelPipeline::ResetPendingReconcileState()
{
	CurrentSceneImportKey.Reset();
	bDeferToReconciliation = false;
	PendingReconcileNodes.Reset();
	PreviousSceneActorPaths.Reset();
	PendingSceneImportAsset.Reset();
	PendingTargetLevel.Reset();
	PendingRootActor.Reset();
}

void UOpenSKPLevelPipeline::AdjustSettingsForContext(const FInterchangePipelineContextParams& ContextParams)
{
	Super::AdjustSettingsForContext(ContextParams);
	ApplyFixedLevelReimportSettings();
}

void UOpenSKPLevelPipeline::ExecutePipeline(
	UInterchangeBaseNodeContainer* InBaseNodeContainer,
	const TArray<UInterchangeSourceData*>& InSourceDatas,
	const FString& ContentBasePath)
{
	ResetPendingReconcileState();

	// SPEC section 11: when translation failed before emitting any Interchange nodes, skip
	// UInterchangeGenericLevelPipeline::ExecutePipeline so it does not create an empty
	// SceneImport_<name> asset or cause ImportScene to report success.
	if (!HasAnyTranslatedNodes(InBaseNodeContainer))
	{
		return;
	}

	ApplyFixedLevelReimportSettings();
	Super::ExecutePipeline(InBaseNodeContainer, InSourceDatas, ContentBasePath);

	if (!InBaseNodeContainer)
	{
		return;
	}

	// Ensure all OpenSKP user-defined attributes from translated UInterchangeSceneNode instances
	// are present on their UInterchangeActorFactoryNode counterparts, and map scene UID -> factory node.
	TMap<FString, UInterchangeActorFactoryNode*> FactoryNodeByTranslatedSceneUid;
	const bool bShouldImportCameras = bImportCameras;
	InBaseNodeContainer->IterateNodesOfType<UInterchangeActorFactoryNode>(
		[InBaseNodeContainer, &FactoryNodeByTranslatedSceneUid, bShouldImportCameras](
			const FString& NodeUid,
			UInterchangeActorFactoryNode* ActorFactoryNode)
		{
			if (!ActorFactoryNode)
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
				FactoryNodeByTranslatedSceneUid.Add(TranslatedNode->GetUniqueID(), ActorFactoryNode);

				FString ExistingPlacementUid;
				FString PayloadKey;
				if (!UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
					ActorFactoryNode,
					UOpenSKPTranslator::PlacementUidAttributeKey,
					ExistingPlacementUid,
					PayloadKey))
				{
					UInterchangeUserDefinedAttributesAPI::DuplicateAllUserDefinedAttribute(
						TranslatedNode,
						ActorFactoryNode,
						/*bAddSourceNodeName=*/false);
				}

				if (!bShouldImportCameras)
				{
					bool bIsCamNode = false;
					if (UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
						TranslatedNode,
						UOpenSKPTranslator::IsCameraNodeAttributeKey,
						bIsCamNode,
						PayloadKey) && bIsCamNode)
					{
						ActorFactoryNode->SetEnabled(false);
					}
				}
			}
		});

	// Identify the SceneImport_<model> asset key for this import and check if a previous import exists.
	UInterchangeSceneImportAsset* ExistingSceneImportAsset =
		Cast<UInterchangeSceneImportAsset>(CacheContextParam.ReimportAsset);
	if (ExistingSceneImportAsset)
	{
		CurrentSceneImportKey = ExistingSceneImportAsset->GetOutermost()->GetName();
	}
#if WITH_EDITORONLY_DATA
	else if (SceneImportFactoryNode)
	{
		FString SubPath;
		SceneImportFactoryNode->GetCustomSubPath(SubPath);
		const FString AssetName = SceneImportFactoryNode->GetAssetName();
		const FString PackagePath = BuildNormalizedPackagePath(ContentBasePath, SubPath, AssetName);
		if (!PackagePath.IsEmpty())
		{
			CurrentSceneImportKey = PackagePath;
			const FString ObjectPath = FString::Printf(TEXT("%s.%s"), *PackagePath, *AssetName);
			ExistingSceneImportAsset = FindObject<UInterchangeSceneImportAsset>(nullptr, *ObjectPath);
			if (!ExistingSceneImportAsset && FPackageName::DoesPackageExist(PackagePath))
			{
				ExistingSceneImportAsset = LoadObject<UInterchangeSceneImportAsset>(nullptr, *ObjectPath);
			}
		}
	}
#endif

	if (ExistingSceneImportAsset)
	{
		PendingSceneImportAsset = ExistingSceneImportAsset;
		ExistingSceneImportAsset->GetSceneSoftObjectPaths(PreviousSceneActorPaths);
	}

	// Build depth-first parent-before-child reconciliation specs from the translated UInterchangeSceneNodes.
	TArray<const UInterchangeSceneNode*> RootSceneNodes;
	InBaseNodeContainer->IterateNodesOfType<UInterchangeSceneNode>(
		[&RootSceneNodes](const FString&, UInterchangeSceneNode* SceneNode)
		{
			if (SceneNode && SceneNode->GetParentUid().IsEmpty())
			{
				RootSceneNodes.Add(SceneNode);
			}
		});

	TFunction<void(const UInterchangeSceneNode*, const FString&)> CollectSpecs =
		[&](const UInterchangeSceneNode* SceneNode, const FString& ParentPlacementUid)
	{
		if (!SceneNode)
		{
			return;
		}
		UInterchangeActorFactoryNode* ActorFactoryNode =
			FactoryNodeByTranslatedSceneUid.FindRef(SceneNode->GetUniqueID());
		if (!ActorFactoryNode)
		{
			return;
		}

		FString PayloadKey;
		bool bIsCamGroupOrNode = false;
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
			SceneNode,
			UOpenSKPTranslator::IsCameraNodeAttributeKey,
			bIsCamGroupOrNode,
			PayloadKey);
		if (bIsCamGroupOrNode && !bImportCameras)
		{
			return;
		}

		FReconcileNodeSpec Spec;
		Spec.ActorFactoryNodeUid = ActorFactoryNode->GetUniqueID();
		Spec.ParentPlacementUid = ParentPlacementUid;
		Spec.bIsCameraGroupOrNode = bIsCamGroupOrNode;

		if (!UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
			SceneNode,
			UOpenSKPTranslator::PlacementUidAttributeKey,
			Spec.PlacementUid,
			PayloadKey) || Spec.PlacementUid.IsEmpty())
		{
			Spec.PlacementUid = SceneNode->GetUniqueID();
		}

		if (!UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
			SceneNode,
			UOpenSKPTranslator::SketchUpNameAttributeKey,
			Spec.ActorLabel,
			PayloadKey) || Spec.ActorLabel.IsEmpty())
		{
			Spec.ActorLabel = SceneNode->GetDisplayLabel();
		}
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
			SceneNode,
			UOpenSKPTranslator::SketchUpDefinitionAttributeKey,
			Spec.SketchUpDefinition,
			PayloadKey);
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
			SceneNode,
			UOpenSKPTranslator::SketchUpNameIsGeneratedAttributeKey,
			Spec.bNameIsGenerated,
			PayloadKey);
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
			SceneNode,
			UOpenSKPTranslator::SketchUpTagAttributeKey,
			Spec.SketchUpTag,
			PayloadKey);
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
			SceneNode,
			UOpenSKPTranslator::SketchUpHiddenAttributeKey,
			Spec.bHidden,
			PayloadKey);
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
			SceneNode,
			UOpenSKPTranslator::SketchUpTagHiddenAttributeKey,
			Spec.bTagHidden,
			PayloadKey);
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
			SceneNode,
			UOpenSKPTranslator::SketchUpAncestorHiddenAttributeKey,
			Spec.bAncestorHidden,
			PayloadKey);
		UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
			SceneNode,
			UOpenSKPTranslator::EffectiveVisibleAttributeKey,
			Spec.bEffectiveVisible,
			PayloadKey);

		CollectSketchUpAttributesFromNode(SceneNode, Spec.SketchUpAttributes);

		if (!SceneNode->GetCustomLocalTransform(Spec.LocalTransform))
		{
			ActorFactoryNode->GetCustomLocalTransform(Spec.LocalTransform);
		}

		if (const UInterchangeMeshActorFactoryNode* MeshActorFactoryNode =
			Cast<UInterchangeMeshActorFactoryNode>(ActorFactoryNode))
		{
			if (MeshActorFactoryNode->GetCustomInstancedAssetFactoryNodeUid(Spec.MeshFactoryNodeUid) &&
				!Spec.MeshFactoryNodeUid.IsEmpty())
			{
				Spec.bHasMesh = true;
			}
		}
		else if (const UInterchangeStandardCameraFactoryNode* CameraFactoryNode =
			Cast<UInterchangeStandardCameraFactoryNode>(ActorFactoryNode))
		{
			Spec.bIsCamera = true;
			TEnumAsByte<ECameraProjectionMode::Type> ProjMode = ECameraProjectionMode::Perspective;
			if (CameraFactoryNode->GetCustomProjectionMode(ProjMode))
			{
				Spec.bCameraOrthographic = (ProjMode == ECameraProjectionMode::Orthographic);
			}
			CameraFactoryNode->GetCustomFieldOfView(Spec.CameraFieldOfView);
			CameraFactoryNode->GetCustomWidth(Spec.CameraOrthoWidth);
			CameraFactoryNode->GetCustomAspectRatio(Spec.CameraAspectRatio);
		}

		PendingReconcileNodes.Add(Spec);

		const TArray<FString> ChildUids = InBaseNodeContainer->GetNodeChildrenUids(SceneNode->GetUniqueID());
		for (const FString& ChildUid : ChildUids)
		{
			if (const UInterchangeSceneNode* ChildSceneNode =
				Cast<UInterchangeSceneNode>(InBaseNodeContainer->GetNode(ChildUid)))
			{
				CollectSpecs(ChildSceneNode, Spec.PlacementUid);
			}
		}
	};

	for (const UInterchangeSceneNode* RootNode : RootSceneNodes)
	{
		CollectSpecs(RootNode, FString());
	}

	// If a previous SceneImport_<model> exists (either via SceneImport -> Reimport or via
	// File -> Import Into Level a second time), keep only the root actor factory node enabled
	// so Interchange supplies the exact TargetLevel, and reconcile all child actors cleanly in
	// one transaction once SceneImport_<model> finishes in ExecutePostImportPipeline.
	const bool bShouldReconcile =
		(ExistingSceneImportAsset != nullptr || bIsReimportContext) && PendingReconcileNodes.Num() > 0;
	if (bShouldReconcile)
	{
		bDeferToReconciliation = true;
		const FString RootFactoryUid = PendingReconcileNodes[0].ActorFactoryNodeUid;
		InBaseNodeContainer->IterateNodesOfType<UInterchangeActorFactoryNode>(
			[&RootFactoryUid](const FString&, UInterchangeActorFactoryNode* ActorFactoryNode)
			{
				if (!ActorFactoryNode)
				{
					return;
				}
				if (ActorFactoryNode->GetUniqueID() == RootFactoryUid)
				{
					ActorFactoryNode->SetEnabled(true);
					ActorFactoryNode->SetForceNodeReimport();
				}
				else
				{
					ActorFactoryNode->SetEnabled(false);
				}
			});
	}
}

void UOpenSKPLevelPipeline::ExecutePostImportPipeline(
	const UInterchangeBaseNodeContainer* InBaseNodeContainer,
	const FString& NodeKey,
	UObject* CreatedAsset,
	bool bIsAReimport)
{
	Super::ExecutePostImportPipeline(InBaseNodeContainer, NodeKey, CreatedAsset, bIsAReimport);

	if (!InBaseNodeContainer || !CreatedAsset)
	{
		return;
	}

	// 1. Actor post-import callback:
	if (AActor* SpawnedActor = Cast<AActor>(CreatedAsset))
	{
		if (bDeferToReconciliation)
		{
			// Only the root actor runs during deferred reconciliation; capture TargetLevel and
			// defer all actor edits to the single-transaction pass on UInterchangeSceneImportAsset.
			PendingRootActor = SpawnedActor;
			PendingTargetLevel = SpawnedActor->GetLevel();
			return;
		}

		const UInterchangeBaseNode* FactoryNode = InBaseNodeContainer->GetNode(NodeKey);
		if (const UInterchangeActorFactoryNode* ActorFactoryNode = Cast<UInterchangeActorFactoryNode>(FactoryNode))
		{
			FTransform DesiredLocalTransform;
			if (ActorFactoryNode->GetCustomLocalTransform(DesiredLocalTransform))
			{
				if (USceneComponent* RootComp = SpawnedActor->GetRootComponent())
				{
					// UInterchangeActorFactory applies local transforms via SetRelativeTransform,
					// which routes through MoveComponent -> GetRelativeRotationFromWorld and
					// corrupts RelativeRotation under non-uniformly negatively scaled parents.
					// Restore the exact relative transform directly when drift occurred.
					if (!RootComp->GetRelativeTransform().Equals(DesiredLocalTransform, 1e-4))
					{
						const EComponentMobility::Type CachedMobility = RootComp->Mobility;
						RootComp->SetMobility(EComponentMobility::Movable);
						RootComp->SetRelativeTransform_Direct(DesiredLocalTransform);
						RootComp->UpdateComponentToWorld(
							EUpdateTransformFlags::None,
							ETeleportType::TeleportPhysics);
						RootComp->MarkRenderTransformDirty();
						RootComp->SetMobility(CachedMobility);
					}
				}
			}
		}
		UInterchangeAssetUserData* ExistingUserData = nullptr;
		if (USceneComponent* RootComp = SpawnedActor->GetRootComponent())
		{
			ExistingUserData = RootComp->GetAssetUserData<UInterchangeAssetUserData>();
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
					return true;
				}
			}
			if (ExistingUserData)
			{
				if (const FString* Found = ExistingUserData->MetaData.Find(Key))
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
					return true;
				}
			}
			if (ExistingUserData)
			{
				if (const FString* Found = ExistingUserData->MetaData.Find(Key))
				{
					OutVal = Found->Equals(TEXT("true"), ESearchCase::IgnoreCase) || *Found == TEXT("1");
					return true;
				}
			}
			return false;
		};

		FString PlacementUid;
		ReadStringAttr(UOpenSKPTranslator::PlacementUidAttributeKey, PlacementUid);

		FString DesiredLabel;
		ReadStringAttr(UOpenSKPTranslator::SketchUpNameAttributeKey, DesiredLabel);

		FString SketchUpDefinition;
		ReadStringAttr(UOpenSKPTranslator::SketchUpDefinitionAttributeKey, SketchUpDefinition);

		bool bNameIsGenerated = false;
		ReadBoolAttr(UOpenSKPTranslator::SketchUpNameIsGeneratedAttributeKey, bNameIsGenerated);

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

		TMap<FString, FString> SketchUpAttributes;
		CollectSketchUpAttributesFromNode(FactoryNode, SketchUpAttributes);

		ApplyOpenSKPActorMetadataTagAndVisibility(
			SpawnedActor,
			CurrentSceneImportKey,
			PlacementUid,
			DesiredLabel,
			SketchUpDefinition,
			bNameIsGenerated,
			SketchUpTag,
			bHasTagAttr,
			bInstanceHidden,
			bTagHidden,
			bAncestorHidden,
			bEffectiveVisible,
			bHasEffectiveVisibleAttr || bHasHiddenAttr || bHasTagHiddenAttr || bHasAncestorHiddenAttr,
			SketchUpAttributes,
			/*bSyncSketchUpAttributes=*/FactoryNode != nullptr);
		return;
	}

	// 2. Capture UInterchangeSceneImportAsset so ExecutePostBroadcastPipeline can update its
	// stored NodeContainer & SceneObjects after all assets and the root actor have finalized.
	if (UInterchangeSceneImportAsset* SceneImportAsset = Cast<UInterchangeSceneImportAsset>(CreatedAsset))
	{
		PendingSceneImportAsset = SceneImportAsset;
	}
}

void UOpenSKPLevelPipeline::ExecutePostBroadcastPipeline(
	const UInterchangeBaseNodeContainer* InBaseNodeContainer,
	const FString& NodeKey,
	UObject* CreatedAsset,
	bool bIsAReimport)
{
	Super::ExecutePostBroadcastPipeline(InBaseNodeContainer, NodeKey, CreatedAsset, bIsAReimport);

	if (!InBaseNodeContainer || !CreatedAsset)
	{
		return;
	}

	if (UInterchangeSceneImportAsset* SceneImportAsset = Cast<UInterchangeSceneImportAsset>(CreatedAsset))
	{
		PendingSceneImportAsset = SceneImportAsset;
		// When reimporting SceneImport_<model> directly (FReimportManager::Reimport), Interchange
		// completes all imported assets and may skip the ImportedSceneObjects pass when no actor
		// factory node re-spawns. Run deferred reconciliation here once SceneImport_<model> finishes.
		if (bDeferToReconciliation && CacheContextParam.ReimportAsset == SceneImportAsset)
		{
			RunDeferredLevelReconciliation(InBaseNodeContainer);
		}
		return;
	}

	if (!bDeferToReconciliation)
	{
		return;
	}

	// Interchange always completes all ImportedAssets (including UInterchangeSceneImportAsset)
	// before iterating ImportedSceneObjects (our enabled root actor). Run reconciliation here
	// once the root actor has supplied the exact TargetLevel and all assets are registered.
	if (AActor* SpawnedActor = Cast<AActor>(CreatedAsset))
	{
		PendingRootActor = SpawnedActor;
		PendingTargetLevel = SpawnedActor->GetLevel();
		RunDeferredLevelReconciliation(InBaseNodeContainer);
	}
}

void UOpenSKPLevelPipeline::RunDeferredLevelReconciliation(
	const UInterchangeBaseNodeContainer* InBaseNodeContainer)
{
	if (!InBaseNodeContainer || !bDeferToReconciliation || PendingReconcileNodes.Num() == 0)
	{
		ResetPendingReconcileState();
		return;
	}

	UInterchangeSceneImportAsset* SceneImportAsset = PendingSceneImportAsset.Get();
	if (!SceneImportAsset && !CurrentSceneImportKey.IsEmpty())
	{
		const FString AssetName = FPackageName::GetLongPackageAssetName(CurrentSceneImportKey);
		const FString ObjectPath = FString::Printf(TEXT("%s.%s"), *CurrentSceneImportKey, *AssetName);
		SceneImportAsset = FindObject<UInterchangeSceneImportAsset>(nullptr, *ObjectPath);
	}

	const FString SceneKey = !CurrentSceneImportKey.IsEmpty()
		? CurrentSceneImportKey
		: (SceneImportAsset ? SceneImportAsset->GetOutermost()->GetName() : FString());

	ULevel* TargetLevel = PendingTargetLevel.Get();
	if (!TargetLevel)
	{
		for (const FSoftObjectPath& PrevPath : PreviousSceneActorPaths)
		{
			if (AActor* PrevActor = Cast<AActor>(PrevPath.ResolveObject()))
			{
				if (IsValid(PrevActor) && PrevActor->GetLevel())
				{
					TargetLevel = PrevActor->GetLevel();
					break;
				}
			}
		}
	}
#if WITH_EDITOR
	if (!TargetLevel && GEditor)
	{
		if (UWorld* EditorWorld = GEditor->GetEditorWorldContext().World())
		{
			TargetLevel = EditorWorld->PersistentLevel;
		}
	}
#endif

	UWorld* TargetWorld = TargetLevel ? TargetLevel->OwningWorld : nullptr;
	if (!TargetLevel || !TargetWorld)
	{
		ResetPendingReconcileState();
		return;
	}

	// Collect existing imported actors in TargetLevel belonging to this SceneImport_<model>.
	TSet<FSoftObjectPath> PrevPathSet(PreviousSceneActorPaths);
	TMap<FString, AActor*> ExistingByPlacementUid;
	TSet<AActor*> AllOldImportedActors;
	AActor* RootActorFromInterchange = PendingRootActor.Get();

	for (AActor* LevelActor : TargetLevel->Actors)
	{
		if (!IsValid(LevelActor))
		{
			continue;
		}
		FString ActorSceneKey;
		FString ActorPlacementUid;
		const bool bHasOpenSKPKeys = ReadActorOpenSKPKeys(LevelActor, ActorSceneKey, ActorPlacementUid);
		const bool bMatchesByKey = bHasOpenSKPKeys && !SceneKey.IsEmpty() && ActorSceneKey.Equals(SceneKey, ESearchCase::IgnoreCase);
		const bool bMatchesByPrevPath = bHasOpenSKPKeys && PrevPathSet.Contains(FSoftObjectPath(LevelActor));

		if (bMatchesByKey || bMatchesByPrevPath)
		{
			ExistingByPlacementUid.Add(ActorPlacementUid, LevelActor);
			AllOldImportedActors.Add(LevelActor);
		}
	}

	// If Interchange spawned a brand-new duplicate root actor during File -> Import Into Level,
	// remove that temporary duplicate before opening the undo transaction when an existing root is
	// already in TargetLevel; otherwise reuse it as the root for this level.
	if (IsValid(RootActorFromInterchange) && RootActorFromInterchange->GetLevel() == TargetLevel)
	{
		const FString RootPlacementUid = PendingReconcileNodes[0].PlacementUid;
		AActor* ExistingRoot = ExistingByPlacementUid.FindRef(RootPlacementUid);
		if (ExistingRoot && ExistingRoot != RootActorFromInterchange)
		{
			TargetWorld->EditorDestroyActor(RootActorFromInterchange, /*bShouldModifyLevel=*/false);
		}
		else if (!ExistingRoot)
		{
			ExistingByPlacementUid.Add(RootPlacementUid, RootActorFromInterchange);
			AllOldImportedActors.Add(RootActorFromInterchange);
		}
	}

	// Reconcile the entire actor tree inside one editor Undo transaction (SPEC section 10).
	{
#if WITH_EDITOR
		TUniquePtr<FScopedTransaction> ScopedTransaction;
		if (GEditor && !GIsTransacting)
		{
			ScopedTransaction = MakeUnique<FScopedTransaction>(
				NSLOCTEXT("OpenSKPImporter", "ReimportSketchUpScene", "Reimport SketchUp Scene"));
		}
#endif
		TargetLevel->Modify();

		TMap<FString, AActor*> ReconciledByUid;
		TSet<AActor*> ReconciledActorSet;
		TArray<AActor*> ReplacedClassActors;

		for (const FReconcileNodeSpec& Spec : PendingReconcileNodes)
		{
			UStaticMesh* DesiredMesh = nullptr;
			if (Spec.bHasMesh && !Spec.MeshFactoryNodeUid.IsEmpty())
			{
				if (const UInterchangeFactoryBaseNode* MeshFactoryNode =
					InBaseNodeContainer->GetFactoryNode(Spec.MeshFactoryNodeUid))
				{
					FSoftObjectPath MeshRefPath;
					if (MeshFactoryNode->GetCustomReferenceObject(MeshRefPath))
					{
						DesiredMesh = Cast<UStaticMesh>(MeshRefPath.TryLoad());
					}
				}
			}

			UClass* DesiredActorClass = Spec.bHasMesh
				? AStaticMeshActor::StaticClass()
				: (Spec.bIsCamera ? ACameraActor::StaticClass() : AActor::StaticClass());
			AActor* ExistingActor = ExistingByPlacementUid.FindRef(Spec.PlacementUid);
			AActor* TargetActor = nullptr;
			bool bReusedExisting = false;

			if (IsValid(ExistingActor) && ExistingActor->GetClass() == DesiredActorClass)
			{
				TargetActor = ExistingActor;
				bReusedExisting = true;
				TargetActor->Modify();
			}
			else
			{
				if (IsValid(ExistingActor))
				{
					ReplacedClassActors.Add(ExistingActor);
				}

				FActorSpawnParameters SpawnParams;
				SpawnParams.OverrideLevel = TargetLevel;
				SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				TargetActor = TargetWorld->SpawnActor<AActor>(
					DesiredActorClass,
					FVector::ZeroVector,
					FRotator::ZeroRotator,
					SpawnParams);
				if (!TargetActor)
				{
					continue;
				}

				if (!TargetActor->GetRootComponent())
				{
					USceneComponent* NewRoot = NewObject<USceneComponent>(
						TargetActor,
						USceneComponent::GetDefaultSceneRootVariableName(),
						RF_Transactional);
					TargetActor->SetRootComponent(NewRoot);
					TargetActor->AddInstanceComponent(NewRoot);
					NewRoot->RegisterComponent();
					NewRoot->SetMobility(EComponentMobility::Static);
				}
			}

			USceneComponent* RootComp = TargetActor->GetRootComponent();
			if (RootComp)
			{
				RootComp->Modify();
			}

			// Update StaticMesh on AStaticMeshActor without touching user material overrides.
			if (AStaticMeshActor* StaticMeshActor = Cast<AStaticMeshActor>(TargetActor))
			{
				if (UStaticMeshComponent* SMC = StaticMeshActor->GetStaticMeshComponent())
				{
					if (DesiredMesh)
					{
						if (SMC->GetStaticMesh() != DesiredMesh)
						{
							SMC->Modify();
							SMC->SetStaticMesh(DesiredMesh);
						}
						DesiredMesh->CalculateExtendedBounds();
						SMC->UpdateBounds();
						SMC->MarkRenderStateDirty();
					}
				}
			}
			else if (ACameraActor* CameraActor = Cast<ACameraActor>(TargetActor))
			{
				if (UCameraComponent* CamComp = CameraActor->GetCameraComponent())
				{
					CamComp->Modify();
					CamComp->SetProjectionMode(
						Spec.bCameraOrthographic
							? ECameraProjectionMode::Orthographic
							: ECameraProjectionMode::Perspective);
					CamComp->SetAspectRatio(Spec.CameraAspectRatio);
					if (Spec.bCameraOrthographic)
					{
						CamComp->bAutoCalculateOrthoPlanes = true;
						CamComp->SetOrthoWidth(Spec.CameraOrthoWidth);
					}
					else
					{
						CamComp->SetFieldOfView(Spec.CameraFieldOfView);
					}
				}
			}

			// Attach under parent and apply the SketchUp local transform (resetting user-moved actors).
			AActor* ParentActor = !Spec.ParentPlacementUid.IsEmpty()
				? ReconciledByUid.FindRef(Spec.ParentPlacementUid)
				: nullptr;

			if (RootComp)
			{
				EComponentMobility::Type TargetMobility = bReusedExisting
					? RootComp->Mobility.GetValue()
					: EComponentMobility::Static;
				if (ParentActor && ParentActor->GetRootComponent())
				{
					const EComponentMobility::Type ParentMobility = ParentActor->GetRootComponent()->Mobility.GetValue();
					if (static_cast<uint8>(ParentMobility) > static_cast<uint8>(TargetMobility))
					{
						TargetMobility = ParentMobility;
					}
				}

				RootComp->SetMobility(EComponentMobility::Movable);

				if (ParentActor)
				{
					if (!TargetActor->IsAttachedTo(ParentActor))
					{
						TargetActor->AttachToActor(ParentActor, FAttachmentTransformRules::KeepRelativeTransform);
					}
				}
				else if (TargetActor->GetAttachParentActor() != nullptr)
				{
					TargetActor->DetachFromActor(FDetachmentTransformRules::KeepRelativeTransform);
				}

				// Apply the SketchUp local transform directly so non-uniformly negatively scaled
				// parents do not corrupt RelativeRotation via MoveComponent's world round-trip.
				RootComp->SetRelativeTransform_Direct(Spec.LocalTransform);
				RootComp->UpdateComponentToWorld(
					EUpdateTransformFlags::None,
					ETeleportType::TeleportPhysics);
				RootComp->MarkRenderTransformDirty();
				RootComp->SetMobility(TargetMobility);
			}

			const bool bIsRoot = Spec.ParentPlacementUid.IsEmpty();
			ApplyOpenSKPActorMetadataTagAndVisibility(
				TargetActor,
				SceneKey,
				Spec.PlacementUid,
				Spec.ActorLabel,
				Spec.SketchUpDefinition,
				Spec.bNameIsGenerated,
				Spec.SketchUpTag,
				/*bHasTagAttr=*/!bIsRoot && !Spec.bIsCameraGroupOrNode,
				Spec.bHidden,
				Spec.bTagHidden,
				Spec.bAncestorHidden,
				Spec.bEffectiveVisible,
				/*bHasVisibilityAttrs=*/!Spec.bIsCameraGroupOrNode,
				Spec.SketchUpAttributes,
				/*bSyncSketchUpAttributes=*/!Spec.bIsCameraGroupOrNode);

			ReconciledByUid.Add(Spec.PlacementUid, TargetActor);
			ReconciledActorSet.Add(TargetActor);
		}

		// Delete only the imported actors removed from SketchUp (and class-replaced actors).
		// Detach any user-added child actors first so user actors always stay in the level.
		TArray<AActor*> ActorsToRemove;
		for (const TPair<FString, AActor*>& OldPair : ExistingByPlacementUid)
		{
			if (IsValid(OldPair.Value) && !ReconciledActorSet.Contains(OldPair.Value))
			{
				ActorsToRemove.Add(OldPair.Value);
			}
		}
		for (AActor* ReplacedActor : ReplacedClassActors)
		{
			if (IsValid(ReplacedActor) && !ReconciledActorSet.Contains(ReplacedActor))
			{
				ActorsToRemove.AddUnique(ReplacedActor);
			}
		}

		for (AActor* OldActor : ActorsToRemove)
		{
			OldActor->Modify();
			if (USceneComponent* OldRoot = OldActor->GetRootComponent())
			{
				OldRoot->Modify();
			}

			TArray<AActor*> DirectChildren;
			OldActor->GetAttachedActors(DirectChildren, /*bResetArray=*/true, /*bRecursivelyIncludeAttachedActors=*/false);
			for (AActor* Child : DirectChildren)
			{
				if (!IsValid(Child) || AllOldImportedActors.Contains(Child) || ReconciledActorSet.Contains(Child))
				{
					continue;
				}
				// User-added child actor under a deleted imported actor: preserve it in world space.
				Child->Modify();
				if (USceneComponent* ChildRoot = Child->GetRootComponent())
				{
					ChildRoot->SetFlags(RF_Transactional);
					ChildRoot->Modify();
				}
				AActor* SurvivingAncestor = OldActor->GetAttachParentActor();
				while (SurvivingAncestor && !ReconciledActorSet.Contains(SurvivingAncestor))
				{
					SurvivingAncestor = SurvivingAncestor->GetAttachParentActor();
				}
				if (IsValid(SurvivingAncestor))
				{
					SurvivingAncestor->Modify();
					if (USceneComponent* AncestorRoot = SurvivingAncestor->GetRootComponent())
					{
						AncestorRoot->Modify();
					}
					Child->AttachToActor(SurvivingAncestor, FAttachmentTransformRules::KeepWorldTransform);
				}
				else
				{
					Child->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
				}
			}

			// Keep destroyed actors in the level's transaction buffer (no Rename to GetTransientPackage)
			// so a single editor Undo cleanly restores deleted actors.
			TargetWorld->EditorDestroyActor(OldActor, /*bShouldModifyLevel=*/true);
		}

		// Keep SceneImport_<model>'s stored node container & SceneObjects cache in sync with reconciled actors.
#if WITH_EDITORONLY_DATA
		if (SceneImportAsset && SceneImportAsset->AssetImportData)
		{
			if (UInterchangeBaseNodeContainer* StoredContainer = SceneImportAsset->AssetImportData->GetNodeContainer())
			{
				for (const FReconcileNodeSpec& Spec : PendingReconcileNodes)
				{
					AActor* ReconciledActor = ReconciledByUid.FindRef(Spec.PlacementUid);
					if (!IsValid(ReconciledActor))
					{
						continue;
					}
					if (UInterchangeActorFactoryNode* StoredActorNode =
						Cast<UInterchangeActorFactoryNode>(StoredContainer->GetFactoryNode(Spec.ActorFactoryNodeUid)))
					{
						StoredActorNode->SetEnabled(true);
						StoredActorNode->SetCustomReferenceObject(FSoftObjectPath(ReconciledActor));
					}
				}
			}
		}
#endif
		if (SceneImportAsset)
		{
			SceneImportAsset->UpdateSceneObjects();
		}
	}

	ResetPendingReconcileState();
}
