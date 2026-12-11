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
	BorderBeamProximityRadiusPx = FMath::Clamp(BorderBeamProximityRadiusPx, 0.0f, 160.0f);
	BorderBeamIntensity = FMath::Clamp(BorderBeamIntensity, 0.0f, 2.0f);
	BorderBeamRotationPeriod = FMath::Clamp(BorderBeamRotationPeriod, 0.6f, 12.0f);
	BorderBeamBloomSpreadPx = FMath::Clamp(BorderBeamBloomSpreadPx, 0.0f, 28.0f);
	NotifySettingsChanged();
}
#endif
