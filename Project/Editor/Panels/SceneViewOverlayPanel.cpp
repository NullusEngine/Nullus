#include "Panels/SceneViewOverlayPanel.h"
#include "Panels/EditorPanelPrimitives.h"

#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>

#include <algorithm>
#include <vector>

namespace NLS::Editor
{
SceneViewOverlayPanel::SceneViewOverlayPanel(const std::string& title, const bool opened, SceneView& sceneView)
    : UI::Panel({.name = title, .identity = "scene-view-overlays", .dock = UI::EPanelDock::Right,
        .opened = opened, .minSize = {260.0f, 180.0f}}),
      m_sceneView(sceneView)
{
}

void SceneViewOverlayPanel::PrepareContent()
{
    for (const auto& [id, state] : m_sceneView.GetOverlayLayout().GetStates())
        ObserveContent(id, state.order, state.visible, state.collapsed);
}

std::unique_ptr<UI::UIElement> SceneViewOverlayPanel::BuildContent(const float width, const float height)
{
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene-overlay-settings");
    UI::UILayoutParams rootLayout;
    rootLayout.mode = UI::UILayoutMode::Absolute;
    rootLayout.size = {width, height};
    rootLayout.clipChildren = true;
    root->SetLayout(rootLayout);
    ApplyPanelSurface(*root);
    AddPanelHeader(*root, "header", "Scene View Overlays", 6.0f, 4.0f, width - 12.0f);

    std::vector<const SceneViewOverlayState*> states;
    for (const auto& [id, state] : m_sceneView.GetOverlayLayout().GetStates())
        states.push_back(&state);
    std::sort(states.begin(), states.end(), [](const auto* lhs, const auto* rhs) {
        return lhs->order < rhs->order || (lhs->order == rhs->order && lhs->id < rhs->id);
    });

    float y = GetEditorMetrics().panelHeaderHeight + 8.0f;
    for (const auto* state : states)
    {
        AddPanelPropertyRow(*root, "row/" + state->id, state->id, 6.0f, y, width - 12.0f, width * 0.42f);
        auto visibility = std::make_unique<UI::Button>("visible/" + state->id);
        visibility->SetText(state->visible ? "Visible" : "Hidden");
        ApplyPanelControl(*visibility, state->visible);
        UI::UILayoutParams visibilityLayout;
        visibilityLayout.mode = UI::UILayoutMode::Absolute;
        visibilityLayout.offsetMin = {width * 0.43f, y};
        visibilityLayout.size = {width * 0.25f, GetEditorMetrics().controlHeight};
        visibility->SetLayout(visibilityLayout);
        visibility->AddEventListener(UI::UIEventType::Click, [this, id = state->id](UI::UIEvent& event) {
            const auto* current = m_sceneView.GetOverlayLayout().Find(id);
            if (current) m_sceneView.SetOverlayVisible(id, !current->visible);
            event.StopPropagation();
        });
        root->AddChild(std::move(visibility));

        auto collapsed = std::make_unique<UI::Button>("collapse/" + state->id);
        collapsed->SetText(state->collapsed ? "Expand" : "Collapse");
        ApplyPanelControl(*collapsed, state->collapsed);
        UI::UILayoutParams collapsedLayout;
        collapsedLayout.mode = UI::UILayoutMode::Absolute;
        collapsedLayout.offsetMin = {width * 0.69f, y};
        collapsedLayout.size = {width * 0.29f, GetEditorMetrics().controlHeight};
        collapsed->SetLayout(collapsedLayout);
        collapsed->AddEventListener(UI::UIEventType::Click, [this, id = state->id](UI::UIEvent& event) {
            m_sceneView.ToggleOverlayCollapsed(id);
            event.StopPropagation();
        });
        root->AddChild(std::move(collapsed));
        y += GetEditorMetrics().controlHeight + GetEditorMetrics().panelGap;
    }
    if (states.empty())
        AddPanelEmptyState(*root, "empty", "No overlays registered.", 6.0f, y, width - 12.0f);
    return root;
}
}
