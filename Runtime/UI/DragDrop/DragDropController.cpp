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
    m_router.OnPointerMove(root, position);
    if (pointerDown && !m_pointerDown)
        m_router.OnPointerDown(root, position);
    const bool released = !pointerDown && m_pointerDown;
    if (released)
        m_router.OnPointerUp(root, position);
    m_pointerDown = pointerDown;

    if (!m_session.IsActive())
        return {};

    // Captured moves belong to the drag source. Drops use the actual hit under the pointer.
    const auto hit = ProbeTargets(root.HitTest(position), m_session.GetPayload());
    m_session.ObserveCandidate(hit.target ? hit.target : m_session.GetHoveredTarget(), hit);
    if (!released)
        return {};
    const auto& gesture = m_router.GetGesture();
    return m_session.End(hit.target, gesture.dragged && !gesture.clicked);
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
