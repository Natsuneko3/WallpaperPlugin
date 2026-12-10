// Copyright NatsuNeko. All Rights Reserved.

#include "WallpaperGlassShadersModule.h"

#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "ShaderCore.h"

DEFINE_LOG_CATEGORY_STATIC(LogWallpaperGlassShaders, Log, All);

namespace WallpaperGlassShaders::Private
{
	/** Plugin descriptor name (WallPaper.uplugin). */
	static const TCHAR* PluginName = TEXT("WallPaper");
}

void FWallpaperGlassShadersModule::StartupModule()
{
	using namespace WallpaperGlassShaders::Private;

	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(PluginName);
	if (!Plugin.IsValid())
	{
		UE_LOG(LogWallpaperGlassShaders, Error, TEXT("Plugin '%s' not found; Liquid Glass shader directory is not mapped."), PluginName);
		return;
	}

	const FString VirtualDir(VirtualShaderDirectory);
	const FString RealDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(Plugin->GetBaseDir(), TEXT("Shaders")));

	// Guard against double registration (module reload); AddShaderSourceDirectoryMapping asserts on duplicates.
	if (const FString* Existing = AllShaderSourceDirectoryMappings().Find(VirtualDir))
	{
		if (!FPaths::IsSamePath(*Existing, RealDir))
		{
			UE_LOG(LogWallpaperGlassShaders, Warning, TEXT("'%s' is already mapped to '%s' (wanted '%s')."), *VirtualDir, **Existing, *RealDir);
		}
		return;
	}

	if (!FPaths::DirectoryExists(RealDir))
	{
		UE_LOG(LogWallpaperGlassShaders, Error, TEXT("Liquid Glass shader directory '%s' does not exist."), *RealDir);
		return;
	}

	AddShaderSourceDirectoryMapping(VirtualDir, RealDir);
	UE_LOG(LogWallpaperGlassShaders, Log, TEXT("Mapped shader directory '%s' -> '%s'."), *VirtualDir, *RealDir);
}

void FWallpaperGlassShadersModule::ShutdownModule()
{
	// Shader directory mappings are global and intentionally kept for the process lifetime.
}

bool FWallpaperGlassShadersModule::IsAvailable()
{
	return FModuleManager::Get().IsModuleLoaded(TEXT("WallpaperGlassShaders"));
}

FWallpaperGlassShadersModule& FWallpaperGlassShadersModule::Get()
{
	return FModuleManager::LoadModuleChecked<FWallpaperGlassShadersModule>(TEXT("WallpaperGlassShaders"));
}

IMPLEMENT_MODULE(FWallpaperGlassShadersModule, WallpaperGlassShaders)
