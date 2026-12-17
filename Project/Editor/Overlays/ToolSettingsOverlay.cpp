#include "Overlays/ToolSettingsOverlay.h"

#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"
#include "Panels/SceneView.h"

#include <UI/Controls/Button.h>

namespace NLS::Editor
{
bool ToolSettingsOverlay::Initialize(UI::Panel& panel, const NLS::meta::OverlayAttribute& attribute)
{
    m_view = dynamic_cast<SceneView*>(&panel);
    if (!m_view)
        return false;
    SetDescriptor(MakeOverlayDescriptor(&attribute, {.collapsedLabel = "TS", .icon = std::string(ToolbarPivot.value)}));
    return true;
}

std::vector<std::unique_ptr<UI::UIElement>> ToolSettingsOverlay::CreateToolbarItems(const OverlayFrame&)
{
    std::vector<std::unique_ptr<UI::UIElement>> items;
    if (!m_view)
        return items;

    const auto state = m_view->GetToolbarState();
    auto* icons = SceneView::ResolveToolbarIcons();
    const auto addToggle = [&](const char* id, IconId icon, const char* tooltip, bool enabled, auto toggle)
    {
        auto button = std::make_unique<UI::Button>(id);
        button->AddClass("editor-control");
        button->SetTooltip(tooltip);
        button->SetAccessibilityLabel(tooltip);
        button->SetEnabled(enabled);
        UI::UILayoutParams layout;
        layout.size = {28, 20};
        button->SetLayout(layout);
        if (icons)
        {
            auto glyph = icons->MakeIconElement(std::string(id) + "/icon", icon, {16, 16}, enabled ? IconState::Normal : IconState::Disabled);
            if (glyph)
            {
                layout.mode = UI::UILayoutMode::Absolute;
                layout.offsetMin = {6, 2};
                layout.size = {16, 16};
                glyph->SetLayout(layout);
                glyph->SetInteractive(false);
                button->AddChild(std::move(glyph));
            }
        }
        button->AddEventListener(UI::UIEventType::Click, [view = m_view, toggle, enabled](UI::UIEvent& event)
                                 {
            if (enabled)
                (view->*toggle)();
            event.StopPropagation(); });
        items.push_back(std::move(button));
    };
    const bool center = state.pivot == SceneViewGizmoPivot::Center;
    addToggle("toolbar-pivot", center ? ToolbarCenter : ToolbarPivot, center ? "Center (switch to Pivot)" : "Pivot (switch to Center)", true, &SceneView::ToggleCurrentGizmoPivot);
    const bool local = state.space == SceneViewGizmoSpace::Local;
    const bool locked = state.operation == EGizmoOperation::RECT;
    addToggle("toolbar-space", local ? ToolbarLocal : ToolbarGlobal, locked ? "Orientation locked by Rect tool" : (local ? "Local (switch to Global)" : "Global (switch to Local)"), !locked, &SceneView::ToggleCurrentGizmoSpace);
    return items;
}
} // namespace NLS::Editor
