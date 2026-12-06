using UnrealBuildTool;

public class OpenSKPTests : ModuleRules
{
	public OpenSKPTests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"OpenSKPCore",
			"OpenSKPImporter",
		});
	}
}
