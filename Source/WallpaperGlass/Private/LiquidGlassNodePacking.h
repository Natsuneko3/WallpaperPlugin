#pragma once

#include "CoreMinimal.h"
#include "Math/Float16.h"
#include "LiquidGlassDrawData.h"

/**
 * CPU side packing of the 64 byte FGlassNodeDrawData instance (blueprint section 2.3).
 *
 * PackedMeta layout (little endian bytes, R is the lowest byte):
 *   X: RGBA8_UNORM(HeaderR, HeaderG, HeaderB, HeaderHeightRatio)
 *   Y: RGBA8_UNORM(HoverAlpha, GlowAlpha, PressAlpha, BeamAlpha)
 *   Z: PackHalf2(CornerRadiusPx, ZoomFactor)          (low 16 bits = x, high 16 bits = y)
 *   W: RGBA8(TintVeil UNORM, GlassOpacity UNORM, LOD raw byte 0..4, Flags raw byte)
 */
namespace LiquidGlassPacking
{
	inline uint32 PackUnorm8(float Value)
	{
		return static_cast<uint32>(FMath::Clamp(FMath::RoundToInt(FMath::Clamp(Value, 0.0f, 1.0f) * 255.0f), 0, 255));
	}

	inline float UnpackUnorm8(uint32 Byte)
	{
		return static_cast<float>(Byte & 0xFFu) / 255.0f;
	}

	inline uint32 PackBytes(uint32 R, uint32 G, uint32 B, uint32 A)
	{
		return (R & 0xFFu) | ((G & 0xFFu) << 8) | ((B & 0xFFu) << 16) | ((A & 0xFFu) << 24);
	}

	inline uint32 PackUnorm4x8(float R, float G, float B, float A)
	{
		return PackBytes(PackUnorm8(R), PackUnorm8(G), PackUnorm8(B), PackUnorm8(A));
	}

	inline uint32 PackHalf2(float X, float Y)
	{
		const FFloat16 HalfX(X);
		const FFloat16 HalfY(Y);
		return static_cast<uint32>(HalfX.Encoded) | (static_cast<uint32>(HalfY.Encoded) << 16);
	}

	inline void UnpackHalf2(uint32 Packed, float& OutX, float& OutY)
	{
		FFloat16 HalfX;
		FFloat16 HalfY;
		HalfX.Encoded = static_cast<uint16>(Packed & 0xFFFFu);
		HalfY.Encoded = static_cast<uint16>(Packed >> 16);
		OutX = HalfX.GetFloat();
		OutY = HalfY.GetFloat();
	}

	/** Everything needed to emit one node instance. */
	struct FNodePackInput
	{
		FVector2f RectMinPx = FVector2f::ZeroVector;
		FVector2f RectSizePx = FVector2f::ZeroVector;
		FVector4f DeformInvMat = FVector4f(1.0f, 0.0f, 0.0f, 1.0f);
		FVector2f PullShiftPx = FVector2f::ZeroVector;
		FVector2f MouseLocalUV = FVector2f(0.5f, 0.5f);
		FLinearColor HeaderColor = FLinearColor::Black;
		float HeaderHeightRatio = 0.0f;
		float HoverAlpha = 0.0f;
		float GlowAlpha = 0.0f;
		float PressAlpha = 0.0f;
		float BeamAlpha = 0.0f;
		float CornerRadiusPx = 16.0f;
		float ZoomFactor = 1.0f;
		float TintVeil = 0.22f;
		float GlassOpacity = 1.0f;
		uint8 LOD = 3;
		uint32 Flags = LiquidGlassFlags::None;
	};

	inline FGlassNodeDrawData PackNode(const FNodePackInput& Input)
	{
		FGlassNodeDrawData Data;
		FMemory::Memzero(&Data, sizeof(Data));
		Data.RectMinSize = FVector4f(Input.RectMinPx.X, Input.RectMinPx.Y, Input.RectSizePx.X, Input.RectSizePx.Y);
		Data.DeformInvMat = Input.DeformInvMat;
		Data.InteractionParams = FVector4f(Input.PullShiftPx.X, Input.PullShiftPx.Y, Input.MouseLocalUV.X, Input.MouseLocalUV.Y);
		Data.PackedMeta.X = PackUnorm4x8(Input.HeaderColor.R, Input.HeaderColor.G, Input.HeaderColor.B, Input.HeaderHeightRatio);
		Data.PackedMeta.Y = PackUnorm4x8(Input.HoverAlpha, Input.GlowAlpha, Input.PressAlpha, Input.BeamAlpha);
		Data.PackedMeta.Z = PackHalf2(Input.CornerRadiusPx, Input.ZoomFactor);
		Data.PackedMeta.W = PackBytes(PackUnorm8(Input.TintVeil), PackUnorm8(Input.GlassOpacity),
			static_cast<uint32>(FMath::Clamp<int32>(Input.LOD, 0, 4)), Input.Flags & 0xFFu);
		return Data;
	}

	inline uint32 GetLODByte(const FGlassNodeDrawData& Data) { return (Data.PackedMeta.W >> 16) & 0xFFu; }
	inline uint32 GetFlagsByte(const FGlassNodeDrawData& Data) { return (Data.PackedMeta.W >> 24) & 0xFFu; }
}
