#pragma once

#include "CoreMinimal.h"
#include "UObject/ObjectMacros.h"
#include "LiquidGlassSpring.generated.h"

/** Motion tempo of the liquid glass micro interactions (mirrors liquidglass.onemorethink.dev). */
UENUM()
enum class EGlassTempo : uint8
{
	Default UMETA(DisplayName = "Default (380ms)"),
	Quick   UMETA(DisplayName = "Quick (250ms)")
};

/**
 * Closed-form, critically stable second order damped spring state machine.
 * The analytic solution stays stable for arbitrarily large frame times; once every channel has
 * converged the owner stops its active timer (zero ticking at rest).
 */
struct FLiquidGlassSpringState
{
	// Base physical constants (Default 380ms; Quick 250ms is TempoScale = 380 / 250 = 1.52x faster).
	static constexpr float BaseOmega      = 16.0f;   // natural angular frequency (rad/s)
	static constexpr float BaseZeta       = 0.6f;    // under-damped ratio (soft overshoot)
	static constexpr float Resistance     = 0.55f;   // drag resistance (shell follows 1 - 0.55 of the input)
	static constexpr float StretchMax     = 0.12f;   // maximum axial stretch (12%)
	static constexpr float PressScaleMin  = 0.965f;  // click squash scale
	static constexpr float RestEpsilon    = 1e-3f;   // rest convergence threshold
	static constexpr float MaxStepSeconds = 0.05f;   // dt clamp for one analytic step

	// Pull (gel drag) channel, in window pixels.
	FVector2f PullOffsetPx  = FVector2f::ZeroVector;
	FVector2f PullVelocity  = FVector2f::ZeroVector;
	FVector2f TargetPullPx  = FVector2f::ZeroVector;

	// Press channel: 0 = rest, 1 = fully pressed.
	float PressValue        = 0.0f;
	float PressVelocity     = 0.0f;
	float TargetPress       = 0.0f;

	float HoverAlpha        = 0.0f;  // smoothed hover 0..1
	float GlowAlpha         = 0.0f;  // inner glow at the click point (1.0 on press, then exponential decay)
	FVector2f MouseLocalUV  = FVector2f(0.5f, 0.5f);

	bool bIsHovered         = false;
	bool bIsPressed         = false;

	// Interaction inputs.
	void OnHoverEnter(const FVector2f& LocalUV);
	void OnHoverLeave();
	void OnPressDown(const FVector2f& LocalUV);
	void OnDragDelta(const FVector2f& RawDeltaPx, float MaxPullPx);
	void OnPressRelease();

	/** Tracks the cursor inside the node (normalized, may exceed [0, 1]). */
	void SetMouseLocalUV(const FVector2f& LocalUV) { MouseLocalUV = LocalUV; }

	/**
	 * Advances one frame. Returns true while anything is still moving (keep the active timer),
	 * false once everything is at rest (stop the active timer immediately).
	 */
	bool Step(float DeltaTime, EGlassTempo Tempo, bool bEnablePullPhysics);

	/** True once every animated channel has converged to its target. */
	bool IsAtRest() const;

	/** Clears every channel to rest. */
	void Reset();

	/**
	 * Produces the 2x2 local inverse deformation matrix (M00, M01, M10, M11) and the visual shell
	 * displacement consumed by the glass pixel shader. Identity (1, 0, 0, 1) when resting.
	 */
	void ComputeShaderDeform(FVector4f& OutDeformInvMat, FVector2f& OutPullShiftPx, float NodeDiagonalPx) const;

	/** Maximum pull distance for a node with the given pixel diagonal. */
	static float ComputeMaxPullPx(float NodeDiagonalPx);

	/** Default = 1.0, Quick = 380 / 250 = 1.52. */
	static float GetTempoScale(EGlassTempo Tempo);

	/** Analytic under-damped step for one scalar channel (public so tests can validate convergence). */
	static void StepSpring1D(float& InOutValue, float& InOutVelocity, float Target, float Omega, float Zeta, float DeltaTime);
};
