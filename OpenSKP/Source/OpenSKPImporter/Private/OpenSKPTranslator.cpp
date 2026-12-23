// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include "OpenSKPTranslator.h"

#include <string_view>

#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "InterchangeCameraNode.h"
#include "InterchangeMaterialInstanceNode.h"
#include "InterchangeMeshNode.h"
#include "InterchangeResult.h"
#include "InterchangeResultsContainer.h"
#include "InterchangeSceneNode.h"
#include "InterchangeSourceData.h"
#include "InterchangeTexture2DNode.h"
#include "InterchangeTextureNode.h"
#include "Memory/SharedBuffer.h"
#include "MeshDescription.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Nodes/InterchangeBaseNodeContainer.h"
#include "Nodes/InterchangeUserDefinedAttribute.h"
#include "OpenSKPCore/ImportPlan.h"
#include "Runtime/Launch/Resources/Version.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "Templates/Function.h"

DEFINE_LOG_CATEGORY_STATIC(LogOpenSKPTranslator, Log, All);

namespace
{
	FString Utf8ToFString(std::string_view Str)
	{
		const FUTF8ToTCHAR Conv(Str.data(), static_cast<int32>(Str.size()));
		return FString(Conv.Length(), Conv.Get());
	}

	FVector3f NormalizeNegativeZero(const openskp_unreal::Vec3f& Pos)
	{
		// Canonicalize -0.0f to +0.0f so bitwise TMap hashing (GetTypeHash(FVector3f)) agrees with operator==.
		return FVector3f(
			Pos.x == 0.0f ? 0.0f : Pos.x,
			Pos.y == 0.0f ? 0.0f : Pos.y,
			Pos.z == 0.0f ? 0.0f : Pos.z);
	}

	FTransform Matrix16ToFTransform(const std::array<double, 16>& Mat)
	{
		FMatrix UnrealMat;
		for (int32 r = 0; r < 4; ++r)
		{
			for (int32 c = 0; c < 4; ++c)
			{
				UnrealMat.M[r][c] = Mat[r * 4 + c];
			}
		}
		return FTransform(UnrealMat);
	}
}

EInterchangeTranslatorType UOpenSKPTranslator::GetTranslatorType() const
{
	// Scenes = Assets | Actors, allowing both Content Browser asset imports and Import Into Level (D-19).
	return EInterchangeTranslatorType::Scenes;
}

EInterchangeTranslatorAssetType UOpenSKPTranslator::GetSupportedAssetTypes() const
{
	return EInterchangeTranslatorAssetType::Materials
		| EInterchangeTranslatorAssetType::Meshes
		| EInterchangeTranslatorAssetType::Textures;
}

TArray<FString> UOpenSKPTranslator::GetSupportedFormats() const
{
	return { TEXT("skp;SketchUp Model") };
}

void UOpenSKPTranslator::ReleaseSource()
{
	FScopeLock Lock(&PlanMutex);
	CachedPlan.Reset();
}

void UOpenSKPTranslator::ImportFinish()
{
	ReleaseSource();
}

TSharedPtr<openskp_unreal::LoadedImportPlan, ESPMode::ThreadSafe> UOpenSKPTranslator::EnsurePlanLoaded() const
{
	FScopeLock Lock(&PlanMutex);
	if (CachedPlan.IsValid())
	{
		return CachedPlan;
	}

	if (!SourceData)
	{
		return nullptr;
	}

	const FString FilePath = SourceData->GetFilename();
	const FTCHARToUTF8 Utf8Path(*FilePath);

	CachedPlan = MakeShared<openskp_unreal::LoadedImportPlan, ESPMode::ThreadSafe>(
		openskp_unreal::LoadedImportPlan::FromFile(
			std::string_view(Utf8Path.Get(), static_cast<std::size_t>(Utf8Path.Length()))));
	return CachedPlan;
}

bool UOpenSKPTranslator::Translate(UInterchangeBaseNodeContainer& BaseNodeContainer) const
{
	const TSharedPtr<openskp_unreal::LoadedImportPlan, ESPMode::ThreadSafe> Loaded = EnsurePlanLoaded();
	if (!Loaded.IsValid() || !Loaded->ok() || Loaded->plan() == nullptr)
	{
		const FString SourceFilename = SourceData ? SourceData->GetFilename() : FString();
		const FString DisplayFilename = SourceFilename.IsEmpty()
			? TEXT("<unknown>")
			: FPaths::GetCleanFilename(SourceFilename);

		FString ErrorDetail = Loaded.IsValid()
			? Utf8ToFString(Loaded->error())
			: TEXT("Missing Interchange source data for SketchUp file.");
		// Replace '|' and ':' separators from SkpParseError (" | stage=...") so UE 5.8's
		// InterchangeAnalytics attribute parser does not treat them as malformed analytic key-value pairs.
		ErrorDetail.ReplaceInline(TEXT(" | "), TEXT(", "));
		ErrorDetail.ReplaceInline(TEXT("|"), TEXT(", "));
		ErrorDetail.ReplaceInline(TEXT(":"), TEXT(" -"));

		const FString FullMsg = FString::Printf(
			TEXT("Could not read SketchUp file '%s' (%s)"),
			*DisplayFilename,
			*ErrorDetail);

		if (Results)
		{
			if (UInterchangeResultError_Generic* ErrorResult = Results->Add<UInterchangeResultError_Generic>())
			{
				ErrorResult->SourceAssetName = SourceFilename;
				ErrorResult->Text = FText::FromString(FullMsg);
			}
		}
		else
		{
			UE_LOG(LogOpenSKPTranslator, Warning, TEXT("%s"), *FullMsg);
		}
		return false;
	}

	const openskp_unreal::ImportPlan& Plan = *Loaded->plan();

	// 1. Emit one UInterchangeTexture2DNode per deduplicated image in Plan.textures (SPEC section 6).
	TArray<FString> TextureUids;
	TextureUids.Reserve(static_cast<int32>(Plan.textures.size()));

	for (std::size_t TexIdx = 0; TexIdx < Plan.textures.size(); ++TexIdx)
	{
		const openskp_unreal::PlannedTexture& TexPlan = Plan.textures[TexIdx];
		const FString TexAssetName = Utf8ToFString(TexPlan.asset_name);
		const FString TexUid = UInterchangeTextureNode::MakeNodeUid(TexAssetName);

		UInterchangeTexture2DNode* TexNode =
			UInterchangeTexture2DNode::Create(&BaseNodeContainer, TexUid, TexAssetName);
		TexNode->SetDisplayLabel(TexAssetName);
		TexNode->SetPayLoadKey(FString::FromInt(static_cast<int32>(TexIdx)));
		TexNode->SetCustomSRGB(true);

		const FString SourceFilename = Utf8ToFString(TexPlan.filename);
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			TexNode,
			SketchUpNameAttributeKey,
			SourceFilename,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			TexNode,
			TEXT("OpenSKP.SourceFilename"),
			SourceFilename,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			TexNode,
			TEXT("OpenSKP.MimeType"),
			Utf8ToFString(TexPlan.mime_type),
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_Int32(
			TexNode,
			TEXT("OpenSKP.SourceBytes"),
			static_cast<int32>(TexPlan.bytes.size()),
			FString());

		TextureUids.Add(TexNode->GetUniqueID());
	}

	// 2. Emit one UInterchangeMaterialInstanceNode per PlannedMaterial pointing to its
	// shipped D-15 parent material in /OpenSKP/Materials/ with linear BaseColorFactor (D-17, SPEC section 6)
	// and BaseColorTexture when textured (multiplied by BaseColorFactor in the parent material).
	TArray<FString> MaterialUids;
	MaterialUids.Reserve(static_cast<int32>(Plan.materials.size()));

	for (const openskp_unreal::PlannedMaterial& Mat : Plan.materials)
	{
		const FString MatAssetName = Utf8ToFString(Mat.asset_name);
		UInterchangeMaterialInstanceNode* MatNode =
			UInterchangeMaterialInstanceNode::Create(&BaseNodeContainer, MatAssetName, FStringView());
		MatNode->SetDisplayLabel(MatAssetName);

		const FString ParentAssetName = Utf8ToFString(
			openskp_unreal::SelectParentMaterialAssetName(Mat.alpha_mode, Mat.double_sided));
		const FString ParentObjectPath =
			FString::Printf(TEXT("/OpenSKP/Materials/%s.%s"), *ParentAssetName, *ParentAssetName);
		MatNode->SetCustomParent(ParentObjectPath);

		const FLinearColor LinearBaseColor(
			Mat.base_color_linear[0],
			Mat.base_color_linear[1],
			Mat.base_color_linear[2],
			Mat.base_color_linear[3]);
		MatNode->AddVectorParameterValue(TEXT("BaseColorFactor"), LinearBaseColor);

		if (Mat.texture_index.has_value())
		{
			const int32 TexIdx = static_cast<int32>(*Mat.texture_index);
			if (TextureUids.IsValidIndex(TexIdx))
			{
				MatNode->AddTextureParameterValue(TEXT("BaseColorTexture"), TextureUids[TexIdx]);
			}
		}

		// SPEC section 8: store the original SketchUp material name (empty string when unnamed).
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			MatNode,
			SketchUpNameAttributeKey,
			Utf8ToFString(Mat.source_name),
			FString());

		MaterialUids.Add(MatNode->GetUniqueID());
	}

	// 3. Emit one translated Static Mesh node per distinct mesh_resource in the import plan.
	// Node UIDs derive strictly from the deterministic section-8 asset name so reimport finds them (SPEC section 10).
	TArray<FString> MeshUids;
	TArray<UInterchangeMeshNode*> MeshNodes;
	MeshUids.Reserve(static_cast<int32>(Plan.meshes.size()));
	MeshNodes.Reserve(static_cast<int32>(Plan.meshes.size()));

	for (std::size_t MeshIdx = 0; MeshIdx < Plan.meshes.size(); ++MeshIdx)
	{
		const openskp_unreal::PlannedMesh& MeshPlan = Plan.meshes[MeshIdx];
		const FString MeshAssetName = Utf8ToFString(MeshPlan.asset_name);
		const FString MeshUid = FString::Printf(TEXT("\\Mesh\\%s"), *MeshAssetName);

		UInterchangeMeshNode* MeshNode = NewObject<UInterchangeMeshNode>(&BaseNodeContainer);
		MeshNode->InitializeNode(MeshUid, MeshAssetName, EInterchangeNodeContainerType::TranslatedAsset);
		BaseNodeContainer.AddNode(MeshNode);

		MeshNode->SetPayLoadKey(
			FString::FromInt(static_cast<int32>(MeshIdx)),
			EInterchangeMeshPayLoadType::STATIC);
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION < 9
		// UE 5.9 deprecated UInterchangeMeshNode::SetSkinnedMesh: static vs skinned mesh is
		// determined by whether UInterchangeMeshBaseNode::SkeletonDependencyUid is set.
		MeshNode->SetSkinnedMesh(false);
#endif
		MeshNode->SetCustomHasVertexNormal(true);
		MeshNode->SetCustomHasVertexTangent(false);
		MeshNode->SetCustomHasVertexBinormal(false);
		MeshNode->SetCustomHasSmoothGroup(false);
		MeshNode->SetCustomHasVertexColor(false);
		MeshNode->SetCustomUVCount(1);
		MeshNode->SetCustomVertexCount(static_cast<int32>(MeshPlan.vertex_count));
		MeshNode->SetCustomPolygonCount(static_cast<int32>(MeshPlan.triangle_count));

		const FString OriginalMeshName = Utf8ToFString(
			MeshPlan.is_root_loose_geometry ? Plan.model_name : MeshPlan.definition_name);
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			MeshNode,
			SketchUpNameAttributeKey,
			OriginalMeshName,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			MeshNode,
			SketchUpDefinitionAttributeKey,
			Utf8ToFString(MeshPlan.definition_name),
			FString());

		for (const openskp_unreal::PlannedSection& Sec : MeshPlan.sections)
		{
			const FString SlotName = Utf8ToFString(Sec.slot_name);
			const int32 MatIdx = static_cast<int32>(Sec.material_index);
			if (MaterialUids.IsValidIndex(MatIdx))
			{
				MeshNode->SetSlotMaterialDependencyUid(SlotName, MaterialUids[MatIdx]);
			}
		}

		MeshUids.Add(MeshUid);
		MeshNodes.Add(MeshNode);
	}

	// 4. Emit the scene hierarchy (one root actor named after the file, child actors under
	// their parents at each node's transform, empty actors for nodes without geometry, and
	// unchanged SketchUp names as labels + user-defined attributes; SPEC sections 1, 4, 8).
	TFunction<void(const openskp_unreal::PlannedNode&, const FString&, bool)> EmitSceneNode =
		[&](const openskp_unreal::PlannedNode& NodePlan, const FString& ParentUid, bool bIsRoot)
	{
		const FString SceneUid = FString::Printf(TEXT("\\Scene\\%s"), *Utf8ToFString(NodePlan.uid));
		const FString DisplayLabel = Utf8ToFString(NodePlan.actor_label);

		UInterchangeSceneNode* SceneNode = NewObject<UInterchangeSceneNode>(&BaseNodeContainer);
		SceneNode->InitializeNode(SceneUid, DisplayLabel, EInterchangeNodeContainerType::TranslatedScene);
		SceneNode->SetDisplayLabel(DisplayLabel);
		BaseNodeContainer.AddNode(SceneNode);

		if (!ParentUid.IsEmpty())
		{
			BaseNodeContainer.SetNodeParentUid(SceneUid, ParentUid);
		}
		if (bIsRoot)
		{
			SceneNode->SetCustomIsSceneRoot(true);
		}

		const FTransform LocalTransform = Matrix16ToFTransform(NodePlan.local_matrix_ue);
		SceneNode->SetCustomLocalTransform(&BaseNodeContainer, LocalTransform);

		if (NodePlan.mesh_index.has_value())
		{
			const int32 MeshIdx = static_cast<int32>(*NodePlan.mesh_index);
			if (MeshUids.IsValidIndex(MeshIdx))
			{
				SceneNode->SetCustomAssetInstanceUid(MeshUids[MeshIdx]);
				MeshNodes[MeshIdx]->SetSceneInstanceUid(SceneUid);
			}
		}

		// SPEC section 9 (D-16): each placed node's SketchUp tag becomes an Unreal actor Layer
		// (excluding the synthetic file-root actor so tags with 0 placed nodes stay empty),
		// and hidden instances or actors under switched-off tags / hidden ancestors import not visible.
		const FString NodeTagName = (!bIsRoot && !NodePlan.tag.empty())
			? Utf8ToFString(NodePlan.tag)
			: FString();
		if (!NodeTagName.IsEmpty())
		{
			SceneNode->AddLayerName(NodeTagName);
		}
		SceneNode->SetCustomActorVisibility(NodePlan.effective_visible);

		// SPEC section 15 (#14): attach SketchUp Dynamic Component properties ("dynamic_attributes.<key>")
		// and attribute dictionary entries ("<dictionary>.<key>") first, then write plugin-owned OpenSKP.*
		// keys last so SketchUp data can never overwrite plugin or Interchange metadata.
		for (const std::string& SkippedKey : NodePlan.skipped_reserved_attribute_keys)
		{
			const FString SkippedKeyStr = Utf8ToFString(SkippedKey);
			UE_LOG(
				LogOpenSKPTranslator,
				Warning,
				TEXT("Skipping SketchUp attribute '%s' on '%s' because it collides with reserved OpenSKP/Interchange metadata."),
				*SkippedKeyStr,
				*DisplayLabel);
			if (Results)
			{
				UInterchangeResultWarning_Generic* Warning =
					Results->Add<UInterchangeResultWarning_Generic>();
				if (Warning)
				{
					Warning->SourceAssetName = SourceData ? SourceData->GetFilename() : FString();
					Warning->DestinationAssetName = DisplayLabel;
					Warning->AssetType = UInterchangeSceneNode::StaticClass();
					Warning->Text = FText::Format(
						NSLOCTEXT(
							"OpenSKPTranslator",
							"SkippedReservedSketchUpAttribute",
							"Skipped SketchUp attribute '{0}' on '{1}' because its prefix is reserved for OpenSKP/Interchange metadata."),
						FText::FromString(SkippedKeyStr),
						FText::FromString(DisplayLabel));
				}
			}
		}

		for (const openskp_unreal::PlannedAttribute& Attr : NodePlan.attributes)
		{
			UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
				SceneNode,
				Utf8ToFString(Attr.key),
				Utf8ToFString(Attr.value),
				FString());
		}

		const FString OriginalNodeName = Utf8ToFString(bIsRoot ? Plan.model_name : NodePlan.source_name);
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			SceneNode,
			SketchUpNameAttributeKey,
			OriginalNodeName,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			SceneNode,
			SketchUpDefinitionAttributeKey,
			Utf8ToFString(NodePlan.definition_name),
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_Boolean(
			SceneNode,
			SketchUpNameIsGeneratedAttributeKey,
			NodePlan.name_is_generated,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			SceneNode,
			SketchUpTagAttributeKey,
			NodeTagName,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_Boolean(
			SceneNode,
			SketchUpHiddenAttributeKey,
			NodePlan.hidden,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_Boolean(
			SceneNode,
			SketchUpTagHiddenAttributeKey,
			NodePlan.tag_hidden,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_Boolean(
			SceneNode,
			SketchUpAncestorHiddenAttributeKey,
			NodePlan.ancestor_hidden,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_Boolean(
			SceneNode,
			EffectiveVisibleAttributeKey,
			NodePlan.effective_visible,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			SceneNode,
			PlacementUidAttributeKey,
			Utf8ToFString(NodePlan.uid),
			FString());

		for (const openskp_unreal::PlannedNode& Child : NodePlan.children)
		{
			EmitSceneNode(Child, SceneUid, false);
		}
	};

	EmitSceneNode(Plan.root_node, FString(), true);

	// 5. Emit saved SketchUp scenes as cameras grouped under a "Scenes" actor (SPEC section 14, #13).
	// Cameras are created only by the level pipeline (Import Into Level), never on Content Browser imports (D-19).
	if (!Plan.cameras.empty())
	{
		const FString RootSceneUid = TEXT("\\Scene\\root");
		const FString ScenesPlacementUid = TEXT("root/scenes");
		const FString ScenesSceneUid = TEXT("\\Scene\\root/scenes");

		UInterchangeSceneNode* ScenesNode = NewObject<UInterchangeSceneNode>(&BaseNodeContainer);
		ScenesNode->InitializeNode(ScenesSceneUid, TEXT("Scenes"), EInterchangeNodeContainerType::TranslatedScene);
		ScenesNode->SetDisplayLabel(TEXT("Scenes"));
		BaseNodeContainer.AddNode(ScenesNode);
		BaseNodeContainer.SetNodeParentUid(ScenesSceneUid, RootSceneUid);
		ScenesNode->SetCustomLocalTransform(&BaseNodeContainer, FTransform::Identity);
		ScenesNode->SetCustomActorVisibility(true);
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			ScenesNode,
			SketchUpNameAttributeKey,
			TEXT("Scenes"),
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
			ScenesNode,
			PlacementUidAttributeKey,
			ScenesPlacementUid,
			FString());
		UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_Boolean(
			ScenesNode,
			IsCameraNodeAttributeKey,
			true,
			FString());

		for (const openskp_unreal::PlannedCamera& Cam : Plan.cameras)
		{
			const FString CamUid = Utf8ToFString(Cam.uid);
			const FString CamLabel = Utf8ToFString(Cam.name);
			const FString CamAssetUid = FString::Printf(TEXT("\\Camera\\%s"), *CamUid);

			UInterchangeStandardCameraNode* CamAssetNode =
				NewObject<UInterchangeStandardCameraNode>(&BaseNodeContainer);
			CamAssetNode->InitializeNode(
				CamAssetUid,
				CamLabel,
				EInterchangeNodeContainerType::TranslatedAsset);
			CamAssetNode->SetCustomProjectionMode(
				Cam.parallel
					? EInterchangeCameraProjectionType::Orthographic
					: EInterchangeCameraProjectionType::Perspective);
			CamAssetNode->SetCustomAspectRatio(static_cast<float>(Cam.aspect_ratio));
			if (Cam.parallel)
			{
				CamAssetNode->SetCustomWidth(static_cast<float>(Cam.ortho_width_16_9_cm));
			}
			else
			{
				CamAssetNode->SetCustomFieldOfView(static_cast<float>(Cam.fov_horizontal_16_9_deg));
			}
			BaseNodeContainer.AddNode(CamAssetNode);

			const FString CamPlacementUid = FString::Printf(TEXT("root/scenes/%s"), *CamUid);
			const FString CamSceneUid = FString::Printf(TEXT("\\Scene\\%s"), *CamPlacementUid);
			UInterchangeSceneNode* CamSceneNode = NewObject<UInterchangeSceneNode>(&BaseNodeContainer);
			CamSceneNode->InitializeNode(
				CamSceneUid,
				CamLabel,
				EInterchangeNodeContainerType::TranslatedScene);
			CamSceneNode->SetDisplayLabel(CamLabel);
			BaseNodeContainer.AddNode(CamSceneNode);
			BaseNodeContainer.SetNodeParentUid(CamSceneUid, ScenesSceneUid);
			CamSceneNode->SetCustomLocalTransform(&BaseNodeContainer, Matrix16ToFTransform(Cam.world_matrix_ue));
			CamSceneNode->SetCustomAssetInstanceUid(CamAssetUid);
			CamSceneNode->SetCustomActorVisibility(true);
			UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
				CamSceneNode,
				SketchUpNameAttributeKey,
				CamLabel,
				FString());
			UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_FString(
				CamSceneNode,
				PlacementUidAttributeKey,
				CamPlacementUid,
				FString());
			UInterchangeUserDefinedAttributesAPI::CreateUserDefinedAttribute_Boolean(
				CamSceneNode,
				IsCameraNodeAttributeKey,
				true,
				FString());
		}
	}

	return true;
}

void UOpenSKPTranslator::PopulateMeshDescriptionFromPlannedMesh(
	const openskp_unreal::PlannedMesh& MeshPlan,
	FMeshDescription& OutMeshDescription,
	UInterchangeResultsContainer* ResultsContainer,
	const FString& SourceFilename,
	int32* OutSkippedTriangles)
{
	OutMeshDescription.Empty();

	FStaticMeshAttributes Attributes(OutMeshDescription);
	Attributes.Register();

	TVertexAttributesRef<FVector3f> VertexPositions = Attributes.GetVertexPositions();
	TVertexInstanceAttributesRef<FVector3f> VertexInstanceNormals = Attributes.GetVertexInstanceNormals();
	TVertexInstanceAttributesRef<FVector2f> VertexInstanceUVs = Attributes.GetVertexInstanceUVs();
	if (VertexInstanceUVs.GetNumChannels() < 1)
	{
		VertexInstanceUVs.SetNumChannels(1);
	}
	TPolygonGroupAttributesRef<FName> PolygonGroupSlotNames = Attributes.GetPolygonGroupMaterialSlotNames();

	OutMeshDescription.ReserveNewPolygonGroups(static_cast<int32>(MeshPlan.sections.size()));
	OutMeshDescription.ReserveNewVertices(static_cast<int32>(MeshPlan.vertex_count));
	OutMeshDescription.ReserveNewVertexInstances(static_cast<int32>(MeshPlan.vertex_count));
	OutMeshDescription.ReserveNewTriangles(static_cast<int32>(MeshPlan.triangle_count));

	// Weld FVertex positions across all sections of this mesh while keeping one FVertexInstance per
	// plan vertex so OpenSKP's normals and UVs are preserved and shared edges connect adjacent triangles.
	TMap<FVector3f, FVertexID> WeldedVerticesByPosition;
	WeldedVerticesByPosition.Reserve(static_cast<int32>(MeshPlan.vertex_count));

	int32 SkippedTriangles = 0;

	// Sections in MeshPlan.sections are already ordered A to Z by slot_name (SPEC section 5).
	for (const openskp_unreal::PlannedSection& Sec : MeshPlan.sections)
	{
		const FPolygonGroupID GroupID = OutMeshDescription.CreatePolygonGroup();
		PolygonGroupSlotNames[GroupID] = FName(*Utf8ToFString(Sec.slot_name));

		const std::size_t NumVerts = Sec.positions_cm.size();
		TArray<FVertexID> SectionVertexIds;
		TArray<FVertexInstanceID> SectionVertexInstances;
		SectionVertexIds.Reserve(static_cast<int32>(NumVerts));
		SectionVertexInstances.Reserve(static_cast<int32>(NumVerts));

		for (std::size_t v = 0; v < NumVerts; ++v)
		{
			const FVector3f Position = NormalizeNegativeZero(Sec.positions_cm[v]);
			FVertexID VertexID;
			if (const FVertexID* ExistingVertexID = WeldedVerticesByPosition.Find(Position))
			{
				VertexID = *ExistingVertexID;
			}
			else
			{
				VertexID = OutMeshDescription.CreateVertex();
				VertexPositions[VertexID] = Position;
				WeldedVerticesByPosition.Add(Position, VertexID);
			}

			const FVertexInstanceID InstanceID = OutMeshDescription.CreateVertexInstance(VertexID);
			const openskp_unreal::Vec3f& Nrm = Sec.normals[v];
			VertexInstanceNormals[InstanceID] = FVector3f(Nrm.x, Nrm.y, Nrm.z);

			const openskp_unreal::Vec2f& UV = Sec.uvs[v];
			VertexInstanceUVs.Set(InstanceID, 0, FVector2f(UV.x, UV.y));

			SectionVertexIds.Add(VertexID);
			SectionVertexInstances.Add(InstanceID);
		}

		const std::size_t NumTris = Sec.indices.size() / 3;
		for (std::size_t t = 0; t < NumTris; ++t)
		{
			const std::uint32_t i0 = Sec.indices[t * 3 + 0];
			const std::uint32_t i1 = Sec.indices[t * 3 + 1];
			const std::uint32_t i2 = Sec.indices[t * 3 + 2];

			if (i0 < NumVerts && i1 < NumVerts && i2 < NumVerts &&
				i0 != i1 && i1 != i2 && i0 != i2)
			{
				const FVertexID V0 = SectionVertexIds[static_cast<int32>(i0)];
				const FVertexID V1 = SectionVertexIds[static_cast<int32>(i1)];
				const FVertexID V2 = SectionVertexIds[static_cast<int32>(i2)];
				if (V0 != V1 && V1 != V2 && V0 != V2)
				{
					// Keep triangle corner order as given by OpenSKP (SPEC section 4).
					const FVertexInstanceID TriCorners[3] = {
						SectionVertexInstances[static_cast<int32>(i0)],
						SectionVertexInstances[static_cast<int32>(i1)],
						SectionVertexInstances[static_cast<int32>(i2)],
					};
					OutMeshDescription.CreateTriangle(GroupID, TriCorners);
				}
				else
				{
					++SkippedTriangles;
				}
			}
			else
			{
				++SkippedTriangles;
			}
		}
	}

	if (OutSkippedTriangles)
	{
		*OutSkippedTriangles = SkippedTriangles;
	}

	if (SkippedTriangles > 0)
	{
		const FString MeshName = Utf8ToFString(MeshPlan.asset_name);
		const FString WarningMsg = FString::Printf(
			TEXT("Mesh '%s': skipped %d degenerate or out-of-range %s."),
			*MeshName,
			SkippedTriangles,
			SkippedTriangles == 1 ? TEXT("triangle") : TEXT("triangles"));

		if (ResultsContainer)
		{
			if (UInterchangeResultWarning_Generic* WarningResult = ResultsContainer->Add<UInterchangeResultWarning_Generic>())
			{
				WarningResult->SourceAssetName = SourceFilename;
				WarningResult->DestinationAssetName = MeshName;
				WarningResult->AssetType = UStaticMesh::StaticClass();
				WarningResult->Text = FText::FromString(WarningMsg);
			}
		}
		else
		{
			UE_LOG(LogOpenSKPTranslator, Warning, TEXT("%s"), *WarningMsg);
		}
	}

	// Hard and soft edges follow directly from OpenSKP's vertex normals without recomputing normals (SPEC section 5).
	FStaticMeshOperations::DetermineEdgeHardnessesFromVertexInstanceNormals(OutMeshDescription);
}

TOptional<UE::Interchange::FMeshPayloadData> UOpenSKPTranslator::GetMeshPayloadData(
	const FInterchangeMeshPayLoadKey& PayLoadKey,
	const UE::Interchange::FAttributeStorage& PayloadAttributes) const
{
	const TSharedPtr<openskp_unreal::LoadedImportPlan, ESPMode::ThreadSafe> Loaded = EnsurePlanLoaded();
	if (!Loaded.IsValid() || !Loaded->ok() || Loaded->plan() == nullptr)
	{
		return {};
	}

	int32 MeshIdx = INDEX_NONE;
	if (!LexTryParseString(MeshIdx, *PayLoadKey.UniqueId))
	{
		return {};
	}

	const openskp_unreal::ImportPlan& Plan = *Loaded->plan();
	if (MeshIdx < 0 || static_cast<std::size_t>(MeshIdx) >= Plan.meshes.size())
	{
		return {};
	}

	const FString SourceFilename = SourceData ? SourceData->GetFilename() : FString();
	UE::Interchange::FMeshPayloadData Payload;
	PopulateMeshDescriptionFromPlannedMesh(
		Plan.meshes[static_cast<std::size_t>(MeshIdx)],
		Payload.MeshDescription,
		Results.Get(),
		SourceFilename);

	FTransform GlobalTransform = FTransform::Identity;
	const UE::Interchange::FAttributeKey GlobalTransformKey{
		UE::Interchange::MeshPayload::Attributes::MeshGlobalTransform
	};
	if (PayloadAttributes.ContainAttribute(GlobalTransformKey))
	{
		PayloadAttributes.GetAttributeHandle<FTransform>(GlobalTransformKey).Get(GlobalTransform);
		if (!GlobalTransform.Equals(FTransform::Identity))
		{
			FStaticMeshOperations::ApplyTransform(Payload.MeshDescription, GlobalTransform, /*bUseApplicationScale=*/true);
		}
	}

	return Payload;
}

TOptional<UE::Interchange::FImportImage> UOpenSKPTranslator::DecodeTexturePayloadFromPlan(
	const openskp_unreal::ImportPlan& Plan,
	std::size_t TexIdx,
	UInterchangeResultsContainer* ResultsContainer,
	const FString& SourceFilename)
{
	if (TexIdx >= Plan.textures.size())
	{
		return {};
	}

	const openskp_unreal::PlannedTexture& TexPlan = Plan.textures[TexIdx];
	auto ReportDecodeFailure = [&]()
	{
		const FString TexFilename = !TexPlan.filename.empty()
			? Utf8ToFString(TexPlan.filename)
			: Utf8ToFString(TexPlan.asset_name);

		TArray<FString> UsingMaterials;
		for (const openskp_unreal::PlannedMaterial& Mat : Plan.materials)
		{
			if (Mat.texture_index.has_value() && *Mat.texture_index == TexIdx)
			{
				const FString AssetName = Utf8ToFString(Mat.asset_name);
				const FString SourceName = Utf8ToFString(Mat.source_name);
				if (!SourceName.IsEmpty() && SourceName != AssetName)
				{
					UsingMaterials.Add(FString::Printf(TEXT("'%s' (%s)"), *SourceName, *AssetName));
				}
				else
				{
					UsingMaterials.Add(FString::Printf(TEXT("'%s'"), *AssetName));
				}
			}
		}

		const FString MaterialsDesc = UsingMaterials.Num() > 0
			? FString::Join(UsingMaterials, TEXT(", "))
			: TEXT("(none)");
		const FString WarningMsg = FString::Printf(
			TEXT("Failed to decode texture '%s' used by material(s): %s."),
			*TexFilename,
			*MaterialsDesc);

		if (ResultsContainer)
		{
			if (UInterchangeResultWarning_Generic* WarningResult = ResultsContainer->Add<UInterchangeResultWarning_Generic>())
			{
				WarningResult->SourceAssetName = SourceFilename;
				WarningResult->DestinationAssetName = Utf8ToFString(TexPlan.asset_name);
				WarningResult->AssetType = UTexture2D::StaticClass();
				WarningResult->Text = FText::FromString(WarningMsg);
			}
		}
		else
		{
			UE_LOG(LogOpenSKPTranslator, Warning, TEXT("%s"), *WarningMsg);
		}
	};

	if (TexPlan.bytes.empty())
	{
		ReportDecodeFailure();
		return {};
	}

	FImage DecodedImage;
	if (!FImageUtils::DecompressImage(TexPlan.bytes.data(), static_cast<int64>(TexPlan.bytes.size()), DecodedImage) ||
		DecodedImage.SizeX <= 0 || DecodedImage.SizeY <= 0)
	{
		ReportDecodeFailure();
		return {};
	}

	if (DecodedImage.Format != ERawImageFormat::BGRA8 || DecodedImage.GammaSpace != EGammaSpace::sRGB)
	{
		DecodedImage.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
	}

	UE::Interchange::FImportImage Payload;
	Payload.Init2DWithParams(
		DecodedImage.SizeX,
		DecodedImage.SizeY,
		TSF_BGRA8,
		/*bInSRGB=*/true,
		/*bShouldAllocateRawData=*/true);

	const int64 ExpectedBytes = Payload.ComputeBufferSize();
	if (ExpectedBytes <= 0 || DecodedImage.RawData.Num() < ExpectedBytes)
	{
		ReportDecodeFailure();
		return {};
	}

	FMemory::Memcpy(Payload.RawData.GetData(), DecodedImage.RawData.GetData(), ExpectedBytes);
	return Payload;
}

TOptional<UE::Interchange::FImportImage> UOpenSKPTranslator::GetTexturePayloadData(
	const FString& PayloadKey,
	TOptional<FString>& AlternateTexturePath) const
{
	const TSharedPtr<openskp_unreal::LoadedImportPlan, ESPMode::ThreadSafe> Loaded = EnsurePlanLoaded();
	if (!Loaded.IsValid() || !Loaded->ok() || Loaded->plan() == nullptr)
	{
		return {};
	}

	int32 TexIdx = INDEX_NONE;
	if (!LexTryParseString(TexIdx, *PayloadKey))
	{
		return {};
	}

	const openskp_unreal::ImportPlan& Plan = *Loaded->plan();
	if (TexIdx < 0 || static_cast<std::size_t>(TexIdx) >= Plan.textures.size())
	{
		return {};
	}

	const FString SourceFilename = SourceData ? SourceData->GetFilename() : FString();
	return DecodeTexturePayloadFromPlan(
		Plan,
		static_cast<std::size_t>(TexIdx),
		Results.Get(),
		SourceFilename);
}
