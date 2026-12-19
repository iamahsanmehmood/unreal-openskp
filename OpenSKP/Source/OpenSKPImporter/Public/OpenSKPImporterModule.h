// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#pragma once

#include "Delegates/IDelegateInstance.h"
#include "Modules/ModuleInterface.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/StrongObjectPtr.h"

class FObjectPreSaveContext;
class ULevel;
class UOpenSKPLevelPipeline;
class UOpenSKPPipeline;
class UWorld;

class OPENSKPIMPORTER_API FOpenSKPImporterModule : public IModuleInterface
{
public:
	static constexpr const TCHAR* ManageLayerVisibilityKey = TEXT("OpenSKP.ManageLayerVisibility");
	static constexpr const TCHAR* ImportedLayerKeyPrefix = TEXT("OpenSKP.ImportedLayer.");
	static constexpr const TCHAR* HiddenLayerKeyPrefix = TEXT("OpenSKP.HiddenLayer.");

	static FSoftObjectPath GetDefaultPipelinePath();
	static FSoftObjectPath GetDefaultLevelPipelinePath();

	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

private:
	void RegisterPipelineForTranslator();
	void UnregisterPipelineForTranslator();
	void RegisterLayerPersistenceDelegates();
	void UnregisterLayerPersistenceDelegates();

	void OnPreSaveWorld(UWorld* World, FObjectPreSaveContext ObjectSaveContext);
	void OnMapChanged(uint32 MapChangeFlags);
	void OnMapOpened(const FString& Filename, bool bAsTemplate);
	void RestoreSavedLayerVisibilityForWorld(UWorld* World);

	TStrongObjectPtr<UOpenSKPPipeline> DefaultPipeline;
	TStrongObjectPtr<UOpenSKPLevelPipeline> DefaultLevelPipeline;

	FDelegateHandle PreSaveWorldHandle;
	FDelegateHandle MapChangeHandle;
	FDelegateHandle MapOpenedHandle;
	bool bIsRestoringLayerVisibility = false;
};
