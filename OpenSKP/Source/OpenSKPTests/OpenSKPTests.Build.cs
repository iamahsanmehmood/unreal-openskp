using UnrealBuildTool;

public class OpenSKPTests : ModuleRules
{
	public OpenSKPTests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"AssetRegistry",
			"AssetTools",
			"Core",
			"CoreUObject",
			"Engine",
			"ImageCore",
			"InterchangeCore",
			"InterchangeEngine",
			"InterchangeFactoryNodes",
			"InterchangeImport",
			"InterchangeNodes",
			"InterchangePipelines",
			"Json",
			"MeshDescription",
			"OpenSKPCore",
			"OpenSKPImporter",
			"Projects",
			"StaticMeshDescription",
			"UnrealEd",
		});
	}
}
