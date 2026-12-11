// Copyright NatsuNeko. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Math/Vector4.h"
#include "Math/IntVector.h"

#include <cstddef>
#include <type_traits>

namespace LiquidGlassFlags
{
	inline constexpr uint32 None               = 0u;
	inline constexpr uint32 Selected           = 1u << 0; // 选中态高亮描边
	inline constexpr uint32 CompactPill        = 1u << 1; // 胶囊/变量 Get 节点（无独立标题栏）
	inline constexpr uint32 HasPreviewViewport = 1u << 2; // 含 3D 预览窗（绝对禁止 SetRenderTransform）
	inline constexpr uint32 TintedHeader       = 1u << 3; // 启用语义玻璃标题栏染色
	inline constexpr uint32 HoverActive        = 1u << 4; // 鼠标悬停态
}

/**
 * Mirrors EGraphRenderingLOD::Type (GraphEditor/Public/SNodePanel.h) so this render-only module
 * does not need to depend on GraphEditor. Values must stay numerically identical.
 */
namespace LiquidGlassLODLevel
{
	inline constexpr uint8 LowestDetail  = 0;
	inline constexpr uint8 LowDetail     = 1;
	inline constexpr uint8 MediumDetail  = 2;
	inline constexpr uint8 DefaultDetail = 3;
	inline constexpr uint8 FullyZoomedIn = 4;
}

/**
 * Mirrors EBorderBeamPalette (WallpaperGlass/Private/WallpaperGlassSettings.h) so this render-only module
 * stays free of UObject / UHT dependencies. Values must stay numerically identical.
 */
namespace LiquidGlassBeamPalette
{
	inline constexpr uint8 Colorful   = 0;
	inline constexpr uint8 Ocean      = 1;
	inline constexpr uint8 Sunset     = 2;
	inline constexpr uint8 Aurora     = 3;
	inline constexpr uint8 Monochrome = 4;
}

/**
 * 64-Byte GPU Instance POD (16B aligned, 4x float4/uint4 = 1 GPU cache line).
 * 坐标系：窗口像素空间（与 Slate OnPaint AllottedGeometry 及 Inputs.ElementsMatrix 一致）。
 */
struct alignas(16) FGlassNodeDrawData
{
	// [0..15]  Window-space uninflated node rect: (MinX, MinY, Width, Height) in pixels
	FVector4f RectMinSize;

	// [16..31] 2x2 inverse local SDF deformation matrix: (M00, M01, M10, M11).
	//          Encodes pull-axis stretch, area-preserving squash, and press scale.
	//          Identity (1, 0, 0, 1) when resting. Keeps FPreviewViewport pixel-locked!
	FVector4f DeformInvMat;

	// [32..47] (PullShiftX_Px, PullShiftY_Px, MouseLocalU, MouseLocalV)
	//          PullShift: visual shell displacement in window pixels.
	//          MouseLocalUV: normalized click-point UV inside node rect (for uGlow).
	FVector4f InteractionParams;

	// [48..63] Packed metadata (4x uint32 = 16B):
	//   X: RGBA8_UNORM(HeaderR, HeaderG, HeaderB, HeaderHeightRatio_0_1)
	//   Y: RGBA8_UNORM(HoverAlpha, GlowAlpha, PressAlpha, BeamAlpha)
	//   Z: PackHalf2(CornerRadiusPx, ZoomFactor)
	//   W: RGBA8_UNORM(TintVeil_0_1, GlassOpacity_0_1, LOD_Byte_0_4, Flags_Byte)
	FUintVector4 PackedMeta;
};

static_assert(sizeof(FGlassNodeDrawData) == 64, "FGlassNodeDrawData must be exactly 64 bytes.");
static_assert(alignof(FGlassNodeDrawData) == 16, "FGlassNodeDrawData must be 16-byte aligned.");
// NOTE: UE 5.6 Core no longer ships TIsTriviallyCopyable; the std trait is the sanctioned replacement.
static_assert(std::is_trivially_copyable_v<FGlassNodeDrawData>, "FGlassNodeDrawData must be trivially copyable POD.");
static_assert(std::is_standard_layout_v<FGlassNodeDrawData>, "FGlassNodeDrawData must be standard layout.");
static_assert(offsetof(FGlassNodeDrawData, RectMinSize) == 0, "FGlassNodeDrawData::RectMinSize must be at byte 0.");
static_assert(offsetof(FGlassNodeDrawData, DeformInvMat) == 16, "FGlassNodeDrawData::DeformInvMat must be at byte 16.");
static_assert(offsetof(FGlassNodeDrawData, InteractionParams) == 32, "FGlassNodeDrawData::InteractionParams must be at byte 32.");
static_assert(offsetof(FGlassNodeDrawData, PackedMeta) == 48, "FGlassNodeDrawData::PackedMeta must be at byte 48.");

/** Per-panel global uniform snapshot passed to Capture/Batch drawers each frame. */
struct FGlassGlobalRenderParams
{
	FIntRect PanelClipRectPx      = FIntRect(0, 0, 0, 0); // SGraphPanel 窗口像素裁剪区
	FVector4f WallpaperUVRect     = FVector4f(0, 0, 1, 1); // 回退模式：Panel 在壁纸纹理上的 UV (MinU, MinV, SizeU, SizeV)
	FLinearColor AbsorptionColor  = FLinearColor(0.92f, 0.95f, 1.0f, 1.0f);
	FLinearColor InnerGlowColor   = FLinearColor(0.25f, 0.62f, 1.0f, 1.0f);
	float RefractionPx            = 15.0f;  // 边缘折射基准位移（像素，随 Zoom 缩放）
	float EdgeWidthPx             = 8.8f;   // 光学边缘弯曲带宽度（像素）
	float ChromaticDispersion     = 0.45f;  // Apple Liquid Glass 边缘折射 3-Tap RGB 色散强度 (0 = 关闭/单次采样)
	float DispersionMaxPx         = 7.0f;   // 单侧色散最大安全像素偏移上限（随 Zoom 缩放）
	float BlurStrength            = 1.0f;   // 模糊金字塔混合强度 (0..1)
	float DualKawaseOffset        = 1.75f;  // Dual-Kawase 采样半径乘子（由 BlurRadius 映射）
	float BevelHighlightStrength  = 1.0f;   // 1px 非对称双光源倒角强度
	float ShadowSpreadPx          = 18.0f;  // 柔和外阴影扩展半径（同时决定 VS Quad 膨胀量）
	float ShadowOpacity           = 0.34f;  // 外阴影不透明度
	float SquircleExponent        = 4.2f;   // 超椭圆指数 p ≈ 4.2
	float GlowRadiusNorm          = 0.42f;  // uGlow 落点内发光归一化半径
	float GlowStrength            = 0.55f;  // uGlow 落点内发光强度
	FVector2f BorderBeamMouseWindowPx = FVector2f::ZeroVector; // 阻尼平滑后的鼠标窗口像素坐标 (fp32)
	float BorderBeamOrbitPhaseRad = 0.0f;   // Hover/Selected 彩虹光束自转极角 (rad)
	float BorderBeamHuePhase      = 0.0f;   // Hover/Selected 彩虹光谱色相流动相位 (0..1)
	float BorderBeamIntensity     = 1.0f;   // Built-in Border Beam 三层边缘光束总强度
	float BorderBeamBloomSpreadPx = 14.0f;  // 外扩 Outer Bloom 扩散半径（Slate 单位，随 Zoom 缩放）
	uint8 BorderBeamPalette       = LiquidGlassBeamPalette::Colorful; // Border Beam 色板预设
	bool bBorderBeamMouseValid    = false;  // 面板是否存在有效鼠标坐标
	uint8 PanelLOD                = 3;      // EGraphRenderingLOD::Type (0..4)
	bool bEnableBackbufferRefract = true;   // true = RDG 窗口背缓冲真折射；false = 预模糊壁纸回退
	bool bDiagnosticUndistorted   = false;  // 诊断模式：直通无折射校验对齐
};

/**
 * PackedMeta byte order expected by Shaders/Private/LiquidGlassCommon.ush (little endian, channel 0 = lowest byte):
 *   X: header R,G,B as LINEAR unorm8 (FLinearColor channels, no sRGB encode) + HeaderHeightRatio unorm8
 *   Y: HoverAlpha, GlowAlpha, PressAlpha, BeamAlpha as unorm8
 *   Z: low 16 bits = half(CornerRadiusPx), high 16 bits = half(ZoomFactor)
 *   W: TintVeil unorm8, GlassOpacity unorm8, LOD raw byte (0..4), Flags raw byte
 * CPU packing helpers live with the producer (WallpaperGlass: LiquidGlassNodePacking.h).
 */
