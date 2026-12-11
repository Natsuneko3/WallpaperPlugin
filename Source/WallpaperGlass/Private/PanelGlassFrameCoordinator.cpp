#include "PanelGlassFrameCoordinator.h"

#include "CoreGlobals.h"
#include "Engine/Texture.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Framework/Application/SlateApplication.h"
#include "Layout/WidgetPath.h"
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

	void SyncCursorFromSlate(FPanelGlassRecord& Record, const SWindow* Window, const FIntRect& PanelClipPx)
	{
		if (!Window || !FSlateApplication::IsInitialized() || PanelClipPx.Width() <= 0 || PanelClipPx.Height() <= 0)
		{
			Record.bPointerInPanel = false;
			return;
		}

		FSlateApplication& SlateApp = FSlateApplication::Get();
		const FVector2f CursorScreenPos = FVector2f(SlateApp.GetCursorPos());
		const FGeometry WindowScreenGeom = Window->GetWindowGeometryInScreen();
		if (!WindowScreenGeom.IsUnderLocation(CursorScreenPos))
		{
			Record.bPointerInPanel = false;
			return;
		}

		// Verify this window is the topmost interactive window under the cursor (respects popups/menus/other windows).
		const FWidgetPath Path = SlateApp.LocateWindowUnderMouse(CursorScreenPos, SlateApp.GetInteractiveTopLevelWindows());
		if (!Path.IsValid() || &Path.GetWindow().Get() != Window)
		{
			Record.bPointerInPanel = false;
			return;
		}

		const FVector2f LocalPos = WindowScreenGeom.AbsoluteToLocal(CursorScreenPos);
		const FVector2f WindowPx = Window->GetWindowGeometryInWindow().LocalToAbsolute(LocalPos);
		const bool bInPanel = PanelClipPx.Contains(FIntPoint(FMath::RoundToInt(WindowPx.X), FMath::RoundToInt(WindowPx.Y)));
		Record.bPointerInPanel = bInPanel;
		if (bInPanel)
		{
			if (!Record.bHasMousePos || Record.BeamPointerPresence <= 0.01f)
			{
				Record.SmoothedMouseWindowPx = WindowPx;
				Record.MouseVelocityPx = FVector2f::ZeroVector;
			}
			Record.RawMouseWindowPx = WindowPx;
			Record.bHasMousePos = true;
		}
	}
}

void FPanelGlassFrameCoordinator::FillParamsFromSettings(FGlassGlobalRenderParams& Params, const UWallpaperGlassSettings& Settings, float PixelsPerSlateUnit)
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
	Params.bDiagnosticUndistorted = Settings.bShowUndistortedVideo;

	// Border Beam settings (Glow mode)
	Params.bEnableBorderBeam = Settings.bEnableBorderBeam && !Settings.bShowUndistortedVideo;
	switch (Settings.BorderBeamPalette)
	{
	case EGlassBeamPalette::Ocean:    Params.BeamPalette = LiquidGlassBeamPalette::Ocean;    break;
	case EGlassBeamPalette::Sunset:   Params.BeamPalette = LiquidGlassBeamPalette::Sunset;   break;
	case EGlassBeamPalette::Semantic: Params.BeamPalette = LiquidGlassBeamPalette::Semantic; break;
	case EGlassBeamPalette::Custom:   Params.BeamPalette = LiquidGlassBeamPalette::Custom;   break;
	case EGlassBeamPalette::Colorful:
	default:                          Params.BeamPalette = LiquidGlassBeamPalette::Colorful; break;
	}
	Params.BeamColorA = Settings.BorderBeamColorA;
	Params.BeamColorA.A = 1.0f;
	Params.BeamColorB = Settings.BorderBeamColorB;
	Params.BeamColorB.A = 1.0f;
	Params.BeamStrength = FMath::Clamp(Settings.BorderBeamStrength, 0.0f, 2.5f);
	Params.BeamCoreWidthPx = FMath::Clamp(Settings.BorderBeamCoreWidth, 0.5f, 6.0f);
	Params.BeamInnerGlowPx = FMath::Clamp(Settings.BorderBeamInnerGlow, 1.0f, 40.0f);
	Params.BeamOuterBloomPx = FMath::Clamp(Settings.BorderBeamOuterBloom, 2.0f, 64.0f);
	Params.BeamMagnetRadiusPx = FMath::Clamp(Settings.BorderBeamMagnetRadius, 40.0f, 900.0f);
	Params.BeamFlowSpeed = FMath::Clamp(Settings.BorderBeamFlowSpeed, 0.0f, 3.0f);
	Params.bBeamProximityOnly = Settings.bBorderBeamProximityOnly;
	Params.BeamAmbientStrength = FMath::Clamp(Settings.BorderBeamAmbientStrength, 0.0f, 1.0f);
}

void FPanelGlassFrameCoordinator::StepBeamSmoothing(FPanelGlassRecord& Record, float FollowSpeed, float DeltaTimeSeconds)
{
	const float Dt = FMath::Clamp(DeltaTimeSeconds, 0.0f, 0.05f);
	if (Dt <= 1e-6f)
	{
		return;
	}

	if (Record.bHasMousePos)
	{
		const float Rate = FMath::Clamp(FollowSpeed, 2.0f, 60.0f);
		const float Alpha = 1.0f - FMath::Exp(-Rate * Dt);
		const FVector2f PrevSmoothed = Record.SmoothedMouseWindowPx;
		Record.SmoothedMouseWindowPx = FMath::Lerp(Record.SmoothedMouseWindowPx, Record.RawMouseWindowPx, Alpha);
		if ((Record.RawMouseWindowPx - Record.SmoothedMouseWindowPx).SizeSquared() < 0.04f)
		{
			Record.SmoothedMouseWindowPx = Record.RawMouseWindowPx;
		}

		const float VelDecay = FMath::Exp(-12.0f * Dt);
		Record.MouseVelocityPx *= VelDecay;
		const FVector2f SmoothVel = (Record.SmoothedMouseWindowPx - PrevSmoothed) / Dt;
		Record.MouseVelocityPx = FMath::Lerp(Record.MouseVelocityPx, SmoothVel, FMath::Clamp(Dt * 18.0f, 0.0f, 1.0f));
		if (Record.MouseVelocityPx.SizeSquared() < 1.0f)
		{
			Record.MouseVelocityPx = FVector2f::ZeroVector;
		}
	}
	else
	{
		Record.MouseVelocityPx = FVector2f::ZeroVector;
	}

	const float TargetPresence = Record.bPointerInPanel ? 1.0f : 0.0f;
	const float PresenceRate = Record.bPointerInPanel ? 16.0f : 8.5f;
	const float PresenceAlpha = 1.0f - FMath::Exp(-PresenceRate * Dt);
	Record.BeamPointerPresence = FMath::Lerp(Record.BeamPointerPresence, TargetPresence, PresenceAlpha);
	if (FMath::Abs(Record.BeamPointerPresence - TargetPresence) < 0.005f)
	{
		Record.BeamPointerPresence = TargetPresence;
	}
}

bool FPanelGlassFrameCoordinator::NeedsBeamAnimation(const FPanelGlassRecord& Record, const UWallpaperGlassSettings& Settings)
{
	if (!Settings.bEnabled || !Settings.bEnableBorderBeam || Settings.bShowUndistortedVideo
		|| Settings.BorderBeamStrength <= UE_KINDA_SMALL_NUMBER)
	{
		return false;
	}
	if (Record.Params.PanelLOD <= LiquidGlassLODLevel::LowDetail)
	{
		return false;
	}
	const bool bPresenceMoving = Record.bPointerInPanel
		? (Record.BeamPointerPresence < 0.995f)
		: (Record.BeamPointerPresence > 0.005f);
	const bool bMouseConverging = Record.bHasMousePos
		&& ((Record.RawMouseWindowPx - Record.SmoothedMouseWindowPx).SizeSquared() >= 0.04f
			|| Record.MouseVelocityPx.SizeSquared() >= 1.0f);
	const bool bActivePointerFlow = Record.bPointerInPanel
		&& Settings.BorderBeamFlowSpeed > 0.001f;
	const bool bAmbientFlow = !Settings.bBorderBeamProximityOnly
		&& Settings.BorderBeamAmbientStrength > 0.001f
		&& Settings.BorderBeamFlowSpeed > 0.001f;
	return bPresenceMoving || bMouseConverging || bActivePointerFlow || bAmbientFlow;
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

void FPanelGlassFrameCoordinator::PrepareFrameParams(FPanelGlassRecord& Record, SGraphPanel& Panel,
	const FSlateWindowElementList& Elements, float PixelsPerSlateUnit)
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	const SWindow* Window = Elements.GetPaintWindow();

	Record.PixelsPerSlateUnit = PixelsPerSlateUnit;
	Record.LastPaintWindow = Window;
	Record.Params = FGlassGlobalRenderParams();
	FillParamsFromSettings(Record.Params, *Settings, PixelsPerSlateUnit);
	Record.Params.PanelLOD = static_cast<uint8>(Panel.GetCurrentLOD());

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

	// Actively sync cursor in window pixel space every frame so wheel Zoom / right-drag Pan never lag.
	const double NowSeconds = FPlatformTime::Seconds();
	if (Settings->bEnableBorderBeam && !Settings->bShowUndistortedVideo)
	{
		SyncCursorFromSlate(Record, Window, ClipPx);
		const float StepDt = (Record.LastBeamUpdateSeconds > 0.0)
			? static_cast<float>(NowSeconds - Record.LastBeamUpdateSeconds)
			: 0.0f;
		Record.LastBeamUpdateSeconds = NowSeconds;
		StepBeamSmoothing(Record, Settings->BorderBeamFollowSpeed, StepDt);

		Record.Params.MouseWindowPx = Record.RawMouseWindowPx;
		Record.Params.SmoothedMouseWindowPx = Record.SmoothedMouseWindowPx;
		Record.Params.MouseVelocityPx = Record.MouseVelocityPx;
		Record.Params.BeamPointerPresence = Record.BeamPointerPresence;
		Record.Params.BeamTimeSeconds = static_cast<float>(FMath::Fmod(NowSeconds, 3600.0));
	}
	else
	{
		Record.bPointerInPanel = false;
		Record.BeamPointerPresence = 0.0f;
		Record.MouseVelocityPx = FVector2f::ZeroVector;
		Record.LastBeamUpdateSeconds = NowSeconds;
	}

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
	if (Record->PassFrame != GFrameCounter || Record->bPassConsumed)
	{
		Record->PassFrame = GFrameCounter;
		Record->LastPaintSeconds = FPlatformTime::Seconds();
		Record->bPassConsumed = false;
		Record->bCaptureEmitted = false;
		Record->bBatchEmitted = false;
		Record->bWirePulseThisPass = false;
		Record->NodesThisPass = 0;
		PrepareFrameParams(*Record, Panel, Elements, PixelsPerSlateUnit);
		Record->Batch->ResetBatch_GameThread(Record->Params);
		if (Record->bVideoWallpaper)
		{
			EnsureVideoTimer(*Record);
		}
		if (NeedsBeamAnimation(*Record, *GetDefault<UWallpaperGlassSettings>()))
		{
			EnsureBeamTimer(*Record);
		}
		else
		{
			StopBeamTimer(*Record);
		}
	}
	return Record;
}

void FPanelGlassFrameCoordinator::AppendNode(FPanelGlassRecord& Record, const FGlassNodeDrawData& NodeData)
{
	Record.Batch->AppendNode_GameThread(NodeData);
	++Record.NodesThisPass;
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

void FPanelGlassFrameCoordinator::NotifyPointerMoved(const SWindow* Window, const FVector2f& WindowPx, double TimestampSeconds)
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	const bool bBeamActive = Settings->bEnabled && Settings->bEnableBorderBeam
		&& !Settings->bShowUndistortedVideo && Settings->BorderBeamStrength > UE_KINDA_SMALL_NUMBER;

	const FIntPoint PointPx(FMath::RoundToInt(WindowPx.X), FMath::RoundToInt(WindowPx.Y));

	for (const TUniquePtr<FPanelGlassRecord>& Record : Records)
	{
		const TSharedPtr<SWidget> Panel = Record->PanelWidget.Pin();
		if (!Panel || !Record->Graph.IsValid())
		{
			continue;
		}

		const FIntRect& ClipRect = Record->Params.PanelClipRectPx;
		const bool bInside = (Window != nullptr)
			&& (Record->LastPaintWindow == Window)
			&& ClipRect.Width() > 0 && ClipRect.Height() > 0
			&& ClipRect.Contains(PointPx);

		if (bInside)
		{
			if (!Record->bHasMousePos || Record->BeamPointerPresence <= 0.01f)
			{
				Record->SmoothedMouseWindowPx = WindowPx;
				Record->MouseVelocityPx = FVector2f::ZeroVector;
			}
			else if (Record->LastMouseMoveSeconds > 0.0)
			{
				const float MoveDt = FMath::Clamp(static_cast<float>(TimestampSeconds - Record->LastMouseMoveSeconds), 1.0f / 240.0f, 0.1f);
				FVector2f InstantVel = (WindowPx - Record->RawMouseWindowPx) / MoveDt;
				const float SpeedSq = InstantVel.SizeSquared();
				constexpr float MaxVelPxPerSec = 4000.0f;
				if (SpeedSq > MaxVelPxPerSec * MaxVelPxPerSec)
				{
					InstantVel *= MaxVelPxPerSec / FMath::Sqrt(SpeedSq);
				}
				Record->MouseVelocityPx = FMath::Lerp(Record->MouseVelocityPx, InstantVel, 0.45f);
			}

			Record->RawMouseWindowPx = WindowPx;
			Record->bHasMousePos = true;
			Record->bPointerInPanel = true;
			Record->LastMouseMoveSeconds = TimestampSeconds;
			if (Record->LastBeamUpdateSeconds <= 0.0)
			{
				Record->LastBeamUpdateSeconds = TimestampSeconds;
			}

			if (bBeamActive && Record->Params.PanelLOD > LiquidGlassLODLevel::LowDetail)
			{
				Record->LastBeamWakeSeconds = TimestampSeconds;
				EnsureBeamTimer(*Record);
				Panel->Invalidate(EInvalidateWidgetReason::Paint);
			}
		}
		else if (Record->bPointerInPanel)
		{
			Record->bPointerInPanel = false;
			if (bBeamActive && Record->BeamPointerPresence > 0.005f && Record->Params.PanelLOD > LiquidGlassLODLevel::LowDetail)
			{
				Record->LastBeamWakeSeconds = TimestampSeconds;
				EnsureBeamTimer(*Record);
				Panel->Invalidate(EInvalidateWidgetReason::Paint);
			}
		}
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

void FPanelGlassFrameCoordinator::EnsureBeamTimer(FPanelGlassRecord& Record)
{
	if (Record.BeamTimer.IsValid())
	{
		return;
	}
	const TSharedPtr<SWidget> Panel = Record.PanelWidget.Pin();
	if (!Panel)
	{
		return;
	}
	const TWeakPtr<SWidget> WeakPanel = Panel;
	Record.BeamTimer = Panel->RegisterActiveTimer(0.0f, FWidgetActiveTimerDelegate::CreateLambda(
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
			const double LastActiveSeconds = Found ? FMath::Max(Found->LastPaintSeconds, Found->LastBeamWakeSeconds) : 0.0;
			const bool bStale = !Found || FPlatformTime::Seconds() - LastActiveSeconds > 0.5;
			if (!Found || bStale || !NeedsBeamAnimation(*Found, *Settings))
			{
				if (Found)
				{
					Found->BeamTimer.Reset();
				}
				return EActiveTimerReturnType::Stop;
			}
			Pinned->Invalidate(EInvalidateWidgetReason::Paint);
			return EActiveTimerReturnType::Continue;
		}));
}

void FPanelGlassFrameCoordinator::StopBeamTimer(FPanelGlassRecord& Record)
{
	if (Record.BeamTimer.IsValid())
	{
		if (const TSharedPtr<SWidget> Panel = Record.PanelWidget.Pin())
		{
			Panel->UnRegisterActiveTimer(Record.BeamTimer.ToSharedRef());
		}
		Record.BeamTimer.Reset();
	}
}

void FPanelGlassFrameCoordinator::HandleSettingsChanged()
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	const double NowSeconds = FPlatformTime::Seconds();
	for (const TUniquePtr<FPanelGlassRecord>& Record : Records)
	{
		// The wire policy may have been switched off: let the surfaces take over emission until it runs again.
		Record->bPolicyDriven = false;
		if (!NeedsBeamAnimation(*Record, *Settings))
		{
			StopBeamTimer(*Record);
		}
		else
		{
			Record->LastBeamWakeSeconds = NowSeconds;
			EnsureBeamTimer(*Record);
		}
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
			StopBeamTimer(Record);
			Records.RemoveAtSwap(Index);
		}
	}
}

void FPanelGlassFrameCoordinator::Reset()
{
	for (const TUniquePtr<FPanelGlassRecord>& Record : Records)
	{
		StopVideoTimer(*Record);
		StopPulseTimer(*Record);
		StopBeamTimer(*Record);
	}
	Records.Empty();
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
	for (const TUniquePtr<FPanelGlassRecord>& Record : Records)
	{
		Count += Record->BeamTimer.IsValid() ? 1 : 0;
	}
	return Count;
}
