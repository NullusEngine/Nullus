#pragma once

#include "Core/EditorStyle.h"

#include <UI/Controls/Button.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/ToolbarMenu.h>
#include <UI/Controls/ToolbarToggle.h>
#include <cmath>
#include <functional>
#include <memory>
#include <string>

namespace NLS::Editor
{
/// @brief Scene View glyphs for the main action of a split button.
enum class SceneToolbarGlyph
{
    DrawMode,
    Gizmos
};

/// @brief Builds adjacent action and menu targets with a common popup anchor.
/// @param glyph Graphic to draw in the main target.
/// @param name Stable identity of the control.
/// @param title Accessible action label and tooltip.
/// @param active Whether both halves display the selected state.
/// @param toggle Action invoked by the main icon.
/// @param open Opens the menu at the full control bounds.
/// @return A toolbar item with two independent hit targets.
inline std::unique_ptr<UI::UIElement> MakeSceneToolbarButton(SceneToolbarGlyph glyph, const std::string& name,
                                                             const std::string& title, bool active, std::function<void()> toggle,
                                                             std::function<void(const UI::UIElement&)> open)
{
    const auto place = [](UI::UIElement& item, float x, float y, float w, float h)
    {
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.positionType = UI::UIPositionType::Absolute;
        layout.offsetMin = {x, y};
        layout.size = {w, h};
        item.SetLayout(layout);
    };
    auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, name);
    group->SetInteractive(false);
    group->AddClass("scene-toolbar-split");
    place(*group, 0, 0, 38, 20);
    // The two halves are the toolbar controls they always were by hand: a latched toggle
    // carrying the procedural glyph, and a menu button whose arrow it paints itself. The
    // selected look still comes from SetSelected, so both halves track the one host state.
    auto main = std::make_unique<UI::ToolbarToggle>(name + "/toggle");
    main->SetSelected(active);
    main->SetTooltip(title);
    main->SetAccessibilityLabel(title);
    place(*main, 0, 0, 23, 20);
    auto shape = std::make_unique<UI::Shape>(name + "/icon");
    shape->SetInteractive(false);
    place(*shape, 3.5f, 2, 16, 16);
    const auto color = GetEditorMenuCheckmarkColor();
    shape->AddShapeRing({8, 8}, 5.9f, 6.95f, 0, 6.2831853f, color, 32);
    if (glyph == SceneToolbarGlyph::DrawMode)
    {
        const auto edge = [](float t)
        {
            return Maths::Vector2{8 + 6.1f * std::cos(t), 8 + 6.1f * std::sin(t)};
        };
        constexpr float quarter = 1.5707963f;
        for (int i = 0; i < 16; ++i)
        {
            const auto a = edge(-quarter * 0.5f + i * quarter / 8);
            const auto b = edge(-quarter * 0.5f + (i + 1) * quarter / 8);
            const auto inner = [](Maths::Vector2 p)
            {
                const float delta = (p.x + p.y - 16) * 0.24f;
                return Maths::Vector2{p.x - delta, p.y - delta};
            };
            shape->AddShapeTriangle(a, b, inner(a), color);
            shape->AddShapeTriangle(inner(a), b, inner(b), color);
        }
    }
    else
    {
        shape->AddShapeBezier({1.5f, 7}, {4, 9.5f}, {12, 11}, {14.5f, 8}, 1, color);
        shape->AddShapeBezier({8, 1.5f}, {12, 3}, {13, 11}, {9, 14.4f}, 1, color);
        for (const auto point : {Maths::Vector2{1.7f, 7}, Maths::Vector2{8, 1.65f}, Maths::Vector2{11.2f, 9.3f}})
            shape->AddShapeCircle(point, 1.65f, color);
    }
    main->AddChild(std::move(shape));
    main->AddEventListener(UI::UIEventType::Click, [toggle = std::move(toggle)](UI::UIEvent& event)
                           {
        toggle();
        event.StopPropagation(); });
    group->AddChild(std::move(main));
    auto menu = std::make_unique<UI::ToolbarMenu>(name + "/open");
    menu->SetSelected(active);
    menu->SetTooltip(glyph == SceneToolbarGlyph::DrawMode ? "Draw Modes" : "Gizmo settings");
    menu->SetAccessibilityLabel(glyph == SceneToolbarGlyph::DrawMode ? "Draw Modes" : "Gizmo settings");
    place(*menu, 23, 0, 15, 20);
    menu->AddEventListener(UI::UIEventType::Click, [open = std::move(open)](UI::UIEvent& event)
                           {
        open(*event.currentTarget->GetParent());
        event.StopPropagation(); });
    group->AddChild(std::move(menu));
    return group;
}
} // namespace NLS::Editor
