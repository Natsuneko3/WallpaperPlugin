// Copyright NatsuNeko. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "ShaderPermutation.h"
#include "RenderGraphResources.h"
#include "DataDrivenShaderPlatformInfo.h"

namespace LiquidGlassShaders
{
	/** Liquid Glass shaders are editor-only desktop shaders (SM5+, PC). */
	inline bool ShouldCompileForPlatform(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5) && IsPCPlatform(Parameters.Platform);
	}
}

// ---------------------------------------------------------------------------
// Dual-Kawase blur pyramid (LiquidGlassBlur.usf)
// ---------------------------------------------------------------------------

BEGIN_SHADER_PARAMETER_STRUCT(FLiquidGlassBlurParameters, )
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, InputTexture)
	SHADER_PARAMETER_SAMPLER(SamplerState, InputSampler)
	SHADER_PARAMETER(FVector4f, InputTexelSizeAndOffset)
	SHADER_PARAMETER(FVector4f, InputUVBounds)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

/** 5-tap Dual-Kawase downsample (center x4 + 4 diagonals) / 8. */
class FDualKawaseDownsamplePS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FDualKawaseDownsamplePS);
	using FParameters = FLiquidGlassBlurParameters;
	SHADER_USE_PARAMETER_STRUCT(FDualKawaseDownsamplePS, FGlobalShader);

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return LiquidGlassShaders::ShouldCompileForPlatform(Parameters);
	}
};

/** 8-tap Dual-Kawase upsample (4 axial x1 + 4 diagonals x2) / 12. */
class FDualKawaseUpsamplePS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FDualKawaseUpsamplePS);
	using FParameters = FLiquidGlassBlurParameters;
	SHADER_USE_PARAMETER_STRUCT(FDualKawaseUpsamplePS, FGlobalShader);

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return LiquidGlassShaders::ShouldCompileForPlatform(Parameters);
	}
};

// ---------------------------------------------------------------------------
// Instanced glass nodes (LiquidGlassNode.usf) - VS and PS share one parameter struct.
// ---------------------------------------------------------------------------

BEGIN_SHADER_PARAMETER_STRUCT(FLiquidGlassNodeParameters, )
	SHADER_PARAMETER(FMatrix44f, ElementsViewProjection)
	SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint4>, NodeBuffer)
	SHADER_PARAMETER(FVector4f, CapturedRect)
	SHADER_PARAMETER(FVector4f, SnapshotUVRect)
	SHADER_PARAMETER(FVector4f, SnapshotUVBounds)
	SHADER_PARAMETER(FVector4f, BlurredUVBounds)
	SHADER_PARAMETER(FVector4f, AbsorptionColor)
	SHADER_PARAMETER(FVector4f, InnerGlowColor)
	SHADER_PARAMETER(FVector4f, OpticsParams0)
	SHADER_PARAMETER(FVector4f, OpticsParams1)
	SHADER_PARAMETER(FVector4f, OpticsParams2)
	SHADER_PARAMETER(FVector4f, ColorParams)
	SHADER_PARAMETER(FVector4f, BeamMouseParams)
	SHADER_PARAMETER(FVector4f, BeamStyleParams)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SnapshotTexture)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D, BlurredTexture)
	SHADER_PARAMETER_SAMPLER(SamplerState, BilinearClampSampler)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

/** Vertex-buffer-less instanced quad: DrawPrimitive(0, 2, NumNodes), 6 vertices per node. */
class FLiquidGlassNodeVS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FLiquidGlassNodeVS);
	using FParameters = FLiquidGlassNodeParameters;
	SHADER_USE_PARAMETER_STRUCT(FLiquidGlassNodeVS, FGlobalShader);

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return LiquidGlassShaders::ShouldCompileForPlatform(Parameters);
	}
};

/** 5~6 tap Liquid Glass pixel shader. Simplified permutation = MediumDetail (1~2 taps). */
class FLiquidGlassNodePS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FLiquidGlassNodePS);
	using FParameters = FLiquidGlassNodeParameters;
	SHADER_USE_PARAMETER_STRUCT(FLiquidGlassNodePS, FGlobalShader);

	class FSimplifiedDim : SHADER_PERMUTATION_BOOL("LIQUID_GLASS_SIMPLIFIED");
	using FPermutationDomain = TShaderPermutationDomain<FSimplifiedDim>;

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return LiquidGlassShaders::ShouldCompileForPlatform(Parameters);
	}
};
