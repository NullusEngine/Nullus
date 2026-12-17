#include "UI/Controls/Popup.h"

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
Popup::Popup() = default;
Popup::~Popup() = default;

void Popup::Synchronize(const PopupOptions& options)
{
    m_options = options;

    // An open popup is not closed by new options. The place a popup is anchored to can change under it -- a row
    // that scrolled, a field that moved -- and taking that as a close would dismiss the popup whenever the
    // underlying panel rebuilt, which for most panels is every frame.
}

ControlResult Popup::Open(std::unique_ptr<UIElement> content, PopupManager& manager, const uint64_t ownerToken)
{
    ControlResult result{};

    // Opening an already-open popup must not produce a second overlay. The caller is saying "show this", and it is
    // already showing; the content is left as it is rather than replaced, because a caller that wanted the new
    // content would have called ReplaceContent.
    if (m_open)
        return result;

    OverlayRequest request;
    request.kind = EOverlayKind::Popup;
    request.anchor = m_options.anchor;
    request.content = std::move(content);
    request.ownerToken = ownerToken;
    request.placement = m_options.placement;
    // Focus returns to the anchor when the popup closes, which is what keeps a keyboard user from being stranded
    // after dismissing a menu.
    request.focusOnOpen = m_options.takeFocus ? m_options.anchor : nullptr;

    const uint64_t overlayId = manager.Open(std::move(request));
    if (overlayId == 0u)
        return result;

    m_overlayId = overlayId;
    m_open = true;

    result.started = true;
    result.changed = true;
    result.active = true;
    return result;
}

ControlResult Popup::ReplaceContent(std::unique_ptr<UIElement> content, PopupManager& manager)
{
    ControlResult result{};

    if (!m_open || m_overlayId == 0u)
        return result;

    if (!manager.ReplaceContent(m_overlayId, std::move(content)))
        return result;

    result.changed = true;
    result.active = true;
    return result;
}

ControlResult Popup::Close(PopupManager& manager, const EOverlayCloseReason reason)
{
    ControlResult result{};

    if (!m_open || m_overlayId == 0u)
        return result;

    // The manager owns the overlay tree; this only forgets the id. The closed count is deliberately not read here:
    // whether the manager closed one or many is not this popup's question, and a popup is closed either way.
    (void)manager.Close(m_overlayId, reason);

    m_open = false;
    m_overlayId = 0u;

    result.changed = true;
    result.active = true;
    result.completed = true;
    return result;
}

ControlResult Popup::OnOutsideClick(PopupManager& manager)
{
    // A popup the host marked as sticky ignores clicks outside it. Returning nothing rather than closing is the
    // point: a caller that routes every click must not be able to dismiss a popup the host said should stay.
    if (!m_open || !m_options.closeOnOutsideClick)
        return {};

    return Close(manager, EOverlayCloseReason::DismissedByClick);
}

ControlResult Popup::OnEscape(PopupManager& manager)
{
    if (m_open && m_options.closeOnEscape)
        return Close(manager, EOverlayCloseReason::DismissedByEscape);

    return {};
}

void Popup::OnOverlayClosed()
{
    // Something else closed the overlay -- an anchor that was destroyed, an owner token that went away. The popup
    // must not keep claiming to be open, or the next Open would be refused as an already-open popup and the overlay
    // would never come back.
    m_open = false;
    m_overlayId = 0u;
}
} // namespace NLS::UI
