// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include "OpenSKPImporterModule.h"

#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "InterchangeAssetUserData.h"
#include "InterchangeGenericScenesPipeline.h"
#include "InterchangeManager.h"
#include "InterchangeProjectSettings.h"
#include "Layers/Layer.h"
#include "Layers/LayersSubsystem.h"
#include "Modules/ModuleManager.h"
#include "OpenSKPPipeline.h"
#include "OpenSKPTranslator.h"
#include "Templates/UnrealTemplate.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	constexpr const TCHAR* kOpenSKPPipelinePackagePath = TEXT("/OpenSKP/Pipelines/DefaultOpenSKPPipeline");
	constexpr const TCHAR* kOpenSKPPipelineObjectName = TEXT("DefaultOpenSKPPipeline");
	constexpr const TCHAR* kOpenSKPLevelPipelinePackagePath = TEXT("/OpenSKP/Pipelines/DefaultOpenSKPLevelPipeline");
	constexpr const TCHAR* kOpenSKPLevelPipelineObjectName = TEXT("DefaultOpenSKPLevelPipeline");

	void SetTranslatorPipelinesInSettings(
		FInterchangeImportSettings& ImportSettings,
		const TSoftClassPtr<UInterchangeTranslatorBase>& TranslatorClass,
		const TArray<FSoftObjectPath>& Pipelines)
	{
		FInterchangePipelineStack* Stack = ImportSettings.PipelineStacks.Find(ImportSettings.DefaultPipelineStack);
		if (!Stack && ImportSettings.PipelineStacks.Num() > 0)
		{
			for (TPair<FName, FInterchangePipelineStack>& Pair : ImportSettings.PipelineStacks)
			{
				Stack = &Pair.Value;
				break;
			}
		}
		if (!Stack)
		{
			return;
		}

		for (FInterchangeTranslatorPipelines& Entry : Stack->PerTranslatorPipelines)
		{
			if (Entry.Translator == TranslatorClass)
			{
				Entry.Pipelines = Pipelines;
				return;
			}
		}

		FInterchangeTranslatorPipelines NewEntry;
		NewEntry.Translator = TranslatorClass;
		NewEntry.Pipelines = Pipelines;
		Stack->PerTranslatorPipelines.Add(MoveTemp(NewEntry));
	}

	void RemoveTranslatorPipelinesFromSettings(
		FInterchangeImportSettings& ImportSettings,
		const TSoftClassPtr<UInterchangeTranslatorBase>& TranslatorClass)
	{
		for (TPair<FName, FInterchangePipelineStack>& Pair : ImportSettings.PipelineStacks)
		{
			Pair.Value.PerTranslatorPipelines.RemoveAll(
				[&TranslatorClass](const FInterchangeTranslatorPipelines& Entry)
				{
					return Entry.Translator == TranslatorClass;
				});
		}
	}
}

FSoftObjectPath FOpenSKPImporterModule::GetDefaultPipelinePath()
{
	return FSoftObjectPath(
		FString::Printf(TEXT("%s.%s"), kOpenSKPPipelinePackagePath, kOpenSKPPipelineObjectName));
}

FSoftObjectPath FOpenSKPImporterModule::GetDefaultLevelPipelinePath()
{
	return FSoftObjectPath(
		FString::Printf(TEXT("%s.%s"), kOpenSKPLevelPipelinePackagePath, kOpenSKPLevelPipelineObjectName));
}

void FOpenSKPImporterModule::StartupModule()
{
	UInterchangeManager::GetInterchangeManager().RegisterTranslator(UOpenSKPTranslator::StaticClass());
	RegisterPipelineForTranslator();
	RegisterLayerPersistenceDelegates();
}

void FOpenSKPImporterModule::ShutdownModule()
{
	UnregisterLayerPersistenceDelegates();
	if (UObjectInitialized())
	{
		UnregisterPipelineForTranslator();
	}
	DefaultLevelPipeline.Reset();
	DefaultPipeline.Reset();
}

void FOpenSKPImporterModule::RegisterLayerPersistenceDelegates()
{
	PreSaveWorldHandle = FEditorDelegates::PreSaveWorldWithContext.AddRaw(
		this,
		&FOpenSKPImporterModule::OnPreSaveWorld);
	MapChangeHandle = FEditorDelegates::MapChange.AddRaw(
		this,
		&FOpenSKPImporterModule::OnMapChanged);
	MapOpenedHandle = FEditorDelegates::OnMapOpened.AddRaw(
		this,
		&FOpenSKPImporterModule::OnMapOpened);
}

void FOpenSKPImporterModule::UnregisterLayerPersistenceDelegates()
{
	if (PreSaveWorldHandle.IsValid())
	{
		FEditorDelegates::PreSaveWorldWithContext.Remove(PreSaveWorldHandle);
		PreSaveWorldHandle.Reset();
	}
	if (MapChangeHandle.IsValid())
	{
		FEditorDelegates::MapChange.Remove(MapChangeHandle);
		MapChangeHandle.Reset();
	}
	if (MapOpenedHandle.IsValid())
	{
		FEditorDelegates::OnMapOpened.Remove(MapOpenedHandle);
		MapOpenedHandle.Reset();
	}
}

void FOpenSKPImporterModule::OnPreSaveWorld(UWorld* World, FObjectPreSaveContext ObjectSaveContext)
{
	if (!World || !GEditor)
	{
		return;
	}

	ULayersSubsystem* LayersSub = GEditor->GetEditorSubsystem<ULayersSubsystem>();
	if (!LayersSub || LayersSub->GetWorld() != World)
	{
		return;
	}

	TArray<ULayer*> AllLayers;
	LayersSub->AddAllLayersTo(AllLayers);

	const FString ImportedPrefix(ImportedLayerKeyPrefix);
	const FString HiddenPrefix(HiddenLayerKeyPrefix);
	for (ULevel* Level : World->GetLevels())
	{
		if (!Level)
		{
			continue;
		}
		UInterchangeAssetUserData* LevelUserData = Level->GetAssetUserData<UInterchangeAssetUserData>();
		if (!LevelUserData || !LevelUserData->MetaData.Contains(ManageLayerVisibilityKey))
		{
			continue;
		}

		TSet<FName> ImportedLayers;
		TArray<FString> ExistingKeys;
		LevelUserData->MetaData.GetKeys(ExistingKeys);
		for (const FString& Key : ExistingKeys)
		{
			if (Key.StartsWith(ImportedPrefix))
			{
				const FString* Val = LevelUserData->MetaData.Find(Key);
				if (Val && Val->Equals(TEXT("true"), ESearchCase::IgnoreCase))
				{
					const FString LayerNameStr = Key.RightChop(ImportedPrefix.Len());
					if (!LayerNameStr.IsEmpty())
					{
						ImportedLayers.Add(FName(*LayerNameStr));
					}
				}
			}
			else if (Key.StartsWith(HiddenPrefix))
			{
				LevelUserData->MetaData.Remove(Key);
			}
		}

		for (const ULayer* Layer : AllLayers)
		{
			if (Layer && !Layer->IsVisible() && ImportedLayers.Contains(Layer->GetLayerName()))
			{
				LevelUserData->MetaData.Add(HiddenPrefix + Layer->GetLayerName().ToString(), TEXT("true"));
			}
		}
	}
}

void FOpenSKPImporterModule::OnMapChanged(uint32 MapChangeFlags)
{
	if (GEditor)
	{
		RestoreSavedLayerVisibilityForWorld(GEditor->GetEditorWorldContext().World());
	}
}

void FOpenSKPImporterModule::OnMapOpened(const FString& Filename, bool bAsTemplate)
{
	if (GEditor)
	{
		RestoreSavedLayerVisibilityForWorld(GEditor->GetEditorWorldContext().World());
	}
}

void FOpenSKPImporterModule::RestoreSavedLayerVisibilityForWorld(UWorld* World)
{
	if (bIsRestoringLayerVisibility || !World || !GEditor)
	{
		return;
	}
	TGuardValue<bool> ReentrancyGuard(bIsRestoringLayerVisibility, true);

	ULayersSubsystem* LayersSub = GEditor->GetEditorSubsystem<ULayersSubsystem>();
	if (!LayersSub || LayersSub->GetWorld() != World)
	{
		return;
	}

	const FString ImportedPrefix(ImportedLayerKeyPrefix);
	const FString HiddenPrefix(HiddenLayerKeyPrefix);
	TSet<FName> HiddenLayers;
	for (ULevel* Level : World->GetLevels())
	{
		if (!Level)
		{
			continue;
		}
		const UInterchangeAssetUserData* LevelUserData = Level->GetAssetUserData<UInterchangeAssetUserData>();
		if (!LevelUserData)
		{
			continue;
		}

		TSet<FName> LevelImportedLayers;
		for (const TPair<FString, FString>& Pair : LevelUserData->MetaData)
		{
			if (Pair.Key.StartsWith(ImportedPrefix) && Pair.Value.Equals(TEXT("true"), ESearchCase::IgnoreCase))
			{
				const FString LayerNameStr = Pair.Key.RightChop(ImportedPrefix.Len());
				if (!LayerNameStr.IsEmpty())
				{
					LevelImportedLayers.Add(FName(*LayerNameStr));
				}
			}
		}

		for (const TPair<FString, FString>& Pair : LevelUserData->MetaData)
		{
			if (Pair.Key.StartsWith(HiddenPrefix) && Pair.Value.Equals(TEXT("true"), ESearchCase::IgnoreCase))
			{
				const FString LayerNameStr = Pair.Key.RightChop(HiddenPrefix.Len());
				if (!LayerNameStr.IsEmpty())
				{
					const FName LayerFName(*LayerNameStr);
					if (LevelImportedLayers.Contains(LayerFName))
					{
						HiddenLayers.Add(LayerFName);
					}
				}
			}
		}
	}

	if (HiddenLayers.Num() == 0)
	{
		return;
	}

	for (ULevel* Level : World->GetLevels())
	{
		if (Level)
		{
			LayersSub->AddLevelLayerInformation(Level);
		}
	}

	for (const FName& HiddenLayerName : HiddenLayers)
	{
		if (LayersSub->IsLayer(HiddenLayerName))
		{
			LayersSub->SetLayerVisibility(HiddenLayerName, false);
		}
	}

	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Actor = *It;
		if (!IsValid(Actor))
		{
			continue;
		}
		for (const FName& ActorLayer : Actor->Layers)
		{
			if (HiddenLayers.Contains(ActorLayer))
			{
				Actor->SetIsHiddenEdLayer(true);
				break;
			}
		}
	}
}

void FOpenSKPImporterModule::RegisterPipelineForTranslator()
{
	UPackage* PipelinePkg = CreatePackage(kOpenSKPPipelinePackagePath);
	UOpenSKPPipeline* PipelineObj = FindObject<UOpenSKPPipeline>(PipelinePkg, kOpenSKPPipelineObjectName);
	if (!PipelineObj)
	{
		PipelineObj = NewObject<UOpenSKPPipeline>(
			PipelinePkg,
			kOpenSKPPipelineObjectName,
			RF_Public | RF_Standalone);
	}
	PipelineObj->ApplyFixedSettings();
	PipelinePkg->SetDirtyFlag(false);
	DefaultPipeline.Reset(PipelineObj);

	UPackage* LevelPipelinePkg = CreatePackage(kOpenSKPLevelPipelinePackagePath);
	UOpenSKPLevelPipeline* LevelPipelineObj =
		FindObject<UOpenSKPLevelPipeline>(LevelPipelinePkg, kOpenSKPLevelPipelineObjectName);
	if (!LevelPipelineObj)
	{
		LevelPipelineObj = NewObject<UOpenSKPLevelPipeline>(
			LevelPipelinePkg,
			kOpenSKPLevelPipelineObjectName,
			RF_Public | RF_Standalone);
	}
	LevelPipelineObj->PipelineDisplayName = TEXT("OpenSKP Level Pipeline");
	LevelPipelineObj->SceneHierarchyType = EInterchangeSceneHierarchyType::CreateLevelActors;
	LevelPipelinePkg->SetDirtyFlag(false);
	DefaultLevelPipeline.Reset(LevelPipelineObj);

	const TSoftClassPtr<UInterchangeTranslatorBase> TranslatorClass(UOpenSKPTranslator::StaticClass());
	const FSoftObjectPath OpenSKPPipelinePath = GetDefaultPipelinePath();
	const FSoftObjectPath OpenSKPLevelPipelinePath = GetDefaultLevelPipelinePath();

	// 1. Content Browser / asset-task imports: assets only, through UOpenSKPPipeline (D-18, D-19).
	SetTranslatorPipelinesInSettings(
		FInterchangeProjectSettingsUtils::GetMutableDefaultImportSettings(/*bIsSceneImport=*/false),
		TranslatorClass,
		{ OpenSKPPipelinePath });

	// 2. File -> Import Into Level (scene imports): UOpenSKPPipeline + CreateLevelActors level pipeline (D-18, D-19).
	SetTranslatorPipelinesInSettings(
		FInterchangeProjectSettingsUtils::GetMutableDefaultImportSettings(/*bIsSceneImport=*/true),
		TranslatorClass,
		{ OpenSKPPipelinePath, OpenSKPLevelPipelinePath });
}

void FOpenSKPImporterModule::UnregisterPipelineForTranslator()
{
	const TSoftClassPtr<UInterchangeTranslatorBase> TranslatorClass(UOpenSKPTranslator::StaticClass());
	RemoveTranslatorPipelinesFromSettings(
		FInterchangeProjectSettingsUtils::GetMutableDefaultImportSettings(/*bIsSceneImport=*/false),
		TranslatorClass);
	RemoveTranslatorPipelinesFromSettings(
		FInterchangeProjectSettingsUtils::GetMutableDefaultImportSettings(/*bIsSceneImport=*/true),
		TranslatorClass);
}

IMPLEMENT_MODULE(FOpenSKPImporterModule, OpenSKPImporter)
