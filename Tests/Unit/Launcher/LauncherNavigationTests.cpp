#include <gtest/gtest.h>

#include "Core/LauncherNavigation.h"

TEST(LauncherNavigationTests, ExposesProjectsInstallsTemplatesAndSettings)
{
    const auto entries = NLS::GetLauncherNavigationEntries();

    ASSERT_EQ(entries.size(), 4u);
    EXPECT_EQ(entries[0].item, NLS::LauncherNavigationItem::Projects);
    EXPECT_EQ(entries[1].item, NLS::LauncherNavigationItem::Installs);
    EXPECT_EQ(entries[2].item, NLS::LauncherNavigationItem::Templates);
    EXPECT_EQ(entries[3].item, NLS::LauncherNavigationItem::Settings);
}
