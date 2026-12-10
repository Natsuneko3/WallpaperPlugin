#pragma once

#include "CoreMinimal.h"
#include "Widgets/SWidget.h"

class SLiquidGlassNodeSurface;

// Keep native text widgets and their bound attributes intact; only wrap painting.
class FGlassTextDecoration
{
public:
	~FGlassTextDecoration();
	void Update(const TSharedRef<SWidget>& Root, const TSharedRef<SLiquidGlassNodeSurface>& Surface);
	void InvalidatePaint();
	void Restore();

private:
	struct FEntry
	{
		TWeakPtr<SWidget> Owner;
		TSharedPtr<SWidget> Original;
		TSharedPtr<SWidget> Wrapper;
	};
	void Visit(const TSharedRef<SWidget>& Owner, const TSharedRef<SLiquidGlassNodeSurface>& Surface);
	TArray<FEntry> Entries;
};
