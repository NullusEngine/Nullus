#include "UI/DragDrop/DragSession.h"

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
DragSession::DragSession() {}
DragSession::~DragSession() {}

bool DragSession::Begin(DragPayload payload, UIElement* source)
{
    // One drag at a time. A second Begin while one is active is a caller bug, and
    // silently replacing the payload would turn it into a drop of the wrong value.
    if (m_active)
        return false;

    // An empty payload cannot be matched by any target, so opening a session for it
    // would just be a drag that is guaranteed to be rejected. Refusing here keeps
    // IsActive() meaning "something is being carried".
    if (payload.IsEmpty())
        return false;

    m_payload = std::move(payload);
    m_source = source;
    m_active = true;
    m_hoveredTarget = nullptr;
    m_hoveredHit = {};
    ++m_revision;
    return true;
}

void DragSession::ObserveCandidate(UIElement* candidate, const DragHit& hit)
{
    if (!m_active)
        return;

    if (hit.response == EDragTargetResponse::Rejected)
    {
        // A rejected sample only clears the memory when it is about the target that
        // was remembered. Clearing on every rejection would drop the highlight each
        // time the pointer brushed a non-accepting widget before returning to the
        // real target.
        if (m_hoveredTarget == candidate && m_hoveredTarget != nullptr)
        {
            m_hoveredTarget = nullptr;
            m_hoveredHit = {};
            ++m_revision;
        }
        return;
    }

    // A drop back onto the source is not a drop unless the caller asked for it.
    // Reordering a list onto its own row is the case this rejects.
    if (m_hoveredTarget != candidate || m_hoveredHit.insertionIndex != hit.insertionIndex)
        ++m_revision;

    m_hoveredTarget = candidate;
    m_hoveredHit = hit;
    m_hoveredHit.target = candidate;
}

DragOutcome DragSession::End(UIElement* releasedOn, bool draggedPastThreshold)
{
    DragOutcome outcome{};
    if (!m_active)
        return outcome;

    outcome.payload = m_payload;
    outcome.source = m_source;

    // A release that never travelled past the threshold is a click, not a drag. The
    // router already decides this, so the session takes its answer rather than
    // re-measuring distance and disagreeing with it at the margin.
    if (!draggedPastThreshold)
    {
        outcome.result = EDragResult::CancelledByThreshold;
        Reset();
        return outcome;
    }

    // Released outside the tree, or onto something that never accepted: rejected.
    // Both are "no drop happened", but keeping them apart lets a host animate the
    // payload back only when it actually left the source.
    if (releasedOn == nullptr || m_hoveredTarget == nullptr || releasedOn != m_hoveredTarget)
    {
        outcome.result = EDragResult::Rejected;
        outcome.target = m_hoveredTarget;
        Reset();
        return outcome;
    }

    outcome.result = EDragResult::Dropped;
    outcome.target = m_hoveredTarget;
    outcome.insertionIndex = m_hoveredHit.response == EDragTargetResponse::AcceptedAtPosition
        ? m_hoveredHit.insertionIndex
        : -1;
    Reset();
    return outcome;
}

void DragSession::Cancel()
{
    if (!m_active)
        return;
    Reset();
}

void DragSession::Reset()
{
    m_active = false;
    m_payload = DragPayload{};
    m_source = nullptr;
    m_hoveredTarget = nullptr;
    m_hoveredHit = {};
    ++m_revision;
}
} // namespace NLS::UI
