#include "UI/PanelDocking.h"

#include "Settings/EditorPrefs.h"

#include <UI/Controls/GenericMenu.h>
#include <UI/Panels/DockArea.h>
#include <UI/Panels/PanelView.h>
#include <UI/Panels/SplitView.h>

#include <algorithm>
#include <array>
#include <string_view>

namespace NLS::Editor
{
namespace
{
struct DockOption
{
    UI::EPanelDock dock;
    const char* label;
    UI::DockDropZone edge = UI::DockDropZone::None;
};

constexpr std::array options{
    DockOption{UI::EPanelDock::Center, "Center"},
    DockOption{UI::EPanelDock::Left, "Left", UI::DockDropZone::Left},
    DockOption{UI::EPanelDock::Right, "Right", UI::DockDropZone::Right},
    DockOption{UI::EPanelDock::Top, "Top", UI::DockDropZone::Top},
    DockOption{UI::EPanelDock::Bottom, "Bottom", UI::DockDropZone::Bottom},
    DockOption{UI::EPanelDock::Floating, "Floating"}};
constexpr std::string_view tabPrefix = "tab/";

bool CanConfigure(const UI::Panel& panel)
{
    const auto& spec = panel.GetSpec();
    return spec.persistLayout && spec.showTitleStrip && spec.fixedHeight <= 0.0f && !panel.GetIdentity().empty();
}

std::string PreferenceKey(const UI::Panel& panel)
{
    return "Dock.Default." + panel.GetIdentity();
}
} // namespace

UI::DockDropZone DefaultDockZone(UI::EPanelDock dock)
{
    const auto it = std::find_if(options.begin(), options.end(), [dock](const auto& item)
                                 { return item.dock == dock; });
    return it != options.end() ? it->edge : UI::DockDropZone::None;
}

UI::DockArea* FindDefaultDockArea(const UI::SplitView& workspace, UI::EPanelDock dock)
{
    std::vector<UI::DockArea*> areas;
    workspace.CollectAreas(areas);
    UI::DockArea* fallback = nullptr;
    float largest = 0.0f;
    for (auto* area : areas)
    {
        for (std::size_t i = 0; i < area->GetPaneCount(); ++i)
        {
            const auto* view = dynamic_cast<const UI::PanelView*>(area->GetPane(i));
            if (!view)
                continue;
            const auto& panel = view->GetSourcePanel();
            // Older presets mark every docked pane as Center. Its declaration still identifies the side.
            const auto side = panel.GetDock() == UI::EPanelDock::Center ? panel.GetDefaultDock() : panel.GetDock();
            if (side != dock)
                continue;
            const auto& rect = area->GetRect();
            const float size = rect.width * rect.height;
            if (!fallback || size > largest)
            {
                fallback = area;
                largest = size;
            }
            break;
        }
    }
    return fallback;
}

Maths::Rect DefaultFloatingRect(const UI::PanelSpec& spec, Maths::Vector2 surface)
{
    const auto extent = [](float available, float requested, float minimum, float maximum)
    {
        const float limit = (std::max)(1.0f, available);
        const float lower = (std::clamp)(minimum, 1.0f, limit);
        const float upper = maximum > 0.0f ? (std::clamp)(maximum, lower, limit) : limit;
        return (std::clamp)(requested > 0.0f ? requested : available * 0.4f, lower, upper);
    };
    const float width = extent(surface.x, spec.floatingSize.x, spec.minSize.x, spec.maxSize.x);
    const float height = extent(surface.y, spec.floatingSize.y, spec.minSize.y, spec.maxSize.y);
    return {(surface.x - width) * 0.5f, (surface.y - height) * 0.5f, width, height};
}

std::optional<PanelDockPreference> GetPanelDockPreference(const UI::Panel& panel)
{
    if (!CanConfigure(panel))
        return std::nullopt;
    const auto value = EditorPrefs::Instance().GetString(PreferenceKey(panel), {});
    if (value.starts_with(tabPrefix) && value.size() > tabPrefix.size())
    {
        const auto target = value.substr(tabPrefix.size());
        if (target != panel.GetIdentity())
            return PanelDockPreference{panel.GetDefaultDock(), target};
    }
    const auto option = std::find_if(options.begin(), options.end(), [&value](const auto& item)
                                     { return value == item.label; });
    if (option == options.end())
        return std::nullopt;
    return PanelDockPreference{option->dock, {}};
}

void AppendPanelDockMenu(const UI::Panel& panel, const UI::PanelRegistry& registry, UI::GenericMenu& menu)
{
    if (!CanConfigure(panel))
        return;
    const auto key = PreferenceKey(panel);
    const auto current = GetPanelDockPreference(panel);
    std::vector<UI::GenericMenuItem> items;
    items.push_back({.label = "Panel Default", .checked = !current, .action = [key]
                                                                    { EditorPrefs::Instance().DeleteKey(key); }});
    for (const auto& option : options)
    {
        const bool checked = current && current->tabWith.empty() && current->dock == option.dock;
        items.push_back({.label = option.label, .checked = checked, .action = [key, label = option.label]
                                                                    { EditorPrefs::Instance().SetString(key, label); }});
    }
    UI::GenericMenuItem tabs;
    tabs.label = "Tab With";
    tabs.checked = current && !current->tabWith.empty();
    for (const auto& candidate : registry.GetPanels())
    {
        if (!candidate || candidate.get() == &panel || !CanConfigure(*candidate))
            continue;
        const auto& id = candidate->GetIdentity();
        tabs.submenu.push_back({.label = candidate->GetName(), .checked = current && current->tabWith == id, .action = [key, id]
                                                                                                             { EditorPrefs::Instance().SetString(key, std::string(tabPrefix) + id); }});
    }
    tabs.enabled = !tabs.submenu.empty();
    items.push_back(std::move(tabs));
    menu.AddSubmenu("Default Dock", std::move(items));
}
} // namespace NLS::Editor
