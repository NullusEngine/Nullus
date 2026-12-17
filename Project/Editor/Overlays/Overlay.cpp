#include "Overlays/Overlay.h"

#include <algorithm>

namespace NLS::Editor
{
std::unique_ptr<UI::UIElement> Overlay::CreatePanelContent(const OverlayFrame& frame)
{
    return BuildToolbar(frame, GetToolbarAxis());
}

std::unique_ptr<UI::UIElement> Overlay::BuildToolbar(const OverlayFrame& frame, OverlayToolbarAxis axis)
{
    if (axis == OverlayToolbarAxis::None)
        return {};
    auto items = CreateToolbarItems(frame);
    if (items.empty())
        return {};

    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "editor-overlay/" + m_descriptor.id + "/toolbar");
    root->SetInteractive(false);
    const bool horizontal = axis == OverlayToolbarAxis::Horizontal;
    constexpr float padding = 1.0f;
    float cursor = padding;
    float cross = 0.0f;
    for (auto& item : items)
    {
        if (!item)
            continue;
        auto layout = item->GetLayout();
        layout.mode = UI::UILayoutMode::Absolute;
        layout.positionType = UI::UIPositionType::Absolute;
        if (!horizontal && item->HasClass("editor-menu-separator"))
            std::swap(layout.size.x, layout.size.y);
        if (!horizontal && frame.content.width > padding * 2)
            layout.size.x = (std::min)(layout.size.x, frame.content.width - padding * 2);
        layout.offsetMin = horizontal ? Maths::Vector2{cursor, padding} : Maths::Vector2{padding, cursor};
        cursor += (horizontal ? layout.size.x : layout.size.y) + padding;
        cross = (std::max)(cross, horizontal ? layout.size.y : layout.size.x);
        item->SetLayout(layout);
        root->AddChild(std::move(item));
    }
    if (!horizontal)
    {
        for (const auto& item : root->GetChildren())
        {
            auto child = item->GetLayout();
            if (child.size.x >= cross)
                continue;
            child.offsetMin.x = padding + (cross - child.size.x) * 0.5f;
            item->SetLayout(child);
        }
    }

    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = horizontal ? Maths::Vector2{cursor, cross + padding * 2} : Maths::Vector2{cross + padding * 2, cursor};
    root->SetLayout(layout);
    return root;
}

SceneViewOverlayDock OverlayDockFromAttribute(const int dockZone)
{
    // DockZone order.
    switch (dockZone)
    {
        case 0:
            return SceneViewOverlayDock::LeftToolbar;
        case 1:
            return SceneViewOverlayDock::RightToolbar;
        case 2:
            return SceneViewOverlayDock::TopToolbar;
        case 3:
            return SceneViewOverlayDock::BottomToolbar;
        case 4:
            return SceneViewOverlayDock::LeftColumn;
        case 5:
            return SceneViewOverlayDock::RightColumn;
        case 6:
            return SceneViewOverlayDock::Floating;
        case 7:
            return SceneViewOverlayDock::LeftDynamicPanel;
        case 8:
            return SceneViewOverlayDock::RightDynamicPanel;
        default:
            break;
    }
    return SceneViewOverlayDock::Floating;
}

SceneViewOverlayLayoutMode OverlayLayoutFromAttribute(const int layout)
{
    switch (layout)
    {
        case 1:
            return SceneViewOverlayLayoutMode::HorizontalToolbar;
        case 2:
            return SceneViewOverlayLayoutMode::VerticalToolbar;
        case 4:
            return SceneViewOverlayLayoutMode::Panel;
        default:
            break;
    }
    return SceneViewOverlayLayoutMode::Panel;
}

OverlayDescriptor MakeOverlayDescriptor(const NLS::meta::OverlayAttribute* attribute,
                                        OverlayDescriptor overlaySpecific)
{
    if (attribute == nullptr)
    {
        if (overlaySpecific.displayName.empty())
            overlaySpecific.displayName = overlaySpecific.id;
        return overlaySpecific;
    }

    if (!attribute->Id().empty())
        overlaySpecific.id = attribute->Id();
    if (!attribute->DisplayName().empty())
        overlaySpecific.displayName = attribute->DisplayName();
    if (!attribute->UssName().empty())
        overlaySpecific.ussName = attribute->UssName();
    if (overlaySpecific.displayName.empty())
        overlaySpecific.displayName = overlaySpecific.id;

    overlaySpecific.defaultDock = OverlayDockFromAttribute(attribute->DefaultDockZone());
    overlaySpecific.layout = OverlayLayoutFromAttribute(attribute->DefaultLayout());
    overlaySpecific.defaultSection = attribute->DefaultDockPosition() == 1 ? SceneViewOverlaySection::After : SceneViewOverlaySection::Before;
    overlaySpecific.defaultDockIndex = attribute->HasDockIndex() ? (std::max)(0, attribute->DefaultDockIndex()) : -1;
    overlaySpecific.defaultDisplay = attribute->DefaultDisplay();

    if (attribute->HasDefaultSize())
        overlaySpecific.preferredSize = {attribute->DefaultWidth(), attribute->DefaultHeight()};
    if (attribute->HasMinSize())
        overlaySpecific.minSize = {attribute->MinWidth(), attribute->MinHeight()};
    if (attribute->HasMaxSize())
        overlaySpecific.maxSize = {attribute->MaxWidth(), attribute->MaxHeight()};
    // Resizing is exposed when the attribute constrains at least one axis.
    if (attribute->HasMinSize() || attribute->HasMaxSize())
    {
        const bool widthResizable = overlaySpecific.minSize.x + 0.5f < overlaySpecific.maxSize.x;
        const bool heightResizable = overlaySpecific.minSize.y + 0.5f < overlaySpecific.maxSize.y;
        overlaySpecific.resizable = overlaySpecific.resizable || widthResizable || heightResizable;
    }

    overlaySpecific.menuPriority = attribute->Priority();
    overlaySpecific.menuGroup = attribute->Group();
    return overlaySpecific;
}
} // namespace NLS::Editor
