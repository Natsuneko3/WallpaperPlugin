// Copyright NatsuNeko. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "LiquidGlassDrawData.h"
#include "RHIResources.h"
#include "Rendering/RenderingCommon.h" // UE 5.6 ICustomSlateElement & FDrawPassInputs

class FRDGBuilder;
class FRDGTexture;
class FRHITexture;
class FSlateElementBatcher;

/**
 * CaptureDrawer 与 BatchDrawer 共享的渲染线程帧状态。
 * 两者在同一 SWindow::PaintWindow -> SlateRHIRenderingPolicy::DrawElements 的同一个 FRDGBuilder 内依次执行！
 *
 * Only ever touched on the render thread (written by the capture, read by the batch).
 */
struct FPanelGlassRenderState
{
	// Render-thread transient RDG handles (valid only when ActiveGraphBuilder == &GraphBuilder)
	const FRDGBuilder* ActiveGraphBuilder = nullptr;
	FRDGTexture* SnapshotFullTex          = nullptr; // 1x 局部面板快照（或外部壁纸注册纹理）
	FRDGTexture* BlurredHalfTex           = nullptr; // Dual-Kawase 4-Pass 最终模糊输出 (1/2 分辨率)
	FIntRect CapturedRectPx               = FIntRect(0, 0, 0, 0);
	bool bSourceIsSRGBEncoded             = false;
	bool bValidThisFrame                  = false;

	// --- Additive render-thread bookkeeping (Task 2 internal; consumers never need to set these) ---

	/** GFrameCounterRenderThread at capture time; guards against a re-used FRDGBuilder stack address next frame. */
	uint64 CaptureFrameCounterRT          = 0;
	/** Sub-rect of SnapshotFullTex covering CapturedRectPx: (MinU, MinV, SizeU, SizeV). (0,0,1,1) for backbuffer snapshots. */
	FVector4f SnapshotUVRect              = FVector4f(0.0f, 0.0f, 1.0f, 1.0f);
	/** Bilinear-safe clamp bounds inside SnapshotFullTex: (MinU, MinV, MaxU, MaxV). */
	FVector4f SnapshotUVBounds            = FVector4f(0.0f, 0.0f, 1.0f, 1.0f);
	/** Bilinear-safe clamp bounds inside BlurredHalfTex: (MinU, MinV, MaxU, MaxV). */
	FVector4f BlurredUVBounds             = FVector4f(0.0f, 0.0f, 1.0f, 1.0f);
	/** LOD the pyramid was built for (MediumDetail = 2-pass pyramid). */
	uint8 PyramidLOD                      = 0;
};

/** Name aliases used by the task brief / module file list. They all refer to the same shared state. */
using FPanelGlassSharedRDGState = FPanelGlassRenderState;
using FPanelGlassSharedState = FPanelGlassRenderState;

/**
 * 面板级唯一快照与 Dual-Kawase 金字塔构建器。
 * 优先级注入点：WireLayerId 末尾（ConnectionPolicy::Draw 结束时）-> 零 NodeShadow 污染且包含所有连线！
 * 兜底注入点：若未启用光纤连线或自定义 Schema，则由本帧首个绘制的 SLiquidGlassNodeSurface 在 NodeLayerId 首位注入。
 *
 * Lifetime: create with MakeShared<FPanelGlassCaptureDrawer, ESPMode::ThreadSafe>() and hand the
 * TSharedPtr to FSlateDrawElement::MakeCustom(); Slate keeps it alive until the render thread drew it.
 */
class WALLPAPERGLASSSHADERS_API FPanelGlassCaptureDrawer : public ICustomSlateElement
{
public:
	explicit FPanelGlassCaptureDrawer(TSharedRef<FPanelGlassRenderState, ESPMode::ThreadSafe> InSharedState);

	/** Game Thread：由 Coordinator 在本帧提交参数（含回退模式下的壁纸 FTextureResource* / FRHITexture） */
	void StageFrameParams_GameThread(const FGlassGlobalRenderParams& InParams, FTextureRHIRef InFallbackWallpaperRHI);

	/** Game Thread：所有 Widget OnPaint 完毕后由 SlateElementBatcher 调用，零延迟推送参数到渲染线程 */
	virtual void PostCustomElementAdded(FSlateElementBatcher& ElementBatcher) const override;

	/** Render Thread：1 次 CopyTexture + 4 Pass Dual-Kawase 金字塔 */
	virtual void Draw_RenderThread(FRDGBuilder& GraphBuilder, const FDrawPassInputs& Inputs) override;

private:
	struct FRenderData
	{
		FGlassGlobalRenderParams Params;
		FTextureRHIRef FallbackTex;
	};

	TSharedRef<FPanelGlassRenderState, ESPMode::ThreadSafe> SharedState;
	TSharedRef<FRenderData, ESPMode::ThreadSafe> RenderData;
	mutable FGlassGlobalRenderParams StagedParamsGT;
	mutable FTextureRHIRef StagedFallbackTexGT;
};

/**
 * 面板级单次 Instanced 批绘制器：一次 DrawIndexed/DrawPrimitive(6, NumNodes) 绘制面板内全部玻璃节点。
 */
class WALLPAPERGLASSSHADERS_API FPanelGlassBatchDrawer : public ICustomSlateElement
{
public:
	explicit FPanelGlassBatchDrawer(TSharedRef<FPanelGlassRenderState, ESPMode::ThreadSafe> InSharedState);

	/** Game Thread：每帧开始清空；每个可见节点 OnPaint 时追加 64B POD */
	void ResetBatch_GameThread(const FGlassGlobalRenderParams& InParams);
	void AppendNode_GameThread(const FGlassNodeDrawData& NodeData);
	int32 GetStagedNodeCount_GameThread() const { return StagedNodesGT.Num(); }

	/** Game Thread：PaintWindow 完毕、ElementBatcher 批处理时把完整节点数组一次性 ENQUEUE 到渲染线程 */
	virtual void PostCustomElementAdded(FSlateElementBatcher& ElementBatcher) const override;

	/** Render Thread：上传 StructuredBuffer，绑定 Snapshot + BlurredHalf，单次 Instanced 绘制并应用 Panel Scissor */
	virtual void Draw_RenderThread(FRDGBuilder& GraphBuilder, const FDrawPassInputs& Inputs) override;

private:
	struct FRenderData
	{
		FGlassGlobalRenderParams Params;
		TArray<FGlassNodeDrawData> Nodes;
	};

	TSharedRef<FPanelGlassRenderState, ESPMode::ThreadSafe> SharedState;
	TSharedRef<FRenderData, ESPMode::ThreadSafe> RenderData;
	mutable FGlassGlobalRenderParams StagedParamsGT;
	mutable TArray<FGlassNodeDrawData> StagedNodesGT;
};

namespace LiquidGlassRender
{
	/**
	 * Slate stores custom drawers as TWeakPtr and the render batch keeps only a raw pointer, so a drawer
	 * must outlive any frame already queued for rendering. Call this (game thread, outside OnPaint) instead
	 * of dropping the last reference directly: the final release happens on the render thread after all
	 * previously enqueued Slate draws.
	 */
	WALLPAPERGLASSSHADERS_API void DeferredReleaseDrawer(TSharedPtr<ICustomSlateElement, ESPMode::ThreadSafe>&& Drawer);
}
