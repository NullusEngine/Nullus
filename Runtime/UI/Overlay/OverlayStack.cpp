#include "UI/Overlay/OverlayStack.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
namespace
{
// A modal sits above everything, so an entry can only be hit if it is at or above
// the topmost modal. Returning that index (or "no limit") keeps the two questions
// -- "what is on top" and "what may be hit" -- answered from one place.
uint32_t EffectiveHitFloor(const std::vector<OverlayEntry>& entries, bool hasModal, uint32_t modalIndex)
{
    return hasModal ? modalIndex : 0u;
}

float RectDrift(const NLS::Maths::Rect& a, const NLS::Maths::Rect& b)
{
    // Cheap "did the anchor move away from where the overlay was placed": the
    // corner distance of the two rects'. Enough to notice a re-layout or scroll
    // that pulled the anchor out from under an open popup.
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}
} // namespace

OverlayStack::OverlayStack() = default;
OverlayStack::~OverlayStack() = default;

uint64_t OverlayStack::Push(OverlayEntry entry)
{
    if (entry.content == nullptr)
    {
        // Without a content root there is nothing to lay out or hit. Rejecting
        // here keeps every later query free of a "entry but no content" branch.
        return 0u;
    }

    entry.overlayId = m_nextId++;
    entry.stackIndex = static_cast<uint32_t>(m_entries.size());
    m_entries.push_back(entry);
    Touch();
    return entry.overlayId;
}

bool OverlayStack::Update(uint64_t overlayId, OverlayEntry entry)
{
    auto* existing = const_cast<OverlayEntry*>(Find(overlayId));
    if (existing == nullptr)
        return false;
    if (entry.content == nullptr)
        return false;

    const uint32_t stackIndex = existing->stackIndex;
    // The id and position are owned by the stack. A caller that echoes back a
    // stale copy must not be able to reorder the layer or change its identity.
    entry.overlayId = overlayId;
    entry.stackIndex = stackIndex;
    *existing = entry;
    Touch();
    return true;
}

bool OverlayStack::Pop(uint64_t overlayId, EOverlayCloseReason reason, std::vector<OverlayEntry>& removed)
{
    (void)reason; // The reason is carried by the caller; the stack only orders.

    auto it = std::find_if(m_entries.begin(), m_entries.end(),
        [overlayId](const OverlayEntry& entry) { return entry.overlayId == overlayId; });
    if (it == m_entries.end())
        return false;

    // A nested popup cannot survive its parent, so removing an entry removes
    // everything stacked above it. This is why the stack is a vector and not a
    // tree: the cascade is a suffix operation.
    const size_t firstIndex = static_cast<size_t>(std::distance(m_entries.begin(), it));
    for (size_t index = firstIndex; index < m_entries.size(); ++index)
        removed.push_back(m_entries[index]);

    m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(firstIndex), m_entries.end());
    RecomputeStackIndices();
    Touch();
    return true;
}

bool OverlayStack::RemoveSingle(uint64_t overlayId)
{
    auto it = std::find_if(m_entries.begin(), m_entries.end(),
        [overlayId](const OverlayEntry& entry) { return entry.overlayId == overlayId; });
    if (it == m_entries.end())
        return false;

    m_entries.erase(it);
    RecomputeStackIndices();
    Touch();
    return true;
}

const OverlayEntry* OverlayStack::Find(uint64_t overlayId) const
{
    for (const auto& entry : m_entries)
        if (entry.overlayId == overlayId)
            return &entry;
    return nullptr;
}

uint32_t OverlayStack::GetCount() const
{
    return static_cast<uint32_t>(m_entries.size());
}

const OverlayEntry* OverlayStack::GetByIndex(uint32_t index) const
{
    if (index >= m_entries.size())
        return nullptr;
    return &m_entries[index];
}

const OverlayEntry* OverlayStack::GetTop() const
{
    if (m_entries.empty())
        return nullptr;
    return &m_entries.back();
}

const OverlayEntry* OverlayStack::GetTopModal() const
{
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it)
        if (it->kind == EOverlayKind::Modal)
            return &(*it);
    return nullptr;
}

const OverlayEntry* OverlayStack::HitTest(NLS::Maths::Vector2 point) const
{
    // Walk from the top down: the last entry pushed wins, which is what the user
    // sees. Tooltips never match, so a tooltip following the cursor cannot eat
    // the click that should dismiss it.
    //
    // While a modal is open only overlays at or above it are reachable; a click
    // must not fall through the blocker to whatever sits underneath.
    uint32_t modalIndex = 0u;
    bool hasModal = false;
    for (uint32_t index = 0; index < m_entries.size(); ++index)
    {
        if (m_entries[index].kind == EOverlayKind::Modal)
        {
            modalIndex = index;
            hasModal = true;
        }
    }

    const uint32_t floorIndex = EffectiveHitFloor(m_entries, hasModal, modalIndex);
    for (uint32_t probe = static_cast<uint32_t>(m_entries.size()); probe > floorIndex; --probe)
    {
        const auto& entry = m_entries[probe - 1];
        if (entry.kind == EOverlayKind::Tooltip)
            continue;
        if (ContainsPoint(entry.rect, point))
            return &entry;
    }
    return nullptr;
}

const OverlayEntry* OverlayStack::RoutePointer(NLS::Maths::Vector2 point) const
{
    return HitTest(point);
}

bool OverlayStack::ConsumesPointer(NLS::Maths::Vector2 point) const
{
    // A modal blocks the whole surface, not just its own rect: that is the
    // difference between a modal and a large popup. So a modal consumes every
    // sample, while a popup consumes only the samples that land on it.
    if (HasModal())
        return true;
    return HitTest(point) != nullptr;
}

uint32_t OverlayStack::CloseOwnedBy(uint64_t ownerToken, std::vector<OverlayEntry>& removed)
{
    if (ownerToken == 0u)
        return 0u;

    std::vector<OverlayEntry> survivors;
    survivors.reserve(m_entries.size());
    uint32_t closed = 0u;
    for (const auto& entry : m_entries)
    {
        if (entry.ownerToken == ownerToken)
        {
            removed.push_back(entry);
            ++closed;
        }
        else
        {
            survivors.push_back(entry);
        }
    }

    if (closed == 0u)
        return 0u;

    m_entries = std::move(survivors);
    RecomputeStackIndices();
    Touch();
    return closed;
}

uint32_t OverlayStack::CloseDetached(float anchorDriftLimit, std::vector<OverlayEntry>& removed)
{
    std::vector<OverlayEntry> survivors;
    survivors.reserve(m_entries.size());
    uint32_t closed = 0u;
    for (auto& entry : m_entries)
    {
        // A tooltip is presentation only, so losing its anchor is not worth a
        // close cascade -- it just stops being drawn. Real popups must close, or
        // they float over content they no longer belong to.
        if (entry.kind == EOverlayKind::Tooltip)
        {
            survivors.push_back(entry);
            continue;
        }

        const bool anchorGone = !entry.anchor.IsResolvable();
        const bool anchorDrifted = anchorDriftLimit > 0.0f &&
            RectDrift(entry.anchor.current, entry.anchor.atOpen) > anchorDriftLimit;

        if (anchorGone || anchorDrifted)
        {
            removed.push_back(entry);
            ++closed;
            continue;
        }

        survivors.push_back(entry);
    }

    if (closed == 0u)
        return 0u;

    m_entries = std::move(survivors);
    RecomputeStackIndices();
    Touch();
    return closed;
}

void OverlayStack::Clear()
{
    if (m_entries.empty())
        return;
    m_entries.clear();
    Touch();
}

void OverlayStack::RecomputeStackIndices()
{
    for (uint32_t index = 0; index < m_entries.size(); ++index)
        m_entries[index].stackIndex = index;
}
} // namespace NLS::UI
