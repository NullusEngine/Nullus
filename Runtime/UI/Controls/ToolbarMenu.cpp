#include "UI/Controls/ToolbarMenu.h"

#include "UI/Controls/DisclosureArrow.h"
#include "UI/Rendering/UiPaintContext.h"

#include <algorithm>
#include <array>

namespace NLS::UI
{
ToolbarMenu::ToolbarMenu(std::string name, const NLS::Guid nodeGuid)
    : ToolbarButton(std::move(name), nodeGuid)
{
}

void ToolbarMenu::Synchronize(const ToolbarMenu& source)
{
    if (this == &source)
        return;
    m_manager = source.m_manager;
    m_menuBuilder = source.m_menuBuilder;
    m_ownerToken = source.m_ownerToken;
}

void ToolbarMenu::ToggleMenu()
{
    if (m_manager == nullptr || !m_menuBuilder)
        return;
    if (m_popup.IsOpen())
        (void)m_popup.Close(*m_manager);
    else
        (void)m_popup.Open(m_menuBuilder(), *m_manager, m_ownerToken);
}

NLS::Maths::Vector2 ToolbarMenu::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
{
    auto size = ToolbarButton::MeasureContent(availableContentSize);
    // Room for the arrow at the right edge, beside whatever icon and label the button carries.
    size.x += 14.0f;
    return size;
}

void ToolbarMenu::OnPaint(UiPaintContext& context) const
{
    ToolbarButton::OnPaint(context);
    if (!context.IsValid())
        return;

    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;
    const auto& colour = GetStyle().color;
    const float opacity = (std::clamp)(GetStyle().opacity, 0.0f, 1.0f);
    const std::array<float, 4> arrowColour{ colour.r, colour.g, colour.b, colour.a * opacity * 0.8f };
    DrawDisclosureArrow(
        context.Snapshot(),
        { rect.x + rect.width - 13.0f, rect.y + (rect.height - 8.0f) * 0.5f, 8.0f, 8.0f },
        m_popup.IsOpen() ? DisclosureArrowDirection::Up : DisclosureArrowDirection::Down,
        arrowColour,
        context.GetClipIndex(),
        static_cast<uint64_t>(context.GetDepth()) + 2u);
}

void ToolbarMenu::OnDefaultAction(UIEvent& event)
{
    if ((event.type == UIEventType::Click || event.type == UIEventType::Submit) &&
        m_manager != nullptr && m_menuBuilder)
    {
        ToggleMenu();
    }
    Button::OnDefaultAction(event);
}
}
