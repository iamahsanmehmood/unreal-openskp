using UnrealBuildTool;

public class OpenSKPImporter : ModuleRules
{
	public OpenSKPImporter(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InterchangeCore",
			"InterchangeEngine",
			"InterchangeImport",
			"InterchangeNodes",
			"InterchangePipelines",
			"MeshDescription",
			"StaticMeshDescription",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"ImageCore",
			"OpenSKPCore",
			"InterchangeFactoryNodes",
			"InterchangeMessages",
			"UnrealEd",
		});
	}
}
