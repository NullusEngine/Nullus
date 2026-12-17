#include "UI/Controls/SplitContainer.h"

#include "UI/Rendering/UiPaintContext.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
SplitContainer::SplitContainer(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Panel, std::move(name), nodeGuid)
{
    AddClass("split-container");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Absolute;
    SetLayout(rootLayout);

    auto first = std::make_unique<UIElement>(UIElementType::Panel, "split-first");
    auto second = std::make_unique<UIElement>(UIElementType::Panel, "split-second");
    m_first = &AddChild(std::move(first));
    m_second = &AddChild(std::move(second));
    ApplyPaneLayouts();
}

void SplitContainer::SetOrientation(const UISplitOrientation orientation)
{
    if (m_orientation == orientation)
        return;
    m_orientation = orientation;
    ApplyPaneLayouts();
    MarkLayoutDirty();
}

void SplitContainer::SetRatio(const float ratio)
{
    const float clamped = (std::clamp)(ratio, 0.1f, 0.9f);
    if (m_ratio == clamped)
        return;
    m_ratio = clamped;
    ApplyPaneLayouts();
    MarkLayoutDirty();
}

void SplitContainer::ApplyPaneLayouts()
{
    if (m_first == nullptr || m_second == nullptr)
        return;

    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = m_orientation == UISplitOrientation::Horizontal
        ? UIStackDirection::Horizontal
        : UIStackDirection::Vertical;
    rootLayout.align = UIAlign::Stretch;
    rootLayout.spacing = 2.0f;
    SetLayout(rootLayout);

    UILayoutParams firstLayout;
    firstLayout.flexGrow = m_ratio;
    m_first->SetLayout(firstLayout);

    UILayoutParams secondLayout;
    secondLayout.flexGrow = 1.0f - m_ratio;
    m_second->SetLayout(secondLayout);
}

void SplitContainer::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;
    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;
    const auto clipIndex = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());
    const auto& style = GetStyle();
    const auto colour = NLS::Maths::Color{
        style.color.r, style.color.g, style.color.b, (std::clamp)(style.color.a * style.opacity, 0.0f, 1.0f) };
    if (m_orientation == UISplitOrientation::Horizontal)
    {
        const float x = rect.x + rect.width * m_ratio;
        context.Snapshot().AddQuad(x - 1.0f, rect.y, x + 1.0f, rect.y + rect.height,
            { colour.r, colour.g, colour.b, colour.a }, clipIndex, 0u, depth);
    }
    else
    {
        const float y = rect.y + rect.height * m_ratio;
        context.Snapshot().AddQuad(rect.x, y - 1.0f, rect.x + rect.width, y + 1.0f,
            { colour.r, colour.g, colour.b, colour.a }, clipIndex, 0u, depth);
    }
}
bool SplitContainer::IsOverDivider(const NLS::Maths::Vector2 point) const
{
    const auto rect = GetLayoutRect();
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return false;
    if (m_orientation == UISplitOrientation::Horizontal)
    {
        const float x = rect.x + rect.width * m_ratio;
        return std::abs(point.x - x) <= 6.0f && point.y >= rect.y && point.y <= rect.y + rect.height;
    }
    const float y = rect.y + rect.height * m_ratio;
    return std::abs(point.y - y) <= 6.0f && point.x >= rect.x && point.x <= rect.x + rect.width;
}

void SplitContainer::OnDefaultAction(UIEvent& event)
{
    const auto rect = GetLayoutRect();
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    if (event.type == UIEventType::PointerDown && IsOverDivider(event.position))
    {
        m_dragging = true;
        event.requestPointerCapture = true;
        event.consumed = true;
        return;
    }
    if (event.type == UIEventType::PointerUp)
    {
        if (m_dragging)
            event.consumed = true;
        m_dragging = false;
        return;
    }
    if (event.type == UIEventType::PointerMove && m_dragging)
    {
        const float ratio = m_orientation == UISplitOrientation::Horizontal
            ? (event.position.x - rect.x) / rect.width
            : (event.position.y - rect.y) / rect.height;
        SetRatio(ratio);
        event.consumed = true;
    }
}
}

