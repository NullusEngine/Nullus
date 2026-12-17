#include "Overlays/SceneGizmoPopup.h"

#include "Settings/EditorSettings.h"
#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"
#include "Panels/SceneView.h"

#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/Slider.h>
#include <UI/Controls/TextField.h>
#include <UI/Controls/Toggle.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <memory>
#include <string_view>
#include <vector>

namespace NLS::Editor
{
namespace
{
void Place(UI::UIElement& element, float x, float y, float width, float height)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.positionType = UI::UIPositionType::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {(std::max)(width, 0.0f), height};
    element.SetLayout(layout);
}
} // namespace

void SceneGizmoPopup::Build(UI::UIElement& body, Maths::Rect bounds, EditorSceneViewSettingsObject& settings,
                            const std::function<void(bool)>& changed)
{
    const float left = bounds.x + 6;
    const float right = bounds.x + bounds.width - 6;
    const float width = right - left;
    float y = bounds.y + 5;
    const auto label = [&](const std::string& id, const char* title, float x, float w, bool heading = false)
    {
        auto text = std::make_unique<UI::Label>(id);
        text->AddClass(heading ? "scene-menu-heading" : "editor-menu-label");
        text->SetText(title);
        text->SetInteractive(false);
        Place(*text, x, y, w, 18);
        body.AddChild(std::move(text));
    };
    const auto toggle = [&](const std::string& id, const std::string& title, float x, bool on, std::function<void(bool)> set, bool mixed = false, float rowWidth = 0)
    {
        auto box = std::make_unique<UI::Toggle>(id);
        UI::ToggleOptions options;
        options.isOn = on;
        options.isMixed = mixed;
        options.rowLayout = rowWidth > 0;
        options.markPadding = 0;
        options.markSide = 14;
        box->Synchronize(options);
        box->SetAccessibilityLabel(title);
        box->SetTooltip(title);
        if (options.rowLayout)
        {
            box->AddClass("editor-menu-row");
            Place(*box, x, y, rowWidth, 18);
        }
        else
            Place(*box, x, y + 2, 14, 14);
        box->AddEventListener(UI::UIEventType::ValueChanged, [set = std::move(set), changed](UI::UIEvent& event)
                              {
            set(static_cast<UI::Toggle&>(*event.target).IsOn());
            changed(true);
            event.StopPropagation(); });
        body.AddChild(std::move(box));
    };
    const auto option = [&](const std::string& id, const char* title, bool& value, float reserve = 0)
    {
        const float available = (std::max)(0.0f, width - reserve);
        toggle(id, title, left, value, [&value](bool on)
               { value = on; },
               false,
               available);
        label(id + "/label", title, left + 19, available - 20);
        y += 19;
    };
    const auto slider = [&](const char* id, const char* title, float& value, bool enabled, double minimum, double maximum)
    {
        auto field = std::make_unique<UI::Slider>(id);
        UI::SliderOptions options;
        options.range = {minimum, maximum, 0.01};
        options.value = value;
        field->Synchronize(options);
        field->SetEnabled(enabled);
        field->SetTooltip(title);
        field->SetAccessibilityLabel(title);
        Place(*field, right - 83, y, 82, 18);
        field->AddEventListener(UI::UIEventType::ValueChanged, [&value, changed](UI::UIEvent& event)
                                {
            value = static_cast<float>(static_cast<UI::Slider&>(*event.target).GetValue());
            changed(false); });
        field->AddEventListener(UI::UIEventType::PointerUp, [changed](UI::UIEvent&)
                                { changed(true); });
        body.AddChild(std::move(field));
    };
    slider("gizmos/icon-size", "3D icon size", settings.lightBillboardScale, settings.icons3D, 0.01, 5);
    option("gizmos/3d", "3D Icons", settings.icons3D, 86);
    slider("gizmos/fade-size", "Fade threshold in pixels", settings.gizmoFadeSize, settings.fadeGizmos, 2, 10);
    option("gizmos/fade", "Fade Gizmos", settings.fadeGizmos, 86);
    option("gizmos/outline", "Selection Outline", settings.showSelectionOutline);
    option("gizmos/wire", "Selection Wire", settings.showSelectionWire);
    auto divider = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "gizmos/divider");
    divider->SetInteractive(false);
    divider->AddClass("editor-menu-separator");
    Place(*divider, left, y + 2, width, 1);
    body.AddChild(std::move(divider));
    y += 7;
    auto search = std::make_unique<UI::TextField>("gizmos/search");
    UI::TextFieldOptions filter;
    filter.commitMode = UI::ETextFieldCommitMode::Continuous;
    filter.placeholder = "Search";
    search->Synchronize(m_query, filter);
    search->SetAccessibilityLabel("Filter gizmos");
    search->AddClass("editor-menu-field");
    Place(*search, left, y, width, 18);
    if (auto* icons = SceneView::ResolveToolbarIcons())
    {
        if (auto glyph = icons->MakeIconElement("gizmos/search-icon", GlyphSearch, {12, 12}, IconState::Normal))
        {
            glyph->SetInteractive(false);
            Place(*glyph, width - 16, 3, 12, 12);
            search->AddChild(std::move(glyph));
        }
    }
    search->AddEventListener(UI::UIEventType::ValueChanged, [this, changed](UI::UIEvent& event)
                             {
        m_query = static_cast<UI::TextField&>(*event.target).GetEditBuffer();
        changed(false);
        event.StopPropagation(); });
    body.AddChild(std::move(search));
    y += 21;
    label("gizmos/icons", "icon", right - 81, 36, true);
    label("gizmos/visibility", "gizmo", right - 41, 41, true);
    y += 19;
    struct Item
    {
        const char* title;
        bool* icon;
        bool* visible;
        IconId glyph;
    };
    const std::array entries{
        Item{"Bounds", nullptr, &settings.showBounds, IconId{""}},
        Item{"Camera", &settings.showCameraIcons, &settings.showCameras, ToolbarCamera},
        Item{"Light", &settings.showLightIcons, &settings.showLights, ToolbarLighting}};
    std::vector<bool*> matches;
    const auto visible = [this](const Item& item)
    {
        const std::string_view title(item.title);
        return m_query.empty() || std::search(title.begin(), title.end(), m_query.begin(), m_query.end(), [](unsigned char a, unsigned char b)
                                              { return std::tolower(a) == std::tolower(b); })
                                      != title.end();
    };
    for (const auto& item : entries)
        if (visible(item))
            matches.push_back(item.visible);
    if (matches.empty())
    {
        label("gizmos/empty", "No matching gizmos", left, width, true);
        return;
    }
    const auto enabled = std::count_if(matches.begin(), matches.end(), [](const bool* value)
                                       { return *value; });
    const bool all = static_cast<size_t>(enabled) == matches.size();
    label("gizmos/section", "Built-in Components", left, width - 42, true);
    toggle("gizmos/group", "Toggle matching gizmos", right - 31, all, [matches](bool on)
           {
        for (bool* setting : matches)
            *setting = on; },
           enabled != 0 && !all);
    y += 19;
    size_t count = 0;
    for (const auto& item : entries)
    {
        if (!visible(item))
            continue;
        const std::string key = "gizmos/" + std::string(item.title);
        if (count++ % 2 == 0)
        {
            auto stripe = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, key + "/background");
            stripe->SetInteractive(false);
            stripe->AddClass("scene-menu-alt");
            Place(*stripe, left - 2, y, width + 4, 19);
            body.AddChild(std::move(stripe));
        }
        label(key + "/label", item.title, left, width - 84);
        if (item.icon)
        {
            auto button = std::make_unique<UI::Button>(key + "/icon");
            button->AddClass("editor-overlay-header-button");
            button->SetTooltip(std::string(item.title) + " icon");
            button->SetAccessibilityLabel(button->GetTooltip());
            button->SetSelected(*item.icon);
            Place(*button, right - 82, y, 24, 18);
            if (auto* icons = SceneView::ResolveToolbarIcons())
            {
                if (auto glyph = icons->MakeIconElement(key + "/image", item.glyph, {16, 16}, *item.icon ? IconState::Normal : IconState::Disabled))
                {
                    glyph->SetInteractive(false);
                    Place(*glyph, 4, 1, 16, 16);
                    button->AddChild(std::move(glyph));
                }
            }
            button->AddEventListener(UI::UIEventType::Click, [value = item.icon, changed](UI::UIEvent& event)
                                     {
                *value = !*value;
                changed(true);
                event.StopPropagation(); });
            body.AddChild(std::move(button));
        }
        toggle(key + "/toggle", std::string(item.title) + " gizmo", right - 31, *item.visible, [value = item.visible](bool on)
               { *value = on; });
        y += 19;
    }
}
} // namespace NLS::Editor
