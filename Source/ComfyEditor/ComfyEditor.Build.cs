// Copyright Comfy Org. All Rights Reserved.

using UnrealBuildTool;

public class ComfyEditor : ModuleRules
{
	public ComfyEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		if (Target.Platform == UnrealTargetPlatform.Mac && !Target.bCompileCEF3)
		{
			PrivateDependencyModuleNames.Add("ApplicationCore");
			PublicFrameworks.Add("WebKit");
		}

		if (Target.bCompileCEF3 && (Target.Platform == UnrealTargetPlatform.Win64 || Target.Platform == UnrealTargetPlatform.Mac))
		{
			// Read the active cache path through the browser engine already loaded by WebBrowser.
			PrivateIncludePathModuleNames.Add("CEF3");
			PrivateDependencyModuleNames.Add("CEF3Utils");
		}

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"ComfyCore",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"UnrealEd",
			"AssetTools",
			"AssetDefinition",
			"AssetRegistry",
			"BlueprintGraph",
			"ComfyBlueprint",
			"ContentBrowser",
			"DesktopPlatform",
			"EditorFramework",
			"EditorWidgets",
			"FileUtilities",
			"GraphEditor",
			"ImageCore",
			"InputCore",
			"Json",
			"MaterialEditor",
			"MeshDescription",
			"Projects",
			"PropertyEditor",
			"RHI",
			"Settings",
			"Slate",
			"SlateCore",
			"StaticMeshDescription",
			"ToolMenus",
			"WebBrowser",
			"WorkspaceMenuStructure",
		});
	}
}
