#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Layout/CanvasView.h"
#include "UI/UIDef.h"

#include <cstdint>

namespace NLS::UI
{
// What kind of gesture a press started.
//
// A canvas has three, and they are told apart by what the user held rather than by where the press landed: the same
// pixel can begin a pan, a node drag or a marquee. Keeping the classification here rather than in each panel is what
// stops the four graph editors from each deciding that space-drag means pan and disagreeing about the modifier.
enum class ECanvasGesture : uint8_t
{
    None,
    // The middle button, or space held with the left -- the two conventions a 3D or graph view is expected to
    // honour. Everything under the pointer keeps its position on screen.
    Pan,
    // The left button over something the caller says is drggable. The canvas does not know what nodes are; the
    // caller resolves what was pressed and tells it whether that press is a drag.
    DragContent,
    // The left button over empty canvas. What it means -- box select, or nothing -- is the caller's.
    Marquee
};

// What the canvas did with a frame's input.
//
// A struct rather than a bool because a caller needs to know more than "something happened": whether the view moved
// (to repaint), whether a gesture ended (to commit an edit), and whether the input was consumed at all (to decide if
// it should be forwarded).
struct CanvasInteractionResult
{
    // The view changed this frame, so what the canvas draws is in a different place.
    bool viewChanged = false;
    // The gesture advanced: a drag moved, a marquee grew.
    bool gestureChanged = false;
    // A gesture ended. `completed` distinguishes a normal release from a cancel.
    bool gestureEnded = false;
    bool canceled = false;
    // Input was consumed, so the caller should not pass it on.
    bool consumed = false;
};

// The pan, zoom and drag gestures of a graph canvas, without the canvas's contents.
//
// CanvasView knows where canvas coordinates land on the surface. What it does not know is which pointer gesture moves
// it, which is the part every graph editor needs and no one of them should own: imgui_node_editor carried it before,
// and the four panels it served each reached for the same conventions.
//
// The division of labour is deliberate. This resolves the GESTURE -- what a press and a move and a release mean -- and
// never asks what is under the pointer. Whether a press landed on a node is the caller's answer, because only the
// caller knows what its nodes are; it says so by passing EDragTarget to OnPointerDown.
class NLS_UI_API CanvasInteraction final
{
public:
    // What the caller says a press landed on.
    enum class EDragTarget : uint8_t
    {
        // Nothing: the canvas itself. A left press here begins a marquee if the caller wants one.
        EmptyCanvas,
        // Something the caller considers draggable. A left press here begins a content drag.
        Content,
        // The caller does not handle presses at all -- a read-only view, or a canvas in a state where a press
        // should be ignored. The gesture is not started.
        NotHandled
    };

    CanvasInteraction();
    ~CanvasInteraction();

    CanvasInteraction(const CanvasInteraction&) = delete;
    CanvasInteraction& operator=(const CanvasInteraction&) = delete;

    // The view this gesture operates on. Held by reference: the canvas state belongs to the caller and outlives the
    // gesture, and a copy would let a pan modify one that nothing draws with.
    void SetView(CanvasView& view);
    [[nodiscard]] CanvasView* GetView() const { return m_view; }

    // The convention switches. Defaults are the ones a graph editor is expected to honour: middle-drag pans, and the
    // wheel zooms about the pointer.
    void SetPanButton(uint32_t button) { m_panButton = button; }
    void SetSpacePanEnabled(bool enabled) { m_spacePanEnabled = enabled; }
    void SetZoomEnabled(bool enabled) { m_zoomEnabled = enabled; }
    // How far a press must travel before it counts as a drag rather than a click. A canvas that began a drag on the
    // first pixel would move a node every time one was selected.
    void SetDragThreshold(float threshold) { m_dragThreshold = threshold > 0.0f ? threshold : 0.0f; }

    // The pointer went down. `spaceHeld` and `button` are what tell a pan from a drag; `target` is the caller's
    // answer about what it landed on.
    [[nodiscard]] CanvasInteractionResult OnPointerDown(
        NLS::Maths::Vector2 screenPosition,
        uint32_t button,
        bool spaceHeld,
        EDragTarget target);

    // The pointer moved. Returns what it meant for the view, the drag and the marquee.
    [[nodiscard]] CanvasInteractionResult OnPointerMove(NLS::Maths::Vector2 screenPosition);

    // The pointer went up.
    [[nodiscard]] CanvasInteractionResult OnPointerUp();

    // The gesture was interrupted: focus lost, a modal opened, the tree was replaced.
    [[nodiscard]] CanvasInteractionResult OnPointerCancel();

    // The wheel turned over the canvas at `screenPosition`. `notches` is the wheel delta; positive zooms in.
    // `ctrlHeld` and `shiftHeld` select the multiplier, which is the convention a trackpad and a wheel both use.
    [[nodiscard]] CanvasInteractionResult OnWheel(
        NLS::Maths::Vector2 screenPosition,
        float notches,
        bool ctrlHeld = false,
        bool shiftHeld = false);

    // Zooms about a point of the surface by a factor, without a wheel event. What a menu item or a keyboard shortcut
    // calls, and what keeps the anchoring rule in one place.
    [[nodiscard]] CanvasInteractionResult ZoomBy(
        NLS::Maths::Vector2 screenPosition,
        float factor);

    // Pans by a surface delta, without a pointer. What a scrollbar or an arrow key calls.
    [[nodiscard]] CanvasInteractionResult PanBy(NLS::Maths::Vector2 screenDelta);

    // Where the gesture is, for a caller drawing a marquee or a connection that follows the pointer.
    [[nodiscard]] ECanvasGesture GetGesture() const { return m_gesture; }
    [[nodiscard]] bool IsActive() const { return m_gesture != ECanvasGesture::None; }

    // The press position and the current position, in surface coordinates.
    //
    // The marquee's rectangle is derived from these rather than stored, so a rectangle cannot disagree with the
    // positions the gesture is actually at -- the failure would show as a selection outline that lags the pointer by
    // a frame.
    [[nodiscard]] NLS::Maths::Vector2 GetPressPosition() const { return m_pressPosition; }
    [[nodiscard]] NLS::Maths::Vector2 GetCurrentPosition() const { return m_currentPosition; }
    [[nodiscard]] NLS::Maths::Rect GetMarqueeRect() const;

    // How far the pointer has travelled since the press, in surface pixels.
    [[nodiscard]] float GetTravel() const;

private:
    // Whether the pointer has moved far enough for the gesture to count as a drag rather than a click.
    [[nodiscard]] bool PastThreshold() const;

    CanvasView* m_view = nullptr;

    ECanvasGesture m_gesture = ECanvasGesture::None;
    NLS::Maths::Vector2 m_pressPosition { 0.0f, 0.0f };
    NLS::Maths::Vector2 m_currentPosition { 0.0f, 0.0f };
    // The last position a move was reported at, so a pan can be expressed as a delta from where the pointer was
    // rather than from where it started. A pan applied as total-since-press would double the movement on every
    // sample.
    NLS::Maths::Vector2 m_lastPanPosition { 0.0f, 0.0f };
    // Set once the pointer passes the threshold, so a small movement inside a content press does not move anything
    // until it is a real drag.
    bool m_pastThreshold = false;

    uint32_t m_panButton = 256u; // a middle-button convention the host maps; see SetPanButton
    bool m_spacePanEnabled = true;
    bool m_zoomEnabled = true;
    float m_dragThreshold = 4.0f;
};
} // namespace NLS::UI
