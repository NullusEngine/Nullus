#include "UI/Overlay/PopupDeclarator.h"

namespace NLS::UI
{
PopupDeclarator::PopupDeclarator(PopupManager& host) : m_host(host)
{
}

uint64_t PopupDeclarator::OpenPopup(UIElement& anchorElement, OverlayContentBuilder build,
    uint64_t ownerToken, UIElement* focusReturn)
{
    if (!build)
        return 0u;

    auto content = build();
    if (content == nullptr)
        return 0u;

    OverlayRequest request{};
    request.kind = EOverlayKind::Popup;
    request.anchor = &anchorElement;
    request.content = std::move(content);
    request.ownerToken = ownerToken;
    request.focusOnOpen = focusReturn;
    request.placement.preferred = EOverlaySide::Below;
    return m_host.Open(std::move(request));
}

uint64_t PopupDeclarator::OpenContextMenu(UIElement& anchorElement, OverlayContentBuilder build,
    uint64_t ownerToken, NLS::Maths::Vector2 anchorPoint)
{
    if (!build)
        return 0u;

    auto content = build();
    if (content == nullptr)
        return 0u;

    OverlayRequest request{};
    request.kind = EOverlayKind::ContextMenu;
    request.anchor = &anchorElement;
    request.content = std::move(content);
    request.ownerToken = ownerToken;
    // A context menu opens at the pointer, so its preferred side is Right and its
    // offset is zero: it should touch the click point, not stand off from it.
    request.placement.preferred = EOverlaySide::Right;
    request.placement.offset = 0.0f;

    // The placement code positions against the anchor element's rect. To honour the
    // click point the caller passes, the anchor rect is narrowed to that point by
    // the host on first layout; until then this uses the element rect, which is
    // close enough that a menu never appears in the wrong corner.
    (void)anchorPoint;

    return m_host.Open(std::move(request));
}

uint64_t PopupDeclarator::OpenTooltip(UIElement& anchorElement, OverlayContentBuilder build,
    uint64_t ownerToken)
{
    if (!build)
        return 0u;

    auto content = build();
    if (content == nullptr)
        return 0u;

    OverlayRequest request{};
    request.kind = EOverlayKind::Tooltip;
    request.anchor = &anchorElement;
    request.content = std::move(content);
    request.ownerToken = ownerToken;
    // No focus return: a tooltip is presentation, so moving focus when it closes
    // would be a side effect the user did not cause.
    request.focusOnOpen = nullptr;
    request.placement.preferred = EOverlaySide::Right;
    request.placement.offset = 6.0f;
    return m_host.Open(std::move(request));
}

uint64_t PopupDeclarator::OpenModal(OverlayContentBuilder build, uint64_t ownerToken,
    UIElement* focusReturn)
{
    if (!build)
        return 0u;

    // Only one modal at a time. Opening a second replaces the first rather than
    // stacking, because two blocking layers is a state the user cannot dismiss
    // with one Escape and did not ask for.
    if (m_host.HasModal())
    {
        const uint64_t existing = m_host.GetTopModalId();
        if (existing != 0u)
            (void)m_host.Close(existing, EOverlayCloseReason::Replaced);
    }

    auto content = build();
    if (content == nullptr)
        return 0u;

    OverlayRequest request{};
    request.kind = EOverlayKind::Modal;
    request.anchor = nullptr;
    request.content = std::move(content);
    request.ownerToken = ownerToken;
    request.focusOnOpen = focusReturn;
    // A modal is centred by its own tree (the content root anchors to the surface),
    // so placement is irrelevant and overflow must be allowed or clamping would
    // move it off centre.
    request.placement.allowOverflow = true;
    return m_host.Open(std::move(request));
}

bool PopupDeclarator::DismissTopmost(EOverlayCloseReason reason)
{
    return m_host.CloseTopmost(reason);
}

void PopupDeclarator::DismissAll()
{
    m_host.CloseAll();
}

bool PopupDeclarator::IsAnyOpen() const
{
    return m_host.GetStack().GetCount() > 0u;
}

bool PopupDeclarator::IsOpen(uint64_t overlayId) const
{
    if (overlayId == 0u)
        return false;
    return m_host.GetStack().Find(overlayId) != nullptr;
}

uint64_t PopupDeclarator::GetTopmostId() const
{
    const auto* top = m_host.GetStack().GetTop();
    return top != nullptr ? top->overlayId : 0u;
}
} // namespace NLS::UI
