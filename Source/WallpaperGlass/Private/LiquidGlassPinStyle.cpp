#include "LiquidGlassPinStyle.h"

#include "EdGraph/EdGraphPin.h"
#include "Engine/Texture2D.h"
#include "Framework/Application/SlateApplication.h"
#include "LiquidGlassGraphHooks.h"
#include "Misc/App.h"
#include "RHI.h"
#include "Styling/AppStyle.h"
#include "Styling/SlateStyleRegistry.h"
#include "WallpaperGlassSettings.h"

namespace
{
	float SmoothStep(float Edge0, float Edge1, float Value)
	{
		const float T = FMath::Clamp((Value - Edge0) / FMath::Max(Edge1 - Edge0, 1e-5f), 0.0f, 1.0f);
		return T * T * (3.0f - 2.0f * T);
	}

	float SignedDistanceToSegment(const FVector2f& P, const FVector2f& A, const FVector2f& B)
	{
		const FVector2f PA = P - A;
		const FVector2f BA = B - A;
		const float H = FMath::Clamp(FVector2f::DotProduct(PA, BA) / FMath::Max(BA.SizeSquared(), 1e-6f), 0.0f, 1.0f);
		return (PA - BA * H).Size();
	}

	/** 2D convex polygon signed distance (< 0 inside, > 0 outside). Vertices in CCW or CW loop. */
	float SignedDistanceConvexPolygon(const FVector2f& P, TConstArrayView<FVector2f> Verts)
	{
		const int32 Num = Verts.Num();
		float MinDistSq = MAX_FLT;
		float Sign = 1.0f;
		for (int32 i = 0, j = Num - 1; i < Num; j = i++)
		{
			const FVector2f E = Verts[j] - Verts[i];
			const FVector2f W = P - Verts[i];
			const float T = FMath::Clamp(FVector2f::DotProduct(W, E) / FMath::Max(E.SizeSquared(), 1e-6f), 0.0f, 1.0f);
			const FVector2f B = W - E * T;
			MinDistSq = FMath::Min(MinDistSq, B.SizeSquared());

			const bool bCond0 = P.Y >= Verts[i].Y;
			const bool bCond1 = P.Y < Verts[j].Y;
			const bool bCond2 = (E.X * W.Y > E.Y * W.X);
			if ((bCond0 && bCond1 && bCond2) || (!bCond0 && !bCond1 && !bCond2))
			{
				Sign = -Sign;
			}
		}
		return Sign * FMath::Sqrt(MinDistSq);
	}

	FColor PackLinearGrayAlpha(float Luminance, float Alpha, float BlueTintBoost = 0.0f)
	{
		const float L = FMath::Clamp(Luminance, 0.0f, 1.0f);
		const float B = FMath::Clamp(L + BlueTintBoost, 0.0f, 1.0f);
		const float A = FMath::Clamp(Alpha, 0.0f, 1.0f);
		return FColor(
			static_cast<uint8>(FMath::RoundToInt(L * 255.0f)),
			static_cast<uint8>(FMath::RoundToInt(FMath::Clamp(L + BlueTintBoost * 0.45f, 0.0f, 1.0f) * 255.0f)),
			static_cast<uint8>(FMath::RoundToInt(B * 255.0f)),
			static_cast<uint8>(FMath::RoundToInt(A * 255.0f)));
	}

	TStrongObjectPtr<UTexture2D> BuildProceduralTexture(
		int32 Size,
		TFunctionRef<FColor(const FVector2f& /*NormUV_0_1*/)> PixelGenerator)
	{
		TArray<FColor> Pixels;
		Pixels.SetNumUninitialized(Size * Size);
		const float InvSize = 1.0f / static_cast<float>(Size);
		for (int32 Y = 0; Y < Size; ++Y)
		{
			for (int32 X = 0; X < Size; ++X)
			{
				const FVector2f UV((static_cast<float>(X) + 0.5f) * InvSize, (static_cast<float>(Y) + 0.5f) * InvSize);
				Pixels[Y * Size + X] = PixelGenerator(UV);
			}
		}

		const TConstArrayView64<uint8> RawBytes(
			reinterpret_cast<const uint8*>(Pixels.GetData()),
			static_cast<int64>(Pixels.Num()) * static_cast<int64>(sizeof(FColor)));
		UTexture2D* Tex = UTexture2D::CreateTransient(Size, Size, PF_B8G8R8A8, NAME_None, RawBytes);
		if (!Tex)
		{
			return TStrongObjectPtr<UTexture2D>();
		}
		Tex->SetFlags(RF_Transient);
		Tex->SRGB = true;
		Tex->Filter = TF_Bilinear;
		Tex->AddressX = TA_Clamp;
		Tex->AddressY = TA_Clamp;
		if (!GUsingNullRHI && FApp::CanEverRender())
		{
			Tex->UpdateResource();
		}
		return TStrongObjectPtr<UTexture2D>(Tex);
	}

	/** Evaluates circular glass bead optics (optionally with Variant-A right directional micro-chevron). */
	FColor ShadeGlassBeadPixel(const FVector2f& UV, bool bConnected, bool bVariantA)
	{
		// Variant A brush is 15x11 Slate units: map into aspect-true space so the bead stays perfectly round!
		const FVector2f Aspect(bVariantA ? (15.0f / 11.0f) : 1.0f, 1.0f);
		const FVector2f Center(bVariantA ? 0.52f : 0.50f, 0.50f);
		const FVector2f P = (UV - Center) * Aspect;

		const float Radius = 0.39f;
		const float Dist = P.Size();
		const float SdfBead = Dist - Radius;
		const float AA = 0.024f;
		const float BeadMask = 1.0f - SmoothStep(-AA, AA, SdfBead);

		// Optional Variant-A right-pointing crystal chevron tip
		float TipMask = 0.0f;
		float TipLum = 0.85f;
		if (bVariantA)
		{
			const FVector2f TipA(0.44f, -0.17f);
			const FVector2f TipApex(0.60f, 0.0f);
			const FVector2f TipB(0.44f, 0.17f);
			const float SegDist = FMath::Min(
				SignedDistanceToSegment(P, TipA, TipApex),
				SignedDistanceToSegment(P, TipApex, TipB));
			TipMask = (1.0f - SmoothStep(0.032f, 0.062f, SegDist)) * SmoothStep(Radius - 0.02f, Radius + 0.03f, Dist);
			TipLum = bConnected ? 0.94f : 0.78f;
		}

		if (BeadMask <= 0.001f && TipMask <= 0.001f)
		{
			return FColor(0, 0, 0, 0);
		}

		const FVector2f Normal = Dist > 1e-4f ? (P / Dist) : FVector2f(-0.55f, -0.83f);
		const FVector2f KeyDir(-0.60f, -0.80f);
		const float KeyLight = FMath::Clamp(FVector2f::DotProduct(Normal, KeyDir), 0.0f, 1.0f);
		const float FillLight = FMath::Clamp(FVector2f::DotProduct(Normal, -KeyDir), 0.0f, 1.0f);

		const float NormR = FMath::Clamp(Dist / Radius, 0.0f, 1.2f);
		// Top-left crisp specular glint
		const float SpecDist = (P - FVector2f(-0.145f, -0.155f)).Size();
		const float SpecGlint = FMath::Exp(-FMath::Square(SpecDist / 0.075f));

		float Lum = 0.0f;
		float Alpha = 0.0f;

		if (bConnected)
		{
			// Connected: luminous core + dark refractive trough + asymmetric dual-light rim + top-left catchlight
			const float CoreGlow = FMath::Exp(-FMath::Square(NormR / 0.56f));
			const float DarkRing = FMath::Exp(-FMath::Square((NormR - 0.72f) / 0.14f));
			const float RimBand = SmoothStep(0.76f, 0.96f, NormR);
			const float RimLit = 0.52f + 0.48f * KeyLight + 0.22f * FillLight * FillLight;

			Lum = 0.42f + 0.56f * CoreGlow - 0.24f * DarkRing + RimBand * RimLit * 0.42f + SpecGlint * 0.55f;
			Alpha = BeadMask * FMath::Clamp(0.84f + 0.16f * CoreGlow + 0.12f * RimBand, 0.0f, 1.0f);
		}
		else
		{
			// Disconnected: hollow clear glass ring + soft inner caustic + top-left catchlight
			const float OuterRing = SmoothStep(0.62f, 0.80f, NormR);
			const float InnerCaustic = FMath::Exp(-FMath::Square((NormR - 0.63f) / 0.09f));
			const float RimLit = 0.50f + 0.50f * KeyLight + 0.24f * FillLight;

			Lum = 0.35f + OuterRing * RimLit * 0.58f + InnerCaustic * 0.30f + SpecGlint * 0.65f;
			const float CavityAlpha = 0.14f + 0.28f * SpecGlint;
			const float RingAlpha = FMath::Clamp(OuterRing * 0.92f + InnerCaustic * 0.35f, 0.0f, 0.96f);
			Alpha = BeadMask * FMath::Max(CavityAlpha, RingAlpha);
		}

		if (TipMask > 0.001f)
		{
			const float OutA = FMath::Clamp(Alpha + TipMask * (bConnected ? 0.88f : 0.68f) * (1.0f - Alpha), 0.0f, 1.0f);
			Lum = (Lum * Alpha + TipLum * TipMask * (1.0f - Alpha)) / FMath::Max(OutA, 1e-4f);
			Alpha = OutA;
		}

		return PackLinearGrayAlpha(Lum, Alpha, SpecGlint * 0.08f);
	}

	/** Evaluates rounded-edge glass execution chevron micro-bead (12x16 aspect). */
	FColor ShadeGlassExecPixel(const FVector2f& UV, bool bConnected)
	{
		// Map into aspect-aware centered coordinates: X in [-0.375, 0.375], Y in [-0.5, 0.5]
		const FVector2f P((UV.X - 0.5f) * (12.0f / 16.0f), UV.Y - 0.5f);

		// Rounded pentagon arrow vertices (inset so rounding radius 0.075 fits cleanly inside the quad)
		const FVector2f Verts[5] = {
			FVector2f(-0.22f, -0.27f),
			FVector2f( 0.01f, -0.27f),
			FVector2f( 0.23f,  0.00f),
			FVector2f( 0.01f,  0.27f),
			FVector2f(-0.22f,  0.27f)
		};
		const float CornerRound = 0.072f;
		const float Sdf = SignedDistanceConvexPolygon(P, Verts) - CornerRound;
		const float AA = 0.022f;
		const float Mask = 1.0f - SmoothStep(-AA, AA, Sdf);
		if (Mask <= 0.001f)
		{
			return FColor(0, 0, 0, 0);
		}

		const float EdgeDepth = FMath::Max(-Sdf, 0.0f);
		const float SpecGlint = FMath::Exp(-FMath::Square((P - FVector2f(-0.12f, -0.18f)).Size() / 0.085f));
		const float TopLeftBias = FMath::Clamp(0.55f - P.X * 0.8f - P.Y * 0.9f, 0.0f, 1.0f);

		float Lum = 0.0f;
		float Alpha = 0.0f;
		if (bConnected)
		{
			const float Core = SmoothStep(0.03f, 0.16f, EdgeDepth);
			const float Trough = FMath::Exp(-FMath::Square((EdgeDepth - 0.055f) / 0.028f));
			const float Bevel = FMath::Exp(-EdgeDepth / 0.045f);
			Lum = 0.52f + 0.44f * Core - 0.20f * Trough + Bevel * (0.20f + 0.35f * TopLeftBias) + SpecGlint * 0.45f;
			Alpha = Mask * FMath::Clamp(0.86f + 0.14f * Core, 0.0f, 1.0f);
		}
		else
		{
			const float Rim = 1.0f - SmoothStep(0.045f, 0.115f, EdgeDepth);
			const float Caustic = FMath::Exp(-FMath::Square((EdgeDepth - 0.085f) / 0.028f));
			Lum = 0.44f + Rim * (0.30f + 0.30f * TopLeftBias) + Caustic * 0.25f + SpecGlint * 0.55f;
			Alpha = Mask * FMath::Max(0.14f + 0.26f * SpecGlint, FMath::Clamp(Rim * 0.92f + Caustic * 0.25f, 0.0f, 0.95f));
		}

		return PackLinearGrayAlpha(Lum, Alpha, SpecGlint * 0.06f);
	}

	/** Soft cool-white translucent hover veil (peak alpha ~0.08 -> 20/255), eliminating UE's muddy gray hover box. */
	FColor ShadePinHoverClearPixel(const FVector2f& UV)
	{
		// Soft horizontal fade + rounded vertical capsule falloff
		const float HorizFade = SmoothStep(0.0f, 0.16f, UV.X) * (1.0f - SmoothStep(0.72f, 1.0f, UV.X));
		const float VertDist = FMath::Abs(UV.Y - 0.5f) * 2.0f;
		const float VertFade = 1.0f - SmoothStep(0.45f, 1.0f, VertDist);
		const float TopSheen = FMath::Exp(-FMath::Square((UV.Y - 0.22f) / 0.22f)) * 0.25f;
		const float Alpha = FMath::Clamp((HorizFade * VertFade) * (0.065f + 0.015f * TopSheen), 0.0f, 0.08f);
		return FColor(245, 250, 255, static_cast<uint8>(FMath::RoundToInt(Alpha * 255.0f)));
	}
}

// ============================================================================
// FLiquidGlassPinFactory
// ============================================================================

TSharedPtr<SGraphPin> FLiquidGlassPinFactory::CreatePin(UEdGraphPin* InPin) const
{
	if (InPin)
	{
		if (UEdGraphNode* OwningNode = InPin->GetOwningNodeUnchecked())
		{
			// CreatePin runs only when SGraphNode::CreatePinWidgets constructs or rebuilds node widgets
			// (never during OnPaint). Always schedule a coalesced one-shot pass so nodes created after
			// OnAssetOpenedInEditor or rebuilt in place via UpdateGraphNode() receive glass automatically.
			FLiquidGlassGraphHooks::Get().NotifyGraphActive(OwningNode->GetGraph());
		}
	}
	// Return nullptr so K2 value editors (Bool/Color/Vector/Num/String) and MaterialEditor inline pins stay 100% native.
	return nullptr;
}

// ============================================================================
// FLiquidGlassPinStyle
// ============================================================================

FLiquidGlassPinStyle& FLiquidGlassPinStyle::Get()
{
	static FLiquidGlassPinStyle Instance;
	return Instance;
}

bool FLiquidGlassPinStyle::IsStyleAvailable()
{
	return FSlateApplication::IsInitialized()
		&& FSlateStyleRegistry::FindSlateStyle(FAppStyle::GetAppStyleSetName()) != nullptr;
}

void FLiquidGlassPinStyle::StartupPostEngineInit()
{
	if (bInitialized || IsRunningCommandlet())
	{
		return;
	}
	bInitialized = true;

	SettingsChangedHandle = UWallpaperGlassSettings::OnSettingsChanged().AddRaw(
		this, &FLiquidGlassPinStyle::RefreshFromSettings);
	RefreshFromSettings();
}

void FLiquidGlassPinStyle::Shutdown()
{
	if (SettingsChangedHandle.IsValid())
	{
		UWallpaperGlassSettings::OnSettingsChanged().Remove(SettingsChangedHandle);
		SettingsChangedHandle.Reset();
	}

	RestoreOriginalBrushes();
	OriginalBrushes.Empty();

	BeadConnectedTex.Reset();
	BeadDisconnectedTex.Reset();
	BeadConnectedVarATex.Reset();
	BeadDisconnectedVarATex.Reset();
	ExecConnectedTex.Reset();
	ExecDisconnectedTex.Reset();
	PinHoverClearTex.Reset();

	bInitialized = false;
}

void FLiquidGlassPinStyle::CaptureOriginalBrushesIfNeeded()
{
	if (OriginalBrushes.Num() > 0 || !IsStyleAvailable())
	{
		return;
	}

	static const FName TargetBrushNames[] = {
		TEXT("Graph.Pin.Connected"),
		TEXT("Graph.Pin.Disconnected"),
		TEXT("Graph.Pin.Connected_VarA"),
		TEXT("Graph.Pin.Disconnected_VarA"),
		TEXT("Graph.ExecPin.Connected"),
		TEXT("Graph.ExecPin.Disconnected"),
		TEXT("Graph.ExecPin.ConnectedHovered"),
		TEXT("Graph.ExecPin.DisconnectedHovered"),
		TEXT("Graph.Pin.BackgroundHovered")
	};

	const ISlateStyle& AppStyle = FAppStyle::Get();
	const FSlateBrush* DefaultBrush = AppStyle.GetDefaultBrush();
	for (const FName& Name : TargetBrushNames)
	{
		const FSlateBrush* Existing = AppStyle.GetBrush(Name);
		if (Existing && Existing != DefaultBrush)
		{
			OriginalBrushes.Add({ Name, *Existing });
		}
	}
}

bool FLiquidGlassPinStyle::EnsureProceduralTextures()
{
	if (!BeadConnectedTex.IsValid())
	{
		BeadConnectedTex = BuildProceduralTexture(TextureSize, [](const FVector2f& UV)
		{
			return ShadeGlassBeadPixel(UV, /*bConnected=*/true, /*bVariantA=*/false);
		});
	}
	if (!BeadDisconnectedTex.IsValid())
	{
		BeadDisconnectedTex = BuildProceduralTexture(TextureSize, [](const FVector2f& UV)
		{
			return ShadeGlassBeadPixel(UV, /*bConnected=*/false, /*bVariantA=*/false);
		});
	}
	if (!BeadConnectedVarATex.IsValid())
	{
		BeadConnectedVarATex = BuildProceduralTexture(TextureSize, [](const FVector2f& UV)
		{
			return ShadeGlassBeadPixel(UV, /*bConnected=*/true, /*bVariantA=*/true);
		});
	}
	if (!BeadDisconnectedVarATex.IsValid())
	{
		BeadDisconnectedVarATex = BuildProceduralTexture(TextureSize, [](const FVector2f& UV)
		{
			return ShadeGlassBeadPixel(UV, /*bConnected=*/false, /*bVariantA=*/true);
		});
	}
	if (!ExecConnectedTex.IsValid())
	{
		ExecConnectedTex = BuildProceduralTexture(TextureSize, [](const FVector2f& UV)
		{
			return ShadeGlassExecPixel(UV, /*bConnected=*/true);
		});
	}
	if (!ExecDisconnectedTex.IsValid())
	{
		ExecDisconnectedTex = BuildProceduralTexture(TextureSize, [](const FVector2f& UV)
		{
			return ShadeGlassExecPixel(UV, /*bConnected=*/false);
		});
	}
	if (!PinHoverClearTex.IsValid())
	{
		PinHoverClearTex = BuildProceduralTexture(TextureSize, [](const FVector2f& UV)
		{
			return ShadePinHoverClearPixel(UV);
		});
	}

	return BeadConnectedTex.IsValid()
		&& BeadDisconnectedTex.IsValid()
		&& BeadConnectedVarATex.IsValid()
		&& BeadDisconnectedVarATex.IsValid()
		&& ExecConnectedTex.IsValid()
		&& ExecDisconnectedTex.IsValid()
		&& PinHoverClearTex.IsValid();
}

void FLiquidGlassPinStyle::ReplaceBrushInPlace(FName BrushName, UTexture2D* Texture, const FLinearColor& Tint)
{
	if (!Texture || !IsStyleAvailable())
	{
		return;
	}
	const FBackedUpBrush* BackedUp = OriginalBrushes.FindByPredicate([BrushName](const FBackedUpBrush& Item)
	{
		return Item.BrushName == BrushName;
	});
	if (!BackedUp)
	{
		return;
	}

	FSlateBrush& Target = *const_cast<FSlateBrush*>(FAppStyle::Get().GetBrush(BrushName));
	FSlateBrush Replacement;
	Replacement.SetResourceObject(Texture);
	Replacement.SetImageSize(BackedUp->Original.ImageSize);
	Replacement.DrawAs = ESlateBrushDrawType::Image;
	Replacement.Tiling = ESlateBrushTileType::NoTile;
	Replacement.TintColor = Tint;
	Target = Replacement;
}

void FLiquidGlassPinStyle::ApplyGlassBrushes()
{
	if (!IsStyleAvailable())
	{
		return;
	}
	CaptureOriginalBrushesIfNeeded();
	if (OriginalBrushes.IsEmpty() || !EnsureProceduralTextures())
	{
		return;
	}

	ReplaceBrushInPlace(TEXT("Graph.Pin.Connected"), BeadConnectedTex.Get());
	ReplaceBrushInPlace(TEXT("Graph.Pin.Disconnected"), BeadDisconnectedTex.Get());
	ReplaceBrushInPlace(TEXT("Graph.Pin.Connected_VarA"), BeadConnectedVarATex.Get());
	ReplaceBrushInPlace(TEXT("Graph.Pin.Disconnected_VarA"), BeadDisconnectedVarATex.Get());
	ReplaceBrushInPlace(TEXT("Graph.ExecPin.Connected"), ExecConnectedTex.Get());
	ReplaceBrushInPlace(TEXT("Graph.ExecPin.Disconnected"), ExecDisconnectedTex.Get());
	ReplaceBrushInPlace(TEXT("Graph.ExecPin.ConnectedHovered"), ExecConnectedTex.Get(), FLinearColor(1.0f, 1.0f, 1.0f, 1.0f));
	ReplaceBrushInPlace(TEXT("Graph.ExecPin.DisconnectedHovered"), ExecDisconnectedTex.Get(), FLinearColor(1.0f, 1.0f, 1.0f, 1.0f));
	ReplaceBrushInPlace(TEXT("Graph.Pin.BackgroundHovered"), PinHoverClearTex.Get());

	bApplied = true;
	FSlateApplication::Get().InvalidateAllWidgets(false);
}

void FLiquidGlassPinStyle::RestoreOriginalBrushes()
{
	if (!bApplied)
	{
		return;
	}

	if (IsStyleAvailable())
	{
		for (const FBackedUpBrush& Entry : OriginalBrushes)
		{
			FSlateBrush& Target = *const_cast<FSlateBrush*>(FAppStyle::Get().GetBrush(Entry.BrushName));
			Target = Entry.Original;
		}
		FSlateApplication::Get().InvalidateAllWidgets(false);
	}
	bApplied = false;
}

void FLiquidGlassPinStyle::RefreshFromSettings()
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	if (Settings->bEnabled && Settings->bEnableGlassPins)
	{
		const bool bBrushesIntact = bApplied
			&& BeadConnectedTex.IsValid()
			&& IsStyleAvailable()
			&& FAppStyle::Get().GetBrush(TEXT("Graph.Pin.Connected"))->GetResourceObject() == BeadConnectedTex.Get();
		if (!bBrushesIntact)
		{
			ApplyGlassBrushes();
		}
	}
	else
	{
		RestoreOriginalBrushes();
	}
}
