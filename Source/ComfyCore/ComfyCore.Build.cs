// Copyright Comfy Org. All Rights Reserved.

using UnrealBuildTool;

public class ComfyCore : ModuleRules
{
	public ComfyCore(ReadOnlyTargetRules Target) : base(Target)
	{
		AddEngineThirdPartyPrivateStaticDependencies(Target, "OpenSSL");
		if (Target.bBuildEditor && Target.Platform == UnrealTargetPlatform.Win64)
		{
			PublicSystemLibraries.Add("Advapi32.lib");
		}
		else if (Target.bBuildEditor && Target.Platform == UnrealTargetPlatform.Mac)
		{
			PublicFrameworks.Add("Security");
		}
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"DeveloperSettings",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"HTTP",
			"Json",
			"JsonUtilities",
			"WebSockets",
			"ImageCore",
			"ImageWrapper",
			"AudioExtensions",
			"Projects",
		});
	}
}
