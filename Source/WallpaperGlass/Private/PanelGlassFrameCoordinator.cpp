#include "PanelGlassFrameCoordinator.h"

#include "CoreGlobals.h"
#include "Engine/Texture.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Framework/Application/SlateApplication.h"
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
		Params.bDiagnosticUndistorted = Settings.bShowUndistortedVideo;
	}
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

void FPanelGlassFrameCoordinator::HandleSettingsChanged()
{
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
}

void FPanelGlassFrameCoordinator::Reset()
{
	for (const TUniquePtr<FPanelGlassRecord>& Record : Records)
	{
		StopVideoTimer(*Record);
		StopPulseTimer(*Record);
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
