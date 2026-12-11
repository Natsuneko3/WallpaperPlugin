#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Brushes/SlateColorBrush.h"
#include "ConnectionDrawingPolicy.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode_Documentation.h"
#include "EdGraphNode_Comment.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Framework/Application/SlateApplication.h"
#include "K2Node_IfThenElse.h"
#include "K2Node_Knot.h"
#include "Layout/Children.h"
#include "Layout/SlateRect.h"
#include "LiquidGlassConnectionPolicy.h"
#include "LiquidGlassDrawData.h"
#include "LiquidGlassGraphHooks.h"
#include "LiquidGlassLOD.h"
#include "LiquidGlassNodePacking.h"
#include "LiquidGlassPinStyle.h"
#include "LiquidGlassSpring.h"
#include "PanelGlassDrawers.h"
#include "PanelGlassFrameCoordinator.h"
#include "Rendering/DrawElements.h"
#include "RenderingThread.h"
#include "RHI.h"
#include "SGraphNode.h"
#include "SGraphPanel.h"
#include "Slate/WidgetRenderer.h"
#include "SLiquidGlassNodeSurface.h"
#include "SNodePanel.h"
#include "Styling/AppStyle.h"
#include "Styling/SlateTypes.h"
#include "TextureResource.h"
#include "UObject/StrongObjectPtr.h"
#include "WallpaperGlassSettings.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

#if WALLPAPERGLASS_WITH_MATERIAL_EDITOR
#include "GraphEditor.h"
#include "IMaterialEditor.h"
#include "MaterialEditorModule.h"
#include "MaterialGraph/MaterialGraph.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#endif

#include <cstddef>
#include <type_traits>

namespace LiquidGlassTestUtils
{
	/** Restores UWallpaperGlassSettings CDO values after a test finishes. */
	struct FScopedGlassSettings
	{
		UWallpaperGlassSettings* Settings = GetMutableDefault<UWallpaperGlassSettings>();
		const bool bOrigEnabled = Settings->bEnabled;
		const bool bOrigBlackText = Settings->bBlackNodeText;
		const float OrigCornerRadius = Settings->CornerRadius;
		const float OrigHighlightStrength = Settings->HighlightStrength;
		const float OrigGlassOpacity = Settings->GlassOpacity;
		const float OrigTintVeil = Settings->TintVeil;
		const float OrigChromaticDispersion = Settings->ChromaticDispersion;
		const EGlassTempo OrigTempo = Settings->GlassTempo;
		const bool bOrigPull = Settings->bEnablePullPhysics;
		const bool bOrigBackbuffer = Settings->bEnableBackbufferRefraction;
		const bool bOrigWires = Settings->bEnableOpticalWires;
		const bool bOrigPins = Settings->bEnableGlassPins;
		const float OrigBeamProximityRadius = Settings->BorderBeamProximityRadiusPx;
		const float OrigBeamIntensity = Settings->BorderBeamIntensity;
		const float OrigBeamRotationPeriod = Settings->BorderBeamRotationPeriod;
		const float OrigBeamBloomSpread = Settings->BorderBeamBloomSpreadPx;
		const EBorderBeamPalette OrigBeamPalette = Settings->BorderBeamPalette;

		~FScopedGlassSettings()
		{
			Settings->bEnabled = bOrigEnabled;
			Settings->bBlackNodeText = bOrigBlackText;
			Settings->CornerRadius = OrigCornerRadius;
			Settings->HighlightStrength = OrigHighlightStrength;
			Settings->GlassOpacity = OrigGlassOpacity;
			Settings->TintVeil = OrigTintVeil;
			Settings->ChromaticDispersion = OrigChromaticDispersion;
			Settings->GlassTempo = OrigTempo;
			Settings->bEnablePullPhysics = bOrigPull;
			Settings->bEnableBackbufferRefraction = bOrigBackbuffer;
			Settings->bEnableOpticalWires = bOrigWires;
			Settings->bEnableGlassPins = bOrigPins;
			Settings->BorderBeamProximityRadiusPx = OrigBeamProximityRadius;
			Settings->BorderBeamIntensity = OrigBeamIntensity;
			Settings->BorderBeamRotationPeriod = OrigBeamRotationPeriod;
			Settings->BorderBeamBloomSpreadPx = OrigBeamBloomSpread;
			Settings->BorderBeamPalette = OrigBeamPalette;
			FLiquidGlassPinStyle::Get().RefreshFromSettings();
		}
	};

	int32 CountBackdropWidgets(const TSharedRef<SWidget>& Widget)
	{
		int32 Count = (Widget->GetType() == TEXT("SGlassWindowBackdrop")) ? 1 : 0;
		if (FChildren* Children = Widget->GetChildren())
		{
			for (int32 Index = 0; Index < Children->Num(); ++Index)
			{
				Count += CountBackdropWidgets(Children->GetChildAt(Index));
			}
		}
		return Count;
	}

	int32 CountTextWrappers(const TSharedRef<SWidget>& Widget)
	{
		int32 Count = (Widget->GetType() == TEXT("SGlassTextTint")) ? 1 : 0;
		if (FChildren* Children = Widget->GetChildren())
		{
			for (int32 Index = 0; Index < Children->Num(); ++Index)
			{
				Count += CountTextWrappers(Children->GetChildAt(Index));
			}
		}
		return Count;
	}
}

// ============================================================================
// 1. 64-Byte POD Layout & Bit-Accurate Packing
// ============================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FLiquidGlassPODLayoutTest,
	"Wallpaper.Glass.PODLayoutAndPacking",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiquidGlassPODLayoutTest::RunTest(const FString&)
{
	TestEqual(TEXT("FGlassNodeDrawData is exactly 64 bytes (1 GPU cache line)"), sizeof(FGlassNodeDrawData), static_cast<size_t>(64));
	TestEqual(TEXT("FGlassNodeDrawData is 16-byte aligned"), alignof(FGlassNodeDrawData), static_cast<size_t>(16));
	TestTrue(TEXT("FGlassNodeDrawData is trivially copyable"), std::is_trivially_copyable_v<FGlassNodeDrawData>);
	TestTrue(TEXT("FGlassNodeDrawData has standard layout"), std::is_standard_layout_v<FGlassNodeDrawData>);
	TestEqual(TEXT("RectMinSize offset is 0"), offsetof(FGlassNodeDrawData, RectMinSize), static_cast<size_t>(0));
	TestEqual(TEXT("DeformInvMat offset is 16"), offsetof(FGlassNodeDrawData, DeformInvMat), static_cast<size_t>(16));
	TestEqual(TEXT("InteractionParams offset is 32"), offsetof(FGlassNodeDrawData, InteractionParams), static_cast<size_t>(32));
	TestEqual(TEXT("PackedMeta offset is 48"), offsetof(FGlassNodeDrawData, PackedMeta), static_cast<size_t>(48));

	LiquidGlassPacking::FNodePackInput Input;
	Input.RectMinPx = FVector2f(128.5f, 256.25f);
	Input.RectSizePx = FVector2f(320.0f, 180.0f);
	Input.DeformInvMat = FVector4f(0.92f, -0.04f, -0.04f, 1.09f);
	Input.PullShiftPx = FVector2f(7.5f, -4.25f);
	Input.MouseLocalUV = FVector2f(0.35f, 0.72f);
	Input.HeaderColor = FLinearColor(0.20f, 0.60f, 0.90f, 1.0f);
	Input.HeaderHeightRatio = 0.18f;
	Input.HoverAlpha = 0.80f;
	Input.GlowAlpha = 0.65f;
	Input.PressAlpha = 0.90f;
	Input.BeamAlpha = 0.72f;
	Input.CornerRadiusPx = 16.0f;
	Input.ZoomFactor = 1.25f;
	Input.TintVeil = 0.30f;
	Input.GlassOpacity = 0.95f;
	Input.LOD = static_cast<uint8>(EGraphRenderingLOD::FullyZoomedIn);
	Input.Flags = LiquidGlassFlags::Selected | LiquidGlassFlags::TintedHeader | LiquidGlassFlags::HasPreviewViewport | LiquidGlassFlags::HoverActive;

	const FGlassNodeDrawData Packed = LiquidGlassPacking::PackNode(Input);
	TestTrue(TEXT("RectMinSize preserved"), Packed.RectMinSize.Equals(FVector4f(128.5f, 256.25f, 320.0f, 180.0f), 1e-5f));
	TestTrue(TEXT("DeformInvMat preserved"), Packed.DeformInvMat.Equals(Input.DeformInvMat, 1e-5f));
	TestTrue(TEXT("InteractionParams preserved"), Packed.InteractionParams.Equals(FVector4f(7.5f, -4.25f, 0.35f, 0.72f), 1e-5f));

	TestTrue(TEXT("Header R unpacks within 1/255"), FMath::IsNearlyEqual(LiquidGlassPacking::UnpackUnorm8(Packed.PackedMeta.X), 0.20f, 1.0f / 255.0f));
	TestTrue(TEXT("Header G unpacks within 1/255"), FMath::IsNearlyEqual(LiquidGlassPacking::UnpackUnorm8(Packed.PackedMeta.X >> 8), 0.60f, 1.0f / 255.0f));
	TestTrue(TEXT("Header B unpacks within 1/255"), FMath::IsNearlyEqual(LiquidGlassPacking::UnpackUnorm8(Packed.PackedMeta.X >> 16), 0.90f, 1.0f / 255.0f));
	TestTrue(TEXT("Header ratio unpacks within 1/255"), FMath::IsNearlyEqual(LiquidGlassPacking::UnpackUnorm8(Packed.PackedMeta.X >> 24), 0.18f, 1.0f / 255.0f));

	TestTrue(TEXT("HoverAlpha unpacks"), FMath::IsNearlyEqual(LiquidGlassPacking::UnpackUnorm8(Packed.PackedMeta.Y), 0.80f, 1.0f / 255.0f));
	TestTrue(TEXT("GlowAlpha unpacks"), FMath::IsNearlyEqual(LiquidGlassPacking::UnpackUnorm8(Packed.PackedMeta.Y >> 8), 0.65f, 1.0f / 255.0f));
	TestTrue(TEXT("PressAlpha unpacks"), FMath::IsNearlyEqual(LiquidGlassPacking::UnpackUnorm8(Packed.PackedMeta.Y >> 16), 0.90f, 1.0f / 255.0f));
	TestTrue(TEXT("BeamAlpha unpacks from PackedMeta.Y byte 3"), FMath::IsNearlyEqual(LiquidGlassPacking::UnpackUnorm8(Packed.PackedMeta.Y >> 24), 0.72f, 1.0f / 255.0f));

	const FGlassNodeDrawData DefaultPacked = LiquidGlassPacking::PackNode(LiquidGlassPacking::FNodePackInput());
	TestEqual(TEXT("Default BeamAlpha packs to zero"), (DefaultPacked.PackedMeta.Y >> 24) & 0xFFu, 0u);

	TestEqual(TEXT("BeamPalette Colorful parity"), static_cast<uint8>(EBorderBeamPalette::Colorful), LiquidGlassBeamPalette::Colorful);
	TestEqual(TEXT("BeamPalette Ocean parity"), static_cast<uint8>(EBorderBeamPalette::Ocean), LiquidGlassBeamPalette::Ocean);
	TestEqual(TEXT("BeamPalette Sunset parity"), static_cast<uint8>(EBorderBeamPalette::Sunset), LiquidGlassBeamPalette::Sunset);
	TestEqual(TEXT("BeamPalette Aurora parity"), static_cast<uint8>(EBorderBeamPalette::Aurora), LiquidGlassBeamPalette::Aurora);
	TestEqual(TEXT("BeamPalette Monochrome parity"), static_cast<uint8>(EBorderBeamPalette::Monochrome), LiquidGlassBeamPalette::Monochrome);

	float UnpackedRadius = 0.0f;
	float UnpackedZoom = 0.0f;
	LiquidGlassPacking::UnpackHalf2(Packed.PackedMeta.Z, UnpackedRadius, UnpackedZoom);
	TestTrue(TEXT("Half16 CornerRadiusPx unpacks accurately"), FMath::IsNearlyEqual(UnpackedRadius, 16.0f, 1e-2f));
	TestTrue(TEXT("Half16 ZoomFactor unpacks accurately"), FMath::IsNearlyEqual(UnpackedZoom, 1.25f, 1e-3f));

	TestTrue(TEXT("TintVeil unpacks"), FMath::IsNearlyEqual(LiquidGlassPacking::UnpackUnorm8(Packed.PackedMeta.W), 0.30f, 1.0f / 255.0f));
	TestTrue(TEXT("GlassOpacity unpacks"), FMath::IsNearlyEqual(LiquidGlassPacking::UnpackUnorm8(Packed.PackedMeta.W >> 8), 0.95f, 1.0f / 255.0f));
	TestEqual(TEXT("LOD byte preserved"), LiquidGlassPacking::GetLODByte(Packed), static_cast<uint32>(EGraphRenderingLOD::FullyZoomedIn));
	TestEqual(TEXT("Flags byte preserved"), LiquidGlassPacking::GetFlagsByte(Packed), Input.Flags);

	return true;
}

// ============================================================================
// 2. Analytic Damped Spring Convergence, Overshoot, Stability & Tempo
// ============================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FLiquidGlassSpringPhysicsTest,
	"Wallpaper.Glass.SpringPhysicsAndTempo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiquidGlassSpringPhysicsTest::RunTest(const FString&)
{
	// Identity deformation at rest
	{
		FLiquidGlassSpringState RestSpring;
		TestTrue(TEXT("Fresh spring starts at rest"), RestSpring.IsAtRest());
		FVector4f InvMat;
		FVector2f Shift;
		RestSpring.ComputeShaderDeform(InvMat, Shift, 260.0f);
		TestTrue(TEXT("Resting inverse deformation matrix is identity (1,0,0,1)"), InvMat.Equals(FVector4f(1.0f, 0.0f, 0.0f, 1.0f), 1e-5f));
		TestTrue(TEXT("Resting pull shift is zero"), Shift.IsNearlyZero(1e-5f));
	}

	// Under-damped overshoot (zeta = 0.6 < 1.0) & convergence to exact rest
	{
		FLiquidGlassSpringState Spring;
		Spring.PullOffsetPx = FVector2f(18.0f, 0.0f);
		Spring.TargetPullPx = FVector2f::ZeroVector;

		float MinX = 18.0f;
		bool bConverged = false;
		int32 Steps = 0;
		for (; Steps < 180; ++Steps)
		{
			const bool bStillMoving = Spring.Step(1.0f / 60.0f, EGlassTempo::Default, /*bEnablePullPhysics=*/true);
			MinX = FMath::Min(MinX, Spring.PullOffsetPx.X);
			if (!bStillMoving)
			{
				bConverged = true;
				break;
			}
		}

		TestTrue(TEXT("Under-damped spring exhibits soft overshoot past 0"), MinX < -0.15f);
		TestTrue(TEXT("Spring converges cleanly and signals ActiveTimer stop"), bConverged);
		TestTrue(TEXT("Converged spring reports IsAtRest"), Spring.IsAtRest());
		TestTrue(TEXT("Converged pull offset snaps cleanly to zero"), Spring.PullOffsetPx.IsZero());
		TestTrue(TEXT("Converged pull velocity snaps cleanly to zero"), Spring.PullVelocity.IsZero());
	}

	// Unconditional numerical stability under extreme frame-time spikes
	{
		FLiquidGlassSpringState LagSpring;
		LagSpring.OnHoverEnter(FVector2f(0.25f, 0.25f));
		LagSpring.OnPressDown(FVector2f(0.25f, 0.25f));
		LagSpring.OnDragDelta(FVector2f(200.0f, -150.0f), 22.0f);
		LagSpring.OnPressRelease();
		LagSpring.OnHoverLeave();

		for (int32 i = 0; i < 40; ++i)
		{
			LagSpring.Step(2.5f, EGlassTempo::Default, /*bEnablePullPhysics=*/true);
			TestFalse(TEXT("No NaN in PullOffsetPx under huge dt"), LagSpring.PullOffsetPx.ContainsNaN());
			TestFalse(TEXT("No NaN in PressValue under huge dt"), FMath::IsNaN(LagSpring.PressValue));
		}
		TestTrue(TEXT("Huge-dt spring settles cleanly to rest"), LagSpring.IsAtRest());
	}

	// Tempo scaling: Quick (250ms, 1.52x) settles strictly faster than Default (380ms, 1.0x)
	{
		TestTrue(TEXT("Quick tempo scale is 380/250 = 1.52"),
			FMath::IsNearlyEqual(FLiquidGlassSpringState::GetTempoScale(EGlassTempo::Quick), 380.0f / 250.0f, 1e-4f));

		auto CountStepsToRest = [](EGlassTempo Tempo) -> int32
		{
			FLiquidGlassSpringState S;
			S.OnHoverEnter(FVector2f(0.5f, 0.5f));
			S.OnPressDown(FVector2f(0.5f, 0.5f));
			S.OnDragDelta(FVector2f(40.0f, 0.0f), 20.0f);
			S.Step(1.0f / 120.0f, Tempo, true);
			S.OnPressRelease();
			S.OnHoverLeave();

			for (int32 StepIdx = 1; StepIdx <= 400; ++StepIdx)
			{
				const bool bMoving = S.Step(1.0f / 120.0f, Tempo, true);
				if (!bMoving)
				{
					return StepIdx;
				}
			}
			return 400;
		};

		const int32 DefaultRestSteps = CountStepsToRest(EGlassTempo::Default);
		const int32 QuickRestSteps = CountStepsToRest(EGlassTempo::Quick);

		TestTrue(TEXT("Quick tempo settles to 0-tick rest strictly sooner than Default"), QuickRestSteps > 0 && QuickRestSteps < DefaultRestSteps);
	}

	// Area-preserving axial stretch & press scale in ComputeShaderDeform
	{
		FLiquidGlassSpringState DeformSpring;
		DeformSpring.PullOffsetPx = FVector2f(12.0f, 9.0f); // arbitrary diagonal pull
		DeformSpring.PressValue = 0.0f;

		FVector4f InvMat;
		FVector2f Shift;
		DeformSpring.ComputeShaderDeform(InvMat, Shift, 300.0f);
		const float Det = InvMat.X * InvMat.W - InvMat.Y * InvMat.Z;
		TestTrue(TEXT("Pure pull deformation is area-preserving (det(M^-1) == 1)"), FMath::IsNearlyEqual(Det, 1.0f, 1e-4f));
		TestTrue(TEXT("Symmetric 2x2 inverse deformation matrix"), FMath::IsNearlyEqual(InvMat.Y, InvMat.Z, 1e-6f));

		DeformSpring.PullOffsetPx = FVector2f::ZeroVector;
		DeformSpring.PressValue = 1.0f;
		DeformSpring.ComputeShaderDeform(InvMat, Shift, 300.0f);
		const float ExpectedInvPress = 1.0f / FLiquidGlassSpringState::PressScaleMin;
		TestTrue(TEXT("Pressed state shrinks shell isotropically via inverse scale > 1"),
			FMath::IsNearlyEqual(InvMat.X, ExpectedInvPress, 1e-4f) && FMath::IsNearlyEqual(InvMat.W, ExpectedInvPress, 1e-4f));
	}

	return true;
}

// ============================================================================
// 3. Five-Tier EGraphRenderingLOD Degradation Matrix
// ============================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FLiquidGlassFiveTierLODTest,
	"Wallpaper.Glass.FiveTierLOD",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiquidGlassFiveTierLODTest::RunTest(const FString&)
{
	TestEqual(TEXT("LowestDetail enum parity"), static_cast<int32>(LiquidGlassLODLevel::LowestDetail), static_cast<int32>(EGraphRenderingLOD::LowestDetail));
	TestEqual(TEXT("LowDetail enum parity"), static_cast<int32>(LiquidGlassLODLevel::LowDetail), static_cast<int32>(EGraphRenderingLOD::LowDetail));
	TestEqual(TEXT("MediumDetail enum parity"), static_cast<int32>(LiquidGlassLODLevel::MediumDetail), static_cast<int32>(EGraphRenderingLOD::MediumDetail));
	TestEqual(TEXT("DefaultDetail enum parity"), static_cast<int32>(LiquidGlassLODLevel::DefaultDetail), static_cast<int32>(EGraphRenderingLOD::DefaultDetail));
	TestEqual(TEXT("FullyZoomedIn enum parity"), static_cast<int32>(LiquidGlassLODLevel::FullyZoomedIn), static_cast<int32>(EGraphRenderingLOD::FullyZoomedIn));

	// Disabled always resolves to NativeBody
	for (int32 Lod = 0; Lod <= 4; ++Lod)
	{
		TestEqual(TEXT("Disabled glass resolves to NativeBody"),
			LiquidGlassLOD::ResolveRenderPath(Lod, /*bGlassEnabled=*/false),
			LiquidGlassLOD::ERenderPath::NativeBody);
	}

	// LowestDetail (0) & LowDetail (1): 0 RDG passes, FlatRoundedBox fallback, 1 wire layer, 0 physics
	for (int32 LowLod : { static_cast<int32>(EGraphRenderingLOD::LowestDetail), static_cast<int32>(EGraphRenderingLOD::LowDetail) })
	{
		TestEqual(TEXT("Low/Lowest resolves to FlatRoundedBox"), LiquidGlassLOD::ResolveRenderPath(LowLod, true), LiquidGlassLOD::ERenderPath::FlatRoundedBox);
		TestFalse(TEXT("Low/Lowest skips RDG snapshot"), LiquidGlassLOD::NeedsSnapshot(LowLod));
		TestEqual(TEXT("Low/Lowest uses 0 blur passes"), LiquidGlassLOD::GetBlurPassCount(LowLod), 0);
		TestEqual(TEXT("Low/Lowest uses 1 native wire layer"), LiquidGlassLOD::GetWireLayerCount(LowLod), 1);
		TestFalse(TEXT("Low/Lowest disables pull physics"), LiquidGlassLOD::AllowsPullPhysics(LowLod));
		TestFalse(TEXT("Low/Lowest disables press physics"), LiquidGlassLOD::AllowsPressPhysics(LowLod));
		TestFalse(TEXT("Low/Lowest disables wire pulse"), LiquidGlassLOD::AllowsWirePulse(LowLod));
		TestFalse(TEXT("Low/Lowest skips Border Beam"), LiquidGlassLOD::AllowsBorderBeam(LowLod));
		TestFalse(TEXT("Low/Lowest skips Border Beam outer bloom"), LiquidGlassLOD::AllowsBorderBeamOuterBloom(LowLod));
	}

	// MediumDetail (2): 2-pass simplified pyramid, no dispersion/pull, press allowed, 2 wire layers
	const int32 MedLod = static_cast<int32>(EGraphRenderingLOD::MediumDetail);
	TestEqual(TEXT("MediumDetail resolves to GlassSimplified"), LiquidGlassLOD::ResolveRenderPath(MedLod, true), LiquidGlassLOD::ERenderPath::GlassSimplified);
	TestTrue(TEXT("MediumDetail takes RDG snapshot"), LiquidGlassLOD::NeedsSnapshot(MedLod));
	TestEqual(TEXT("MediumDetail uses 2 blur passes"), LiquidGlassLOD::GetBlurPassCount(MedLod), 2);
	TestEqual(TEXT("MediumDetail uses 2 optical wire layers"), LiquidGlassLOD::GetWireLayerCount(MedLod), 2);
	TestFalse(TEXT("MediumDetail disables pull gel stretch"), LiquidGlassLOD::AllowsPullPhysics(MedLod));
	TestTrue(TEXT("MediumDetail retains press scale"), LiquidGlassLOD::AllowsPressPhysics(MedLod));
	TestFalse(TEXT("MediumDetail disables wire pulse"), LiquidGlassLOD::AllowsWirePulse(MedLod));
	TestTrue(TEXT("MediumDetail retains lightweight Border Beam edge highlight"), LiquidGlassLOD::AllowsBorderBeam(MedLod));
	TestFalse(TEXT("MediumDetail skips Border Beam exterior outer bloom"), LiquidGlassLOD::AllowsBorderBeamOuterBloom(MedLod));

	// DefaultDetail (3) & FullyZoomedIn (4): full 4-pass pyramid, 5~6 tap shader, 3-layer fiber + pulse, full springs
	for (int32 HighLod : { static_cast<int32>(EGraphRenderingLOD::DefaultDetail), static_cast<int32>(EGraphRenderingLOD::FullyZoomedIn) })
	{
		TestEqual(TEXT("Default/FullyZoomedIn resolves to GlassFull"), LiquidGlassLOD::ResolveRenderPath(HighLod, true), LiquidGlassLOD::ERenderPath::GlassFull);
		TestTrue(TEXT("Default/FullyZoomedIn takes RDG snapshot"), LiquidGlassLOD::NeedsSnapshot(HighLod));
		TestEqual(TEXT("Default/FullyZoomedIn uses 4 Dual-Kawase passes"), LiquidGlassLOD::GetBlurPassCount(HighLod), 4);
		TestEqual(TEXT("Default/FullyZoomedIn uses 3 optical fiber layers"), LiquidGlassLOD::GetWireLayerCount(HighLod), 3);
		TestTrue(TEXT("Default/FullyZoomedIn enables pull physics"), LiquidGlassLOD::AllowsPullPhysics(HighLod));
		TestTrue(TEXT("Default/FullyZoomedIn enables press physics"), LiquidGlassLOD::AllowsPressPhysics(HighLod));
		TestTrue(TEXT("Default/FullyZoomedIn enables wire light pulse"), LiquidGlassLOD::AllowsWirePulse(HighLod));
		TestTrue(TEXT("Default/FullyZoomedIn enables Border Beam"), LiquidGlassLOD::AllowsBorderBeam(HighLod));
		TestTrue(TEXT("Default/FullyZoomedIn enables Border Beam outer bloom"), LiquidGlassLOD::AllowsBorderBeamOuterBloom(HighLod));
	}

	return true;
}

// ============================================================================
// 4. Node Decoration, Zero-Tick Invariants, Pin/Wire Factories & Full Restoration
// ============================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FLiquidGlassDecorationAndCleanupTest,
	"Wallpaper.Glass.DecorationAndCleanupRestoration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiquidGlassDecorationAndCleanupTest::RunTest(const FString&)
{
	if (!FSlateApplication::IsInitialized())
	{
		AddError(TEXT("SlateApplication must be initialized for decoration & style restoration tests."));
		return false;
	}

	LiquidGlassTestUtils::FScopedGlassSettings SettingsScope;
	SettingsScope.Settings->bEnabled = true;
	SettingsScope.Settings->bEnableOpticalWires = true;
	SettingsScope.Settings->bEnableGlassPins = true;

	// A) Node eligibility filter (comments, documentation, reroute knots excluded)
	{
		TStrongObjectPtr<UEdGraph> TempGraph(NewObject<UEdGraph>(GetTransientPackage(), NAME_None, RF_Transient));
		TempGraph->Schema = UEdGraphSchema_K2::StaticClass();

		UEdGraphNode_Comment* CommentNode = NewObject<UEdGraphNode_Comment>(TempGraph.Get());
		UEdGraphNode_Documentation* DocNode = NewObject<UEdGraphNode_Documentation>(TempGraph.Get());
		UK2Node_Knot* KnotNode = NewObject<UK2Node_Knot>(TempGraph.Get());
		UK2Node_IfThenElse* BranchNode = NewObject<UK2Node_IfThenElse>(TempGraph.Get());
		BranchNode->AllocateDefaultPins();

		TestFalse(TEXT("Comment node excluded from glass"), FLiquidGlassGraphHooks::IsNodeEligibleForGlass(CommentNode));
		TestFalse(TEXT("Documentation node excluded from glass"), FLiquidGlassGraphHooks::IsNodeEligibleForGlass(DocNode));
		TestFalse(TEXT("Reroute knot excluded from glass"), FLiquidGlassGraphHooks::IsNodeEligibleForGlass(KnotNode));
		TestTrue(TEXT("Standard K2 node eligible for glass"), FLiquidGlassGraphHooks::IsNodeEligibleForGlass(BranchNode));

		FLiquidGlassNodeFactory NodeFactory;
		TestNull(TEXT("NodeFactory returns nullptr for Comment"), NodeFactory.CreateNode(CommentNode).Get());
		TestNull(TEXT("NodeFactory returns nullptr for Knot"), NodeFactory.CreateNode(KnotNode).Get());

		TSharedPtr<SGraphNode> CreatedBranch = NodeFactory.CreateNode(BranchNode);
		TestTrue(TEXT("NodeFactory creates decorated K2 node widget"), CreatedBranch.IsValid());
		if (CreatedBranch.IsValid())
		{
			const TSharedPtr<SOverlay> FoundBody = FLiquidGlassGraphHooks::FindNodeBodyOverlay(CreatedBranch.ToSharedRef());
			TestTrue(TEXT("Decorated K2 node wraps slot 0 in SLiquidGlassNodeSurface"),
				FoundBody.IsValid() && FoundBody->GetChildren()->GetChildAt(0)->GetType() == TEXT("SLiquidGlassNodeSurface"));
		}

		// Connection policy factory toggle
		FLiquidGlassPinConnectionFactory ConnFactory;
		const TSharedRef<SWindow> DummyWindow = SNew(SWindow);
		FSlateWindowElementList DummyElements(DummyWindow);
		const FSlateRect ClipRect(0.0f, 0.0f, 800.0f, 600.0f);
		TUniquePtr<FConnectionDrawingPolicy> Policy(ConnFactory.CreateConnectionPolicy(
			GetDefault<UEdGraphSchema_K2>(), 0, 1, 1.0f, ClipRect, DummyElements, TempGraph.Get()));
		TestNotNull(TEXT("Optical wire factory creates Kismet connection policy when enabled"), Policy.Get());

		SettingsScope.Settings->bEnableOpticalWires = false;
		TUniquePtr<FConnectionDrawingPolicy> DisabledPolicy(ConnFactory.CreateConnectionPolicy(
			GetDefault<UEdGraphSchema_K2>(), 0, 1, 1.0f, ClipRect, DummyElements, TempGraph.Get()));
		TestNull(TEXT("Optical wire factory returns nullptr cleanly when disabled"), DisabledPolicy.Get());
		SettingsScope.Settings->bEnableOpticalWires = true;
	}

	// B) Body overlay decoration, zero-tick / zero-volatility / zero-RenderTransform invariants & full restoration
	FLiquidGlassGraphHooks& Hooks = FLiquidGlassGraphHooks::Get();
	Hooks.RestoreAllDecorations();

	{
		const FSlateBrush* OrigColorSpill = FAppStyle::GetBrush(TEXT("Graph.Node.ColorSpill"));
		const FSlateBrush* OrigTitleHighlight = FAppStyle::GetBrush(TEXT("Graph.Node.TitleHighlight"));

		const TSharedRef<SWindow> WindowA = SNew(SWindow);
		const TSharedRef<SWindow> WindowB = SNew(SWindow);
		const TSharedRef<SImage> BodyImage = SNew(SImage);
		const TSharedRef<STextBlock> TitleText = SNew(STextBlock).Text(FText::FromString(TEXT("Liquid Glass Node")));
		const TSharedRef<SBorder> ColorSpillBorder = SNew(SBorder).BorderImage(OrigColorSpill)[TitleText];
		const TSharedRef<SBorder> HighlightBorder = SNew(SBorder).BorderImage(OrigTitleHighlight);
		const TSharedRef<SVerticalBox> Foreground = SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()[ColorSpillBorder]
			+ SVerticalBox::Slot().AutoHeight()[HighlightBorder];

		const TSharedRef<SOverlay> BodyOverlay = SNew(SOverlay)
			+ SOverlay::Slot().Padding(4.0f)[BodyImage]
			+ SOverlay::Slot()[Foreground];
		TSharedPtr<SBorder> NodeContainer = SNew(SBorder)[BodyOverlay];

		TestTrue(TEXT("FindNodeBodyOverlay recognizes standard node layout"),
			FLiquidGlassGraphHooks::FindNodeBodyOverlay(NodeContainer.ToSharedRef()) == BodyOverlay);

		SLiquidGlassNodeSurface* Surface = Hooks.DecorateBodyOverlay(
			BodyOverlay, NodeContainer.ToSharedRef(), nullptr, WindowA);
		if (!TestNotNull(TEXT("DecorateBodyOverlay attaches SLiquidGlassNodeSurface"), Surface))
		{
			return false;
		}

		// Strict architectural invariants: 0 SetCanTick, 0 ForceVolatile, 0 SetRenderTransform, 0 ActiveTimer at rest
		TestFalse(TEXT("SLiquidGlassNodeSurface never ticks (GetCanTick == false)"), Surface->GetCanTick());
		TestFalse(TEXT("SLiquidGlassNodeSurface is never ForceVolatile"), Surface->IsVolatile());
		TestFalse(TEXT("SLiquidGlassNodeSurface never uses SetRenderTransform"), Surface->GetRenderTransform().IsSet());
		TestFalse(TEXT("SLiquidGlassNodeSurface has 0 ActiveTimer at rest"), Surface->HasActiveTimer());
		TestEqual(TEXT("Body slot count preserved"), BodyOverlay->GetNumWidgets(), 2);
		TestTrue(TEXT("Foreground box stays above glass surface"), BodyOverlay->GetChildren()->GetChildAt(1) == Foreground);
		TestEqual(TEXT("Text block wrapped once by SGlassTextTint"), LiquidGlassTestUtils::CountTextWrappers(BodyOverlay), 1);
		TestEqual(TEXT("WindowA receives one clearing backdrop"), LiquidGlassTestUtils::CountBackdropWidgets(WindowA), 1);

		// Moving node to WindowB rebinds without duplicating decoration or leaking WindowA backdrop
		SLiquidGlassNodeSurface* SurfaceAfterMove = Hooks.DecorateBodyOverlay(
			BodyOverlay, NodeContainer.ToSharedRef(), nullptr, WindowB);
		Hooks.ReconcileWindowBackdrops();
		TestTrue(TEXT("Moving preserves existing SLiquidGlassNodeSurface"), SurfaceAfterMove == Surface);
		TestTrue(TEXT("Surface owner window updated to WindowB"), Surface->GetOwnerWindow() == WindowB);
		TestEqual(TEXT("Old window backdrop removed"), LiquidGlassTestUtils::CountBackdropWidgets(WindowA), 0);
		TestEqual(TEXT("New window backdrop installed"), LiquidGlassTestUtils::CountBackdropWidgets(WindowB), 1);

		// Full cleanup & restoration
		Hooks.RestoreAllDecorations();
		Hooks.ReconcileWindowBackdrops();

		TestTrue(TEXT("Original SImage restored into slot 0"), BodyOverlay->GetChildren()->GetChildAt(0) == BodyImage);
		const SOverlay::FOverlaySlot& RestoredSlot = static_cast<const SOverlay::FOverlaySlot&>(BodyOverlay->GetChildren()->GetSlotAt(0));
		TestTrue(TEXT("Original slot padding restored"), RestoredSlot.GetPadding() == FMargin(4.0f));
		TestTrue(TEXT("ColorSpill border brush restored"), ColorSpillBorder->GetBorderImage() == OrigColorSpill);
		TestTrue(TEXT("TitleHighlight border brush restored"), HighlightBorder->GetBorderImage() == OrigTitleHighlight);
		TestEqual(TEXT("SGlassTextTint wrappers fully removed"), LiquidGlassTestUtils::CountTextWrappers(BodyOverlay), 0);
		TestEqual(TEXT("WindowB backdrop removed on restore"), LiquidGlassTestUtils::CountBackdropWidgets(WindowB), 0);
	}

	// C) Procedural 64x64 glass bead pin style & 100% FAppStyle restoration
	{
		FLiquidGlassPinStyle& PinStyle = FLiquidGlassPinStyle::Get();
		PinStyle.RestoreOriginalBrushes();

		const FSlateBrush OrigConnected = *FAppStyle::GetBrush(TEXT("Graph.Pin.Connected_VarA"));
		const FSlateBrush OrigHover = *FAppStyle::GetBrush(TEXT("Graph.Pin.BackgroundHovered"));

		SettingsScope.Settings->bEnabled = true;
		SettingsScope.Settings->bEnableGlassPins = true;
		PinStyle.RefreshFromSettings();

		TestTrue(TEXT("Glass pin style applied when enabled"), PinStyle.IsApplied());
		TestNotNull(TEXT("Procedural BeadConnected 64x64 texture generated"), PinStyle.GetBeadConnectedTexture());
		TestNotNull(TEXT("Procedural BeadDisconnected 64x64 texture generated"), PinStyle.GetBeadDisconnectedTexture());
		TestNotNull(TEXT("Procedural ExecConnected 64x64 texture generated"), PinStyle.GetExecConnectedTexture());
		TestNotNull(TEXT("Procedural ExecDisconnected 64x64 texture generated"), PinStyle.GetExecDisconnectedTexture());
		TestNotNull(TEXT("Procedural PinHoverClear 64x64 texture generated"), PinStyle.GetPinHoverClearTexture());

		if (UTexture2D* HoverTex = PinStyle.GetPinHoverClearTexture())
		{
			TestEqual(TEXT("PinHoverClear width is 64"), HoverTex->GetSizeX(), FLiquidGlassPinStyle::TextureSize);
			TestEqual(TEXT("PinHoverClear height is 64"), HoverTex->GetSizeY(), FLiquidGlassPinStyle::TextureSize);
			TestTrue(TEXT("PinHoverClear is marked RF_Transient"), HoverTex->HasAnyFlags(RF_Transient));
			TestTrue(TEXT("Graph.Pin.BackgroundHovered uses PinHoverClear texture"),
				FAppStyle::GetBrush(TEXT("Graph.Pin.BackgroundHovered"))->GetResourceObject() == HoverTex);
		}
		TestTrue(TEXT("Pin ImageSize preserved so wire endpoints do not shift"),
			FAppStyle::GetBrush(TEXT("Graph.Pin.Connected_VarA"))->ImageSize == OrigConnected.ImageSize);

		// Disable & verify 100% restoration
		SettingsScope.Settings->bEnableGlassPins = false;
		PinStyle.RefreshFromSettings();
		TestFalse(TEXT("Glass pin style unapplied when disabled"), PinStyle.IsApplied());
		TestTrue(TEXT("Graph.Pin.Connected_VarA resource restored"),
			FAppStyle::GetBrush(TEXT("Graph.Pin.Connected_VarA"))->GetResourceObject() == OrigConnected.GetResourceObject());
		TestTrue(TEXT("Graph.Pin.BackgroundHovered resource restored"),
			FAppStyle::GetBrush(TEXT("Graph.Pin.BackgroundHovered"))->GetResourceObject() == OrigHover.GetResourceObject());
	}

	return true;
}

// ============================================================================
// 5. Event-Driven Material Editor Integration (OnAssetEditorOpened + OnGraphChanged)
// ============================================================================

#if WALLPAPERGLASS_WITH_MATERIAL_EDITOR

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FLiquidGlassMaterialEditorIntegrationTest,
	"Wallpaper.Glass.EventDrivenMaterialEditor",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiquidGlassMaterialEditorIntegrationTest::RunTest(const FString&)
{
	if (!FSlateApplication::IsInitialized())
	{
		AddError(TEXT("EventDrivenMaterialEditor requires an initialized SlateApplication."));
		return false;
	}

	GetMutableDefault<UWallpaperGlassSettings>()->bEnabled = true;

	auto Material = MakeShared<TStrongObjectPtr<UMaterial>>(
		NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient));
	UMaterialExpressionConstant3Vector* Expr1 = NewObject<UMaterialExpressionConstant3Vector>(Material->Get());
	Expr1->Material = Material->Get();
	Expr1->Constant = FLinearColor(0.15f, 0.55f, 0.95f);
	Expr1->MaterialExpressionEditorX = -260;
	Material->Get()->GetEditorOnlyData()->ExpressionCollection.Expressions.Add(Expr1);
	Material->Get()->GetEditorOnlyData()->BaseColor.Connect(0, Expr1);
	Material->Get()->PostEditChange();

	TSharedRef<IMaterialEditor> Editor = FModuleManager::LoadModuleChecked<IMaterialEditorModule>(TEXT("MaterialEditor"))
		.CreateMaterialEditor(EToolkitMode::Standalone, nullptr, Material->Get());

	struct FIntegrationState
	{
		double StartTime = FPlatformTime::Seconds();
		int32 Phase = 0;
		int32 CountBeforeDynamicAdd = 0;
		double DynamicAddTime = 0.0;
	};
	TSharedRef<FIntegrationState> State = MakeShared<FIntegrationState>();

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Editor, Material, State]() -> bool
	{
		FLiquidGlassGraphHooks& Hooks = FLiquidGlassGraphHooks::Get();
		const double Now = FPlatformTime::Seconds();

		if (State->Phase == 0)
		{
			// Wait briefly for the one-shot next-frame decoration + initial Slate paint (no 0.5s blind scan!).
			const int32 Attached = Hooks.NumAttachedDecorations();
			bool bAnyPainted = false;
			for (const TUniquePtr<FLiquidGlassNodeDecoration>& Dec : Hooks.GetDecorations())
			{
				if (Dec.IsValid() && Dec->Surface.IsValid() && Dec->Surface->IsGlassReady())
				{
					bAnyPainted = true;
					break;
				}
			}

			if ((Attached < 2 || !bAnyPainted) && (Now - State->StartTime) < 4.0)
			{
				return false;
			}

			if (Attached < 2 || !bAnyPainted)
			{
				int32 GraphNodes = -1;
				int32 PanelChildren = -1;
				if (UMaterial* PreviewMat = Cast<UMaterial>(Editor->GetMaterialInterface()))
				{
					if (PreviewMat->MaterialGraph)
					{
						GraphNodes = PreviewMat->MaterialGraph->Nodes.Num();
						if (TSharedPtr<SGraphEditor> GraphEd = SGraphEditor::FindGraphEditorForGraph(PreviewMat->MaterialGraph))
						{
							if (SGraphPanel* Panel = GraphEd->GetGraphPanel())
							{
								PanelChildren = Panel->GetAllChildren() ? Panel->GetAllChildren()->Num() : -2;
							}
						}
					}
				}
				AddInfo(FString::Printf(
					TEXT("EventDrivenMaterialEditor Phase 0 diag: Attached=%d TotalDec=%d Watched=%d AnyPainted=%d GraphNodes=%d PanelChildren=%d"),
					Attached, Hooks.NumDecorations(), Hooks.NumWatchedGraphs(), bAnyPainted ? 1 : 0, GraphNodes, PanelChildren));
			}
			TestTrue(TEXT("OnAssetEditorOpened subscribed to live MaterialGraph"), Hooks.NumWatchedGraphs() >= 1);
			TestTrue(TEXT("Material root and expression nodes decorated via event hook"), Attached >= 2);
			TestTrue(TEXT("Instanced RDG glass surface painted ready in Material Editor"), bAnyPainted);

			for (const TUniquePtr<FLiquidGlassNodeDecoration>& Dec : Hooks.GetDecorations())
			{
				if (Dec.IsValid() && Dec->Surface.IsValid())
				{
					TestFalse(TEXT("Resting material glass surface has 0 ActiveTimer"), Dec->Surface->HasActiveTimer());
				}
			}

			// Dynamically add a new expression node to verify OnGraphChanged decorates it without polling!
			State->CountBeforeDynamicAdd = Attached;
			Editor->CreateNewMaterialExpression(
				UMaterialExpressionConstant3Vector::StaticClass(),
				FVector2D(-260.0, 220.0),
				/*bAutoSelect=*/false,
				/*bAutoAssignResource=*/false);
			State->DynamicAddTime = Now;
			State->Phase = 1;
			return false;
		}

		// Phase 1: confirm OnGraphChanged one-shot pass decorated the newly added expression node
		const int32 AttachedAfter = Hooks.NumAttachedDecorations();
		if (AttachedAfter <= State->CountBeforeDynamicAdd && (Now - State->DynamicAddTime) < 2.0)
		{
			return false;
		}

		TestTrue(TEXT("OnGraphChanged decorated dynamically added material node without polling"),
			AttachedAfter > State->CountBeforeDynamicAdd);

		Editor->CloseWindow(EAssetEditorCloseReason::AssetEditorHostClosed);
		return true;
	}));

	return true;
}

// ============================================================================
// 6. Cold-Start Auto-Apply & 0-Arg NotifyGraphChanged / UpdateGraphNode Regression
// ============================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FLiquidGlassStartupAutoApplyTest,
	"Wallpaper.Glass.StartupAutoApplyWithoutSettingsToggle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiquidGlassStartupAutoApplyTest::RunTest(const FString&)
{
	if (!FSlateApplication::IsInitialized())
	{
		AddError(TEXT("StartupAutoApplyWithoutSettingsToggle requires an initialized SlateApplication."));
		return false;
	}

	struct FStartupTestState
	{
		UWallpaperGlassSettings* Settings = GetMutableDefault<UWallpaperGlassSettings>();
		const bool bOrigEnabled = Settings->bEnabled;
		const bool bOrigPins = Settings->bEnableGlassPins;
		const bool bOrigWires = Settings->bEnableOpticalWires;
		FDelegateHandle SettingsChangedHandle;
		int32 SettingsChangedCount = 0;
		double PhaseStartTime = FPlatformTime::Seconds();
		int32 Phase = 0;

		~FStartupTestState()
		{
			if (SettingsChangedHandle.IsValid())
			{
				UWallpaperGlassSettings::OnSettingsChanged().Remove(SettingsChangedHandle);
				SettingsChangedHandle.Reset();
			}
			Settings->bEnabled = bOrigEnabled;
			Settings->bEnableGlassPins = bOrigPins;
			Settings->bEnableOpticalWires = bOrigWires;
			FLiquidGlassPinStyle::Get().StartupPostEngineInit();
			FLiquidGlassPinStyle::Get().RefreshFromSettings();
			FLiquidGlassGraphHooks::Get().StartupPostEngineInit();
		}
	};

	TSharedRef<FStartupTestState> State = MakeShared<FStartupTestState>();
	State->Settings->bEnabled = true;
	State->Settings->bEnableGlassPins = true;
	State->Settings->bEnableOpticalWires = true;

	// Reset both subsystems to simulate cold editor startup with bEnabled=true persisted in config.
	FLiquidGlassGraphHooks& Hooks = FLiquidGlassGraphHooks::Get();
	FLiquidGlassPinStyle& PinStyle = FLiquidGlassPinStyle::Get();
	Hooks.Shutdown();
	PinStyle.Shutdown();

	TestFalse(TEXT("Pin style starts unapplied prior to StartupPostEngineInit"), PinStyle.IsApplied());
	TestEqual(TEXT("No decorations attached prior to StartupPostEngineInit"), Hooks.NumAttachedDecorations(), 0);

	// Count any OnSettingsChanged broadcasts: the entire startup + rebuild flow MUST succeed with 0 toggles.
	State->SettingsChangedHandle = UWallpaperGlassSettings::OnSettingsChanged().AddLambda([State]()
	{
		++State->SettingsChangedCount;
	});

	auto Material = MakeShared<TStrongObjectPtr<UMaterial>>(
		NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient));
	UMaterialExpressionConstant3Vector* Expr = NewObject<UMaterialExpressionConstant3Vector>(Material->Get());
	Expr->Material = Material->Get();
	Expr->Constant = FLinearColor(0.25f, 0.70f, 0.95f);
	Expr->MaterialExpressionEditorX = -280;
	Material->Get()->GetEditorOnlyData()->ExpressionCollection.Expressions.Add(Expr);
	Material->Get()->GetEditorOnlyData()->BaseColor.Connect(0, Expr);
	Material->Get()->PostEditChange();

	// Open the Material Editor BEFORE StartupPostEngineInit so it misses live OnAssetOpenedInEditor
	// and exercises startup SyncAllOpenAssetEditors() + initial panel discovery without toggling settings.
	TSharedRef<IMaterialEditor> Editor = FModuleManager::LoadModuleChecked<IMaterialEditorModule>(TEXT("MaterialEditor"))
		.CreateMaterialEditor(EToolkitMode::Standalone, nullptr, Material->Get());

	PinStyle.StartupPostEngineInit();
	Hooks.StartupPostEngineInit();

	TestTrue(TEXT("Glass pin brushes applied automatically during StartupPostEngineInit"), PinStyle.IsApplied());
	TestEqual(TEXT("StartupPostEngineInit did not broadcast OnSettingsChanged"), State->SettingsChangedCount, 0);

	State->PhaseStartTime = FPlatformTime::Seconds();

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Editor, Material, State]() -> bool
	{
		FLiquidGlassGraphHooks& HooksRef = FLiquidGlassGraphHooks::Get();
		const double Now = FPlatformTime::Seconds();

		auto CountPaintedSurfaces = [&HooksRef]() -> int32
		{
			int32 Painted = 0;
			for (const TUniquePtr<FLiquidGlassNodeDecoration>& Dec : HooksRef.GetDecorations())
			{
				if (Dec.IsValid() && Dec->IsAttached() && Dec->Surface.IsValid() && Dec->Surface->IsGlassReady())
				{
					++Painted;
				}
			}
			return Painted;
		};

		const int32 Attached = HooksRef.NumAttachedDecorations();
		const int32 Painted = CountPaintedSurfaces();

		// Phase 0: Verify cold-start auto-decoration, window backdrop, RDG paint & OnPostTick auto-unsubscribe.
		if (State->Phase == 0)
		{
			if ((Attached < 2 || Painted < 1 || HooksRef.HasPendingPostTickPass()) && (Now - State->PhaseStartTime) < 4.0)
			{
				return false;
			}

			TestEqual(TEXT("Cold-start auto-apply required zero settings toggles"), State->SettingsChangedCount, 0);
			TestTrue(TEXT("Glass pin style stayed applied without settings toggle"), FLiquidGlassPinStyle::Get().IsApplied());
			TestTrue(TEXT("Pre-opened MaterialGraph watched automatically at startup"), HooksRef.NumWatchedGraphs() >= 1);
			TestTrue(TEXT("Material nodes decorated automatically at startup without settings toggle"), Attached >= 2);
			TestTrue(TEXT("RDG Liquid Glass surface painted ready at startup without settings toggle"), Painted >= 1);
			TestTrue(TEXT("Window clearing backdrop attached automatically at startup"), HooksRef.NumWindowBackdrops() >= 1);
			TestFalse(TEXT("Startup OnPostTick pass auto-unsubscribed once settled"), HooksRef.HasPendingPostTickPass());

			// Trigger 0-arg UEdGraph::NotifyGraphChanged() (Action.Graph == nullptr), reproducing
			// FMaterialEditor::Tick -> UpdateGraphNodeStates() / UMaterialGraph::RebuildGraph() purging SGraphPanel.
			UMaterial* PreviewMat = Cast<UMaterial>(Editor->GetMaterialInterface());
			if (!TestNotNull(TEXT("MaterialEditor owns live PreviewMaterial"), PreviewMat)
				|| !TestTrue(TEXT("PreviewMaterial owns live MaterialGraph"), PreviewMat->MaterialGraph != nullptr))
			{
				Editor->CloseWindow(EAssetEditorCloseReason::AssetEditorHostClosed);
				return true;
			}

			PreviewMat->MaterialGraph->NotifyGraphChanged();
			TestTrue(TEXT("0-arg NotifyGraphChanged (Action.Graph == nullptr) schedules one-shot pass for watched graph"),
				HooksRef.HasPendingPostTickPass());

			State->PhaseStartTime = Now;
			State->Phase = 1;
			return false;
		}

		// Phase 1: Verify automatic re-decoration & RDG paint after 0-arg NotifyGraphChanged() purges SGraphPanel.
		if (State->Phase == 1)
		{
			if ((Attached < 2 || Painted < 1 || HooksRef.HasPendingPostTickPass()) && (Now - State->PhaseStartTime) < 3.0)
			{
				return false;
			}

			TestEqual(TEXT("0-arg NotifyGraphChanged recovery required zero settings toggles"), State->SettingsChangedCount, 0);
			TestTrue(TEXT("Material nodes automatically re-decorated after 0-arg NotifyGraphChanged purge"), Attached >= 2);
			TestTrue(TEXT("Re-decorated RDG Liquid Glass surface painted ready after 0-arg NotifyGraphChanged"), Painted >= 1);
			TestFalse(TEXT("OnPostTick auto-unsubscribed after 0-arg NotifyGraphChanged rebuild"), HooksRef.HasPendingPostTickPass());

			// Trigger an in-place SGraphNode::UpdateGraphNode() rebuild without NotifyGraphChanged(),
			// verifying FLiquidGlassPinFactory::CreatePin -> NotifyGraphActive re-decorates the rebuilt widget tree.
			TSharedPtr<SGraphNode> TargetNode;
			if (UMaterial* PreviewMat = Cast<UMaterial>(Editor->GetMaterialInterface()))
			{
				if (PreviewMat->MaterialGraph)
				{
					if (TSharedPtr<SGraphEditor> GraphEd = SGraphEditor::FindGraphEditorForGraph(PreviewMat->MaterialGraph))
					{
						if (SGraphPanel* Panel = GraphEd->GetGraphPanel())
						{
							if (FChildren* AllChildren = Panel->GetAllChildren())
							{
								for (int32 ChildIdx = 0; ChildIdx < AllChildren->Num(); ++ChildIdx)
								{
									TSharedRef<SGraphNode> Candidate = StaticCastSharedRef<SGraphNode>(AllChildren->GetChildAt(ChildIdx));
									if (FLiquidGlassGraphHooks::IsNodeEligibleForGlass(Candidate->GetNodeObj(), &Candidate.Get()))
									{
										TargetNode = Candidate;
										break;
									}
								}
							}
						}
					}
				}
			}

			if (!TestTrue(TEXT("Found eligible live SGraphNode in Material SGraphPanel"), TargetNode.IsValid()))
			{
				Editor->CloseWindow(EAssetEditorCloseReason::AssetEditorHostClosed);
				return true;
			}

			TargetNode->UpdateGraphNode();
			TestTrue(TEXT("In-place SGraphNode::UpdateGraphNode schedules one-shot re-decoration via PinFactory"),
				HooksRef.HasPendingPostTickPass());

			State->PhaseStartTime = Now;
			State->Phase = 2;
			return false;
		}

		// Phase 2: Verify in-place UpdateGraphNode recovery and strict zero-polling / zero-tick / zero-volatility rest invariants.
		if ((Attached < 2 || Painted < 1 || HooksRef.HasPendingPostTickPass()) && (Now - State->PhaseStartTime) < 3.0)
		{
			return false;
		}

		TestEqual(TEXT("Full startup and rebuild lifecycle required zero settings toggles"), State->SettingsChangedCount, 0);
		TestTrue(TEXT("In-place UpdateGraphNode node re-decorated automatically"), Attached >= 2);
		TestTrue(TEXT("Re-decorated surface painted ready after in-place UpdateGraphNode"), Painted >= 1);
		TestFalse(TEXT("Zero OnPostTick subscription at rest (0 periodic polling)"), HooksRef.HasPendingPostTickPass());

		for (const TUniquePtr<FLiquidGlassNodeDecoration>& Dec : HooksRef.GetDecorations())
		{
			if (Dec.IsValid() && Dec->IsAttached() && Dec->Surface.IsValid())
			{
				TestFalse(TEXT("SLiquidGlassNodeSurface GetCanTick is false"), Dec->Surface->GetCanTick());
				TestFalse(TEXT("SLiquidGlassNodeSurface IsVolatile is false"), Dec->Surface->IsVolatile());
				TestFalse(TEXT("SLiquidGlassNodeSurface GetRenderTransform is unset"), Dec->Surface->GetRenderTransform().IsSet());
				TestFalse(TEXT("SLiquidGlassNodeSurface HasActiveTimer is false at rest"), Dec->Surface->HasActiveTimer());
			}
		}

		if (State->SettingsChangedHandle.IsValid())
		{
			UWallpaperGlassSettings::OnSettingsChanged().Remove(State->SettingsChangedHandle);
			State->SettingsChangedHandle.Reset();
		}
		Editor->CloseWindow(EAssetEditorCloseReason::AssetEditorHostClosed);
		return true;
	}));

	return true;
}

#endif // WALLPAPERGLASS_WITH_MATERIAL_EDITOR

// ============================================================================
// 7. Apple Liquid Glass Edge Chromatic Dispersion (GPU RDG Readback & Settings)
// ============================================================================

namespace LiquidGlassDispersionTest
{
	constexpr int32 TargetExtent = 128;
	constexpr int32 MidRowY = 64;
	constexpr int32 NeutralChannelTolerance = 2;

	int32 MaxChannelSpread(const FColor& Pixel)
	{
		const int32 MinC = FMath::Min3(int32(Pixel.R), int32(Pixel.G), int32(Pixel.B));
		const int32 MaxC = FMath::Max3(int32(Pixel.R), int32(Pixel.G), int32(Pixel.B));
		return MaxC - MinC;
	}

	int32 MaxColorDiff(const FColor& A, const FColor& B)
	{
		return FMath::Max3(
			FMath::Abs(int32(A.R) - int32(B.R)),
			FMath::Abs(int32(A.G) - int32(B.G)),
			FMath::Abs(int32(A.B) - int32(B.B)));
	}

	TSharedRef<SWidget> MakeColorQuad(const FLinearColor& Color)
	{
		static const FSlateColorBrush WhiteBrush(FLinearColor::White);
		return SNew(SImage).Image(&WhiteBrush).ColorAndOpacity(Color);
	}

	using FCaptureDrawerPtr = TSharedPtr<FPanelGlassCaptureDrawer, ESPMode::ThreadSafe>;
	using FBatchDrawerPtr = TSharedPtr<FPanelGlassBatchDrawer, ESPMode::ThreadSafe>;

	/** Emits one FPanelGlassCaptureDrawer + FPanelGlassBatchDrawer pair into Slate's RDG pass. */
	class SGlassDispersionProbeWidget : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SGlassDispersionProbeWidget) {}
			SLATE_ARGUMENT(FCaptureDrawerPtr, Capture)
			SLATE_ARGUMENT(FBatchDrawerPtr, Batch)
			SLATE_ARGUMENT(FGlassGlobalRenderParams, Params)
			SLATE_ARGUMENT(FGlassNodeDrawData, Node)
		SLATE_END_ARGS()

		void Construct(const FArguments& Args)
		{
			CaptureDrawer = Args._Capture;
			BatchDrawer = Args._Batch;
			Params = Args._Params;
			NodeData = Args._Node;
			SetCanTick(false);
		}

		virtual FVector2D ComputeDesiredSize(float) const override
		{
			return FVector2D(TargetExtent, TargetExtent);
		}

		virtual int32 OnPaint(const FPaintArgs&, const FGeometry&, const FSlateRect&,
			FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle&, bool) const override
		{
			if (!CaptureDrawer.IsValid() || !BatchDrawer.IsValid())
			{
				return LayerId;
			}
			CaptureDrawer->StageFrameParams_GameThread(Params, nullptr);
			FSlateDrawElement::MakeCustom(OutDrawElements, LayerId, CaptureDrawer);

			BatchDrawer->ResetBatch_GameThread(Params);
			BatchDrawer->AppendNode_GameThread(NodeData);
			FSlateDrawElement::MakeCustom(OutDrawElements, LayerId + 1, BatchDrawer);
			return LayerId + 1;
		}

	private:
		FCaptureDrawerPtr CaptureDrawer;
		FBatchDrawerPtr BatchDrawer;
		FGlassGlobalRenderParams Params;
		FGlassNodeDrawData NodeData;
	};

	struct FDispersionRenderHarness
	{
		FWidgetRenderer* Renderer = new FWidgetRenderer(false, false);
		TStrongObjectPtr<UTextureRenderTarget2D> Target{
			FWidgetRenderer::CreateTargetFor(FVector2D(TargetExtent, TargetExtent), TF_Bilinear, false)};
		TSharedRef<FPanelGlassRenderState, ESPMode::ThreadSafe> SharedState =
			MakeShared<FPanelGlassRenderState, ESPMode::ThreadSafe>();
		TSharedPtr<FPanelGlassCaptureDrawer, ESPMode::ThreadSafe> Capture =
			MakeShared<FPanelGlassCaptureDrawer, ESPMode::ThreadSafe>(SharedState);
		TSharedPtr<FPanelGlassBatchDrawer, ESPMode::ThreadSafe> Batch =
			MakeShared<FPanelGlassBatchDrawer, ESPMode::ThreadSafe>(SharedState);

		~FDispersionRenderHarness()
		{
			LiquidGlassRender::DeferredReleaseDrawer(StaticCastSharedPtr<ICustomSlateElement>(MoveTemp(Capture)));
			LiquidGlassRender::DeferredReleaseDrawer(StaticCastSharedPtr<ICustomSlateElement>(MoveTemp(Batch)));
			BeginCleanup(Renderer);
			FlushRenderingCommands();
		}

		bool DrawScene(const TSharedRef<SWidget>& Background, const FGlassGlobalRenderParams& Params,
			const FGlassNodeDrawData& Node, TArray<FColor>& OutPixels)
		{
			if (!Target.IsValid())
			{
				return false;
			}
			const TSharedRef<SOverlay> Scene = SNew(SOverlay)
				+ SOverlay::Slot()[Background]
				+ SOverlay::Slot()
				[
					SNew(SGlassDispersionProbeWidget)
					.Capture(Capture)
					.Batch(Batch)
					.Params(Params)
					.Node(Node)
				];

			Renderer->DrawWidget(Target.Get(), Scene, FVector2D(TargetExtent, TargetExtent), 0.0f);
			FlushRenderingCommands();

			FReadSurfaceDataFlags ReadFlags(RCM_UNorm);
			ReadFlags.SetLinearToGamma(false);
			return Target->GameThread_GetRenderTargetResource()->ReadPixels(OutPixels, ReadFlags)
				&& OutPixels.Num() == TargetExtent * TargetExtent;
		}

		bool DrawVerticalStep(int32 StepX, const FLinearColor& LeftColor, const FLinearColor& RightColor,
			const FGlassGlobalRenderParams& Params, const FGlassNodeDrawData& Node, TArray<FColor>& OutPixels)
		{
			const TSharedRef<SWidget> StepBg = SNew(SOverlay)
				+ SOverlay::Slot()[MakeColorQuad(RightColor)]
				+ SOverlay::Slot()
				.HAlign(HAlign_Left)
				.VAlign(VAlign_Fill)
				[
					SNew(SBox).WidthOverride(static_cast<float>(StepX))[MakeColorQuad(LeftColor)]
				];
			return DrawScene(StepBg, Params, Node, OutPixels);
		}
	};

	FGlassGlobalRenderParams MakePureOpticalParams(float ChromaticDispersion, float BlurStrength = 0.0f,
		uint8 LOD = LiquidGlassLODLevel::DefaultDetail)
	{
		FGlassGlobalRenderParams Params;
		Params.PanelClipRectPx = FIntRect(0, 0, TargetExtent, TargetExtent);
		Params.AbsorptionColor = FLinearColor::White;
		Params.RefractionPx = 16.0f;
		Params.EdgeWidthPx = 16.0f;
		Params.ChromaticDispersion = ChromaticDispersion;
		Params.DispersionMaxPx = 7.0f;
		Params.BlurStrength = BlurStrength;
		Params.DualKawaseOffset = 1.5f;
		Params.BevelHighlightStrength = 0.0f;
		Params.ShadowSpreadPx = 0.0f;
		Params.ShadowOpacity = 0.0f;
		Params.GlowStrength = 0.0f;
		Params.PanelLOD = LOD;
		Params.bEnableBackbufferRefract = true;
		Params.bDiagnosticUndistorted = false;
		return Params;
	}

	FGlassNodeDrawData MakeStandardNode(const FVector2f& MinPx, const FVector2f& SizePx, float TintVeil = 0.0f,
		uint8 LOD = LiquidGlassLODLevel::DefaultDetail)
	{
		LiquidGlassPacking::FNodePackInput Input;
		Input.RectMinPx = MinPx;
		Input.RectSizePx = SizePx;
		Input.CornerRadiusPx = 12.0f;
		Input.ZoomFactor = 1.0f;
		Input.TintVeil = TintVeil;
		Input.GlassOpacity = 1.0f;
		Input.LOD = LOD;
		return LiquidGlassPacking::PackNode(Input);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FLiquidGlassChromaticDispersionTest,
	"Wallpaper.Glass.ChromaticDispersion",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiquidGlassChromaticDispersionTest::RunTest(const FString&)
{
	using namespace LiquidGlassDispersionTest;

	// 1) Settings default & clamping verification
	{
		TStrongObjectPtr<UWallpaperGlassSettings> FreshSettings(
			NewObject<UWallpaperGlassSettings>(GetTransientPackage(), NAME_None, RF_Transient));
		TestTrue(TEXT("ChromaticDispersion ships with a refined positive default (0.45)"),
			FMath::IsNearlyEqual(FreshSettings->ChromaticDispersion, 0.45f, 1e-4f));

		FreshSettings->ChromaticDispersion = -0.5f;
		FPropertyChangedEvent DummyEvent(nullptr);
		FreshSettings->PostEditChangeProperty(DummyEvent);
		TestEqual(TEXT("Negative ChromaticDispersion clamps to 0.0"), FreshSettings->ChromaticDispersion, 0.0f);

		FreshSettings->ChromaticDispersion = 5.0f;
		FreshSettings->PostEditChangeProperty(DummyEvent);
		TestEqual(TEXT("Excessive ChromaticDispersion clamps to 2.0"), FreshSettings->ChromaticDispersion, 2.0f);
	}

	if (GUsingNullRHI || !FSlateApplication::IsInitialized())
	{
		AddError(TEXT("ChromaticDispersion GPU readback requires an active RHI and SlateApplication."));
		return false;
	}

	FDispersionRenderHarness Harness;
	const FGlassNodeDrawData StandardNode = MakeStandardNode(FVector2f(20.0f, 24.0f), FVector2f(88.0f, 80.0f));
	constexpr int32 BevelStepX = 36;

	// 2) Clear glass (BlurStrength = 0): ChromaticDispersion = 0 vs default 0.45 on dark-to-bright & bright-to-dark edges
	TArray<FColor> UndistortedPixels;
	TArray<FColor> ZeroDispPixels;
	TArray<FColor> DefaultDispPixels;
	TArray<FColor> InvertedDispPixels;
	TArray<FColor> FrostedDispPixels;

	FGlassGlobalRenderParams UndistortedParams = MakePureOpticalParams(0.0f, 0.0f);
	UndistortedParams.bDiagnosticUndistorted = true;

	if (!Harness.DrawVerticalStep(BevelStepX, FLinearColor::Black, FLinearColor::White, UndistortedParams, StandardNode, UndistortedPixels)
		|| !Harness.DrawVerticalStep(BevelStepX, FLinearColor::Black, FLinearColor::White, MakePureOpticalParams(0.0f, 0.0f), StandardNode, ZeroDispPixels)
		|| !Harness.DrawVerticalStep(BevelStepX, FLinearColor::Black, FLinearColor::White, MakePureOpticalParams(0.45f, 0.0f), StandardNode, DefaultDispPixels)
		|| !Harness.DrawVerticalStep(BevelStepX, FLinearColor::White, FLinearColor::Black, MakePureOpticalParams(0.45f, 0.0f), StandardNode, InvertedDispPixels)
		|| !Harness.DrawVerticalStep(BevelStepX, FLinearColor::Black, FLinearColor::White, MakePureOpticalParams(0.45f, 1.0f), MakeStandardNode(FVector2f(20.0f, 24.0f), FVector2f(88.0f, 80.0f), 0.22f), FrostedDispPixels))
	{
		AddError(TEXT("Failed to render or read back Liquid Glass chromatic dispersion render target."));
		return false;
	}

	// Verify refraction actually bends the step edge across the left bevel (X = 22 is < 36, so undistorted is black, refracted is bright)
	const FColor UndistortedBevel = UndistortedPixels[MidRowY * TargetExtent + 22];
	const FColor RefractedBevel = ZeroDispPixels[MidRowY * TargetExtent + 22];
	TestTrue(TEXT("Edge bevel actively refracts background across X=36 step"),
		int32(RefractedBevel.G) - int32(UndistortedBevel.G) > 150);

	// When ChromaticDispersion == 0, every refracted bevel pixel stays strictly achromatic (R == G == B)
	int32 MaxZeroDispSpread = 0;
	for (int32 X = 21; X <= 35; ++X)
	{
		MaxZeroDispSpread = FMath::Max(MaxZeroDispSpread, MaxChannelSpread(ZeroDispPixels[MidRowY * TargetExtent + X]));
	}
	TestTrue(TEXT("ChromaticDispersion=0 produces zero RGB channel separation on refracted edge"),
		MaxZeroDispSpread <= NeutralChannelTolerance);

	// With default ChromaticDispersion (0.45) on Black|White step: blue bends further inward into White than green, red stays in Black (B > G > R)
	int32 BestBlueMinusRed = 0;
	bool bFoundMonotonicBGR = false;
	int32 BestFrostedBlueMinusRed = 0;
	int32 BestInvertedRedMinusBlue = 0;
	bool bFoundMonotonicRGB = false;
	for (int32 X = 21; X <= 28; ++X)
	{
		const FColor ClearPx = DefaultDispPixels[MidRowY * TargetExtent + X];
		BestBlueMinusRed = FMath::Max(BestBlueMinusRed, int32(ClearPx.B) - int32(ClearPx.R));
		if (ClearPx.B > ClearPx.G + 15 && ClearPx.G > ClearPx.R + 15)
		{
			bFoundMonotonicBGR = true;
		}

		const FColor FrostedPx = FrostedDispPixels[MidRowY * TargetExtent + X];
		BestFrostedBlueMinusRed = FMath::Max(BestFrostedBlueMinusRed, int32(FrostedPx.B) - int32(FrostedPx.R));

		const FColor InvPx = InvertedDispPixels[MidRowY * TargetExtent + X];
		BestInvertedRedMinusBlue = FMath::Max(BestInvertedRedMinusBlue, int32(InvPx.R) - int32(InvPx.B));
		if (InvPx.R > InvPx.G + 15 && InvPx.G > InvPx.B + 15)
		{
			bFoundMonotonicRGB = true;
		}
	}

	TestTrue(TEXT("Clear glass bevel separates channels physically (Blue > Red on dark-to-bright inward step)"), BestBlueMinusRed >= 80);
	TestTrue(TEXT("Clear glass bevel exhibits monotonic B > G > R prism transition"), bFoundMonotonicBGR);
	TestTrue(TEXT("Frosted glass bevel preserves visible prism channel separation"), BestFrostedBlueMinusRed >= 30);
	TestTrue(TEXT("Inverted bright-to-dark step reverses fringe polarity (Red > Blue, weaker red bend)"), BestInvertedRedMinusBlue >= 80);
	TestTrue(TEXT("Inverted step exhibits monotonic R > G > B prism transition"), bFoundMonotonicRGB);

	// 3) Flat node center sharpness: high-contrast step directly under node center (X = 64) must have zero RGB fringing
	TArray<FColor> CenterStepZeroPixels;
	TArray<FColor> CenterStepHighDispPixels;
	if (!Harness.DrawVerticalStep(64, FLinearColor::Black, FLinearColor::White, MakePureOpticalParams(0.0f, 0.0f), StandardNode, CenterStepZeroPixels)
		|| !Harness.DrawVerticalStep(64, FLinearColor::Black, FLinearColor::White, MakePureOpticalParams(1.0f, 0.0f), StandardNode, CenterStepHighDispPixels))
	{
		AddError(TEXT("Failed to render center flatness chromatic dispersion check."));
		return false;
	}

	int32 MaxCenterChannelSpread = 0;
	int32 MaxCenterDiffFromZeroDisp = 0;
	for (int32 X = 42; X <= 86; ++X)
	{
		const FColor DispCenterPx = CenterStepHighDispPixels[MidRowY * TargetExtent + X];
		const FColor ZeroCenterPx = CenterStepZeroPixels[MidRowY * TargetExtent + X];
		MaxCenterChannelSpread = FMath::Max(MaxCenterChannelSpread, MaxChannelSpread(DispCenterPx));
		MaxCenterDiffFromZeroDisp = FMath::Max(MaxCenterDiffFromZeroDisp, MaxColorDiff(DispCenterPx, ZeroCenterPx));
	}
	TestTrue(TEXT("Flat node center introduces zero chromatic color cast across sharp contrast edges"),
		MaxCenterChannelSpread <= NeutralChannelTolerance);
	TestTrue(TEXT("Flat node center matches ChromaticDispersion=0 pixel-for-pixel"),
		MaxCenterDiffFromZeroDisp <= 1);

	// 4) Uniform background invariance & panel clip-border clamp safety (no black border or clamp color bleed)
	TArray<FColor> UniformZeroPixels;
	TArray<FColor> UniformHighDispPixels;
	TArray<FColor> BorderFlushPixels;
	const TSharedRef<SWidget> UniformGrayBg = MakeColorQuad(FLinearColor(0.50f, 0.50f, 0.50f, 1.0f));
	const FGlassNodeDrawData BorderFlushNode = MakeStandardNode(FVector2f(0.0f, 24.0f), FVector2f(88.0f, 80.0f));

	if (!Harness.DrawScene(UniformGrayBg, MakePureOpticalParams(0.0f, 0.0f), StandardNode, UniformZeroPixels)
		|| !Harness.DrawScene(UniformGrayBg, MakePureOpticalParams(1.0f, 0.0f), StandardNode, UniformHighDispPixels)
		|| !Harness.DrawScene(UniformGrayBg, MakePureOpticalParams(1.0f, 0.0f), BorderFlushNode, BorderFlushPixels))
	{
		AddError(TEXT("Failed to render uniform invariance / border safety check."));
		return false;
	}

	int32 MaxUniformDiff = 0;
	for (int32 X = 21; X <= 106; ++X)
	{
		MaxUniformDiff = FMath::Max(MaxUniformDiff,
			MaxColorDiff(UniformZeroPixels[MidRowY * TargetExtent + X], UniformHighDispPixels[MidRowY * TargetExtent + X]));
	}
	TestTrue(TEXT("Uniform background remains color-neutral under strong dispersion (no artificial rainbow tint)"),
		MaxUniformDiff <= NeutralChannelTolerance);

	int32 MinBorderChannel = 255;
	int32 MaxBorderSpread = 0;
	for (int32 X = 2; X <= 20; ++X)
	{
		const FColor Px = BorderFlushPixels[MidRowY * TargetExtent + X];
		MinBorderChannel = FMath::Min(MinBorderChannel, FMath::Min3(int32(Px.R), int32(Px.G), int32(Px.B)));
		MaxBorderSpread = FMath::Max(MaxBorderSpread, MaxChannelSpread(Px));
	}
	TestTrue(TEXT("Panel-edge node bevel clamps cleanly without sampling black out-of-bounds texels"), MinBorderChannel > 100);
	TestTrue(TEXT("Panel-edge node bevel avoids asymmetric border-clamp color bleed"), MaxBorderSpread <= NeutralChannelTolerance);

	// 5) MediumDetail LOD simplified permutation gracefully skips dispersion
	TArray<FColor> MediumLodPixels;
	const FGlassNodeDrawData MediumNode = MakeStandardNode(
		FVector2f(20.0f, 24.0f), FVector2f(88.0f, 80.0f), 0.0f, LiquidGlassLODLevel::MediumDetail);
	if (!Harness.DrawVerticalStep(BevelStepX, FLinearColor::Black, FLinearColor::White,
		MakePureOpticalParams(1.0f, 0.5f, LiquidGlassLODLevel::MediumDetail), MediumNode, MediumLodPixels))
	{
		AddError(TEXT("Failed to render MediumDetail LOD dispersion skip check."));
		return false;
	}

	int32 MaxMediumLodSpread = 0;
	for (int32 X = 21; X <= 35; ++X)
	{
		MaxMediumLodSpread = FMath::Max(MaxMediumLodSpread, MaxChannelSpread(MediumLodPixels[MidRowY * TargetExtent + X]));
	}
	TestTrue(TEXT("MediumDetail LOD skips multi-channel chromatic dispersion"),
		MaxMediumLodSpread <= NeutralChannelTolerance);

	return true;
}

// ============================================================================
// 8. Zoom-Out / Small-Size / Low-LOD Rendering Regression (No Pure-White Overexposure)
// ============================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FLiquidGlassZoomOutLowLODTest,
	"Wallpaper.Glass.ZoomOutLowLODRendering",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiquidGlassZoomOutLowLODTest::RunTest(const FString&)
{
	if (GUsingNullRHI || !FSlateApplication::IsInitialized())
	{
		AddError(TEXT("ZoomOutLowLODRendering GPU readback requires an active RHI and SlateApplication."));
		return false;
	}

	LiquidGlassTestUtils::FScopedGlassSettings SettingsScope;
	SettingsScope.Settings->bEnabled = true;
	SettingsScope.Settings->bBlackNodeText = true;
	SettingsScope.Settings->CornerRadius = 16.0f;
	SettingsScope.Settings->HighlightStrength = 1.0f;
	SettingsScope.Settings->GlassOpacity = 1.0f;
	SettingsScope.Settings->TintVeil = 0.22f;

	// A) Real SGraphPanel + SLiquidGlassNodeSurface FlatRoundedBox path at LowDetail (0.225x) & LowestDetail (0.125x)
	{
		FLiquidGlassGraphHooks& Hooks = FLiquidGlassGraphHooks::Get();
		Hooks.RestoreAllDecorations();

		TStrongObjectPtr<UEdGraph> TempGraph(NewObject<UEdGraph>(GetTransientPackage(), NAME_None, RF_Transient));
		TempGraph->Schema = UEdGraphSchema_K2::StaticClass();

		UK2Node_IfThenElse* BranchNode = NewObject<UK2Node_IfThenElse>(TempGraph.Get());
		BranchNode->NodePosX = 0;
		BranchNode->NodePosY = 0;
		BranchNode->AllocateDefaultPins();
		TempGraph->AddNode(BranchNode, /*bFromUI=*/false, /*bSelectNewNode=*/false);

		const TSharedRef<SGraphPanel> Panel = SNew(SGraphPanel).GraphObj(TempGraph.Get());
		Panel->Update();
		Hooks.DecorateGraphPanelChildren(*Panel);

		TSharedPtr<SOverlay> NodeBodyOverlay;
		SLiquidGlassNodeSurface* Surface = nullptr;
		if (FChildren* AllChildren = Panel->GetAllChildren())
		{
			for (int32 Index = 0; Index < AllChildren->Num(); ++Index)
			{
				const TSharedRef<SGraphNode> ChildNode = StaticCastSharedRef<SGraphNode>(AllChildren->GetChildAt(Index));
				if (const TSharedPtr<SOverlay> Body = FLiquidGlassGraphHooks::FindNodeBodyOverlay(ChildNode))
				{
					if (Body->GetChildren()->Num() > 0 && Body->GetChildren()->GetChildAt(0)->GetType() == TEXT("SLiquidGlassNodeSurface"))
					{
						NodeBodyOverlay = Body;
						Surface = static_cast<SLiquidGlassNodeSurface*>(&Body->GetChildren()->GetChildAt(0).Get());
						break;
					}
				}
			}
		}

		if (!TestNotNull(TEXT("Zoom-out test node decorated with SLiquidGlassNodeSurface"), Surface)
			|| !TestTrue(TEXT("Zoom-out test node body overlay resolved"), NodeBodyOverlay.IsValid()))
		{
			Hooks.RestoreAllDecorations();
			return false;
		}

		// Temporarily hides foreground overlay slots (white Exec pin icons, Condition checkbox, title labels) while
		// keeping EVisibility::Hidden so SOverlay::ComputeDesiredSize preserves the exact zoomed-out node geometry.
		struct FScopedHideOverlayForeground
		{
			TArray<TPair<TSharedRef<SWidget>, EVisibility>> Saved;

			explicit FScopedHideOverlayForeground(const TSharedRef<SOverlay>& InOverlay)
			{
				if (FChildren* Children = InOverlay->GetChildren())
				{
					for (int32 SlotIdx = 1; SlotIdx < Children->Num(); ++SlotIdx)
					{
						TSharedRef<SWidget> Child = Children->GetChildAt(SlotIdx);
						Saved.Emplace(Child, Child->GetVisibility());
						Child->SetVisibility(EVisibility::Hidden);
					}
				}
			}

			~FScopedHideOverlayForeground()
			{
				for (const TPair<TSharedRef<SWidget>, EVisibility>& Entry : Saved)
				{
					Entry.Key->SetVisibility(Entry.Value);
				}
			}
		};

		constexpr int32 PanelExtent = 256;
		FWidgetRenderer* PanelRenderer = new FWidgetRenderer(false, false);
		TStrongObjectPtr<UTextureRenderTarget2D> PanelTarget{
			FWidgetRenderer::CreateTargetFor(FVector2D(PanelExtent, PanelExtent), TF_Bilinear, false)};

		const TSharedRef<SOverlay> PanelScene = SNew(SOverlay)
			+ SOverlay::Slot()[LiquidGlassDispersionTest::MakeColorQuad(FLinearColor(0.25f, 0.55f, 0.85f, 1.0f))]
			+ SOverlay::Slot()[Panel];

		auto RenderPanelAtZoom = [&](float Zoom, const FVector2f& ViewOffset, TArray<FColor>& OutPixels) -> bool
		{
			if (!PanelTarget.IsValid())
			{
				return false;
			}
			Panel->RestoreViewSettings(ViewOffset, Zoom, FGuid());
			const FGeometry PanelGeom = FGeometry::MakeRoot(FVector2D(PanelExtent, PanelExtent), FSlateLayoutTransform());
			PanelScene->SlatePrepass(1.0f);
			Panel->Tick(PanelGeom, 0.0, 0.0f);

			PanelRenderer->DrawWidget(PanelTarget.Get(), PanelScene, FVector2D(PanelExtent, PanelExtent), 0.0f);
			FlushRenderingCommands();

			FReadSurfaceDataFlags ReadFlags(RCM_UNorm);
			ReadFlags.SetLinearToGamma(false);
			return PanelTarget->GameThread_GetRenderTargetResource()->ReadPixels(OutPixels, ReadFlags)
				&& OutPixels.Num() == PanelExtent * PanelExtent;
		};

		auto SampleNodeInteriorStats = [&](const TArray<FColor>& Pixels, const FString& Label,
			int32& OutMedianRGB, int32& OutMaxRGB, float& OutDarkBodyRatio, FColor& OutCenterColor)
		{
			const FVector2f MinPx = Surface->GetLastRectMinPx();
			const FVector2f SizePx = Surface->GetLastRectSizePx();
			TestTrue(Label + TEXT(" painted valid non-zero rect"), SizePx.X >= 4.0f && SizePx.Y >= 4.0f);

			const int32 X0 = FMath::Clamp(FMath::CeilToInt(MinPx.X + SizePx.X * 0.25f), 0, PanelExtent - 1);
			const int32 X1 = FMath::Clamp(FMath::FloorToInt(MinPx.X + SizePx.X * 0.75f), 0, PanelExtent - 1);
			const int32 Y0 = FMath::Clamp(FMath::CeilToInt(MinPx.Y + SizePx.Y * 0.45f), 0, PanelExtent - 1);
			const int32 Y1 = FMath::Clamp(FMath::FloorToInt(MinPx.Y + SizePx.Y * 0.85f), 0, PanelExtent - 1);

			TArray<int32> Samples;
			OutMaxRGB = 0;
			int32 DarkCount = 0;
			for (int32 Y = Y0; Y <= Y1; ++Y)
			{
				for (int32 X = X0; X <= X1; ++X)
				{
					const FColor& Px = Pixels[Y * PanelExtent + X];
					const int32 PxMax = FMath::Max3(int32(Px.R), int32(Px.G), int32(Px.B));
					Samples.Add(PxMax);
					OutMaxRGB = FMath::Max(OutMaxRGB, PxMax);
					if (PxMax < 150)
					{
						++DarkCount;
					}
				}
			}
			Samples.Sort();
			OutMedianRGB = Samples.Num() > 0 ? Samples[Samples.Num() / 2] : 255;
			OutDarkBodyRatio = Samples.Num() > 0 ? (static_cast<float>(DarkCount) / static_cast<float>(Samples.Num())) : 0.0f;

			const int32 CenterX = FMath::Clamp(FMath::RoundToInt(MinPx.X + SizePx.X * 0.5f), 0, PanelExtent - 1);
			const int32 CenterY = FMath::Clamp(FMath::RoundToInt(MinPx.Y + SizePx.Y * 0.65f), 0, PanelExtent - 1);
			OutCenterColor = Pixels[CenterY * PanelExtent + CenterX];

			TestTrue(Label + TEXT(" sampled interior pixels"), Samples.Num() > 0);
		};

		// 1) Full decorated K2 Branch node (foreground pins/checkbox visible) at LowDetail (0.225x) & LowestDetail (0.125x):
		//    verify median & majority body pixels stay dark translucent rather than blowing out to pure white.
		TArray<FColor> FullLowDetailPixels;
		if (!RenderPanelAtZoom(0.225f, FVector2f(-320.0f, -320.0f), FullLowDetailPixels))
		{
			BeginCleanup(PanelRenderer);
			FlushRenderingCommands();
			Hooks.RestoreAllDecorations();
			AddError(TEXT("Failed to render LowDetail zoomed-out SGraphPanel."));
			return false;
		}
		TestEqual(TEXT("Zoom 0.225 resolves panel to LowDetail"), Panel->GetCurrentLOD(), EGraphRenderingLOD::LowDetail);
		TestTrue(TEXT("LowDetail surface reports glass painted"), Surface->IsGlassReady());
		TestEqual(TEXT("LowDetail surface uses FlatRoundedBox path"), Surface->GetRenderPath(), LiquidGlassLOD::ERenderPath::FlatRoundedBox);

		int32 FullLowMedianRGB = 0;
		int32 FullLowMaxRGB = 0;
		float FullLowDarkRatio = 0.0f;
		FColor FullLowCenter = FColor::Black;
		SampleNodeInteriorStats(FullLowDetailPixels, TEXT("LowDetail(0.225x,FullNode)"),
			FullLowMedianRGB, FullLowMaxRGB, FullLowDarkRatio, FullLowCenter);
		TestTrue(FString::Printf(TEXT("LowDetail(0.225x) full-node median interior stays dark (MedianRGB=%d, DarkRatio=%.2f)"),
			FullLowMedianRGB, FullLowDarkRatio), FullLowMedianRGB < 140 && FullLowDarkRatio >= 0.55f);

		// 2) Pure SLiquidGlassNodeSurface body (foreground pins/checkbox hidden, layout preserved) at LowDetail & LowestDetail:
		//    every single interior pixel must stay dark (no white blowout anywhere on FlatRoundedBox) and respond to GlassOpacity.
		{
			FScopedHideOverlayForeground HideForeground(NodeBodyOverlay.ToSharedRef());

			TArray<FColor> PureLowPixels;
			if (!RenderPanelAtZoom(0.225f, FVector2f(-320.0f, -320.0f), PureLowPixels))
			{
				BeginCleanup(PanelRenderer);
				FlushRenderingCommands();
				Hooks.RestoreAllDecorations();
				AddError(TEXT("Failed to render pure-surface LowDetail SGraphPanel."));
				return false;
			}
			int32 PureLowMedianRGB = 0;
			int32 PureLowMaxRGB = 0;
			float PureLowDarkRatio = 0.0f;
			FColor LowCenterColor = FColor::Black;
			SampleNodeInteriorStats(PureLowPixels, TEXT("LowDetail(0.225x,PureSurface)"),
				PureLowMedianRGB, PureLowMaxRGB, PureLowDarkRatio, LowCenterColor);
			TestTrue(FString::Printf(TEXT("LowDetail(0.225x) pure glass surface does not blow out to white (MaxRGB=%d)"), PureLowMaxRGB),
				PureLowMaxRGB < 150);

			// Verify GlassOpacity = 0.0f makes FlatRoundedBox transparent (panel background shows through, distinct from 1.0f fill)
			SettingsScope.Settings->GlassOpacity = 0.0f;
			TArray<FColor> ZeroOpacityPixels;
			if (!RenderPanelAtZoom(0.225f, FVector2f(-320.0f, -320.0f), ZeroOpacityPixels))
			{
				BeginCleanup(PanelRenderer);
				FlushRenderingCommands();
				Hooks.RestoreAllDecorations();
				AddError(TEXT("Failed to render LowDetail GlassOpacity=0 check."));
				return false;
			}
			const FVector2f LowMin = Surface->GetLastRectMinPx();
			const FVector2f LowSize = Surface->GetLastRectSizePx();
			const int32 LowCenterIdx = FMath::Clamp(FMath::RoundToInt(LowMin.Y + LowSize.Y * 0.65f), 0, PanelExtent - 1) * PanelExtent
				+ FMath::Clamp(FMath::RoundToInt(LowMin.X + LowSize.X * 0.5f), 0, PanelExtent - 1);
			const FColor ZeroOpacityCenter = ZeroOpacityPixels[LowCenterIdx];
			const int32 OpacityDiff = LiquidGlassDispersionTest::MaxColorDiff(LowCenterColor, ZeroOpacityCenter);
			const int32 BlueMinusRed = int32(LowCenterColor.B) - int32(LowCenterColor.R);
			const int32 ZeroBlueMinusRed = FMath::Abs(int32(ZeroOpacityCenter.B) - int32(ZeroOpacityCenter.R));
			TestTrue(FString::Printf(TEXT("LowDetail GlassOpacity=1.0 attenuates backdrop with cool slate tint vs GlassOpacity=0.0 (Diff=%d, B-R=%d, ZeroB-R=%d)"),
				OpacityDiff, BlueMinusRed, ZeroBlueMinusRed),
				OpacityDiff >= 5 && BlueMinusRed >= 4 && ZeroBlueMinusRed > BlueMinusRed);
			SettingsScope.Settings->GlassOpacity = 1.0f;

			// 3) LowestDetail (Zoom = 0.125f)
			TArray<FColor> PureLowestPixels;
			if (!RenderPanelAtZoom(0.125f, FVector2f(-600.0f, -600.0f), PureLowestPixels))
			{
				BeginCleanup(PanelRenderer);
				FlushRenderingCommands();
				Hooks.RestoreAllDecorations();
				AddError(TEXT("Failed to render LowestDetail zoomed-out SGraphPanel."));
				return false;
			}
			TestEqual(TEXT("Zoom 0.125 resolves panel to LowestDetail"), Panel->GetCurrentLOD(), EGraphRenderingLOD::LowestDetail);
			TestEqual(TEXT("LowestDetail surface uses FlatRoundedBox path"), Surface->GetRenderPath(), LiquidGlassLOD::ERenderPath::FlatRoundedBox);

			int32 PureLowestMedianRGB = 0;
			int32 PureLowestMaxRGB = 0;
			float PureLowestDarkRatio = 0.0f;
			FColor LowestCenterColor = FColor::Black;
			SampleNodeInteriorStats(PureLowestPixels, TEXT("LowestDetail(0.125x,PureSurface)"),
				PureLowestMedianRGB, PureLowestMaxRGB, PureLowestDarkRatio, LowestCenterColor);
			TestTrue(FString::Printf(TEXT("LowestDetail(0.125x) pure glass surface does not blow out to white (MaxRGB=%d)"), PureLowestMaxRGB),
				PureLowestMaxRGB < 150);
		}

		BeginCleanup(PanelRenderer);
		FlushRenderingCommands();
		Hooks.RestoreAllDecorations();
	}

	// B) Small-size / zoomed-out RDG shader path (MediumDetail 0.375x & DefaultDetail 0.50x)
	{
		using namespace LiquidGlassDispersionTest;

		FDispersionRenderHarness Harness;
		const TSharedRef<SWidget> MidToneBg = MakeColorQuad(FLinearColor(0.35f, 0.40f, 0.45f, 1.0f));

		auto MakeZoomedOpticsParams = [](uint8 LOD)
		{
			FGlassGlobalRenderParams Params = MakePureOpticalParams(0.45f, 1.0f, LOD);
			Params.AbsorptionColor = FLinearColor(0.470093f, 0.278944f, 0.473958f, 1.0f);
			Params.BevelHighlightStrength = 1.0f;
			Params.ShadowSpreadPx = 8.0f;
			Params.ShadowOpacity = 0.34f;
			return Params;
		};

		auto MakeSmallNode = [](const FVector2f& MinPx, const FVector2f& SizePx, float Zoom, uint8 LOD)
		{
			LiquidGlassPacking::FNodePackInput Input;
			Input.RectMinPx = MinPx;
			Input.RectSizePx = SizePx;
			Input.CornerRadiusPx = 16.0f * Zoom;
			Input.ZoomFactor = Zoom;
			Input.TintVeil = 0.22f;
			Input.GlassOpacity = 1.0f;
			Input.LOD = LOD;
			return LiquidGlassPacking::PackNode(Input);
		};

		TArray<FColor> SmallMediumPixels;
		TArray<FColor> SmallDefaultPixels;
		if (!Harness.DrawScene(MidToneBg, MakeZoomedOpticsParams(LiquidGlassLODLevel::MediumDetail),
				MakeSmallNode(FVector2f(48.0f, 52.0f), FVector2f(28.0f, 18.0f), 0.375f, LiquidGlassLODLevel::MediumDetail), SmallMediumPixels)
			|| !Harness.DrawScene(MidToneBg, MakeZoomedOpticsParams(LiquidGlassLODLevel::DefaultDetail),
				MakeSmallNode(FVector2f(44.0f, 50.0f), FVector2f(36.0f, 24.0f), 0.50f, LiquidGlassLODLevel::DefaultDetail), SmallDefaultPixels))
		{
			AddError(TEXT("Failed to render small-node zoomed RDG shader regression check."));
			return false;
		}

		int32 MaxSmallMediumRGB = 0;
		int32 MaxSmallDefaultRGB = 0;
		for (int32 Y = 58; Y <= 64; ++Y)
		{
			for (int32 X = 56; X <= 68; ++X)
			{
				const FColor& MedPx = SmallMediumPixels[Y * TargetExtent + X];
				const FColor& DefPx = SmallDefaultPixels[Y * TargetExtent + X];
				MaxSmallMediumRGB = FMath::Max(MaxSmallMediumRGB, FMath::Max3(int32(MedPx.R), int32(MedPx.G), int32(MedPx.B)));
				MaxSmallDefaultRGB = FMath::Max(MaxSmallDefaultRGB, FMath::Max3(int32(DefPx.R), int32(DefPx.G), int32(DefPx.B)));
			}
		}

		TestTrue(FString::Printf(TEXT("Small MediumDetail(0.375x) interior does not clip to white (MaxRGB=%d)"), MaxSmallMediumRGB),
			MaxSmallMediumRGB < 200);
		TestTrue(FString::Printf(TEXT("Small DefaultDetail(0.50x) interior does not clip to white (MaxRGB=%d)"), MaxSmallDefaultRGB),
			MaxSmallDefaultRGB < 200);
	}

	return true;
}

// ============================================================================
// 9. Built-In Border Beam (Proximity Magnetics, Rainbow Orbit & D3D12 Readback)
// ============================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FLiquidGlassBorderBeamTest,
	"Wallpaper.Glass.BorderBeam",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiquidGlassBorderBeamTest::RunTest(const FString&)
{
	using namespace LiquidGlassDispersionTest;

	// 1) Render-param defaults, config-safe bounds & clamping (built-in, no enable toggle)
	{
		const FGlassGlobalRenderParams DefaultRenderParams;
		TestTrue(TEXT("Default render BorderBeamIntensity is 1.0"),
			FMath::IsNearlyEqual(DefaultRenderParams.BorderBeamIntensity, 1.0f, 1e-4f));
		TestTrue(TEXT("Default render BorderBeamBloomSpreadPx is 14.0px"),
			FMath::IsNearlyEqual(DefaultRenderParams.BorderBeamBloomSpreadPx, 14.0f, 1e-4f));
		TestEqual(TEXT("Default render BorderBeamPalette is Colorful rainbow"),
			DefaultRenderParams.BorderBeamPalette, LiquidGlassBeamPalette::Colorful);

		// Note: UWallpaperGlassSettings uses Config=EditorPerProjectUserSettings, so local user .ini overrides
		// (e.g., BorderBeamPalette=Sunset in Saved/Config) are loaded into FreshSettings; verify valid bounds + clamping.
		TStrongObjectPtr<UWallpaperGlassSettings> FreshSettings(
			NewObject<UWallpaperGlassSettings>(GetTransientPackage(), NAME_None, RF_Transient));
		TestTrue(TEXT("Loaded BorderBeamProximityRadiusPx stays within valid [0, 160] range"),
			FreshSettings->BorderBeamProximityRadiusPx >= 0.0f && FreshSettings->BorderBeamProximityRadiusPx <= 160.0f);
		TestTrue(TEXT("Loaded BorderBeamIntensity stays within valid [0, 2] range"),
			FreshSettings->BorderBeamIntensity >= 0.0f && FreshSettings->BorderBeamIntensity <= 2.0f);
		TestTrue(TEXT("Loaded BorderBeamRotationPeriod stays within valid [0.6, 12] range"),
			FreshSettings->BorderBeamRotationPeriod >= 0.6f && FreshSettings->BorderBeamRotationPeriod <= 12.0f);
		TestTrue(TEXT("Loaded BorderBeamBloomSpreadPx stays within valid [0, 28] range"),
			FreshSettings->BorderBeamBloomSpreadPx >= 0.0f && FreshSettings->BorderBeamBloomSpreadPx <= 28.0f);
		TestTrue(TEXT("Loaded BorderBeamPalette is a valid EBorderBeamPalette entry"),
			static_cast<uint8>(FreshSettings->BorderBeamPalette) <= static_cast<uint8>(EBorderBeamPalette::Monochrome));

		FPropertyChangedEvent DummyEvent(nullptr);
		FreshSettings->BorderBeamProximityRadiusPx = -10.0f;
		FreshSettings->BorderBeamIntensity = -1.0f;
		FreshSettings->BorderBeamRotationPeriod = 0.05f;
		FreshSettings->BorderBeamBloomSpreadPx = -5.0f;
		FreshSettings->PostEditChangeProperty(DummyEvent);
		TestEqual(TEXT("Negative ProximityRadius clamps to 0.0"), FreshSettings->BorderBeamProximityRadiusPx, 0.0f);
		TestEqual(TEXT("Negative BeamIntensity clamps to 0.0"), FreshSettings->BorderBeamIntensity, 0.0f);
		TestTrue(TEXT("Too-fast RotationPeriod clamps to 0.6s"), FMath::IsNearlyEqual(FreshSettings->BorderBeamRotationPeriod, 0.6f, 1e-4f));
		TestEqual(TEXT("Negative BloomSpread clamps to 0.0"), FreshSettings->BorderBeamBloomSpreadPx, 0.0f);

		FreshSettings->BorderBeamProximityRadiusPx = 500.0f;
		FreshSettings->BorderBeamIntensity = 10.0f;
		FreshSettings->BorderBeamRotationPeriod = 99.0f;
		FreshSettings->BorderBeamBloomSpreadPx = 200.0f;
		FreshSettings->PostEditChangeProperty(DummyEvent);
		TestEqual(TEXT("Excessive ProximityRadius clamps to 160.0"), FreshSettings->BorderBeamProximityRadiusPx, 160.0f);
		TestEqual(TEXT("Excessive BeamIntensity clamps to 2.0"), FreshSettings->BorderBeamIntensity, 2.0f);
		TestEqual(TEXT("Excessive RotationPeriod clamps to 12.0"), FreshSettings->BorderBeamRotationPeriod, 12.0f);
		TestEqual(TEXT("Excessive BloomSpread clamps to 28.0"), FreshSettings->BorderBeamBloomSpreadPx, 28.0f);
	}

	// 2) Magnetic proximity distance & multi-node smoothstep brightening
	{
		const FVector2f NodeAMin(100.0f, 100.0f);
		const FVector2f NodeASize(160.0f, 100.0f);
		const FVector2f NodeBMin(300.0f, 100.0f);
		const FVector2f NodeBSize(160.0f, 100.0f);

		TestEqual(TEXT("Interior point has 0 distance"),
			FPanelBorderBeamState::ComputePointToRectDistancePx(FVector2f(150.0f, 150.0f), NodeAMin, NodeASize), 0.0f);
		TestEqual(TEXT("Border point has 0 distance"),
			FPanelBorderBeamState::ComputePointToRectDistancePx(FVector2f(260.0f, 150.0f), NodeAMin, NodeASize), 0.0f);
		TestTrue(TEXT("Horizontal outside distance is exact"),
			FMath::IsNearlyEqual(FPanelBorderBeamState::ComputePointToRectDistancePx(FVector2f(280.0f, 150.0f), NodeAMin, NodeASize), 20.0f, 1e-4f));
		TestTrue(TEXT("Diagonal corner distance follows Euclidean metric (3-4-5)"),
			FMath::IsNearlyEqual(FPanelBorderBeamState::ComputePointToRectDistancePx(FVector2f(290.0f, 240.0f), NodeAMin, NodeASize), 50.0f, 1e-4f));

		constexpr float Radius = 64.0f;
		const float A0 = FPanelBorderBeamState::ComputeProximityAlpha(0.0f, Radius);
		const float A16 = FPanelBorderBeamState::ComputeProximityAlpha(16.0f, Radius);
		const float A32 = FPanelBorderBeamState::ComputeProximityAlpha(32.0f, Radius);
		const float A48 = FPanelBorderBeamState::ComputeProximityAlpha(48.0f, Radius);
		const float A64 = FPanelBorderBeamState::ComputeProximityAlpha(64.0f, Radius);
		const float A96 = FPanelBorderBeamState::ComputeProximityAlpha(96.0f, Radius);

		TestEqual(TEXT("Hovered (Dist <= 0) resolves to full BeamAlpha 1.0"), A0, 1.0f);
		TestTrue(TEXT("Mid-radius smoothstep evaluates to 0.5"), FMath::IsNearlyEqual(A32, 0.5f, 1e-4f));
		TestEqual(TEXT("At proximity boundary BeamAlpha is 0.0"), A64, 0.0f);
		TestEqual(TEXT("Beyond proximity boundary BeamAlpha is 0.0"), A96, 0.0f);
		TestTrue(TEXT("Proximity curve is strictly monotonic decreasing"), A0 > A16 && A16 > A32 && A32 > A48 && A48 > A64);

		// Cursor positioned in the 40px gap between NodeA and NodeB brightens BOTH nodes simultaneously
		const FVector2f GapCursor(280.0f, 150.0f);
		const float AlphaA = FPanelBorderBeamState::ComputeProximityAlpha(
			FPanelBorderBeamState::ComputePointToRectDistancePx(GapCursor, NodeAMin, NodeASize), Radius);
		const float AlphaB = FPanelBorderBeamState::ComputeProximityAlpha(
			FPanelBorderBeamState::ComputePointToRectDistancePx(GapCursor, NodeBMin, NodeBSize), Radius);
		TestTrue(TEXT("Multi-node magnetic proximity brightens both neighboring nodes simultaneously"),
			AlphaA > 0.70f && AlphaB > 0.70f && FMath::IsNearlyEqual(AlphaA, AlphaB, 1e-4f));
	}

	// 3) Panel-level damping convergence (0-Tick rest) & Hover/Selected continuous rainbow orbit
	{
		FPanelBorderBeamState Beam;
		TestTrue(TEXT("Fresh Border Beam state starts at rest"), Beam.IsDampingAtRest());
		TestFalse(TEXT("Resting Border Beam does not keep panel timer alive"),
			Beam.Step(1.0f / 60.0f, EGlassTempo::Default, 3.2f, /*bOrbitActive=*/false));

		const int32 KeyA = 1;
		const int32 KeyB = 2;
		Beam.bHasMouse = true;
		Beam.SmoothedMouseWindowPx = FVector2f(220.0f, 150.0f);
		Beam.TargetMouseWindowPx = FVector2f(280.0f, 150.0f);
		Beam.NodeAlphas.Add(&KeyA, FPanelBorderBeamState::FNodeBeamEntry{ 0.0f, 0.76f, 1ull, false, false });
		Beam.NodeAlphas.Add(&KeyB, FPanelBorderBeamState::FNodeBeamEntry{ 0.0f, 0.52f, 1ull, false, false });

		bool bConvergedProximity = false;
		for (int32 StepIdx = 0; StepIdx < 180; ++StepIdx)
		{
			if (!Beam.Step(1.0f / 60.0f, EGlassTempo::Default, 3.2f, /*bOrbitActive=*/false))
			{
				bConvergedProximity = true;
				break;
			}
		}
		TestTrue(TEXT("Stationary proximity damping converges and signals panel ActiveTimer stop"), bConvergedProximity);
		TestTrue(TEXT("Smoothed mouse window coordinate converges to target"),
			Beam.SmoothedMouseWindowPx.Equals(Beam.TargetMouseWindowPx, FPanelBorderBeamState::MouseRestEpsilon));
		TestTrue(TEXT("NodeA proximity alpha converges cleanly"),
			FMath::IsNearlyEqual(Beam.NodeAlphas[&KeyA].CurrentAlpha, 0.76f, 1e-3f));
		TestTrue(TEXT("NodeB proximity alpha converges cleanly"),
			FMath::IsNearlyEqual(Beam.NodeAlphas[&KeyB].CurrentAlpha, 0.52f, 1e-3f));
		TestEqual(TEXT("Proximity-only state does not advance orbit angle"), Beam.OrbitPhaseRad, 0.0f);
		TestEqual(TEXT("Proximity-only state does not advance hue flow"), Beam.HuePhaseCycles, 0.0f);

		// Moving away fades all nodes to 0 and prunes entries so timer stops at 0-Tick rest
		Beam.NodeAlphas[&KeyA].TargetAlpha = 0.0f;
		Beam.NodeAlphas[&KeyB].TargetAlpha = 0.0f;
		bool bFadedOut = false;
		for (int32 StepIdx = 0; StepIdx < 240; ++StepIdx)
		{
			if (!Beam.Step(1.0f / 60.0f, EGlassTempo::Default, 3.2f, /*bOrbitActive=*/false))
			{
				bFadedOut = true;
				break;
			}
		}
		TestTrue(TEXT("Leaving proximity fades out cleanly and stops timer"), bFadedOut);
		TestEqual(TEXT("Converged zero entries are pruned from NodeAlphas"), Beam.NodeAlphas.Num(), 0);

		// Hover / Selected activates continuous rainbow orbit + hue flow
		constexpr float PeriodSec = 3.2f;
		bool bKeptAliveAllSteps = true;
		for (int32 StepIdx = 0; StepIdx < 30; ++StepIdx) // 0.5s at 60Hz
		{
			const bool bContinue = Beam.Step(1.0f / 60.0f, EGlassTempo::Default, PeriodSec, /*bOrbitActive=*/true);
			bKeptAliveAllSteps = bKeptAliveAllSteps && bContinue;
		}
		TestTrue(TEXT("Hover/Selected keeps panel ActiveTimer alive for continuous orbit"), bKeptAliveAllSteps);
		const float ExpectedOrbit = UE_TWO_PI * (0.5f / PeriodSec);
		const float ExpectedHue = 0.5f / (PeriodSec * FPanelBorderBeamState::HueToOrbitRatio);
		TestTrue(TEXT("OrbitPhaseRad advances accurately with RotationPeriod"),
			FMath::IsNearlyEqual(Beam.OrbitPhaseRad, ExpectedOrbit, 1e-2f));
		TestTrue(TEXT("HuePhaseCycles advances smoothly for rainbow spectral flow"),
			FMath::IsNearlyEqual(Beam.HuePhaseCycles, ExpectedHue, 1e-2f));

		// Extreme frame-time spike stability (no NaN)
		for (int32 SpikeIdx = 0; SpikeIdx < 10; ++SpikeIdx)
		{
			Beam.Step(2.5f, EGlassTempo::Quick, PeriodSec, /*bOrbitActive=*/true);
			TestFalse(TEXT("OrbitPhaseRad stays finite under huge dt"), FMath::IsNaN(Beam.OrbitPhaseRad));
			TestFalse(TEXT("HuePhaseCycles stays finite under huge dt"), FMath::IsNaN(Beam.HuePhaseCycles));
			TestFalse(TEXT("SmoothedMouseWindowPx stays finite under huge dt"), Beam.SmoothedMouseWindowPx.ContainsNaN());
		}

		// Partial-repaint grace window: unseen selected node survives < UnseenPassGrace passes without 1-frame blackout,
		// then fades out cleanly once unseen >= UnseenPassGrace passes.
		Beam.Reset();
		Beam.PaintPassSerial = 10;
		Beam.NodeAlphas.Add(&KeyA, FPanelBorderBeamState::FNodeBeamEntry{ 1.0f, 1.0f, 10ull, false, true });
		Beam.BeginPaintPass(); // Pass 11 (1 unseen pass)
		Beam.BeginPaintPass(); // Pass 12 (2 unseen passes)
		TestTrue(TEXT("Selected node survives partial repaint within grace window without flashing off"),
			Beam.HasAnyOrbitNode() && Beam.NodeAlphas.Contains(&KeyA) && FMath::IsNearlyEqual(Beam.NodeAlphas[&KeyA].CurrentAlpha, 1.0f, 1e-4f));
		Beam.BeginPaintPass(); // Pass 13 (3 unseen passes)
		Beam.BeginPaintPass(); // Pass 14 (4 unseen passes == UnseenPassGrace)
		TestFalse(TEXT("Culled/offscreen node clears orbit flag after UnseenPassGrace passes"), Beam.HasAnyOrbitNode());
		TestEqual(TEXT("Culled/offscreen node sets TargetAlpha=0 for smooth fade instead of abrupt wipe"),
			Beam.NodeAlphas[&KeyA].TargetAlpha, 0.0f);
		TestTrue(TEXT("Culled/offscreen node keeps CurrentAlpha=1.0 on grace boundary so it fades smoothly"),
			FMath::IsNearlyEqual(Beam.NodeAlphas[&KeyA].CurrentAlpha, 1.0f, 1e-4f));
	}

	// 4) D3D12 GPU RDG pixel readback: Layer 1 edge arc, Layer 2 inward wash, Layer 3 outer bloom,
	//    directional cursor tracking, rainbow orbit rotation, resting/diagnostic/MediumDetail safety
	if (GUsingNullRHI || !FSlateApplication::IsInitialized())
	{
		AddError(TEXT("BorderBeam GPU readback requires an active RHI and SlateApplication."));
		return false;
	}

	FDispersionRenderHarness Harness;
	const TSharedRef<SWidget> BlackBg = MakeColorQuad(FLinearColor::Black);

	auto MakeBeamTestParams = [](uint8 LOD, float BeamIntensity, float BloomSpreadPx,
		const FVector2f& MousePx, bool bMouseValid, float OrbitRad, float HuePhase, bool bDiagnostic = false)
	{
		FGlassGlobalRenderParams Params = MakePureOpticalParams(0.0f, 0.0f, LOD);
		Params.RefractionPx = 0.0f;
		Params.BevelHighlightStrength = 0.0f;
		Params.ShadowSpreadPx = 0.0f;
		Params.ShadowOpacity = 0.0f;
		Params.GlowStrength = 0.0f;
		Params.BorderBeamIntensity = BeamIntensity;
		Params.BorderBeamBloomSpreadPx = BloomSpreadPx;
		Params.BorderBeamPalette = LiquidGlassBeamPalette::Colorful;
		Params.BorderBeamMouseWindowPx = MousePx;
		Params.bBorderBeamMouseValid = bMouseValid;
		Params.BorderBeamOrbitPhaseRad = OrbitRad;
		Params.BorderBeamHuePhase = HuePhase;
		Params.bDiagnosticUndistorted = bDiagnostic;
		return Params;
	};

	auto MakeBeamNode = [](float BeamAlpha, uint32 Flags, uint8 LOD = LiquidGlassLODLevel::DefaultDetail)
	{
		LiquidGlassPacking::FNodePackInput Input;
		Input.RectMinPx = FVector2f(36.0f, 36.0f);
		Input.RectSizePx = FVector2f(56.0f, 56.0f);
		Input.CornerRadiusPx = 12.0f;
		Input.ZoomFactor = 1.0f;
		Input.TintVeil = 0.0f;
		Input.GlassOpacity = 1.0f;
		Input.BeamAlpha = BeamAlpha;
		Input.LOD = LOD;
		Input.Flags = Flags;
		return LiquidGlassPacking::PackNode(Input);
	};

	auto SampleRowMaxRGB = [](const TArray<FColor>& Pixels, int32 Y, int32 X0, int32 X1) -> int32
	{
		int32 Peak = 0;
		for (int32 X = X0; X <= X1; ++X)
		{
			const FColor& Px = Pixels[Y * TargetExtent + X];
			Peak = FMath::Max(Peak, FMath::Max3(int32(Px.R), int32(Px.G), int32(Px.B)));
		}
		return Peak;
	};

	// A) Resting node (BeamAlpha = 0, unselected): 0 border highlight, 0 outer bloom
	TArray<FColor> RestingPixels;
	if (!Harness.DrawScene(BlackBg,
			MakeBeamTestParams(LiquidGlassLODLevel::DefaultDetail, 1.0f, 10.0f, FVector2f(16.0f, 64.0f), true, 0.0f, 0.0f),
			MakeBeamNode(0.0f, LiquidGlassFlags::None), RestingPixels))
	{
		AddError(TEXT("Failed to render resting Border Beam baseline."));
		return false;
	}
	TestTrue(TEXT("Resting node (BeamAlpha=0) emits zero edge/outer beam pixels"),
		SampleRowMaxRGB(RestingPixels, MidRowY, 10, 118) <= 2);

	// B) Proximity magnetic beam facing cursor at (16, 64) (20px left of left edge X=36)
	TArray<FColor> ProximityPixels;
	if (!Harness.DrawScene(BlackBg,
			MakeBeamTestParams(LiquidGlassLODLevel::DefaultDetail, 1.0f, 10.0f, FVector2f(16.0f, 64.0f), true, 0.0f, 0.0f),
			MakeBeamNode(0.85f, LiquidGlassFlags::None), ProximityPixels))
	{
		AddError(TEXT("Failed to render proximity magnetic Border Beam."));
		return false;
	}

	const int32 LeftEdgePeak = SampleRowMaxRGB(ProximityPixels, MidRowY, 35, 37);
	const int32 RightEdgePeak = SampleRowMaxRGB(ProximityPixels, MidRowY, 91, 93);
	const int32 LeftWashPeak = SampleRowMaxRGB(ProximityPixels, MidRowY, 39, 44);
	const int32 CenterPeak = SampleRowMaxRGB(ProximityPixels, MidRowY, 62, 66);
	const int32 LeftOuterBloomPeak = SampleRowMaxRGB(ProximityPixels, MidRowY, 29, 34);
	const int32 FarExteriorPeak = SampleRowMaxRGB(ProximityPixels, MidRowY, 8, 12);

	TestTrue(FString::Printf(TEXT("Layer 1 crisp edge arc illuminates cursor-facing border (LeftEdge=%d)"), LeftEdgePeak),
		LeftEdgePeak >= 90);
	TestTrue(FString::Printf(TEXT("Magnetic beam aims toward cursor rather than opposite edge (Left=%d, Right=%d)"), LeftEdgePeak, RightEdgePeak),
		LeftEdgePeak > RightEdgePeak + 50);
	TestTrue(FString::Printf(TEXT("Layer 2 inward soft wash glows inside border and decays toward center (Wash=%d, Center=%d)"), LeftWashPeak, CenterPeak),
		LeftWashPeak >= 15 && LeftWashPeak > CenterPeak + 10);
	TestTrue(FString::Printf(TEXT("Layer 3 outer bloom illuminates exterior pixels outside Squircle border (Outer=%d)"), LeftOuterBloomPeak),
		LeftOuterBloomPeak >= 25);
	TestTrue(FString::Printf(TEXT("Layer 3 outer bloom fades cleanly to 0 before quad edge (FarExterior=%d)"), FarExteriorPeak),
		FarExteriorPeak <= 2);

	// C) Selected rainbow orbit at two phases (Orbit = 0 on right edge vs Orbit = PI on left edge)
	TArray<FColor> OrbitRightPixels;
	TArray<FColor> OrbitLeftPixels;
	if (!Harness.DrawScene(BlackBg,
			MakeBeamTestParams(LiquidGlassLODLevel::DefaultDetail, 1.0f, 10.0f, FVector2f::ZeroVector, false, 0.0f, 0.0f),
			MakeBeamNode(1.0f, LiquidGlassFlags::Selected), OrbitRightPixels)
		|| !Harness.DrawScene(BlackBg,
			MakeBeamTestParams(LiquidGlassLODLevel::DefaultDetail, 1.0f, 10.0f, FVector2f::ZeroVector, false, UE_PI, 0.35f),
			MakeBeamNode(1.0f, LiquidGlassFlags::Selected), OrbitLeftPixels))
	{
		AddError(TEXT("Failed to render Selected rainbow orbit Border Beam phases."));
		return false;
	}

	const int32 OrbitARight = SampleRowMaxRGB(OrbitRightPixels, MidRowY, 91, 93);
	const int32 OrbitALeft = SampleRowMaxRGB(OrbitRightPixels, MidRowY, 35, 37);
	const int32 OrbitBRight = SampleRowMaxRGB(OrbitLeftPixels, MidRowY, 91, 93);
	const int32 OrbitBLeft = SampleRowMaxRGB(OrbitLeftPixels, MidRowY, 35, 37);
	TestTrue(FString::Printf(TEXT("Orbit phase 0 concentrates bright beam on right border (Right=%d, Left=%d)"), OrbitARight, OrbitALeft),
		OrbitARight > OrbitALeft + 40);
	TestTrue(FString::Printf(TEXT("Orbit phase PI rotates bright beam to left border (Left=%d, Right=%d)"), OrbitBLeft, OrbitBRight),
		OrbitBLeft > OrbitBRight + 40);

	// Verify Colorful rainbow spectrum exhibits strong RGB chroma separation along the border
	int32 MaxRainbowChroma = 0;
	for (const FIntPoint& Pt : { FIntPoint(92, 64), FIntPoint(36, 64), FIntPoint(64, 36), FIntPoint(64, 92) })
	{
		MaxRainbowChroma = FMath::Max(MaxRainbowChroma, MaxChannelSpread(OrbitRightPixels[Pt.Y * TargetExtent + Pt.X]));
	}
	TestTrue(FString::Printf(TEXT("Colorful rainbow palette renders vivid multi-channel spectrum (MaxChroma=%d)"), MaxRainbowChroma),
		MaxRainbowChroma >= 45);

	// D) DiagnosticUndistorted completely skips Border Beam
	TArray<FColor> DiagPixels;
	if (!Harness.DrawScene(BlackBg,
			MakeBeamTestParams(LiquidGlassLODLevel::DefaultDetail, 1.0f, 10.0f, FVector2f(16.0f, 64.0f), true, 0.0f, 0.0f, /*bDiagnostic=*/true),
			MakeBeamNode(1.0f, LiquidGlassFlags::Selected), DiagPixels))
	{
		AddError(TEXT("Failed to render DiagnosticUndistorted Border Beam skip check."));
		return false;
	}
	TestTrue(TEXT("DiagnosticUndistorted completely skips Border Beam rendering"),
		SampleRowMaxRGB(DiagPixels, MidRowY, 10, 118) <= 2);

	// E) MediumDetail (LIQUID_GLASS_SIMPLIFIED) retains lightweight interior border arc while skipping exterior outer bloom
	TArray<FColor> MediumBeamPixels;
	if (!Harness.DrawScene(BlackBg,
			MakeBeamTestParams(LiquidGlassLODLevel::MediumDetail, 1.0f, 10.0f, FVector2f(16.0f, 64.0f), true, 0.0f, 0.0f),
			MakeBeamNode(1.0f, LiquidGlassFlags::None, LiquidGlassLODLevel::MediumDetail), MediumBeamPixels))
	{
		AddError(TEXT("Failed to render MediumDetail Border Beam LOD check."));
		return false;
	}
	const int32 MedInteriorEdge = SampleRowMaxRGB(MediumBeamPixels, MidRowY, 36, 40);
	const int32 MedExteriorOuter = SampleRowMaxRGB(MediumBeamPixels, MidRowY, 26, 33);
	TestTrue(FString::Printf(TEXT("MediumDetail retains lightweight interior edge highlight (Edge=%d)"), MedInteriorEdge),
		MedInteriorEdge >= 40);
	TestTrue(FString::Printf(TEXT("MediumDetail skips exterior outer bloom to save fill-rate (Outer=%d)"), MedExteriorOuter),
		MedExteriorOuter <= 2);

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
