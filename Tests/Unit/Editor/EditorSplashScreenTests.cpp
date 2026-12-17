#include <gtest/gtest.h>

#include "Core/EditorSplashScreen.h"

TEST(EditorSplashScreenTests, DisabledSplashIsNoOpAndRegistersInstance)
{
    EXPECT_EQ(NLS::Editor::EditorSplashScreen::Instance(), nullptr);

    {
        NLS::Editor::EditorSplashScreen splash(false);
        EXPECT_EQ(NLS::Editor::EditorSplashScreen::Instance(), &splash);
        EXPECT_FALSE(splash.IsEnabled());
        EXPECT_FALSE(splash.IsAvailable());
        EXPECT_FALSE(splash.IsVisible());
        // A disabled splash must not suppress the native progress dialog:
        // startup progress falls back to it only in this state (and Failed).
        EXPECT_EQ(splash.GetState(), NLS::Editor::EditorSplashScreen::State::Disabled);
        EXPECT_FALSE(splash.SuppressesNativeProgressDialog());

        splash.Show();
        splash.Update("Loading", 0.5f);
        splash.Hide();
        splash.Hide();

        EXPECT_FALSE(splash.IsVisible());
        EXPECT_EQ(splash.GetState(), NLS::Editor::EditorSplashScreen::State::Disabled);
        EXPECT_FALSE(splash.SuppressesNativeProgressDialog());
    }

    EXPECT_EQ(NLS::Editor::EditorSplashScreen::Instance(), nullptr);
}
