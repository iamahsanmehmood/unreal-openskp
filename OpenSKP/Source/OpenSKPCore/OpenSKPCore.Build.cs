// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

using System.IO;
using UnrealBuildTool;

public class OpenSKPCore : ModuleRules
{
	public OpenSKPCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.NoPCHs;
		bUseUnity = false;
		bEnableExceptions = true;
		bUseRTTI = false;
		bRequiresImplementModule = false;
		CppCompileWarningSettings.ShadowVariableWarningLevel = WarningLevel.Off;

		string ThirdPartyRoot = Path.Combine(ModuleDirectory, "..", "ThirdParty");
		string OpenSkpRoot = Path.Combine(ThirdPartyRoot, "openskp");
		string MinizRoot = Path.Combine(ThirdPartyRoot, "miniz");
		string StbRoot = Path.Combine(OpenSkpRoot, "third_party", "stb");
		string GeneratedRoot = Path.Combine(ModuleDirectory, "Private", "ThirdPartyGenerated");

		PrivateIncludePaths.AddRange(new string[]
		{
			Path.Combine(OpenSkpRoot, "include"),
			Path.Combine(OpenSkpRoot, "src"),
			GeneratedRoot,
			MinizRoot,
			StbRoot,
		});

		PrivateDefinitions.Add("OPENSKP_STATIC_DEFINE");
		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PrivateDefinitions.Add("_CRT_SECURE_NO_WARNINGS");
		}
	}
}
