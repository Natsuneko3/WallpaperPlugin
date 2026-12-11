// Copyright NatsuNeko. All Rights Reserved.

#include "PanelGlassDrawers.h"

#include "LiquidGlassShaders.h"

#include "CommonRenderResources.h"
#include "GlobalShader.h"
#include "PipelineStateCache.h"
#include "PixelFormat.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "RHIStaticStates.h"
#include "ScreenPass.h"

namespace LiquidGlassRendering
{
	/** Slate's non-HDR elements target is gamma encoded with the 2.2 display gamma. */
	static constexpr float SlateDisplayGamma = 2.2f;

	/** DualKawaseOffset at/above which the symmetric 1/2 -> 1/4 -> 1/8 -> 1/4 schedule is used. */
	static constexpr float LargeRadiusKawaseOffset = 2.5f;

	static ETextureCreateFlags GetTransientRenderTargetFlags()
	{
		return ETextureCreateFlags::RenderTargetable | ETextureCreateFlags::ShaderResource;
	}

	static FIntPoint GetElementsOffsetPx(const ICustomSlateElement::FDrawPassInputs& Inputs)
	{
		return FIntPoint(FMath::RoundToInt(Inputs.ElementsOffset.X), FMath::RoundToInt(Inputs.ElementsOffset.Y));
	}

	/** Panel clip rect (window px) -> render-target px, clamped to the target extent. */
	static FIntRect ResolvePanelRectInTarget(const FIntRect& PanelClipRectPx, const ICustomSlateElement::FDrawPassInputs& Inputs)
	{
		const FIntPoint Offset = GetElementsOffsetPx(Inputs);
		FIntRect Rect(PanelClipRectPx.Min + Offset, PanelClipRectPx.Max + Offset);
		Rect.Clip(FIntRect(FIntPoint::ZeroValue, Inputs.OutputTexture->Desc.Extent));
		return Rect;
	}

	static FVector4f MakeBilinearBounds(const FIntRect& Rect, const FIntPoint& Extent)
	{
		const float InvX = 1.0f / static_cast<float>(FMath::Max(Extent.X, 1));
		const float InvY = 1.0f / static_cast<float>(FMath::Max(Extent.Y, 1));
		return FVector4f(
			(static_cast<float>(Rect.Min.X) + 0.5f) * InvX,
			(static_cast<float>(Rect.Min.Y) + 0.5f) * InvY,
			(static_cast<float>(Rect.Max.X) - 0.5f) * InvX,
			(static_cast<float>(Rect.Max.Y) - 0.5f) * InvY);
	}

	static EPixelFormat ChoosePyramidFormat(bool bOutputIsHDRDisplay, EPixelFormat OutputFormat)
	{
		// scRGB / HDR content can be negative or > 1: R11G11B10 cannot hold it.
		if (bOutputIsHDRDisplay || OutputFormat == PF_FloatRGBA)
		{
			return PF_FloatRGBA;
		}

		if (UE::PixelFormat::HasCapabilities(PF_FloatR11G11B10, EPixelFormatCapabilities::Texture2D | EPixelFormatCapabilities::RenderTarget))
		{
			return PF_FloatR11G11B10;
		}

		return PF_FloatRGBA;
	}

	static FIntPoint DivideExtent(const FIntPoint& Extent, int32 Divisor)
	{
		return FIntPoint(FMath::Max(Extent.X / Divisor, 2), FMath::Max(Extent.Y / Divisor, 2));
	}

	static bool IsStateValidFor(const FPanelGlassRenderState& State, const FRDGBuilder& GraphBuilder)
	{
		return State.bValidThisFrame
			&& State.ActiveGraphBuilder == &GraphBuilder
			&& State.CaptureFrameCounterRT == GFrameCounterRenderThread
			&& State.SnapshotFullTex != nullptr
			&& State.BlurredHalfTex != nullptr
			&& State.CapturedRectPx.Width() > 0
			&& State.CapturedRectPx.Height() > 0;
	}

	/** One Dual-Kawase pass: Input(InputRect) -> new OutputExtent texture. */
	static FRDGTextureRef AddDualKawasePass(
		FRDGBuilder& GraphBuilder,
		bool bUpsample,
		FRDGTextureRef InputTexture,
		const FIntRect& InputRect,
		const FIntPoint& OutputExtent,
		EPixelFormat OutputFormat,
		float KawaseOffset,
		const TCHAR* OutputName)
	{
		FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);

		FRDGTextureRef OutputTexture = GraphBuilder.CreateTexture(
			FRDGTextureDesc::Create2D(OutputExtent, OutputFormat, FClearValueBinding::None, GetTransientRenderTargetFlags()),
			OutputName);

		const FScreenPassTextureViewport InputViewport(InputTexture, InputRect);
		const FScreenPassTextureViewport OutputViewport(OutputTexture);
		const FScreenPassTextureViewportParameters InputParameters = GetScreenPassTextureViewportParameters(InputViewport);

		FLiquidGlassBlurParameters* PassParameters = GraphBuilder.AllocParameters<FLiquidGlassBlurParameters>();
		PassParameters->InputTexture = InputTexture;
		PassParameters->InputSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		// For 2:1 downsamples this equals 1.0 input texel; for high-res wallpaper fallback it widens to avoid aliasing.
		const float StepScaleX = bUpsample ? 1.0f : FMath::Max(0.5f * static_cast<float>(InputRect.Width()) / static_cast<float>(FMath::Max(OutputExtent.X, 1)), 1.0f);
		const float StepScaleY = bUpsample ? 1.0f : FMath::Max(0.5f * static_cast<float>(InputRect.Height()) / static_cast<float>(FMath::Max(OutputExtent.Y, 1)), 1.0f);
		PassParameters->InputTexelSizeAndOffset = FVector4f(InputParameters.ExtentInverse.X * StepScaleX, InputParameters.ExtentInverse.Y * StepScaleY, KawaseOffset, 0.0f);
		PassParameters->InputUVBounds = FVector4f(InputParameters.UVViewportBilinearMin, InputParameters.UVViewportBilinearMax);
		PassParameters->RenderTargets[0] = FRenderTargetBinding(OutputTexture, ERenderTargetLoadAction::ENoAction);

		if (bUpsample)
		{
			TShaderMapRef<FDualKawaseUpsamplePS> PixelShader(ShaderMap);
			AddDrawScreenPass(
				GraphBuilder,
				RDG_EVENT_NAME("WallpaperGlass.KawaseUp %dx%d", OutputExtent.X, OutputExtent.Y),
				FScreenPassViewInfo(GMaxRHIFeatureLevel),
				OutputViewport,
				InputViewport,
				PixelShader,
				PassParameters);
		}
		else
		{
			TShaderMapRef<FDualKawaseDownsamplePS> PixelShader(ShaderMap);
			AddDrawScreenPass(
				GraphBuilder,
				RDG_EVENT_NAME("WallpaperGlass.KawaseDown %dx%d", OutputExtent.X, OutputExtent.Y),
				FScreenPassViewInfo(GMaxRHIFeatureLevel),
				OutputViewport,
				InputViewport,
				PixelShader,
				PassParameters);
		}

		return OutputTexture;
	}

	/**
	 * Panel snapshot + Dual-Kawase pyramid. Writes the result into State (always resets it first).
	 *  - Backbuffer mode: copies only the panel's CaptureRect out of Inputs.OutputTexture.
	 *  - Wallpaper fallback: registers the wallpaper RHI texture (zero copy) and maps WallpaperUVRect.
	 */
	static void BuildPanelCapture(
		FRDGBuilder& GraphBuilder,
		const ICustomSlateElement::FDrawPassInputs& Inputs,
		const FGlassGlobalRenderParams& Params,
		FRHITexture* FallbackTexture,
		FPanelGlassRenderState& State)
	{
		State = FPanelGlassRenderState();
		State.ActiveGraphBuilder = &GraphBuilder;
		State.CaptureFrameCounterRT = GFrameCounterRenderThread;

		// LowDetail / LowestDetail: 0 RDG passes (Slate rounded-box fallback is drawn by the game thread side).
		if (Inputs.OutputTexture == nullptr || Params.PanelLOD <= LiquidGlassLODLevel::LowDetail)
		{
			return;
		}

		const FRDGTextureDesc& OutputDesc = Inputs.OutputTexture->Desc;
		const FIntRect CaptureRect = ResolvePanelRectInTarget(Params.PanelClipRectPx, Inputs);
		if (CaptureRect.Width() < 2 || CaptureRect.Height() < 2)
		{
			return;
		}

		RDG_EVENT_SCOPE(GraphBuilder, "WallpaperGlass.PanelCapture %dx%d", CaptureRect.Width(), CaptureRect.Height());

		const FIntPoint CaptureSize = CaptureRect.Size();
		const bool bOutputHardwareSRGB = EnumHasAnyFlags(OutputDesc.Flags, ETextureCreateFlags::SRGB);
		const bool bUseWallpaperFallback = !Params.bEnableBackbufferRefract && FallbackTexture != nullptr;

		FRDGTextureRef SnapshotTexture = nullptr;
		FIntRect SourceRect;
		FVector4f SnapshotUVRect(0.0f, 0.0f, 1.0f, 1.0f);
		bool bSourceIsEncoded = false;

		if (!bUseWallpaperFallback)
		{
			if (OutputDesc.NumSamples != 1)
			{
				return;
			}

			ETextureCreateFlags SnapshotFlags = GetTransientRenderTargetFlags();
			if (bOutputHardwareSRGB)
			{
				SnapshotFlags |= ETextureCreateFlags::SRGB;
			}

			SnapshotTexture = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(CaptureSize, OutputDesc.Format, FClearValueBinding::None, SnapshotFlags),
				TEXT("WallpaperGlass.PanelSnapshot"));

			FRHICopyTextureInfo CopyInfo;
			CopyInfo.SourcePosition = FIntVector(CaptureRect.Min.X, CaptureRect.Min.Y, 0);
			CopyInfo.DestPosition = FIntVector::ZeroValue;
			CopyInfo.Size = FIntVector(CaptureSize.X, CaptureSize.Y, 1);
			AddCopyTexturePass(GraphBuilder, Inputs.OutputTexture, SnapshotTexture, CopyInfo);

			SourceRect = FIntRect(FIntPoint::ZeroValue, CaptureSize);
			bSourceIsEncoded = !Inputs.bOutputIsHDRDisplay && !bOutputHardwareSRGB;
		}
		else
		{
			SnapshotTexture = RegisterExternalTexture(GraphBuilder, FallbackTexture, TEXT("WallpaperGlass.FallbackSource"));

			const FIntPoint SourceExtent = SnapshotTexture->Desc.Extent;
			if (SourceExtent.X < 1 || SourceExtent.Y < 1)
			{
				return;
			}

			const float MinU = FMath::Clamp(Params.WallpaperUVRect.X, 0.0f, 1.0f);
			const float MinV = FMath::Clamp(Params.WallpaperUVRect.Y, 0.0f, 1.0f);
			const float MaxU = FMath::Clamp(Params.WallpaperUVRect.X + Params.WallpaperUVRect.Z, MinU, 1.0f);
			const float MaxV = FMath::Clamp(Params.WallpaperUVRect.Y + Params.WallpaperUVRect.W, MinV, 1.0f);

			SourceRect = FIntRect(
				FMath::FloorToInt(MinU * SourceExtent.X),
				FMath::FloorToInt(MinV * SourceExtent.Y),
				FMath::CeilToInt(MaxU * SourceExtent.X),
				FMath::CeilToInt(MaxV * SourceExtent.Y));
			SourceRect.Max.X = FMath::Clamp(FMath::Max(SourceRect.Max.X, SourceRect.Min.X + 1), 1, SourceExtent.X);
			SourceRect.Max.Y = FMath::Clamp(FMath::Max(SourceRect.Max.Y, SourceRect.Min.Y + 1), 1, SourceExtent.Y);
			SourceRect.Min.X = FMath::Clamp(SourceRect.Min.X, 0, SourceRect.Max.X - 1);
			SourceRect.Min.Y = FMath::Clamp(SourceRect.Min.Y, 0, SourceRect.Max.Y - 1);

			const bool bDegenerateUV = (MaxU - MinU) <= UE_KINDA_SMALL_NUMBER || (MaxV - MinV) <= UE_KINDA_SMALL_NUMBER;
			SnapshotUVRect = bDegenerateUV
				? FVector4f(
					static_cast<float>(SourceRect.Min.X) / SourceExtent.X,
					static_cast<float>(SourceRect.Min.Y) / SourceExtent.Y,
					static_cast<float>(SourceRect.Width()) / SourceExtent.X,
					static_cast<float>(SourceRect.Height()) / SourceExtent.Y)
				: FVector4f(MinU, MinV, MaxU - MinU, MaxV - MinV);

			// sRGB-flagged textures are linearized by the sampler; others hold gamma-encoded values.
			bSourceIsEncoded = !EnumHasAnyFlags(SnapshotTexture->Desc.Flags, ETextureCreateFlags::SRGB);
		}

		// Dual-Kawase pyramid.
		const EPixelFormat PyramidFormat = ChoosePyramidFormat(Inputs.bOutputIsHDRDisplay, OutputDesc.Format);
		const float K = FMath::Max(Params.DualKawaseOffset, 0.25f);
		const FIntPoint ExtentHalf = DivideExtent(CaptureSize, 2);

		FRDGTextureRef BlurredTexture = nullptr;

		if (Params.PanelLOD <= LiquidGlassLODLevel::MediumDetail)
		{
			// MediumDetail: 2-pass reduced pyramid (Pass 1 + Pass 4).
			FRDGTextureRef DownHalf = AddDualKawasePass(GraphBuilder, false, SnapshotTexture, SourceRect, ExtentHalf, PyramidFormat, 1.0f * K, TEXT("WallpaperGlass.DownHalf"));
			BlurredTexture = AddDualKawasePass(GraphBuilder, true, DownHalf, FIntRect(FIntPoint::ZeroValue, ExtentHalf), ExtentHalf, PyramidFormat, 1.0f * K, TEXT("WallpaperGlass.BlurredHalf"));
		}
		else
		{
			const FIntPoint ExtentQuarter = DivideExtent(CaptureSize, 4);

			FRDGTextureRef DownHalf = AddDualKawasePass(GraphBuilder, false, SnapshotTexture, SourceRect, ExtentHalf, PyramidFormat, 1.0f * K, TEXT("WallpaperGlass.DownHalf"));
			FRDGTextureRef DownQuarter = AddDualKawasePass(GraphBuilder, false, DownHalf, FIntRect(FIntPoint::ZeroValue, ExtentHalf), ExtentQuarter, PyramidFormat, 1.25f * K, TEXT("WallpaperGlass.DownQuarter"));

			if (K >= LargeRadiusKawaseOffset)
			{
				// Large radius: Down 1/2 -> Down 1/4 -> Down 1/8 -> Up 1/4 (exactly 4 passes).
				const FIntPoint ExtentEighth = DivideExtent(CaptureSize, 8);
				FRDGTextureRef DownEighth = AddDualKawasePass(GraphBuilder, false, DownQuarter, FIntRect(FIntPoint::ZeroValue, ExtentQuarter), ExtentEighth, PyramidFormat, 1.5f * K, TEXT("WallpaperGlass.DownEighth"));
				BlurredTexture = AddDualKawasePass(GraphBuilder, true, DownEighth, FIntRect(FIntPoint::ZeroValue, ExtentEighth), ExtentQuarter, PyramidFormat, 1.25f * K, TEXT("WallpaperGlass.BlurredQuarter"));
			}
			else
			{
				// Default: Down 1/2 -> Down 1/4 -> Up 1/2 -> Up 1/2.
				FRDGTextureRef UpHalfMid = AddDualKawasePass(GraphBuilder, true, DownQuarter, FIntRect(FIntPoint::ZeroValue, ExtentQuarter), ExtentHalf, PyramidFormat, 1.25f * K, TEXT("WallpaperGlass.UpHalfMid"));
				BlurredTexture = AddDualKawasePass(GraphBuilder, true, UpHalfMid, FIntRect(FIntPoint::ZeroValue, ExtentHalf), ExtentHalf, PyramidFormat, 1.0f * K, TEXT("WallpaperGlass.BlurredHalf"));
			}
		}

		const FIntPoint BlurredExtent = BlurredTexture->Desc.Extent;

		State.SnapshotFullTex      = SnapshotTexture;
		State.BlurredHalfTex       = BlurredTexture;
		State.CapturedRectPx       = CaptureRect;
		State.bSourceIsSRGBEncoded = bSourceIsEncoded;
		State.SnapshotUVRect       = SnapshotUVRect;
		State.SnapshotUVBounds     = MakeBilinearBounds(SourceRect, SnapshotTexture->Desc.Extent);
		State.BlurredUVBounds      = MakeBilinearBounds(FIntRect(FIntPoint::ZeroValue, BlurredExtent), BlurredExtent);
		State.PyramidLOD           = Params.PanelLOD;
		State.bValidThisFrame      = true;
	}
}

// ---------------------------------------------------------------------------
// FPanelGlassCaptureDrawer
// ---------------------------------------------------------------------------

FPanelGlassCaptureDrawer::FPanelGlassCaptureDrawer(TSharedRef<FPanelGlassRenderState, ESPMode::ThreadSafe> InSharedState)
	: SharedState(MoveTemp(InSharedState))
	, RenderData(MakeShared<FRenderData, ESPMode::ThreadSafe>())
{
}

void FPanelGlassCaptureDrawer::StageFrameParams_GameThread(const FGlassGlobalRenderParams& InParams, FTextureRHIRef InFallbackWallpaperRHI)
{
	check(IsInGameThread());
	StagedParamsGT = InParams;
	StagedFallbackTexGT = MoveTemp(InFallbackWallpaperRHI);
}

void FPanelGlassCaptureDrawer::PostCustomElementAdded(FSlateElementBatcher& ElementBatcher) const
{
	ENQUEUE_RENDER_COMMAND(WallpaperGlassStageCapture)(
		[Data = RenderData, Params = StagedParamsGT, FallbackTex = StagedFallbackTexGT](FRHICommandListImmediate&) mutable
		{
			Data->Params = Params;
			Data->FallbackTex = MoveTemp(FallbackTex);
		});
}

void FPanelGlassCaptureDrawer::Draw_RenderThread(FRDGBuilder& GraphBuilder, const FDrawPassInputs& Inputs)
{
	check(IsInRenderingThread());
	LiquidGlassRendering::BuildPanelCapture(GraphBuilder, Inputs, RenderData->Params, RenderData->FallbackTex.GetReference(), SharedState.Get());
}

// ---------------------------------------------------------------------------
// FPanelGlassBatchDrawer
// ---------------------------------------------------------------------------

FPanelGlassBatchDrawer::FPanelGlassBatchDrawer(TSharedRef<FPanelGlassRenderState, ESPMode::ThreadSafe> InSharedState)
	: SharedState(MoveTemp(InSharedState))
	, RenderData(MakeShared<FRenderData, ESPMode::ThreadSafe>())
{
}

void FPanelGlassBatchDrawer::ResetBatch_GameThread(const FGlassGlobalRenderParams& InParams)
{
	check(IsInGameThread());
	StagedParamsGT = InParams;
	StagedNodesGT.Reset();
}

void FPanelGlassBatchDrawer::AppendNode_GameThread(const FGlassNodeDrawData& NodeData)
{
	check(IsInGameThread());
	StagedNodesGT.Add(NodeData);
}

void FPanelGlassBatchDrawer::PostCustomElementAdded(FSlateElementBatcher& ElementBatcher) const
{
	// Copy (not move): cached/invalidation-panel element lists can be re-batched without a new OnPaint.
	ENQUEUE_RENDER_COMMAND(WallpaperGlassStageBatch)(
		[Data = RenderData, Params = StagedParamsGT, Nodes = StagedNodesGT](FRHICommandListImmediate&) mutable
		{
			Data->Params = Params;
			Data->Nodes = MoveTemp(Nodes);
		});
}

void FPanelGlassBatchDrawer::Draw_RenderThread(FRDGBuilder& GraphBuilder, const FDrawPassInputs& Inputs)
{
	using namespace LiquidGlassRendering;
	check(IsInRenderingThread());

	const FGlassGlobalRenderParams& ParamsRT = RenderData->Params;
	const TArray<FGlassNodeDrawData>& NodesRT = RenderData->Nodes;

	const int32 NumNodes = NodesRT.Num();
	if (NumNodes <= 0 || Inputs.OutputTexture == nullptr || ParamsRT.PanelLOD <= LiquidGlassLODLevel::LowDetail)
	{
		return;
	}

	FPanelGlassRenderState& State = SharedState.Get();
	if (!IsStateValidFor(State, GraphBuilder))
	{
		// No capture emitted this frame (e.g. wire-layer hook missing): self-capture from the backbuffer
		// so the glass stays visible. The snapshot then already contains Slate node shadows.
		BuildPanelCapture(GraphBuilder, Inputs, ParamsRT, nullptr, State);
		if (!IsStateValidFor(State, GraphBuilder))
		{
			return;
		}
	}

	const FIntRect ScissorRect = ResolvePanelRectInTarget(ParamsRT.PanelClipRectPx, Inputs);
	if (ScissorRect.Width() <= 0 || ScissorRect.Height() <= 0)
	{
		return;
	}

	RDG_EVENT_SCOPE(GraphBuilder, "WallpaperGlass.NodeBatch %d", NumNodes);

	const FRDGTextureDesc& OutputDesc = Inputs.OutputTexture->Desc;
	const FIntPoint OutputExtent = OutputDesc.Extent;
	const bool bOutputEncoded = !Inputs.bOutputIsHDRDisplay && !EnumHasAnyFlags(OutputDesc.Flags, ETextureCreateFlags::SRGB);
	const uint8 EffectiveLOD = FMath::Min(ParamsRT.PanelLOD, State.PyramidLOD);
	const bool bSimplified = EffectiveLOD <= LiquidGlassLODLevel::MediumDetail;

	// 4 uint4 per node; data is copied into RDG memory so NodesRT may be restaged next frame.
	static_assert(sizeof(FGlassNodeDrawData) == 4 * sizeof(FUintVector4), "Node buffer stride mismatch.");
	FRDGBufferRef NodeBuffer = CreateStructuredBuffer(
		GraphBuilder,
		TEXT("WallpaperGlass.NodeInstances"),
		sizeof(FUintVector4),
		static_cast<uint32>(NumNodes) * 4u,
		NodesRT.GetData(),
		static_cast<uint64>(NumNodes) * sizeof(FGlassNodeDrawData),
		ERDGInitialDataFlags::None);
	FRDGBufferSRVRef NodeBufferSRV = GraphBuilder.CreateSRV(FRDGBufferSRVDesc(NodeBuffer));

	const FIntRect& Captured = State.CapturedRectPx;
	const float OutputEncodeInvGamma = bOutputEncoded ? 1.0f / SlateDisplayGamma : 1.0f;

	FLiquidGlassNodeParameters* PassParameters = GraphBuilder.AllocParameters<FLiquidGlassNodeParameters>();
	PassParameters->ElementsViewProjection = Inputs.ElementsMatrix;
	PassParameters->NodeBuffer = NodeBufferSRV;
	PassParameters->CapturedRect = FVector4f(
		static_cast<float>(Captured.Min.X),
		static_cast<float>(Captured.Min.Y),
		1.0f / static_cast<float>(Captured.Width()),
		1.0f / static_cast<float>(Captured.Height()));
	PassParameters->SnapshotUVRect   = State.SnapshotUVRect;
	PassParameters->SnapshotUVBounds = State.SnapshotUVBounds;
	PassParameters->BlurredUVBounds  = State.BlurredUVBounds;
	PassParameters->AbsorptionColor  = FVector4f(ParamsRT.AbsorptionColor);
	PassParameters->InnerGlowColor   = FVector4f(ParamsRT.InnerGlowColor);
	PassParameters->OpticsParams0 = FVector4f(ParamsRT.RefractionPx, ParamsRT.EdgeWidthPx, FMath::Clamp(ParamsRT.ChromaticDispersion, 0.0f, 2.0f), FMath::Max(ParamsRT.DispersionMaxPx, 0.0f));
	PassParameters->OpticsParams1 = FVector4f(FMath::Clamp(ParamsRT.BlurStrength, 0.0f, 1.0f), ParamsRT.BevelHighlightStrength, FMath::Max(ParamsRT.ShadowSpreadPx, 0.0f), FMath::Clamp(ParamsRT.ShadowOpacity, 0.0f, 1.0f));
	PassParameters->OpticsParams2 = FVector4f(FMath::Max(ParamsRT.SquircleExponent, 2.0f), ParamsRT.GlowRadiusNorm, ParamsRT.GlowStrength, ParamsRT.bDiagnosticUndistorted ? 1.0f : 0.0f);
	PassParameters->ColorParams = FVector4f(
		State.bSourceIsSRGBEncoded ? SlateDisplayGamma : 1.0f,
		OutputEncodeInvGamma,
		static_cast<float>(EffectiveLOD),
		0.0f);
	PassParameters->SnapshotTexture = State.SnapshotFullTex;
	PassParameters->BlurredTexture = State.BlurredHalfTex;
	PassParameters->BilinearClampSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
	PassParameters->RenderTargets[0] = FRenderTargetBinding(Inputs.OutputTexture, ERenderTargetLoadAction::ELoad);

	FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
	TShaderMapRef<FLiquidGlassNodeVS> VertexShader(ShaderMap);

	FLiquidGlassNodePS::FPermutationDomain PermutationVector;
	PermutationVector.Set<FLiquidGlassNodePS::FSimplifiedDim>(bSimplified);
	TShaderMapRef<FLiquidGlassNodePS> PixelShader(ShaderMap, PermutationVector);

	ClearUnusedGraphResources(VertexShader, PixelShader, PassParameters);

	GraphBuilder.AddPass(
		RDG_EVENT_NAME("WallpaperGlass.InstancedNodes"),
		PassParameters,
		ERDGPassFlags::Raster,
		[PassParameters, VertexShader, PixelShader, OutputExtent, ScissorRect, NumNodes](FRDGAsyncTask, FRHICommandList& RHICmdList)
		{
			RHICmdList.SetViewport(0.0f, 0.0f, 0.0f, static_cast<float>(OutputExtent.X), static_cast<float>(OutputExtent.Y), 1.0f);

			FGraphicsPipelineStateInitializer GraphicsPSOInit;
			RHICmdList.ApplyCachedRenderTargets(GraphicsPSOInit);
			// Premultiplied alpha: composites translucent glass + soft shadow in 1 pass.
			GraphicsPSOInit.BlendState = TStaticBlendState<CW_RGBA, BO_Add, BF_One, BF_InverseSourceAlpha, BO_Add, BF_InverseDestAlpha, BF_One>::GetRHI();
			GraphicsPSOInit.RasterizerState = TStaticRasterizerState<FM_Solid, CM_None>::GetRHI();
			GraphicsPSOInit.DepthStencilState = TStaticDepthStencilState<false, CF_Always>::GetRHI();
			GraphicsPSOInit.BoundShaderState.VertexDeclarationRHI = GEmptyVertexDeclaration.VertexDeclarationRHI;
			GraphicsPSOInit.BoundShaderState.VertexShaderRHI = VertexShader.GetVertexShader();
			GraphicsPSOInit.BoundShaderState.PixelShaderRHI = PixelShader.GetPixelShader();
			GraphicsPSOInit.PrimitiveType = PT_TriangleList;
			SetGraphicsPipelineState(RHICmdList, GraphicsPSOInit, 0);

			SetShaderParameters(RHICmdList, VertexShader, VertexShader.GetVertexShader(), *PassParameters);
			SetShaderParameters(RHICmdList, PixelShader, PixelShader.GetPixelShader(), *PassParameters);

			RHICmdList.SetScissorRect(true, ScissorRect.Min.X, ScissorRect.Min.Y, ScissorRect.Max.X, ScissorRect.Max.Y);
			RHICmdList.DrawPrimitive(0, 2, static_cast<uint32>(NumNodes));
			RHICmdList.SetScissorRect(false, 0, 0, 0, 0);
		});

	// Optional additive Border Beam pass reusing the exact same NodeBuffer SRV (0 GPU cost when disabled/inactive).
	const bool bBeamHasVisibleEnergy = ParamsRT.bBeamProximityOnly
		? (ParamsRT.BeamPointerPresence > UE_KINDA_SMALL_NUMBER)
		: (ParamsRT.BeamAmbientStrength > UE_KINDA_SMALL_NUMBER || ParamsRT.BeamPointerPresence > UE_KINDA_SMALL_NUMBER);
	const bool bShouldDrawBeam = ParamsRT.bEnableBorderBeam
		&& !ParamsRT.bDiagnosticUndistorted
		&& ParamsRT.BeamStrength > UE_KINDA_SMALL_NUMBER
		&& bBeamHasVisibleEnergy;

	if (bShouldDrawBeam)
	{
		FBorderBeamNodeParameters* BeamPassParameters = GraphBuilder.AllocParameters<FBorderBeamNodeParameters>();
		BeamPassParameters->ElementsViewProjection = Inputs.ElementsMatrix;
		BeamPassParameters->NodeBuffer = NodeBufferSRV;
		BeamPassParameters->MouseParams = FVector4f(
			ParamsRT.SmoothedMouseWindowPx.X,
			ParamsRT.SmoothedMouseWindowPx.Y,
			ParamsRT.MouseWindowPx.X,
			ParamsRT.MouseWindowPx.Y);
		BeamPassParameters->MotionParams = FVector4f(
			ParamsRT.MouseVelocityPx.X,
			ParamsRT.MouseVelocityPx.Y,
			ParamsRT.BeamTimeSeconds,
			FMath::Clamp(ParamsRT.BeamPointerPresence, 0.0f, 1.0f));
		BeamPassParameters->BeamRadii = FVector4f(
			FMath::Max(ParamsRT.BeamCoreWidthPx, 0.25f),
			FMath::Max(ParamsRT.BeamInnerGlowPx, 1.0f),
			FMath::Max(ParamsRT.BeamOuterBloomPx, 1.0f),
			FMath::Max(ParamsRT.BeamMagnetRadiusPx, 16.0f));
		BeamPassParameters->BeamStyle = FVector4f(
			FMath::Clamp(ParamsRT.BeamStrength, 0.0f, 2.5f),
			FMath::Clamp(ParamsRT.BeamFlowSpeed, 0.0f, 3.0f),
			FMath::Clamp(ParamsRT.BeamAmbientStrength, 0.0f, 1.0f),
			0.0f);
		BeamPassParameters->BeamConfig = FVector4f(
			FMath::Max(ParamsRT.SquircleExponent, 2.0f),
			OutputEncodeInvGamma,
			static_cast<float>(FMath::Min<uint8>(ParamsRT.BeamPalette, LiquidGlassBeamPalette::Custom)),
			ParamsRT.bBeamProximityOnly ? 1.0f : 0.0f);
		BeamPassParameters->BeamColorA = FVector4f(ParamsRT.BeamColorA);
		BeamPassParameters->BeamColorB = FVector4f(ParamsRT.BeamColorB);
		BeamPassParameters->RenderTargets[0] = FRenderTargetBinding(Inputs.OutputTexture, ERenderTargetLoadAction::ELoad);

		TShaderMapRef<FBorderBeamNodeVS> BeamVS(ShaderMap);
		TShaderMapRef<FBorderBeamNodePS> BeamPS(ShaderMap);

		ClearUnusedGraphResources(BeamVS, BeamPS, BeamPassParameters);

		GraphBuilder.AddPass(
			RDG_EVENT_NAME("WallpaperGlass.BorderBeam"),
			BeamPassParameters,
			ERDGPassFlags::Raster,
			[BeamPassParameters, BeamVS, BeamPS, OutputExtent, ScissorRect, NumNodes](FRDGAsyncTask, FRHICommandList& RHICmdList)
			{
				RHICmdList.SetViewport(0.0f, 0.0f, 0.0f, static_cast<float>(OutputExtent.X), static_cast<float>(OutputExtent.Y), 1.0f);

				FGraphicsPipelineStateInitializer GraphicsPSOInit;
				RHICmdList.ApplyCachedRenderTargets(GraphicsPSOInit);
				// Pure additive RGB glow; destination alpha stays untouched.
				GraphicsPSOInit.BlendState = TStaticBlendState<CW_RGBA, BO_Add, BF_One, BF_One, BO_Add, BF_Zero, BF_One>::GetRHI();
				GraphicsPSOInit.RasterizerState = TStaticRasterizerState<FM_Solid, CM_None>::GetRHI();
				GraphicsPSOInit.DepthStencilState = TStaticDepthStencilState<false, CF_Always>::GetRHI();
				GraphicsPSOInit.BoundShaderState.VertexDeclarationRHI = GEmptyVertexDeclaration.VertexDeclarationRHI;
				GraphicsPSOInit.BoundShaderState.VertexShaderRHI = BeamVS.GetVertexShader();
				GraphicsPSOInit.BoundShaderState.PixelShaderRHI = BeamPS.GetPixelShader();
				GraphicsPSOInit.PrimitiveType = PT_TriangleList;
				SetGraphicsPipelineState(RHICmdList, GraphicsPSOInit, 0);

				SetShaderParameters(RHICmdList, BeamVS, BeamVS.GetVertexShader(), *BeamPassParameters);
				SetShaderParameters(RHICmdList, BeamPS, BeamPS.GetPixelShader(), *BeamPassParameters);

				RHICmdList.SetScissorRect(true, ScissorRect.Min.X, ScissorRect.Min.Y, ScissorRect.Max.X, ScissorRect.Max.Y);
				RHICmdList.DrawPrimitive(0, 2, static_cast<uint32>(NumNodes));
				RHICmdList.SetScissorRect(false, 0, 0, 0, 0);
			});
	}
}

// ---------------------------------------------------------------------------
// Lifetime helper
// ---------------------------------------------------------------------------

void LiquidGlassRender::DeferredReleaseDrawer(TSharedPtr<ICustomSlateElement, ESPMode::ThreadSafe>&& Drawer)
{
	if (!Drawer.IsValid())
	{
		return;
	}

	ENQUEUE_RENDER_COMMAND(WallpaperGlassReleaseDrawer)(
		[DrawerToRelease = MoveTemp(Drawer)](FRHICommandListImmediate&) mutable
		{
			DrawerToRelease.Reset();
		});
}
