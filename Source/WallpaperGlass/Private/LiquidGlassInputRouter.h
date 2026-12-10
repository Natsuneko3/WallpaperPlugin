#pragma once

#include "CoreMinimal.h"
#include "Framework/Application/IInputProcessor.h"

class SLiquidGlassNodeSurface;
class SWindow;

/**
 * Event driven hover / press source for glass nodes.
 *
 * Node surfaces are HitTestInvisible and never tick, so a lightweight input pre-processor observes the pointer
 * (it never consumes an event: UE drag, marquee and context menus pass through 100% untouched) and wakes the
 * matching surface through its NotifyHovered / NotifyPressed callbacks, which register the spring ActiveTimer.
 */
class FLiquidGlassInputRouter : public IInputProcessor
{
public:
	static FLiquidGlassInputRouter& Get();

	/** Registers the pre-processor with Slate. Safe to call repeatedly. */
	void Install();
	/** Unregisters the pre-processor and forgets every surface. */
	void Uninstall();
	bool IsInstalled() const { return bInstalled; }

	void Register(const TSharedRef<SLiquidGlassNodeSurface>& Surface);
	int32 NumRegisteredSurfaces() const { return Surfaces.Num(); }

	// IInputProcessor
	virtual void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override {}
	virtual bool HandleMouseMoveEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override;
	virtual bool HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override;
	virtual bool HandleMouseButtonUpEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override;
	virtual const TCHAR* GetDebugName() const override { return TEXT("LiquidGlassInputRouter"); }

private:
	/** Screen position -> topmost window under the pointer and its pixel-space position. */
	bool ResolveWindowPoint(FSlateApplication& SlateApp, const FVector2f& ScreenPos, TSharedPtr<SWindow>& OutWindow, FVector2f& OutWindowPx) const;
	TSharedPtr<SLiquidGlassNodeSurface> FindTopSurface(const TSharedRef<SWindow>& Window, const FVector2f& WindowPx);

	TArray<TWeakPtr<SLiquidGlassNodeSurface>> Surfaces;
	TWeakPtr<SLiquidGlassNodeSurface> Hovered;
	TWeakPtr<SLiquidGlassNodeSurface> Pressed;
	FVector2f LastMouseScreenPos = FVector2f::ZeroVector;
	bool bHasLastMouseScreenPos = false;
	bool bInstalled = false;
};
