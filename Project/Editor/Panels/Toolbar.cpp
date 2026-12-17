#include "Panels/Toolbar.h"
#include "Panels/MainToolbarRegistry.h"

#include "Core/PlayModeController.h"
#include "Core/EditorStyle.h"
#include "Panels/SceneView.h"
#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"
#include "Shortcuts/EditorCommandInvocation.h"

#include <UI/Controls/Button.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Label.h>

#include <algorithm>
#include <array>
#include <functional>

namespace NLS::Editor
{
namespace
{
void Place(UI::UIElement& element, const float x, const float y, const float width, const float height)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {width, height};
    layout.clipChildren = true;
    element.SetLayout(layout);
}
}

void AppendPlayToolbar(UI::UIElement& parent, const PlayModeController& play, const float width, const float top,
    IconPainter* icons)
{
    const bool active = play.IsActive();
    const bool controls = active && !play.IsTransitioning() && play.GetState() != PlaySessionState::Faulted;
    const auto& metrics = GetEditorMetrics();
    const float buttonWidth = 58.0f;
    const float buttonHeight = metrics.controlHeight;
    const float gap = metrics.toolbarGap;
    float x = (std::max)(0.0f, (width - 3 * buttonWidth - 2 * gap) * 0.5f);
    auto button = [&](const char* id, const char* title, const bool enabled, const bool selected,
                      const std::string_view iconId) {
        auto control = std::make_unique<UI::Button>(id);
        control->SetText(title);
        control->AddClass("editor-control");
        control->AddClass("editor-play-control");
        control->SetEnabled(enabled);
        control->SetSelected(selected);
        control->SetTooltip(title);
        Place(*control, x, top, buttonWidth, buttonHeight);
        if (icons != nullptr && !iconId.empty())
        {
            auto icon = icons->MakeIconElement(std::string(id) + "/icon", IconId{iconId}, {16.0f, 16.0f},
                selected ? IconState::Selected : enabled ? IconState::Normal : IconState::Disabled);
            if (icon)
            {
                Place(*icon, (buttonWidth - 16.0f) * 0.5f, 4.0f, 16.0f, 16.0f);
                control->SetText(std::string{});
                control->AddChild(std::move(icon));
            }
        }
        if (enabled) control->AddEventListener(UI::UIEventType::Click, [id](UI::UIEvent&) {
            InvokeEditorCommand(id, CommandSource::Toolbar);
        });
        parent.AddChild(std::move(control));
        x += buttonWidth + gap;
    };
    button("editor.play", active ? "Stop" : "Play", active || !play.IsTransitioning(), active,
        active ? ToolStop.value : ToolPlay.value);
    button("editor.pause", "Pause", controls, play.GetState() == PlaySessionState::Paused, ToolPause.value);
    button("editor.step", "Step", controls, false, ToolStepForward.value);

    if (!play.GetError().empty() && x < width)
    {
        auto error = std::make_unique<UI::Label>("play-error");
        error->SetText(play.GetError());
        Place(*error, x + gap, top, (std::max)(0.0f, width - x - gap), buttonHeight);
        parent.AddChild(std::move(error));
    }
    MainToolbarRegistry::Get().Append(parent, width);
}

}
