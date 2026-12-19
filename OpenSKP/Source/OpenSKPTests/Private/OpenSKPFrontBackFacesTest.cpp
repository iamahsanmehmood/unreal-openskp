// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include <cmath>
#include <string_view>

#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/EngineTypes.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "IAssetTools.h"
#include "InterchangeAssetImportData.h"
#include "InterchangeGenericAssetsPipelineSharedSettings.h"
#include "InterchangeGenericMeshPipeline.h"
#include "InterchangeManager.h"
#include "Interfaces/IPluginManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "OpenSKPCore/ImportPlan.h"
#include "OpenSKPPipeline.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "StaticMeshResources.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	FString FrontBackUtf8ToFString(std::string_view Str)
	{
		const FUTF8ToTCHAR Conv(Str.data(), static_cast<int32>(Str.size()));
		return FString(Conv.Length(), Conv.Get());
	}

	bool FrontBackAsciiCaseInsensitiveLess(const FString& A, const FString& B)
	{
		const FTCHARToUTF8 Utf8A(*A);
		const FTCHARToUTF8 Utf8B(*B);
		return openskp_unreal::AsciiCaseInsensitiveLess(
			std::string_view(Utf8A.Get(), static_cast<std::size_t>(Utf8A.Length())),
			std::string_view(Utf8B.Get(), static_cast<std::size_t>(Utf8B.Length())));
	}

	FString FindFrontBackRepoFile(const FString& RelativeFromRepoRoot)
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

	bool LoadFrontBackExpectedJson(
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

	int32 RoundFrontBackSrgbByte255(double Value)
	{
		const double Clamped = Value < 0.0 ? 0.0 : (Value > 1.0 ? 1.0 : Value);
		return static_cast<int32>(std::lround(Clamped * 255.0));
	}

	void ClearFrontBackDirtyPackages(const FString& BaseContentPath)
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

	void VerifyFrontAndBackModelImport(
		FAutomationTestBase& Test,
		const FString& ModelStem,
		const FString& SkpPath,
		const FString& ExpectedJsonPath,
		const FString& BaseContentPath,
		TMap<FString, UStaticMesh*>& OutMeshesByName,
		TMap<FString, UMaterialInstanceConstant*>& OutMaterialsByName)
	{
		OutMeshesByName.Empty();
		OutMaterialsByName.Empty();

		TSharedPtr<FJsonObject> ExpectedRoot;
		if (!LoadFrontBackExpectedJson(Test, ExpectedJsonPath, ExpectedRoot))
		{
			return;
		}

		const TSharedPtr<FJsonObject>* CountsObjPtr = nullptr;
		if (!ExpectedRoot->TryGetObjectField(TEXT("counts"), CountsObjPtr) || !CountsObjPtr || !CountsObjPtr->IsValid())
		{
			Test.AddError(TEXT("expected JSON missing 'counts'"));
			return;
		}
		const int32 ExpectedMeshCount = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("meshes")));
		const int32 ExpectedTotalSections = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("mesh_sections")));
		const int32 ExpectedTotalTriangles = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("triangles")));
		const int32 ExpectedTotalBackTriangles = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("back_triangles")));
		const int32 ExpectedMaterialCount = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("materials")));

		const TArray<TSharedPtr<FJsonValue>>* ExpectedMeshesJson = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* ExpectedMaterialsJson = nullptr;
		if (!ExpectedRoot->TryGetArrayField(TEXT("meshes"), ExpectedMeshesJson) || !ExpectedMeshesJson ||
			!ExpectedRoot->TryGetArrayField(TEXT("materials"), ExpectedMaterialsJson) || !ExpectedMaterialsJson)
		{
			Test.AddError(TEXT("expected JSON missing 'meshes' or 'materials' array"));
			return;
		}

		const FTCHARToUTF8 Utf8SkpPath(*SkpPath);
		const openskp_unreal::LoadedImportPlan LoadedPlan =
			openskp_unreal::LoadedImportPlan::FromFile(
				std::string_view(Utf8SkpPath.Get(), static_cast<std::size_t>(Utf8SkpPath.Length())));
		Test.TestTrue(FString::Printf(TEXT("[%s] LoadedImportPlan::FromFile succeeded"), *ModelStem), LoadedPlan.ok());
		if (!LoadedPlan.ok() || LoadedPlan.plan() == nullptr)
		{
			return;
		}
		const openskp_unreal::ImportPlan& Plan = *LoadedPlan.plan();
		Test.TestEqual(
			FString::Printf(TEXT("[%s] plan total_back_triangles == counts.back_triangles"), *ModelStem),
			static_cast<int32>(Plan.total_back_triangles),
			ExpectedTotalBackTriangles);

		TMap<FString, const openskp_unreal::PlannedMesh*> PlannedMeshByAssetName;
		for (const openskp_unreal::PlannedMesh& PM : Plan.meshes)
		{
			PlannedMeshByAssetName.Add(FrontBackUtf8ToFString(PM.asset_name), &PM);
		}
		TMap<FString, const openskp_unreal::PlannedMaterial*> PlannedMatByAssetName;
		for (const openskp_unreal::PlannedMaterial& PM : Plan.materials)
		{
			PlannedMatByAssetName.Add(FrontBackUtf8ToFString(PM.asset_name), &PM);
		}

		FAssetRegistryModule& AssetRegistryModule =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		TArray<FAssetData> CreatedAssets;
		AssetRegistryModule.Get().GetAssetsByPath(FName(*BaseContentPath), CreatedAssets, /*bRecursive=*/true);

		const FString ExpectedMeshesFolder = BaseContentPath + TEXT("/") + ModelStem + TEXT("/StaticMeshes");
		const FString ExpectedMaterialsFolder = BaseContentPath + TEXT("/") + ModelStem + TEXT("/Materials");

		for (const FAssetData& AssetData : CreatedAssets)
		{
			if (UObject* Obj = AssetData.GetAsset())
			{
				if (UStaticMesh* SM = Cast<UStaticMesh>(Obj))
				{
					Test.TestEqual(
						FString::Printf(TEXT("[%s] mesh '%s' folder path"), *ModelStem, *SM->GetName()),
						AssetData.PackagePath.ToString(),
						ExpectedMeshesFolder);
					OutMeshesByName.Add(SM->GetName(), SM);
				}
				else if (UMaterialInterface* MatIfc = Cast<UMaterialInterface>(Obj))
				{
					UMaterialInstanceConstant* MIC = Cast<UMaterialInstanceConstant>(MatIfc);
					Test.TestNotNull(
						FString::Printf(TEXT("[%s] material '%s' is a UMaterialInstanceConstant"), *ModelStem, *MatIfc->GetName()),
						MIC);
					if (MIC)
					{
						Test.TestEqual(
							FString::Printf(TEXT("[%s] material '%s' folder path"), *ModelStem, *MIC->GetName()),
							AssetData.PackagePath.ToString(),
							ExpectedMaterialsFolder);
						OutMaterialsByName.Add(MIC->GetName(), MIC);
					}
				}
			}
		}

		Test.TestEqual(
			FString::Printf(TEXT("[%s] imported Static Mesh count == counts.meshes"), *ModelStem),
			OutMeshesByName.Num(),
			ExpectedMeshCount);
		Test.TestEqual(
			FString::Printf(TEXT("[%s] imported Material Instance count == counts.materials"), *ModelStem),
			OutMaterialsByName.Num(),
			ExpectedMaterialCount);

		// 1. Check every imported Material Instance against expected["materials"] (colour within 1/255, TwoSided):
		constexpr double kSrgbTolerance = 1.0 / 255.0;
		TArray<bool> MatchedExpectedJsonMat;
		MatchedExpectedJsonMat.Init(false, ExpectedMaterialsJson->Num());

		for (const TPair<FString, UMaterialInstanceConstant*>& Pair : OutMaterialsByName)
		{
			const FString& MatName = Pair.Key;
			UMaterialInstanceConstant* MIC = Pair.Value;
			if (!MIC)
			{
				continue;
			}
			const FString MatLabel = FString::Printf(TEXT("[%s/%s]"), *ModelStem, *MatName);
			const openskp_unreal::PlannedMaterial* const* PlannedMatPtr = PlannedMatByAssetName.Find(MatName);
			Test.TestNotNull(*(MatLabel + TEXT(" matches PlannedMaterial")), PlannedMatPtr);
			if (!PlannedMatPtr || !*PlannedMatPtr)
			{
				continue;
			}
			const openskp_unreal::PlannedMaterial& PM = **PlannedMatPtr;

			const FString ExpectedParentName = FrontBackUtf8ToFString(
				openskp_unreal::SelectParentMaterialAssetName(PM.alpha_mode, PM.double_sided));
			Test.TestTrue(
				*(MatLabel + TEXT(" Parent matches D-15 parent")),
				MIC->Parent != nullptr && MIC->Parent->GetName() == ExpectedParentName);
			Test.TestEqual(*(MatLabel + TEXT(" IsTwoSided")), MIC->IsTwoSided(), PM.double_sided);

			FLinearColor ActualLinear(0.0f, 0.0f, 0.0f, 0.0f);
			Test.TestTrue(
				*(MatLabel + TEXT(" exposes BaseColorFactor")),
				MIC->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")), ActualLinear));

			const double ActualSrgb[4] = {
				static_cast<double>(openskp_unreal::LinearToSrgbChannel(ActualLinear.R)),
				static_cast<double>(openskp_unreal::LinearToSrgbChannel(ActualLinear.G)),
				static_cast<double>(openskp_unreal::LinearToSrgbChannel(ActualLinear.B)),
				static_cast<double>(ActualLinear.A),
			};

			const FString ExpectedSourceName = FrontBackUtf8ToFString(PM.source_name);
			int32 MatchedMatIdx = INDEX_NONE;
			for (int32 j = 0; j < ExpectedMaterialsJson->Num(); ++j)
			{
				if (MatchedExpectedJsonMat[j])
				{
					continue;
				}
				const TSharedPtr<FJsonObject> ExpMat = (*ExpectedMaterialsJson)[j]->AsObject();
				if (!ExpMat.IsValid() ||
					ExpMat->GetStringField(TEXT("name")) != ExpectedSourceName ||
					ExpMat->GetBoolField(TEXT("double_sided")) != PM.double_sided)
				{
					continue;
				}
				const TArray<TSharedPtr<FJsonValue>>& ExpColor = ExpMat->GetArrayField(TEXT("base_color"));
				if (ExpColor.Num() == 4 &&
					RoundFrontBackSrgbByte255(ExpColor[0]->AsNumber()) == RoundFrontBackSrgbByte255(ActualSrgb[0]) &&
					RoundFrontBackSrgbByte255(ExpColor[1]->AsNumber()) == RoundFrontBackSrgbByte255(ActualSrgb[1]) &&
					RoundFrontBackSrgbByte255(ExpColor[2]->AsNumber()) == RoundFrontBackSrgbByte255(ActualSrgb[2]) &&
					RoundFrontBackSrgbByte255(ExpColor[3]->AsNumber()) == RoundFrontBackSrgbByte255(ActualSrgb[3]))
				{
					MatchedMatIdx = j;
					break;
				}
			}

			Test.TestTrue(*(MatLabel + TEXT(" matched expected JSON material")), MatchedMatIdx != INDEX_NONE);
			if (MatchedMatIdx != INDEX_NONE)
			{
				MatchedExpectedJsonMat[MatchedMatIdx] = true;
				const TSharedPtr<FJsonObject> ExpMat = (*ExpectedMaterialsJson)[MatchedMatIdx]->AsObject();
				const TArray<TSharedPtr<FJsonValue>>& ExpColor = ExpMat->GetArrayField(TEXT("base_color"));
				for (int32 c = 0; c < 4; ++c)
				{
					Test.TestTrue(
						FString::Printf(TEXT("%s sRGB[%d] within 1/255"), *MatLabel, c),
						std::abs(ActualSrgb[c] - ExpColor[c]->AsNumber()) <= kSrgbTolerance);
				}
			}
		}

		// 2. Check every imported Static Mesh (build settings, LOD0 sections, front + back triangles, normals, slots):
		int32 ActualTotalSections = 0;
		int32 ActualTotalRenderTriangles = 0;
		int32 ActualTotalMeshDescTriangles = 0;
		int32 AlignedTriangleNormals = 0;
		TArray<bool> MatchedExpectedJsonMesh;
		MatchedExpectedJsonMesh.Init(false, ExpectedMeshesJson->Num());

		for (const TPair<FString, UStaticMesh*>& Pair : OutMeshesByName)
		{
			const FString& MeshName = Pair.Key;
			UStaticMesh* SM = Pair.Value;
			if (!SM)
			{
				continue;
			}
			const FString MeshLabel = FString::Printf(TEXT("[%s/%s]"), *ModelStem, *MeshName);

			// D-10 & D-18: normals are never recomputed and coplanar front/back triangles are never dropped.
			if (const UInterchangeAssetImportData* ImportData = Cast<UInterchangeAssetImportData>(SM->GetAssetImportData()))
			{
				bool bFoundPipeline = false;
				for (UObject* PipelineObj : ImportData->GetPipelines())
				{
					if (const UOpenSKPPipeline* Pipeline = Cast<UOpenSKPPipeline>(PipelineObj))
					{
						bFoundPipeline = true;
						if (Pipeline->CommonMeshesProperties)
						{
							Test.TestFalse(*(MeshLabel + TEXT(" bRecomputeNormals == false")), Pipeline->CommonMeshesProperties->bRecomputeNormals);
							Test.TestFalse(*(MeshLabel + TEXT(" bRemoveDegenerates == false")), Pipeline->CommonMeshesProperties->bRemoveDegenerates);
							Test.TestTrue(*(MeshLabel + TEXT(" bKeepSectionsSeparate == true")), Pipeline->CommonMeshesProperties->bKeepSectionsSeparate);
						}
					}
				}
				Test.TestTrue(*(MeshLabel + TEXT(" imported via UOpenSKPPipeline")), bFoundPipeline);
			}
			if (SM->GetNumSourceModels() > 0)
			{
				const FMeshBuildSettings& BuildSettings = SM->GetSourceModel(0).BuildSettings;
				Test.TestFalse(*(MeshLabel + TEXT(" BuildSettings.bRecomputeNormals == false")), BuildSettings.bRecomputeNormals);
				Test.TestFalse(*(MeshLabel + TEXT(" BuildSettings.bRemoveDegenerates == false")), BuildSettings.bRemoveDegenerates);
			}

			const FStaticMeshRenderData* RenderData = SM->GetRenderData();
			Test.TestTrue(*(MeshLabel + TEXT(" has LOD0 render data")), RenderData != nullptr && RenderData->LODResources.Num() > 0);
			if (!RenderData || RenderData->LODResources.Num() == 0)
			{
				continue;
			}

			const FStaticMeshLODResources& LOD0 = RenderData->LODResources[0];
			const int32 NumSections = LOD0.Sections.Num();
			int32 MeshRenderTris = 0;
			for (int32 s = 0; s < NumSections; ++s)
			{
				MeshRenderTris += static_cast<int32>(LOD0.Sections[s].NumTriangles);
			}
			ActualTotalSections += NumSections;
			ActualTotalRenderTriangles += MeshRenderTris;

			const FMeshDescription* SourceMeshDesc = SM->GetMeshDescription(0);
			Test.TestNotNull(*(MeshLabel + TEXT(" has LOD0 FMeshDescription")), SourceMeshDesc);
			if (SourceMeshDesc)
			{
				const int32 MeshDescTris = SourceMeshDesc->Triangles().Num();
				ActualTotalMeshDescTriangles += MeshDescTris;
				Test.TestEqual(*(MeshLabel + TEXT(" render triangles == FMeshDescription triangles")), MeshRenderTris, MeshDescTris);

				FStaticMeshConstAttributes SourceAttrs(*SourceMeshDesc);
				const TVertexInstanceAttributesConstRef<FVector3f> ImportedVertNormals = SourceAttrs.GetVertexInstanceNormals();

				FMeshDescription CopyDesc = *SourceMeshDesc;
				FStaticMeshAttributes CopyAttrs(CopyDesc);
				CopyAttrs.RegisterTriangleNormalAndTangentAttributes();
				FStaticMeshOperations::ComputeTriangleTangentsAndNormals(CopyDesc);
				const TTriangleAttributesConstRef<FVector3f> GeometricTriNormals = CopyAttrs.GetTriangleNormals();

				for (const FTriangleID TriID : SourceMeshDesc->Triangles().GetElementIDs())
				{
					const TArrayView<const FVertexInstanceID> Corners = SourceMeshDesc->GetTriangleVertexInstances(TriID);
					if (Corners.Num() == 3)
					{
						const FVector3f AvgImportedNormal =
							(ImportedVertNormals[Corners[0]] + ImportedVertNormals[Corners[1]] + ImportedVertNormals[Corners[2]]).GetSafeNormal();
						if (FVector3f::DotProduct(GeometricTriNormals[TriID], AvgImportedNormal) > 0.5f)
						{
							++AlignedTriangleNormals;
						}
					}
				}
			}

			const TArray<FStaticMaterial>& StaticMaterials = SM->GetStaticMaterials();
			Test.TestEqual(*(MeshLabel + TEXT(" StaticMaterials.Num == LOD0 sections")), StaticMaterials.Num(), NumSections);
			for (int32 s = 1; s < StaticMaterials.Num(); ++s)
			{
				Test.TestTrue(
					*(MeshLabel + TEXT(" slots ordered A to Z")),
					!FrontBackAsciiCaseInsensitiveLess(
						StaticMaterials[s].MaterialSlotName.ToString(),
						StaticMaterials[s - 1].MaterialSlotName.ToString()));
			}

			const openskp_unreal::PlannedMesh* const* PlannedMeshPtr = PlannedMeshByAssetName.Find(MeshName);
			Test.TestNotNull(*(MeshLabel + TEXT(" matches PlannedMesh")), PlannedMeshPtr);
			if (PlannedMeshPtr && *PlannedMeshPtr)
			{
				const openskp_unreal::PlannedMesh& PM = **PlannedMeshPtr;
				Test.TestEqual(*(MeshLabel + TEXT(" section count == PlannedMesh")), NumSections, static_cast<int32>(PM.sections.size()));
				Test.TestEqual(*(MeshLabel + TEXT(" triangle count == PlannedMesh")), MeshRenderTris, static_cast<int32>(PM.triangle_count));

				for (int32 s = 0; s < FMath::Min(StaticMaterials.Num(), static_cast<int32>(PM.sections.size())); ++s)
				{
					const openskp_unreal::PlannedSection& PlannedSec = PM.sections[static_cast<std::size_t>(s)];
					const FString ExpectedSlotName = FrontBackUtf8ToFString(PlannedSec.slot_name);
					Test.TestEqual(
						FString::Printf(TEXT("%s slot[%d] name"), *MeshLabel, s),
						StaticMaterials[s].MaterialSlotName.ToString(),
						ExpectedSlotName);

					if (PlannedSec.material_index < Plan.materials.size())
					{
						const FString ExpectedMatAssetName = FrontBackUtf8ToFString(Plan.materials[PlannedSec.material_index].asset_name);
						UMaterialInstanceConstant* const* ExpectedMIC = OutMaterialsByName.Find(ExpectedMatAssetName);
						Test.TestNotNull(
							FString::Printf(TEXT("%s slot '%s' target MIC '%s' exists"), *MeshLabel, *ExpectedSlotName, *ExpectedMatAssetName),
							ExpectedMIC);
						if (ExpectedMIC)
						{
							Test.TestTrue(
								FString::Printf(TEXT("%s slot '%s' assigned to MIC '%s'"), *MeshLabel, *ExpectedSlotName, *ExpectedMatAssetName),
								StaticMaterials[s].MaterialInterface == *ExpectedMIC);
						}
					}
				}

				TArray<FString> ActualSourceMatNames;
				for (const openskp_unreal::PlannedSection& Sec : PM.sections)
				{
					ActualSourceMatNames.Add(FrontBackUtf8ToFString(Sec.material_source_name));
				}
				ActualSourceMatNames.Sort();

				int32 MatchedMeshIdx = INDEX_NONE;
				for (int32 j = 0; j < ExpectedMeshesJson->Num(); ++j)
				{
					if (MatchedExpectedJsonMesh[j])
					{
						continue;
					}
					const TSharedPtr<FJsonObject> ExpMesh = (*ExpectedMeshesJson)[j]->AsObject();
					if (!ExpMesh.IsValid())
					{
						continue;
					}
					if (ExpMesh->GetStringField(TEXT("definition")) != FrontBackUtf8ToFString(PM.definition_name) ||
						static_cast<int32>(ExpMesh->GetIntegerField(TEXT("sections"))) != NumSections ||
						static_cast<int32>(ExpMesh->GetIntegerField(TEXT("triangles"))) != MeshRenderTris ||
						static_cast<int32>(ExpMesh->GetIntegerField(TEXT("back_triangles"))) != static_cast<int32>(PM.back_triangle_count))
					{
						continue;
					}
					const TArray<TSharedPtr<FJsonValue>>& ExpMatArr = ExpMesh->GetArrayField(TEXT("materials"));
					TArray<FString> ExpSourceMatNames;
					for (const TSharedPtr<FJsonValue>& Val : ExpMatArr)
					{
						ExpSourceMatNames.Add(Val->AsString());
					}
					ExpSourceMatNames.Sort();
					if (ActualSourceMatNames == ExpSourceMatNames)
					{
						MatchedMeshIdx = j;
						break;
					}
				}

				Test.TestTrue(*(MeshLabel + TEXT(" matched entry in expected JSON")), MatchedMeshIdx != INDEX_NONE);
				if (MatchedMeshIdx != INDEX_NONE)
				{
					MatchedExpectedJsonMesh[MatchedMeshIdx] = true;
				}
			}
		}

		Test.TestEqual(FString::Printf(TEXT("[%s] total sections == counts.mesh_sections"), *ModelStem), ActualTotalSections, ExpectedTotalSections);
		Test.TestEqual(FString::Printf(TEXT("[%s] total render triangles == counts.triangles"), *ModelStem), ActualTotalRenderTriangles, ExpectedTotalTriangles);
		Test.TestEqual(FString::Printf(TEXT("[%s] total FMeshDescription triangles == counts.triangles"), *ModelStem), ActualTotalMeshDescTriangles, ExpectedTotalTriangles);
		Test.TestEqual(FString::Printf(TEXT("[%s] every triangle normal agrees with preserved vertex normals"), *ModelStem), AlignedTriangleNormals, ExpectedTotalTriangles);
	}

	void VerifyPolygonGroupFacingAndMaterial(
		FAutomationTestBase& Test,
		const FString& Label,
		UStaticMesh* SM,
		const FString& SlotName,
		UMaterialInstanceConstant* ExpectedMIC,
		bool bExpectedTwoSided,
		int32 ExpectedTriangleCount,
		const FVector3f& ExpectedNormal,
		bool bExpectCoplanarYZero)
	{
		Test.TestNotNull(*(Label + TEXT(" StaticMesh exists")), SM);
		Test.TestNotNull(*(Label + TEXT(" ExpectedMIC exists")), ExpectedMIC);
		if (!SM || !ExpectedMIC)
		{
			return;
		}

		Test.TestEqual(*(Label + TEXT(" MIC IsTwoSided")), ExpectedMIC->IsTwoSided(), bExpectedTwoSided);

		bool bFoundStaticMaterialSlot = false;
		for (const FStaticMaterial& Slot : SM->GetStaticMaterials())
		{
			if (Slot.MaterialSlotName == FName(*SlotName))
			{
				bFoundStaticMaterialSlot = true;
				Test.TestTrue(*(Label + TEXT(" slot bound to ExpectedMIC")), Slot.MaterialInterface == ExpectedMIC);
				break;
			}
		}
		Test.TestTrue(*(Label + TEXT(" found FStaticMaterial slot ") + SlotName), bFoundStaticMaterialSlot);

		const FMeshDescription* SourceDesc = SM->GetMeshDescription(0);
		Test.TestNotNull(*(Label + TEXT(" has LOD0 FMeshDescription")), SourceDesc);
		if (!SourceDesc)
		{
			return;
		}

		FStaticMeshConstAttributes SourceAttrs(*SourceDesc);
		const TVertexAttributesConstRef<FVector3f> Positions = SourceAttrs.GetVertexPositions();
		const TVertexInstanceAttributesConstRef<FVector3f> ImportedVertNormals = SourceAttrs.GetVertexInstanceNormals();
		const TPolygonGroupAttributesConstRef<FName> GroupSlotNames = SourceAttrs.GetPolygonGroupMaterialSlotNames();

		FMeshDescription CopyDesc = *SourceDesc;
		FStaticMeshAttributes CopyAttrs(CopyDesc);
		CopyAttrs.RegisterTriangleNormalAndTangentAttributes();
		FStaticMeshOperations::ComputeTriangleTangentsAndNormals(CopyDesc);
		const TTriangleAttributesConstRef<FVector3f> GeometricTriNormals = CopyAttrs.GetTriangleNormals();

		FPolygonGroupID TargetGroup(INDEX_NONE);
		for (const FPolygonGroupID GroupID : SourceDesc->PolygonGroups().GetElementIDs())
		{
			if (GroupSlotNames[GroupID] == FName(*SlotName))
			{
				TargetGroup = GroupID;
				break;
			}
		}
		Test.TestTrue(*(Label + TEXT(" found PolygonGroup for slot ") + SlotName), TargetGroup != FPolygonGroupID(INDEX_NONE));
		if (TargetGroup == FPolygonGroupID(INDEX_NONE))
		{
			return;
		}

		int32 GroupTriCount = 0;
		for (const FTriangleID TriID : SourceDesc->Triangles().GetElementIDs())
		{
			if (SourceDesc->GetTrianglePolygonGroup(TriID) != TargetGroup)
			{
				continue;
			}
			++GroupTriCount;

			const float GeoDot = FVector3f::DotProduct(GeometricTriNormals[TriID], ExpectedNormal);
			Test.TestTrue(
				FString::Printf(TEXT("%s geometric triangle normal faces (%.1f, %.1f, %.1f) (dot=%.4f)"),
					*Label, ExpectedNormal.X, ExpectedNormal.Y, ExpectedNormal.Z, GeoDot),
				GeoDot > 0.999f);

			const TArrayView<const FVertexInstanceID> Corners = SourceDesc->GetTriangleVertexInstances(TriID);
			for (const FVertexInstanceID Corner : Corners)
			{
				const float VertDot = FVector3f::DotProduct(ImportedVertNormals[Corner], ExpectedNormal);
				Test.TestTrue(
					FString::Printf(TEXT("%s preserved vertex normal faces (%.1f, %.1f, %.1f) (dot=%.4f)"),
						*Label, ExpectedNormal.X, ExpectedNormal.Y, ExpectedNormal.Z, VertDot),
					VertDot > 0.999f);

				if (bExpectCoplanarYZero)
				{
					const FVertexID VertID = SourceDesc->GetVertexInstanceVertex(Corner);
					Test.TestTrue(
						*(Label + TEXT(" vertex lies on Y = 0 plane")),
						FMath::Abs(Positions[VertID].Y) < 1e-3f);
				}
			}
		}

		Test.TestEqual(*(Label + TEXT(" polygon group triangle count")), GroupTriCount, ExpectedTriangleCount);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPFrontAndBackTwoSidedImportTest,
	"OpenSKP.FrontAndBackFaces.TwoSidedImport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPFrontAndBackTwoSidedImportTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindFrontBackRepoFile(TEXT("tests/models/two_sided.skp"));
	const FString JsonPath = FindFrontBackRepoFile(TEXT("tests/expected/two_sided.json"));
	TestFalse(TEXT("Located tests/models/two_sided.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/two_sided.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	UWorld* TempWorld = UWorld::CreateWorld(
		EWorldType::Editor,
		/*bInformEngineOfWorld=*/false,
		TEXT("OpenSKPTwoSidedTestWorld"));
	TestNotNull(TEXT("Created isolated test world"), TempWorld);
	if (!TempWorld)
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/FrontBackTwoSided");
	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);

	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	Params.ImportLevel = TempWorld->PersistentLevel;

	const double StartSec = FPlatformTime::Seconds();
	const bool bImported = UInterchangeManager::GetInterchangeManager().ImportScene(
		BaseContentPath,
		ScopedSource.GetSourceData(),
		Params);
	const double ElapsedSec = FPlatformTime::Seconds() - StartSec;

	AddInfo(FString::Printf(TEXT("two_sided.skp ImportScene completed in %.3f s"), ElapsedSec));
	TestTrue(TEXT("two_sided.skp ImportScene succeeded"), bImported);

	TMap<FString, UStaticMesh*> Meshes;
	TMap<FString, UMaterialInstanceConstant*> Materials;
	VerifyFrontAndBackModelImport(*this, TEXT("two_sided"), SkpPath, JsonPath, BaseContentPath, Meshes, Materials);

	const FVector3f FrontNormal(0.0f, 1.0f, 0.0f); // faces "Front side" camera at +Y_ue
	const FVector3f BackNormal(0.0f, -1.0f, 0.0f); // faces "Back side" camera at -Y_ue

	// Panel 0 ("Front red back blue"): coplanar front (+Y) and back (-Y) sections, each one-sided.
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[Group0_1/Front_red]"),
		Meshes.FindRef(TEXT("Group0_1")), TEXT("Front_red"), Materials.FindRef(TEXT("Front_red")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, FrontNormal, /*bExpectCoplanarYZero=*/true);
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[Group0_1/Back_blue]"),
		Meshes.FindRef(TEXT("Group0_1")), TEXT("Back_blue"), Materials.FindRef(TEXT("Back_blue")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, BackNormal, /*bExpectCoplanarYZero=*/true);

	// Panel 1 ("Same on both sides"): single Two Sided section, no extra back triangles.
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[Group1_1/Both_green]"),
		Meshes.FindRef(TEXT("Group1_1")), TEXT("Both_green"), Materials.FindRef(TEXT("Both_green")),
		/*bExpectedTwoSided=*/true, /*ExpectedTriangleCount=*/2, FrontNormal, /*bExpectCoplanarYZero=*/true);

	// Panel 2 ("Front only"): Front_yellow (+Y) and unpainted style back Default (-Y).
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[Group2_1/Front_yellow]"),
		Meshes.FindRef(TEXT("Group2_1")), TEXT("Front_yellow"), Materials.FindRef(TEXT("Front_yellow")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, FrontNormal, /*bExpectCoplanarYZero=*/true);
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[Group2_1/Default]"),
		Meshes.FindRef(TEXT("Group2_1")), TEXT("Default"), Materials.FindRef(TEXT("Default")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, BackNormal, /*bExpectCoplanarYZero=*/true);

	// Panel 3 ("Back only"): unpainted style front Default_2 (+Y) and Back_purple (-Y).
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[Group3_1/Default_2]"),
		Meshes.FindRef(TEXT("Group3_1")), TEXT("Default_2"), Materials.FindRef(TEXT("Default_2")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, FrontNormal, /*bExpectCoplanarYZero=*/true);
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[Group3_1/Back_purple]"),
		Meshes.FindRef(TEXT("Group3_1")), TEXT("Back_purple"), Materials.FindRef(TEXT("Back_purple")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, BackNormal, /*bExpectCoplanarYZero=*/true);

	// Panel 4 ("Unpainted"): style front Default_2 (+Y) and unpainted_back Default (-Y).
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[Group4_1/Default_2]"),
		Meshes.FindRef(TEXT("Group4_1")), TEXT("Default_2"), Materials.FindRef(TEXT("Default_2")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, FrontNormal, /*bExpectCoplanarYZero=*/true);
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[Group4_1/Default]"),
		Meshes.FindRef(TEXT("Group4_1")), TEXT("Default"), Materials.FindRef(TEXT("Default")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, BackNormal, /*bExpectCoplanarYZero=*/true);

	ClearFrontBackDirtyPackages(BaseContentPath);
	TempWorld->DestroyWorld(/*bInformEngineOfWorld=*/false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPFrontAndBackUnpaintedImportTest,
	"OpenSKP.FrontAndBackFaces.UnpaintedAndMixedBackTriangles",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPFrontAndBackUnpaintedImportTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindFrontBackRepoFile(TEXT("tests/models/unpainted.skp"));
	const FString JsonPath = FindFrontBackRepoFile(TEXT("tests/expected/unpainted.json"));
	TestFalse(TEXT("Located tests/models/unpainted.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/unpainted.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/FrontBackUnpainted");

	TStrongObjectPtr<UAssetImportTask> ImportTask(NewObject<UAssetImportTask>(GetTransientPackage()));
	ImportTask->Filename = SkpPath;
	ImportTask->DestinationPath = BaseContentPath;
	ImportTask->bAutomated = true;
	ImportTask->bReplaceExisting = true;
	ImportTask->bReplaceExistingSettings = true;
	ImportTask->bSave = false;
	ImportTask->bAsync = false;

	FAssetToolsModule& AssetToolsModule =
		FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));

	const double StartSec = FPlatformTime::Seconds();
	AssetToolsModule.Get().ImportAssetTasks({ ImportTask.Get() });
	const double ElapsedSec = FPlatformTime::Seconds() - StartSec;

	AddInfo(FString::Printf(TEXT("unpainted.skp ContentBrowser ImportAssetTasks completed in %.3f s"), ElapsedSec));

	TMap<FString, UStaticMesh*> Meshes;
	TMap<FString, UMaterialInstanceConstant*> Materials;
	VerifyFrontAndBackModelImport(*this, TEXT("unpainted"), SkpPath, JsonPath, BaseContentPath, Meshes, Materials);

	// "Open sheet" (Group2_1): unpainted sheet with cream Default_2 front (+Y) and blue Default unpainted_back (-Y).
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[unpainted/Group2_1/Default_2]"),
		Meshes.FindRef(TEXT("Group2_1")), TEXT("Default_2"), Materials.FindRef(TEXT("Default_2")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, FVector3f(0.0f, 1.0f, 0.0f), /*bExpectCoplanarYZero=*/true);
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[unpainted/Group2_1/Default]"),
		Meshes.FindRef(TEXT("Group2_1")), TEXT("Default"), Materials.FindRef(TEXT("Default")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, FVector3f(0.0f, -1.0f, 0.0f), /*bExpectCoplanarYZero=*/true);

	// "Partly painted, group pink" (Group1_1): top face painted Slate (+Z) with one-sided inherited Pink back (-Z),
	// while the other 5 faces use Two Sided Pink_2 (10 triangles).
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[unpainted/Group1_1/Slate]"),
		Meshes.FindRef(TEXT("Group1_1")), TEXT("Slate"), Materials.FindRef(TEXT("Slate")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, FVector3f(0.0f, 0.0f, 1.0f), /*bExpectCoplanarYZero=*/false);
	VerifyPolygonGroupFacingAndMaterial(
		*this, TEXT("[unpainted/Group1_1/Pink]"),
		Meshes.FindRef(TEXT("Group1_1")), TEXT("Pink"), Materials.FindRef(TEXT("Pink")),
		/*bExpectedTwoSided=*/false, /*ExpectedTriangleCount=*/2, FVector3f(0.0f, 0.0f, -1.0f), /*bExpectCoplanarYZero=*/false);

	ClearFrontBackDirtyPackages(BaseContentPath);
	return true;
}
