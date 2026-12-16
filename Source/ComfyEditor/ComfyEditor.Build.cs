// Copyright Comfy Org. All Rights Reserved.

using UnrealBuildTool;

public class ComfyEditor : ModuleRules
{
	public ComfyEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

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
