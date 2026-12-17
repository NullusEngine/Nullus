#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIEvent.h"

#include <cstdint>

namespace NLS::UI
{
    class UIElement;
}

namespace NLS::UI
{
    // What the pointer produced this frame, so a host can act on it without re-implementing hit
    // testing or event ordering.
    struct PointerOutcome
    {
        // The element the pointer was over after routing, or null when it was over nothing.
        NLS::UI::UIElement* hovered = nullptr;
        // Set when a press landed on an element that handled it, and cleared on release.
        NLS::UI::UIElement* pressed = nullptr;
        // True on the frame a press and its matching release complete on the same element, which
        // is the condition a button acts on.
        bool clicked = false;
        // True when the hovered element changed, so a host can skip work on unchanged frames.
        bool hoverChanged = false;
    };

    // What a completed press-release gesture amounted to.
    //
    // A release on the element that was pressed is a click; a release on a different element is a drop, and
    // those are different actions. Reporting the distinction here keeps every host from re-deriving it from
    // the press and hover state and getting the threshold or the comparison slightly different.
    struct PointerGesture
    {
        // The element the press landed on, or null when the gesture did not start on anything.
        NLS::UI::UIElement* pressed = nullptr;
        // The element the release landed on.
        NLS::UI::UIElement* released = nullptr;
        // True when the press and the release hit the same element.
        bool clicked = false;
        // True when the press and the release hit different elements. A drag that ends outside the tree has
        // `released` null and no drop target, which is a cancelled drag rather than a drop onto nothing.
        bool dropped = false;
        // True when the pointer moved further than the drag threshold between press and release. A click that
        // wobbles by a pixel is still a click; a press that travels across the panel is a drag even if it
        // happens to end where it started.
        bool dragged = false;
    };

    // Routes a single pointer sample into a tree.
    //
    // This is the shared half of input handling: hit testing, enter/leave, capture on press and
    // the bubble that delivers the event. What it deliberately does not do is decide where the
    // pointer came from. The editor host feeds it samples from its platform input and its window
    // geometry; the runtime host feeds it samples from game input and its viewport. Both then get
    // the same routing behaviour, which is the point -- a second router per host is what makes
    // two UI systems drift.
    //
    // Coordinates are in the tree's own logical space, the same space Arrange used, so a host must
    // convert its window-space sample before calling this.
    class NLS_UI_API PointerRouter
    {
    public:
        PointerRouter();
        ~PointerRouter();

        PointerRouter(const PointerRouter&) = delete;
        PointerRouter& operator=(const PointerRouter&) = delete;

        // The press sample. Returns the routing outcome for this sample; `clicked` stays false
        // here because a click needs a release.
        PointerOutcome OnPointerDown(NLS::UI::UIElement& root,
            NLS::Maths::Vector2 position, uint32_t pointerId = 0u);

        // The move sample. Produces enter/leave for the element under the pointer.
        PointerOutcome OnPointerMove(NLS::UI::UIElement& root,
            NLS::Maths::Vector2 position, uint32_t pointerId = 0u);

        // The release sample. A release over the element that was pressed counts as a click.
        PointerOutcome OnPointerUp(NLS::UI::UIElement& root,
            NLS::Maths::Vector2 position, uint32_t pointerId = 0u);

        // Drops capture and hover without delivering an event, for when a host loses focus or the
        // tree is replaced. Without it a press would stay "held" across those transitions.
        void Reset();

        // A wheel sample on the element under the pointer.
        //
        // Scrolling is aimed at what the user is looking at, so it targets the hit-tested element
        // rather than the focused one: a focused text field should not capture wheel gestures made
        // over a list beside it.
        //
        // Returns the container that actually moved, or null when nothing under the pointer
        // scrolls. Reporting it lets a host know the gesture was consumed instead of scrolling the
        // scene camera.
        NLS::UI::UIElement* OnScroll(NLS::UI::UIElement& root,
            NLS::Maths::Vector2 position, float wheel, uint32_t pointerId = 0u);

        [[nodiscard]] NLS::UI::UIElement* GetHovered() const { return m_hovered; }
        [[nodiscard]] NLS::UI::UIElement* GetPressed() const { return m_pressed; }

        // The gesture the last release completed.
        //
        // Valid until the next press, so a host reads it on the frame its release sample returned rather
        // than carrying it across frames -- a stale gesture is a drop that fires twice.
        [[nodiscard]] const PointerGesture& GetGesture() const { return m_gesture; }

        // The distance the pointer may travel between press and release and still count as a click.
        //
        // A drag threshold exists because a hand wobbles: a press and release a pixel apart is a click, and
        // treating it as a drag makes every button feel unresponsive on a high-density display.
        void SetDragThreshold(float threshold) { m_dragThreshold = threshold; }
        [[nodiscard]] float GetDragThreshold() const { return m_dragThreshold; }

    private:
        // Delivers `type` to the element at `position`, bubbling from the target up through each
        // parent so a container can observe a child's press. Returns true when any handler
        // reported the event handled.
        bool Dispatch(NLS::UI::UIElement& root, NLS::UI::UIEventType type,
            NLS::Maths::Vector2 position, uint32_t pointerId, bool capturePhase);

        PointerGesture m_gesture;
        NLS::Maths::Vector2 m_pressPosition {};
        float m_dragThreshold = 4.0f;
        NLS::UI::UIElement* m_hovered = nullptr;
        NLS::UI::UIElement* m_pressed = nullptr;
        uint32_t m_pressedPointerId = 0u;
    };
}
