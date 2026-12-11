#pragma once

#include "CoreMinimal.h"
#include "SNodePanel.h" // EGraphRenderingLOD

/**
 * Five level EGraphRenderingLOD policy of Liquid Glass (blueprint section 3.3).
 *
 *  FullyZoomedIn / DefaultDetail : full RDG snapshot + 4 pass Dual-Kawase, full 5~6 tap shader, 3 layer fiber + pulse, full springs
 *  MediumDetail                  : snapshot + 2 pass pyramid, simplified shader (no dispersion), 2 layer fiber, press scale only
 *  LowDetail / LowestDetail      : 0 RDG passes, smooth fallback to FSlateRoundedBoxBrush, 1 native thin wire, no springs
 */
namespace LiquidGlassLOD
{
	enum class ERenderPath : uint8
	{
		/** Glass disabled: the engine paints its own node body. */
		NativeBody,
		/** LowDetail and below: vector rounded box, no RDG work at all. */
		FlatRoundedBox,
		/** MediumDetail: simplified single/double tap glass. */
		GlassSimplified,
		/** DefaultDetail and above: full glass. */
		GlassFull
	};

	inline ERenderPath ResolveRenderPath(int32 LOD, bool bGlassEnabled)
	{
		if (!bGlassEnabled)
		{
			return ERenderPath::NativeBody;
		}
		if (LOD <= static_cast<int32>(EGraphRenderingLOD::LowDetail))
		{
			return ERenderPath::FlatRoundedBox;
		}
		if (LOD == static_cast<int32>(EGraphRenderingLOD::MediumDetail))
		{
			return ERenderPath::GlassSimplified;
		}
		return ERenderPath::GlassFull;
	}

	/** True when the RDG snapshot and Dual-Kawase pyramid are required. */
	inline bool NeedsSnapshot(int32 LOD) { return LOD >= static_cast<int32>(EGraphRenderingLOD::MediumDetail); }

	/** Number of Dual-Kawase passes (0 = skipped). */
	inline int32 GetBlurPassCount(int32 LOD)
	{
		if (LOD >= static_cast<int32>(EGraphRenderingLOD::DefaultDetail)) return 4;
		if (LOD == static_cast<int32>(EGraphRenderingLOD::MediumDetail)) return 2;
		return 0;
	}

	/** Pull gel physics: full detail only. */
	inline bool AllowsPullPhysics(int32 LOD) { return LOD >= static_cast<int32>(EGraphRenderingLOD::DefaultDetail); }

	/** Press scale and hover glow: Medium and above. */
	inline bool AllowsPressPhysics(int32 LOD) { return LOD >= static_cast<int32>(EGraphRenderingLOD::MediumDetail); }

	/** Number of fiber layers per wire: 3 / 2 / 1. */
	inline int32 GetWireLayerCount(int32 LOD)
	{
		if (LOD >= static_cast<int32>(EGraphRenderingLOD::DefaultDetail)) return 3;
		if (LOD == static_cast<int32>(EGraphRenderingLOD::MediumDetail)) return 2;
		return 1;
	}

	/** Flowing light pulse on active wires. */
	inline bool AllowsWirePulse(int32 LOD) { return LOD >= static_cast<int32>(EGraphRenderingLOD::DefaultDetail); }

	/** Built-in Border Beam edge highlight (Layer 1 + Layer 2): Medium and above; skipped at LowDetail/LowestDetail. */
	inline bool AllowsBorderBeam(int32 LOD) { return LOD >= static_cast<int32>(EGraphRenderingLOD::MediumDetail); }

	/** Built-in Border Beam exterior outer bloom (Layer 3 + quad pad expansion): Default and above. */
	inline bool AllowsBorderBeamOuterBloom(int32 LOD) { return LOD >= static_cast<int32>(EGraphRenderingLOD::DefaultDetail); }
}
