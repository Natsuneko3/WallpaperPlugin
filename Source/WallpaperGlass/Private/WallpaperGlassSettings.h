#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "LiquidGlassSpring.h"
#include "WallpaperGlassSettings.generated.h"

/** Broadcast after any Wallpaper Glass setting changed in the editor (settings panel, details, undo). */
DECLARE_MULTICAST_DELEGATE(FOnWallpaperGlassSettingsChanged);

UCLASS(Config=EditorPerProjectUserSettings)
class UWallpaperGlassSettings : public UObject
{
	GENERATED_BODY()
public:
	/** Static multicast raised from PostEditChangeProperty / NotifySettingsChanged. */
	static FOnWallpaperGlassSettingsChanged& OnSettingsChanged();

	/** Broadcasts OnSettingsChanged (also used by tests and programmatic changes). */
	static void NotifySettingsChanged();

#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

	UPROPERTY(Config, EditAnywhere, Category="Glass")
	bool bEnabled = true;

	// Editable fields retain their native colors while focused or showing a text selection.
	UPROPERTY(Config, EditAnywhere, Category="Text")
	bool bBlackNodeText = false;

	UPROPERTY(Config, EditAnywhere, Category="Glass", meta=(ClampMin="0", ClampMax="40"))
	float CornerRadius = 16.0f;

	UPROPERTY(Config, EditAnywhere, Category="Glass", meta=(ClampMin="1", ClampMax="40"))
	float EdgeWidth = 8.8f;

	UPROPERTY(Config, EditAnywhere, Category="Glass", meta=(ClampMin="0", ClampMax="20"))
	float Refraction = 15.0f;

	// Support radius of the shared, prefiltered Gaussian blur in node-local Slate units.
	UPROPERTY(Config, EditAnywhere, Category="Gaussian Blur", meta=(ClampMin="0", ClampMax="32"))
	float BlurRadius = 24.0f;

	UPROPERTY(Config, EditAnywhere, Category="Gaussian Blur", meta=(ClampMin="0", ClampMax="1"))
	float GaussianStrength = 1.0f;

	// Sigma relative to Blur Radius. Higher values spread weight toward the outer taps.
	UPROPERTY(Config, EditAnywhere, Category="Gaussian Blur", meta=(ClampMin="0.15", ClampMax="1.5"))
	float GaussianSigma = 0.6f;

	// Fraction of Gaussian blur retained at the curved edge; the center uses full strength.
	UPROPERTY(Config, EditAnywhere, Category="Gaussian Blur", meta=(ClampMin="0", ClampMax="1"))
	float GaussianEdgeRetention = 1.0f;

	UPROPERTY(Config, EditAnywhere, Category="Glass", meta=(ClampMin="0", ClampMax="1"))
	float Transmission = 1.0f;

	UPROPERTY(Config, EditAnywhere, Category="Glass")
	FLinearColor AbsorptionColor = FLinearColor(0.470093f, 0.278944f, 0.473958f, 1.0f);

	UPROPERTY(Config, EditAnywhere, Category="Glass", meta=(ClampMin="0", ClampMax="2"))
	float HighlightStrength = 1.0f;

	UPROPERTY(Config, EditAnywhere, Category="Glass", meta=(ClampMin="0", ClampMax="1"))
	float GlassOpacity = 1.0f;

	// Useful for checking that the video is continuous across the node boundary.
	UPROPERTY(Config, EditAnywhere, Category="Diagnostics")
	bool bShowUndistortedVideo = false;

	// === Clear / Tinted semantic glass ===
	// 0.0 = pure Clear crystal glass; 1.0 = highly frosted milky veil (better text contrast on busy backgrounds).
	UPROPERTY(Config, EditAnywhere, Category="Liquid Glass", meta=(DisplayName="Tint Veil (Clear -> Frosted)", ClampMin="0.0", ClampMax="1.0", UIMin="0.0", UIMax="1.0"))
	float TintVeil = 0.22f;

	// Edge refraction RGB chromatic dispersion intensity along the curved glass bevel; 0.0 disables dispersion (single-tap refraction).
	UPROPERTY(Config, EditAnywhere, Category="Liquid Glass", meta=(DisplayName="Chromatic Dispersion", ClampMin="0.0", ClampMax="2.0", UIMin="0.0", UIMax="1.0"))
	float ChromaticDispersion = 0.45f;

	// Motion tempo: Default (380ms relaxed jelly) / Quick (250ms snappy).
	UPROPERTY(Config, EditAnywhere, Category="Liquid Glass", meta=(DisplayName="Glass Tempo"))
	EGlassTempo GlassTempo = EGlassTempo::Default;

	// Enable the PULL gel drag and the analytic second order spring micro interactions (zero tick at rest).
	UPROPERTY(Config, EditAnywhere, Category="Liquid Glass", meta=(DisplayName="Enable Pull Physics"))
	bool bEnablePullPhysics = true;

	// true: one panel level RDG backbuffer snapshot with true refraction (wallpaper + grid + comments + wires);
	// false: fall back to the pre-blurred wallpaper texture source.
	UPROPERTY(Config, EditAnywhere, Category="Liquid Glass", meta=(DisplayName="Enable Backbuffer Refraction"))
	bool bEnableBackbufferRefraction = true;

	// Enable the 3 layer optical fiber wires with the flowing selection/hover light pulse.
	UPROPERTY(Config, EditAnywhere, Category="Liquid Glass", meta=(DisplayName="Enable Optical Wires"))
	bool bEnableOpticalWires = true;

	// Enable the glass bead pins and the flash free press feedback.
	UPROPERTY(Config, EditAnywhere, Category="Liquid Glass", meta=(DisplayName="Enable Glass Pins"))
	bool bEnableGlassPins = true;
};
