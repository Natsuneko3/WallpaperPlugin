#include "SLiquidGlassNodeSurface.h"

#include "EdGraph/EdGraphNode.h"
#include "Framework/Application/SlateApplication.h"
#include "LiquidGlassInputRouter.h"
#include "LiquidGlassNodePacking.h"
#include "PanelGlassFrameCoordinator.h"
#include "Rendering/DrawElements.h"
#include "SGraphNode.h"
#include "SGraphPanel.h"
#include "Styling/StyleDefaults.h"
#include "WallpaperGlassSettings.h"
#include "Widgets/SNullWidget.h"
#include "Widgets/SWindow.h"

namespace
{
	uint64 GLiquidGlassPaintSerial = 0;

	constexpr float MinHeaderRatio = 0.02f;
}

FSimpleMulticastDelegate& SLiquidGlassNodeSurface::OnWindowChanged()
{
	static FSimpleMulticastDelegate Delegate;
	return Delegate;
}

void SLiquidGlassNodeSurface::Construct(const FArguments& Args)
{
	OwnerNode = Args._OwnerNode;
	ChildSlot[Args._Content.Widget];
	SetVisibility(EVisibility::HitTestInvisible);
	// Zero tick / zero polling at rest: SWidget defaults bCanTick to true, so explicitly disable it.
	// Interaction animation is driven by a RegisterActiveTimer that stops as soon as the spring rests.
	SetCanTick(false);
	FLiquidGlassInputRouter::Get().Register(SharedThis(this));
}

void SLiquidGlassNodeSurface::DetachFallback()
{
	ChildSlot[SNullWidget::NullWidget];
}

TSharedPtr<SWindow> SLiquidGlassNodeSurface::GetOwnerWindow() const
{
	if (TSharedPtr<SWindow> Window = OwnerWindow.Pin())
	{
		return Window;
	}
	return FSlateApplication::IsInitialized() ? FSlateApplication::Get().FindWidgetWindow(AsShared()) : nullptr;
}

void SLiquidGlassNodeSurface::BindOwnerWindow(const TSharedPtr<SWindow>& InWindow)
{
	if (InWindow.IsValid() && OwnerWindow.Pin() != InWindow)
	{
		OwnerWindow = InWindow;
		OnWindowChanged().Broadcast();
	}
}

const FSlateBrush* SLiquidGlassNodeSurface::ResolveOverlayBrush(const FSlateBrush* NativeBrush, const FSlateBrush* TranslucentBrush) const
{
	switch (LastRenderPath)
	{
	case LiquidGlassLOD::ERenderPath::NativeBody:
		return NativeBrush;
	case LiquidGlassLOD::ERenderPath::FlatRoundedBox:
		return TranslucentBrush;
	default:
		// The semantic glass header is rendered by the shader: hide the opaque engine color spill.
		return FStyleDefaults::GetNoBrush();
	}
}

bool SLiquidGlassNodeSurface::ContainsWindowPoint(const SWindow* Window, const FVector2f& WindowPointPx) const
{
	if (!bHasLastRect || Window == nullptr || Window != LastPaintWindow)
	{
		return false;
	}
	return WindowPointPx.X >= LastRectMinPx.X && WindowPointPx.Y >= LastRectMinPx.Y
		&& WindowPointPx.X <= LastRectMinPx.X + LastRectSizePx.X
		&& WindowPointPx.Y <= LastRectMinPx.Y + LastRectSizePx.Y;
}

FVector2f SLiquidGlassNodeSurface::ToLocalUV(const FVector2f& WindowPointPx) const
{
	return (WindowPointPx - LastRectMinPx) / FVector2f(FMath::Max(LastRectSizePx.X, 1.0f), FMath::Max(LastRectSizePx.Y, 1.0f));
}

void SLiquidGlassNodeSurface::EnsureActiveTimerRegistered()
{
	if (!ActiveTimerHandle.IsValid())
	{
		ActiveTimerHandle = RegisterActiveTimer(0.0f, FWidgetActiveTimerDelegate::CreateSP(this, &SLiquidGlassNodeSurface::OnSpringTimer));
	}
}

EActiveTimerReturnType SLiquidGlassNodeSurface::OnSpringTimer(double InCurrentTime, float InDeltaTime)
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	const bool bStillMoving = Spring.Step(InDeltaTime, Settings->GlassTempo, Settings->bEnablePullPhysics);
	InvalidatePanelPaint();
	if (!bStillMoving)
	{
		// Rest reached: no ActiveTimer, no Tick, no CPU until the next interaction.
		ActiveTimerHandle.Reset();
		return EActiveTimerReturnType::Stop;
	}
	return EActiveTimerReturnType::Continue;
}

void SLiquidGlassNodeSurface::InvalidatePanelPaint()
{
	// The panel owns the batch drawer: repaint it so every node instance is re-submitted.
	if (const TSharedPtr<SWidget> Panel = CachedPanel.Pin())
	{
		Panel->Invalidate(EInvalidateWidgetReason::Paint);
	}
	else
	{
		Invalidate(EInvalidateWidgetReason::Paint);
	}
}

void SLiquidGlassNodeSurface::NotifyHovered(bool bHovered, const FVector2f& WindowPointPx)
{
	if (bHovered)
	{
		const bool bUsable = LastRenderPath == LiquidGlassLOD::ERenderPath::GlassFull
			|| LastRenderPath == LiquidGlassLOD::ERenderPath::GlassSimplified;
		if (!bUsable)
		{
			return;
		}
		Spring.OnHoverEnter(ToLocalUV(WindowPointPx));
	}
	else
	{
		Spring.OnHoverLeave();
	}
	EnsureActiveTimerRegistered();
	InvalidatePanelPaint();
}

void SLiquidGlassNodeSurface::NotifyMouseMoved(const FVector2f& WindowPointPx)
{
	// Cache local UV passively for subsequent click-point inner glow (uGlow); never invalidate on plain mouse move.
	Spring.SetMouseLocalUV(ToLocalUV(WindowPointPx));
}

void SLiquidGlassNodeSurface::NotifyPressed(bool bPressed, const FVector2f& WindowPointPx)
{
	if (bPressed)
	{
		const bool bUsable = LastRenderPath == LiquidGlassLOD::ERenderPath::GlassFull
			|| LastRenderPath == LiquidGlassLOD::ERenderPath::GlassSimplified;
		if (!bUsable)
		{
			return;
		}
		Spring.OnPressDown(ToLocalUV(WindowPointPx));
	}
	else
	{
		Spring.OnPressRelease();
	}
	EnsureActiveTimerRegistered();
	InvalidatePanelPaint();
}

int32 SLiquidGlassNodeSurface::OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
	FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	bGlassPainted = false;
	LastRenderPath = LiquidGlassLOD::ERenderPath::NativeBody;

	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	const TSharedPtr<SGraphNode> Node = OwnerNode.Pin();
	const TSharedPtr<SGraphPanel> Panel = Node.IsValid() ? Node->GetOwnerPanel() : nullptr;
	const SWindow* PaintWindow = OutDrawElements.GetPaintWindow();
	UEdGraphNode* NodeObj = Node.IsValid() ? Node->GetNodeObj() : nullptr;

	if (!Settings->bEnabled || !Node.IsValid() || !Panel.IsValid() || !NodeObj || !PaintWindow || PaintWindow->HasOSWindowBorder())
	{
		return SCompoundWidget::OnPaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements, LayerId, InWidgetStyle, bParentEnabled);
	}

	// Geometry in window pixels (identical space to Inputs.ElementsMatrix of the Slate renderer).
	const FSlateRect Rect = AllottedGeometry.GetLayoutBoundingRect();
	const FVector2f RectMin(Rect.Left, Rect.Top);
	const FVector2f RectSize(Rect.Right - Rect.Left, Rect.Bottom - Rect.Top);
	const float Scale = AllottedGeometry.GetAccumulatedLayoutTransform().GetScale();
	if (RectSize.X < 1.0f || RectSize.Y < 1.0f)
	{
		return SCompoundWidget::OnPaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements, LayerId, InWidgetStyle, bParentEnabled);
	}

	// Window tracking (backdrop ownership) and cached geometry for the input router.
	if (OwnerWindow.Pin().Get() != PaintWindow)
	{
		OwnerWindow = StaticCastSharedRef<SWindow>(const_cast<SWindow*>(PaintWindow)->AsShared());
		OnWindowChanged().Broadcast();
	}
	CachedPanel = Panel;
	LastPaintWindow = PaintWindow;
	LastRectMinPx = RectMin;
	LastRectSizePx = RectSize;
	LastScale = Scale;
	PaintSerial = ++GLiquidGlassPaintSerial;

	const EGraphRenderingLOD::Type NodeLOD = Node->GetCurrentLOD();
	LastLOD = static_cast<uint8>(NodeLOD);
	LastRenderPath = LiquidGlassLOD::ResolveRenderPath(static_cast<int32>(NodeLOD), true);

	if (NodeKind < 0)
	{
		const FName Type = Node->GetType();
		NodeKind = Type == TEXT("SGraphNodeK2Var") ? 1 : (Type == TEXT("SGraphNodeMaterialBase") ? 2 : 0);
	}

	// ---- LowDetail / LowestDetail: vector fallback, zero RDG work ----
	if (LastRenderPath == LiquidGlassLOD::ERenderPath::FlatRoundedBox)
	{
		const float Radius = Settings->CornerRadius;
		const float GlassOpacity = FMath::Clamp(Settings->GlassOpacity, 0.0f, 1.0f);
		const FLinearColor WidgetTint = InWidgetStyle.GetColorAndOpacityTint();
		const float EffectiveOpacity = FMath::Clamp(GlassOpacity * WidgetTint.A, 0.0f, 1.0f);
		const float OutlineAlpha = (NodeLOD >= EGraphRenderingLOD::LowDetail)
			? (0.18f * FMath::Clamp(Settings->HighlightStrength, 0.0f, 1.5f) * EffectiveOpacity)
			: 0.0f;
		const bool bDrawOutline = OutlineAlpha > 1e-4f;
		const FLinearColor FlatFillColor(0.07f, 0.08f, 0.11f, 0.62f);

		if (!FlatBrush.IsValid() || FlatBrushRadius != Radius || FlatBrushLOD != LastLOD
			|| !FMath::IsNearlyEqual(FlatBrushOutlineAlpha, OutlineAlpha, 1e-3f))
		{
			// Keep disabled outline RGB matched to fill RGB so Slate's rounded-box AA edge has no white halo.
			const FLinearColor OutlineColor = bDrawOutline
				? FLinearColor(1.0f, 1.0f, 1.0f, OutlineAlpha)
				: FLinearColor(FlatFillColor.R, FlatFillColor.G, FlatFillColor.B, 0.0f);
			FlatBrush = MakeUnique<FSlateRoundedBoxBrush>(FlatFillColor, Radius, OutlineColor, bDrawOutline ? 1.0f : 0.0f);
			FlatBrushRadius = Radius;
			FlatBrushLOD = LastLOD;
			FlatBrushOutlineAlpha = OutlineAlpha;
		}

		// FSlateDrawElement::MakeBox does not apply Brush->TintColor automatically; multiply GetTint() explicitly.
		const FLinearColor FillTint = WidgetTint
			* FlatBrush->GetTint(InWidgetStyle)
			* FLinearColor(1.0f, 1.0f, 1.0f, GlassOpacity);
		FSlateDrawElement::MakeBox(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(), FlatBrush.Get(),
			ESlateDrawEffect::None, FillTint);
		bGlassPainted = true;
		bHasLastRect = true;
		LastDragRectMinPx = RectMin;
		return LayerId;
	}

	FPanelGlassFrameCoordinator& Coordinator = FPanelGlassFrameCoordinator::Get();
	FPanelGlassRecord* Record = Coordinator.BeginNodePaint(*Panel, OutDrawElements, Scale);
	if (!Record)
	{
		LastRenderPath = LiquidGlassLOD::ERenderPath::NativeBody;
		return SCompoundWidget::OnPaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements, LayerId, InWidgetStyle, bParentEnabled);
	}

	const float DiagonalPx = RectSize.Size();
	const bool bPull = Settings->bEnablePullPhysics && LiquidGlassLOD::AllowsPullPhysics(static_cast<int32>(NodeLOD));

	// Drag detection: while the primary button is held on this node, its window position delta feeds the gel pull.
	if (bPull && Spring.bIsPressed && bHasLastRect)
	{
		const FVector2f Delta = RectMin - LastDragRectMinPx;
		if (!Delta.IsNearlyZero(0.01f))
		{
			Spring.OnDragDelta(Delta, FLiquidGlassSpringState::ComputeMaxPullPx(DiagonalPx));
			const_cast<SLiquidGlassNodeSurface*>(this)->EnsureActiveTimerRegistered();
		}
	}
	LastDragRectMinPx = RectMin;
	bHasLastRect = true;

	// Deformation lives purely in the shader: SetRenderTransform is never used, FPreviewViewport stays pixel locked.
	FLiquidGlassSpringState Evaluated = Spring;
	if (!bPull)
	{
		Evaluated.PullOffsetPx = FVector2f::ZeroVector;
	}
	if (!Settings->bEnablePullPhysics)
	{
		Evaluated.PressValue = 0.0f;
	}
	const bool bIsSelected = Panel->SelectionManager.IsNodeSelected(NodeObj);
	const bool bIsHovered = Spring.bIsHovered;

	LiquidGlassPacking::FNodePackInput Input;
	Evaluated.ComputeShaderDeform(Input.DeformInvMat, Input.PullShiftPx, DiagonalPx);
	Input.RectMinPx = RectMin;
	Input.RectSizePx = RectSize;
	Input.MouseLocalUV = Spring.MouseLocalUV;
	Input.HoverAlpha = Spring.HoverAlpha;
	Input.GlowAlpha = Spring.GlowAlpha;
	Input.PressAlpha = FMath::Clamp(Evaluated.PressValue, 0.0f, 1.0f);
	Input.BeamAlpha = Coordinator.EvaluateNodeBeamAlpha(
		*Record, this, RectMin, RectSize, Scale, static_cast<uint8>(NodeLOD), bIsHovered, bIsSelected);
	Input.CornerRadiusPx = Settings->CornerRadius * Scale;
	Input.ZoomFactor = Scale;
	Input.TintVeil = Settings->TintVeil;
	Input.GlassOpacity = Settings->GlassOpacity;
	Input.LOD = static_cast<uint8>(NodeLOD);

	uint32 Flags = LiquidGlassFlags::None;
	if (bIsSelected)
	{
		Flags |= LiquidGlassFlags::Selected;
	}
	if (bIsHovered)
	{
		Flags |= LiquidGlassFlags::HoverActive;
	}
	if (NodeKind == 1)
	{
		Flags |= LiquidGlassFlags::CompactPill;
	}
	else
	{
		if (NodeKind == 2)
		{
			Flags |= LiquidGlassFlags::HasPreviewViewport;
		}
		if (const TSharedPtr<SWidget> Title = TitleWidget.Pin())
		{
			const FVector2f TitleSize = Title->GetPaintSpaceGeometry().GetAbsoluteSize();
			const float Ratio = FMath::Clamp(TitleSize.Y / RectSize.Y, 0.0f, 1.0f);
			if (Ratio > MinHeaderRatio)
			{
				Flags |= LiquidGlassFlags::TintedHeader;
				Input.HeaderHeightRatio = Ratio;
				Input.HeaderColor = NodeObj->GetNodeTitleColor();
			}
		}
	}
	Input.Flags = Flags;

	Coordinator.AppendNode(*Record, LiquidGlassPacking::PackNode(Input));
	// Fallback emission point when the optical wire policy is not driving this panel.
	Coordinator.EmitFallbackIfNeeded(*Record, OutDrawElements, LayerId);

	// The shader draws the whole shell (shadow, refraction, bevel, click inner glow): skip the native body image.
	bGlassPainted = true;
	return LayerId;
}
