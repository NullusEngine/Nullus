#pragma once

#include "UI/Events/PointerRouter.h"
#include "UI/DragDrop/DragSession.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace NLS::UI
{
// What a host's target does when the pointer is over it. Returning a hit is the
// target's whole job: deciding whether the tag matches and where a drop would land.
//
// A callback rather than an interface because targets are usually values the panel
// already built (a row, a slot, a tree node) and giving each one a virtual base class
// would add an allocation per row to answer a question asked once per frame.
using DragTargetProbe = std::function<DragHit(UIElement& target, const DragPayload& payload)>;

// A registered target: which element, under what rules, and who answers.
struct DragTargetRegistration
{
    UIElement* element = nullptr;
    DragTargetRules rules{};
    DragTargetProbe probe{};
};

// Installs drag-and-drop on top of a PointerRouter.
//
// The router already decides whether a gesture was a click, a drag or a drop. What
// it cannot know is what was being dragged and who wants it, which is what this adds:
// it opens a session when the router says a drag began, feeds each move sample to the
// registered targets, and reports the drop when the release arrives.
//
// Why the split matters: a panel that carried its own "am I dragging" flag would
// disagree with the router about the threshold, and the disagreement shows up as a
// row that sometimes reorders on a click. Taking the router's answer as the truth
// leaves exactly one definition of "this was a drag".
class NLS_UI_API DragDropController final
{
public:
    DragDropController();
    ~DragDropController();

    DragDropController(const DragDropController&) = delete;
    DragDropController& operator=(const DragDropController&) = delete;

    // Registers an element as a drop target. Re-registering the same element replaces
    // the previous registration, so a panel that rebuilds its rows each frame can
    // register them again without accumulating stale pointers.
    void RegisterTarget(UIElement* element, DragTargetRules rules, DragTargetProbe probe);

    // Forgets a target. Called when a row is removed, so a dangling element cannot
    // answer a later probe.
    void UnregisterTarget(UIElement* element);

    // Forgets everything. Used when a panel's tree is replaced.
    void ClearTargets();

    // Forgets targets that are no longer reachable from `root`, which is what happens
    // when a panel rebuilds its rows without unregistering each one. Cheaper for the
    // host than tracking every element it destroyed.
    void PruneUnreachableTargets(UIElement& root);

    [[nodiscard]] uint32_t GetTargetCount() const { return static_cast<uint32_t>(m_targets.size()); }
    [[nodiscard]] bool IsTargetRegistered(UIElement* element) const;

    // Starts a drag from `source`. The controller refuses when one is already active.
    [[nodiscard]] bool BeginDrag(DragPayload payload, UIElement* source);

    // Runs a pointer sample through the router and the drag session together.
    //
    // This is the one call a host makes per frame per surface. It exists so the two
    // halves cannot be called in the wrong order: a session updated after the router
    // samples the wrong element, and one updated before it is a frame behind.
    //
    // `pointerDown` is the press state. The controller reads the router's gesture to
    // decide when a drag started and when a drop landed; it does not measure distance
    // itself.
    [[nodiscard]] DragOutcome Tick(UIElement& root, NLS::Maths::Vector2 position, bool pointerDown);

    // Drops the session without reporting. For focus loss or tree replacement.
    void CancelDrag();

    [[nodiscard]] bool IsDragging() const { return m_session.IsActive(); }
    [[nodiscard]] const DragSession& GetSession() const { return m_session; }
    [[nodiscard]] DragSession& GetSession() { return m_session; }

    // The target under the pointer, or null. A host draws drop feedback from this.
    [[nodiscard]] UIElement* GetHoveredTarget() const { return m_session.GetHoveredTarget(); }
    [[nodiscard]] const DragHit& GetHoveredHit() const { return m_session.GetHoveredHit(); }

    // Bumped when the hovered target changes, for hosts that cache feedback geometry.
    [[nodiscard]] uint64_t GetRevision() const { return m_session.GetRevision(); }

private:
    [[nodiscard]] const DragTargetRegistration* FindTarget(UIElement* element) const;

    // Asks every registered target the pointer could be over, from the leaf up, and
    // reports the nearest accepting answer.
    //
    // Walking up rather than testing each registered target against a rect keeps this
    // correct for targets whose element is a child of another registered target: the
    // row inside a list wins over the list, which is what a user picking an insertion
    // point expects.
    [[nodiscard]] DragHit ProbeTargets(UIElement* hovered, const DragPayload& payload) const;

    PointerRouter m_router;
    DragSession m_session;
    std::vector<DragTargetRegistration> m_targets;
    bool m_wasDragging = false;
};
} // namespace NLS::UI
