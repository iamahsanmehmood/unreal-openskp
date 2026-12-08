#pragma once

#include "Modules/ModuleInterface.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/StrongObjectPtr.h"

class UOpenSKPLevelPipeline;
class UOpenSKPPipeline;

class OPENSKPIMPORTER_API FOpenSKPImporterModule : public IModuleInterface
{
public:
	static FSoftObjectPath GetDefaultPipelinePath();
	static FSoftObjectPath GetDefaultLevelPipelinePath();

	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

private:
	void RegisterPipelineForTranslator();
	void UnregisterPipelineForTranslator();

	TStrongObjectPtr<UOpenSKPPipeline> DefaultPipeline;
	TStrongObjectPtr<UOpenSKPLevelPipeline> DefaultLevelPipeline;
};
