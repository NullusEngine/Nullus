#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

namespace NLS::UI
{
// Where a graph canvas sits in its surface, and how screen space maps to canvas space.
//
// The four node-graph panels -- the material graph, the animation workbench, the VFX editor and the VFX library --
// each needed this and each carried its own copy of the arithmetic, because imgui_node_editor owned it before they
// were ported. The arithmetic is three numbers and two functions, and it is worth naming because the invariants are
// not: a zoom that is clamped, a pan that must not move the content under the cursor, and a screen-to-canvas
// mapping that has to be the exact inverse of the canvas-to-screen one or hit testing disagrees with what was drawn.
//
// It holds no elements. A canvas is a view, not a container: the nodes are ordinary elements laid out in canvas
// space by their own layout parameters, and this only answers where that space lands on the surface. Keeping it
// apart is what lets a node be positioned by the same Yoga path as any other element instead of by a second
// positioning system that only graphs use.
struct CanvasView
{
    // The canvas point that is drawn at the surface origin, in canvas units. Panning moves it.
    NLS::Maths::Vector2 origin { 0.0f, 0.0f };

    // How many surface pixels one canvas unit occupies.
    //
    // Clamped rather than free: a zoom of zero collapses the canvas to a point and no hit test can recover the node
    // under a click, and a zoom of a thousand makes a scroll of one pixel jump a thousand canvas units. The bounds
    // are wide enough that a caller never meets them in ordinary use.
    float zoom = 1.0f;

    static constexpr float kMinZoom = 0.05f;
    static constexpr float kMaxZoom = 20.0f;

    // A canvas point as it appears on the surface: scaled by the zoom, then offset by the origin.
    [[nodiscard]] NLS::Maths::Vector2 CanvasToScreen(const NLS::Maths::Vector2 canvas) const
    {
        return { (canvas.x - origin.x) * zoom, (canvas.y - origin.y) * zoom };
    }

    // The inverse of CanvasToScreen, which is what a pointer hit test needs.
    //
    // Stated as the inverse rather than derived independently: two derivations of the same mapping can disagree by a
    // rounding step, and the symptom is a node that is drawn in one place and clickable in another.
    [[nodiscard]] NLS::Maths::Vector2 ScreenToCanvas(const NLS::Maths::Vector2 screen) const
    {
        return { screen.x / zoom + origin.x, screen.y / zoom + origin.y };
    }

    // Moves the canvas by a screen-space delta, which is what a middle-drag or a space-drag produces.
    //
    // The delta is in surface pixels and divided by the zoom, so a drag moves the content by the same distance the
    // pointer travelled whatever the zoom is -- the alternative moves it by the delta in canvas units, which makes a
    // zoomed-in canvas fly across the screen at a drag that looks ordinary.
    void Pan(const NLS::Maths::Vector2 screenDelta)
    {
        origin.x -= screenDelta.x / zoom;
        origin.y -= screenDelta.y / zoom;
    }

    // Zooms by `factor` while keeping the canvas point under `screenAnchor` where it is.
    //
    // Anchoring is the whole point and not a refinement. A zoom that only changes the factor moves every canvas
    // point towards the surface origin, so the content the user was looking at slides away from the cursor that
    // asked to look closer at it. The anchor is the invariant: the canvas point under it before the change is the
    // same point under it after.
    void ZoomAt(const NLS::Maths::Vector2 screenAnchor, const float factor)
    {
        if (factor <= 0.0f)
            return;

        // The canvas point the anchor is over, before the zoom changes.
        const NLS::Maths::Vector2 anchorInCanvas = ScreenToCanvas(screenAnchor);

        const float next = zoom * factor;
        zoom = next < kMinZoom ? kMinZoom : (next > kMaxZoom ? kMaxZoom : next);

        // Then re-place the origin so that same canvas point maps back to the same screen point under the new zoom.
        // Solved from ScreenToCanvas rather than left as a correction term: the anchor must stay exact, and a
        // correction that only approximately holds its position is what makes a zoomed canvas drift.
        origin.x = anchorInCanvas.x - screenAnchor.x / zoom;
        origin.y = anchorInCanvas.y - screenAnchor.y / zoom;
    }

    // The region of canvas space the surface currently shows.
    //
    // A caller uses it to skip nodes that are off screen, which matters because a graph can hold thousands while the
    // surface shows dozens -- laying out and painting the rest is work whose result nothing would see.
    [[nodiscard]] NLS::Maths::Rect VisibleCanvasRect(const NLS::Maths::Vector2 surfaceSize) const
    {
        NLS::Maths::Rect rect;
        rect.x = origin.x;
        rect.y = origin.y;
        rect.width = surfaceSize.x / zoom;
        rect.height = surfaceSize.y / zoom;
        return rect;
    }

    // Whether a canvas-space rect overlaps what is shown. Rectangles that merely touch are treated as not overlapping,
    // because a node exactly at the edge contributes no visible pixel and counting it would defeat the point.
    [[nodiscard]] bool IsVisible(const NLS::Maths::Rect& canvasRect, const NLS::Maths::Vector2 surfaceSize) const
    {
        const NLS::Maths::Rect visible = VisibleCanvasRect(surfaceSize);
        return canvasRect.x < visible.x + visible.width &&
            canvasRect.x + canvasRect.width > visible.x &&
            canvasRect.y < visible.y + visible.height &&
            canvasRect.y + canvasRect.height > visible.y;
    }

    // Puts the canvas back where it started. A caller that wants "reset the view" does not have to know the
    // defaults, which is the point of a call that names the intent instead of assigning two fields.
    void Reset()
    {
        origin = { 0.0f, 0.0f };
        zoom = 1.0f;
    }
};
} // namespace NLS::UI
