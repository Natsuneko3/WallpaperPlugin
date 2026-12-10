// Copyright NatsuNeko. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleInterface.h"

/**
 * WallpaperGlassShaders (LoadingPhase = PostConfigInit).
 *
 * Maps the plugin's Shaders/ directory to the virtual shader path "/Plugin/WallpaperGlass"
 * before the global shader map is compiled, and owns the Liquid Glass global shaders
 * (Dual-Kawase blur pyramid + instanced node glass) and the RDG Slate custom drawers.
 */
class WALLPAPERGLASSSHADERS_API FWallpaperGlassShadersModule : public IModuleInterface
{
public:
	/** Virtual shader directory used by every Liquid Glass .usf/.ush. */
	static constexpr const TCHAR* VirtualShaderDirectory = TEXT("/Plugin/WallpaperGlass");

	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	static bool IsAvailable();
	static FWallpaperGlassShadersModule& Get();
};
