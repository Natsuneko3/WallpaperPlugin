#include "LiquidGlassSpring.h"

namespace
{
	FVector2f ClampMagnitude(const FVector2f& Value, float MaxLength)
	{
		const float Length = Value.Size();
		if (Length > MaxLength && Length > UE_SMALL_NUMBER)
		{
			return Value * (MaxLength / Length);
		}
		return Value;
	}

	// Per-second rate of the leaky integrator that turns raw drag motion into a pull target.
	constexpr float PullTargetLeakRate = 6.0f;
	constexpr float VelocityRestScale = 10.0f;
}

float FLiquidGlassSpringState::GetTempoScale(EGlassTempo Tempo)
{
	return Tempo == EGlassTempo::Quick ? (380.0f / 250.0f) : 1.0f;
}

float FLiquidGlassSpringState::ComputeMaxPullPx(float NodeDiagonalPx)
{
	return FMath::Min(22.0f, 0.14f * FMath::Max(NodeDiagonalPx, 0.0f));
}

void FLiquidGlassSpringState::StepSpring1D(float& InOutValue, float& InOutVelocity, float Target, float Omega, float Zeta, float DeltaTime)
{
	const float Dt = FMath::Clamp(DeltaTime, 0.0f, MaxStepSeconds);
	if (Dt <= 0.0f)
	{
		return;
	}
	const float SafeZeta = FMath::Clamp(Zeta, 0.0f, 0.999f);
	const float SafeOmega = FMath::Max(Omega, UE_KINDA_SMALL_NUMBER);
	const float DampedOmega = SafeOmega * FMath::Sqrt(1.0f - SafeZeta * SafeZeta);
	const float ZetaOmega = SafeZeta * SafeOmega;

	// x(t) = Target + e^(-zeta*omega*t) * (A*cos(wd*t) + B*sin(wd*t))
	const float A = InOutValue - Target;
	const float B = (InOutVelocity + ZetaOmega * A) / DampedOmega;
	const float Decay = FMath::Exp(-ZetaOmega * Dt);
	float SinValue = 0.0f;
	float CosValue = 1.0f;
	FMath::SinCos(&SinValue, &CosValue, DampedOmega * Dt);

	InOutValue = Target + Decay * (A * CosValue + B * SinValue);
	InOutVelocity = Decay * ((-ZetaOmega * A + DampedOmega * B) * CosValue - (ZetaOmega * B + DampedOmega * A) * SinValue);
}

void FLiquidGlassSpringState::OnHoverEnter(const FVector2f& LocalUV)
{
	bIsHovered = true;
	MouseLocalUV = LocalUV;
}

void FLiquidGlassSpringState::OnHoverLeave()
{
	bIsHovered = false;
}

void FLiquidGlassSpringState::OnPressDown(const FVector2f& LocalUV)
{
	bIsPressed = true;
	TargetPress = 1.0f;
	GlowAlpha = 1.0f;
	MouseLocalUV = LocalUV;
}

void FLiquidGlassSpringState::OnDragDelta(const FVector2f& RawDeltaPx, float MaxPullPx)
{
	TargetPullPx = ClampMagnitude(TargetPullPx + RawDeltaPx * (1.0f - Resistance), FMath::Max(MaxPullPx, 0.0f));
}

void FLiquidGlassSpringState::OnPressRelease()
{
	bIsPressed = false;
	TargetPress = 0.0f;
	TargetPullPx = FVector2f::ZeroVector;
}

bool FLiquidGlassSpringState::Step(float DeltaTime, EGlassTempo Tempo, bool bEnablePullPhysics)
{
	const float Dt = FMath::Clamp(DeltaTime, 0.0f, MaxStepSeconds);
	const float Scale = GetTempoScale(Tempo);
	const float Omega = BaseOmega * Scale;

	if (bEnablePullPhysics)
	{
		// The pull target is a leaky integral of the drag motion: it relaxes once the drag stops.
		if (Dt > 0.0f)
		{
			TargetPullPx *= FMath::Exp(-PullTargetLeakRate * Scale * Dt);
		}
		if (TargetPullPx.SizeSquared() < RestEpsilon * RestEpsilon)
		{
			TargetPullPx = FVector2f::ZeroVector;
		}
		TargetPress = bIsPressed ? 1.0f : 0.0f;

		StepSpring1D(PullOffsetPx.X, PullVelocity.X, TargetPullPx.X, Omega, BaseZeta, Dt);
		StepSpring1D(PullOffsetPx.Y, PullVelocity.Y, TargetPullPx.Y, Omega, BaseZeta, Dt);
		StepSpring1D(PressValue, PressVelocity, TargetPress, Omega, BaseZeta, Dt);
		PressValue = FMath::Clamp(PressValue, -0.5f, 1.5f);
	}
	else
	{
		// Micro interactions disabled: snap the physical channels to rest.
		TargetPullPx = FVector2f::ZeroVector;
		PullOffsetPx = FVector2f::ZeroVector;
		PullVelocity = FVector2f::ZeroVector;
		TargetPress = 0.0f;
		PressValue = 0.0f;
		PressVelocity = 0.0f;
	}

	// Hover: exponential approach.
	const float HoverTarget = bIsHovered ? 1.0f : 0.0f;
	HoverAlpha += (HoverTarget - HoverAlpha) * (1.0f - FMath::Exp(-10.0f * Scale * Dt));
	if (FMath::Abs(HoverTarget - HoverAlpha) < RestEpsilon)
	{
		HoverAlpha = HoverTarget;
	}

	// Click glow: held while pressed, exponential decay afterwards.
	if (!bIsPressed && GlowAlpha > 0.0f)
	{
		GlowAlpha *= FMath::Exp(-5.5f * Scale * Dt);
		if (GlowAlpha < 0.002f)
		{
			GlowAlpha = 0.0f;
		}
	}

	const bool bAtRest = IsAtRest();
	if (bAtRest)
	{
		PullOffsetPx = TargetPullPx;
		PullVelocity = FVector2f::ZeroVector;
		PressValue = TargetPress;
		PressVelocity = 0.0f;
	}
	return !bAtRest;
}

bool FLiquidGlassSpringState::IsAtRest() const
{
	const bool bPullRest = (PullOffsetPx - TargetPullPx).SizeSquared() < RestEpsilon * RestEpsilon
		&& PullVelocity.SizeSquared() < FMath::Square(RestEpsilon * VelocityRestScale)
		&& TargetPullPx.IsZero();
	const bool bPressRest = FMath::Abs(PressValue - TargetPress) < RestEpsilon
		&& FMath::Abs(PressVelocity) < RestEpsilon * VelocityRestScale;
	const bool bHoverRest = FMath::Abs(HoverAlpha - (bIsHovered ? 1.0f : 0.0f)) < RestEpsilon;
	const bool bGlowRest = bIsPressed || GlowAlpha <= 0.0f;
	return bPullRest && bPressRest && bHoverRest && bGlowRest;
}

void FLiquidGlassSpringState::Reset()
{
	const bool bHovered = bIsHovered;
	*this = FLiquidGlassSpringState();
	bIsHovered = bHovered;
	HoverAlpha = bHovered ? 1.0f : 0.0f;
}

void FLiquidGlassSpringState::ComputeShaderDeform(FVector4f& OutDeformInvMat, FVector2f& OutPullShiftPx, float NodeDiagonalPx) const
{
	const float MaxPull = ComputeMaxPullPx(NodeDiagonalPx);
	const float Length = PullOffsetPx.Size();
	const FVector2f Dir = Length > 1e-4f ? PullOffsetPx / Length : FVector2f(1.0f, 0.0f);

	// Axial stretch with area preserving perpendicular squash, plus the press scale.
	const float Stretch = FMath::Min(StretchMax, (Length / FMath::Max(MaxPull, 1.0f)) * StretchMax);
	const float ScaleParallel = 1.0f + Stretch;
	const float ScalePerpendicular = 1.0f / ScaleParallel;
	const float PressScale = FMath::Lerp(1.0f, PressScaleMin, PressValue);

	// M^-1 = R diag(1 / (sPar * sPress), 1 / (sPerp * sPress)) R^T
	const float InvParallel = 1.0f / (ScaleParallel * PressScale);
	const float InvPerpendicular = 1.0f / (ScalePerpendicular * PressScale);
	const float M00 = InvParallel * Dir.X * Dir.X + InvPerpendicular * Dir.Y * Dir.Y;
	const float M01 = (InvParallel - InvPerpendicular) * Dir.X * Dir.Y;
	const float M11 = InvParallel * Dir.Y * Dir.Y + InvPerpendicular * Dir.X * Dir.X;

	OutDeformInvMat = FVector4f(M00, M01, M01, M11);
	OutPullShiftPx = PullOffsetPx;
}
