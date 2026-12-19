// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include <cmath>
#include <string_view>

#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EditorFramework/AssetImportData.h"
#include "Engine/EngineTypes.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "InterchangeAssetImportData.h"
#include "InterchangeManager.h"
#include "Interfaces/IPluginManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "OpenSKPCore/ImportPlan.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"

namespace
{
	FString MatTestUtf8ToFString(std::string_view Str)
	{
		const FUTF8ToTCHAR Conv(Str.data(), static_cast<int32>(Str.size()));
		return FString(Conv.Length(), Conv.Get());
	}

	FString FindMatTestRepoFile(const FString& RelativeFromRepoRoot)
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

	bool LoadMatTestExpectedJson(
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

	int32 RoundSrgbByte255(double Value)
	{
		const double Clamped = Value < 0.0 ? 0.0 : (Value > 1.0 ? 1.0 : Value);
		return static_cast<int32>(std::lround(Clamped * 255.0));
	}

	EBlendMode ExpectedGltfAlphaModeToUnrealBlendMode(const FString& AlphaMode)
	{
		if (AlphaMode == TEXT("BLEND"))
		{
			return BLEND_Translucent;
		}
		if (AlphaMode == TEXT("MASK"))
		{
			return BLEND_Masked;
		}
		return BLEND_Opaque;
	}

	void ClearDirtyPackagesUnderPath(const FString& BaseContentPath)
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

	void VerifyModelMaterialsAgainstExpectedJson(
		FAutomationTestBase& Test,
		const FString& ModelStem,
		const FString& SkpPath,
		const FString& ExpectedJsonPath,
		const FString& BaseContentPath)
	{
		TSharedPtr<FJsonObject> ExpectedRoot;
		if (!LoadMatTestExpectedJson(Test, ExpectedJsonPath, ExpectedRoot))
		{
			return;
		}

		const TSharedPtr<FJsonObject>* CountsObjPtr = nullptr;
		if (!ExpectedRoot->TryGetObjectField(TEXT("counts"), CountsObjPtr) || !CountsObjPtr || !CountsObjPtr->IsValid())
		{
			Test.AddError(TEXT("expected JSON missing 'counts'"));
			return;
		}
		const int32 ExpectedMaterialCount = static_cast<int32>((*CountsObjPtr)->GetIntegerField(TEXT("materials")));

		const TArray<TSharedPtr<FJsonValue>>* ExpectedMaterialsJson = nullptr;
		if (!ExpectedRoot->TryGetArrayField(TEXT("materials"), ExpectedMaterialsJson) || !ExpectedMaterialsJson)
		{
			Test.AddError(TEXT("expected JSON missing 'materials'"));
			return;
		}
		Test.TestEqual(
			FString::Printf(TEXT("[%s] expected JSON materials.size == counts.materials"), *ModelStem),
			ExpectedMaterialsJson->Num(),
			ExpectedMaterialCount);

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

		TMap<FString, const openskp_unreal::PlannedMaterial*> PlannedMatByAssetName;
		for (const openskp_unreal::PlannedMaterial& PM : Plan.materials)
		{
			PlannedMatByAssetName.Add(MatTestUtf8ToFString(PM.asset_name), &PM);
		}

		FAssetRegistryModule& AssetRegistryModule =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		TArray<FAssetData> CreatedAssets;
		AssetRegistryModule.Get().GetAssetsByPath(FName(*BaseContentPath), CreatedAssets, /*bRecursive=*/true);

		const FString ExpectedMaterialsFolder = BaseContentPath + TEXT("/") + ModelStem + TEXT("/Materials");
		TMap<FString, UMaterialInstanceConstant*> ImportedMaterialsByName;
		TArray<UStaticMesh*> ImportedStaticMeshes;

		for (const FAssetData& AssetData : CreatedAssets)
		{
			if (UObject* Obj = AssetData.GetAsset())
			{
				if (UMaterialInterface* MatIfc = Cast<UMaterialInterface>(Obj))
				{
					UMaterialInstanceConstant* MIC = Cast<UMaterialInstanceConstant>(MatIfc);
					Test.TestNotNull(
						FString::Printf(TEXT("[%s] material '%s' is a UMaterialInstanceConstant"), *ModelStem, *MatIfc->GetName()),
						MIC);
					if (MIC)
					{
						Test.TestEqual(
							FString::Printf(TEXT("[%s] material '%s' folder path is <file>/Materials"), *ModelStem, *MIC->GetName()),
							AssetData.PackagePath.ToString(),
							ExpectedMaterialsFolder);
						ImportedMaterialsByName.Add(MIC->GetName(), MIC);
					}
				}
				else if (UStaticMesh* SM = Cast<UStaticMesh>(Obj))
				{
					ImportedStaticMeshes.Add(SM);
				}
			}
		}

		Test.TestEqual(
			FString::Printf(TEXT("[%s] imported Material Instance count == counts.materials"), *ModelStem),
			ImportedMaterialsByName.Num(),
			ExpectedMaterialCount);

		constexpr double kSrgbTolerance = 1.0 / 255.0;
		TArray<bool> MatchedExpectedJsonMat;
		MatchedExpectedJsonMat.Init(false, ExpectedMaterialsJson->Num());

		for (const TPair<FString, UMaterialInstanceConstant*>& Pair : ImportedMaterialsByName)
		{
			const FString& AssetName = Pair.Key;
			UMaterialInstanceConstant* MIC = Pair.Value;
			if (!MIC)
			{
				continue;
			}
			const FString MatLabel = FString::Printf(TEXT("[%s/%s]"), *ModelStem, *AssetName);

			const openskp_unreal::PlannedMaterial* const* PlannedPtr = PlannedMatByAssetName.Find(AssetName);
			Test.TestNotNull(*(MatLabel + TEXT(" matches PlannedMaterial by asset_name")), PlannedPtr);
			if (!PlannedPtr || !*PlannedPtr)
			{
				continue;
			}
			const openskp_unreal::PlannedMaterial& PM = **PlannedPtr;

			// 1. Parent material check (D-15):
			const FString ExpectedParentName = MatTestUtf8ToFString(
				openskp_unreal::SelectParentMaterialAssetName(PM.alpha_mode, PM.double_sided));
			Test.TestNotNull(*(MatLabel + TEXT(" has Parent material")), MIC->Parent.Get());
			if (MIC->Parent)
			{
				Test.TestEqual(*(MatLabel + TEXT(" Parent material name")), MIC->Parent->GetName(), ExpectedParentName);
				Test.TestTrue(
					*(MatLabel + TEXT(" Parent is from /OpenSKP/Materials/")),
					MIC->Parent->GetPathName().StartsWith(TEXT("/OpenSKP/Materials/")));
			}

			// 2. BaseColorFactor vector parameter check (stored as linear in Unreal, compared in sRGB within 1/255, D-17):
			FLinearColor ActualLinear(0.0f, 0.0f, 0.0f, 0.0f);
			const bool bHasColorParam = MIC->GetVectorParameterValue(
				FMaterialParameterInfo(TEXT("BaseColorFactor")),
				ActualLinear);
			Test.TestTrue(*(MatLabel + TEXT(" has BaseColorFactor vector parameter")), bHasColorParam);

			// Verify Unreal stores the linear RGB values (not raw sRGB):
			Test.TestTrue(
				*(MatLabel + TEXT(" BaseColorFactor.R matches linear plan")),
				FMath::IsNearlyEqual(ActualLinear.R, PM.base_color_linear[0], 1e-5f));
			Test.TestTrue(
				*(MatLabel + TEXT(" BaseColorFactor.G matches linear plan")),
				FMath::IsNearlyEqual(ActualLinear.G, PM.base_color_linear[1], 1e-5f));
			Test.TestTrue(
				*(MatLabel + TEXT(" BaseColorFactor.B matches linear plan")),
				FMath::IsNearlyEqual(ActualLinear.B, PM.base_color_linear[2], 1e-5f));
			Test.TestTrue(
				*(MatLabel + TEXT(" BaseColorFactor.A matches unconverted alpha")),
				FMath::IsNearlyEqual(ActualLinear.A, PM.base_color_linear[3], 1e-5f));

			if (PM.texture_index.has_value() && !PM.colorized)
			{
				Test.TestTrue(
					*(MatLabel + TEXT(" non-colorized textured BaseColorFactor RGB == (1, 1, 1)")),
					FMath::IsNearlyEqual(ActualLinear.R, 1.0f, 1e-5f) &&
					FMath::IsNearlyEqual(ActualLinear.G, 1.0f, 1e-5f) &&
					FMath::IsNearlyEqual(ActualLinear.B, 1.0f, 1e-5f));
			}

			// For untextured and colorized textured materials, convert Unreal's linear BaseColorFactor back to sRGB;
			// for non-colorized textured materials (where BaseColorFactor is (1, 1, 1, alpha)), compare the retained
			// library sRGB value in PM.base_color_srgb against expected JSON (D-17, SPEC section 6).
			const bool bFactorCarriesColour = !PM.texture_index.has_value() || PM.colorized;
			const double ActualSrgb[4] = {
				bFactorCarriesColour
					? static_cast<double>(openskp_unreal::LinearToSrgbChannel(ActualLinear.R))
					: static_cast<double>(PM.base_color_srgb[0]),
				bFactorCarriesColour
					? static_cast<double>(openskp_unreal::LinearToSrgbChannel(ActualLinear.G))
					: static_cast<double>(PM.base_color_srgb[1]),
				bFactorCarriesColour
					? static_cast<double>(openskp_unreal::LinearToSrgbChannel(ActualLinear.B))
					: static_cast<double>(PM.base_color_srgb[2]),
				static_cast<double>(ActualLinear.A),
			};

			// Find matching entry in expected["materials"] by (SketchUp name, rounded RGBA bytes, double_sided),
			// per docs/TESTING.md ("Compare such materials by name, colour and Two Sided together").
			const FString ExpectedSourceName = MatTestUtf8ToFString(PM.source_name);
			int32 MatchedIdx = INDEX_NONE;
			for (int32 j = 0; j < ExpectedMaterialsJson->Num(); ++j)
			{
				if (MatchedExpectedJsonMat[j])
				{
					continue;
				}
				const TSharedPtr<FJsonObject> ExpMat = (*ExpectedMaterialsJson)[j]->AsObject();
				if (!ExpMat.IsValid())
				{
					continue;
				}
				if (ExpMat->GetStringField(TEXT("name")) != ExpectedSourceName ||
					ExpMat->GetBoolField(TEXT("double_sided")) != PM.double_sided)
				{
					continue;
				}
				const TArray<TSharedPtr<FJsonValue>>& ExpColor = ExpMat->GetArrayField(TEXT("base_color"));
				if (ExpColor.Num() == 4 &&
					RoundSrgbByte255(ExpColor[0]->AsNumber()) == RoundSrgbByte255(ActualSrgb[0]) &&
					RoundSrgbByte255(ExpColor[1]->AsNumber()) == RoundSrgbByte255(ActualSrgb[1]) &&
					RoundSrgbByte255(ExpColor[2]->AsNumber()) == RoundSrgbByte255(ActualSrgb[2]) &&
					RoundSrgbByte255(ExpColor[3]->AsNumber()) == RoundSrgbByte255(ActualSrgb[3]))
				{
					MatchedIdx = j;
					break;
				}
			}

			Test.TestTrue(*(MatLabel + TEXT(" matched entry in expected JSON")), MatchedIdx != INDEX_NONE);
			if (MatchedIdx != INDEX_NONE)
			{
				MatchedExpectedJsonMat[MatchedIdx] = true;
				const TSharedPtr<FJsonObject> ExpMat = (*ExpectedMaterialsJson)[MatchedIdx]->AsObject();
				const TArray<TSharedPtr<FJsonValue>>& ExpColor = ExpMat->GetArrayField(TEXT("base_color"));

				for (int32 c = 0; c < 4; ++c)
				{
					const double ExpectedChan = ExpColor[c]->AsNumber();
					const double Diff = std::abs(ActualSrgb[c] - ExpectedChan);
					Test.TestTrue(
						FString::Printf(
							TEXT("%s sRGB channel[%d] within 1/255 (actual=%.6f, expected=%.4f, diff=%.6f)"),
							*MatLabel, c, ActualSrgb[c], ExpectedChan, Diff),
						Diff <= kSrgbTolerance);
				}

				const bool bExpectedTwoSided = ExpMat->GetBoolField(TEXT("double_sided"));
				Test.TestEqual(*(MatLabel + TEXT(" IsTwoSided matches expected JSON")), MIC->IsTwoSided(), bExpectedTwoSided);

				const EBlendMode ExpectedBlendMode =
					ExpectedGltfAlphaModeToUnrealBlendMode(ExpMat->GetStringField(TEXT("alpha_mode")));
				Test.TestEqual(
					*(MatLabel + TEXT(" BlendMode matches expected JSON alpha_mode")),
					static_cast<int32>(MIC->GetBlendMode()),
					static_cast<int32>(ExpectedBlendMode));
			}
		}

		// 3. Verify every Static Mesh slot references its imported Material Instance in <file>/Materials/:
		for (UStaticMesh* SM : ImportedStaticMeshes)
		{
			if (!SM)
			{
				continue;
			}
			for (const FStaticMaterial& Slot : SM->GetStaticMaterials())
			{
				const FString SlotName = Slot.MaterialSlotName.ToString();
				UMaterialInstanceConstant* const* ExpectedMIC = ImportedMaterialsByName.Find(SlotName);
				Test.TestNotNull(
					FString::Printf(TEXT("[%s] mesh '%s' slot '%s' has imported MIC"), *ModelStem, *SM->GetName(), *SlotName),
					ExpectedMIC);
				if (ExpectedMIC)
				{
					Test.TestTrue(
						FString::Printf(TEXT("[%s] mesh '%s' slot '%s' assigned to its Material Instance"), *ModelStem, *SM->GetName(), *SlotName),
						Slot.MaterialInterface == *ExpectedMIC);
				}
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPShippedParentMaterialsTest,
	"OpenSKP.Materials.ShippedParents",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPShippedParentMaterialsTest::RunTest(const FString& Parameters)
{
	UTexture2D* WhiteTex = LoadObject<UTexture2D>(nullptr, TEXT("/OpenSKP/Materials/T_OpenSKP_White.T_OpenSKP_White"));
	TestNotNull(TEXT("Loaded /OpenSKP/Materials/T_OpenSKP_White"), WhiteTex);
	if (WhiteTex)
	{
		TestTrue(TEXT("T_OpenSKP_White has valid source art"), WhiteTex->Source.IsValid());
		TestEqual(TEXT("T_OpenSKP_White source width == 1"), WhiteTex->Source.GetSizeX(), int64{1});
		TestEqual(TEXT("T_OpenSKP_White source height == 1"), WhiteTex->Source.GetSizeY(), int64{1});
		TestEqual(TEXT("T_OpenSKP_White imported size == 1x1"), WhiteTex->GetImportedSize(), FIntPoint(1, 1));
		TestTrue(TEXT("T_OpenSKP_White SRGB == true"), static_cast<bool>(WhiteTex->SRGB));

		TArray64<uint8> MipBytes;
		TestTrue(TEXT("T_OpenSKP_White mip 0 readable"), WhiteTex->Source.GetMipData(MipBytes, 0));
		TestEqual(TEXT("T_OpenSKP_White mip 0 byte count == 4"), MipBytes.Num(), int64{4});
		if (MipBytes.Num() == 4)
		{
			TestTrue(
				TEXT("T_OpenSKP_White texel is pure white (255,255,255,255)"),
				MipBytes[0] == 255 && MipBytes[1] == 255 && MipBytes[2] == 255 && MipBytes[3] == 255);
		}

#if WITH_EDITORONLY_DATA
		if (WhiteTex->AssetImportData)
		{
			TestEqual(
				TEXT("T_OpenSKP_White carries no external source file paths"),
				WhiteTex->AssetImportData->ExtractFilenames().Num(),
				0);
			TestFalse(
				TEXT("T_OpenSKP_White does not retain Interchange import path data"),
				WhiteTex->AssetImportData->IsA<UInterchangeAssetImportData>());
		}
#endif
	}

	struct FParentSpec
	{
		const TCHAR* Name;
		EBlendMode BlendMode;
		bool bTwoSided;
	};

	const FParentSpec Specs[] = {
		{ TEXT("M_OpenSKP_Opaque"), BLEND_Opaque, false },
		{ TEXT("M_OpenSKP_Opaque_TwoSided"), BLEND_Opaque, true },
		{ TEXT("M_OpenSKP_Masked"), BLEND_Masked, false },
		{ TEXT("M_OpenSKP_Masked_TwoSided"), BLEND_Masked, true },
		{ TEXT("M_OpenSKP_Translucent"), BLEND_Translucent, false },
		{ TEXT("M_OpenSKP_Translucent_TwoSided"), BLEND_Translucent, true },
	};

	for (const FParentSpec& Spec : Specs)
	{
		const FString ObjPath = FString::Printf(TEXT("/OpenSKP/Materials/%s.%s"), Spec.Name, Spec.Name);
		UMaterial* ParentMat = LoadObject<UMaterial>(nullptr, *ObjPath);
		TestNotNull(FString::Printf(TEXT("Loaded %s"), *ObjPath), ParentMat);
		if (!ParentMat)
		{
			continue;
		}

		TestEqual(
			FString::Printf(TEXT("%s BlendMode"), Spec.Name),
			static_cast<int32>(ParentMat->GetBlendMode()),
			static_cast<int32>(Spec.BlendMode));
		TestEqual(
			FString::Printf(TEXT("%s TwoSided"), Spec.Name),
			ParentMat->IsTwoSided(),
			Spec.bTwoSided);
		if (Spec.BlendMode == BLEND_Masked)
		{
			TestTrue(
				FString::Printf(TEXT("%s OpacityMaskClipValue == 0.5"), Spec.Name),
				FMath::IsNearlyEqual(ParentMat->GetOpacityMaskClipValue(), 0.5f, 1e-4f));
		}

		FLinearColor DefaultFactor(0.0f, 0.0f, 0.0f, 0.0f);
		TestTrue(
			FString::Printf(TEXT("%s exposes BaseColorFactor vector parameter"), Spec.Name),
			ParentMat->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")), DefaultFactor));
		TestTrue(
			FString::Printf(TEXT("%s BaseColorFactor defaults to (1,1,1,1)"), Spec.Name),
			DefaultFactor.Equals(FLinearColor::White, 1e-4f));

		UTexture* DefaultTex = nullptr;
		TestTrue(
			FString::Printf(TEXT("%s exposes BaseColorTexture parameter"), Spec.Name),
			ParentMat->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseColorTexture")), DefaultTex));
		TestTrue(
			FString::Printf(TEXT("%s BaseColorTexture defaults to T_OpenSKP_White"), Spec.Name),
			DefaultTex == WhiteTex);

		TArray<FMaterialParameterInfo> SwitchInfos;
		TArray<FGuid> SwitchGuids;
		ParentMat->GetAllStaticSwitchParameterInfo(SwitchInfos, SwitchGuids);
		TestEqual(
			FString::Printf(TEXT("%s has zero static switches (SPEC section 6)"), Spec.Name),
			SwitchInfos.Num(),
			0);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPMaterialsGardenStudioImportTest,
	"OpenSKP.Materials.GardenStudioImport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPMaterialsGardenStudioImportTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindMatTestRepoFile(TEXT("tests/models/garden_studio.skp"));
	const FString JsonPath = FindMatTestRepoFile(TEXT("tests/expected/garden_studio.json"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/garden_studio.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	UWorld* TempWorld = UWorld::CreateWorld(
		EWorldType::Editor,
		/*bInformEngineOfWorld=*/false,
		TEXT("OpenSKPMaterialsGardenTestWorld"));
	TestNotNull(TEXT("Created isolated test world"), TempWorld);
	if (!TempWorld)
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/MaterialsGarden");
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

	AddInfo(FString::Printf(TEXT("garden_studio.skp meshes+materials ImportScene completed in %.3f s"), ElapsedSec));
	TestTrue(TEXT("ImportScene succeeded"), bImported);

	VerifyModelMaterialsAgainstExpectedJson(*this, TEXT("garden_studio"), SkpPath, JsonPath, BaseContentPath);

	// Explicit check on Glass after OpenSKP 1.10.0 (openskp#837): solid materials stay opaque.
	UMaterialInstanceConstant* GlassMIC = LoadObject<UMaterialInstanceConstant>(
		nullptr,
		TEXT("/Game/OpenSKPTests/MaterialsGarden/garden_studio/Materials/Glass.Glass"));
	TestNotNull(TEXT("Loaded imported Glass Material Instance"), GlassMIC);
	if (GlassMIC)
	{
		TestEqual(
			TEXT("Glass uses BLEND_Opaque"),
			static_cast<int32>(GlassMIC->GetBlendMode()),
			static_cast<int32>(BLEND_Opaque));
		TestTrue(TEXT("Glass is Two Sided"), GlassMIC->IsTwoSided());
		TestTrue(
			TEXT("Glass parent is M_OpenSKP_Opaque_TwoSided"),
			GlassMIC->Parent != nullptr && GlassMIC->Parent->GetName() == TEXT("M_OpenSKP_Opaque_TwoSided"));
	}

	ClearDirtyPackagesUnderPath(BaseContentPath);
	TempWorld->DestroyWorld(/*bInformEngineOfWorld=*/false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPMaterialsUnpaintedImportTest,
	"OpenSKP.Materials.UnpaintedOneAndTwoSided",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPMaterialsUnpaintedImportTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindMatTestRepoFile(TEXT("tests/models/unpainted.skp"));
	const FString JsonPath = FindMatTestRepoFile(TEXT("tests/expected/unpainted.json"));
	TestFalse(TEXT("Located tests/models/unpainted.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/unpainted.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/MaterialsUnpainted");
	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);

	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;

	const bool bImported = UInterchangeManager::GetInterchangeManager().ImportAsset(
		BaseContentPath,
		ScopedSource.GetSourceData(),
		Params);
	TestTrue(TEXT("ImportAsset on unpainted.skp succeeded"), bImported);

	VerifyModelMaterialsAgainstExpectedJson(*this, TEXT("unpainted"), SkpPath, JsonPath, BaseContentPath);

	// Verify one-sided Pink vs Two Sided Pink_2 use M_OpenSKP_Opaque vs M_OpenSKP_Opaque_TwoSided (D-15, D-20):
	UMaterialInstanceConstant* PinkOneSided = LoadObject<UMaterialInstanceConstant>(
		nullptr,
		TEXT("/Game/OpenSKPTests/MaterialsUnpainted/unpainted/Materials/Pink.Pink"));
	UMaterialInstanceConstant* PinkTwoSided = LoadObject<UMaterialInstanceConstant>(
		nullptr,
		TEXT("/Game/OpenSKPTests/MaterialsUnpainted/unpainted/Materials/Pink_2.Pink_2"));
	TestNotNull(TEXT("unpainted.skp created Pink"), PinkOneSided);
	TestNotNull(TEXT("unpainted.skp created Pink_2"), PinkTwoSided);
	if (PinkOneSided && PinkTwoSided)
	{
		TestFalse(TEXT("Pink is one-sided"), PinkOneSided->IsTwoSided());
		TestTrue(
			TEXT("Pink parent is M_OpenSKP_Opaque"),
			PinkOneSided->Parent != nullptr && PinkOneSided->Parent->GetName() == TEXT("M_OpenSKP_Opaque"));
		TestTrue(TEXT("Pink_2 is Two Sided"), PinkTwoSided->IsTwoSided());
		TestTrue(
			TEXT("Pink_2 parent is M_OpenSKP_Opaque_TwoSided"),
			PinkTwoSided->Parent != nullptr && PinkTwoSided->Parent->GetName() == TEXT("M_OpenSKP_Opaque_TwoSided"));
	}

	ClearDirtyPackagesUnderPath(BaseContentPath);
	return true;
}
