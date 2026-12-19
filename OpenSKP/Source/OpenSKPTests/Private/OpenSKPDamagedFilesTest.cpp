// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include <string_view>

#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "IAssetTools.h"
#include "InterchangeManager.h"
#include "InterchangeResult.h"
#include "InterchangeResultsContainer.h"
#include "InterchangeSourceData.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"
#include "Nodes/InterchangeBaseNodeContainer.h"
#include "OpenSKPCore/ImportPlan.h"
#include "OpenSKPTranslator.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	FString DamagedTestUtf8ToFString(std::string_view Str)
	{
		const FUTF8ToTCHAR Conv(Str.data(), static_cast<int32>(Str.size()));
		return FString(Conv.Length(), Conv.Get());
	}

	FString FindDamagedTestRepoFile(const FString& RelativeFromRepoRoot)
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

	void ClearDamagedTestDirtyPackages(const FString& BaseContentPath)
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

	int32 CountNodesInContainer(const UInterchangeBaseNodeContainer& Container)
	{
		int32 Count = 0;
		Container.IterateNodes([&Count](const FString&, UInterchangeBaseNode*)
		{
			++Count;
		});
		return Count;
	}

	TSet<AActor*> SnapshotActors(UWorld* World)
	{
		TSet<AActor*> Out;
		if (World)
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (AActor* Actor = *It)
				{
					Out.Add(Actor);
				}
			}
		}
		return Out;
	}

	FString SanitizeExpectedLibraryErrorForAnalytics(FString LibraryError)
	{
		LibraryError.ReplaceInline(TEXT(" | "), TEXT(", "));
		LibraryError.ReplaceInline(TEXT("|"), TEXT(", "));
		LibraryError.ReplaceInline(TEXT(":"), TEXT(" -"));
		return LibraryError;
	}

	bool ResultsContainError(const UInterchangeResultsContainer* Results)
	{
		if (!Results)
		{
			return false;
		}
		for (const UInterchangeResult* Res : Results->GetResults())
		{
			if (Res && Res->GetResultType() == EInterchangeResultType::Error)
			{
				return true;
			}
		}
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPDamagedFilesTranslatorTest,
	"OpenSKP.DamagedFiles.TranslatorChecksBeforeCreatingNodes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPDamagedFilesTranslatorTest::RunTest(const FString& Parameters)
{
	// SPEC section 11: damaged files must be read and checked before any Interchange node is made,
	// producing one clear Message Log error entry carrying the file name and the library's error text.
	const FString EmptySkp = FindDamagedTestRepoFile(TEXT("tests/damaged/empty.skp"));
	const FString NotAModelSkp = FindDamagedTestRepoFile(TEXT("tests/damaged/not_a_model.skp"));
	const FString CutInHalfSkp = FindDamagedTestRepoFile(TEXT("tests/damaged/cut_in_half.skp"));
	TestFalse(TEXT("Located tests/damaged/empty.skp"), EmptySkp.IsEmpty());
	TestFalse(TEXT("Located tests/damaged/not_a_model.skp"), NotAModelSkp.IsEmpty());
	TestFalse(TEXT("Located tests/damaged/cut_in_half.skp"), CutInHalfSkp.IsEmpty());
	if (EmptySkp.IsEmpty() || NotAModelSkp.IsEmpty() || CutInHalfSkp.IsEmpty())
	{
		return false;
	}

	// Also synthesize temporary zero-byte and renamed-text .skp files inside Saved/ to verify
	// freshly created invalid files directly alongside the three repository fixtures:
	const FString TempDir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OpenSKPDamagedTestTemp")));
	IFileManager::Get().MakeDirectory(*TempDir, /*Tree=*/true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, /*RequireExists=*/false, /*Tree=*/true);
	};

	const FString GeneratedZeroSkp = FPaths::Combine(TempDir, TEXT("generated_zero.skp"));
	const FString GeneratedTextSkp = FPaths::Combine(TempDir, TEXT("generated_text.skp"));
	TestTrue(
		TEXT("Created temporary 0-byte .skp"),
		FFileHelper::SaveArrayToFile(TArray<uint8>(), *GeneratedZeroSkp));
	TestTrue(
		TEXT("Created temporary renamed-text .skp"),
		FFileHelper::SaveStringToFile(TEXT("not a SketchUp file\n"), *GeneratedTextSkp));

	const TArray<FString> DamagedPaths = {
		EmptySkp,
		NotAModelSkp,
		CutInHalfSkp,
		GeneratedZeroSkp,
		GeneratedTextSkp,
	};

	for (const FString& BadPath : DamagedPaths)
	{
		const FString CleanFileName = FPaths::GetCleanFilename(BadPath);

		// Read OpenSKPCore's dynamic library error (not hardcoding exact wording, per tests/damaged/README.md):
		const FTCHARToUTF8 Utf8Path(*BadPath);
		const openskp_unreal::LoadedImportPlan CoreLoaded = openskp_unreal::LoadedImportPlan::FromFile(
			std::string_view(Utf8Path.Get(), static_cast<std::size_t>(Utf8Path.Length())));
		TestFalse(FString::Printf(TEXT("[%s] OpenSKPCore FromFile ok() == false"), *CleanFileName), CoreLoaded.ok());
		TestNull(FString::Printf(TEXT("[%s] OpenSKPCore FromFile plan() == nullptr"), *CleanFileName), CoreLoaded.plan());
		const FString RawLibraryError = DamagedTestUtf8ToFString(CoreLoaded.error());
		TestFalse(FString::Printf(TEXT("[%s] OpenSKPCore error() is non-empty"), *CleanFileName), RawLibraryError.IsEmpty());
		const FString ExpectedErrorFragment = SanitizeExpectedLibraryErrorForAnalytics(RawLibraryError);

		TStrongObjectPtr<UInterchangeSourceData> SourceData(UInterchangeManager::CreateSourceData(BadPath));
		TStrongObjectPtr<UOpenSKPTranslator> Translator(NewObject<UOpenSKPTranslator>(GetTransientPackage()));
		TStrongObjectPtr<UInterchangeBaseNodeContainer> NodeContainer(
			NewObject<UInterchangeBaseNodeContainer>(GetTransientPackage()));
		TStrongObjectPtr<UInterchangeResultsContainer> ResultsContainer(
			NewObject<UInterchangeResultsContainer>(GetTransientPackage()));

		Translator->SetResultsContainer(ResultsContainer.Get());
		Translator->SourceData = SourceData.Get();

		const bool bTranslated = Translator->Translate(*NodeContainer);
		Translator->ReleaseSource();

		TestFalse(FString::Printf(TEXT("[%s] UOpenSKPTranslator::Translate returns false"), *CleanFileName), bTranslated);
		TestEqual(
			FString::Printf(TEXT("[%s] 0 Interchange nodes created before checking file"), *CleanFileName),
			CountNodesInContainer(*NodeContainer),
			0);

		const TArray<UInterchangeResult*> Results = ResultsContainer->GetResults();
		TestEqual(
			FString::Printf(TEXT("[%s] Translator records exactly 1 Message Log error result"), *CleanFileName),
			Results.Num(),
			1);
		if (Results.Num() == 1 && Results[0] != nullptr)
		{
			const UInterchangeResult* ErrResult = Results[0];
			TestEqual(
				FString::Printf(TEXT("[%s] Result severity is Error"), *CleanFileName),
				static_cast<int32>(ErrResult->GetResultType()),
				static_cast<int32>(EInterchangeResultType::Error));
			TestEqual(
				FString::Printf(TEXT("[%s] Error SourceAssetName matches file path"), *CleanFileName),
				ErrResult->SourceAssetName,
				BadPath);

			const FString ErrorText = ErrResult->GetText().ToString();
			const FString MessageLogText = ErrResult->GetMessageLogText().ToString();
			TestFalse(FString::Printf(TEXT("[%s] Error text is non-empty"), *CleanFileName), ErrorText.IsEmpty());
			TestFalse(FString::Printf(TEXT("[%s] MessageLogText is non-empty"), *CleanFileName), MessageLogText.IsEmpty());
			TestTrue(
				FString::Printf(TEXT("[%s] Message Log text includes file name"), *CleanFileName),
				MessageLogText.Contains(CleanFileName));
			TestTrue(
				FString::Printf(TEXT("[%s] Message Log text includes OpenSKP library error text"), *CleanFileName),
				MessageLogText.Contains(ExpectedErrorFragment));
			TestFalse(
				FString::Printf(TEXT("[%s] Error text contains no raw '|' or ':' analytics separator"), *CleanFileName),
				ErrorText.Contains(TEXT("|")) || ErrorText.Contains(TEXT(":")));
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPDamagedFilesFullImportsTest,
	"OpenSKP.DamagedFiles.ContentBrowserAndSceneImportCreateNoAssets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPDamagedFilesFullImportsTest::RunTest(const FString& Parameters)
{
	const FString EmptySkp = FindDamagedTestRepoFile(TEXT("tests/damaged/empty.skp"));
	const FString NotAModelSkp = FindDamagedTestRepoFile(TEXT("tests/damaged/not_a_model.skp"));
	const FString CutInHalfSkp = FindDamagedTestRepoFile(TEXT("tests/damaged/cut_in_half.skp"));
	const FString ValidSkp = FindDamagedTestRepoFile(TEXT("tests/models/two_sided.skp"));
	TestFalse(TEXT("Located tests/damaged/empty.skp"), EmptySkp.IsEmpty());
	TestFalse(TEXT("Located tests/damaged/not_a_model.skp"), NotAModelSkp.IsEmpty());
	TestFalse(TEXT("Located tests/damaged/cut_in_half.skp"), CutInHalfSkp.IsEmpty());
	TestFalse(TEXT("Located tests/models/two_sided.skp"), ValidSkp.IsEmpty());
	if (EmptySkp.IsEmpty() || NotAModelSkp.IsEmpty() || CutInHalfSkp.IsEmpty() || ValidSkp.IsEmpty())
	{
		return false;
	}

	const FString RootTestContentPath = TEXT("/Game/OpenSKPTests/DamagedFiles");
	ON_SCOPE_EXIT
	{
		ClearDamagedTestDirtyPackages(RootTestContentPath);
	};

	FAssetRegistryModule& AssetRegistryModule =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	FAssetToolsModule& AssetToolsModule =
		FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));

	struct FDamagedCase
	{
		FString Tag;
		FString FilePath;
	};
	const TArray<FDamagedCase> Cases = {
		{ TEXT("Empty"), EmptySkp },
		{ TEXT("NotAModel"), NotAModelSkp },
		{ TEXT("CutInHalf"), CutInHalfSkp },
	};

	for (const FDamagedCase& Case : Cases)
	{
		const FString CleanFileName = FPaths::GetCleanFilename(Case.FilePath);
		const FString Stem = FPaths::GetBaseFilename(Case.FilePath);

		const FTCHARToUTF8 Utf8Path(*Case.FilePath);
		const openskp_unreal::LoadedImportPlan CoreLoaded = openskp_unreal::LoadedImportPlan::FromFile(
			std::string_view(Utf8Path.Get(), static_cast<std::size_t>(Utf8Path.Length())));
		const FString ExpectedErrorFragment =
			SanitizeExpectedLibraryErrorForAnalytics(DamagedTestUtf8ToFString(CoreLoaded.error()));

		// 1. Content Browser / Asset import (both ImportAsset + ImportAssetWithResult + ImportAssetTasks):
		{
			const FString AssetSyncPath = FString::Printf(TEXT("%s/%s_AssetSync"), *RootTestContentPath, *Case.Tag);
			const FString AssetResultPath = FString::Printf(TEXT("%s/%s_AssetResult"), *RootTestContentPath, *Case.Tag);
			const FString AssetTaskPath = FString::Printf(TEXT("%s/%s_AssetTask"), *RootTestContentPath, *Case.Tag);

			UE::Interchange::FScopedSourceData ScopedSource(Case.FilePath);
			FImportAssetParameters AssetParams;
			AssetParams.bIsAutomated = true;
			AssetParams.bReplaceExisting = true;

			// Note: in UE 5.8, UInterchangeManager::ImportAsset's bool return value reflects
			// FImportResult::IsValid() (task graph reached EStatus::Done rather than EStatus::Invalid).
			// Import failure is reported via 0 imported objects and EInterchangeResultType::Error in GetResults().
			TArray<UObject*> ImportedObjects;
			UInterchangeManager::GetInterchangeManager().ImportAsset(
				AssetSyncPath,
				ScopedSource.GetSourceData(),
				AssetParams,
				ImportedObjects);
			TestEqual(
				FString::Printf(TEXT("[%s] ImportAsset outputs 0 objects"), *CleanFileName),
				ImportedObjects.Num(),
				0);

			TArray<FAssetData> SyncAssets;
			AssetRegistryModule.Get().GetAssetsByPath(FName(*AssetSyncPath), SyncAssets, /*bRecursive=*/true);
			TestEqual(
				FString::Printf(TEXT("[%s] ImportAsset created 0 assets in AssetRegistry"), *CleanFileName),
				SyncAssets.Num(),
				0);

			UE::Interchange::FAssetImportResultRef AssetResult =
				UInterchangeManager::GetInterchangeManager().ImportAssetWithResult(
					AssetResultPath,
					ScopedSource.GetSourceData(),
					AssetParams);
			AssetResult->WaitUntilDone(/*bSynchronous=*/true);
			TestEqual(
				FString::Printf(TEXT("[%s] ImportAssetWithResult imported 0 objects"), *CleanFileName),
				AssetResult->GetImportedObjects().Num(),
				0);
			TestTrue(
				FString::Printf(TEXT("[%s] ImportAssetWithResult reports EInterchangeResultType::Error"), *CleanFileName),
				ResultsContainError(AssetResult->GetResults()));

			int32 OpenSKPErrorCount = 0;
			if (UInterchangeResultsContainer* Results = AssetResult->GetResults())
			{
				for (const UInterchangeResult* Res : Results->GetResults())
				{
					if (Res && Res->GetResultType() == EInterchangeResultType::Error)
					{
						const FString MsgLogText = Res->GetMessageLogText().ToString();
						if (MsgLogText.Contains(ExpectedErrorFragment) && MsgLogText.Contains(CleanFileName))
						{
							++OpenSKPErrorCount;
						}
					}
				}
			}
			TestEqual(
				FString::Printf(TEXT("[%s] ImportAssetWithResult records 1 OpenSKP Message Log error with library text"), *CleanFileName),
				OpenSKPErrorCount,
				1);

			TArray<FAssetData> ResultAssets;
			AssetRegistryModule.Get().GetAssetsByPath(FName(*AssetResultPath), ResultAssets, /*bRecursive=*/true);
			TestEqual(
				FString::Printf(TEXT("[%s] ImportAssetWithResult created 0 assets in AssetRegistry"), *CleanFileName),
				ResultAssets.Num(),
				0);

			TStrongObjectPtr<UAssetImportTask> ImportTask(NewObject<UAssetImportTask>(GetTransientPackage()));
			ImportTask->Filename = Case.FilePath;
			ImportTask->DestinationPath = AssetTaskPath;
			ImportTask->bAutomated = true;
			ImportTask->bReplaceExisting = true;
			ImportTask->bReplaceExistingSettings = true;
			ImportTask->bSave = false;
			ImportTask->bAsync = false;

			AssetToolsModule.Get().ImportAssetTasks({ ImportTask.Get() });
			TestEqual(
				FString::Printf(TEXT("[%s] ContentBrowser ImportAssetTasks produced 0 objects"), *CleanFileName),
				ImportTask->GetObjects().Num(),
				0);

			TArray<FAssetData> TaskAssets;
			AssetRegistryModule.Get().GetAssetsByPath(FName(*AssetTaskPath), TaskAssets, /*bRecursive=*/true);
			TestEqual(
				FString::Printf(TEXT("[%s] ContentBrowser ImportAssetTasks created 0 assets"), *CleanFileName),
				TaskAssets.Num(),
				0);
		}

		// 2. File -> Import Into Level (ImportScene + ImportSceneAsync):
		// Must report failure, spawn 0 actors, and create 0 assets (including NO SceneImport_<name> asset; SPEC section 11).
		{
			const FString SceneSyncPath = FString::Printf(TEXT("%s/%s_SceneSync"), *RootTestContentPath, *Case.Tag);
			const FString SceneAsyncPath = FString::Printf(TEXT("%s/%s_SceneAsync"), *RootTestContentPath, *Case.Tag);

			UWorld* TempWorld = UWorld::CreateWorld(
				EWorldType::Editor,
				/*bInformEngineOfWorld=*/false,
				*FString::Printf(TEXT("OpenSKPDamagedSceneWorld_%s"), *Case.Tag));
			TestNotNull(TEXT("Created isolated UWorld for damaged scene import check"), TempWorld);
			if (!TempWorld)
			{
				return false;
			}
			ON_SCOPE_EXIT
			{
				TempWorld->DestroyWorld(/*bInformEngineOfWorld=*/false);
			};

			const TSet<AActor*> PreImportActors = SnapshotActors(TempWorld);

			UE::Interchange::FScopedSourceData ScopedSource(Case.FilePath);
			FImportAssetParameters SceneParams;
			SceneParams.bIsAutomated = true;
			SceneParams.bReplaceExisting = true;
			SceneParams.ImportLevel = TempWorld->PersistentLevel;

			UInterchangeManager::GetInterchangeManager().ImportScene(
				SceneSyncPath,
				ScopedSource.GetSourceData(),
				SceneParams);

			TArray<FAssetData> SceneAssets;
			AssetRegistryModule.Get().GetAssetsByPath(FName(*SceneSyncPath), SceneAssets, /*bRecursive=*/true);
			TestEqual(
				FString::Printf(TEXT("[%s] ImportScene created 0 assets (no SceneImport_%s)"), *CleanFileName, *Stem),
				SceneAssets.Num(),
				0);

			const FString CandidateSceneImportPkg1 = FString::Printf(TEXT("%s/SceneImport_%s"), *SceneSyncPath, *Stem);
			const FString CandidateSceneImportPkg2 =
				FString::Printf(TEXT("%s/%s/SceneImport_%s"), *SceneSyncPath, *Stem, *Stem);
			TestNull(
				FString::Printf(TEXT("[%s] No SceneImport_%s object in root path"), *CleanFileName, *Stem),
				FindObject<UObject>(nullptr, *FString::Printf(TEXT("%s.SceneImport_%s"), *CandidateSceneImportPkg1, *Stem)));
			TestNull(
				FString::Printf(TEXT("[%s] No SceneImport_%s object in model subfolder"), *CleanFileName, *Stem),
				FindObject<UObject>(nullptr, *FString::Printf(TEXT("%s.SceneImport_%s"), *CandidateSceneImportPkg2, *Stem)));
			TestFalse(
				FString::Printf(TEXT("[%s] No SceneImport_%s package exists"), *CleanFileName, *Stem),
				FPackageName::DoesPackageExist(CandidateSceneImportPkg1) ||
					FPackageName::DoesPackageExist(CandidateSceneImportPkg2));

			int32 NewlySpawnedActorCount = 0;
			for (TActorIterator<AActor> It(TempWorld); It; ++It)
			{
				if (AActor* Actor = *It)
				{
					if (!PreImportActors.Contains(Actor))
					{
						++NewlySpawnedActorCount;
					}
				}
			}
			TestEqual(
				FString::Printf(TEXT("[%s] ImportScene spawned 0 actors"), *CleanFileName),
				NewlySpawnedActorCount,
				0);

			TTuple<UE::Interchange::FAssetImportResultRef, UE::Interchange::FSceneImportResultRef> AsyncPair =
				UInterchangeManager::GetInterchangeManager().ImportSceneAsync(
					SceneAsyncPath,
					ScopedSource.GetSourceData(),
					SceneParams);
			AsyncPair.Key->WaitUntilDone(/*bSynchronous=*/true);
			AsyncPair.Value->WaitUntilDone(/*bSynchronous=*/true);

			TestEqual(
				FString::Printf(TEXT("[%s] ImportSceneAsync imported 0 assets"), *CleanFileName),
				AsyncPair.Key->GetImportedObjects().Num(),
				0);
			TestEqual(
				FString::Printf(TEXT("[%s] ImportSceneAsync imported 0 scene objects"), *CleanFileName),
				AsyncPair.Value->GetImportedObjects().Num(),
				0);
			TestTrue(
				FString::Printf(TEXT("[%s] ImportSceneAsync reports EInterchangeResultType::Error"), *CleanFileName),
				ResultsContainError(AsyncPair.Key->GetResults()));

			int32 SceneErrorCount = 0;
			if (UInterchangeResultsContainer* Results = AsyncPair.Key->GetResults())
			{
				for (const UInterchangeResult* Res : Results->GetResults())
				{
					if (Res && Res->GetResultType() == EInterchangeResultType::Error)
					{
						const FString MsgLogText = Res->GetMessageLogText().ToString();
						if (MsgLogText.Contains(ExpectedErrorFragment) && MsgLogText.Contains(CleanFileName))
						{
							++SceneErrorCount;
						}
					}
				}
			}
			TestEqual(
				FString::Printf(TEXT("[%s] ImportSceneAsync records 1 OpenSKP Message Log error with library text"), *CleanFileName),
				SceneErrorCount,
				1);

			TArray<FAssetData> AsyncSceneAssets;
			AssetRegistryModule.Get().GetAssetsByPath(FName(*SceneAsyncPath), AsyncSceneAssets, /*bRecursive=*/true);
			TestEqual(
				FString::Printf(TEXT("[%s] ImportSceneAsync created 0 assets in AssetRegistry"), *CleanFileName),
				AsyncSceneAssets.Num(),
				0);
		}
	}

	// 3. Verify the editor and importer remain healthy after handling all three damaged files:
	{
		const FString RecoveryPath = FString::Printf(TEXT("%s/ValidAfterDamaged"), *RootTestContentPath);
		UE::Interchange::FScopedSourceData ValidSource(ValidSkp);
		FImportAssetParameters ValidParams;
		ValidParams.bIsAutomated = true;
		ValidParams.bReplaceExisting = true;
		TArray<UObject*> ValidObjects;
		const bool bValidOk = UInterchangeManager::GetInterchangeManager().ImportAsset(
			RecoveryPath,
			ValidSource.GetSourceData(),
			ValidParams,
			ValidObjects);
		TestTrue(TEXT("Valid .skp import succeeds cleanly after damaged-file failures"), bValidOk);
		TestTrue(TEXT("Valid .skp import creates assets after damaged-file failures"), ValidObjects.Num() > 0);
	}

	return true;
}
