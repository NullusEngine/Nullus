#pragma once

#include "Settings/EditorPrefs.h"

#include <cstdint>

namespace NLS::Editor
{
// Hierarchy window preferences. Backed by the per-user EditorPrefs store so values follow
// the user across projects and never enter project content.
enum class HierarchyIconMode : uint8_t
{
    ComponentsAndGizmos = 0,
    ComponentsOnly = 1,
    GameObjectOnly = 2
};

struct HierarchyPreferences
{
    [[nodiscard]] static bool RenameNewObjects()
    {
        return EditorPrefs::Instance().GetBool("HierarchyWindow.RenameNewObjects", true);
    }
    [[nodiscard]] static bool AlternatingRowBackground()
    {
        return EditorPrefs::Instance().GetBool("HierarchyWindow.AlternatingRowBackground", true);
    }
    [[nodiscard]] static bool UseQueryBuilder()
    {
        return EditorPrefs::Instance().GetBool("HierarchyWindow.UseQueryBuilder", true);
    }
    [[nodiscard]] static bool UseLegacyHierarchy()
    {
        return EditorPrefs::Instance().GetBool("HierarchyWindow.UseLegacyHierarchy", false);
    }
    [[nodiscard]] static HierarchyIconMode GameObjectIconMode()
    {
        const auto value = EditorPrefs::Instance().GetInt("HierarchyWindow.GameObjectIconMode", 0);
        if (value < 0 || value > 2)
            return HierarchyIconMode::ComponentsAndGizmos;
        return static_cast<HierarchyIconMode>(value);
    }
    [[nodiscard]] static double UpdateTimeBudget()
    {
        return EditorPrefs::Instance().GetFloat("HierarchyWindow.UpdateTimeBudget", 0.5);
    }
};
} // namespace NLS::Editor
