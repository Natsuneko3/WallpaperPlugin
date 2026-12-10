using UnrealBuildTool;

public class WallpaperGlass : ModuleRules
{
    public WallpaperGlass(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        DefaultBuildSettings = BuildSettingsVersion.V5;
        IncludeOrderVersion = EngineIncludeOrderVersion.Latest;

        PrivateDependencyModuleNames.AddRange(new[] {
            "Core", "CoreUObject", "Engine", "InputCore", "ApplicationCore",
            "Slate", "SlateCore", "GraphEditor", "BlueprintGraph", "UnrealEd",
            "Documentation", "Settings", "Projects", "MediaAssets", "MainFrame",
            "WallpaperGlassShaders", "RenderCore", "RHI", "Renderer", "UMG"
        });

        // MaterialEditor is a developer tool module. The material graph connection policy
        // and automation tests only touch it when it is part of the target.
        if (Target.bBuildDeveloperTools)
        {
            PrivateDependencyModuleNames.AddRange(new[] { "MaterialEditor" });
            PrivateDefinitions.Add("WALLPAPERGLASS_WITH_MATERIAL_EDITOR=1");
        }
        else
        {
            PrivateDefinitions.Add("WALLPAPERGLASS_WITH_MATERIAL_EDITOR=0");
        }
    }
}
