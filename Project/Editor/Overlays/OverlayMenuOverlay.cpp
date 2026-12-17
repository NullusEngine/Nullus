#include "Overlays/OverlayMenuOverlay.h"

#include "Overlays/OverlayCanvas.h"
#include "Panels/SceneView.h"
#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"

#include <UI/Controls/Button.h>

#include <algorithm>
#include <string>
#include <vector>

namespace NLS::Editor
{
namespace
{
constexpr float kToggleHeight = 18.0f;
constexpr float kIconButtonWidth = 30.0f;
constexpr float kToggleGap = 1.0f;
constexpr float kStripPadding = 1.0f;
constexpr float kCatalogButtonWidth = 18.0f;

float ToggleWidth(const OverlayMenuEntry& entry)
{
    return entry.icon.empty() ? std::clamp(static_cast<float>(entry.label.size()) * 7.0f + 14.0f, 30.0f, 96.0f) : kIconButtonWidth;
}
} // namespace

bool NLS::Editor::OverlayMenuOverlay::Initialize(UI::Panel& panel,
                                                 const NLS::meta::OverlayAttribute& attribute)
{
    if (dynamic_cast<SceneView*>(&panel) == nullptr)
        return false;
    SetDescriptor(MakeOverlayDescriptor(&attribute, {.id = "Overlays/OverlayMenu", .displayName = "Overlay Menu", .collapsedLabel = "Overlays", .preferredSize = {46.0f, 24.0f}, .dragHandle = {0.0f, 0.0f, 0.0f, 4.0f}, .headerHeight = 0.0f, .drawFrame = false, .icon = std::string(GlyphMore.value), .menuEntry = false, .hideable = false}));
    return true;
}

NLS::Maths::Vector2 NLS::Editor::OverlayMenuOverlay::GetPreferredSize(
    const NLS::Maths::Rect viewport) const
{
    float width = kStripPadding * 2.0f + kCatalogButtonWidth;
    if (const auto* canvas = GetCanvas(); canvas && canvas->AreOverlaysEnabled())
    {
        for (const auto& entry : canvas->GetMenuEntries())
            if (!entry.transient)
                width += ToggleWidth(entry) + kToggleGap;
    }
    return {(std::min)(width, (std::max)(28.0f, viewport.width)), kToggleHeight + 2.0f * kStripPadding};
}

std::vector<std::unique_ptr<UI::UIElement>> OverlayMenuOverlay::CreateToolbarItems(const OverlayFrame&)
{
    std::vector<std::unique_ptr<UI::UIElement>> items;
    const auto* canvas = GetCanvas();
    const auto entries = canvas && canvas->AreOverlaysEnabled() ? canvas->GetMenuEntries() : std::vector<OverlayMenuEntry>{};
    items.reserve(entries.size() + 1);
    auto* icons = SceneView::ResolveToolbarIcons();
    for (const auto& entry : entries)
    {
        if (entry.transient)
            continue;
        const bool useIcon = !entry.icon.empty();
        const float width = ToggleWidth(entry);
        auto toggle = std::make_unique<UI::Button>("overlay-menu/toggle-" + entry.id);
        toggle->SetTooltip(entry.displayName);
        toggle->SetAccessibilityLabel(entry.displayName);
        toggle->SetSelected(entry.visible);
        toggle->AddClass("editor-control");
        if (useIcon && icons != nullptr)
        {
            auto icon = icons->MakeIconElement("overlay-menu/toggle-" + entry.id + "/icon",
                                               IconId{entry.icon},
                                               {16.0f, 16.0f},
                                               entry.visible ? IconState::Selected : IconState::Normal);
            if (icon)
            {
                UI::UILayoutParams iconLayout;
                iconLayout.mode = UI::UILayoutMode::Absolute;
                iconLayout.offsetMin = {(width - 16.0f) * 0.5f, (kToggleHeight - 16.0f) * 0.5f};
                icon->SetInteractive(false);
                iconLayout.size = {16.0f, 16.0f};
                icon->SetLayout(iconLayout);
                toggle->AddChild(std::move(icon));
            }
            else
            {
                toggle->SetText(entry.label);
            }
        }
        else
        {
            toggle->SetText(entry.label);
        }
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.size = {width, kToggleHeight};
        layout.clipChildren = true;
        toggle->SetLayout(layout);
        const std::string id = entry.id;
        toggle->AddEventListener(UI::UIEventType::Click, [this, id](UI::UIEvent& event)
                                 {
            if (auto* canvas = GetCanvas())
                canvas->SetVisible(id, !canvas->IsOverlayVisible(id));
            event.StopPropagation(); });
        toggle->AddEventListener(UI::UIEventType::ContextMenu, [this](UI::UIEvent& event)
                                 {
            if (auto* canvas = GetCanvas())
                canvas->OpenCatalogMenu(event.position);
            event.StopPropagation(); });
        items.push_back(std::move(toggle));
    }

    auto catalog = std::make_unique<UI::Button>("overlay-menu/catalog");
    if (icons)
    {
        if (auto more = icons->MakeIconElement("overlay-menu/catalog-icon", GlyphMore, {16, 16}, IconState::Normal))
        {
            UI::UILayoutParams glyph;
            glyph.mode = UI::UILayoutMode::Absolute;
            glyph.offsetMin = {1, 1};
            glyph.size = {16, 16};
            more->SetLayout(glyph);
            more->SetInteractive(false);
            catalog->AddChild(std::move(more));
        }
    }
    if (catalog->GetChildren().empty())
        catalog->SetText("…");
    catalog->SetTooltip("Show or hide overlays");
    catalog->AddClass("editor-control");
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = {kCatalogButtonWidth, kToggleHeight};
    catalog->SetLayout(layout);
    catalog->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event)
                              {
        if (auto* canvas = GetCanvas())
            canvas->OpenCatalogMenu(event.position);
        event.StopPropagation(); });
    items.push_back(std::move(catalog));
    return items;
}
} // namespace NLS::Editor
