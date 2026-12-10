#pragma once

#include "CoreMinimal.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "LiquidGlassLOD.h"
#include "LiquidGlassSpring.h"
#include "Widgets/SCompoundWidget.h"

class FActiveTimerHandle;
class SGraphNode;
class SWindow;

/**
 * Glass host widget placed in slot 0 of a graph node body (replaces the legacy SWallpaperGlassSurface).
 *
 *  - Never ticks (no SetCanTick) and is never volatile (no ForceVolatile): static frames cost nothing.
 *  - Interaction animation runs on a RegisterActiveTimer that stops itself once the spring is at rest.
 *  - Never calls SetRenderTransform: pull / stretch / press are encoded in DeformInvMat and applied to the
 *    SDF shell in the pixel shader, so FPreviewViewport pixel rects stay locked to the node geometry.
 *  - OnPaint only appends one 64B instance to the panel batch (or draws a FSlateRoundedBoxBrush at LowDetail).
 */
class SLiquidGlassNodeSurface : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SLiquidGlassNodeSurface) {}
		SLATE_ARGUMENT(TWeakPtr<SGraphNode>, OwnerNode)
		SLATE_DEFAULT_SLOT(FArguments, Content)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args);

	/** True once this surface submitted glass (batch instance or flat fallback) during its last paint. */
	bool IsGlassReady() const { return bGlassPainted; }

	/** Detaches the wrapped body so it can be put back into its overlay slot. */
	void DetachFallback();

	/** Window this surface painted into (falls back to a hierarchy lookup). */
	TSharedPtr<SWindow> GetOwnerWindow() const;

	/** Pre-binds or re-binds the owning window before the next paint pass. */
	void BindOwnerWindow(const TSharedPtr<SWindow>& InWindow);

	/** Render path that was chosen by the last paint (NativeBody before the first paint). */
	LiquidGlassLOD::ERenderPath GetRenderPath() const { return LastRenderPath; }

	/** Brush used by decorated title / gloss images: native, translucent flat or fully transparent (glass). */
	const FSlateBrush* ResolveOverlayBrush(const FSlateBrush* NativeBrush, const FSlateBrush* TranslucentBrush) const;

	/** Title bar widget used to compute the semantic glass header ratio. */
	void SetTitleWidget(const TSharedPtr<SWidget>& InTitleWidget) { TitleWidget = InTitleWidget; }

	/** Overrides the node kind detection (0 standard, 1 compact pill, 2 preview viewport node). */
	void SetNodeKind(int32 InKind) { NodeKind = static_cast<int8>(InKind); }

	// ---- Input router callbacks (window pixel space) ----
	bool ContainsWindowPoint(const SWindow* Window, const FVector2f& WindowPointPx) const;
	uint64 GetPaintSerial() const { return PaintSerial; }
	void NotifyHovered(bool bHovered, const FVector2f& WindowPointPx);
	void NotifyMouseMoved(const FVector2f& WindowPointPx);
	void NotifyPressed(bool bPressed, const FVector2f& WindowPointPx);

	// ---- Introspection (automation tests) ----
	const FLiquidGlassSpringState& GetSpring() const { return Spring; }
	bool HasActiveTimer() const { return ActiveTimerHandle.IsValid(); }
	void RunSpringStepForTest(float DeltaTime) { OnSpringTimer(0.0, DeltaTime); }
	FVector2f GetLastRectMinPx() const { return LastRectMinPx; }
	FVector2f GetLastRectSizePx() const { return LastRectSizePx; }

	/** Raised (game thread) when the surface painted into another window than before. */
	static FSimpleMulticastDelegate& OnWindowChanged();

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
		FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;

private:
	void EnsureActiveTimerRegistered();
	EActiveTimerReturnType OnSpringTimer(double InCurrentTime, float InDeltaTime);
	void InvalidatePanelPaint();
	FVector2f ToLocalUV(const FVector2f& WindowPointPx) const;

	TWeakPtr<SGraphNode> OwnerNode;

	// Spring and animation state. Mutated from OnPaint (drag detection), so mutable.
	mutable FLiquidGlassSpringState Spring;
	mutable TSharedPtr<FActiveTimerHandle> ActiveTimerHandle;
	mutable TWeakPtr<SWidget> CachedPanel;
	mutable TWeakPtr<SWindow> OwnerWindow;
	mutable const SWindow* LastPaintWindow = nullptr;

	// Last painted geometry in window pixels.
	mutable FVector2f LastRectMinPx = FVector2f::ZeroVector;
	mutable FVector2f LastRectSizePx = FVector2f::ZeroVector;
	mutable FVector2f LastDragRectMinPx = FVector2f::ZeroVector;
	mutable bool bHasLastRect = false;
	mutable float LastScale = 1.0f;
	mutable uint8 LastLOD = static_cast<uint8>(EGraphRenderingLOD::DefaultDetail);
	mutable uint64 PaintSerial = 0;
	mutable bool bGlassPainted = false;
	mutable LiquidGlassLOD::ERenderPath LastRenderPath = LiquidGlassLOD::ERenderPath::NativeBody;

	// LowDetail and below: smooth fallback to a vector rounded box (rebuilt only when radius, LOD, or outline alpha changes).
	mutable TUniquePtr<FSlateRoundedBoxBrush> FlatBrush;
	mutable float FlatBrushRadius = -1.0f;
	mutable uint8 FlatBrushLOD = 255;
	mutable float FlatBrushOutlineAlpha = -1.0f;

	// -1 unknown, 0 standard, 1 compact pill (K2 variable), 2 material node with a preview viewport.
	mutable int8 NodeKind = -1;
	TWeakPtr<SWidget> TitleWidget;
};
