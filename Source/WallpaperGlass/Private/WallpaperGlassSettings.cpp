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
	NotifySettingsChanged();
}
#endif
