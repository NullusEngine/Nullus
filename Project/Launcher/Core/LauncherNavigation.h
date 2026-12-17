#pragma once

#include <array>

namespace NLS
{
enum class LauncherNavigationItem
{
    Projects,
    Installs,
    Templates,
    Settings
};

struct LauncherNavigationEntry
{
    LauncherNavigationItem item;
};

inline constexpr std::array<LauncherNavigationEntry, 4> GetLauncherNavigationEntries()
{
    return {{
        {LauncherNavigationItem::Projects},
        {LauncherNavigationItem::Installs},
        {LauncherNavigationItem::Templates},
        {LauncherNavigationItem::Settings},
    }};
}
} // namespace NLS
