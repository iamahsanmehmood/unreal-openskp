// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include <string_view>

#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "InterchangeAssetUserData.h"
#include "InterchangeManager.h"
#include "InterchangeResultsContainer.h"
#include "InterchangeSceneNode.h"
#include "InterchangeSourceData.h"
#include "Interfaces/IPluginManager.h"
#include "Layers/Layer.h"
#include "Layers/LayersSubsystem.h"
#include "MeshDescription.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"
#include "Nodes/InterchangeBaseNodeContainer.h"
#include "Nodes/InterchangeUserDefinedAttribute.h"
#include "OpenSKPImporterModule.h"
#include "OpenSKPTranslator.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	FString FindTagsTestRepoFile(const FString& RelativeFromRepoRoot)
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

	bool LoadTagsExpectedJson(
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

	void ClearTagsDirtyPackages(const FString& BaseContentPath)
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

	TSet<AActor*> SnapshotActorsInWorld(UWorld* World)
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

	TArray<AActor*> CollectSpawnedActorsInWorld(UWorld* World, const TSet<AActor*>& PreExisting)
	{
		TArray<AActor*> Out;
		if (World)
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Actor = *It;
				if (IsValid(Actor) && !PreExisting.Contains(Actor))
				{
					Out.Add(Actor);
				}
			}
		}
		return Out;
	}

	bool ReadActorUserDataAttr(AActor* Actor, const TCHAR* Key, FString& OutVal)
	{
		if (!Actor || !Actor->GetRootComponent())
		{
			return false;
		}
		if (const UInterchangeAssetUserData* UserData =
			Actor->GetRootComponent()->GetAssetUserData<UInterchangeAssetUserData>())
		{
			if (const FString* Found = UserData->MetaData.Find(Key))
			{
				OutVal = *Found;
				return true;
			}
		}
		return false;
	}

	void CleanupSpawnedSceneAndLayers(
		UWorld* World,
		ULayersSubsystem* LayersSub,
		const TArray<AActor*>& SpawnedActors,
		const TSet<FName>& PreExistingLayers,
		const FString& BaseContentPath)
	{
		if (LayersSub && SpawnedActors.Num() > 0)
		{
			LayersSub->DisassociateActorsFromLayers(SpawnedActors);
		}
		if (World)
		{
			for (AActor* Actor : SpawnedActors)
			{
				if (IsValid(Actor))
				{
					World->DestroyActor(Actor);
				}
			}
			if (World->PersistentLevel)
			{
				if (UPackage* LevelPkg = World->PersistentLevel->GetOutermost())
				{
					LevelPkg->SetDirtyFlag(false);
				}
			}
		}
		if (LayersSub)
		{
			TArray<FName> CurrentLayers;
			LayersSub->AddAllLayerNamesTo(CurrentLayers);
			for (const FName& LayerName : CurrentLayers)
			{
				if (!PreExistingLayers.Contains(LayerName))
				{
					LayersSub->DeleteLayer(LayerName);
				}
			}
		}
		ClearTagsDirtyPackages(BaseContentPath);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPTagsGardenStudioTest,
	"OpenSKP.TagsAndHidden.GardenStudioLayers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPTagsGardenStudioTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindTagsTestRepoFile(TEXT("tests/models/garden_studio.skp"));
	const FString JsonPath = FindTagsTestRepoFile(TEXT("tests/expected/garden_studio.json"));
	TestFalse(TEXT("Located tests/models/garden_studio.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/garden_studio.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	TSharedPtr<FJsonObject> ExpectedRoot;
	if (!LoadTagsExpectedJson(*this, JsonPath, ExpectedRoot))
	{
		return false;
	}

	// 1. Direct UOpenSKPTranslator::Translate check: AddLayerName per placed node (excluding ROOT) and visibility.
	{
		TStrongObjectPtr<UInterchangeSourceData> SourceData(UInterchangeManager::CreateSourceData(SkpPath));
		TStrongObjectPtr<UOpenSKPTranslator> Translator(NewObject<UOpenSKPTranslator>(GetTransientPackage()));
		TStrongObjectPtr<UInterchangeBaseNodeContainer> Container(NewObject<UInterchangeBaseNodeContainer>(GetTransientPackage()));
		Translator->SetResultsContainer(NewObject<UInterchangeResultsContainer>(GetTransientPackage()));
		Translator->SourceData = SourceData.Get();

		TestTrue(TEXT("UOpenSKPTranslator::Translate succeeded for garden_studio.skp"), Translator->Translate(*Container));

		int32 SceneNodeCount = 0;
		TMap<FString, int32> TranslatedLayerCounts;
		Container->IterateNodesOfType<UInterchangeSceneNode>(
			[&](const FString& NodeUid, UInterchangeSceneNode* SceneNode)
			{
				bool bIsCameraNode = false;
				FString PayloadKey;
				UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
					SceneNode,
					UOpenSKPTranslator::IsCameraNodeAttributeKey,
					bIsCameraNode,
					PayloadKey);

				++SceneNodeCount;
				bool bIsRoot = false;
				SceneNode->GetCustomIsSceneRoot(bIsRoot);

				TArray<FString> LayerNames;
				SceneNode->GetLayerNames(LayerNames);
				if (bIsRoot || bIsCameraNode)
				{
					TestEqual(TEXT("Root or camera UInterchangeSceneNode has 0 LayerNames"), LayerNames.Num(), 0);
				}
				else
				{
					TestEqual(TEXT("Non-root UInterchangeSceneNode has 1 LayerName"), LayerNames.Num(), 1);
					if (LayerNames.Num() == 1)
					{
						TranslatedLayerCounts.FindOrAdd(LayerNames[0]) += 1;
					}
				}

				bool bActorVis = false;
				TestTrue(TEXT("SceneNode sets CustomActorVisibility"), SceneNode->GetCustomActorVisibility(bActorVis));
				TestTrue(TEXT("garden_studio SceneNode CustomActorVisibility == true"), bActorVis);
			});

		// 1 root + 99 placed nodes + 1 Scenes container + 4 cameras = 105 scene nodes.
		TestEqual(TEXT("garden_studio translated 105 UInterchangeSceneNodes (1 root + 99 nodes + Scenes + 4 cameras)"), SceneNodeCount, 105);
		for (const TSharedPtr<FJsonValue>& TagVal : ExpectedRoot->GetArrayField(TEXT("tags")))
		{
			const TSharedPtr<FJsonObject> TagObj = TagVal->AsObject();
			const FString TagName = TagObj->GetStringField(TEXT("name"));
			const int32 ExpectedCount = static_cast<int32>(TagObj->GetIntegerField(TEXT("nodes")));
			TestEqual(
				FString::Printf(TEXT("Translated AddLayerName count for tag '%s'"), *TagName),
				TranslatedLayerCounts.FindRef(TagName),
				ExpectedCount);
		}
		Translator->ReleaseSource();
	}

	// 2. Full UInterchangeManager::ImportScene into the editor world so both AActor::Layers and ULayersSubsystem are tested.
	TestNotNull(TEXT("GEditor is valid"), GEditor);
	if (!GEditor)
	{
		return false;
	}
	// Load a non-World-Partition classic map so AActor::SupportsLayers() is true and ULayersSubsystem updates IsHiddenEd().
	UWorld* EditorWorld = UEditorLoadingAndSavingUtils::LoadMap(TEXT("/Engine/Maps/Templates/Template_Default"));
	if (!EditorWorld)
	{
		EditorWorld = GEditor->GetEditorWorldContext().World();
	}
	ULayersSubsystem* LayersSub = GEditor->GetEditorSubsystem<ULayersSubsystem>();
	TestNotNull(TEXT("EditorWorld is valid"), EditorWorld);
	TestNotNull(TEXT("ULayersSubsystem is valid"), LayersSub);
	if (!EditorWorld || !LayersSub)
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/TagsGardenStudio");
	const TSet<AActor*> PreExistingActors = SnapshotActorsInWorld(EditorWorld);
	TArray<FName> PreExistingLayerList;
	LayersSub->AddAllLayerNamesTo(PreExistingLayerList);
	const TSet<FName> PreExistingLayers(PreExistingLayerList);

	TArray<AActor*> SpawnedActors;
	ON_SCOPE_EXIT
	{
		CleanupSpawnedSceneAndLayers(EditorWorld, LayersSub, SpawnedActors, PreExistingLayers, BaseContentPath);
	};

	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	Params.ImportLevel = EditorWorld->PersistentLevel;

	const double StartSec = FPlatformTime::Seconds();
	const bool bImported = UInterchangeManager::GetInterchangeManager().ImportScene(
		BaseContentPath,
		ScopedSource.GetSourceData(),
		Params);
	const double ElapsedSec = FPlatformTime::Seconds() - StartSec;
	AddInfo(FString::Printf(TEXT("garden_studio.skp ImportScene (tags test) completed in %.3f s"), ElapsedSec));
	TestTrue(TEXT("garden_studio.skp ImportScene succeeded"), bImported);

	SpawnedActors = CollectSpawnedActorsInWorld(EditorWorld, PreExistingActors);
	const TSet<AActor*> SpawnedSet(SpawnedActors);
	TestEqual(TEXT("garden_studio spawned 105 actors (1 root + 99 placed + Scenes + 4 cameras)"), SpawnedActors.Num(), 105);

	TMap<FName, int32> ActorLayerCounts;
	int32 HiddenInEditorCount = 0;
	int32 HiddenInGameCount = 0;
	AActor* RoofActor = nullptr;

	for (AActor* Actor : SpawnedActors)
	{
		const bool bIsRoot = (Actor->GetAttachParentActor() == nullptr || !SpawnedSet.Contains(Actor->GetAttachParentActor()));
		const bool bIsScenesOrCamera =
			(Actor->GetActorLabel() == TEXT("Scenes") && !Actor->IsA<AStaticMeshActor>())
			|| (Actor->GetAttachParentActor() != nullptr && Actor->GetAttachParentActor()->GetActorLabel() == TEXT("Scenes"));
		if (bIsRoot || bIsScenesOrCamera)
		{
			TestEqual(TEXT("Root or camera actor has 0 Layers"), Actor->Layers.Num(), 0);
		}
		else
		{
			TestEqual(
				FString::Printf(TEXT("Placed actor '%s' belongs to exactly 1 Layer"), *Actor->GetActorLabel()),
				Actor->Layers.Num(),
				1);
			for (const FName& LayerName : Actor->Layers)
			{
				ActorLayerCounts.FindOrAdd(LayerName) += 1;
				if (LayerName == FName(TEXT("Roof")))
				{
					RoofActor = Actor;
				}
			}
		}

		if (Actor->IsHiddenEd())
		{
			++HiddenInEditorCount;
		}
		if (Actor->IsHidden())
		{
			++HiddenInGameCount;
		}
	}

	TestEqual(TEXT("garden_studio has 0 actors hidden in editor"), HiddenInEditorCount, 0);
	TestEqual(TEXT("garden_studio has 0 actors hidden in game"), HiddenInGameCount, 0);

	// Check every tag entry in tests/expected/garden_studio.json (SPEC section 9):
	for (const TSharedPtr<FJsonValue>& TagVal : ExpectedRoot->GetArrayField(TEXT("tags")))
	{
		const TSharedPtr<FJsonObject> TagObj = TagVal->AsObject();
		const FString TagNameStr = TagObj->GetStringField(TEXT("name"));
		const FName TagFName(*TagNameStr);
		const int32 ExpectedNodes = static_cast<int32>(TagObj->GetIntegerField(TEXT("nodes")));
		const bool bExpectedHidden = TagObj->GetBoolField(TEXT("hidden"));

		TestEqual(
			FString::Printf(TEXT("garden_studio AActor::Layers count for tag '%s'"), *TagNameStr),
			ActorLayerCounts.FindRef(TagFName),
			ExpectedNodes);

		const TArray<AActor*> SubsystemActors = LayersSub->GetActorsFromLayer(TagFName);
		int32 SpawnedOnSubsystemLayer = 0;
		for (AActor* LayerActor : SubsystemActors)
		{
			if (SpawnedSet.Contains(LayerActor))
			{
				++SpawnedOnSubsystemLayer;
			}
		}
		TestEqual(
			FString::Printf(TEXT("garden_studio ULayersSubsystem actor count for tag '%s'"), *TagNameStr),
			SpawnedOnSubsystemLayer,
			ExpectedNodes);

		if (ExpectedNodes == 0)
		{
			// SPEC section 9: "Tags with no actors on them do not appear in the Layers panel in 0.1."
			if (!PreExistingLayers.Contains(TagFName))
			{
				TestFalse(
					FString::Printf(TEXT("Empty tag '%s' (0 actors) is not created in ULayersSubsystem"), *TagNameStr),
					LayersSub->IsLayer(TagFName));
			}
		}
		else
		{
			TestTrue(
				FString::Printf(TEXT("Non-empty tag '%s' exists in ULayersSubsystem"), *TagNameStr),
				LayersSub->IsLayer(TagFName));
			if (ULayer* LayerObj = LayersSub->GetLayer(TagFName))
			{
				TestEqual(
					FString::Printf(TEXT("ULayer '%s' visibility matches !hidden"), *TagNameStr),
					LayerObj->IsVisible(),
					!bExpectedHidden);
			}
		}
	}

	// Toggling Layer "Roof" off hides RoofActor (as used by the Inside view's hidden_tags) and toggling it back on restores it:
	TestNotNull(TEXT("Found Roof actor on Layer 'Roof'"), RoofActor);
	if (RoofActor)
	{
		LayersSub->SetLayerVisibility(FName(TEXT("Roof")), false);
		TestTrue(TEXT("Setting Layer 'Roof' visibility false hides Roof actor"), RoofActor->IsHiddenEd());

		LayersSub->SetLayerVisibility(FName(TEXT("Roof")), true);
		TestFalse(TEXT("Setting Layer 'Roof' visibility true shows Roof actor again"), RoofActor->IsHiddenEd());
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPTagsAndHiddenModelTest,
	"OpenSKP.TagsAndHidden.HiddenTagsAndInstances",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPTagsAndHiddenModelTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindTagsTestRepoFile(TEXT("tests/models/hidden_tags.skp"));
	const FString JsonPath = FindTagsTestRepoFile(TEXT("tests/expected/hidden_tags.json"));
	TestFalse(TEXT("Located tests/models/hidden_tags.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/hidden_tags.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty())
	{
		return false;
	}

	TSharedPtr<FJsonObject> ExpectedRoot;
	if (!LoadTagsExpectedJson(*this, JsonPath, ExpectedRoot))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> CountsObj = ExpectedRoot->GetObjectField(TEXT("counts"));
	const int32 ExpectedNonRootNodes = static_cast<int32>(CountsObj->GetIntegerField(TEXT("nodes")));
	const int32 ExpectedNodesWithMesh = static_cast<int32>(CountsObj->GetIntegerField(TEXT("nodes_with_mesh")));
	const int32 ExpectedHiddenNodes = static_cast<int32>(CountsObj->GetIntegerField(TEXT("hidden_nodes")));

	// 1. Direct UOpenSKPTranslator::Translate check on hidden_tags.skp:
	{
		TStrongObjectPtr<UInterchangeSourceData> SourceData(UInterchangeManager::CreateSourceData(SkpPath));
		TStrongObjectPtr<UOpenSKPTranslator> Translator(NewObject<UOpenSKPTranslator>(GetTransientPackage()));
		TStrongObjectPtr<UInterchangeBaseNodeContainer> Container(NewObject<UInterchangeBaseNodeContainer>(GetTransientPackage()));
		Translator->SetResultsContainer(NewObject<UInterchangeResultsContainer>(GetTransientPackage()));
		Translator->SourceData = SourceData.Get();

		TestTrue(TEXT("UOpenSKPTranslator::Translate succeeded for hidden_tags.skp"), Translator->Translate(*Container));

		int32 NotVisibleSceneNodes = 0;
		int32 VisibleNonRootSceneNodes = 0;
		Container->IterateNodesOfType<UInterchangeSceneNode>(
			[&](const FString& NodeUid, UInterchangeSceneNode* SceneNode)
			{
				bool bIsCameraNode = false;
				FString PayloadKey;
				UInterchangeUserDefinedAttributesAPI::GetUserDefinedAttribute_Boolean(
					SceneNode,
					UOpenSKPTranslator::IsCameraNodeAttributeKey,
					bIsCameraNode,
					PayloadKey);
				bool bIsRoot = false;
				SceneNode->GetCustomIsSceneRoot(bIsRoot);
				bool bActorVis = true;
				TestTrue(TEXT("hidden_tags SceneNode sets CustomActorVisibility"), SceneNode->GetCustomActorVisibility(bActorVis));
				if (bIsRoot || bIsCameraNode)
				{
					TestTrue(TEXT("hidden_tags Root or camera SceneNode is visible"), bActorVis);
				}
				else if (bActorVis)
				{
					++VisibleNonRootSceneNodes;
				}
				else
				{
					++NotVisibleSceneNodes;
				}
			});
		TestEqual(TEXT("hidden_tags translated 4 visible non-root scene nodes"), VisibleNonRootSceneNodes, 4);
		TestEqual(TEXT("hidden_tags translated 6 not-visible non-root scene nodes"), NotVisibleSceneNodes, 6);
		Translator->ReleaseSource();
	}

	// 2. Full UInterchangeManager::ImportScene verification of actors, layers, hidden counts, and re-showing in Unreal:
	TestNotNull(TEXT("GEditor is valid"), GEditor);
	if (!GEditor)
	{
		return false;
	}
	// Load a non-World-Partition classic map so AActor::SupportsLayers() is true and ULayersSubsystem updates IsHiddenEd().
	UWorld* EditorWorld = UEditorLoadingAndSavingUtils::LoadMap(TEXT("/Engine/Maps/Templates/Template_Default"));
	if (!EditorWorld)
	{
		EditorWorld = GEditor->GetEditorWorldContext().World();
	}
	ULayersSubsystem* LayersSub = GEditor->GetEditorSubsystem<ULayersSubsystem>();
	TestNotNull(TEXT("EditorWorld is valid"), EditorWorld);
	TestNotNull(TEXT("ULayersSubsystem is valid"), LayersSub);
	if (!EditorWorld || !LayersSub)
	{
		return false;
	}

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/TagsHiddenModel");
	const TSet<AActor*> PreExistingActors = SnapshotActorsInWorld(EditorWorld);
	TArray<FName> PreExistingLayerList;
	LayersSub->AddAllLayerNamesTo(PreExistingLayerList);
	const TSet<FName> PreExistingLayers(PreExistingLayerList);

	TArray<AActor*> SpawnedActors;
	ON_SCOPE_EXIT
	{
		CleanupSpawnedSceneAndLayers(EditorWorld, LayersSub, SpawnedActors, PreExistingLayers, BaseContentPath);
	};

	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	Params.ImportLevel = EditorWorld->PersistentLevel;

	const double StartSec = FPlatformTime::Seconds();
	const bool bImported = UInterchangeManager::GetInterchangeManager().ImportScene(
		BaseContentPath,
		ScopedSource.GetSourceData(),
		Params);
	const double ElapsedSec = FPlatformTime::Seconds() - StartSec;
	AddInfo(FString::Printf(TEXT("hidden_tags.skp ImportScene completed in %.3f s"), ElapsedSec));
	TestTrue(TEXT("hidden_tags.skp ImportScene succeeded"), bImported);

	// SPEC section 9: "Nothing is thrown away because it is hidden."
	// hidden_tags.skp has 1 root + 10 model nodes + 1 Scenes container + 2 cameras = 14 actors.
	SpawnedActors = CollectSpawnedActorsInWorld(EditorWorld, PreExistingActors);
	const TSet<AActor*> SpawnedSet(SpawnedActors);
	TestEqual(TEXT("All 14 actors (1 root + 10 nodes + Scenes + 2 cameras) are imported"), SpawnedActors.Num(), ExpectedNonRootNodes + 1 + 3);

	TMap<FString, AActor*> ActorsByLabel;
	TMap<FName, int32> ActorLayerCounts;
	int32 StaticMeshActorCount = 0;
	int32 InstanceHiddenAttrCount = 0;
	int32 NotVisibleEditorCount = 0;
	int32 NotVisibleGameCount = 0;
	int32 VisibleNonRootCount = 0;

	for (AActor* Actor : SpawnedActors)
	{
		ActorsByLabel.Add(Actor->GetActorLabel(), Actor);
		if (Actor->IsA<AStaticMeshActor>())
		{
			++StaticMeshActorCount;
		}

		const bool bIsRoot = (Actor->GetAttachParentActor() == nullptr || !SpawnedSet.Contains(Actor->GetAttachParentActor()));
		const bool bIsScenesOrCamera =
			(Actor->GetActorLabel() == TEXT("Scenes") && !Actor->IsA<AStaticMeshActor>())
			|| (Actor->GetAttachParentActor() != nullptr && Actor->GetAttachParentActor()->GetActorLabel() == TEXT("Scenes"));
		if (bIsRoot || bIsScenesOrCamera)
		{
			TestEqual(TEXT("hidden_tags root or camera actor has 0 Layers"), Actor->Layers.Num(), 0);
			TestFalse(TEXT("hidden_tags root or camera actor visible in editor"), Actor->IsHiddenEd());
			TestFalse(TEXT("hidden_tags root or camera actor visible in game"), Actor->IsHidden());
			continue;
		}

		TestEqual(
			FString::Printf(TEXT("hidden_tags actor '%s' has 1 Layer"), *Actor->GetActorLabel()),
			Actor->Layers.Num(),
			1);
		for (const FName& LayerName : Actor->Layers)
		{
			ActorLayerCounts.FindOrAdd(LayerName) += 1;
		}

		FString HiddenAttr;
		if (ReadActorUserDataAttr(Actor, UOpenSKPTranslator::SketchUpHiddenAttributeKey, HiddenAttr) &&
			HiddenAttr.Equals(TEXT("true"), ESearchCase::IgnoreCase))
		{
			++InstanceHiddenAttrCount;
		}

		if (Actor->IsHiddenEd())
		{
			++NotVisibleEditorCount;
		}
		else
		{
			++VisibleNonRootCount;
		}
		if (Actor->IsHidden())
		{
			++NotVisibleGameCount;
		}
	}

	TestEqual(TEXT("hidden_tags StaticMeshActor count == counts.nodes_with_mesh (8)"), StaticMeshActorCount, ExpectedNodesWithMesh);
	TestEqual(TEXT("hidden_tags instance-hidden count == counts.hidden_nodes (2)"), InstanceHiddenAttrCount, ExpectedHiddenNodes);
	TestEqual(TEXT("hidden_tags visible non-root actor count == 4"), VisibleNonRootCount, 4);
	TestEqual(TEXT("hidden_tags not-visible in editor count == 6"), NotVisibleEditorCount, 6);
	TestEqual(TEXT("hidden_tags not-visible in game count == 6"), NotVisibleGameCount, 6);

	// Verify actors per tag and layer switched-off state match tests/expected/hidden_tags.json:
	for (const TSharedPtr<FJsonValue>& TagVal : ExpectedRoot->GetArrayField(TEXT("tags")))
	{
		const TSharedPtr<FJsonObject> TagObj = TagVal->AsObject();
		const FString TagNameStr = TagObj->GetStringField(TEXT("name"));
		const FName TagFName(*TagNameStr);
		const int32 ExpectedNodes = static_cast<int32>(TagObj->GetIntegerField(TEXT("nodes")));
		const bool bExpectedTagHidden = TagObj->GetBoolField(TEXT("hidden"));

		TestEqual(
			FString::Printf(TEXT("hidden_tags AActor::Layers count for tag '%s'"), *TagNameStr),
			ActorLayerCounts.FindRef(TagFName),
			ExpectedNodes);

		const TArray<AActor*> SubsystemActors = LayersSub->GetActorsFromLayer(TagFName);
		int32 SpawnedOnSubsystemLayer = 0;
		for (AActor* LayerActor : SubsystemActors)
		{
			if (SpawnedSet.Contains(LayerActor))
			{
				++SpawnedOnSubsystemLayer;
			}
		}
		TestEqual(
			FString::Printf(TEXT("hidden_tags ULayersSubsystem actor count for tag '%s'"), *TagNameStr),
			SpawnedOnSubsystemLayer,
			ExpectedNodes);

		TestTrue(
			FString::Printf(TEXT("hidden_tags Layer '%s' exists in ULayersSubsystem"), *TagNameStr),
			LayersSub->IsLayer(TagFName));
		if (ULayer* LayerObj = LayersSub->GetLayer(TagFName))
		{
			TestEqual(
				FString::Printf(TEXT("hidden_tags ULayer '%s' IsVisible() == !hidden"), *TagNameStr),
				LayerObj->IsVisible(),
				!bExpectedTagHidden);
		}
	}

	// Verify exact per-actor layer assignment & visibility across all 10 non-root nodes:
	auto CheckSpawnedNode = [&](const TCHAR* Label, const TCHAR* ExpectedLayer, bool bExpectedVisible)
	{
		AActor* Actor = ActorsByLabel.FindRef(Label);
		TestNotNull(FString::Printf(TEXT("Found spawned actor '%s'"), Label), Actor);
		if (!Actor)
		{
			return;
		}
		TestTrue(
			FString::Printf(TEXT("'%s' assigned to Layer '%s'"), Label, ExpectedLayer),
			Actor->Layers.Contains(FName(ExpectedLayer)));
		TestEqual(
			FString::Printf(TEXT("'%s' IsHiddenEd() == %s"), Label, bExpectedVisible ? TEXT("false") : TEXT("true")),
			Actor->IsHiddenEd(),
			!bExpectedVisible);
		TestEqual(
			FString::Printf(TEXT("'%s' IsHidden() == %s"), Label, bExpectedVisible ? TEXT("false") : TEXT("true")),
			Actor->IsHidden(),
			!bExpectedVisible);
	};

	CheckSpawnedNode(TEXT("Visible crate"), TEXT("Furniture"), /*bExpectedVisible=*/true);
	CheckSpawnedNode(TEXT("Hidden crate"), TEXT("Furniture"), /*bExpectedVisible=*/false);
	CheckSpawnedNode(TEXT("Crate on a switched-off tag"), TEXT("Switched off"), /*bExpectedVisible=*/false);
	CheckSpawnedNode(TEXT("Plant one"), TEXT("Plants"), /*bExpectedVisible=*/true);
	CheckSpawnedNode(TEXT("Plant two"), TEXT("Plants"), /*bExpectedVisible=*/true);
	CheckSpawnedNode(TEXT("Group on a switched-off tag"), TEXT("Switched off"), /*bExpectedVisible=*/false);
	CheckSpawnedNode(TEXT("Crate inside"), TEXT("Furniture"), /*bExpectedVisible=*/false);
	CheckSpawnedNode(TEXT("Hidden group"), TEXT("Layer0"), /*bExpectedVisible=*/false);
	CheckSpawnedNode(TEXT("Crate inside a hidden group"), TEXT("Layer0"), /*bExpectedVisible=*/false);
	CheckSpawnedNode(TEXT("Wall with a hidden top"), TEXT("Layer0"), /*bExpectedVisible=*/true);

	// Verify hidden face omitted on "Wall with a hidden top" (20 triangles = 5 faces * 4 front+back triangles):
	if (AStaticMeshActor* WallActor = Cast<AStaticMeshActor>(ActorsByLabel.FindRef(TEXT("Wall with a hidden top"))))
	{
		UStaticMesh* WallMesh = WallActor->GetStaticMeshComponent()
			? WallActor->GetStaticMeshComponent()->GetStaticMesh()
			: nullptr;
		TestNotNull(TEXT("Wall with a hidden top has StaticMesh"), WallMesh);
		if (WallMesh && WallMesh->GetMeshDescription(0))
		{
			TestEqual(
				TEXT("Wall with a hidden top omits hidden top face (20 triangles)"),
				WallMesh->GetMeshDescription(0)->Triangles().Num(),
				20);
		}
	}

	// Verify SPEC section 9: "The user can show it again in Unreal."
	// 1) Switching Layer "Switched off" ON in ULayersSubsystem shows actors hidden solely by that tag:
	LayersSub->SetLayerVisibility(FName(TEXT("Switched off")), true);
	if (AActor* CrateOnSwitchedOff = ActorsByLabel.FindRef(TEXT("Crate on a switched-off tag")))
	{
		TestFalse(
			TEXT("Switching Layer 'Switched off' ON makes 'Crate on a switched-off tag' visible in editor"),
			CrateOnSwitchedOff->IsHiddenEd());
	}
	if (AActor* GroupOnSwitchedOff = ActorsByLabel.FindRef(TEXT("Group on a switched-off tag")))
	{
		TestFalse(
			TEXT("Switching Layer 'Switched off' ON makes 'Group on a switched-off tag' visible in editor"),
			GroupOnSwitchedOff->IsHiddenEd());
	}
	// While 'Hidden crate' (hidden instance on 'Furniture') uses persistent bHiddenEd + session hidden flag:
	if (AActor* HiddenCrate = ActorsByLabel.FindRef(TEXT("Hidden crate")))
	{
		TestTrue(TEXT("'Hidden crate' remains hidden when 'Switched off' is toggled"), HiddenCrate->IsHiddenEd());
		TestTrue(TEXT("'Hidden crate' uses persistent bHiddenEd"), HiddenCrate->IsHiddenEdAtStartup());
		HiddenCrate->bHiddenEd = false;
		HiddenCrate->SetIsTemporarilyHiddenInEditor(false);
		TestFalse(TEXT("Unhiding 'Hidden crate' and clearing bHiddenEd makes it visible in editor"), HiddenCrate->IsHiddenEd());
		HiddenCrate->SetActorHiddenInGame(false);
		TestFalse(TEXT("Clearing Actor Hidden In Game on 'Hidden crate' makes it visible in game"), HiddenCrate->IsHidden());
	}

	// 2) Switching Layer "Plants" OFF hides 'Plant one' and 'Plant two' (matching the 'No plants' view):
	LayersSub->SetLayerVisibility(FName(TEXT("Plants")), false);
	if (AActor* PlantOne = ActorsByLabel.FindRef(TEXT("Plant one")))
	{
		TestTrue(TEXT("Switching Layer 'Plants' OFF hides 'Plant one'"), PlantOne->IsHiddenEd());
	}
	if (AActor* PlantTwo = ActorsByLabel.FindRef(TEXT("Plant two")))
	{
		TestTrue(TEXT("Switching Layer 'Plants' OFF hides 'Plant two'"), PlantTwo->IsHiddenEd());
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPTagsSaveUnloadReloadPersistenceTest,
	"OpenSKP.TagsAndHidden.SaveUnloadAndReloadPersistence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPTagsSaveUnloadReloadPersistenceTest::RunTest(const FString& Parameters)
{
	const FString SkpPath = FindTagsTestRepoFile(TEXT("tests/models/hidden_tags.skp"));
	const FString JsonPath = FindTagsTestRepoFile(TEXT("tests/expected/hidden_tags.json"));
	TestFalse(TEXT("Located tests/models/hidden_tags.skp"), SkpPath.IsEmpty());
	TestFalse(TEXT("Located tests/expected/hidden_tags.json"), JsonPath.IsEmpty());
	if (SkpPath.IsEmpty() || JsonPath.IsEmpty() || !GEditor)
	{
		return false;
	}

	TSharedPtr<FJsonObject> ExpectedRoot;
	if (!LoadTagsExpectedJson(*this, JsonPath, ExpectedRoot))
	{
		return false;
	}
	const int32 ExpectedNonRootNodes =
		static_cast<int32>(ExpectedRoot->GetObjectField(TEXT("counts"))->GetIntegerField(TEXT("nodes")));

	const FString BaseContentPath = TEXT("/Game/OpenSKPTests/TagsPersistAssets");
	const FString SavedMapAssetPath = TEXT("/Game/OpenSKPTests/TagsPersistSavedMap");
	const FString SavedMapDiskFilename =
		FPackageName::LongPackageNameToFilename(SavedMapAssetPath, FPackageName::GetMapPackageExtension());

	ON_SCOPE_EXIT
	{
		UEditorLoadingAndSavingUtils::NewBlankMap(/*bSaveExistingMap=*/false);
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		IFileManager::Get().Delete(*SavedMapDiskFilename, /*RequireExists=*/false, /*EvenReadOnly=*/true);
		ClearTagsDirtyPackages(BaseContentPath);
	};

	// 1. Create a brand-new level from Template_Default (classic non-World-Partition map supporting ULayer):
	UWorld* ImportWorld = UEditorLoadingAndSavingUtils::NewMapFromTemplate(
		TEXT("/Engine/Maps/Templates/Template_Default"),
		/*bSaveExistingMap=*/false);
	TestNotNull(TEXT("Created new level from Template_Default"), ImportWorld);
	if (!ImportWorld)
	{
		return false;
	}

	const TSet<AActor*> PreImportActors = SnapshotActorsInWorld(ImportWorld);

	UE::Interchange::FScopedSourceData ScopedSource(SkpPath);
	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	Params.ImportLevel = ImportWorld->PersistentLevel;

	const bool bImported = UInterchangeManager::GetInterchangeManager().ImportScene(
		BaseContentPath,
		ScopedSource.GetSourceData(),
		Params);
	TestTrue(TEXT("hidden_tags.skp ImportScene into new level succeeded"), bImported);

	const TArray<AActor*> InitialSpawned = CollectSpawnedActorsInWorld(ImportWorld, PreImportActors);
	TestEqual(TEXT("Pre-save spawned actor count == 14 (1 root + 10 nodes + Scenes + 2 cameras)"), InitialSpawned.Num(), ExpectedNonRootNodes + 1 + 3);

	// Create a user-made actor and a user-made Layer ("UserCustomLayer"), then switch that user Layer off
	// before saving. OpenSKP must persist only layers created by the SketchUp import, so the user's own
	// hidden layer comes back visible on reopen just as plain Unreal brings user layers back.
	const FName UserLayerName(TEXT("UserCustomLayer"));
	const FString UserActorLabel(TEXT("User floor marker"));
	ULayersSubsystem* PreSaveLayersSub = GEditor->GetEditorSubsystem<ULayersSubsystem>();
	TestNotNull(TEXT("Pre-save ULayersSubsystem valid"), PreSaveLayersSub);
	if (!PreSaveLayersSub)
	{
		return false;
	}

	FActorSpawnParameters UserSpawnParams;
	UserSpawnParams.OverrideLevel = ImportWorld->PersistentLevel;
	AStaticMeshActor* UserActor = ImportWorld->SpawnActor<AStaticMeshActor>(UserSpawnParams);
	TestNotNull(TEXT("Spawned user-made actor before SaveMap"), UserActor);
	if (!UserActor)
	{
		return false;
	}
	UserActor->SetActorLabel(UserActorLabel, /*bMarkDirty=*/false);
	TestTrue(
		TEXT("Added user actor to user-made Layer 'UserCustomLayer'"),
		PreSaveLayersSub->AddActorToLayer(UserActor, UserLayerName));
	PreSaveLayersSub->SetLayerVisibility(UserLayerName, false);
	if (ULayer* UserLayerPreSave = PreSaveLayersSub->GetLayer(UserLayerName))
	{
		TestFalse(TEXT("User-made Layer 'UserCustomLayer' is switched off before SaveMap"), UserLayerPreSave->IsVisible());
	}
	TestTrue(TEXT("User actor is hidden by switched-off user Layer before SaveMap"), UserActor->IsHiddenEd());

	// 2. Save the level to disk:
	const bool bSaved = UEditorLoadingAndSavingUtils::SaveMap(ImportWorld, SavedMapAssetPath);
	TestTrue(TEXT("SaveMap succeeded for imported level"), bSaved);
	TestTrue(TEXT("Saved .umap file exists on disk"), FPaths::FileExists(SavedMapDiskFilename));
	if (!bSaved)
	{
		return false;
	}

	if (const UInterchangeAssetUserData* SavedLevelUserData =
		ImportWorld->PersistentLevel->GetAssetUserData<UInterchangeAssetUserData>())
	{
		const FString ImportedSwitchedOffKey =
			FString(FOpenSKPImporterModule::ImportedLayerKeyPrefix) + TEXT("Switched off");
		const FString HiddenSwitchedOffKey =
			FString(FOpenSKPImporterModule::HiddenLayerKeyPrefix) + TEXT("Switched off");
		const FString ImportedUserKey =
			FString(FOpenSKPImporterModule::ImportedLayerKeyPrefix) + UserLayerName.ToString();
		const FString HiddenUserKey =
			FString(FOpenSKPImporterModule::HiddenLayerKeyPrefix) + UserLayerName.ToString();

		TestTrue(
			TEXT("ULevel metadata records imported layer 'Switched off'"),
			SavedLevelUserData->MetaData.Contains(ImportedSwitchedOffKey));
		TestTrue(
			TEXT("ULevel metadata records hidden state for imported layer 'Switched off'"),
			SavedLevelUserData->MetaData.Contains(HiddenSwitchedOffKey));
		TestFalse(
			TEXT("ULevel metadata does NOT mark user-made layer 'UserCustomLayer' as imported"),
			SavedLevelUserData->MetaData.Contains(ImportedUserKey));
		TestFalse(
			TEXT("OnPreSaveWorld does NOT record hidden state for user-made layer 'UserCustomLayer'"),
			SavedLevelUserData->MetaData.Contains(HiddenUserKey));
	}

	// 3. Unload the saved level completely by loading a blank map and running GC:
	UWorld* BlankWorld = UEditorLoadingAndSavingUtils::NewBlankMap(/*bSaveExistingMap=*/false);
	TestNotNull(TEXT("Loaded blank map to unload saved level"), BlankWorld);
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);

	bool bFoundAnyOldSketchUpActor = false;
	if (BlankWorld)
	{
		for (TActorIterator<AActor> It(BlankWorld); It; ++It)
		{
			if (AActor* Actor = *It)
			{
				if (Actor->GetActorLabel() == TEXT("hidden_tags") || Actor->GetActorLabel() == TEXT("Visible crate"))
				{
					bFoundAnyOldSketchUpActor = true;
				}
			}
		}
	}
	TestFalse(TEXT("Saved level actors are unloaded while blank map is active"), bFoundAnyOldSketchUpActor);

	// 4. Load the saved level back from disk:
	UWorld* ReloadedWorld = UEditorLoadingAndSavingUtils::LoadMap(SavedMapAssetPath);
	TestNotNull(TEXT("Reloaded saved level from disk"), ReloadedWorld);
	ULayersSubsystem* LayersSub = GEditor->GetEditorSubsystem<ULayersSubsystem>();
	TestNotNull(TEXT("ULayersSubsystem valid after reload"), LayersSub);
	if (!ReloadedWorld || !LayersSub)
	{
		return false;
	}

	// Collect the reloaded SketchUp actor hierarchy rooted at 'hidden_tags':
	AActor* ReloadedRoot = nullptr;
	for (TActorIterator<AActor> It(ReloadedWorld); It; ++It)
	{
		if (AActor* Actor = *It)
		{
			if (Actor->GetActorLabel() == TEXT("hidden_tags") && Actor->GetAttachParentActor() == nullptr)
			{
				ReloadedRoot = Actor;
				break;
			}
		}
	}
	TestNotNull(TEXT("Found reloaded root actor 'hidden_tags'"), ReloadedRoot);
	if (!ReloadedRoot)
	{
		return false;
	}

	TArray<AActor*> ReloadedSubtree;
	for (TActorIterator<AActor> It(ReloadedWorld); It; ++It)
	{
		AActor* Actor = *It;
		if (!IsValid(Actor))
		{
			continue;
		}
		if (Actor == ReloadedRoot || Actor->IsAttachedTo(ReloadedRoot))
		{
			ReloadedSubtree.Add(Actor);
		}
	}
	TestEqual(TEXT("Reloaded level preserves all 14 SketchUp actors (1 root + 10 nodes + Scenes + 2 cameras)"), ReloadedSubtree.Num(), ExpectedNonRootNodes + 1 + 3);

	TMap<FString, AActor*> ReloadedByLabel;
	int32 ReloadedNotVisibleEditorCount = 0;
	int32 ReloadedVisibleEditorCount = 0;
	int32 ReloadedHiddenInGameCount = 0;
	int32 ReloadedVisibleInGameCount = 0;

	for (AActor* Actor : ReloadedSubtree)
	{
		ReloadedByLabel.Add(Actor->GetActorLabel(), Actor);
		const bool bIsScenesOrCamera =
			(Actor->GetActorLabel() == TEXT("Scenes") && !Actor->IsA<AStaticMeshActor>())
			|| (Actor->GetAttachParentActor() != nullptr && Actor->GetAttachParentActor()->GetActorLabel() == TEXT("Scenes"));
		if (Actor == ReloadedRoot || bIsScenesOrCamera)
		{
			TestFalse(TEXT("Reloaded root or camera actor is visible in editor"), Actor->IsHiddenEd());
			TestFalse(TEXT("Reloaded root or camera actor is visible in game"), Actor->IsHidden());
			continue;
		}

		if (Actor->IsHiddenEd())
		{
			++ReloadedNotVisibleEditorCount;
		}
		else
		{
			++ReloadedVisibleEditorCount;
		}

		if (Actor->IsHidden())
		{
			++ReloadedHiddenInGameCount;
		}
		else
		{
			++ReloadedVisibleInGameCount;
		}
	}

	TestEqual(TEXT("Reloaded level preserves not_visible_nodes == 6 in editor"), ReloadedNotVisibleEditorCount, 6);
	TestEqual(TEXT("Reloaded level preserves 4 visible non-root actors in editor"), ReloadedVisibleEditorCount, 4);
	TestEqual(TEXT("Reloaded level preserves 6 hidden-in-game non-root actors"), ReloadedHiddenInGameCount, 6);
	TestEqual(TEXT("Reloaded level preserves 4 visible-in-game non-root actors"), ReloadedVisibleInGameCount, 4);

	// Verify ULayer visibility survived Save -> Unload -> Reload:
	for (const TSharedPtr<FJsonValue>& TagVal : ExpectedRoot->GetArrayField(TEXT("tags")))
	{
		const TSharedPtr<FJsonObject> TagObj = TagVal->AsObject();
		const FString TagNameStr = TagObj->GetStringField(TEXT("name"));
		const FName TagFName(*TagNameStr);
		const bool bExpectedTagHidden = TagObj->GetBoolField(TEXT("hidden"));

		TestTrue(
			FString::Printf(TEXT("Reloaded ULayersSubsystem contains Layer '%s'"), *TagNameStr),
			LayersSub->IsLayer(TagFName));
		if (ULayer* LayerObj = LayersSub->GetLayer(TagFName))
		{
			TestEqual(
				FString::Printf(TEXT("Reloaded ULayer '%s' IsVisible() == !hidden"), *TagNameStr),
				LayerObj->IsVisible(),
				!bExpectedTagHidden);
		}
	}

	// Verify user-made Layer ("UserCustomLayer"), which was switched off before saving, comes back visible
	// on reopen just as plain Unreal normally brings user-created layers back:
	TestTrue(
		TEXT("Reloaded ULayersSubsystem contains user-made Layer 'UserCustomLayer'"),
		LayersSub->IsLayer(UserLayerName));
	if (ULayer* ReloadedUserLayer = LayersSub->GetLayer(UserLayerName))
	{
		TestTrue(
			TEXT("Reloaded user-made Layer 'UserCustomLayer' comes back visible (not persisted hidden by OpenSKP)"),
			ReloadedUserLayer->IsVisible());
	}
	AActor* ReloadedUserActor = nullptr;
	for (TActorIterator<AActor> It(ReloadedWorld); It; ++It)
	{
		if (AActor* Candidate = *It)
		{
			if (Candidate->GetActorLabel() == UserActorLabel)
			{
				ReloadedUserActor = Candidate;
				break;
			}
		}
	}
	TestNotNull(TEXT("Found reloaded user-made actor 'User floor marker'"), ReloadedUserActor);
	if (ReloadedUserActor)
	{
		TestFalse(
			TEXT("Reloaded user-made actor on 'UserCustomLayer' comes back visible in editor"),
			ReloadedUserActor->IsHiddenEd());
	}

	// Verify exact per-actor editor & game visibility flags after reload:
	auto CheckReloadedActor = [&](const TCHAR* Label, const TCHAR* ExpectedLayer, bool bExpectedVisible, bool bExpectedHiddenEdStartup)
	{
		AActor* Actor = ReloadedByLabel.FindRef(Label);
		TestNotNull(FString::Printf(TEXT("Reloaded actor '%s' exists"), Label), Actor);
		if (!Actor)
		{
			return;
		}
		TestTrue(
			FString::Printf(TEXT("Reloaded '%s' keeps Layer '%s'"), Label, ExpectedLayer),
			Actor->Layers.Contains(FName(ExpectedLayer)));
		TestEqual(
			FString::Printf(TEXT("Reloaded '%s' IsHiddenEd() == %s"), Label, bExpectedVisible ? TEXT("false") : TEXT("true")),
			Actor->IsHiddenEd(),
			!bExpectedVisible);
		TestEqual(
			FString::Printf(TEXT("Reloaded '%s' bHiddenEd == %s"), Label, bExpectedHiddenEdStartup ? TEXT("true") : TEXT("false")),
			Actor->IsHiddenEdAtStartup(),
			bExpectedHiddenEdStartup);
		TestEqual(
			FString::Printf(TEXT("Reloaded '%s' IsHidden() (game) == %s"), Label, bExpectedVisible ? TEXT("false") : TEXT("true")),
			Actor->IsHidden(),
			!bExpectedVisible);
	};

	CheckReloadedActor(TEXT("Visible crate"), TEXT("Furniture"), /*bExpectedVisible=*/true, /*bExpectedHiddenEdStartup=*/false);
	CheckReloadedActor(TEXT("Hidden crate"), TEXT("Furniture"), /*bExpectedVisible=*/false, /*bExpectedHiddenEdStartup=*/true);
	CheckReloadedActor(TEXT("Crate on a switched-off tag"), TEXT("Switched off"), /*bExpectedVisible=*/false, /*bExpectedHiddenEdStartup=*/false);
	CheckReloadedActor(TEXT("Plant one"), TEXT("Plants"), /*bExpectedVisible=*/true, /*bExpectedHiddenEdStartup=*/false);
	CheckReloadedActor(TEXT("Plant two"), TEXT("Plants"), /*bExpectedVisible=*/true, /*bExpectedHiddenEdStartup=*/false);
	CheckReloadedActor(TEXT("Group on a switched-off tag"), TEXT("Switched off"), /*bExpectedVisible=*/false, /*bExpectedHiddenEdStartup=*/false);
	CheckReloadedActor(TEXT("Crate inside"), TEXT("Furniture"), /*bExpectedVisible=*/false, /*bExpectedHiddenEdStartup=*/true);
	CheckReloadedActor(TEXT("Hidden group"), TEXT("Layer0"), /*bExpectedVisible=*/false, /*bExpectedHiddenEdStartup=*/true);
	CheckReloadedActor(TEXT("Crate inside a hidden group"), TEXT("Layer0"), /*bExpectedVisible=*/false, /*bExpectedHiddenEdStartup=*/true);
	CheckReloadedActor(TEXT("Wall with a hidden top"), TEXT("Layer0"), /*bExpectedVisible=*/true, /*bExpectedHiddenEdStartup=*/false);

	// Verify showing each kind of hidden thing again on the reloaded level (SPEC section 9 table):
	// 1) Actor on a switched-off tag: switch Layer on for editor; clear Actor Hidden In Game for game.
	LayersSub->SetLayerVisibility(FName(TEXT("Switched off")), true);
	if (AActor* CrateSwitchedOff = ReloadedByLabel.FindRef(TEXT("Crate on a switched-off tag")))
	{
		TestFalse(TEXT("Reloaded 'Crate on a switched-off tag' shown in editor via Layer"), CrateSwitchedOff->IsHiddenEd());
		TestTrue(TEXT("Reloaded 'Crate on a switched-off tag' stays hidden in game until bHidden cleared"), CrateSwitchedOff->IsHidden());
		CrateSwitchedOff->SetActorHiddenInGame(false);
		TestFalse(TEXT("Reloaded 'Crate on a switched-off tag' shown in game after SetActorHiddenInGame(false)"), CrateSwitchedOff->IsHidden());
	}

	// 2) Hidden instance: Outliner eye icon (SetIsTemporarilyHiddenInEditor(false)) + clear bHiddenEd for editor; clear Actor Hidden In Game for game.
	if (AActor* HiddenCrate = ReloadedByLabel.FindRef(TEXT("Hidden crate")))
	{
		HiddenCrate->bHiddenEd = false;
		HiddenCrate->SetIsTemporarilyHiddenInEditor(false);
		TestFalse(TEXT("Reloaded 'Hidden crate' shown in editor after unhiding and clearing bHiddenEd"), HiddenCrate->IsHiddenEd());
		HiddenCrate->SetActorHiddenInGame(false);
		TestFalse(TEXT("Reloaded 'Hidden crate' shown in game after SetActorHiddenInGame(false)"), HiddenCrate->IsHidden());
	}

	// 3) Child of a hidden (or switched-off) group: Outliner eye icon + clear bHiddenEd for editor; clear Actor Hidden In Game for game.
	for (const TCHAR* ChildLabel : { TEXT("Crate inside a hidden group"), TEXT("Crate inside") })
	{
		if (AActor* ChildActor = ReloadedByLabel.FindRef(ChildLabel))
		{
			ChildActor->bHiddenEd = false;
			ChildActor->SetIsTemporarilyHiddenInEditor(false);
			TestFalse(FString::Printf(TEXT("Reloaded '%s' shown in editor after unhiding and clearing bHiddenEd"), ChildLabel), ChildActor->IsHiddenEd());
			ChildActor->SetActorHiddenInGame(false);
			TestFalse(FString::Printf(TEXT("Reloaded '%s' shown in game after SetActorHiddenInGame(false)"), ChildLabel), ChildActor->IsHidden());
		}
	}

	// 5. Save the modified level (where 'Switched off', 'Hidden crate', and both child crates were unhidden),
	// unload, and reload a second time to verify the user's unhide changes also persist:
	TestTrue(TEXT("Second SaveMap succeeded after unhiding"), UEditorLoadingAndSavingUtils::SaveMap(ReloadedWorld, SavedMapAssetPath));
	UEditorLoadingAndSavingUtils::NewBlankMap(/*bSaveExistingMap=*/false);
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);

	UWorld* SecondReloadWorld = UEditorLoadingAndSavingUtils::LoadMap(SavedMapAssetPath);
	TestNotNull(TEXT("Second reload of saved level succeeded"), SecondReloadWorld);
	if (SecondReloadWorld)
	{
		if (ULayer* SwitchedOffLayer = LayersSub->GetLayer(FName(TEXT("Switched off"))))
		{
			TestTrue(TEXT("Layer 'Switched off' stays visible after user turned it ON and re-saved"), SwitchedOffLayer->IsVisible());
		}
		for (TActorIterator<AActor> It(SecondReloadWorld); It; ++It)
		{
			AActor* Actor = *It;
			if (!IsValid(Actor))
			{
				continue;
			}
			const FString Label = Actor->GetActorLabel();
			if (Label == TEXT("Crate on a switched-off tag") ||
				Label == TEXT("Hidden crate") ||
				Label == TEXT("Crate inside") ||
				Label == TEXT("Crate inside a hidden group"))
			{
				TestFalse(
					FString::Printf(TEXT("Second reload keeps unhidden '%s' visible in editor"), *Label),
					Actor->IsHiddenEd());
			}
		}
	}

	return true;
}
