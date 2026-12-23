// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/SceneComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "HAL/PlatformFileManager.h"
#include "InterchangeAssetUserData.h"
#include "InterchangeManager.h"
#include "InterchangeSourceData.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "OpenSKPTranslator.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"

namespace
{
	FString FindAttributesTestRepoFile(const FString& RelativePath)
	{
		TArray<FString> Candidates;
		Candidates.Add(FPaths::Combine(FPaths::ProjectPluginsDir(), TEXT("OpenSKP"), TEXT(".."), RelativePath));
		Candidates.Add(FPaths::Combine(FPaths::ProjectDir(), TEXT(".."), TEXT(".."), RelativePath));
		Candidates.Add(FPaths::Combine(FPaths::ProjectDir(), RelativePath));
		for (const FString& Candidate : Candidates)
		{
			const FString Full = FPaths::ConvertRelativePathToFull(Candidate);
			if (FPaths::FileExists(Full))
			{
				return Full;
			}
		}
		return FString();
	}

	bool LoadAttributesExpectedJson(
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

	bool IsReservedAttrKey(const FString& Key)
	{
		return Key.StartsWith(TEXT("OpenSKP."), ESearchCase::IgnoreCase)
			|| Key.StartsWith(TEXT("Interchange"), ESearchCase::IgnoreCase);
	}

	TMap<FString, FString> ExtractSketchUpAttributesFromActor(AActor* Actor)
	{
		TMap<FString, FString> Result;
		if (!IsValid(Actor) || !Actor->GetRootComponent())
		{
			return Result;
		}
		// Use the exact Blueprint/Python-accessible IInterface_AssetUserData lookup path:
		UAssetUserData* BaseUd =
			Actor->GetRootComponent()->GetAssetUserDataOfClass(UInterchangeAssetUserData::StaticClass());
		if (const UInterchangeAssetUserData* InterchangeUd = Cast<UInterchangeAssetUserData>(BaseUd))
		{
			for (const TPair<FString, FString>& Pair : InterchangeUd->MetaData)
			{
				if (!IsReservedAttrKey(Pair.Key))
				{
					Result.Add(Pair.Key, Pair.Value);
				}
			}
		}
		return Result;
	}

	void VerifyActorsMatchExpectedAttributes(
		FAutomationTestBase& Test,
		const TMap<FString, AActor*>& ActorsByLabel,
		const TSharedPtr<FJsonObject>& ExpectedRoot,
		const TCHAR* Context)
	{
		const TArray<TSharedPtr<FJsonValue>>& ExpectedAttrs = ExpectedRoot->GetArrayField(TEXT("attributes"));
		TSet<FString> NodesWithExpectedAttrs;

		for (const TSharedPtr<FJsonValue>& EntryVal : ExpectedAttrs)
		{
			const TSharedPtr<FJsonObject> EntryObj = EntryVal->AsObject();
			const FString NodeName = EntryObj->GetStringField(TEXT("node"));
			NodesWithExpectedAttrs.Add(NodeName);

			AActor* Actor = ActorsByLabel.FindRef(NodeName);
			Test.TestNotNull(FString::Printf(TEXT("[%s] found actor '%s'"), Context, *NodeName), Actor);
			if (!Actor)
			{
				continue;
			}

			TMap<FString, FString> ExpectedMap;
			const TSharedPtr<FJsonObject>* PropsObj = nullptr;
			if (EntryObj->TryGetObjectField(TEXT("properties"), PropsObj) && PropsObj && PropsObj->IsValid())
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : (*PropsObj)->Values)
				{
					ExpectedMap.Add(FString::Printf(TEXT("dynamic_attributes.%s"), *KV.Key), KV.Value->AsString());
				}
			}
			const TSharedPtr<FJsonObject>* DictsObj = nullptr;
			if (EntryObj->TryGetObjectField(TEXT("attribute_dictionaries"), DictsObj) && DictsObj && DictsObj->IsValid())
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& DictKV : (*DictsObj)->Values)
				{
					const TSharedPtr<FJsonObject> DictEntries = DictKV.Value->AsObject();
					if (!DictEntries.IsValid())
					{
						continue;
					}
					for (const TPair<FString, TSharedPtr<FJsonValue>>& EntryKV : DictEntries->Values)
					{
						ExpectedMap.Add(
							FString::Printf(TEXT("%s.%s"), *DictKV.Key, *EntryKV.Key),
							EntryKV.Value->AsString());
					}
				}
			}

			const TMap<FString, FString> ActualMap = ExtractSketchUpAttributesFromActor(Actor);
			Test.TestEqual(
				FString::Printf(TEXT("[%s] '%s' SketchUp attribute count"), Context, *NodeName),
				ActualMap.Num(),
				ExpectedMap.Num());

			for (const TPair<FString, FString>& ExpKV : ExpectedMap)
			{
				const FString* ActualVal = ActualMap.Find(ExpKV.Key);
				Test.TestNotNull(
					FString::Printf(TEXT("[%s] '%s' has key '%s'"), Context, *NodeName, *ExpKV.Key),
					ActualVal);
				if (ActualVal)
				{
					Test.TestEqual(
						FString::Printf(TEXT("[%s] '%s' key '%s' value"), Context, *NodeName, *ExpKV.Key),
						*ActualVal,
						ExpKV.Value);
				}
			}
		}

		// Plain block (no attributes in SketchUp) must have 0 extra SketchUp attribute keys:
		AActor* PlainActor = ActorsByLabel.FindRef(TEXT("Plain block"));
		Test.TestNotNull(FString::Printf(TEXT("[%s] found 'Plain block'"), Context), PlainActor);
		if (PlainActor)
		{
			const TMap<FString, FString> PlainAttrs = ExtractSketchUpAttributesFromActor(PlainActor);
			Test.TestEqual(
				FString::Printf(TEXT("[%s] 'Plain block' has 0 extra SketchUp attributes"), Context),
				PlainAttrs.Num(),
				0);
		}
	}

	TSet<AActor*> SnapshotAttrWorldActors(UWorld* World)
	{
		TSet<AActor*> Result;
		if (!World)
		{
			return Result;
		}
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (AActor* Actor = *It)
			{
				Result.Add(Actor);
			}
		}
		return Result;
	}

	TArray<AActor*> CollectAttrSpawnedActors(UWorld* World, const TSet<AActor*>& PreExisting)
	{
		TArray<AActor*> Spawned;
		if (!World)
		{
			return Spawned;
		}
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Actor = *It;
			if (IsValid(Actor) && !PreExisting.Contains(Actor))
			{
				Spawned.Add(Actor);
			}
		}
		return Spawned;
	}

	void ClearAttrDirtyPackages(const FString& BaseContentPath)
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
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPAttributesImportAndReimportTest,
	"OpenSKP.Attributes.ImportReadbackAndReimportSync",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPAttributesImportAndReimportTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindAttributesTestRepoFile(TEXT("tests/models/attributes.skp"));
	const FString JsonPath = FindAttributesTestRepoFile(TEXT("tests/expected/attributes.json"));
	TestFalse(TEXT("Located tests/models/attributes.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/attributes.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	TSharedPtr<FJsonObject> ExpectedRoot;
	if (!LoadAttributesExpectedJson(*this, JsonPath, ExpectedRoot))
	{
		return false;
	}

	UWorld* EditorWorld = (GEditor != nullptr) ? GEditor->GetEditorWorldContext().World() : nullptr;
	TestNotNull(TEXT("Editor world is valid"), EditorWorld);
	if (!EditorWorld)
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/AttributesImport");
	const TSet<AActor*> PreExisting = SnapshotAttrWorldActors(EditorWorld);
	ON_SCOPE_EXIT
	{
		for (AActor* Actor : CollectAttrSpawnedActors(EditorWorld, PreExisting))
		{
			if (IsValid(Actor))
			{
				EditorWorld->EditorDestroyActor(Actor, /*bShouldModifyLevel=*/false);
			}
		}
		ClearAttrDirtyPackages(BaseContentPath);
	};

	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	Params.ImportLevel = EditorWorld->PersistentLevel;

	TestTrue(
		TEXT("attributes.skp ImportScene succeeded"),
		UInterchangeManager::GetInterchangeManager().ImportScene(BaseContentPath, ScopedSource.GetSourceData(), Params));

	const TArray<AActor*> SpawnedActors = CollectAttrSpawnedActors(EditorWorld, PreExisting);
	TMap<FString, AActor*> ActorsByLabel;
	for (AActor* Actor : SpawnedActors)
	{
		ActorsByLabel.Add(Actor->GetActorLabel(), Actor);
	}

	// 1. Verify all expected Dynamic Component + BIM + Facility attributes, empty strings, Unicode,
	// and 0 extra keys on Plain block:
	VerifyActorsMatchExpectedAttributes(*this, ActorsByLabel, ExpectedRoot, TEXT("initial"));

	// 2. Verify reimport syncs attributes (removes stale SketchUp keys, updates changed values,
	// and preserves OpenSKP.* / Interchange* metadata):
	AActor* FireDoor = ActorsByLabel.FindRef(TEXT("Fire door"));
	TestNotNull(TEXT("Found 'Fire door' for reimport sync check"), FireDoor);
	if (FireDoor && FireDoor->GetRootComponent())
	{
		UInterchangeAssetUserData* Ud = FireDoor->GetRootComponent()->GetAssetUserData<UInterchangeAssetUserData>();
		TestNotNull(TEXT("'Fire door' has UInterchangeAssetUserData"), Ud);
		if (Ud)
		{
			Ud->MetaData.Add(TEXT("BIM.stale_removed"), TEXT("should_be_cleared"));
			Ud->MetaData.Add(TEXT("BIM.sku"), TEXT("MUTATED"));
		}

		UE::Interchange::FScopedSourceData ScopedSource2(SkpPath);
		FImportAssetParameters Params2;
		Params2.bIsAutomated = true;
		Params2.bReplaceExisting = true;
		Params2.ImportLevel = EditorWorld->PersistentLevel;
		TestTrue(
			TEXT("attributes.skp second ImportScene succeeded"),
			UInterchangeManager::GetInterchangeManager().ImportScene(BaseContentPath, ScopedSource2.GetSourceData(), Params2));

		VerifyActorsMatchExpectedAttributes(*this, ActorsByLabel, ExpectedRoot, TEXT("reimport"));
		if (Ud)
		{
			TestFalse(
				TEXT("Reimport removed stale SketchUp attribute key 'BIM.stale_removed'"),
				Ud->MetaData.Contains(TEXT("BIM.stale_removed")));
			TestTrue(
				TEXT("Reimport preserved OpenSKP.PlacementUid"),
				Ud->MetaData.Contains(UOpenSKPTranslator::PlacementUidAttributeKey));
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPAttributesSaveReloadTest,
	"OpenSKP.Attributes.SaveUnloadAndReloadPersistence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPAttributesSaveReloadTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindAttributesTestRepoFile(TEXT("tests/models/attributes.skp"));
	const FString JsonPath = FindAttributesTestRepoFile(TEXT("tests/expected/attributes.json"));
	TestFalse(TEXT("Located tests/models/attributes.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/attributes.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty() || !GEditor)
	{
		return false;
	}

	TSharedPtr<FJsonObject> ExpectedRoot;
	if (!LoadAttributesExpectedJson(*this, JsonPath, ExpectedRoot))
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/AttributesPersistence");
	const FString SavedMapAssetPath = TEXT("/Game/OpenSKPTests/SavedAttributesPersistenceMap");
	const FString SavedMapDiskFilename =
		FPackageName::LongPackageNameToFilename(SavedMapAssetPath, FPackageName::GetMapPackageExtension());

	ON_SCOPE_EXIT
	{
		UEditorLoadingAndSavingUtils::NewBlankMap(/*bSaveExistingMap=*/false);
		ClearAttrDirtyPackages(BaseContentPath);
		if (FPaths::FileExists(SavedMapDiskFilename))
		{
			FPlatformFileManager::Get().GetPlatformFile().DeleteFile(*SavedMapDiskFilename);
		}
	};

	UWorld* ImportWorld = UEditorLoadingAndSavingUtils::NewBlankMap(/*bSaveExistingMap=*/false);
	TestNotNull(TEXT("Created blank map for attributes persistence test"), ImportWorld);
	if (!ImportWorld)
	{
		return false;
	}

	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	Params.ImportLevel = ImportWorld->PersistentLevel;

	TestTrue(
		TEXT("attributes.skp ImportScene into new level succeeded"),
		UInterchangeManager::GetInterchangeManager().ImportScene(BaseContentPath, ScopedSource.GetSourceData(), Params));

	// Save the level to disk, unload completely via NewBlankMap + GC, and reload from disk:
	TestTrue(TEXT("SaveMap succeeded"), UEditorLoadingAndSavingUtils::SaveMap(ImportWorld, SavedMapAssetPath));
	TestTrue(TEXT("Saved .umap exists on disk"), FPaths::FileExists(SavedMapDiskFilename));

	UWorld* BlankWorld = UEditorLoadingAndSavingUtils::NewBlankMap(/*bSaveExistingMap=*/false);
	TestNotNull(TEXT("Loaded blank map to unload saved level"), BlankWorld);
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);

	UWorld* ReloadedWorld = UEditorLoadingAndSavingUtils::LoadMap(SavedMapAssetPath);
	TestNotNull(TEXT("Reloaded saved level from disk"), ReloadedWorld);
	if (!ReloadedWorld)
	{
		return false;
	}

	TMap<FString, AActor*> ReloadedByLabel;
	for (TActorIterator<AActor> It(ReloadedWorld); It; ++It)
	{
		if (IsValid(*It))
		{
			ReloadedByLabel.Add((*It)->GetActorLabel(), *It);
		}
	}

	VerifyActorsMatchExpectedAttributes(*this, ReloadedByLabel, ExpectedRoot, TEXT("reloaded"));
	return true;
}
