#include <gtest/gtest.h>

#include "Core/LauncherSettings.h"
#include "UI/Panels/UiViewScale.h"

#include <filesystem>
#include <fstream>
#include <system_error>

namespace
{
    std::filesystem::path MakeUniqueTestRoot()
    {
        static int counter = 0;
        auto root = std::filesystem::temp_directory_path() /
            ("nullus_launcher_dpi_tests_" + std::to_string(++counter));
        std::error_code error;
        std::filesystem::remove_all(root, error);
        std::filesystem::create_directories(root);
        return root;
    }
}

TEST(UiViewScaleTests, APhysicalClientAtOneHundredFiftyPercentLaysOutInPoints)
{
    // Win32 per-monitor DPI reports client == framebuffer, so the backing ratio is 1 and only the
    // monitor scale converts. A 1560x960 client must lay out as 1040x640 points.
    const auto scale = NLS::UI::UiViewScale::Resolve(1.5f, 1560.0f, 1560.0f);
    EXPECT_FLOAT_EQ(scale.clientPerPoint, 1.5f);
    EXPECT_FLOAT_EQ(scale.pixelsPerPoint, 1.5f);
    const auto points = scale.ToPoints({1560.0f, 960.0f});
    EXPECT_FLOAT_EQ(points.x, 1040.0f);
    EXPECT_FLOAT_EQ(points.y, 640.0f);
}

TEST(UiViewScaleTests, ALogicalClientKeepsPointsAndOnlyScalesTheFramebuffer)
{
    // macOS reports client in points and a backing image at 2x; the client must not be divided twice.
    const auto scale = NLS::UI::UiViewScale::Resolve(2.0f, 1280.0f, 2560.0f);
    EXPECT_FLOAT_EQ(scale.clientPerPoint, 1.0f);
    EXPECT_FLOAT_EQ(scale.pixelsPerPoint, 2.0f);
    const auto points = scale.ToPoints({1280.0f, 720.0f});
    EXPECT_FLOAT_EQ(points.x, 1280.0f);
}

TEST(UiViewScaleTests, AMissingScaleFallsBackToTheBackingRatio)
{
    const auto scale = NLS::UI::UiViewScale::Resolve(0.0f, 0.0f, 0.0f);
    EXPECT_FLOAT_EQ(scale.clientPerPoint, 1.0f);
    EXPECT_FLOAT_EQ(scale.pixelsPerPoint, 1.0f);
}

TEST(LauncherWindowGeometryTests, SavedGeometryIsMarkedAsPoints)
{
    const auto root = MakeUniqueTestRoot();
    {
        NLS::LauncherSettings settings(root / "launcher.ini");
        EXPECT_FALSE(settings.GetHubPreferences().windowGeometryInPoints);
        settings.SetWindowGeometry(1280, 800, false);
        ASSERT_TRUE(settings.Save());
    }

    NLS::LauncherSettings reloaded(root / "launcher.ini");
    ASSERT_TRUE(reloaded.Load());
    EXPECT_TRUE(reloaded.GetHubPreferences().windowGeometryInPoints);
    EXPECT_EQ(reloaded.GetHubPreferences().windowWidth, 1280);
    EXPECT_EQ(reloaded.GetHubPreferences().windowHeight, 800);

    std::error_code error;
    std::filesystem::remove_all(root, error);
}

TEST(LauncherWindowGeometryTests, ALegacyFileWithoutUnitsIsNotTreatedAsPoints)
{
    // Files written before geometry was stored in points hold client pixels; the loader must not
    // pretend otherwise, or the window would be resized by the scale factor on first launch.
    const auto root = MakeUniqueTestRoot();
    {
        std::ofstream output(root / "launcher.ini", std::ios::binary | std::ios::trunc);
        output << "window_width=1451\n"
                  "window_height=895\n"
                  "window_maximized=false\n";
    }

    NLS::LauncherSettings legacy(root / "launcher.ini");
    ASSERT_TRUE(legacy.Load());
    EXPECT_FALSE(legacy.GetHubPreferences().windowGeometryInPoints);
    EXPECT_EQ(legacy.GetHubPreferences().windowWidth, 1451);
    EXPECT_EQ(legacy.GetHubPreferences().windowHeight, 895);

    std::error_code error;
    std::filesystem::remove_all(root, error);
}
