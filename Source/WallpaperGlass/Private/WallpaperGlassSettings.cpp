#include "WallpaperGlassSettings.h"

FOnWallpaperGlassSettingsChanged& UWallpaperGlassSettings::OnSettingsChanged()
{
	static FOnWallpaperGlassSettingsChanged Delegate;
	return Delegate;
}

void UWallpaperGlassSettings::NotifySettingsChanged()
{
	OnSettingsChanged().Broadcast();
}

#if WITH_EDITOR
void UWallpaperGlassSettings::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	TintVeil = FMath::Clamp(TintVeil, 0.0f, 1.0f);
	ChromaticDispersion = FMath::Clamp(ChromaticDispersion, 0.0f, 2.0f);
	BorderBeamStrength = FMath::Clamp(BorderBeamStrength, 0.0f, 2.5f);
	BorderBeamCoreWidth = FMath::Clamp(BorderBeamCoreWidth, 0.5f, 6.0f);
	BorderBeamInnerGlow = FMath::Clamp(BorderBeamInnerGlow, 1.0f, 40.0f);
	BorderBeamOuterBloom = FMath::Clamp(BorderBeamOuterBloom, 2.0f, 64.0f);
	BorderBeamMagnetRadius = FMath::Clamp(BorderBeamMagnetRadius, 40.0f, 900.0f);
	BorderBeamFollowSpeed = FMath::Clamp(BorderBeamFollowSpeed, 2.0f, 60.0f);
	BorderBeamFlowSpeed = FMath::Clamp(BorderBeamFlowSpeed, 0.0f, 3.0f);
	BorderBeamAmbientStrength = FMath::Clamp(BorderBeamAmbientStrength, 0.0f, 1.0f);
	NotifySettingsChanged();
}
#endif
