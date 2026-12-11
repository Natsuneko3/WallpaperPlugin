#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "LiquidGlassSpring.h"
#include "WallpaperGlassSettings.generated.h"

/** Broadcast after any Wallpaper Glass setting changed in the editor (settings panel, details, undo). */
DECLARE_MULTICAST_DELEGATE(FOnWallpaperGlassSettingsChanged);

/** Color palette preset for the Glow Border Beam effect. */
UENUM()
enum class EGlassBeamPalette : uint8
{
	Colorful UMETA(DisplayName = "Colorful (Iridescent)"),
	Ocean    UMETA(DisplayName = "Ocean (Cyan / Indigo)"),
	Sunset   UMETA(DisplayName = "Sunset (Amber / Rose)"),
	Semantic UMETA(DisplayName = "Semantic (Node Header)"),
	Custom   UMETA(DisplayName = "Custom (Color A / B)")
};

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

	// === Border Beam (mouse-following glowing node border pass) ===
	// Enable the additive mouse-following Glow Border Beam around Liquid Glass nodes.
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Enable Border Beam"))
	bool bEnableBorderBeam = true;

	// Color spectrum preset for the Border Beam.
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Beam Palette", EditCondition="bEnableBorderBeam"))
	EGlassBeamPalette BorderBeamPalette = EGlassBeamPalette::Colorful;

	// Primary custom beam color (used by Custom palette and as fallback for neutral headers in Semantic mode).
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Custom Color A", EditCondition="bEnableBorderBeam && BorderBeamPalette == EGlassBeamPalette::Custom"))
	FLinearColor BorderBeamColorA = FLinearColor(0.08f, 0.78f, 1.0f, 1.0f);

	// Secondary custom beam color (used by Custom palette).
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Custom Color B", EditCondition="bEnableBorderBeam && BorderBeamPalette == EGlassBeamPalette::Custom"))
	FLinearColor BorderBeamColorB = FLinearColor(0.85f, 0.18f, 0.96f, 1.0f);

	// Overall luminous intensity of the Border Beam (0 disables emission).
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Beam Strength", ClampMin="0.0", ClampMax="2.5", UIMin="0.0", UIMax="2.0", EditCondition="bEnableBorderBeam"))
	float BorderBeamStrength = 1.05f;

	// Sharp core rim thickness in Slate units (clamped to >= 1 physical pixel in shader when zoomed out).
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Core Line Width", ClampMin="0.5", ClampMax="6.0", UIMin="0.5", UIMax="4.0", EditCondition="bEnableBorderBeam"))
	float BorderBeamCoreWidth = 1.6f;

	// Inward glow falloff radius in Slate units.
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Inner Glow Radius", ClampMin="1.0", ClampMax="40.0", UIMin="2.0", UIMax="24.0", EditCondition="bEnableBorderBeam"))
	float BorderBeamInnerGlow = 10.0f;

	// Outward atmospheric bloom radius in Slate units (drives VS quad padding to prevent clipping).
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Outer Bloom Radius", ClampMin="2.0", ClampMax="64.0", UIMin="4.0", UIMax="48.0", EditCondition="bEnableBorderBeam"))
	float BorderBeamOuterBloom = 24.0f;

	// Magnetic cursor activation radius in window pixels.
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Magnet Radius (px)", ClampMin="40.0", ClampMax="900.0", UIMin="80.0", UIMax="600.0", EditCondition="bEnableBorderBeam"))
	float BorderBeamMagnetRadius = 320.0f;

	// Exponential cursor follow responsiveness (higher = tighter tracking, lower = smoother trailing lag).
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Cursor Follow Speed", ClampMin="2.0", ClampMax="60.0", UIMin="4.0", UIMax="35.0", EditCondition="bEnableBorderBeam"))
	float BorderBeamFollowSpeed = 16.0f;

	// Flow animation speed (0 = pure static cursor-following; >0 = subtle continuous shimmer).
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Flow Speed", ClampMin="0.0", ClampMax="3.0", UIMin="0.0", UIMax="1.5", EditCondition="bEnableBorderBeam"))
	float BorderBeamFlowSpeed = 0.40f;

	// true: illuminate only nodes near the cursor (enables VS culling & zero idle timer outside panel);
	// false: add a subtle ambient flowing beam to all visible nodes alongside magnetic cursor boost.
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Proximity Only (Near Cursor)", EditCondition="bEnableBorderBeam"))
	bool bBorderBeamProximityOnly = true;

	// Ambient flowing beam intensity on all visible nodes when Proximity Only is unchecked.
	UPROPERTY(Config, EditAnywhere, Category="Border Beam", meta=(DisplayName="Ambient Flow Strength", ClampMin="0.0", ClampMax="1.0", UIMin="0.0", UIMax="0.8", EditCondition="bEnableBorderBeam && !bBorderBeamProximityOnly"))
	float BorderBeamAmbientStrength = 0.28f;
};
