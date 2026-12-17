#pragma once

#include "Panels/EditorPanelPrimitives.h"
#include "UI/RetainedEditorForm.h"
#include <UI/Controls/Shape.h>
#include <UI/Panels/Panel.h>

namespace NLS::Editor
{
/// @brief Dockable tool discovered by the Window > Analysis menu.
class AnalysisPanel : public UI::Panel
{
protected:
    using UI::Panel::Panel;
    static constexpr float kToolbarButtonY = 2.0f;
    static constexpr float kToolbarButtonHeight = 19.0f;

    /**
     * @brief Adds an action to an analysis toolbar.
     * @param parent Toolbar that owns the button.
     * @param id Stable control identity.
     * @param text Visible caption.
     * @param x Horizontal inset in pixels.
     * @param w Width in pixels.
     * @param action Click handler.
     * @param selected Whether the action is toggled on.
     * @param enabled Whether the action is available.
     * @return Button owned by the toolbar.
     */
    static UI::Button& AddShellButton(UI::UIElement& parent, std::string id, std::string text, float x, float w,
                                      std::function<void()> action, bool selected = false, bool enabled = true)
    {
        auto button = std::make_unique<UI::Button>(std::move(id));
        button->SetText(std::move(text));
        ApplyPanelControl(*button, selected);
        button->AddClass("analysis-tool");
        const bool active = enabled && static_cast<bool>(action);
        button->SetEnabled(active);
        if (active)
            button->AddEventListener(UI::UIEventType::Click, [action = std::move(action)](UI::UIEvent&)
                                     { action(); });
        RetainedEditorForm::Place(*button, {x, kToolbarButtonY, w, kToolbarButtonHeight});
        return static_cast<UI::Button&>(parent.AddChild(std::move(button)));
    }

    /**
     * @brief Adds a previous or next step control with a stable hit target.
     * @param parent Toolbar that owns the control.
     * @param id Stable control identity.
     * @param label Accessible name and tooltip.
     * @param x Horizontal inset.
     * @param next Points the arrow toward later samples.
     * @param enabled Whether another step exists.
     * @param action Handler for the step.
     */
    static void AddStepButton(UI::UIElement& parent, std::string id, const std::string& label, float x, bool next,
                              bool enabled, std::function<void()> action)
    {
        auto& button = AddShellButton(parent, std::move(id), {}, x, 25, std::move(action), false, enabled);
        button.SetTooltip(label);
        button.SetAccessibilityLabel(label);
        auto arrow = std::make_unique<UI::Shape>("step");
        arrow->SetInteractive(false);
        const float start = next ? 1.0f : 7.0f;
        const Maths::Color ink = GetEditorThemeKind() == EditorThemeKind::Dark ?
                                     Maths::Color{0.90f, 0.90f, 0.90f, enabled ? 1.0f : 0.32f} :
                                     Maths::Color{0.1f, 0.1f, 0.1f, enabled ? 1.0f : 0.32f};
        arrow->AddShapeTriangle({start, 0}, {8 - start, 5}, {start, 10}, ink);
        RetainedEditorForm::Place(*arrow, {8, 4, 9, 11});
        button.AddChild(std::move(arrow));
    }

    /**
     * @brief Adds a readout aligned with toolbar controls.
     * @param parent Toolbar that owns the label.
     * @param id Stable control identity.
     * @param text Displayed value.
     * @param x Horizontal inset in pixels.
     * @param w Width in pixels.
     * @return Label owned by the toolbar.
     */
    static UI::Label& AddShellLabel(UI::UIElement& parent, std::string id, std::string text, float x, float w)
    {
        auto label = std::make_unique<UI::Label>(std::move(id));
        label->SetText(std::move(text));
        label->SetAccessibilityRole(UI::UIAccessibilityRole::Label);
        label->SetAccessibilityLabel(label->GetText());
        RetainedEditorForm::Place(*label, {x, kToolbarButtonY, w, kToolbarButtonHeight});
        return static_cast<UI::Label&>(parent.AddChild(std::move(label)));
    }
};
} // namespace NLS::Editor
