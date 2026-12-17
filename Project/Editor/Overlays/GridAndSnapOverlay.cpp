#include "Overlays/GridAndSnapOverlay.h"

#include "Overlays/OverlayCanvas.h"
#include "Panels/SceneView.h"
#include "Settings/EditorSettings.h"
#include "Core/EditorActions.h"
#include "Core/EditorStyle.h"
#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"

#include <UI/Controls/Button.h>
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/NumericExpression.h>
#include <UI/Controls/NumericField.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/Slider.h>
#include <UI/Controls/TextField.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace NLS::Editor
{
namespace
{
enum class Section
{
    Visual,
    Grid,
    Increment
};

void Place(UI::UIElement& element, Maths::Rect rect)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.positionType = UI::UIPositionType::Absolute;
    layout.offsetMin = {rect.x, rect.y};
    layout.size = {rect.width, rect.height};
    element.SetLayout(layout);
}

std::unique_ptr<UI::Button> Button(const std::string& id, const std::string& text, Maths::Rect rect,
                                   std::function<void()> action, bool selected = false, bool toggle = false)
{
    auto button = std::make_unique<UI::Button>(id);
    button->SetText(text);
    button->SetAccessibilityLabel(text);
    button->SetTooltip(text);
    button->SetSelected(selected);
    button->AddClass("editor-control");
    Place(*button, rect);
    button->AddEventListener(UI::UIEventType::Click, [action = std::move(action), toggle](UI::UIEvent& event)
                             {
        if (toggle)
            event.currentTarget->SetSelected(!event.currentTarget->IsSelected());
        action();
        event.StopPropagation(); });
    return button;
}

void Label(UI::UIElement& body, const std::string& id, const char* title, Maths::Rect rect)
{
    auto label = std::make_unique<UI::Label>(id);
    label->SetInteractive(false);
    label->SetText(title);
    label->AddClass(id == "grid/title" ? "scene-menu-heading" : "editor-menu-label");
    Place(*label, rect);
    body.AddChild(std::move(label));
}

void AddField(UI::UIElement& body, const std::string& id, Maths::Rect rect, float value, bool enabled,
              std::function<void(float)> set)
{
    auto input = std::make_unique<UI::TextField>(id);
    input->Synchronize(UI::NumericField::FormatValue(value), {});
    input->SetEnabled(enabled);
    input->SetAccessibilityLabel(id);
    input->AddClass("editor-menu-field");
    Place(*input, rect);
    const auto commit = [set = std::move(set), value, enabled](UI::UIEvent& event)
    {
        auto& field = static_cast<UI::TextField&>(*event.target);
        if (!enabled || (event.type == UI::UIEventType::FocusLost && (!field.IsEditing() || !field.Commit().changed)))
            return;
        float parsed = 0;
        std::string error;
        if (UI::EvaluateExpressionAs(field.GetEditBuffer(), parsed, error) && parsed >= 0.0001f && std::isfinite(parsed))
            set(parsed);
        else
            parsed = value;
        field.SetText(UI::NumericField::FormatValue(parsed));
        event.StopPropagation();
    };
    input->AddEventListener(UI::UIEventType::Submit, commit);
    input->AddEventListener(UI::UIEventType::FocusLost, commit);
    body.AddChild(std::move(input));
}

UI::Shape& Glyph(UI::Button& button)
{
    auto icon = std::make_unique<UI::Shape>(button.GetName() + "/icon");
    auto& shape = *icon;
    icon->SetInteractive(false);
    const auto size = button.GetLayout().size;
    Place(*icon, {(size.x - 16) * 0.5f, (size.y - 16) * 0.5f, 16, 16});
    button.SetText({});
    button.AddChild(std::move(icon));
    return shape;
}

void DrawLink(UI::Button& button, bool linked)
{
    auto& shape = Glyph(button);
    const auto color = GetEditorMenuCheckmarkColor();
    for (const float sign : {-1.0f, 1.0f})
    {
        const float x = 8 + sign * (linked ? 3.5f : 4.5f);
        const float end = x - sign * 2.5f;
        shape.AddShapeLine({end, 5}, {x, 5}, 1.4f, color);
        shape.AddShapeLine({end, 11}, {x, 11}, 1.4f, color);
        shape.AddShapeBezier({x, 5}, {x + sign * 4, 5}, {x + sign * 4, 11}, {x, 11}, 1.4f, color);
    }
    if (linked)
        shape.AddShapeLine({5, 8}, {11, 8}, 1.4f, color);
}

void SetIcon(UI::Button& button, Section section, bool selected)
{
    if (section == Section::Increment)
    {
        auto& shape = Glyph(button);
        const auto color = GetEditorMenuCheckmarkColor();
        shape.AddShapeLine({1, 8}, {15, 8}, 1, color);
        for (int i = 0; i <= 6; ++i)
        {
            const float x = 1 + i * (14.0f / 6);
            const float length = i % 3 == 0 ? 6.5f : 3.0f;
            shape.AddShapeLine({x, 8 - length}, {x, 8 + length}, 1.25f, color);
        }
        return;
    }
    const auto id = section == Section::Visual ? ToolbarGrid : ToolbarSnap;
    auto* icons = SceneView::ResolveToolbarIcons();
    if (!icons)
        return;
    auto icon = icons->MakeIconElement(button.GetName() + "/icon", id, {16, 16}, selected ? IconState::Selected : IconState::Normal);
    if (!icon)
        return;
    icon->SetInteractive(false);
    Place(*icon, {(button.GetLayout().size.x - 16) * 0.5f, 2, 16, 16});
    button.SetText({});
    button.AddChild(std::move(icon));
}

void BuildGridPanel(UI::UIElement& body, Maths::Rect bounds, Section section, bool planar, Overlay& owner,
                    const std::function<void(bool)>& changed, const std::function<void()>& moveToHandle,
                    const std::function<void(uint8_t)>& align)
{
    auto& tools = EditorSettings::GetSceneToolSettingsObject();
    const bool grid = section == Section::Grid;
    const bool visual = section == Section::Visual;
    const float x = bounds.x + 4;
    const float right = bounds.x + bounds.width - 4;
    const float start = x + (std::min)(106.0f, bounds.width * 0.36f);
    const float width = (std::max)(0.0f, right - start);
    const float y = bounds.y + 23;
    constexpr std::array axes{"X", "Y", "Z"};
    const auto title = visual ? "Grid Visual" : (grid ? "Grid Snapping" : "Increment Snapping");
    Label(body, "grid/title", title, {x, bounds.y, bounds.width - 28, 20});
    const auto reset = [section, changed]
    {
        auto& values = EditorSettings::GetSceneToolSettingsObject();
        const EditorSceneToolSettingsObject defaults{};
        switch (section)
        {
            case Section::Visual:
                values.gridNormal = defaults.gridNormal;
                values.gridOpacity = defaults.gridOpacity;
                break;
            case Section::Grid:
                values.gridSpacing = defaults.gridSpacing;
                values.linkGridAxes = true;
                break;
            case Section::Increment:
                values.translationSnapUnit = defaults.translationSnapUnit;
                values.moveStepY = defaults.moveStepY;
                values.moveStepZ = defaults.moveStepZ;
                values.linkMoveAxes = true;
                values.rotationSnapUnit = defaults.rotationSnapUnit;
                values.scalingSnapUnit = defaults.scalingSnapUnit;
                break;
        }
        changed(true);
    };
    auto options = std::make_unique<UI::Button>("grid/options");
    options->SetTooltip("More");
    options->SetAccessibilityLabel("More");
    options->AddClass("editor-menu-row");
    Place(*options, {right - 18, bounds.y, 18, 20});
    auto& dots = Glyph(*options);
    const auto tint = GetEditorMenuCheckmarkColor();
    for (const float y : {4.0f, 8.0f, 12.0f})
        dots.AddShapeCircle({8, y}, 1.25f, tint);
    options->AddEventListener(UI::UIEventType::Click, [&owner, reset](UI::UIEvent& event)
                              {
        owner.GetCanvas()->OpenToolbarMenu(owner.GetDescriptor().id, *event.currentTarget, {{"Reset", reset}});
        event.StopPropagation(); });
    body.AddChild(std::move(options));
    if (visual)
    {
        Label(body, "grid/plane", "Grid Plane", {x, y, start - x, 20});
        for (int i = 0; i < 3; ++i)
        {
            auto axis = Button("grid/plane-" + std::to_string(i), axes[i], {start + width / 3 * i, y, width / 3, 19}, [i, changed]
                               { EditorSettings::GetSceneToolSettingsObject().gridNormal = i; changed(true); },
                               i == (planar ? 2 : tools.gridNormal));
            axis->SetEnabled(!planar);
            body.AddChild(std::move(axis));
        }
        Label(body, "grid/opacity-label", "Opacity", {x, y + 22, start - x, 19});
        auto opacity = std::make_unique<UI::Slider>("grid/opacity");
        UI::SliderOptions options;
        options.value = tools.gridOpacity;
        options.range = {0, 1, 0.01};
        opacity->Synchronize(options);
        Place(*opacity, {start, y + 22, width, 19});
        opacity->AddEventListener(UI::UIEventType::ValueChanged, [changed](UI::UIEvent& event)
                                  {
            EditorSettings::GetSceneToolSettingsObject().gridOpacity = static_cast<float>(static_cast<UI::Slider&>(*event.target).GetValue());
            changed(false); });
        opacity->AddEventListener(UI::UIEventType::PointerUp, [changed](UI::UIEvent&)
                                  { changed(true); });
        body.AddChild(std::move(opacity));
        Label(body, "grid/move-label", "Move To", {x, y + 44, start - x, 19});
        auto handle = Button("grid/handle", "To Handle", {start, y + 44, width / 2 - 2, 18}, moveToHandle);
        handle->SetEnabled(EDITOR_EXEC(GetSelectedGameObject()) != nullptr);
        body.AddChild(std::move(handle));
        body.AddChild(Button("grid/origin", "To Origin", {start + width / 2 + 2, y + 44, width / 2 - 2, 18}, [changed]
                             { EditorSettings::GetSceneToolSettingsObject().gridOrigin = {}; changed(true); }));
        return;
    }

    const bool linked = grid ? tools.linkGridAxes : tools.linkMoveAxes;
    const auto values = grid ? tools.GridSteps() : tools.MoveSteps();
    Label(body, "grid/step-label", grid ? "Grid Size" : "Move", {x, y, start - x - 23, 20});
    auto link = Button("grid/link", linked ? "Unlink" : "Link", {start - 23, y, 21, 20}, [grid, changed]
                       {
        auto& s = EditorSettings::GetSceneToolSettingsObject();
        auto& link = grid ? s.linkGridAxes : s.linkMoveAxes;
        if (link)
        {
            if (grid)
                s.gridSpacing = s.GridSteps();
            else
                s.moveStepY = s.moveStepZ = s.translationSnapUnit;
        }
        link = !link;
        changed(true); },
                       linked);
    DrawLink(*link, linked);
    body.AddChild(std::move(link));
    for (int i = 0; i < 3; ++i)
    {
        const float column = start + i * width / 3;
        const std::string id = std::string(grid ? "grid/size-" : "grid/move-") + axes[i];
        Label(body, id + "/axis", axes[i], {column + 2, y, 12, 20});
        AddField(body, id, {column + 15, y, (std::max)(0.0f, width / 3 - 16), 20}, values[i], !linked || i == 0, [grid, i, changed](float value)
                 {
            auto& s = EditorSettings::GetSceneToolSettingsObject();
            if (grid)
                s.gridSpacing[i] = value;
            else
            {
                const std::array fields{&s.translationSnapUnit, &s.moveStepY, &s.moveStepZ};
                *fields[i] = value;
            }
            changed(true); });
    }
    if (grid)
    {
        Label(body, "grid/align", "Align Selected", {x, y + 23, start - x, 19});
        const bool selected = !EDITOR_EXEC(GetSelectedGameObjects()).empty();
        const float step = width / 5;
        for (int i = 0; i < 4; ++i)
        {
            const uint8_t mask = i == 0 ? 7 : static_cast<uint8_t>(1u << (i - 1));
            const float column = start + (i == 0 ? 0 : i + 1) * step;
            auto action = Button("grid/align-" + std::to_string(mask), i == 0 ? "All Axes" : axes[i - 1], {column, y + 23, (i == 0 ? 2 : 1) * step - 2, 19}, [align, mask]
                                 { align(mask); });
            action->SetEnabled(selected);
            body.AddChild(std::move(action));
        }
        return;
    }
    Label(body, "grid/rotate", "Rotate", {x, y + 22, start - x, 20});
    Label(body, "grid/scale", "Scale", {x, y + 44, start - x, 20});
    AddField(body, "snap-rotate", {start, y + 22, width, 20}, tools.rotationSnapUnit, true, [changed](float value)
             { EditorSettings::GetSceneToolSettingsObject().rotationSnapUnit = value; changed(true); });
    AddField(body, "snap-scale", {start, y + 44, width, 20}, tools.scalingSnapUnit, true, [changed](float value)
             { EditorSettings::GetSceneToolSettingsObject().scalingSnapUnit = value; changed(true); });
}
} // namespace

bool GridAndSnapOverlay::Initialize(UI::Panel& panel, const NLS::meta::OverlayAttribute& attribute)
{
    m_view = dynamic_cast<SceneView*>(&panel);
    if (!m_view)
        return false;
    SetDescriptor(MakeOverlayDescriptor(&attribute, {.collapsedLabel = "Grid", .dragHandle = {0, 0, 0, 4}, .icon = std::string(ToolbarGrid.value)}));
    return true;
}

std::vector<std::unique_ptr<UI::UIElement>> GridAndSnapOverlay::CreateToolbarItems(const OverlayFrame&)
{
    std::vector<std::unique_ptr<UI::UIElement>> items;
    if (!m_view)
        return items;
    const auto changed = [view = m_view](bool commit)
    {
        view->m_toolbarSettingsDirty = true;
        view->InvalidateStaticFrameCache();
        if (commit)
            view->SaveSceneToolbarSettings();
    };
    const auto& scene = EditorSettings::GetSceneViewSettingsObject();
    const auto& tools = EditorSettings::GetSceneToolSettingsObject();
    const auto append = [&](Section section, const char* name, const char* title, bool selected)
    {
        auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, name);
        group->SetInteractive(false);
        Place(*group, {0, 0, 39, 20});
        auto main = Button(std::string(name) + "/toggle", title, {0, 0, 24, 20}, [section, changed]
                           {
            auto& settings = EditorSettings::GetSceneViewSettingsObject();
            auto& snap = EditorSettings::GetSceneToolSettingsObject();
            switch (section)
            {
                case Section::Visual:
                    settings.showGrid = !settings.showGrid;
                    break;
                case Section::Grid:
                    snap.gridSnapping = !snap.gridSnapping;
                    if (snap.gridSnapping) settings.snapEnabled = false;
                    break;
                case Section::Increment:
                    settings.snapEnabled = !settings.snapEnabled;
                    if (settings.snapEnabled) snap.gridSnapping = false;
                    break;
            }
            changed(true); },
                           selected,
                           true);
        SetIcon(*main, section, selected);
        group->AddChild(std::move(main));
        auto arrow = std::make_unique<UI::Button>(std::string(name) + "/open");
        arrow->SetTooltip(title);
        arrow->SetAccessibilityLabel(title);
        arrow->AddClass("editor-control");
        Place(*arrow, {24, 0, 15, 20});
        auto marker = std::make_unique<UI::DisclosureArrow>(std::string(name) + "/arrow", UI::DisclosureArrowDirection::Down);
        marker->AddClass("editor-disclosure-arrow");
        Place(*marker, {2, 4, 11, 12});
        arrow->AddChild(std::move(marker));
        arrow->AddEventListener(UI::UIEventType::Click, [this, section, changed](UI::UIEvent& event)
                                {
            GetCanvas()->OpenToolbarPanel(GetDescriptor().id, *event.currentTarget->GetParent(), {296, section == Section::Grid ? 82.0f : 91.0f},
                [this, view = m_view, section, changed](UI::UIElement& body, Maths::Rect bounds)
                {
                    BuildGridPanel(body, bounds, section, view->m_is2D, *this, changed, [view] { view->MoveGridToHandle(); },
                                   [view](uint8_t mask) { view->AlignSelectionToGrid(mask); });
                });
            event.StopPropagation(); });
        group->AddChild(std::move(arrow));
        items.push_back(std::move(group));
    };
    append(Section::Visual, "grid-toggle", "Grid Visual", scene.showGrid);
    append(Section::Grid, "snap-toggle", "Grid Snapping", tools.gridSnapping);
    append(Section::Increment, "snap-increment", "Increment Snapping", scene.snapEnabled);
    return items;
}
} // namespace NLS::Editor
