// Copyright NatsuNeko. All Rights Reserved.

#include "LiquidGlassShaders.h"

IMPLEMENT_GLOBAL_SHADER(FDualKawaseDownsamplePS, "/Plugin/WallpaperGlass/Private/LiquidGlassBlur.usf", "DualKawaseDownsamplePS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FDualKawaseUpsamplePS,   "/Plugin/WallpaperGlass/Private/LiquidGlassBlur.usf", "DualKawaseUpsamplePS",   SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FLiquidGlassNodeVS,      "/Plugin/WallpaperGlass/Private/LiquidGlassNode.usf", "LiquidGlassNodeVS",      SF_Vertex);
IMPLEMENT_GLOBAL_SHADER(FLiquidGlassNodePS,      "/Plugin/WallpaperGlass/Private/LiquidGlassNode.usf", "LiquidGlassNodePS",      SF_Pixel);
