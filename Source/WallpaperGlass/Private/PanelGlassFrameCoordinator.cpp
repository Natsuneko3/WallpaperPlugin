#include "PanelGlassFrameCoordinator.h"

#include "CoreGlobals.h"
#include "Engine/Texture.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Framework/Application/SlateApplication.h"
#include "LiquidGlassLOD.h"
#include "Materials/MaterialInterface.h"
#include "MediaTexture.h"
#include "Rendering/DrawElements.h"
#include "SGraphPanel.h"
#include "Styling/AppStyle.h"
#include "Styling/SlateTypes.h"
#include "TextureResource.h"
#include "WallpaperGlassSettings.h"
#include "Widgets/SWidget.h"
#include "Widgets/SWindow.h"

namespace
{
	struct FWallpaperSource
	{
		UTexture* Texture = nullptr;
		FLinearColor Tint = FLinearColor::White;
	};

	FWallpaperSource FindWallpaperSource(const SWindow* Window)
	{
		FWallpaperSource Source;
		if (!Window || !FSlateApplication::IsInitialized())
		{
			return Source;
		}
		// SWindow stretches its background over the entire window overlay (not the client rect).
		const FWindowStyle& WindowStyle = FAppStyle::Get().GetWidgetStyle<FWindowStyle>(TEXT("Window"));
		const FSlateBrush& Background = Window->GetParentWindow().IsValid()
			? WindowStyle.ChildBackgroundBrush : WindowStyle.BackgroundBrush;
		Source.Texture = Cast<UTexture>(Background.GetResourceObject());
		if (UMaterialInterface* Wallpaper = Cast<UMaterialInterface>(Background.GetResourceObject()))
		{
			Wallpaper->GetTextureParameterValue(FMaterialParameterInfo(TEXT("Texture")), Source.Texture);
		}
		Source.Tint = Background.TintColor.GetSpecifiedColor() * WindowStyle.BackgroundColor.GetSpecifiedColor();
		return Source;
	}

	void FillParamsFromSettings(FGlassGlobalRenderParams& Params, const UWallpaperGlassSettings& Settings, float PixelsPerSlateUnit)
	{
		Params.AbsorptionColor = Settings.AbsorptionColor;
		Params.AbsorptionColor.A = 1.0f;
		Params.InnerGlowColor = FLinearColor(0.25f, 0.62f, 1.0f, 1.0f);
		Params.RefractionPx = FMath::Clamp(Settings.Refraction, 0.0f, 20.0f);
		Params.EdgeWidthPx = FMath::Clamp(Settings.EdgeWidth, 1.0f, 40.0f);
		Params.ChromaticDispersion = FMath::Clamp(Settings.ChromaticDispersion, 0.0f, 2.0f);
		Params.DispersionMaxPx = 7.0f;
		Params.BlurStrength = Settings.BlurRadius > 0.0f ? FMath::Clamp(Settings.GaussianStrength, 0.0f, 1.0f) : 0.0f;
		// BlurRadius 24 (the legacy default) maps to the reference 1.75 Dual-Kawase offset.
		Params.DualKawaseOffset = FMath::Clamp(0.5f + Settings.BlurRadius * (1.25f / 24.0f), 0.25f, 3.0f);
		Params.BevelHighlightStrength = FMath::Clamp(Settings.HighlightStrength, 0.0f, 2.0f);
		// Quad inflation of the shadow is expressed in window pixels; optics scale with zoom in the shader.
		Params.ShadowSpreadPx = 18.0f * PixelsPerSlateUnit;
		Params.ShadowOpacity = 0.34f;
		Params.SquircleExponent = 4.2f;
		Params.GlowRadiusNorm = 0.42f;
		Params.GlowStrength = Settings.bShowUndistortedVideo ? 0.0f : 0.55f;
		Params.BorderBeamIntensity = Settings.bShowUndistortedVideo ? 0.0f : FMath::Clamp(Settings.BorderBeamIntensity, 0.0f, 2.0f);
		Params.BorderBeamBloomSpreadPx = FMath::Clamp(Settings.BorderBeamBloomSpreadPx, 0.0f, 28.0f);
		Params.BorderBeamPalette = static_cast<uint8>(Settings.BorderBeamPalette);
		Params.bDiagnosticUndistorted = Settings.bShowUndistortedVideo;
	}
}

// ---------------------------------------------------------------------------
// FPanelBorderBeamState
// ---------------------------------------------------------------------------

float FPanelBorderBeamState::ComputePointToRectDistancePx(const FVector2f& PointPx, const FVector2f& RectMinPx, const FVector2f& RectSizePx)
{
	const FVector2f RectMaxPx = RectMinPx + FVector2f(FMath::Max(RectSizePx.X, 0.0f), FMath::Max(RectSizePx.Y, 0.0f));
	const float Dx = FMath::Max(FMath::Max(RectMinPx.X - PointPx.X, 0.0f), PointPx.X - RectMaxPx.X);
	const float Dy = FMath::Max(FMath::Max(RectMinPx.Y - PointPx.Y, 0.0f), PointPx.Y - RectMaxPx.Y);
	return FMath::Sqrt(Dx * Dx + Dy * Dy);
}

float FPanelBorderBeamState::ComputeProximityAlpha(float DistPx, float ProximityRadiusPx)
{
	if (DistPx <= 0.0f)
	{
		return 1.0f;
	}
	if (ProximityRadiusPx <= UE_SMALL_NUMBER || DistPx >= ProximityRadiusPx)
	{
		return 0.0f;
	}
	const float T = FMath::Clamp(1.0f - DistPx / ProximityRadiusPx, 0.0f, 1.0f);
	return T * T * (3.0f - 2.0f * T);
}

void FPanelBorderBeamState::BeginPaintPass()
{
	++PaintPassSerial;

	for (auto It = NodeAlphas.CreateIterator(); It; ++It)
	{
		FNodeBeamEntry& Entry = It.Value();
		if (PaintPassSerial >= Entry.LastSeenPass + UnseenPassGrace)
		{
			Entry.bHovered = false;
			Entry.bSelected = false;
			Entry.TargetAlpha = 0.0f;
		}
	}

	for (auto It = PaintedNodeBounds.CreateIterator(); It; ++It)
	{
		if (PaintPassSerial >= It.Value().LastSeenPass + UnseenPassGrace)
		{
			It.RemoveCurrent();
		}
	}
}

bool FPanelBorderBeamState::HasAnyOrbitNode() const
{
	for (const TPair<const void*, FNodeBeamEntry>& Pair : NodeAlphas)
	{
		if (Pair.Value.bHovered || Pair.Value.bSelected)
		{
			return true;
		}
	}
	return false;
}

bool FPanelBorderBeamState::Step(float DeltaTime, EGlassTempo Tempo, float RotationPeriodSeconds, bool bOrbitActive)
{
	const float Dt = FMath::Clamp(DeltaTime, 0.0f, MaxStepSeconds);
	const float Scale = FLiquidGlassSpringState::GetTempoScale(Tempo);

	if (bHasMouse && Dt > 0.0f)
	{
		const float MouseStep = 1.0f - FMath::Exp(-MouseDampingRate * Scale * Dt);
		SmoothedMouseWindowPx += (TargetMouseWindowPx - SmoothedMouseWindowPx) * MouseStep;
	}
	if (bHasMouse && (TargetMouseWindowPx - SmoothedMouseWindowPx).SizeSquared() < MouseRestEpsilon * MouseRestEpsilon)
	{
		SmoothedMouseWindowPx = TargetMouseWindowPx;
	}

	for (auto It = NodeAlphas.CreateIterator(); It; ++It)
	{
		FNodeBeamEntry& Entry = It.Value();
		if (Dt > 0.0f)
		{
			const float Rate = (Entry.TargetAlpha > Entry.CurrentAlpha) ? AlphaRiseRate : AlphaFallRate;
			const float AlphaStep = 1.0f - FMath::Exp(-Rate * Scale * Dt);
			Entry.CurrentAlpha += (Entry.TargetAlpha - Entry.CurrentAlpha) * AlphaStep;
		}
		if (FMath::Abs(Entry.TargetAlpha - Entry.CurrentAlpha) < RestEpsilon)
		{
			Entry.CurrentAlpha = Entry.TargetAlpha;
		}
		if (!Entry.bHovered && !Entry.bSelected && Entry.CurrentAlpha <= 0.0f && Entry.TargetAlpha <= 0.0f)
		{
			It.RemoveCurrent();
		}
	}

	if (bOrbitActive && Dt > 0.0f)
	{
		const float SafePeriod = FMath::Clamp(RotationPeriodSeconds, 0.6f, 12.0f);
		OrbitPhaseRad = FMath::Fmod(OrbitPhaseRad + (UE_TWO_PI / SafePeriod) * Dt, UE_TWO_PI);
		if (OrbitPhaseRad < 0.0f)
		{
			OrbitPhaseRad += UE_TWO_PI;
		}
		HuePhaseCycles = FMath::Frac(HuePhaseCycles + (1.0f / (SafePeriod * HueToOrbitRatio)) * Dt);
	}

	return bOrbitActive || !IsDampingAtRest();
}

bool FPanelBorderBeamState::IsDampingAtRest() const
{
	const bool bAnyNodeActive = NodeAlphas.Num() > 0;
	if (bAnyNodeActive && bHasMouse
		&& (TargetMouseWindowPx - SmoothedMouseWindowPx).SizeSquared() >= MouseRestEpsilon * MouseRestEpsilon)
	{
		return false;
	}
	for (const TPair<const void*, FNodeBeamEntry>& Pair : NodeAlphas)
	{
		if (FMath::Abs(Pair.Value.TargetAlpha - Pair.Value.CurrentAlpha) >= RestEpsilon)
		{
			return false;
		}
	}
	return true;
}

void FPanelBorderBeamState::Reset()
{
	bHasMouse = false;
	NodeAlphas.Reset();
	PaintedNodeBounds.Reset();
}

FPanelGlassRecord::FPanelGlassRecord()
	: State(MakeShared<FPanelGlassRenderState, ESPMode::ThreadSafe>())
	, Capture(MakeShared<FPanelGlassCaptureDrawer, ESPMode::ThreadSafe>(State))
	, Batch(MakeShared<FPanelGlassBatchDrawer, ESPMode::ThreadSafe>(State))
{
}

FPanelGlassRecord::~FPanelGlassRecord()
{
	LiquidGlassRender::DeferredReleaseDrawer(StaticCastSharedPtr<ICustomSlateElement>(MoveTemp(Capture)));
	LiquidGlassRender::DeferredReleaseDrawer(StaticCastSharedPtr<ICustomSlateElement>(MoveTemp(Batch)));
}

FPanelGlassFrameCoordinator& FPanelGlassFrameCoordinator::Get()
{
	static FPanelGlassFrameCoordinator Instance;
	return Instance;
}

FPanelGlassRecord* FPanelGlassFrameCoordinator::FindRecordMutable(const UEdGraph* GraphObj, const FSlateWindowElementList& Elements)
{
	for (const TUniquePtr<FPanelGlassRecord>& Record : Records)
	{
		if (Record->ElementsKey == &Elements && Record->Graph.Get() == GraphObj)
		{
			return Record.Get();
		}
	}
	return nullptr;
}

const FPanelGlassRecord* FPanelGlassFrameCoordinator::FindRecord(const UEdGraph* GraphObj, const FSlateWindowElementList& Elements) const
{
	return const_cast<FPanelGlassFrameCoordinator*>(this)->FindRecordMutable(GraphObj, Elements);
}

uint8 FPanelGlassFrameCoordinator::GetPanelLOD(const UEdGraph* GraphObj, const FSlateWindowElementList& Elements) const
{
	const FPanelGlassRecord* Record = FindRecord(GraphObj, Elements);
	return Record ? Record->Params.PanelLOD : static_cast<uint8>(EGraphRenderingLOD::DefaultDetail);
}

FPanelGlassRecord* FPanelGlassFrameCoordinator::FindOrCreateRecord(UEdGraph* GraphObj, const FSlateWindowElementList& Elements, SGraphPanel& Panel)
{
	if (FPanelGlassRecord* Existing = FindRecordMutable(GraphObj, Elements))
	{
		Existing->PanelWidget = Panel.AsShared();
		return Existing;
	}
	Prune();
	TUniquePtr<FPanelGlassRecord> Record = MakeUnique<FPanelGlassRecord>();
	Record->Graph = GraphObj;
	Record->ElementsKey = &Elements;
	Record->PanelWidget = Panel.AsShared();
	FPanelGlassRecord* Raw = Record.Get();
	Records.Add(MoveTemp(Record));
	return Raw;
}

FPanelBeamHost* FPanelGlassFrameCoordinator::FindBeamHost(const SWidget* PanelWidget)
{
	if (!PanelWidget)
	{
		return nullptr;
	}
	for (const TUniquePtr<FPanelBeamHost>& Host : PanelBeams)
	{
		if (Host->PanelWidget.Pin().Get() == PanelWidget)
		{
			return Host.Get();
		}
	}
	return nullptr;
}

FPanelBeamHost& FPanelGlassFrameCoordinator::FindOrCreateBeamHost(SGraphPanel& Panel)
{
	if (FPanelBeamHost* Existing = FindBeamHost(&Panel))
	{
		return *Existing;
	}
	TUniquePtr<FPanelBeamHost> Host = MakeUnique<FPanelBeamHost>();
	Host->PanelWidget = Panel.AsShared();
	FPanelBeamHost* Raw = Host.Get();
	PanelBeams.Add(MoveTemp(Host));
	return *Raw;
}

void FPanelGlassFrameCoordinator::PrepareFrameParams(FPanelGlassRecord& Record, FPanelBeamHost& BeamHost, SGraphPanel& Panel,
	const FSlateWindowElementList& Elements, float PixelsPerSlateUnit)
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	const SWindow* Window = Elements.GetPaintWindow();

	Record.PixelsPerSlateUnit = PixelsPerSlateUnit;
	Record.Params = FGlassGlobalRenderParams();
	FillParamsFromSettings(Record.Params, *Settings, PixelsPerSlateUnit);
	Record.Params.PanelLOD = static_cast<uint8>(Panel.GetCurrentLOD());
	Record.Params.BorderBeamMouseWindowPx = BeamHost.Beam.SmoothedMouseWindowPx;
	Record.Params.bBorderBeamMouseValid = BeamHost.Beam.bHasMouse;
	Record.Params.BorderBeamOrbitPhaseRad = BeamHost.Beam.OrbitPhaseRad;
	Record.Params.BorderBeamHuePhase = BeamHost.Beam.HuePhaseCycles;

	// Panel clip rect in window pixels (same space as the node rectangles and Inputs.ElementsMatrix).
	const FSlateRect PanelRect = Panel.GetPaintSpaceGeometry().GetLayoutBoundingRect();
	FIntRect ClipPx(FMath::FloorToInt(PanelRect.Left), FMath::FloorToInt(PanelRect.Top),
		FMath::CeilToInt(PanelRect.Right), FMath::CeilToInt(PanelRect.Bottom));
	FVector2f WindowSizePx = FVector2f::ZeroVector;
	if (Window)
	{
		WindowSizePx = Window->GetWindowGeometryInWindow().GetAbsoluteSize();
		ClipPx.Clip(FIntRect(0, 0, FMath::CeilToInt(WindowSizePx.X), FMath::CeilToInt(WindowSizePx.Y)));
	}
	Record.Params.PanelClipRectPx = ClipPx;
	BeamHost.LastPaintWindow = Window;
	BeamHost.LastClipRectPx = ClipPx;

	// Wallpaper fallback source (pre-blurred wallpaper) and video detection.
	const FWallpaperSource Wallpaper = FindWallpaperSource(Window);
	Record.FallbackTexture.SafeRelease();
	if (Wallpaper.Texture)
	{
		if (const FTextureResource* Resource = Wallpaper.Texture->GetResource())
		{
			Record.FallbackTexture = Resource->TextureRHI;
		}
	}
	const bool bHasFallback = Record.FallbackTexture.IsValid() && WindowSizePx.X > 1.0f && WindowSizePx.Y > 1.0f;
	Record.Params.bEnableBackbufferRefract = Settings->bEnableBackbufferRefraction || !bHasFallback;
	if (!Record.Params.bEnableBackbufferRefract)
	{
		Record.Params.WallpaperUVRect = FVector4f(
			ClipPx.Min.X / WindowSizePx.X, ClipPx.Min.Y / WindowSizePx.Y,
			ClipPx.Width() / WindowSizePx.X, ClipPx.Height() / WindowSizePx.Y);
		// The raw wallpaper has not been through the window tint yet.
		Record.Params.AbsorptionColor *= FLinearColor(Wallpaper.Tint.R, Wallpaper.Tint.G, Wallpaper.Tint.B, 1.0f);
	}
	Record.bVideoWallpaper = Cast<UMediaTexture>(Wallpaper.Texture) != nullptr;

	Record.SelectedNodes.Reset();
	for (const UEdGraphNode* SelectedNode : Panel.GetSelectedGraphNodes())
	{
		Record.SelectedNodes.Add(SelectedNode);
	}
}

FPanelGlassRecord* FPanelGlassFrameCoordinator::BeginNodePaint(SGraphPanel& Panel, FSlateWindowElementList& Elements, float PixelsPerSlateUnit)
{
	UEdGraph* GraphObj = Panel.GetGraphObj();
	if (!GraphObj)
	{
		return nullptr;
	}
	FPanelGlassRecord* Record = FindOrCreateRecord(GraphObj, Elements, Panel);
	FPanelBeamHost& BeamHost = FindOrCreateBeamHost(Panel);
	if (Record->PassFrame != GFrameCounter || Record->bPassConsumed)
	{
		const double NowSeconds = FPlatformTime::Seconds();
		Record->PassFrame = GFrameCounter;
		Record->LastPaintSeconds = NowSeconds;
		Record->bPassConsumed = false;
		Record->bCaptureEmitted = false;
		Record->bBatchEmitted = false;
		Record->bWirePulseThisPass = false;
		Record->NodesThisPass = 0;

		if (BeamHost.LastPaintFrame != GFrameCounter)
		{
			BeamHost.LastPaintFrame = GFrameCounter;
			BeamHost.LastPaintSeconds = NowSeconds;
			BeamHost.Beam.BeginPaintPass();
		}

		PrepareFrameParams(*Record, BeamHost, Panel, Elements, PixelsPerSlateUnit);
		Record->Batch->ResetBatch_GameThread(Record->Params);
		if (Record->bVideoWallpaper)
		{
			EnsureVideoTimer(*Record);
		}
	}
	return Record;
}

void FPanelGlassFrameCoordinator::AppendNode(FPanelGlassRecord& Record, const FGlassNodeDrawData& NodeData)
{
	Record.Batch->AppendNode_GameThread(NodeData);
	++Record.NodesThisPass;
}

float FPanelGlassFrameCoordinator::EvaluateNodeBeamAlpha(
	FPanelGlassRecord& Record,
	const void* SurfaceKey,
	const FVector2f& RectMinPx,
	const FVector2f& RectSizePx,
	float ZoomFactor,
	uint8 NodeLOD,
	bool bHovered,
	bool bSelected)
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	if (!Settings->bEnabled
		|| Settings->bShowUndistortedVideo
		|| Settings->BorderBeamIntensity <= 1e-4f
		|| !LiquidGlassLOD::AllowsBorderBeam(static_cast<int32>(NodeLOD)))
	{
		return 0.0f;
	}

	const TSharedPtr<SWidget> PanelWidget = Record.PanelWidget.Pin();
	FPanelBeamHost* Host = PanelWidget.IsValid() ? FindBeamHost(PanelWidget.Get()) : nullptr;
	if (!Host)
	{
		return 0.0f;
	}

	FPanelBorderBeamState& Beam = Host->Beam;
	FPanelBorderBeamState::FNodeRectCache Cached;
	Cached.SurfaceKey = SurfaceKey;
	Cached.RectMinPx = RectMinPx;
	Cached.RectSizePx = RectSizePx;
	Cached.ZoomFactor = ZoomFactor;
	Cached.LOD = NodeLOD;
	Cached.LastSeenPass = Beam.PaintPassSerial;
	Cached.bHovered = bHovered;
	Cached.bSelected = bSelected;
	Beam.PaintedNodeBounds.Add(SurfaceKey, Cached);

	float TargetAlpha = 0.0f;
	if (bHovered || bSelected)
	{
		TargetAlpha = 1.0f;
	}
	else if (Beam.bHasMouse)
	{
		const float EffectiveRadiusPx = FMath::Clamp(Settings->BorderBeamProximityRadiusPx, 0.0f, 160.0f)
			* FMath::Clamp(ZoomFactor, 0.5f, 1.25f);
		const float DistPx = FPanelBorderBeamState::ComputePointToRectDistancePx(
			Beam.TargetMouseWindowPx, RectMinPx, RectSizePx);
		TargetAlpha = FPanelBorderBeamState::ComputeProximityAlpha(DistPx, EffectiveRadiusPx);
	}

	float CurrentAlpha = 0.0f;
	if (bHovered || bSelected || TargetAlpha > FPanelBorderBeamState::RestEpsilon)
	{
		FPanelBorderBeamState::FNodeBeamEntry& Entry = Beam.NodeAlphas.FindOrAdd(SurfaceKey);
		Entry.TargetAlpha = TargetAlpha;
		Entry.LastSeenPass = Beam.PaintPassSerial;
		Entry.bHovered = bHovered;
		Entry.bSelected = bSelected;
		CurrentAlpha = Entry.CurrentAlpha;
	}
	else if (FPanelBorderBeamState::FNodeBeamEntry* Existing = Beam.NodeAlphas.Find(SurfaceKey))
	{
		Existing->TargetAlpha = 0.0f;
		Existing->LastSeenPass = Beam.PaintPassSerial;
		Existing->bHovered = false;
		Existing->bSelected = false;
		CurrentAlpha = Existing->CurrentAlpha;
	}

	const bool bNeedsOrbit = bHovered || bSelected;
	const bool bNeedsDamping = FMath::Abs(TargetAlpha - CurrentAlpha) >= FPanelBorderBeamState::RestEpsilon;
	if (bNeedsOrbit || bNeedsDamping)
	{
		EnsureBeamTimer(*Host);
	}

	return FMath::Clamp(CurrentAlpha, 0.0f, 1.0f);
}

void FPanelGlassFrameCoordinator::NotifyMouseMoved(const SWindow* Window, const FVector2f& WindowPx)
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	const bool bBeamAllowedGlobal = Settings->bEnabled
		&& !Settings->bShowUndistortedVideo
		&& Settings->BorderBeamIntensity > 1e-4f;
	const float BaseProximityRadiusPx = FMath::Clamp(Settings->BorderBeamProximityRadiusPx, 0.0f, 160.0f);

	for (const TUniquePtr<FPanelBeamHost>& HostPtr : PanelBeams)
	{
		FPanelBeamHost& Host = *HostPtr;
		const TSharedPtr<SWidget> PanelWidget = Host.PanelWidget.Pin();
		if (!PanelWidget.IsValid())
		{
			continue;
		}

		const SGraphPanel& GraphPanel = static_cast<const SGraphPanel&>(*PanelWidget);
		const int32 CurrentLOD = static_cast<int32>(GraphPanel.GetCurrentLOD());
		if (!bBeamAllowedGlobal || !LiquidGlassLOD::AllowsBorderBeam(CurrentLOD))
		{
			if (Host.BeamTimer.IsValid() || Host.Beam.NodeAlphas.Num() > 0)
			{
				StopBeamTimer(Host);
				Host.Beam.Reset();
			}
			continue;
		}

		FPanelBorderBeamState& Beam = Host.Beam;
		const bool bSameWindow = (Window != nullptr) && (Host.LastPaintWindow == Window);
		bool bAnyTargetChanged = false;
		bool bAnyTargetPositive = false;

		const bool bWasIdle = (Beam.NodeAlphas.Num() == 0);

		if (bSameWindow && Beam.PaintedNodeBounds.Num() > 0)
		{
			const float InflatePx = BaseProximityRadiusPx * 1.5f;
			const FIntRect& Clip = Host.LastClipRectPx;
			const bool bInsidePanelZone =
				WindowPx.X >= static_cast<float>(Clip.Min.X) - InflatePx &&
				WindowPx.X <= static_cast<float>(Clip.Max.X) + InflatePx &&
				WindowPx.Y >= static_cast<float>(Clip.Min.Y) - InflatePx &&
				WindowPx.Y <= static_cast<float>(Clip.Max.Y) + InflatePx;

			if (bInsidePanelZone)
			{
				for (const TPair<const void*, FPanelBorderBeamState::FNodeRectCache>& Pair : Beam.PaintedNodeBounds)
				{
					const FPanelBorderBeamState::FNodeRectCache& Cached = Pair.Value;
					if (!LiquidGlassLOD::AllowsBorderBeam(static_cast<int32>(Cached.LOD)))
					{
						continue;
					}
					float TargetAlpha = 0.0f;
					if (Cached.bHovered || Cached.bSelected)
					{
						TargetAlpha = 1.0f;
					}
					else
					{
						const float EffectiveRadiusPx = BaseProximityRadiusPx * FMath::Clamp(Cached.ZoomFactor, 0.5f, 1.25f);
						const float DistPx = FPanelBorderBeamState::ComputePointToRectDistancePx(WindowPx, Cached.RectMinPx, Cached.RectSizePx);
						TargetAlpha = FPanelBorderBeamState::ComputeProximityAlpha(DistPx, EffectiveRadiusPx);
					}

					if (TargetAlpha > FPanelBorderBeamState::RestEpsilon)
					{
						bAnyTargetPositive = true;
						FPanelBorderBeamState::FNodeBeamEntry& Entry = Beam.NodeAlphas.FindOrAdd(Cached.SurfaceKey);
						if (!FMath::IsNearlyEqual(Entry.TargetAlpha, TargetAlpha, FPanelBorderBeamState::RestEpsilon))
						{
							Entry.TargetAlpha = TargetAlpha;
							bAnyTargetChanged = true;
						}
						Entry.LastSeenPass = Beam.PaintPassSerial;
					}
					else if (FPanelBorderBeamState::FNodeBeamEntry* Existing = Beam.NodeAlphas.Find(Cached.SurfaceKey))
					{
						if (Existing->TargetAlpha > 0.0f)
						{
							Existing->TargetAlpha = 0.0f;
							bAnyTargetChanged = true;
						}
					}
				}
			}
			else
			{
				for (TPair<const void*, FPanelBorderBeamState::FNodeBeamEntry>& Pair : Beam.NodeAlphas)
				{
					FPanelBorderBeamState::FNodeBeamEntry& Entry = Pair.Value;
					if (!Entry.bHovered && !Entry.bSelected && Entry.TargetAlpha > 0.0f)
					{
						Entry.TargetAlpha = 0.0f;
						bAnyTargetChanged = true;
					}
				}
			}
		}
		else if (!bSameWindow)
		{
			for (TPair<const void*, FPanelBorderBeamState::FNodeBeamEntry>& Pair : Beam.NodeAlphas)
			{
				FPanelBorderBeamState::FNodeBeamEntry& Entry = Pair.Value;
				if (!Entry.bSelected)
				{
					Entry.bHovered = false;
					if (Entry.TargetAlpha > 0.0f)
					{
						Entry.TargetAlpha = 0.0f;
						bAnyTargetChanged = true;
					}
				}
			}
		}

		const bool bHasActiveNodes = bAnyTargetPositive || (Beam.NodeAlphas.Num() > 0);
		if (bSameWindow && bHasActiveNodes)
		{
			const bool bMouseChanged = !Beam.bHasMouse
				|| !Beam.TargetMouseWindowPx.Equals(WindowPx, FPanelBorderBeamState::MouseRestEpsilon);
			Beam.TargetMouseWindowPx = WindowPx;
			if (!Beam.bHasMouse || bWasIdle)
			{
				Beam.SmoothedMouseWindowPx = WindowPx;
			}
			Beam.bHasMouse = true;

			if (bAnyTargetChanged || bMouseChanged || !Beam.IsDampingAtRest())
			{
				EnsureBeamTimer(Host);
				PanelWidget->Invalidate(EInvalidateWidgetReason::Paint);
			}
		}
		else if (bAnyTargetChanged || !Beam.IsDampingAtRest())
		{
			EnsureBeamTimer(Host);
			PanelWidget->Invalidate(EInvalidateWidgetReason::Paint);
		}
	}
}

void FPanelGlassFrameCoordinator::EmitCapture(FPanelGlassRecord& Record, FSlateWindowElementList& Elements, int32 Layer)
{
	if (Record.bCaptureEmitted)
	{
		return;
	}
	Record.Capture->StageFrameParams_GameThread(Record.Params, Record.FallbackTexture);
	FSlateDrawElement::MakeCustom(Elements, Layer, Record.Capture);
	Record.bCaptureEmitted = true;
}

void FPanelGlassFrameCoordinator::EmitBatch(FPanelGlassRecord& Record, FSlateWindowElementList& Elements, int32 Layer)
{
	if (Record.bBatchEmitted)
	{
		return;
	}
	FSlateDrawElement::MakeCustom(Elements, Layer, Record.Batch);
	Record.bBatchEmitted = true;
}

void FPanelGlassFrameCoordinator::EmitFallbackIfNeeded(FPanelGlassRecord& Record, FSlateWindowElementList& Elements, int32 Layer)
{
	if (Record.bPolicyDriven)
	{
		return;
	}
	// Capture first, batch second: identical layer, so emission order is draw order.
	EmitCapture(Record, Elements, Layer);
	EmitBatch(Record, Elements, Layer);
}

bool FPanelGlassFrameCoordinator::EmitCaptureAtWireLayerEnd(UEdGraph* GraphObj, int32 WireLayerId, FSlateWindowElementList& Elements)
{
	FPanelGlassRecord* Record = FindRecordMutable(GraphObj, Elements);
	if (!Record)
	{
		return false;
	}
	const bool bWasPolicyDriven = Record->bPolicyDriven;
	Record->bPolicyDriven = true;
	const bool bFresh = Record->PassFrame == GFrameCounter && !Record->bPassConsumed && Record->NodesThisPass > 0;
	Record->bPassConsumed = true;
	if (!bFresh)
	{
		return false;
	}
	if (!bWasPolicyDriven && Record->bCaptureEmitted)
	{
		// First frame used the node-layer fallback before discovering the wire policy owns this panel.
		// Request one follow-up paint so wire refraction is active immediately, then stay idle at rest.
		if (const TSharedPtr<SWidget> Panel = Record->PanelWidget.Pin())
		{
			Panel->Invalidate(EInvalidateWidgetReason::Paint);
		}
		return false;
	}
	// After every wire (WireLayerId tail) and before the node shadows: refraction sees the wires, not the shadows.
	EmitCapture(*Record, Elements, WireLayerId);
	EmitBatch(*Record, Elements, WireLayerId + NodeLayerOffsetFromWireLayer);
	return true;
}

void FPanelGlassFrameCoordinator::NotifyWirePulseActive(UEdGraph* GraphObj, const FSlateWindowElementList& Elements)
{
	if (FPanelGlassRecord* Record = FindRecordMutable(GraphObj, Elements))
	{
		Record->bWirePulseThisPass = true;
		EnsurePulseTimer(*Record);
	}
}

void FPanelGlassFrameCoordinator::EnsureVideoTimer(FPanelGlassRecord& Record)
{
	if (Record.VideoTimer.IsValid())
	{
		return;
	}
	const TSharedPtr<SWidget> Panel = Record.PanelWidget.Pin();
	if (!Panel)
	{
		return;
	}
	const TWeakPtr<SWidget> WeakPanel = Panel;
	Record.VideoTimer = Panel->RegisterActiveTimer(0.0f, FWidgetActiveTimerDelegate::CreateLambda(
		[WeakPanel](double, float) -> EActiveTimerReturnType
		{
			const TSharedPtr<SWidget> Pinned = WeakPanel.Pin();
			if (!Pinned)
			{
				return EActiveTimerReturnType::Stop;
			}
			FPanelGlassRecord* Found = nullptr;
			for (const TUniquePtr<FPanelGlassRecord>& Candidate : FPanelGlassFrameCoordinator::Get().Records)
			{
				if (Candidate->PanelWidget.Pin() == Pinned)
				{
					Found = Candidate.Get();
					break;
				}
			}
			const bool bStale = !Found || FPlatformTime::Seconds() - Found->LastPaintSeconds > 1.0;
			if (!Found || !Found->bVideoWallpaper || bStale)
			{
				if (Found)
				{
					Found->VideoTimer.Reset();
				}
				return EActiveTimerReturnType::Stop;
			}
			Pinned->Invalidate(EInvalidateWidgetReason::Paint);
			return EActiveTimerReturnType::Continue;
		}));
}

void FPanelGlassFrameCoordinator::StopVideoTimer(FPanelGlassRecord& Record)
{
	if (Record.VideoTimer.IsValid())
	{
		if (const TSharedPtr<SWidget> Panel = Record.PanelWidget.Pin())
		{
			Panel->UnRegisterActiveTimer(Record.VideoTimer.ToSharedRef());
		}
		Record.VideoTimer.Reset();
	}
}

void FPanelGlassFrameCoordinator::EnsurePulseTimer(FPanelGlassRecord& Record)
{
	if (Record.PulseTimer.IsValid())
	{
		return;
	}
	const TSharedPtr<SWidget> Panel = Record.PanelWidget.Pin();
	if (!Panel)
	{
		return;
	}
	const TWeakPtr<SWidget> WeakPanel = Panel;
	Record.PulseTimer = Panel->RegisterActiveTimer(0.0f, FWidgetActiveTimerDelegate::CreateLambda(
		[WeakPanel](double, float) -> EActiveTimerReturnType
		{
			const TSharedPtr<SWidget> Pinned = WeakPanel.Pin();
			if (!Pinned)
			{
				return EActiveTimerReturnType::Stop;
			}
			FPanelGlassRecord* Found = nullptr;
			for (const TUniquePtr<FPanelGlassRecord>& Candidate : FPanelGlassFrameCoordinator::Get().Records)
			{
				if (Candidate->PanelWidget.Pin() == Pinned)
				{
					Found = Candidate.Get();
					break;
				}
			}
			const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
			const bool bStale = !Found || FPlatformTime::Seconds() - Found->LastPaintSeconds > 0.5;
			if (!Found || !Found->bWirePulseThisPass || bStale || !Settings->bEnabled || !Settings->bEnableOpticalWires)
			{
				if (Found)
				{
					Found->PulseTimer.Reset();
				}
				return EActiveTimerReturnType::Stop;
			}
			Pinned->Invalidate(EInvalidateWidgetReason::Paint);
			return EActiveTimerReturnType::Continue;
		}));
}

void FPanelGlassFrameCoordinator::StopPulseTimer(FPanelGlassRecord& Record)
{
	if (Record.PulseTimer.IsValid())
	{
		if (const TSharedPtr<SWidget> Panel = Record.PanelWidget.Pin())
		{
			Panel->UnRegisterActiveTimer(Record.PulseTimer.ToSharedRef());
		}
		Record.PulseTimer.Reset();
	}
}

void FPanelGlassFrameCoordinator::EnsureBeamTimer(FPanelBeamHost& Host)
{
	if (Host.BeamTimer.IsValid())
	{
		return;
	}
	const TSharedPtr<SWidget> Panel = Host.PanelWidget.Pin();
	if (!Panel)
	{
		return;
	}
	Host.BeamWakeSeconds = FPlatformTime::Seconds();
	const TWeakPtr<SWidget> WeakPanel = Panel;
	Host.BeamTimer = Panel->RegisterActiveTimer(0.0f, FWidgetActiveTimerDelegate::CreateLambda(
		[WeakPanel](double, float InDeltaTime) -> EActiveTimerReturnType
		{
			const TSharedPtr<SWidget> Pinned = WeakPanel.Pin();
			if (!Pinned)
			{
				return EActiveTimerReturnType::Stop;
			}
			FPanelBeamHost* Found = FPanelGlassFrameCoordinator::Get().FindBeamHost(Pinned.Get());
			const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
			const SGraphPanel& GraphPanel = static_cast<const SGraphPanel&>(*Pinned);
			const int32 CurrentLOD = static_cast<int32>(GraphPanel.GetCurrentLOD());
			const double Now = FPlatformTime::Seconds();
			const bool bStale = !Found || (Now - FMath::Max(Found->LastPaintSeconds, Found->BeamWakeSeconds)) > 0.5;
			const bool bAllowed = Found
				&& !bStale
				&& Settings->bEnabled
				&& !Settings->bShowUndistortedVideo
				&& Settings->BorderBeamIntensity > 1e-4f
				&& LiquidGlassLOD::AllowsBorderBeam(CurrentLOD);

			if (!bAllowed)
			{
				if (Found)
				{
					Found->BeamTimer.Reset();
					if (!LiquidGlassLOD::AllowsBorderBeam(CurrentLOD) || !Settings->bEnabled)
					{
						Found->Beam.Reset();
					}
				}
				return EActiveTimerReturnType::Stop;
			}

			const bool bOrbitActive = Found->Beam.HasAnyOrbitNode();
			const bool bStillAnimating = Found->Beam.Step(
				InDeltaTime, Settings->GlassTempo, Settings->BorderBeamRotationPeriod, bOrbitActive);

			Pinned->Invalidate(EInvalidateWidgetReason::Paint);
			if (!bStillAnimating)
			{
				Found->BeamTimer.Reset();
				return EActiveTimerReturnType::Stop;
			}
			return EActiveTimerReturnType::Continue;
		}));
}

void FPanelGlassFrameCoordinator::StopBeamTimer(FPanelBeamHost& Host)
{
	if (Host.BeamTimer.IsValid())
	{
		if (const TSharedPtr<SWidget> Panel = Host.PanelWidget.Pin())
		{
			Panel->UnRegisterActiveTimer(Host.BeamTimer.ToSharedRef());
		}
		Host.BeamTimer.Reset();
	}
}

void FPanelGlassFrameCoordinator::HandleSettingsChanged()
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	const bool bBeamAllowed = Settings->bEnabled
		&& !Settings->bShowUndistortedVideo
		&& Settings->BorderBeamIntensity > 1e-4f;
	for (const TUniquePtr<FPanelBeamHost>& Host : PanelBeams)
	{
		if (!bBeamAllowed)
		{
			StopBeamTimer(*Host);
			Host->Beam.Reset();
		}
		if (const TSharedPtr<SWidget> Panel = Host->PanelWidget.Pin())
		{
			Panel->Invalidate(EInvalidateWidgetReason::Paint);
		}
	}
	for (const TUniquePtr<FPanelGlassRecord>& Record : Records)
	{
		// The wire policy may have been switched off: let the surfaces take over emission until it runs again.
		Record->bPolicyDriven = false;
		if (const TSharedPtr<SWidget> Panel = Record->PanelWidget.Pin())
		{
			Panel->Invalidate(EInvalidateWidgetReason::Paint);
		}
	}
}

void FPanelGlassFrameCoordinator::Prune()
{
	for (int32 Index = Records.Num() - 1; Index >= 0; --Index)
	{
		FPanelGlassRecord& Record = *Records[Index];
		if (!Record.Graph.IsValid() || !Record.PanelWidget.IsValid())
		{
			StopVideoTimer(Record);
			StopPulseTimer(Record);
			Records.RemoveAtSwap(Index);
		}
	}
	for (int32 Index = PanelBeams.Num() - 1; Index >= 0; --Index)
	{
		FPanelBeamHost& Host = *PanelBeams[Index];
		if (!Host.PanelWidget.IsValid())
		{
			StopBeamTimer(Host);
			PanelBeams.RemoveAtSwap(Index);
		}
	}
}

void FPanelGlassFrameCoordinator::Reset()
{
	for (const TUniquePtr<FPanelGlassRecord>& Record : Records)
	{
		StopVideoTimer(*Record);
		StopPulseTimer(*Record);
	}
	Records.Empty();

	for (const TUniquePtr<FPanelBeamHost>& Host : PanelBeams)
	{
		StopBeamTimer(*Host);
	}
	PanelBeams.Empty();
}

int32 FPanelGlassFrameCoordinator::NumVideoTimers() const
{
	int32 Count = 0;
	for (const TUniquePtr<FPanelGlassRecord>& Record : Records)
	{
		Count += Record->VideoTimer.IsValid() ? 1 : 0;
	}
	return Count;
}

int32 FPanelGlassFrameCoordinator::NumPulseTimers() const
{
	int32 Count = 0;
	for (const TUniquePtr<FPanelGlassRecord>& Record : Records)
	{
		Count += Record->PulseTimer.IsValid() ? 1 : 0;
	}
	return Count;
}

int32 FPanelGlassFrameCoordinator::NumBeamTimers() const
{
	int32 Count = 0;
	for (const TUniquePtr<FPanelBeamHost>& Host : PanelBeams)
	{
		Count += Host->BeamTimer.IsValid() ? 1 : 0;
	}
	return Count;
}
