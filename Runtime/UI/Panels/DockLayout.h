#pragma once

#include "UI/Panels/Panel.h"
#include "UI/UIDef.h"

#include <string>
#include <vector>

namespace NLS::UI
{
// Where a panel's rectangle came from: a named slot in the dock tree, or a floating rect.
//
// Reported rather than inferred because a host that saves its layout saves the slots, not the pixels: a split
// position stored as a percentage survives a window resize, and one stored as a pixel offset does not.
struct DockSlotAssignment
{
    std::string panelIdentity;
    NLS::Maths::Rect rect;
    // The split ratio this slot's rect was computed from, between 0 and 1. Zero for the centre panel, which
    // takes whatever the sides leave.
    float splitRatio = 0.0f;
};

// The rectangles a dock arrangement gives the panels it holds.
//
// What this replaces: ImGui's DockSpace, which owned both the arrangement and the window management. The
// arrangement is the part worth rebuilding -- a surface split into a centre area and four side areas, with a
// ratio per split -- and it is the part the target architecture names as DockTree and SplitNode.
//
// What this deliberately is NOT: a window system. It computes rectangles; it does not create windows, apply
// them, or know what a panel draws. A host asks for an arrangement, hands each panel its rect, and paints. That
// keeps the arrangement testable without a window, and lets the same arrangement drive an editor dock and a
// runtime canvas that has no dock at all.
//
// The arrangement is one level deep on purpose. A nested dock -- a side area split again into two -- is what
// VFX workspaces want, and it is a tree rather than a flat list; adding it here would make every host pay for
// the nesting whether or not it uses it. A host that needs nesting composes two DockLayouts.
class NLS_UI_API DockLayout
{
public:
    DockLayout();
    ~DockLayout();

    DockLayout(const DockLayout&) = default;
    DockLayout& operator=(const DockLayout&) = default;

    // The extent the arrangement divides. Zero width or height produces no assignments: a window reports a few
    // pixels on the frame it opens, and splitting that sliver gives every panel a rectangle nobody can see.
    [[nodiscard]] float GetWidth() const { return m_width; }
    [[nodiscard]] float GetHeight() const { return m_height; }
    void SetSurface(float width, float height);

    // How much of the surface a side area takes, as a fraction of its own axis. Clamped to a usable range
    // rather than to [0, 1]: a side area at zero leaves a panel with no rectangle, and one at the whole surface
    // leaves the centre with none.
    //
    // The four ratios are independent: a left and a right panel both open take their shares of the width, and
    // the centre gets what is left. Two panels that each ask for half the width therefore leave nothing for the
    // centre, which is a real arrangement rather than an error -- but a caller that meant "a fifth each" should
    // set a fifth each, and the clamp is what keeps the centre from being negative.
    void SetSideRatio(EPanelDock dock, float ratio);
    [[nodiscard]] float GetSideRatio(EPanelDock dock) const;

    // Computes the rectangles for the panels in `registry`, in the order the registry holds them.
    //
    // A floating panel keeps the rect its caller gave it and is not part of the split; a host that floats a
    // panel has moved it out of the arrangement on purpose. A closed panel gets no rectangle.
    [[nodiscard]] std::vector<DockSlotAssignment> Arrange(const PanelRegistry& registry) const;

    // Whether any panel in the registry takes part in the split. For a host that draws a splitter only when
    // there is something on both sides of it.
    [[nodiscard]] bool HasAnyDocked(const PanelRegistry& registry) const;

private:
    // Whether a given dock actually holds a panel this frame.
    //
    // A ratio alone does not say that: the ratio is a share that dock WOULD take, and a layout with a left ratio
    // of 0.2 and no left panel has to give the centre the whole width. Passing it explicitly rather than reading
    // it from a member keeps RectForDock a pure function of its inputs, which is why the geometry can be tested
    // without a registry.
    struct DockOccupancy
    {
        bool left = false;
        bool right = false;
        bool top = false;
        bool bottom = false;
    };

    // The rect for one dock. Centre takes what the sides that are present leave.
    [[nodiscard]] NLS::Maths::Rect RectForDock(EPanelDock dock, const DockOccupancy& occupied) const;
    // Whether a dock has a non-zero ratio. Distinct from being occupied: a dock with a zero ratio takes nothing
    // even when a panel sits in it.
    [[nodiscard]] bool HasDock(EPanelDock dock) const;
    [[nodiscard]] DockOccupancy ResolveOccupancy(const PanelRegistry& registry) const;

    float m_width = 0.0f;
    float m_height = 0.0f;
    // Exchanged with a mutex-free read: an arrangement is computed and read on the render thread, like the rest
    // of the tree.
    struct Ratios
    {
        float left = 0.2f;
        float right = 0.2f;
        float top = 0.2f;
        float bottom = 0.2f;
    };
    Ratios m_ratios{};
};
} // namespace NLS::UI
