#include "Modules/ModuleManager.h"

#include "EdGraphUtilities.h"
#include "Editor.h"
#include "Framework/Application/SlateApplication.h"
#include "ISettingsModule.h"
#include "LiquidGlassConnectionPolicy.h"
#include "LiquidGlassGraphHooks.h"
#include "LiquidGlassInputRouter.h"
#include "LiquidGlassPinStyle.h"
#include "Misc/CoreDelegates.h"
#include "PanelGlassFrameCoordinator.h"
#include "WallpaperGlassSettings.h"

#define LOCTEXT_NAMESPACE "WallpaperGlass"

/**
 * WallpaperGlass Editor Module (LoadingPhase: PreEarlyLoadingScreen).
 *
 *  - StartupModule() runs at PreEarlyLoadingScreen (strictly before FEngineLoop::LoadStartupCoreModules
 *    loads MaterialEditor) so FLiquidGlassPinConnectionFactory, FLiquidGlassNodeFactory and
 *    FLiquidGlassPinFactory sit at index 0 of FEdGraphUtilities' visual factory queues.
 *    GEditor / Slate / WallPaper / Settings are NOT touched at StartupModule().
 *  - OnPostEngineInit() completes initialization once GEditor, UAssetEditorSubsystem, FSlateApplication,
 *    FAppStyle and WallPaper are ready (zero periodic 0.5s blind widget scanning).
 *  - ShutdownModule() unregisters factories and delegates, restores all node decorations and FAppStyle
 *    pin brushes, removes window backdrops, and releases panel render drawers safely.
 */
class FWallpaperGlassModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		if (IsRunningCommandlet())
		{
			return;
		}

		// PreEarlyLoadingScreen: register ONLY the visual graph factories so we precede MaterialEditor's factories.
		NodeFactory = MakeShared<FLiquidGlassNodeFactory>();
		FEdGraphUtilities::RegisterVisualNodeFactory(NodeFactory);

		PinFactory = MakeShared<FLiquidGlassPinFactory>();
		FEdGraphUtilities::RegisterVisualPinFactory(PinFactory);

		ConnectionFactory = MakeShared<FLiquidGlassPinConnectionFactory>();
		FEdGraphUtilities::RegisterVisualPinConnectionFactory(ConnectionFactory);

		PostEngineInitHandle = FCoreDelegates::OnPostEngineInit.AddRaw(this, &FWallpaperGlassModule::OnPostEngineInit);
		if (GEditor && FSlateApplication::IsInitialized())
		{
			OnPostEngineInit();
		}
	}

	virtual void ShutdownModule() override
	{
		if (PostEngineInitHandle.IsValid())
		{
			FCoreDelegates::OnPostEngineInit.Remove(PostEngineInitHandle);
			PostEngineInitHandle.Reset();
		}

		if (ConnectionFactory.IsValid())
		{
			FEdGraphUtilities::UnregisterVisualPinConnectionFactory(ConnectionFactory);
			ConnectionFactory.Reset();
		}
		if (PinFactory.IsValid())
		{
			FEdGraphUtilities::UnregisterVisualPinFactory(PinFactory);
			PinFactory.Reset();
		}
		if (NodeFactory.IsValid())
		{
			FEdGraphUtilities::UnregisterVisualNodeFactory(NodeFactory);
			NodeFactory.Reset();
		}

		FLiquidGlassGraphHooks::Get().Shutdown();
		FLiquidGlassPinStyle::Get().Shutdown();
		FLiquidGlassInputRouter::Get().Uninstall();
		FPanelGlassFrameCoordinator::Get().Reset();

		if (bRegisteredSettings)
		{
			if (ISettingsModule* Settings = FModuleManager::GetModulePtr<ISettingsModule>(TEXT("Settings")))
			{
				Settings->UnregisterSettings(TEXT("Editor"), TEXT("Plugins"), TEXT("WallpaperGlass"));
			}
			bRegisteredSettings = false;
		}

		bPostEngineInitialized = false;
	}

	// Slate widgets and custom drawers must be torn down cleanly before module code unloads.
	virtual bool SupportsDynamicReloading() override
	{
		return false;
	}

private:
	void OnPostEngineInit()
	{
		if (bPostEngineInitialized || IsRunningCommandlet() || !GEditor || !FSlateApplication::IsInitialized())
		{
			return;
		}
		bPostEngineInitialized = true;

		// Do NOT force-load WallPaper here: OnPostEngineInit fires before ELoadingPhase::PostEngineInit,
		// so loading WallPaper prematurely would run before Engine media factories (e.g. WmfMediaFactory)
		// are loaded and cause startup MP4 wallpaper playback and graph transparency setup to fail.
		UWallpaperGlassSettings* GlassSettings = GetMutableDefault<UWallpaperGlassSettings>();
		GlassSettings->ReloadConfig();

		if (ISettingsModule* Settings = FModuleManager::LoadModulePtr<ISettingsModule>(TEXT("Settings")))
		{
			Settings->RegisterSettings(
				TEXT("Editor"),
				TEXT("Plugins"),
				TEXT("WallpaperGlass"),
				LOCTEXT("Name", "Wallpaper Glass"),
				LOCTEXT("Description", "Liquid Glass rendering, damped spring interactions, optical wires, and glass bead pins for graph editors."),
				GlassSettings);
			bRegisteredSettings = true;
		}

		FLiquidGlassInputRouter::Get().Install();
		FLiquidGlassPinStyle::Get().StartupPostEngineInit();
		FLiquidGlassGraphHooks::Get().StartupPostEngineInit();
	}

	TSharedPtr<FLiquidGlassNodeFactory> NodeFactory;
	TSharedPtr<FLiquidGlassPinFactory> PinFactory;
	TSharedPtr<FLiquidGlassPinConnectionFactory> ConnectionFactory;
	FDelegateHandle PostEngineInitHandle;
	bool bPostEngineInitialized = false;
	bool bRegisteredSettings = false;
};

IMPLEMENT_MODULE(FWallpaperGlassModule, WallpaperGlass)

#undef LOCTEXT_NAMESPACE
