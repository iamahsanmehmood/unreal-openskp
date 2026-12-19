// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include "Misc/AutomationTest.h"
#include "Modules/ModuleManager.h"
#include "OpenSKPCore/SceneSummary.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenSKPSmokeTest,
	"OpenSKP.Smoke",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOpenSKPSmokeTest::RunTest(const FString& Parameters)
{
	TestTrue(
		TEXT("OpenSKPImporter module is loaded"),
		FModuleManager::Get().IsModuleLoaded(TEXT("OpenSKPImporter")));

	const openskp_unreal::SceneSummary Missing = openskp_unreal::SceneSummary::FromFile("");
	TestFalse(TEXT("OpenSKPCore handles an empty path without throwing"), Missing.ok());

	return true;
}
