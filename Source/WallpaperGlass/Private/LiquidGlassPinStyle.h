#pragma once

#include "CoreMinimal.h"
#include "EdGraphUtilities.h"
#include "Styling/SlateBrush.h"
#include "UObject/StrongObjectPtr.h"

class UEdGraphPin;
class UTexture2D;

/**
 * Lightweight PreDefault VisualPinFactory:
 *  - Notifies FLiquidGlassGraphHooks the first time a graph constructs pin widgets (catching MaterialGraph
 *    and Composite Subgraph tabs whose nodes override CreateVisualWidget() with zero polling).
 *  - Always returns nullptr so UE's specialized K2 value pins and MaterialEditor inline input pins
 *    are preserved 100% untouched.
 */
class FLiquidGlassPinFactory : public FGraphPanelPinFactory
{
public:
	virtual TSharedPtr<SGraphPin> CreatePin(UEdGraphPin* InPin) const override;
};

/**
 * Procedural 64x64 glass micro-bead pin brush manager (blueprint section 5.3).
 *
 * Generates transient RGBA8 textures (protected from GC via TStrongObjectPtr) for:
 *  - BeadConnected / BeadConnectedVarA     : glowing core + dark refractive ring + top-left specular glint
 *  - BeadDisconnected / BeadDisconnectedVarA : hollow clear glass ring + soft inner caustic + top-left glint
 *  - ExecConnected / ExecDisconnected      : rounded-edge glass chevron micro-bead
 *  - PinHoverClear                         : soft RGBA(1, 1, 1, ~0.08) capsule replacing muddy gray hover flash
 *
 * Backs up and mutates FAppStyle brushes in place (matching WallpaperStyleApplier), and restores 100%
 * of original FAppStyle brushes when disabled or during ShutdownModule().
 */
class FLiquidGlassPinStyle
{
public:
	static constexpr int32 TextureSize = 64;

	static FLiquidGlassPinStyle& Get();

	/** Binds settings listener and applies glass pin brushes if enabled (call from OnPostEngineInit). */
	void StartupPostEngineInit();

	/** Unbinds listener, restores all backed-up FAppStyle brushes, and releases procedural textures. */
	void Shutdown();

	/** Applies or restores FAppStyle pin brushes according to UWallpaperGlassSettings. */
	void RefreshFromSettings();

	/** Explicitly restores original FAppStyle pin brushes while keeping backups reusable. */
	void RestoreOriginalBrushes();

	bool IsApplied() const { return bApplied; }
	bool HasCapturedOriginals() const { return OriginalBrushes.Num() > 0; }

	// Introspection for automation tests
	UTexture2D* GetBeadConnectedTexture() const { return BeadConnectedTex.Get(); }
	UTexture2D* GetBeadDisconnectedTexture() const { return BeadDisconnectedTex.Get(); }
	UTexture2D* GetExecConnectedTexture() const { return ExecConnectedTex.Get(); }
	UTexture2D* GetExecDisconnectedTexture() const { return ExecDisconnectedTex.Get(); }
	UTexture2D* GetPinHoverClearTexture() const { return PinHoverClearTex.Get(); }

private:
	struct FBackedUpBrush
	{
		FName BrushName;
		FSlateBrush Original;
	};

	static bool IsStyleAvailable();
	void CaptureOriginalBrushesIfNeeded();
	bool EnsureProceduralTextures();
	void ApplyGlassBrushes();
	void ReplaceBrushInPlace(FName BrushName, UTexture2D* Texture, const FLinearColor& Tint = FLinearColor::White);

	TArray<FBackedUpBrush> OriginalBrushes;

	TStrongObjectPtr<UTexture2D> BeadConnectedTex;
	TStrongObjectPtr<UTexture2D> BeadDisconnectedTex;
	TStrongObjectPtr<UTexture2D> BeadConnectedVarATex;
	TStrongObjectPtr<UTexture2D> BeadDisconnectedVarATex;
	TStrongObjectPtr<UTexture2D> ExecConnectedTex;
	TStrongObjectPtr<UTexture2D> ExecDisconnectedTex;
	TStrongObjectPtr<UTexture2D> PinHoverClearTex;

	FDelegateHandle SettingsChangedHandle;
	bool bApplied = false;
	bool bInitialized = false;
};
