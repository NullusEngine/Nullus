#include "UI/DragDrop/DragDropController.h"

#include "UI/Core/UIElement.h"

#include <algorithm>
#include <unordered_set>
#include <vector>

namespace NLS::UI
{
DragDropController::DragDropController() {}
DragDropController::~DragDropController() {}


void DragDropController::RegisterTarget(UIElement* element, DragTargetRules rules, DragTargetProbe probe)
{
    if (element == nullptr || !probe)
        return;

    // Replace rather than append: a panel that rebuilds its rows each frame registers
    // them again, and appending would grow the list for every frame it lives.
    for (auto& existing : m_targets)
    {
        if (existing.element == element)
        {
            existing.rules = std::move(rules);
            existing.probe = std::move(probe);
            return;
        }
    }

    m_targets.push_back({ element, std::move(rules), std::move(probe) });
}

void DragDropController::UnregisterTarget(UIElement* element)
{
    if (element == nullptr)
        return;

    auto removed = std::remove_if(m_targets.begin(), m_targets.end(),
        [element](const DragTargetRegistration& registration) { return registration.element == element; });
    m_targets.erase(removed, m_targets.end());

    // A session that remembered this element as its hover would otherwise deliver a
    // drop to something the host has already destroyed.
    if (m_session.GetHoveredTarget() == element)
        m_session.ObserveCandidate(element, DragHit{});
}

void DragDropController::ClearTargets()
{
    m_targets.clear();
    if (m_session.IsActive())
        CancelDrag();
}

void DragDropController::PruneUnreachableTargets(UIElement& root)
{
    // Collect the elements reachable from the root, then drop everything else.
    //
    // Pointer identity rather than UIElement::GetIdentity(): that member defaults to
    // zero and is only set when a host assigns it, so unrelated elements routinely
    // report the same value and a "keep" test based on it would keep everything.
    std::unordered_set<UIElement*> reachable;
    reachable.reserve(64);

    // Iterative walk: a tree can be deep and this runs per panel rebuild.
    std::vector<UIElement*> stack;
    stack.push_back(&root);
    while (!stack.empty())
    {
        UIElement* current = stack.back();
        stack.pop_back();
        if (current == nullptr)
            continue;
        reachable.insert(current);
        for (const auto& child : current->GetChildren())
            stack.push_back(child.get());
    }

    auto removed = std::remove_if(m_targets.begin(), m_targets.end(),
        [&reachable](const DragTargetRegistration& registration)
        {
            return registration.element == nullptr ||
                reachable.find(registration.element) == reachable.end();
        });
    m_targets.erase(removed, m_targets.end());
}

bool DragDropController::IsTargetRegistered(UIElement* element) const
{
    return FindTarget(element) != nullptr;
}

bool DragDropController::BeginDrag(DragPayload payload, UIElement* source)
{
    return m_session.Begin(std::move(payload), source);
}

DragOutcome DragDropController::Tick(UIElement& root, NLS::Maths::Vector2 position, bool pointerDown)
{
    // Routed first: the router owns the press/release state machine and the drag
    // threshold, so the session has to read its verdict rather than sample again.
    const PointerOutcome routed = m_router.OnPointerMove(root, position);
    if (pointerDown)
        m_router.OnPointerDown(root, position);
    else if (m_wasDragging || m_router.GetPressed() == nullptr)
        m_router.OnPointerUp(root, position);

    const PointerGesture& gesture = m_router.GetGesture();

    // A pending session that the router says never travelled is a click that started
    // as a drag. Close it as cancelled so the host is told, rather than leaving the
    // session open across a click.
    if (m_session.IsActive() && !pointerDown && gesture.clicked)
    {
        DragOutcome outcome = m_session.End(gesture.released, false);
        m_wasDragging = false;
        return outcome;
    }

    // While a drag is in flight, feed the pointer's element to the targets so the
    // highlight follows what is actually under the cursor. Doing this only at release
    // would mean the drop target was never observed and every drop looked rejected.
    if (m_session.IsActive())
    {
        if (UIElement* hovered = m_router.GetHovered())
        {
            DragHit hit = ProbeTargets(hovered, m_session.GetPayload());
            m_session.ObserveCandidate(hit.target, hit);
        }

        if (!pointerDown && gesture.dragged)
        {
            DragOutcome outcome = m_session.End(gesture.released, gesture.dragged);
            m_wasDragging = false;
            return outcome;
        }

        m_wasDragging = true;
        return DragOutcome{};
    }

    // No session: report a drop when the router saw one, so a host that started the
    // drag through BeginDrag still learns the outcome from the same call.
    if (gesture.dropped && m_wasDragging)
    {
        m_wasDragging = false;
        return DragOutcome{};
    }

    return DragOutcome{};
}

void DragDropController::CancelDrag()
{
    m_session.Cancel();
}

const DragTargetRegistration* DragDropController::FindTarget(UIElement* element) const
{
    for (const auto& registration : m_targets)
        if (registration.element == element)
            return &registration;
    return nullptr;
}

DragHit DragDropController::ProbeTargets(UIElement* hovered, const DragPayload& payload) const
{
    if (hovered == nullptr)
        return DragHit{};

    // Walk from the leaf upward. The nearest registered ancestor answers first, which
    // is what makes a row inside a list win over the list itself: the user choosing
    // an insertion point means the row, not the container.
    for (UIElement* current = hovered; current != nullptr; current = current->GetParent())
    {
        const auto* registration = FindTarget(current);
        if (registration == nullptr)
            continue;

        // The type check happens before the probe, so a target is never asked about a
        // payload it does not want. That keeps the probe a single question -- "where
        // would this land" -- rather than repeating the tag match.
        if (!registration->rules.Accepts(payload.type))
            continue;

        DragHit hit = registration->probe(*current, payload);
        hit.target = current;

        // A rejected probe on a registered target means "I take this type but not
        // here"; keep walking so a parent gets its chance. An accepted one wins.
        if (hit.response != EDragTargetResponse::Rejected)
            return hit;
    }

    return DragHit{};
}
} // namespace NLS::UI
