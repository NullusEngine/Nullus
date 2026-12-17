#include "Overlays/SceneCameraPopup.h"

#include "Settings/EditorSettings.h"

#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/NumericExpression.h>
#include <UI/Controls/NumericField.h>
#include <UI/Controls/Slider.h>
#include <UI/Controls/TextField.h>
#include <UI/Controls/Toggle.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

namespace NLS::Editor
{
namespace
{
void PlaceField(UI::UIElement& element, const Maths::Rect bounds)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.positionType = UI::UIPositionType::Absolute;
    layout.offsetMin = {bounds.x, bounds.y};
    layout.size = {bounds.width, bounds.height};
    element.SetLayout(layout);
}
} // namespace

void SceneCameraPopup::Build(UI::UIElement& parent, const Maths::Rect bounds,
                             EditorSceneViewSettingsObject& scene, EditorViewSettingsObject& view,
                             bool perspective, const std::function<void(bool)>& changed)
{
    constexpr float line = 21.0f;
    constexpr float height = 19.0f;
    const float left = bounds.x + 5;
    const float right = bounds.x + bounds.width - 5;
    const float fieldWidth = (std::min)(48.0f, bounds.width * 0.32f);
    const float field = right - fieldWidth;
    const float split = (std::min)(left + 139, field - 5);
    float y = bounds.y + 3;
    const auto label = [&](const std::string& id, const char* text, bool enabled = true)
    {
        auto element = std::make_unique<UI::Label>(id + "/label");
        element->SetText(text);
        element->SetTooltip(text);
        element->SetInteractive(false);
        element->SetEnabled(enabled);
        element->AddClass("editor-menu-label");
        PlaceField(*element, {left, y, (std::max)(0.0f, split - left - 2), height});
        parent.AddChild(std::move(element));
    };
    const auto toggle = [&](const std::string& id, const char* title, bool& value)
    {
        label(id, title);
        auto box = std::make_unique<UI::Toggle>(id);
        UI::ToggleOptions options;
        options.isOn = value;
        box->Synchronize(options);
        box->SetAccessibilityLabel(title);
        PlaceField(*box, {split, y, height, height});
        box->AddEventListener(UI::UIEventType::ValueChanged, [&value, changed](UI::UIEvent& event)
                              {
            value = static_cast<const UI::Toggle&>(*event.target).IsOn();
            changed(true);
            event.StopPropagation(); });
        parent.AddChild(std::move(box));
        y += line;
    };
    const auto number = [&](const std::string& id, const char* title, float& value, float lower, float upper, bool enabled, bool slider, bool speedLimit = false)
    {
        label(id, title, enabled);
        const auto apply = [&value, &view, &scene, lower, upper, enabled, speedLimit, changed](float input, bool commit)
        {
            if (!enabled || !std::isfinite(input))
                return;
            value = (std::clamp)(input, lower, upper);
            if (speedLimit)
            {
                scene.cameraMinSpeed = (std::clamp)(scene.cameraMinSpeed, 0.01f, 1.98f);
                scene.cameraMaxSpeed = (std::clamp)(scene.cameraMaxSpeed, scene.cameraMinSpeed + 0.01f, 2.0f);
                view.sceneViewCameraSpeed = (std::clamp)(view.sceneViewCameraSpeed, scene.cameraMinSpeed, scene.cameraMaxSpeed);
            }
            changed(commit);
        };
        const bool showSlider = slider && field - split >= 32;
        if (showSlider)
        {
            auto track = std::make_unique<UI::Slider>(id + "/slider");
            UI::SliderOptions options;
            options.range.minimum = lower;
            options.range.maximum = upper;
            options.value = value;
            options.control.disabled = !enabled;
            track->Synchronize(options);
            track->SetEnabled(enabled);
            track->SetAccessibilityLabel(title);
            PlaceField(*track, {split, y, field - split - 5, height});
            track->AddEventListener(UI::UIEventType::ValueChanged, [apply](UI::UIEvent& event)
                                    {
                apply(static_cast<float>(static_cast<const UI::Slider&>(*event.target).GetValue()), false);
                event.StopPropagation(); });
            track->AddEventListener(UI::UIEventType::PointerUp, [changed](UI::UIEvent&)
                                    { changed(true); });
            parent.AddChild(std::move(track));
        }

        auto input = std::make_unique<UI::TextField>(id);
        input->Synchronize(UI::NumericField::FormatValue(value), {});
        input->AddClass("editor-menu-field");
        input->SetEnabled(enabled);
        input->SetAccessibilityLabel(title);
        const float start = showSlider ? field : split;
        PlaceField(*input, {start, y, (std::max)(0.0f, right - start), height});
        const auto submit = [apply, &value](UI::UIEvent& event)
        {
            auto& text = static_cast<UI::TextField&>(*event.target);
            if (event.type == UI::UIEventType::FocusLost && (!text.IsEditing() || !text.Commit().changed))
                return;
            float parsed = 0;
            std::string error;
            if (UI::EvaluateExpressionAs(text.GetEditBuffer(), parsed, error))
                apply(parsed, true);
            text.SetText(UI::NumericField::FormatValue(value));
            event.StopPropagation();
        };
        input->AddEventListener(UI::UIEventType::Submit, submit);
        input->AddEventListener(UI::UIEventType::FocusLost, submit);
        parent.AddChild(std::move(input));
        y += line;
    };

    label("scene-camera", "Scene Camera");
    auto reset = std::make_unique<UI::Button>("scene-camera/reset");
    reset->SetText("Reset");
    reset->SetTooltip("Reset Scene Camera settings");
    reset->AddClass("editor-control");
    PlaceField(*reset, {field, y, fieldWidth, height});
    reset->AddEventListener(UI::UIEventType::Click, [&scene, &view, changed](UI::UIEvent& event)
                            {
        const EditorSceneViewSettingsObject defaults{};
        scene.cameraFov = defaults.cameraFov;
        scene.cameraDynamicClipping = defaults.cameraDynamicClipping;
        scene.cameraNear = defaults.cameraNear;
        scene.cameraFar = defaults.cameraFar;
        scene.cameraEasing = defaults.cameraEasing;
        scene.cameraEasingDuration = defaults.cameraEasingDuration;
        scene.cameraAcceleration = defaults.cameraAcceleration;
        scene.cameraAccelerationSpeed = defaults.cameraAccelerationSpeed;
        scene.cameraSpeedModifier = defaults.cameraSpeedModifier;
        scene.cameraMinSpeed = defaults.cameraMinSpeed;
        scene.cameraMaxSpeed = defaults.cameraMaxSpeed;
        view.sceneViewCameraSpeed = EditorViewSettingsObject{}.sceneViewCameraSpeed;
        changed(true);
        event.StopPropagation(); });
    parent.AddChild(std::move(reset));
    y += line;
    number("scene-camera/fov", "Field of View", scene.cameraFov, 4, 120, perspective, true);
    toggle("scene-camera/dynamic", "Dynamic Clipping", scene.cameraDynamicClipping);
    const bool manual = !scene.cameraDynamicClipping;
    number("scene-camera/near", "Near Clipping Plane", scene.cameraNear, 0.001f, (std::clamp)(scene.cameraFar - 0.01f, 0.001f, 1000.0f), manual, false);
    number("scene-camera/far", "Far Clipping Plane", scene.cameraFar, (std::clamp)(scene.cameraNear + 0.01f, 0.01f, 1000000.0f), 1000000.0f, manual, false);
    y += 9;
    label("scene-camera/navigation", "Camera Navigation");
    y += line;
    toggle("scene-camera/easing", "Easing", scene.cameraEasing);
    number("scene-camera/duration", "Easing Duration", scene.cameraEasingDuration, 0.1f, 2, scene.cameraEasing, true);
    toggle("scene-camera/acceleration", "Acceleration", scene.cameraAcceleration);
    number("scene-camera/acceleration-speed", "Acceleration Speed", scene.cameraAccelerationSpeed, 0.1f, 4, scene.cameraAcceleration, true);
    number("scene-camera/modifier", "Speed Modifier", scene.cameraSpeedModifier, 1.1f, 25, true, true);
    const float minimum = (std::clamp)(scene.cameraMinSpeed, 0.01f, 1.98f);
    const float maximum = (std::clamp)(scene.cameraMaxSpeed, minimum + 0.01f, 2.0f);
    number("scene-camera/speed", "Speed", view.sceneViewCameraSpeed, minimum, maximum, true, true);
    number("scene-camera/min", "Min", scene.cameraMinSpeed, 0.01f, (std::clamp)(maximum - 0.01f, 0.01f, 1.98f), true, false, true);
    number("scene-camera/max", "Max", scene.cameraMaxSpeed, minimum + 0.01f, 2.0f, true, false, true);
}
} // namespace NLS::Editor
