#include "LiquidGlassInputRouter.h"

#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformTime.h"
#include "Input/Events.h"
#include "InputCoreTypes.h"
#include "PanelGlassFrameCoordinator.h"
#include "SLiquidGlassNodeSurface.h"
#include "WallpaperGlassSettings.h"
#include "Widgets/SWindow.h"

namespace
{
	TSharedRef<FLiquidGlassInputRouter>& GetRouterInstance()
	{
		static TSharedRef<FLiquidGlassInputRouter> Instance = MakeShared<FLiquidGlassInputRouter>();
		return Instance;
	}
}

FLiquidGlassInputRouter& FLiquidGlassInputRouter::Get()
{
	return GetRouterInstance().Get();
}

void FLiquidGlassInputRouter::Install()
{
	if (bInstalled || !FSlateApplication::IsInitialized())
	{
		return;
	}
	bInstalled = FSlateApplication::Get().RegisterInputPreProcessor(GetRouterInstance());
}

void FLiquidGlassInputRouter::Uninstall()
{
	if (bInstalled && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().UnregisterInputPreProcessor(GetRouterInstance());
	}
	bInstalled = false;
	Hovered.Reset();
	Pressed.Reset();
	bHasLastMouseScreenPos = false;
	Surfaces.Empty();
}

void FLiquidGlassInputRouter::Register(const TSharedRef<SLiquidGlassNodeSurface>& Surface)
{
	Surfaces.RemoveAllSwap([](const TWeakPtr<SLiquidGlassNodeSurface>& Item) { return !Item.IsValid(); });
	Surfaces.Add(Surface);
}

bool FLiquidGlassInputRouter::ResolveWindowPoint(FSlateApplication& SlateApp, const FVector2f& ScreenPos,
	TSharedPtr<SWindow>& OutWindow, FVector2f& OutWindowPx) const
{
	OutWindow.Reset();
	const FWidgetPath Path = SlateApp.LocateWindowUnderMouse(ScreenPos, SlateApp.GetInteractiveTopLevelWindows());
	if (!Path.IsValid())
	{
		return false;
	}
	OutWindow = Path.GetWindow();
	// Screen -> window local (Slate units) -> window paint space (pixels), exactly the space OnPaint reports.
	const FVector2f LocalPos = OutWindow->GetWindowGeometryInScreen().AbsoluteToLocal(ScreenPos);
	OutWindowPx = OutWindow->GetWindowGeometryInWindow().LocalToAbsolute(LocalPos);
	return true;
}

TSharedPtr<SLiquidGlassNodeSurface> FLiquidGlassInputRouter::FindTopSurface(const TSharedRef<SWindow>& Window, const FVector2f& WindowPx)
{
	TSharedPtr<SLiquidGlassNodeSurface> Best;
	uint64 BestSerial = 0;
	for (int32 Index = Surfaces.Num() - 1; Index >= 0; --Index)
	{
		const TSharedPtr<SLiquidGlassNodeSurface> Surface = Surfaces[Index].Pin();
		if (!Surface)
		{
			Surfaces.RemoveAtSwap(Index);
			continue;
		}
		if (!Surface->ContainsWindowPoint(&Window.Get(), WindowPx) || Surface->GetPaintSerial() <= BestSerial)
		{
			continue;
		}
		// Hidden docking tabs keep their widgets but are detached from the window hierarchy.
		if (FSlateApplication::Get().FindWidgetWindow(Surface.ToSharedRef()) == Window)
		{
			Best = Surface;
			BestSerial = Surface->GetPaintSerial();
		}
	}
	return Best;
}

bool FLiquidGlassInputRouter::HandleMouseMoveEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent)
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	if (!Settings->bEnabled)
	{
		if (const TSharedPtr<SLiquidGlassNodeSurface> PrevSurface = Hovered.Pin())
		{
			PrevSurface->NotifyHovered(false, FVector2f::ZeroVector);
		}
		Hovered.Reset();
		bHasLastMouseScreenPos = false;
		return false;
	}

	const FVector2f ScreenPos = MouseEvent.GetScreenSpacePosition();
	if (bHasLastMouseScreenPos && ScreenPos.Equals(LastMouseScreenPos, 0.1f))
	{
		// Ignore synthetic zero-delta Slate mouse moves so stationary pointers have 0 Tick / 0 CPU cost.
		return false;
	}
	LastMouseScreenPos = ScreenPos;
	bHasLastMouseScreenPos = true;

	TSharedPtr<SWindow> Window;
	FVector2f WindowPx = FVector2f::ZeroVector;
	const bool bResolvedWindow = ResolveWindowPoint(SlateApp, ScreenPos, Window, WindowPx);

	// Report pointer coordinates to panel records for Border Beam (even over empty graph canvas).
	if (Settings->bEnableBorderBeam)
	{
		FPanelGlassFrameCoordinator::Get().NotifyPointerMoved(
			bResolvedWindow ? Window.Get() : nullptr,
			WindowPx,
			FPlatformTime::Seconds());
	}

	if (Surfaces.Num() == 0)
	{
		return false;
	}

	TSharedPtr<SLiquidGlassNodeSurface> Under;
	if (bResolvedWindow)
	{
		Under = FindTopSurface(Window.ToSharedRef(), WindowPx);
	}

	const TSharedPtr<SLiquidGlassNodeSurface> Previous = Hovered.Pin();
	if (Previous != Under)
	{
		if (Previous)
		{
			Previous->NotifyHovered(false, WindowPx);
		}
		if (Under)
		{
			Under->NotifyHovered(true, WindowPx);
		}
		Hovered = Under;
	}
	else if (Under)
	{
		Under->NotifyMouseMoved(WindowPx);
	}
	return false;
}

bool FLiquidGlassInputRouter::HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent)
{
	if (MouseEvent.GetEffectingButton() != EKeys::LeftMouseButton || !GetDefault<UWallpaperGlassSettings>()->bEnabled)
	{
		return false;
	}
	TSharedPtr<SWindow> Window;
	FVector2f WindowPx = FVector2f::ZeroVector;
	if (Surfaces.Num() > 0 && ResolveWindowPoint(SlateApp, MouseEvent.GetScreenSpacePosition(), Window, WindowPx))
	{
		if (const TSharedPtr<SLiquidGlassNodeSurface> Under = FindTopSurface(Window.ToSharedRef(), WindowPx))
		{
			Under->NotifyPressed(true, WindowPx);
			Pressed = Under;
		}
	}
	// Never handled here: native selection, drag and marquee keep working.
	return false;
}

bool FLiquidGlassInputRouter::HandleMouseButtonUpEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent)
{
	if (MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		if (const TSharedPtr<SLiquidGlassNodeSurface> Press = Pressed.Pin())
		{
			Press->NotifyPressed(false, MouseEvent.GetScreenSpacePosition());
		}
		Pressed.Reset();
	}
	return false;
}
