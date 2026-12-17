#include "UI/Overlay/PopupManager.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
namespace
{
// Picks the placement side that fits. Preferred first; if the overlay does not fit
// below, try above, then the other axis. Returns the side actually used and writes
// the rect into `outRect`.
EOverlaySide ResolveSide(const OverlayPlacement& placement, const NLS::Maths::Rect& anchor,
    float overlayWidth, float overlayHeight, NLS::Maths::Vector2 surfaceSize, NLS::Maths::Rect& outRect)
{
    auto fits = [&](EOverlaySide side) -> bool
    {
        const float margin = placement.surfaceMargin;
        switch (side)
        {
        case EOverlaySide::Below:
            return anchor.y + anchor.height + placement.offset + overlayHeight <= surfaceSize.y - margin;
        case EOverlaySide::Above:
            return anchor.y - placement.offset - overlayHeight >= margin;
        case EOverlaySide::Right:
            return anchor.x + anchor.width + placement.offset + overlayWidth <= surfaceSize.x - margin;
        case EOverlaySide::Left:
            return anchor.x - placement.offset - overlayWidth >= margin;
        }
        return false;
    };

    auto place = [&](EOverlaySide side)
    {
        switch (side)
        {
        case EOverlaySide::Below:
            outRect = { anchor.x, anchor.y + anchor.height + placement.offset, overlayWidth, overlayHeight };
            break;
        case EOverlaySide::Above:
            outRect = { anchor.x, anchor.y - placement.offset - overlayHeight, overlayWidth, overlayHeight };
            break;
        case EOverlaySide::Right:
            outRect = { anchor.x + anchor.width + placement.offset, anchor.y, overlayWidth, overlayHeight };
            break;
        case EOverlaySide::Left:
            outRect = { anchor.x - placement.offset - overlayWidth, anchor.y, overlayWidth, overlayHeight };
            break;
        }
    };

    if (fits(placement.preferred))
    {
        place(placement.preferred);
        return placement.preferred;
    }

    // Try the opposite side on the same axis first: a popup near the bottom edge
    // should open upward before it considers moving sideways.
    const EOverlaySide opposite =
        placement.preferred == EOverlaySide::Below ? EOverlaySide::Above :
        placement.preferred == EOverlaySide::Above ? EOverlaySide::Below :
        placement.preferred == EOverlaySide::Right ? EOverlaySide::Left : EOverlaySide::Right;

    if (fits(opposite))
    {
        place(opposite);
        return opposite;
    }

    // Neither side fits. When overflow is allowed, keep the preferred side and let
    // the host clamp it; otherwise fall back to the preferred side anyway, because
    // a popup that moved somewhere the caller did not ask for is harder to
    // understand than one that is slightly clipped.
    place(placement.preferred);
    return placement.preferred;
}

void ClampToSurface(NLS::Maths::Rect& rect, NLS::Maths::Vector2 surfaceSize, float margin)
{
    rect.x = std::min(std::max(rect.x, margin), std::max(margin, surfaceSize.x - rect.width - margin));
    rect.y = std::min(std::max(rect.y, margin), std::max(margin, surfaceSize.y - rect.height - margin));
}
} // namespace

PopupManager::PopupManager() = default;
PopupManager::~PopupManager() = default;

uint64_t PopupManager::Open(OverlayRequest request)
{
    if (request.content == nullptr)
        return 0u;

    // An overlay without an anchor cannot be placed or closed on anchor loss, so
    // it is anchored to a zero rect at the surface origin instead. That keeps the
    // entry well-formed rather than making every later query handle a null anchor.
    OverlayAnchor anchor{};
    anchor.element = request.anchor;
    anchor.generation = request.anchor != nullptr ? request.anchor->GetGeneration() : 1u;

    OpenOverlay overlay;
    overlay.placement = request.placement;
    overlay.focusReturn = request.focusOnOpen;
    overlay.focusReturnGeneration = request.focusOnOpen != nullptr ? request.focusOnOpen->GetGeneration() : 0u;
    overlay.panel = std::make_unique<VisualPanel>();
    overlay.panel->SetRoot(std::move(request.content));

    OverlayEntry entry{};
    entry.kind = request.kind;
    entry.anchor = anchor;
    entry.content = overlay.panel->GetRoot();
    entry.ownerToken = request.ownerToken;

    const uint64_t id = m_stack.Push(entry);
    if (id == 0u)
        return 0u;

    overlay.entry = m_stack.Find(id) != nullptr ? *m_stack.Find(id) : entry;
    overlay.entry.overlayId = id;
    m_open.push_back(std::move(overlay));
    ++m_revision;
    return id;
}

bool PopupManager::ReplaceContent(uint64_t overlayId, std::unique_ptr<UIElement> content)
{
    if (content == nullptr)
        return false;

    auto* open = FindOpen(overlayId);
    if (open == nullptr || open->panel == nullptr)
        return false;

    open->panel->SetRoot(std::move(content));
    open->entry.content = open->panel->GetRoot();
    (void)m_stack.Update(overlayId, open->entry);
    ++m_revision;
    return true;
}

uint32_t PopupManager::Close(uint64_t overlayId, EOverlayCloseReason reason)
{
    std::vector<OverlayEntry> removed;
    if (!m_stack.Pop(overlayId, reason, removed))
        return 0u;

    // The stack removed the entry and everything above it, so the open records for
    // those ids must go too. Matching by id rather than by position keeps this
    // correct even if the two containers ever drift in order.
    for (const auto& entry : removed)
    {
        m_open.erase(std::remove_if(m_open.begin(), m_open.end(),
            [id = entry.overlayId](const OpenOverlay& overlay) { return overlay.entry.overlayId == id; }),
            m_open.end());
    }

    ++m_revision;
    return static_cast<uint32_t>(removed.size());
}

bool PopupManager::CloseTopmost(EOverlayCloseReason reason)
{
    // Walk down from the top for the first non-tooltip: Escape and an outside
    // click should dismiss something the user opened, not the tooltip that
    // happens to be following the cursor.
    for (uint32_t probe = m_stack.GetCount(); probe > 0u; --probe)
    {
        const auto* entry = m_stack.GetByIndex(probe - 1u);
        if (entry == nullptr)
            continue;
        if (entry->kind == EOverlayKind::Tooltip)
            continue;
        // Close this entry but keep any tooltip stacked above it: a tooltip is not a
        // child of the popup beneath it, so Pop's parent/child cascade is the wrong
        // rule here. Dismissing means "the thing the user opened is gone".
        return CloseSingleKeepingTooltips(entry->overlayId, reason);
    }
    return false;
}

bool PopupManager::CloseSingleKeepingTooltips(uint64_t overlayId, EOverlayCloseReason reason)
{
    (void)reason;
    auto* open = FindOpen(overlayId);
    if (open == nullptr)
        return false;

    // Remove exactly one entry, not the suffix above it: a tooltip stacked higher is
    // a separate overlay with its own lifecycle, not a child of this popup.
    if (!m_stack.RemoveSingle(overlayId))
        return false;

    m_open.erase(std::remove_if(m_open.begin(), m_open.end(),
        [id = overlayId](const OpenOverlay& overlay) { return overlay.entry.overlayId == id; }),
        m_open.end());
    ++m_revision;
    return true;
}

uint32_t PopupManager::CloseOwnedBy(uint64_t ownerToken)
{
    std::vector<OverlayEntry> removed;
    const uint32_t closed = m_stack.CloseOwnedBy(ownerToken, removed);
    if (closed == 0u)
        return 0u;

    for (const auto& entry : removed)
    {
        m_open.erase(std::remove_if(m_open.begin(), m_open.end(),
            [id = entry.overlayId](const OpenOverlay& overlay) { return overlay.entry.overlayId == id; }),
            m_open.end());
    }

    ++m_revision;
    return closed;
}

void PopupManager::CloseAll()
{
    m_open.clear();
    m_stack.Clear();
    ++m_revision;
}

void PopupManager::TickAnchors(const OverlayFrame& frame)
{
    // Refresh each anchor's current rect before the drift check, so the check
    // compares this frame's layout against the layout captured at open time.
    for (auto& overlay : m_open)
    {
        RefreshAnchor(overlay);
        overlay.entry.anchor.current = overlay.entry.anchor.current;
    }

    std::vector<OverlayEntry> removed;
    // A popup whose anchor scrolled out of its host should close rather than
    // float over unrelated content. The limit is generous because anchors move
    // during scroll within one frame legitimately.
    const uint32_t closed = m_stack.CloseDetached(frame.surfaceSize.x * 0.5f + frame.surfaceSize.y * 0.5f, removed);
    if (closed == 0u)
        return;

    for (const auto& entry : removed)
    {
        m_open.erase(std::remove_if(m_open.begin(), m_open.end(),
            [id = entry.overlayId](const OpenOverlay& overlay) { return overlay.entry.overlayId == id; }),
            m_open.end());
    }
    ++m_revision;
}

bool PopupManager::BuildFrame(const OverlayFrame& frame, UIDrawSnapshot& snapshot)
{
    if (m_open.empty())
        return false;

    // Painted bottom-to-top so the later overlays land above the earlier ones,
    // matching the stack's ordering. Appending in the reverse order would make the
    // topmost overlay paint first and be covered by everything after it.
    bool drewAnything = false;
    for (uint32_t index = 0; index < m_stack.GetCount(); ++index)
    {
        const auto* entry = m_stack.GetByIndex(index);
        if (entry == nullptr)
            continue;

        auto* open = FindOpen(entry->overlayId);
        if (open == nullptr || open->panel == nullptr)
            continue;

        NLS::Maths::Rect rect{};
        if (entry->anchor.element != nullptr && entry->anchor.IsResolvable())
        {
            rect = ResolvePlacement(*open, frame);
        }
        else
        {
            // Anchorless overlays keep the rect the host assigned last frame; on
            // the first frame that is the surface origin.
            rect = open->entry.rect;
        }

        PanelSettings settings{};
        settings.width = rect.width;
        settings.height = rect.height;
        settings.dpiScale = frame.dpiScale;
        settings.frameId = frame.frameId;
        open->panel->SetSettings(settings);

        if (!open->panel->BuildFrame(snapshot))
            continue;

        open->entry.rect = rect;
        (void)m_stack.Update(entry->overlayId, open->entry);
        drewAnything = true;
    }

    if (drewAnything)
        ++m_revision;
    return drewAnything;
}

uint64_t PopupManager::GetTopModalId() const
{
    const auto* modal = m_stack.GetTopModal();
    return modal != nullptr ? modal->overlayId : 0u;
}

bool PopupManager::ConsumesPointer(NLS::Maths::Vector2 point) const
{
    // A modal blocks the whole surface, so the question is not "did the point hit
    // the modal" but "is a modal open at all". Popups consume only where they are.
    if (m_stack.HasModal())
        return true;
    return m_stack.HitTest(point) != nullptr;
}

uint64_t PopupManager::HitTestOverlay(NLS::Maths::Vector2 point) const
{
    const auto* entry = m_stack.HitTest(point);
    return entry != nullptr ? entry->overlayId : 0u;
}

UIElement* PopupManager::ResolveFocusReturn(uint64_t overlayId) const
{
    const auto* open = FindOpen(overlayId);
    if (open == nullptr || open->focusReturn == nullptr)
        return nullptr;
    // Generation-checked on purpose: a widget torn down while the overlay was open
    // must not receive focus back, because the element now living in that slot is
    // a different widget.
    if (open->focusReturn->GetGeneration() != open->focusReturnGeneration)
        return nullptr;
    return open->focusReturn;
}

std::optional<NLS::Maths::Rect> PopupManager::GetOverlayRect(uint64_t overlayId) const
{
    const auto* entry = m_stack.Find(overlayId);
    if (entry == nullptr)
        return std::nullopt;
    return entry->rect;
}

PopupManager::OpenOverlay* PopupManager::FindOpen(uint64_t overlayId)
{
    for (auto& overlay : m_open)
        if (overlay.entry.overlayId == overlayId)
            return &overlay;
    return nullptr;
}

const PopupManager::OpenOverlay* PopupManager::FindOpen(uint64_t overlayId) const
{
    for (const auto& overlay : m_open)
        if (overlay.entry.overlayId == overlayId)
            return &overlay;
    return nullptr;
}

NLS::Maths::Rect PopupManager::ResolvePlacement(const OpenOverlay& overlay, const OverlayFrame& frame) const
{
    const NLS::Maths::Rect anchor = overlay.entry.anchor.current;

    // The overlay sizes itself: a popup that had to be told its size would need the
    // caller to measure content it does not own. Ask the panel to lay out and read
    // back what it produced.
    PanelSettings settings{};
    settings.width = frame.surfaceSize.x;
    settings.height = frame.surfaceSize.y;
    settings.dpiScale = frame.dpiScale;
    settings.frameId = frame.frameId;

    // Measure with the surface extent so Yoga can resolve a natural size, then use
    // the root's own reported size when the tree has one.
    auto* panel = const_cast<VisualPanel*>(overlay.panel.get());
    panel->SetSettings(settings);

    float overlayWidth = anchor.width;
    float overlayHeight = anchor.height;
    if (panel->GetRoot() != nullptr)
    {
        const NLS::Maths::Rect rootRect = panel->GetRoot()->GetLayoutRect();
        if (rootRect.width > 0.0f)
            overlayWidth = rootRect.width;
        if (rootRect.height > 0.0f)
            overlayHeight = rootRect.height;
    }

    NLS::Maths::Rect rect{};
    ResolveSide(overlay.placement, anchor, overlayWidth, overlayHeight, frame.surfaceSize, rect);
    if (!overlay.placement.allowOverflow)
        ClampToSurface(rect, frame.surfaceSize, overlay.placement.surfaceMargin);
    return rect;
}

void PopupManager::RefreshAnchor(OpenOverlay& overlay)
{
    auto& anchor = overlay.entry.anchor;
    if (anchor.element == nullptr)
        return;
    // A stale handle leaves `current` untouched so CloseDetached sees the drift.
    // Reading rects off a destroyed element is exactly the crash this avoids.
    if (!anchor.IsResolvable())
        return;
    anchor.current = anchor.element->GetLayoutRect();
}
} // namespace NLS::UI
