#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "GlassUV.h"
#include "Layout/Geometry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGlassUVTest, "Wallpaper.Glass.UVMapping",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FGlassUVTest::RunTest(const FString&)
{
	for (float DPI : {1.0f, 1.5f, 2.0f})
	{
		for (float Zoom : {0.25f, 1.0f, 2.0f})
		{
			const FVector2D WindowOffset(-800, 240);
			const FVector2D NodeOffset(300, 150);
			const FGeometry Background = FGeometry::MakeRoot(FVector2D(1200, 800), FSlateLayoutTransform(DPI, WindowOffset));
			const FGeometry Node = FGeometry::MakeRoot(FVector2D(200, 100), FSlateLayoutTransform(DPI * Zoom, WindowOffset + NodeOffset * DPI));
			FGlassUV UV;
			TestTrue(TEXT("Valid geometry"), FGlassUV::Calculate(Node, Background, UV));
			TestTrue(TEXT("Top left is independent of DPI and node zoom"), UV.Map(FVector2D::ZeroVector).Equals(FVector2D(0.25, 0.1875), 1.e-6));
			const FVector2D Expected = (NodeOffset + FVector2D(200, 100) * Zoom) / FVector2D(1200, 800);
			TestTrue(TEXT("Bottom right includes graph zoom"), UV.Map(FVector2D(1, 1)).Equals(Expected, 1.e-6));
		}
	}
	FGlassUV UV;
	TestFalse(TEXT("Zero sized background is rejected"), FGlassUV::Calculate(
		FGeometry::MakeRoot(FVector2D(100, 100), FSlateLayoutTransform()),
		FGeometry::MakeRoot(FVector2D::ZeroVector, FSlateLayoutTransform()), UV));
	return true;
}
#endif
