// Copyright NatsuNeko. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Math/Vector2D.h"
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
 * Border Beam palette presets (mirrors EGlassBeamPalette in WallpaperGlassSettings.h so this
 * render-only module does not depend on UObject/settings types).
 */
namespace LiquidGlassBeamPalette
{
	inline constexpr uint8 Colorful = 0;
	inline constexpr uint8 Ocean    = 1;
	inline constexpr uint8 Sunset   = 2;
	inline constexpr uint8 Semantic = 3;
	inline constexpr uint8 Custom   = 4;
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
	//   Y: RGBA8_UNORM(HoverAlpha, GlowAlpha, PressAlpha, Reserved0)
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
	uint8 PanelLOD                = 3;      // EGraphRenderingLOD::Type (0..4)
	bool bEnableBackbufferRefract = true;   // true = RDG 窗口背缓冲真折射；false = 预模糊壁纸回退
	bool bDiagnosticUndistorted   = false;  // 诊断模式：直通无折射校验对齐

	// --- Border Beam (per-panel mouse-following border illumination pass) ---
	FVector2f MouseWindowPx          = FVector2f(-100000.0f, -100000.0f); // 原始鼠标窗口像素坐标
	FVector2f SmoothedMouseWindowPx  = FVector2f(-100000.0f, -100000.0f); // 指数平滑后的鼠标窗口像素坐标
	FVector2f MouseVelocityPx        = FVector2f::ZeroVector;             // 鼠标移动速度（窗口像素/秒）
	FLinearColor BeamColorA          = FLinearColor(0.08f, 0.78f, 1.0f, 1.0f); // Custom 配色主色（Linear）
	FLinearColor BeamColorB          = FLinearColor(0.85f, 0.18f, 0.96f, 1.0f); // Custom 配色辅色（Linear）
	float BeamTimeSeconds            = 0.0f;   // 单调循环动画时间（秒）
	float BeamPointerPresence        = 0.0f;   // 面板内鼠标存在感平滑权重 (0..1)
	float BeamStrength               = 1.05f;  // 光束总强度 (0..2.5)
	float BeamCoreWidthPx            = 1.6f;   // 核心亮线宽度（Slate px；Shader 内设 1px 物理下限）
	float BeamInnerGlowPx            = 10.0f;  // 内辉光衰减半径（Slate px）
	float BeamOuterBloomPx           = 24.0f;  // 外扩散 Bloom 半径（Slate px；同步驱动 VS Quad 膨胀）
	float BeamMagnetRadiusPx         = 320.0f; // 鼠标磁吸响应半径（窗口像素）
	float BeamFlowSpeed              = 0.40f;  // 流光动画速度
	float BeamAmbientStrength        = 0.28f;  // 非仅近场模式下的环境常驻流光强度 (0..1)
	uint8 BeamPalette                = LiquidGlassBeamPalette::Colorful;
	bool bEnableBorderBeam           = false;  // 渲染参数默认关闭，由 UWallpaperGlassSettings（默认开启）填充
	bool bBeamProximityOnly          = true;   // true = 仅鼠标近场激活并启用 VS 距离剔除；false = 叠加全图柔和环境流光
};

/**
 * PackedMeta byte order expected by Shaders/Private/LiquidGlassCommon.ush (little endian, channel 0 = lowest byte):
 *   X: header R,G,B as LINEAR unorm8 (FLinearColor channels, no sRGB encode) + HeaderHeightRatio unorm8
 *   Y: HoverAlpha, GlowAlpha, PressAlpha, Reserved(0) as unorm8
 *   Z: low 16 bits = half(CornerRadiusPx), high 16 bits = half(ZoomFactor)
 *   W: TintVeil unorm8, GlassOpacity unorm8, LOD raw byte (0..4), Flags raw byte
 * CPU packing helpers live with the producer (WallpaperGlass: LiquidGlassNodePacking.h).
 */
