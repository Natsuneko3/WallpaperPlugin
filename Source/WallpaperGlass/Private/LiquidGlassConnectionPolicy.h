#pragma once

#include "CoreMinimal.h"
#include "BlueprintConnectionDrawingPolicy.h"
#include "ConnectionDrawingPolicy.h"
#include "EdGraphUtilities.h"

class FArrangedChildren;
class FArrangedWidget;
class FSlateRect;
class FSlateWindowElementList;
class IToolTip;
class SGraphPanel;
class SGraphPin;
class SWidget;
class UEdGraph;
class UEdGraphPin;
class UEdGraphSchema;

#if WALLPAPERGLASS_WITH_MATERIAL_EDITOR
class UMaterialGraph;
class UMaterialGraphNode_Knot;
class UMaterialGraphSchema;
#endif

/**
 * PreDefault FGraphPanelPinConnectionFactory that upgrades Blueprint, Material, and generic graph
 * wires to 3-layer optical fibers with flowing selection/hover light pulses, and triggers the
 * single per-panel RDG snapshot at the tail of WireLayerId (refracting all wires with zero node-shadow pollution).
 */
class FLiquidGlassPinConnectionFactory : public FGraphPanelPinConnectionFactory
{
public:
	virtual FConnectionDrawingPolicy* CreateConnectionPolicy(
		const UEdGraphSchema* Schema,
		int32 InBackLayerID,
		int32 InFrontLayerID,
		float ZoomFactor,
		const FSlateRect& InClippingRect,
		FSlateWindowElementList& InDrawElements,
		UEdGraph* InGraphObj) const override;
};

/**
 * Blueprint (UEdGraphSchema_K2) optical fiber connection drawing policy.
 * Inherits FKismetConnectionDrawingPolicy to preserve 100% of PIE execution trace animations,
 * knot tangent flipping, incompatible pin dimming, and midpoint arrows.
 */
class FLiquidGlassKismetConnectionPolicy : public FKismetConnectionDrawingPolicy
{
public:
	FLiquidGlassKismetConnectionPolicy(
		int32 InBackLayerID,
		int32 InFrontLayerID,
		float InZoomFactor,
		const FSlateRect& InClippingRect,
		FSlateWindowElementList& InDrawElements,
		UEdGraph* InGraphObj);

	virtual void DrawConnection(int32 LayerId, const FVector2f& Start, const FVector2f& End, const FConnectionParams& Params) override;
	virtual void DrawPreviewConnector(const FGeometry& PinGeometry, const FVector2f& StartPoint, const FVector2f& EndPoint, UEdGraphPin* Pin) override;
	virtual void Draw(TMap<TSharedRef<SWidget>, FArrangedWidget>& InPinGeometries, FArrangedChildren& ArrangedNodes) override;

private:
	int32 CachedLOD = 3;
	bool bDrawingPreview = false;
	bool bAnyPulseDrawn = false;
};

#if WALLPAPERGLASS_WITH_MATERIAL_EDITOR
/**
 * Material graph (UMaterialGraphSchema) optical fiber connection drawing policy.
 * Preserves MaterialGraph active/inactive/exec/value-type/Substrate wire colors, knot tangent
 * reversal, and two-way connection tooltips while upgrading splines to 3-layer optical fibers.
 */
class FLiquidGlassMaterialConnectionPolicy : public FConnectionDrawingPolicy
{
public:
	FLiquidGlassMaterialConnectionPolicy(
		int32 InBackLayerID,
		int32 InFrontLayerID,
		float InZoomFactor,
		const FSlateRect& InClippingRect,
		FSlateWindowElementList& InDrawElements,
		UEdGraph* InGraphObj);

	virtual TSharedPtr<IToolTip> GetConnectionToolTip(const SGraphPanel& GraphPanel, const FGraphSplineOverlapResult& OverlapData) const override;
	virtual void DetermineWiringStyle(UEdGraphPin* OutputPin, UEdGraphPin* InputPin, FConnectionParams& Params) override;
	virtual void DrawConnection(int32 LayerId, const FVector2f& Start, const FVector2f& End, const FConnectionParams& Params) override;
	virtual void DrawPreviewConnector(const FGeometry& PinGeometry, const FVector2f& StartPoint, const FVector2f& EndPoint, UEdGraphPin* Pin) override;
	virtual void Draw(TMap<TSharedRef<SWidget>, FArrangedWidget>& InPinGeometries, FArrangedChildren& ArrangedNodes) override;

private:
	bool ShouldChangeTangentForKnot(UMaterialGraphNode_Knot* Knot);
	bool GetAverageConnectedPosition(UMaterialGraphNode_Knot* Knot, EEdGraphPinDirection Direction, FVector2f& OutPos) const;
	bool FindPinCenter(UEdGraphPin* Pin, FVector2f& OutCenter) const;
	FText GetNodePinInfo(const TSharedPtr<SGraphPin>& PinWidget) const;

	UEdGraph* GraphObj = nullptr;
	UMaterialGraph* MaterialGraph = nullptr;
	const UMaterialGraphSchema* MaterialGraphSchema = nullptr;
	TMap<UMaterialGraphNode_Knot*, bool> KnotToReversedDirectionMap;
	int32 CachedLOD = 3;
	bool bDrawingPreview = false;
	bool bAnyPulseDrawn = false;
};
#endif

/**
 * Generic optical fiber connection drawing policy for graphs whose schema does not supply a custom policy.
 */
class FLiquidGlassGenericConnectionPolicy : public FConnectionDrawingPolicy
{
public:
	FLiquidGlassGenericConnectionPolicy(
		int32 InBackLayerID,
		int32 InFrontLayerID,
		float InZoomFactor,
		const FSlateRect& InClippingRect,
		FSlateWindowElementList& InDrawElements,
		UEdGraph* InGraphObj);

	virtual void DrawConnection(int32 LayerId, const FVector2f& Start, const FVector2f& End, const FConnectionParams& Params) override;
	virtual void DrawPreviewConnector(const FGeometry& PinGeometry, const FVector2f& StartPoint, const FVector2f& EndPoint, UEdGraphPin* Pin) override;
	virtual void Draw(TMap<TSharedRef<SWidget>, FArrangedWidget>& InPinGeometries, FArrangedChildren& ArrangedNodes) override;

private:
	UEdGraph* GraphObj = nullptr;
	int32 CachedLOD = 3;
	bool bDrawingPreview = false;
	bool bAnyPulseDrawn = false;
};
