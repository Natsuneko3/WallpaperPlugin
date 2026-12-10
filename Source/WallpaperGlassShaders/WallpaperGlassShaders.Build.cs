// Copyright NatsuNeko. All Rights Reserved.

using UnrealBuildTool;

public class WallpaperGlassShaders : ModuleRules
{
	public WallpaperGlassShaders(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		DefaultBuildSettings = BuildSettingsVersion.V5;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"RenderCore",
			"RHI",
			"Renderer",
			"SlateCore"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Engine",   // ScreenPass.h pulls SceneView.h / CanvasTypes.h
			"Projects"
		});
	}
}
