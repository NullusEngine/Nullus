#pragma once

#include <UI/Panels/Panel.h>
#include <UI/Panels/DockTypes.h>

#include <optional>
#include <string>

namespace NLS::UI
{
class DockArea;
class SplitView;
} // namespace NLS::UI

namespace NLS::Editor
{
/** @brief Placement requested for a newly opened editor panel. */
struct PanelDockPreference
{
    UI::EPanelDock dock = UI::EPanelDock::Center;
    std::string tabWith;
};

/**
 * @brief Reads the user's override for a panel without changing its current layout.
 * @param panel Panel identified by its stable layout identity.
 * @return The override, or no value when the panel's own defaults apply.
 */
[[nodiscard]] std::optional<PanelDockPreference> GetPanelDockPreference(const UI::Panel& panel);

/**
 * @brief Appends the default docking choices for the tab that opened the menu.
 * @param panel Panel whose future placement is being edited.
 * @param registry Registered panels available as tab targets.
 * @param menu Destination tab menu.
 */
void AppendPanelDockMenu(const UI::Panel& panel, const UI::PanelRegistry& registry, UI::GenericMenu& menu);

/**
 * @brief Resolves a panel side to the corresponding root split edge.
 * @param dock Requested panel position.
 * @return Split edge, or None for a non-edge position.
 */
[[nodiscard]] UI::DockDropZone DefaultDockZone(UI::EPanelDock dock);

/**
 * @brief Finds a workspace group already serving a requested dock.
 * @param workspace Main workspace tree.
 * @param dock Requested panel position.
 * @return Matching group, or null when a group must be created.
 */
[[nodiscard]] UI::DockArea* FindDefaultDockArea(const UI::SplitView& workspace, UI::EPanelDock dock);

/**
 * @brief Centers an unsized floating panel within the editor surface.
 * @param spec Panel sizing preferences and limits in logical points.
 * @param surface Available editor surface in logical points.
 * @return Initial rectangle for a floating panel without a saved position.
 */
[[nodiscard]] Maths::Rect DefaultFloatingRect(const UI::PanelSpec& spec, Maths::Vector2 surface);
} // namespace NLS::Editor
