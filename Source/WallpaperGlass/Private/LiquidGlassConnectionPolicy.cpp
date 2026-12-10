#include "LiquidGlassConnectionPolicy.h"

#include "CoreGlobals.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"
#include "EdGraphSchema_K2.h"
#include "GraphEditorSettings.h"
#include "Layout/ArrangedWidget.h"
#include "LiquidGlassGraphHooks.h"
#include "LiquidGlassLOD.h"
#include "LiquidGlassSpring.h"
#include "PanelGlassFrameCoordinator.h"
#include "Rendering/DrawElements.h"
#include "SGraphPanel.h"
#include "SGraphPin.h"
#include "WallpaperGlassSettings.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SToolTip.h"
#include "Widgets/Text/STextBlock.h"

#if WALLPAPERGLASS_WITH_MATERIAL_EDITOR
#include "MaterialEditor/SGraphSubstrateMaterial.h"
#include "MaterialGraph/MaterialGraph.h"
#include "MaterialGraph/MaterialGraphSchema.h"
#include "MaterialGraphNode_Knot.h"
#include "RenderUtils.h"
#endif

namespace
{
	int32 EstimateLODFromZoom(float ZoomFactor)
	{
		// Exact thresholds matching FFixedZoomLevelsContainer in UE 5.6 SNodePanel.cpp:56-75.
		if (ZoomFactor >= 1.45f) return static_cast<int32>(EGraphRenderingLOD::FullyZoomedIn);
		if (ZoomFactor >= 0.71f) return static_cast<int32>(EGraphRenderingLOD::DefaultDetail);
		if (ZoomFactor >= 0.31f) return static_cast<int32>(EGraphRenderingLOD::MediumDetail);
		if (ZoomFactor >= 0.21f) return static_cast<int32>(EGraphRenderingLOD::LowDetail);
		return static_cast<int32>(EGraphRenderingLOD::LowestDetail);
	}

	int32 ResolvePanelOrZoomLOD(const UEdGraph* GraphObj, const FSlateWindowElementList& Elements, float ZoomFactor)
	{
		if (const FPanelGlassRecord* Record = FPanelGlassFrameCoordinator::Get().FindRecord(GraphObj, Elements))
		{
			if (Record->PassFrame == GFrameCounter)
			{
				return static_cast<int32>(Record->Params.PanelLOD);
			}
		}
		return EstimateLODFromZoom(ZoomFactor);
	}

	bool IsWireConnectionActive(
		const UEdGraph* GraphObj,
		const FSlateWindowElementList& Elements,
		const FConnectionParams& Params,
		const TSet<FEdGraphPinReference>& HoveredPins,
		const TArray<UEdGraphNode*>& PolicySelectedNodes,
		bool bDrawingPreview)
	{
		if (bDrawingPreview)
		{
			return true;
		}
		if ((Params.AssociatedPin1 && HoveredPins.Contains(Params.AssociatedPin1))
			|| (Params.AssociatedPin2 && HoveredPins.Contains(Params.AssociatedPin2)))
		{
			return true;
		}

		const UEdGraphNode* Node1 = Params.AssociatedPin1 ? Params.AssociatedPin1->GetOwningNodeUnchecked() : nullptr;
		const UEdGraphNode* Node2 = Params.AssociatedPin2 ? Params.AssociatedPin2->GetOwningNodeUnchecked() : nullptr;
		if (!Node1 && !Node2)
		{
			return false;
		}

		if (const FPanelGlassRecord* Record = FPanelGlassFrameCoordinator::Get().FindRecord(GraphObj, Elements))
		{
			if ((Node1 && Record->SelectedNodes.Contains(Node1))
				|| (Node2 && Record->SelectedNodes.Contains(Node2)))
			{
				return true;
			}
		}

		for (const UEdGraphNode* Selected : PolicySelectedNodes)
		{
			if (Selected && (Selected == Node1 || Selected == Node2))
			{
				return true;
			}
		}
		return false;
	}

	/** Draws an exact sub-arc [U0, U1] of the Cubic Hermite spline (P0, T0, P1, T1) via chain-rule reparameterization. */
	void DrawHermiteSubArc(
		FSlateWindowElementList& DrawElementsList,
		int32 LayerId,
		const FVector2f& P0,
		const FVector2f& T0,
		const FVector2f& P1,
		const FVector2f& T1,
		float U0,
		float U1,
		float Thickness,
		const FLinearColor& Color)
	{
		const float ClampedU0 = FMath::Clamp(U0, 0.0f, 1.0f);
		const float ClampedU1 = FMath::Clamp(U1, 0.0f, 1.0f);
		const float DeltaU = ClampedU1 - ClampedU0;
		if (DeltaU <= 0.004f || Color.A <= 0.002f)
		{
			return;
		}

		const FVector2f SubP0 = FMath::CubicInterp(P0, T0, P1, T1, ClampedU0);
		const FVector2f SubP1 = FMath::CubicInterp(P0, T0, P1, T1, ClampedU1);
		const FVector2f SubT0 = FMath::CubicInterpDerivative(P0, T0, P1, T1, ClampedU0) * DeltaU;
		const FVector2f SubT1 = FMath::CubicInterpDerivative(P0, T0, P1, T1, ClampedU1) * DeltaU;

		FSlateDrawElement::MakeDrawSpaceSpline(
			DrawElementsList,
			LayerId,
			SubP0,
			SubT0,
			SubP1,
			SubT1,
			Thickness,
			ESlateDrawEffect::None,
			Color);
	}

	void DrawOpticalFiberConnection(
		FSlateWindowElementList& DrawElementsList,
		int32 LayerId,
		const FVector2f& Start,
		const FVector2f& End,
		const FVector2f& SplineTangent,
		const FConnectionParams& Params,
		int32 LOD,
		bool bIsActive,
		bool& InOutAnyPulseDrawn,
		TFunctionRef<void(const FConnectionParams&)> InvokeBaseDrawConnection)
	{
		const int32 WireLayers = LiquidGlassLOD::GetWireLayerCount(LOD);
		if (WireLayers <= 1)
		{
			// LowDetail / LowestDetail: single native wire.
			InvokeBaseDrawConnection(Params);
			return;
		}

		const FVector2f StartTangent(Params.StartTangent);
		const FVector2f EndTangent(Params.EndTangent);
		const FVector2f P0Tangent = StartTangent.IsNearlyZero()
			? ((Params.StartDirection == EGPD_Output) ? SplineTangent : -SplineTangent)
			: StartTangent;
		const FVector2f P1Tangent = EndTangent.IsNearlyZero()
			? ((Params.EndDirection == EGPD_Input) ? SplineTangent : -SplineTangent)
			: EndTangent;

		const float BaseThickness = FMath::Max(Params.WireThickness, 0.75f);
		const FLinearColor& WireColor = Params.WireColor;
		const float WireAlpha = FMath::Clamp(WireColor.A, 0.0f, 1.0f);

		// Layer 1 (DefaultDetail / FullyZoomedIn only): soft outer optical halo underneath the fiber body.
		if (WireLayers >= 3)
		{
			const FLinearColor HaloColor(WireColor.R, WireColor.G, WireColor.B, WireAlpha * (bIsActive ? 0.30f : 0.14f));
			FSlateDrawElement::MakeDrawSpaceSpline(
				DrawElementsList,
				LayerId,
				Start,
				P0Tangent,
				End,
				P1Tangent,
				BaseThickness * 3.2f,
				ESlateDrawEffect::None,
				HaloColor);
		}

		// Layer 2: fiber body via base DrawConnection (preserves SplineOverlapResult hit-testing, PIE bubbles, midpoint arrows).
		FConnectionParams BodyParams = Params;
		BodyParams.WireThickness = BaseThickness * 1.35f;
		BodyParams.WireColor = FLinearColor(WireColor.R, WireColor.G, WireColor.B, WireAlpha * (bIsActive ? 0.92f : 0.78f));
		InvokeBaseDrawConnection(BodyParams);

		// Layer 3: inner optical bright core.
		FLinearColor CoreColor = FMath::Lerp(WireColor, FLinearColor::White, bIsActive ? 0.78f : 0.58f);
		CoreColor.A = WireAlpha * 0.85f;
		FSlateDrawElement::MakeDrawSpaceSpline(
			DrawElementsList,
			LayerId,
			Start,
			P0Tangent,
			End,
			P1Tangent,
			FMath::Max(1.0f, BaseThickness * 0.42f),
			ESlateDrawEffect::None,
			CoreColor);

		// Active flowing light pulse (DefaultDetail / FullyZoomedIn only).
		if (bIsActive && LiquidGlassLOD::AllowsWirePulse(LOD) && WireAlpha > 0.05f)
		{
			const EGlassTempo Tempo = GetDefault<UWallpaperGlassSettings>()->GlassTempo;
			const float PulseSpeedHz = (Tempo == EGlassTempo::Quick) ? 0.98f : 0.65f;
			const float Phase = FMath::Frac(static_cast<float>(FPlatformTime::Seconds() * static_cast<double>(PulseSpeedHz)));
			const float EndFade = FMath::Sin(Phase * UE_PI);

			FLinearColor PulseHalo = FMath::Lerp(WireColor, FLinearColor(0.42f, 0.90f, 1.0f, 1.0f), 0.72f);
			PulseHalo.A = 0.42f * EndFade * WireAlpha;
			DrawHermiteSubArc(
				DrawElementsList,
				LayerId,
				Start,
				P0Tangent,
				End,
				P1Tangent,
				Phase - 0.11f,
				Phase + 0.05f,
				BaseThickness * 4.0f,
				PulseHalo);

			const FLinearColor PulseCore(0.92f, 0.98f, 1.0f, 0.95f * EndFade * WireAlpha);
			DrawHermiteSubArc(
				DrawElementsList,
				LayerId,
				Start,
				P0Tangent,
				End,
				P1Tangent,
				Phase - 0.05f,
				Phase + 0.025f,
				FMath::Max(1.6f, BaseThickness * 1.45f),
				PulseCore);

			InOutAnyPulseDrawn = true;
		}
	}
}

// ============================================================================
// FLiquidGlassPinConnectionFactory
// ============================================================================

FConnectionDrawingPolicy* FLiquidGlassPinConnectionFactory::CreateConnectionPolicy(
	const UEdGraphSchema* Schema,
	int32 InBackLayerID,
	int32 InFrontLayerID,
	float ZoomFactor,
	const FSlateRect& InClippingRect,
	FSlateWindowElementList& InDrawElements,
	UEdGraph* InGraphObj) const
{
	if (InGraphObj)
	{
		FLiquidGlassGraphHooks::Get().EnsureGraphWatchedOnce(InGraphObj);
	}

	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	if (!Schema || !Settings->bEnabled || !Settings->bEnableOpticalWires)
	{
		return nullptr;
	}

	if (Schema->IsA<UEdGraphSchema_K2>())
	{
		return new FLiquidGlassKismetConnectionPolicy(
			InBackLayerID, InFrontLayerID, ZoomFactor, InClippingRect, InDrawElements, InGraphObj);
	}

#if WALLPAPERGLASS_WITH_MATERIAL_EDITOR
	if (Schema->IsA<UMaterialGraphSchema>() && Cast<UMaterialGraph>(InGraphObj) != nullptr)
	{
		return new FLiquidGlassMaterialConnectionPolicy(
			InBackLayerID, InFrontLayerID, ZoomFactor, InClippingRect, InDrawElements, InGraphObj);
	}
#endif

	return new FLiquidGlassGenericConnectionPolicy(
		InBackLayerID, InFrontLayerID, ZoomFactor, InClippingRect, InDrawElements, InGraphObj);
}

// ============================================================================
// FLiquidGlassKismetConnectionPolicy
// ============================================================================

FLiquidGlassKismetConnectionPolicy::FLiquidGlassKismetConnectionPolicy(
	int32 InBackLayerID,
	int32 InFrontLayerID,
	float InZoomFactor,
	const FSlateRect& InClippingRect,
	FSlateWindowElementList& InDrawElements,
	UEdGraph* InGraphObj)
	: FKismetConnectionDrawingPolicy(InBackLayerID, InFrontLayerID, InZoomFactor, InClippingRect, InDrawElements, InGraphObj)
	, CachedLOD(ResolvePanelOrZoomLOD(InGraphObj, InDrawElements, InZoomFactor))
{
}

void FLiquidGlassKismetConnectionPolicy::DrawPreviewConnector(
	const FGeometry& PinGeometry,
	const FVector2f& StartPoint,
	const FVector2f& EndPoint,
	UEdGraphPin* Pin)
{
	TGuardValue<bool> PreviewGuard(bDrawingPreview, true);
	FKismetConnectionDrawingPolicy::DrawPreviewConnector(PinGeometry, StartPoint, EndPoint, Pin);
}

void FLiquidGlassKismetConnectionPolicy::DrawConnection(
	int32 LayerId,
	const FVector2f& Start,
	const FVector2f& End,
	const FConnectionParams& Params)
{
	const bool bIsActive = IsWireConnectionActive(
		GraphObj, DrawElementsList, Params, HoveredPins, SelectedGraphNodes, bDrawingPreview);

	DrawOpticalFiberConnection(
		DrawElementsList,
		LayerId,
		Start,
		End,
		ComputeSplineTangent(Start, End),
		Params,
		CachedLOD,
		bIsActive,
		bAnyPulseDrawn,
		[this, LayerId, &Start, &End](const FConnectionParams& EffectiveParams)
		{
			FKismetConnectionDrawingPolicy::DrawConnection(LayerId, Start, End, EffectiveParams);
		});
}

void FLiquidGlassKismetConnectionPolicy::Draw(
	TMap<TSharedRef<SWidget>, FArrangedWidget>& InPinGeometries,
	FArrangedChildren& ArrangedNodes)
{
	CachedLOD = ResolvePanelOrZoomLOD(GraphObj, DrawElementsList, ZoomFactor);
	FKismetConnectionDrawingPolicy::Draw(InPinGeometries, ArrangedNodes);

	FPanelGlassFrameCoordinator& Coordinator = FPanelGlassFrameCoordinator::Get();
	if (bAnyPulseDrawn)
	{
		Coordinator.NotifyWirePulseActive(GraphObj, DrawElementsList);
	}
	Coordinator.EmitCaptureAtWireLayerEnd(GraphObj, WireLayerID, DrawElementsList);
}

// ============================================================================
// FLiquidGlassMaterialConnectionPolicy
// ============================================================================

#if WALLPAPERGLASS_WITH_MATERIAL_EDITOR

FLiquidGlassMaterialConnectionPolicy::FLiquidGlassMaterialConnectionPolicy(
	int32 InBackLayerID,
	int32 InFrontLayerID,
	float InZoomFactor,
	const FSlateRect& InClippingRect,
	FSlateWindowElementList& InDrawElements,
	UEdGraph* InGraphObj)
	: FConnectionDrawingPolicy(InBackLayerID, InFrontLayerID, InZoomFactor, InClippingRect, InDrawElements)
	, GraphObj(InGraphObj)
	, MaterialGraph(CastChecked<UMaterialGraph>(InGraphObj))
	, MaterialGraphSchema(CastChecked<UMaterialGraphSchema>(InGraphObj->GetSchema()))
	, CachedLOD(ResolvePanelOrZoomLOD(InGraphObj, InDrawElements, InZoomFactor))
{
	ArrowImage = nullptr;
	ArrowRadius = FVector2f::ZeroVector;
	HoverDeemphasisDarkFraction = 0.4f;
}

bool FLiquidGlassMaterialConnectionPolicy::FindPinCenter(UEdGraphPin* Pin, FVector2f& OutCenter) const
{
	if (const TSharedPtr<SGraphPin>* PinWidget = PinToPinWidgetMap.Find(Pin))
	{
		if (FArrangedWidget* PinEntry = PinGeometries->Find((*PinWidget).ToSharedRef()))
		{
			OutCenter = FGeometryHelper::CenterOf(PinEntry->Geometry);
			return true;
		}
	}
	return false;
}

bool FLiquidGlassMaterialConnectionPolicy::GetAverageConnectedPosition(
	UMaterialGraphNode_Knot* Knot,
	EEdGraphPinDirection Direction,
	FVector2f& OutPos) const
{
	FVector2f Result = FVector2f::ZeroVector;
	int32 ResultCount = 0;

	UEdGraphPin* Pin = (Direction == EGPD_Input) ? Knot->GetInputPin() : Knot->GetOutputPin();
	if (!Pin)
	{
		return false;
	}
	for (UEdGraphPin* LinkedPin : Pin->LinkedTo)
	{
		FVector2f CenterPoint;
		if (FindPinCenter(LinkedPin, CenterPoint))
		{
			Result += CenterPoint;
			++ResultCount;
		}
	}

	if (ResultCount > 0)
	{
		OutPos = Result * (1.0f / static_cast<float>(ResultCount));
		return true;
	}
	return false;
}

bool FLiquidGlassMaterialConnectionPolicy::ShouldChangeTangentForKnot(UMaterialGraphNode_Knot* Knot)
{
	if (const bool* Cached = KnotToReversedDirectionMap.Find(Knot))
	{
		return *Cached;
	}

	bool bPinReversed = false;
	FVector2f AverageLeftPin = FVector2f::ZeroVector;
	FVector2f AverageRightPin = FVector2f::ZeroVector;
	FVector2f CenterPin = FVector2f::ZeroVector;
	const bool bCenterValid = Knot->GetOutputPin() && FindPinCenter(Knot->GetOutputPin(), CenterPin);
	const bool bLeftValid = GetAverageConnectedPosition(Knot, EGPD_Input, AverageLeftPin);
	const bool bRightValid = GetAverageConnectedPosition(Knot, EGPD_Output, AverageRightPin);

	if (bLeftValid && bRightValid)
	{
		bPinReversed = AverageRightPin.X < AverageLeftPin.X;
	}
	else if (bCenterValid)
	{
		if (bLeftValid)
		{
			bPinReversed = CenterPin.X < AverageLeftPin.X;
		}
		else if (bRightValid)
		{
			bPinReversed = AverageRightPin.X < CenterPin.X;
		}
	}

	KnotToReversedDirectionMap.Add(Knot, bPinReversed);
	return bPinReversed;
}

void FLiquidGlassMaterialConnectionPolicy::DetermineWiringStyle(
	UEdGraphPin* OutputPin,
	UEdGraphPin* InputPin,
	FConnectionParams& Params)
{
	Params.AssociatedPin1 = OutputPin;
	Params.AssociatedPin2 = InputPin;
	Params.WireColor = MaterialGraphSchema->ActivePinColor;

	if (Substrate::IsSubstrateEnabled()
		&& (FSubstrateWidget::HasOutputSubstrateType(OutputPin)
			|| FSubstrateWidget::HasInputSubstrateType(InputPin)
			|| FSubstrateWidget::HasInputSubstrateType(OutputPin)))
	{
		Params.WireColor = FSubstrateWidget::GetConnectionColor();
	}

	bool bInactivePin = false;
	bool bExecPin = false;
	bool bValueTypePin = false;

	if (OutputPin)
	{
		if (!MaterialGraph->IsInputActive(OutputPin))
		{
			bInactivePin = true;
		}

		if (OutputPin->PinType.PinCategory == UMaterialGraphSchema::PC_Exec)
		{
			bExecPin = true;
		}
		else if (OutputPin->PinType.PinCategory == UMaterialGraphSchema::PC_Void
			|| OutputPin->PinType.PinCategory == UMaterialGraphSchema::PC_ValueType)
		{
			bValueTypePin = true;
		}

		UEdGraphNode* OutputNode = OutputPin->GetOwningNode();
		if (UMaterialGraphNode_Knot* OutputKnotNode = Cast<UMaterialGraphNode_Knot>(OutputNode))
		{
			if (ShouldChangeTangentForKnot(OutputKnotNode))
			{
				Params.StartDirection = EGPD_Input;
			}
		}
		else if (OutputNode && (!OutputNode->IsNodeEnabled() || OutputNode->IsDisplayAsDisabledForced() || OutputNode->IsNodeUnrelated()))
		{
			bInactivePin = true;
		}
	}

	if (InputPin)
	{
		if (!MaterialGraph->IsInputActive(InputPin))
		{
			bInactivePin = true;
		}

		if (InputPin->PinType.PinCategory == UMaterialGraphSchema::PC_Exec)
		{
			bExecPin = true;
		}
		else if (InputPin->PinType.PinCategory == UMaterialGraphSchema::PC_Void
			|| InputPin->PinType.PinCategory == UMaterialGraphSchema::PC_ValueType)
		{
			bValueTypePin = true;
		}

		UEdGraphNode* InputNode = InputPin->GetOwningNode();
		if (UMaterialGraphNode_Knot* InputKnotNode = Cast<UMaterialGraphNode_Knot>(InputNode))
		{
			if (ShouldChangeTangentForKnot(InputKnotNode))
			{
				Params.EndDirection = EGPD_Output;
			}
		}
		else if (InputNode && (!InputNode->IsNodeEnabled() || InputNode->IsDisplayAsDisabledForced() || InputNode->IsNodeUnrelated()))
		{
			bInactivePin = true;
		}
	}

	if (bInactivePin)
	{
		Params.WireColor = MaterialGraphSchema->InactivePinColor;
	}
	else if (bExecPin)
	{
		Params.WireColor = Settings->ExecutionPinTypeColor;
		Params.WireThickness = Settings->DefaultExecutionWireThickness;
	}
	else if (bValueTypePin && InputPin)
	{
		Params.WireColor = MaterialGraphSchema->GetPinTypeColor(InputPin->PinType);
	}

	if (HoveredPins.Num() > 0)
	{
		ApplyHoverDeemphasis(OutputPin, InputPin, Params.WireThickness, Params.WireColor);
	}
}

TSharedPtr<IToolTip> FLiquidGlassMaterialConnectionPolicy::GetConnectionToolTip(
	const SGraphPanel& GraphPanel,
	const FGraphSplineOverlapResult& OverlapData) const
{
	TSharedPtr<SGraphPin> Pin1Widget;
	TSharedPtr<SGraphPin> Pin2Widget;
	OverlapData.GetPinWidgets(GraphPanel, Pin1Widget, Pin2Widget);

	if (!Pin1Widget || !Pin2Widget)
	{
		return FConnectionDrawingPolicy::GetConnectionToolTip(GraphPanel, OverlapData);
	}

	const FText LeftText = FText::Format(NSLOCTEXT("Unreal", "PinConnectionTooltipLeft", "<< {0}"), GetNodePinInfo(Pin1Widget));
	const FText RightText = FText::Format(NSLOCTEXT("Unreal", "PinConnectionTooltipRight", "{0} >>"), GetNodePinInfo(Pin2Widget));

	return SNew(SToolTip)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.HAlign(HAlign_Left)
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 5.0f)
			[
				SNew(STextBlock)
				.Margin(FMargin(0.0f, 0.0f, 4.0f, 0.0f))
				.Justification(ETextJustify::Left)
				.Text(LeftText)
			]
			+ SVerticalBox::Slot()
			.HAlign(HAlign_Right)
			.AutoHeight()
			.Padding(0.0f, 5.0f, 0.0f, 0.0f)
			[
				SNew(STextBlock)
				.Margin(FMargin(4.0f, 0.0f, 0.0f, 0.0f))
				.Justification(ETextJustify::Right)
				.Text(RightText)
			]
		];
}

FText FLiquidGlassMaterialConnectionPolicy::GetNodePinInfo(const TSharedPtr<SGraphPin>& PinWidget) const
{
	const UEdGraphPin* PinObj = PinWidget->GetPinObj();
	const UEdGraphNode* EdNode = PinObj->GetOwningNode();

	FString NodeTitle = EdNode->GetNodeTitle(ENodeTitleType::ListView).ToString();
	NodeTitle.RemoveFromStart(TEXT("Material Expression "));

	if (EdNode->GetCanRenameNode())
	{
		const FText NodeEditableName = EdNode->GetNodeTitle(ENodeTitleType::EditableTitle);
		NodeTitle = NodeTitle + TEXT(" (") + NodeEditableName.ToString() + TEXT(")");
	}
	const FText PinName = PinObj->GetDisplayName().IsEmptyOrWhitespace()
		? FText::FromName(PinObj->PinName)
		: PinObj->GetDisplayName();

	return FText::Format(NSLOCTEXT("Unreal", "PinConnectionTooltipPartial", "{0}\r\n{1}"), FText::FromString(NodeTitle), PinName);
}

void FLiquidGlassMaterialConnectionPolicy::DrawPreviewConnector(
	const FGeometry& PinGeometry,
	const FVector2f& StartPoint,
	const FVector2f& EndPoint,
	UEdGraphPin* Pin)
{
	TGuardValue<bool> PreviewGuard(bDrawingPreview, true);
	FConnectionDrawingPolicy::DrawPreviewConnector(PinGeometry, StartPoint, EndPoint, Pin);
}

void FLiquidGlassMaterialConnectionPolicy::DrawConnection(
	int32 LayerId,
	const FVector2f& Start,
	const FVector2f& End,
	const FConnectionParams& Params)
{
	const bool bIsActive = IsWireConnectionActive(
		GraphObj, DrawElementsList, Params, HoveredPins, SelectedGraphNodes, bDrawingPreview);

	DrawOpticalFiberConnection(
		DrawElementsList,
		LayerId,
		Start,
		End,
		ComputeSplineTangent(Start, End),
		Params,
		CachedLOD,
		bIsActive,
		bAnyPulseDrawn,
		[this, LayerId, &Start, &End](const FConnectionParams& EffectiveParams)
		{
			FConnectionDrawingPolicy::DrawConnection(LayerId, Start, End, EffectiveParams);
		});
}

void FLiquidGlassMaterialConnectionPolicy::Draw(
	TMap<TSharedRef<SWidget>, FArrangedWidget>& InPinGeometries,
	FArrangedChildren& ArrangedNodes)
{
	CachedLOD = ResolvePanelOrZoomLOD(GraphObj, DrawElementsList, ZoomFactor);
	FConnectionDrawingPolicy::Draw(InPinGeometries, ArrangedNodes);

	FPanelGlassFrameCoordinator& Coordinator = FPanelGlassFrameCoordinator::Get();
	if (bAnyPulseDrawn)
	{
		Coordinator.NotifyWirePulseActive(GraphObj, DrawElementsList);
	}
	Coordinator.EmitCaptureAtWireLayerEnd(GraphObj, WireLayerID, DrawElementsList);
}

#endif // WALLPAPERGLASS_WITH_MATERIAL_EDITOR

// ============================================================================
// FLiquidGlassGenericConnectionPolicy
// ============================================================================

FLiquidGlassGenericConnectionPolicy::FLiquidGlassGenericConnectionPolicy(
	int32 InBackLayerID,
	int32 InFrontLayerID,
	float InZoomFactor,
	const FSlateRect& InClippingRect,
	FSlateWindowElementList& InDrawElements,
	UEdGraph* InGraphObj)
	: FConnectionDrawingPolicy(InBackLayerID, InFrontLayerID, InZoomFactor, InClippingRect, InDrawElements)
	, GraphObj(InGraphObj)
	, CachedLOD(ResolvePanelOrZoomLOD(InGraphObj, InDrawElements, InZoomFactor))
{
}

void FLiquidGlassGenericConnectionPolicy::DrawPreviewConnector(
	const FGeometry& PinGeometry,
	const FVector2f& StartPoint,
	const FVector2f& EndPoint,
	UEdGraphPin* Pin)
{
	TGuardValue<bool> PreviewGuard(bDrawingPreview, true);
	FConnectionDrawingPolicy::DrawPreviewConnector(PinGeometry, StartPoint, EndPoint, Pin);
}

void FLiquidGlassGenericConnectionPolicy::DrawConnection(
	int32 LayerId,
	const FVector2f& Start,
	const FVector2f& End,
	const FConnectionParams& Params)
{
	const bool bIsActive = IsWireConnectionActive(
		GraphObj, DrawElementsList, Params, HoveredPins, SelectedGraphNodes, bDrawingPreview);

	DrawOpticalFiberConnection(
		DrawElementsList,
		LayerId,
		Start,
		End,
		ComputeSplineTangent(Start, End),
		Params,
		CachedLOD,
		bIsActive,
		bAnyPulseDrawn,
		[this, LayerId, &Start, &End](const FConnectionParams& EffectiveParams)
		{
			FConnectionDrawingPolicy::DrawConnection(LayerId, Start, End, EffectiveParams);
		});
}

void FLiquidGlassGenericConnectionPolicy::Draw(
	TMap<TSharedRef<SWidget>, FArrangedWidget>& InPinGeometries,
	FArrangedChildren& ArrangedNodes)
{
	CachedLOD = ResolvePanelOrZoomLOD(GraphObj, DrawElementsList, ZoomFactor);
	FConnectionDrawingPolicy::Draw(InPinGeometries, ArrangedNodes);

	FPanelGlassFrameCoordinator& Coordinator = FPanelGlassFrameCoordinator::Get();
	if (bAnyPulseDrawn)
	{
		Coordinator.NotifyWirePulseActive(GraphObj, DrawElementsList);
	}
	Coordinator.EmitCaptureAtWireLayerEnd(GraphObj, WireLayerID, DrawElementsList);
}
