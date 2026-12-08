#pragma once

#include "Modules/ModuleInterface.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/StrongObjectPtr.h"

class UOpenSKPPipeline;

class OPENSKPIMPORTER_API FOpenSKPImporterModule : public IModuleInterface
{
public:
	static FSoftObjectPath GetDefaultPipelinePath();

	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

private:
	void RegisterPipelineForTranslator();
	void UnregisterPipelineForTranslator();

	TStrongObjectPtr<UOpenSKPPipeline> DefaultPipeline;
};
