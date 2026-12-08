#include "OpenSKPImporterModule.h"

#include "InterchangeGenericScenesPipeline.h"
#include "InterchangeManager.h"
#include "InterchangeProjectSettings.h"
#include "Modules/ModuleManager.h"
#include "OpenSKPPipeline.h"
#include "OpenSKPTranslator.h"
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
}

void FOpenSKPImporterModule::ShutdownModule()
{
	if (UObjectInitialized())
	{
		UnregisterPipelineForTranslator();
	}
	DefaultLevelPipeline.Reset();
	DefaultPipeline.Reset();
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
