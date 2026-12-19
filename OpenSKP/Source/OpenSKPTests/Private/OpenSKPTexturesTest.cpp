// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include <cmath>
#include <string_view>

#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureDefines.h"
#include "HAL/PlatformTime.h"
#include "IAssetTools.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "InterchangeAssetImportData.h"
#include "InterchangeMaterialInstanceNode.h"
#include "InterchangeResult.h"
#include "InterchangeResultsContainer.h"
#include "InterchangeSourceData.h"
#include "InterchangeTexture2DNode.h"
#include "InterchangeTextureFactoryNode.h"
#include "InterchangeTextureNode.h"
#include "Interfaces/IPluginManager.h"
#include "Materials/MaterialInstanceConstant.h"
#include "MeshDescription.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Nodes/InterchangeBaseNodeContainer.h"
#include "Nodes/InterchangeUserDefinedAttribute.h"
#include "OpenSKPCore/ImportPlan.h"
#include "OpenSKPPipeline.h"
#include "OpenSKPTranslator.h"
#include "Runtime/Launch/Resources/Version.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	FString TexTestUtf8ToFString(std::string_view Str)
	{
		const FUTF8ToTCHAR Conv(Str.data(), static_cast<int32>(Str.size()));
		return FString(Conv.Length(), Conv.Get());
	}

	FString FindTexTestRepoFile(const FString& RelativeFromRepoRoot)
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

	bool LoadTexTestExpectedJson(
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

	void ClearDirtyPackagesUnderTexTestPath(const FString& BaseContentPath)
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

	void VerifyModelTexturesAgainstExpectedJson(
		FAutomationTestBase& Test,
		const FString& ModelStem,
		const FString& SkpPath,
		const FString& ExpectedJsonPath,
		const FString& BaseContentPath)
	{
		TSharedPtr<FJsonObject> ExpectedRoot;
		if (!LoadTexTestExpectedJson(Test, ExpectedJsonPath, ExpectedRoot))
		{
			return;
		}

		const TSharedPtr<FJsonObject>* CountsObjPtr = nullptr;
		if (!ExpectedRoot->TryGetObjectField(TEXT("counts"), CountsObjPtr) || !CountsObjPtr || !CountsObjPtr->IsValid())
		{
			Test.AddError(ModelStem + TEXT(": expected JSON missing 'counts'"));
			return;
		}
		const int32 ExpectedTextureCount = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("textures")));
		const int32 ExpectedMaterialCount = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("materials")));

		const TArray<TSharedPtr<FJsonValue>>* ExpectedTexturesJson = nullptr;
		if (!ExpectedRoot->TryGetArrayField(TEXT("textures"), ExpectedTexturesJson) || !ExpectedTexturesJson)
		{
			Test.AddError(ModelStem + TEXT(": expected JSON missing 'textures' array"));
			return;
		}
		Test.TestEqual(
			ModelStem + TEXT(": expected JSON textures.Num == counts.textures"),
			ExpectedTexturesJson->Num(),
			ExpectedTextureCount);

		const TArray<TSharedPtr<FJsonValue>>* ExpectedMaterialsJson = nullptr;
		if (!ExpectedRoot->TryGetArrayField(TEXT("materials"), ExpectedMaterialsJson) || !ExpectedMaterialsJson)
		{
			Test.AddError(ModelStem + TEXT(": expected JSON missing 'materials' array"));
			return;
		}

		const FTCHARToUTF8 Utf8SkpPath(*SkpPath);
		const openskp_unreal::LoadedImportPlan LoadedPlan =
			openskp_unreal::LoadedImportPlan::FromFile(
				std::string_view(Utf8SkpPath.Get(), static_cast<std::size_t>(Utf8SkpPath.Length())));
		Test.TestTrue(ModelStem + TEXT(": LoadedImportPlan::FromFile succeeded"), LoadedPlan.ok());
		if (!LoadedPlan.ok() || LoadedPlan.plan() == nullptr)
		{
			return;
		}
		const openskp_unreal::ImportPlan& Plan = *LoadedPlan.plan();
		Test.TestEqual(
			ModelStem + TEXT(": Plan.textures.size == counts.textures"),
			static_cast<int32>(Plan.textures.size()),
			ExpectedTextureCount);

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

		Test.AddInfo(FString::Printf(
			TEXT("%s.skp meshes+materials+textures ImportAssetTasks completed in %.3f s"),
			*ModelStem,
			ElapsedSec));

		FAssetRegistryModule& AssetRegistryModule =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		TArray<FAssetData> CreatedAssets;
		AssetRegistryModule.Get().GetAssetsByPath(FName(*BaseContentPath), CreatedAssets, /*bRecursive=*/true);

		const FString ExpectedTexturesFolder = BaseContentPath + TEXT("/") + ModelStem + TEXT("/Textures");
		TMap<FString, UTexture2D*> ImportedTexturesByName;
		TMap<FString, UMaterialInstanceConstant*> ImportedMicsByName;
		TMap<FString, UStaticMesh*> ImportedMeshesByName;

		for (const FAssetData& AssetData : CreatedAssets)
		{
			if (UObject* Obj = AssetData.GetAsset())
			{
				if (UTexture2D* Tex = Cast<UTexture2D>(Obj))
				{
					Test.TestEqual(
						FString::Printf(TEXT("%s: Texture2D '%s' placed in <file>/Textures"), *ModelStem, *Tex->GetName()),
						AssetData.PackagePath.ToString(),
						ExpectedTexturesFolder);
					ImportedTexturesByName.Add(Tex->GetName(), Tex);
				}
				else if (UMaterialInstanceConstant* Mic = Cast<UMaterialInstanceConstant>(Obj))
				{
					ImportedMicsByName.Add(Mic->GetName(), Mic);
				}
				else if (UStaticMesh* Mesh = Cast<UStaticMesh>(Obj))
				{
					ImportedMeshesByName.Add(Mesh->GetName(), Mesh);
				}
			}
		}

		Test.TestEqual(
			ModelStem + TEXT(": imported Texture2D count matches counts.textures"),
			ImportedTexturesByName.Num(),
			ExpectedTextureCount);
		Test.TestEqual(
			ModelStem + TEXT(": imported MaterialInstanceConstant count matches counts.materials"),
			ImportedMicsByName.Num(),
			ExpectedMaterialCount);

		// 1. Check every texture against tests/expected/*.json: asset existence, MIME/source compression type,
		// source byte count, exact compressed payload bytes, and decoded image dimensions/sRGB defaults.
		TArray<UTexture2D*> ResolvedTexturesByIndex;
		ResolvedTexturesByIndex.Init(nullptr, ExpectedTextureCount);

		for (int32 TexIdx = 0; TexIdx < ExpectedTextureCount; ++TexIdx)
		{
			const TSharedPtr<FJsonObject> ExpTexObj = (*ExpectedTexturesJson)[TexIdx]->AsObject();
			if (!ExpTexObj.IsValid() || static_cast<std::size_t>(TexIdx) >= Plan.textures.size())
			{
				Test.AddError(FString::Printf(TEXT("%s: invalid expected texture entry %d"), *ModelStem, TexIdx));
				continue;
			}

			const FString ExpFilename = ExpTexObj->GetStringField(TEXT("filename"));
			const FString ExpMimeType = ExpTexObj->GetStringField(TEXT("mime_type"));
			const int64 ExpByteSize = static_cast<int64>(ExpTexObj->GetNumberField(TEXT("bytes")));

			const openskp_unreal::PlannedTexture& PlannedTex = Plan.textures[static_cast<std::size_t>(TexIdx)];
			const FString ExpectedAssetName = TexTestUtf8ToFString(PlannedTex.asset_name);
			const FString Label = FString::Printf(TEXT("%s texture[%d] ('%s' -> '%s')"),
				*ModelStem, TexIdx, *ExpFilename, *ExpectedAssetName);

			Test.TestEqual(*(Label + TEXT(" filename matches Plan")), TexTestUtf8ToFString(PlannedTex.filename), ExpFilename);
			Test.TestEqual(*(Label + TEXT(" mime_type matches Plan")), TexTestUtf8ToFString(PlannedTex.mime_type), ExpMimeType);
			Test.TestEqual(*(Label + TEXT(" byte size matches Plan")), static_cast<int64>(PlannedTex.bytes.size()), ExpByteSize);

			UTexture2D* const* FoundTexPtr = ImportedTexturesByName.Find(ExpectedAssetName);
			Test.TestNotNull(*(Label + TEXT(" UTexture2D asset exists")), FoundTexPtr);
			if (!FoundTexPtr || !*FoundTexPtr)
			{
				continue;
			}

			UTexture2D* Tex = *FoundTexPtr;
			ResolvedTexturesByIndex[TexIdx] = Tex;

			// Engine defaults preserved (SRGB = true, TC_Default, Wrap X/Y):
			Test.TestTrue(*(Label + TEXT(" SRGB == true")), Tex->SRGB);
			Test.TestEqual(
				*(Label + TEXT(" CompressionSettings == TC_Default")),
				static_cast<int32>(Tex->CompressionSettings),
				static_cast<int32>(TC_Default));
			Test.TestEqual(
				*(Label + TEXT(" AddressX == TA_Wrap")),
				static_cast<int32>(Tex->AddressX),
				static_cast<int32>(TA_Wrap));
			Test.TestEqual(
				*(Label + TEXT(" AddressY == TA_Wrap")),
				static_cast<int32>(Tex->AddressY),
				static_cast<int32>(TA_Wrap));

			// Source MIME type & exact source byte count stored in UInterchangeAssetImportData user-defined attributes:
			const UInterchangeAssetImportData* TexImportData =
				Cast<UInterchangeAssetImportData>(Tex->AssetImportData);
			Test.TestNotNull(*(Label + TEXT(" has UInterchangeAssetImportData")), TexImportData);
			if (TexImportData)
			{
				const UInterchangeBaseNode* StoredNode = TexImportData->GetStoredNode(TexImportData->NodeUniqueID);
				Test.TestNotNull(*(Label + TEXT(" stored UInterchangeTextureFactoryNode")), StoredNode);
				if (StoredNode)
				{
					FString StoredFilename;
					FString StoredMimeType;
					int32 StoredSourceBytes = 0;
					FString DummyPayloadKey;

					Test.TestTrue(
						*(Label + TEXT(" has OpenSKP.SourceFilename attribute")),
						UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
							StoredNode, TEXT("OpenSKP.SourceFilename"), StoredFilename, DummyPayloadKey));
					Test.TestEqual(*(Label + TEXT(" OpenSKP.SourceFilename")), StoredFilename, ExpFilename);

					Test.TestTrue(
						*(Label + TEXT(" has OpenSKP.MimeType attribute")),
						UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_FString(
							StoredNode, TEXT("OpenSKP.MimeType"), StoredMimeType, DummyPayloadKey));
					Test.TestEqual(*(Label + TEXT(" OpenSKP.MimeType matches expected mime_type")), StoredMimeType, ExpMimeType);

					Test.TestTrue(
						*(Label + TEXT(" has OpenSKP.SourceBytes attribute")),
						UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Int32(
							StoredNode, TEXT("OpenSKP.SourceBytes"), StoredSourceBytes, DummyPayloadKey));
					Test.TestEqual(
						*(Label + TEXT(" OpenSKP.SourceBytes matches expected bytes")),
						static_cast<int64>(StoredSourceBytes),
						ExpByteSize);
				}
			}

			// Verify Source decompresses cleanly AND matches FImageUtils::DecompressImage(PlannedTex.bytes)
			// pixel-for-pixel in BGRA8 (catching any R/B channel swap or pixel corruption):
			FImage ExpectedDecodedImage;
			Test.TestTrue(
				*(Label + TEXT(" source .skp image bytes decompress via ImageWrapper")),
				FImageUtils::DecompressImage(
					PlannedTex.bytes.data(),
					static_cast<int64>(PlannedTex.bytes.size()),
					ExpectedDecodedImage));
			if (ExpectedDecodedImage.Format != ERawImageFormat::BGRA8 ||
				ExpectedDecodedImage.GammaSpace != EGammaSpace::sRGB)
			{
				ExpectedDecodedImage.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
			}

			FImage SourceImage;
			Test.TestTrue(*(Label + TEXT(" Source.GetMipImage(0) decompresses")), Tex->Source.GetMipImage(SourceImage, 0));
			if (SourceImage.Format != ERawImageFormat::BGRA8 || SourceImage.GammaSpace != EGammaSpace::sRGB)
			{
				SourceImage.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
			}

			Test.TestEqual(*(Label + TEXT(" Source width matches decoded image")), Tex->Source.GetSizeX(), static_cast<int64>(ExpectedDecodedImage.SizeX));
			Test.TestEqual(*(Label + TEXT(" Source height matches decoded image")), Tex->Source.GetSizeY(), static_cast<int64>(ExpectedDecodedImage.SizeY));
			Test.TestEqual(*(Label + TEXT(" BGRA8 byte buffer size matches")), SourceImage.RawData.Num(), ExpectedDecodedImage.RawData.Num());
			if (SourceImage.RawData.Num() == ExpectedDecodedImage.RawData.Num() && SourceImage.RawData.Num() > 0)
			{
				Test.TestTrue(
					*(Label + TEXT(" BGRA8 pixels match decoded .skp texture bytes exactly (no R/B swap)")),
					FMemory::Memcmp(
						SourceImage.RawData.GetData(),
						ExpectedDecodedImage.RawData.GetData(),
						static_cast<SIZE_T>(SourceImage.RawData.Num())) == 0);
			}
		}

		// 2. Check every Material Instance against expected["materials"] (texture vs untextured, and colour factor kept):
		UTexture2D* ShippedWhiteTex = LoadObject<UTexture2D>(
			nullptr,
			TEXT("/OpenSKP/Materials/T_OpenSKP_White.T_OpenSKP_White"));
		Test.TestNotNull(TEXT("Loaded shipped T_OpenSKP_White"), ShippedWhiteTex);

		for (const openskp_unreal::PlannedMaterial& PM : Plan.materials)
		{
			const FString AssetName = TexTestUtf8ToFString(PM.asset_name);
			UMaterialInstanceConstant* const* MicPtr = ImportedMicsByName.Find(AssetName);
			Test.TestNotNull(
				FString::Printf(TEXT("%s: MaterialInstanceConstant '%s' exists"), *ModelStem, *AssetName),
				MicPtr);
			if (!MicPtr || !*MicPtr)
			{
				continue;
			}
			UMaterialInstanceConstant* Mic = *MicPtr;

			bool bOverridden = false;
			for (const FTextureParameterValue& ParamVal : Mic->TextureParameterValues)
			{
				if (ParamVal.ParameterInfo.Name == FName(TEXT("BaseColorTexture")))
				{
					bOverridden = true;
					break;
				}
			}

			UTexture* EffectiveTexture = nullptr;
			const bool bGotTex = Mic->GetTextureParameterValue(
				FMaterialParameterInfo(TEXT("BaseColorTexture")),
				EffectiveTexture);
			Test.TestTrue(
				FString::Printf(TEXT("%s: '%s' resolves BaseColorTexture"), *ModelStem, *AssetName),
				bGotTex);

			if (PM.texture_index.has_value())
			{
				const int32 TexIdx = static_cast<int32>(*PM.texture_index);
				Test.TestTrue(
					FString::Printf(TEXT("%s: textured material '%s' overrides BaseColorTexture"), *ModelStem, *AssetName),
					bOverridden);
				if (ResolvedTexturesByIndex.IsValidIndex(TexIdx))
				{
					Test.TestTrue(
						FString::Printf(TEXT("%s: '%s' BaseColorTexture points to texture[%d]"), *ModelStem, *AssetName, TexIdx),
						EffectiveTexture == ResolvedTexturesByIndex[TexIdx]);
				}

				// Confirm BaseColorFactor matches the plan: (1, 1, 1, alpha) when not colorized, or linear colour when colorized.
				FLinearColor LinearFactor = FLinearColor::White;
				Test.TestTrue(
					FString::Printf(TEXT("%s: textured material '%s' has BaseColorFactor"), *ModelStem, *AssetName),
					Mic->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")), LinearFactor));
				Test.TestNearlyEqual(
					FString::Printf(TEXT("%s: '%s' BaseColorFactor.R matches linear plan"), *ModelStem, *AssetName),
					LinearFactor.R,
					PM.base_color_linear[0],
					1e-4f);
				Test.TestNearlyEqual(
					FString::Printf(TEXT("%s: '%s' BaseColorFactor.G matches linear plan"), *ModelStem, *AssetName),
					LinearFactor.G,
					PM.base_color_linear[1],
					1e-4f);
				Test.TestNearlyEqual(
					FString::Printf(TEXT("%s: '%s' BaseColorFactor.B matches linear plan"), *ModelStem, *AssetName),
					LinearFactor.B,
					PM.base_color_linear[2],
					1e-4f);
				Test.TestNearlyEqual(
					FString::Printf(TEXT("%s: '%s' BaseColorFactor.A matches linear plan"), *ModelStem, *AssetName),
					LinearFactor.A,
					PM.base_color_linear[3],
					1e-4f);
				if (!PM.colorized)
				{
					Test.TestTrue(
						FString::Printf(TEXT("%s: non-colorized textured '%s' has BaseColorFactor RGB == (1, 1, 1)"), *ModelStem, *AssetName),
						FMath::IsNearlyEqual(LinearFactor.R, 1.0f, 1e-4f) &&
						FMath::IsNearlyEqual(LinearFactor.G, 1.0f, 1e-4f) &&
						FMath::IsNearlyEqual(LinearFactor.B, 1.0f, 1e-4f));
				}
			}
			else
			{
				Test.TestFalse(
					FString::Printf(TEXT("%s: untextured material '%s' does not override BaseColorTexture"), *ModelStem, *AssetName),
					bOverridden);
				Test.TestTrue(
					FString::Printf(TEXT("%s: untextured material '%s' inherits T_OpenSKP_White"), *ModelStem, *AssetName),
					EffectiveTexture == ShippedWhiteTex);
			}
		}

		// Cross-check textured material count directly against expected["materials"]:
		int32 JsonTexturedCount = 0;
		for (const TSharedPtr<FJsonValue>& Val : *ExpectedMaterialsJson)
		{
			const TSharedPtr<FJsonObject> MatObj = Val->AsObject();
			if (MatObj.IsValid())
			{
				const TSharedPtr<FJsonValue> TexField = MatObj->TryGetField(TEXT("texture"));
				if (TexField.IsValid() && TexField->Type != EJson::Null)
				{
					++JsonTexturedCount;
				}
			}
		}
		int32 MicTexturedCount = 0;
		for (const TPair<FString, UMaterialInstanceConstant*>& Pair : ImportedMicsByName)
		{
			for (const FTextureParameterValue& ParamVal : Pair.Value->TextureParameterValues)
			{
				if (ParamVal.ParameterInfo.Name == FName(TEXT("BaseColorTexture")))
				{
					++MicTexturedCount;
					break;
				}
			}
		}
		Test.TestEqual(
			ModelStem + TEXT(": textured MaterialInstanceConstant count matches expected JSON"),
			MicTexturedCount,
			JsonTexturedCount);

		ClearDirtyPackagesUnderTexTestPath(BaseContentPath);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPGardenStudioTexturesTest,
	"OpenSKP.Textures.GardenStudioImport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPGardenStudioTexturesTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindTexTestRepoFile(TEXT("tests/models/garden_studio.skp"));
	const FString JsonPath = FindTexTestRepoFile(TEXT("tests/expected/garden_studio.json"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/garden_studio.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/TexturesGarden");
	VerifyModelTexturesAgainstExpectedJson(*this, TEXT("garden_studio"), SkpPath, JsonPath, BaseContentPath);

	// Also verify on the imported Garden_studio StaticMesh FMeshDescription that V was flipped to 1 - V:
	// the Cedar_cladding wall's bottom vertices sit at Z = 22 cm (OpenSKP v = 0 -> Unreal V = 1)
	// and top vertices sit at Z = 285 cm (OpenSKP v = 2.7396 -> Unreal V = -1.7396 < 0).
	UStaticMesh* CabinMesh = LoadObject<UStaticMesh>(
		nullptr,
		TEXT("/Game/OpenSKPTests/TexturesGarden/garden_studio/StaticMeshes/Garden_studio.Garden_studio"));
	TestNotNull(TEXT("Loaded imported Garden_studio StaticMesh"), CabinMesh);
	if (CabinMesh)
	{
		FMeshDescription* MeshDesc = CabinMesh->GetMeshDescription(0);
		TestNotNull(TEXT("Garden_studio has LOD0 FMeshDescription"), MeshDesc);
		if (MeshDesc)
		{
			FStaticMeshAttributes Attrs(*MeshDesc);
			const TVertexAttributesConstRef<FVector3f> Positions = Attrs.GetVertexPositions();
			const TVertexInstanceAttributesConstRef<FVector2f> UVs = Attrs.GetVertexInstanceUVs();
			const TPolygonGroupAttributesConstRef<FName> SlotNames = Attrs.GetPolygonGroupMaterialSlotNames();

			bool bFoundBottomWallUV = false;
			bool bFoundTopWallUV = false;
			for (const FPolygonID PolyID : MeshDesc->Polygons().GetElementIDs())
			{
				const FPolygonGroupID GroupID = MeshDesc->GetPolygonPolygonGroup(PolyID);
				if (SlotNames[GroupID] != FName(TEXT("Cedar_cladding")))
				{
					continue;
				}
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 9
				// UE 5.9 deprecated FMeshDescription::GetPolygonVertexInstances in favour of
				// GetPolygonPerimeterVertexInstances / GetPolygonTriangulationVertexInstances.
				for (const FVertexInstanceID InstID : MeshDesc->GetPolygonPerimeterVertexInstances(PolyID))
#else
				for (const FVertexInstanceID InstID : MeshDesc->GetPolygonVertexInstances(PolyID))
#endif
				{
					const FVector3f Pos = Positions[MeshDesc->GetVertexInstanceVertex(InstID)];
					const FVector2f UV = UVs.Get(InstID, 0);
					if (FMath::IsNearlyEqual(Pos.Z, 22.0f, 0.1f) && FMath::IsNearlyEqual(UV.Y, 1.0f, 1e-3f))
					{
						bFoundBottomWallUV = true;
					}
					if (FMath::IsNearlyEqual(Pos.Z, 285.0f, 0.1f) && UV.Y < -1.5f)
					{
						bFoundTopWallUV = true;
					}
				}
			}
			TestTrue(TEXT("Cedar_cladding bottom wall vertices have Unreal V == 1.0 (1 - 0)"), bFoundBottomWallUV);
			TestTrue(TEXT("Cedar_cladding top wall vertices have Unreal V < -1.5 (1 - 2.7396)"), bFoundTopWallUV);
		}
	}

	// Also verify garden_studio_su2025.skp (modern SketchUp 2025 format, different internal texture order):
	const FString Su2025SkpPath = FindTexTestRepoFile(TEXT("tests/models/garden_studio_su2025.skp"));
	const FString Su2025JsonPath = FindTexTestRepoFile(TEXT("tests/expected/garden_studio_su2025.json"));
	if (!Su2025SkpPath.IsEmpty() && !Su2025JsonPath.IsEmpty())
	{
		VerifyModelTexturesAgainstExpectedJson(
			*this,
			TEXT("garden_studio_su2025"),
			Su2025SkpPath,
			Su2025JsonPath,
			TEXT("/Game/OpenSKPTests/TexturesGardenSU2025"));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPSharedTexturePipelineTest,
	"OpenSKP.Textures.SharedTextureAcrossMaterials",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPSharedTexturePipelineTest::RunTest(const FString& Parameters)
{
	// Verify SPEC section 6 ("One image used by several materials -> One texture asset"):
	// when two translated MaterialInstance nodes reference the same translated Texture2D node,
	// UOpenSKPPipeline creates exactly one UInterchangeTextureFactoryNode.
	const FString SkpPath = FindTexTestRepoFile(TEXT("tests/models/garden_studio.skp"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	if (SkpPath.IsEmpty())
	{
		return false;
	}

	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
	TStrongObjectPtr<UInterchangeBaseNodeContainer> NodeContainer(
		NewObject<UInterchangeBaseNodeContainer>(GetTransientPackage()));

	const FString SharedTexName = TEXT("SharedWood");
	const FString SharedTexUid = UInterchangeTextureNode::MakeNodeUid(SharedTexName);
	UInterchangeTexture2DNode* TexNode =
		UInterchangeTexture2DNode::Create(NodeContainer.Get(), SharedTexUid, SharedTexName);
	TexNode->SetDisplayLabel(SharedTexName);
	TexNode->SetPayLoadKey(TEXT("0"));
	TexNode->SetCustomSRGB(true);

	for (const TCHAR* MatName : { TEXT("WoodLight"), TEXT("WoodDark") })
	{
		UInterchangeMaterialInstanceNode* MatNode =
			UInterchangeMaterialInstanceNode::Create(NodeContainer.Get(), FStringView(MatName), FStringView());
		MatNode->SetDisplayLabel(MatName);
		MatNode->SetCustomParent(TEXT("/OpenSKP/Materials/M_OpenSKP_Masked.M_OpenSKP_Masked"));
		MatNode->AddVectorParameterValue(TEXT("BaseColorFactor"), FLinearColor(0.8f, 0.6f, 0.4f, 1.0f));
		MatNode->AddTextureParameterValue(TEXT("BaseColorTexture"), SharedTexUid);
	}

	NodeContainer->ComputeChildrenCache();

	TStrongObjectPtr<UOpenSKPPipeline> Pipeline(NewObject<UOpenSKPPipeline>(GetTransientPackage()));
	TStrongObjectPtr<UInterchangeResultsContainer> Results(
		NewObject<UInterchangeResultsContainer>(GetTransientPackage()));
	Pipeline->SetResultsContainer(Results.Get());

	TArray<UInterchangeSourceData*> Sources = { ScopedSource.GetSourceData() };
	Pipeline->ScriptedExecutePipeline(NodeContainer.Get(), Sources, TEXT("/Game/OpenSKPTests/SharedTexCheck"));

	int32 TextureFactoryCount = 0;
	NodeContainer->IterateNodesOfType<UInterchangeTextureFactoryNode>(
		[&TextureFactoryCount](const FString& NodeUid, UInterchangeTextureFactoryNode* FactoryNode)
		{
			if (FactoryNode)
			{
				++TextureFactoryCount;
			}
		});

	TestEqual(
		TEXT("Two MaterialInstance nodes sharing one image produce exactly 1 TextureFactoryNode"),
		TextureFactoryCount,
		1);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPTextureDecodeFailureWarningTest,
	"OpenSKP.Textures.DecodeFailureReportsWarning",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPTextureDecodeFailureWarningTest::RunTest(const FString& Parameters)
{
	openskp_unreal::ImportPlan BadPlan;
	BadPlan.model_name = "corrupt_tex_test";

	openskp_unreal::PlannedTexture CorruptTex;
	CorruptTex.filename = "materials/cedar_plank.jpg";
	CorruptTex.asset_name = "cedar_plank";
	CorruptTex.mime_type = "image/jpeg";
	CorruptTex.bytes = { 0x00, 0x01, 0x02, 0x03, 0x04 }; // invalid image bytes
	BadPlan.textures.push_back(std::move(CorruptTex));

	openskp_unreal::PlannedMaterial MatA;
	MatA.source_name = "Cedar cladding";
	MatA.asset_name = "Cedar_cladding";
	MatA.texture_index = std::size_t{ 0 };
	BadPlan.materials.push_back(std::move(MatA));

	openskp_unreal::PlannedMaterial MatB;
	MatB.source_name = "Lawn";
	MatB.asset_name = "Lawn";
	MatB.texture_index = std::size_t{ 0 };
	BadPlan.materials.push_back(std::move(MatB));

	TStrongObjectPtr<UInterchangeResultsContainer> ResultsContainer(
		NewObject<UInterchangeResultsContainer>(GetTransientPackage()));

	const TOptional<UE::Interchange::FImportImage> Payload =
		UOpenSKPTranslator::DecodeTexturePayloadFromPlan(
			BadPlan,
			0,
			ResultsContainer.Get(),
			TEXT("corrupt_tex_test.skp"));

	TestFalse(TEXT("Corrupt image bytes return empty texture payload"), Payload.IsSet());

	const TArray<UInterchangeResult*> Results = ResultsContainer->GetResults();
	TestEqual(TEXT("Recorded 1 Interchange warning result for texture decode failure"), Results.Num(), 1);
	if (Results.Num() == 1 && Results[0] != nullptr)
	{
		TestEqual(
			TEXT("Result severity is Warning"),
			static_cast<int32>(Results[0]->GetResultType()),
			static_cast<int32>(EInterchangeResultType::Warning));
		const FString Msg = Results[0]->GetText().ToString();
		TestTrue(TEXT("Warning names texture filename 'materials/cedar_plank.jpg'"), Msg.Contains(TEXT("materials/cedar_plank.jpg")));
		TestTrue(TEXT("Warning names material 'Cedar cladding'"), Msg.Contains(TEXT("Cedar cladding")));
		TestTrue(TEXT("Warning names material 'Lawn'"), Msg.Contains(TEXT("Lawn")));
	}

	return true;
}
