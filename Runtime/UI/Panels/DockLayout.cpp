#include "UI/Panels/DockLayout.h"

#include <algorithm>

namespace NLS::UI
{
namespace
{
    // The smallest share a dock may take, so a split never produces a panel with no usable rectangle. A host
    // that sets a ratio of 0.001 gets this instead -- which is the right outcome: a panel that exists and cannot
    // be seen or clicked is worse than one that is small.
    constexpr float kMinimumSideRatio = 0.05f;
    // The largest share, leaving the centre something. The same reasoning one level up.
    constexpr float kMaximumSideRatio = 0.85f;

    float FixedChromeHeight(const Panel& panel)
    {
        const auto dock = panel.GetDock();
        if (dock == EPanelDock::Top || dock == EPanelDock::Bottom)
            return (std::max)(0.0f, panel.GetSpec().fixedHeight);
        return 0.0f;
    }

    float ClampRatio(const float ratio)
    {
        if (!(ratio > 0.0f))
            return 0.0f;   // A non-positive ratio means "do not dock", not "the smallest dock".
        return std::clamp(ratio, kMinimumSideRatio, kMaximumSideRatio);
    }
}

DockLayout::DockLayout() = default;
DockLayout::~DockLayout() = default;

void DockLayout::SetSurface(const float width, const float height)
{
    m_width = (std::max)(0.0f, width);
    m_height = (std::max)(0.0f, height);
}

void DockLayout::SetSideRatio(const EPanelDock dock, const float ratio)
{
    const float clamped = ClampRatio(ratio);
    switch (dock)
    {
    case EPanelDock::Left: m_ratios.left = clamped; break;
    case EPanelDock::Right: m_ratios.right = clamped; break;
    case EPanelDock::Top: m_ratios.top = clamped; break;
    case EPanelDock::Bottom: m_ratios.bottom = clamped; break;
    case EPanelDock::Center:
    case EPanelDock::Floating:
    default: break;   // The centre has no ratio: it takes what the sides leave.
    }
}

float DockLayout::GetSideRatio(const EPanelDock dock) const
{
    switch (dock)
    {
    case EPanelDock::Left: return m_ratios.left;
    case EPanelDock::Right: return m_ratios.right;
    case EPanelDock::Top: return m_ratios.top;
    case EPanelDock::Bottom: return m_ratios.bottom;
    case EPanelDock::Center:
    case EPanelDock::Floating:
    default: return 0.0f;
    }
}

bool DockLayout::HasDock(const EPanelDock dock) const
{
    return GetSideRatio(dock) > 0.0f;
}

NLS::Maths::Rect DockLayout::RectForDock(const EPanelDock dock, const DockOccupancy& occupied) const
{
    // Widths are taken from the surface before heights, so a top panel spans the surface's full width rather
    // than only the centre's. That is what a menu bar under a top dock expects: it belongs to the window, not
    // to the area inside two side panels.
    //
    // A side only takes its share when something is docked there. The ratio says how much that side WOULD take,
    // not how much it reserves: a layout whose left ratio is 0.2 and which has no left panel must give the centre
    // the whole width, or an editor with no hierarchy panel would have a permanent empty column.
    const float leftWidth = (occupied.left && HasDock(EPanelDock::Left)) ? m_width * m_ratios.left : 0.0f;
    const float rightWidth = (occupied.right && HasDock(EPanelDock::Right)) ? m_width * m_ratios.right : 0.0f;

    // The centre can be squeezed to nothing by two sides asking for half each. Reported as a zero width rather
    // than a negative one; the host can decide whether that arrangement is usable.
    const float centreWidth = (std::max)(0.0f, m_width - leftWidth - rightWidth);
    const float centreX = leftWidth;

    const float topHeight = (occupied.top && HasDock(EPanelDock::Top)) ? m_height * m_ratios.top : 0.0f;
    const float bottomHeight = (occupied.bottom && HasDock(EPanelDock::Bottom)) ? m_height * m_ratios.bottom : 0.0f;
    const float centreHeight = (std::max)(0.0f, m_height - topHeight - bottomHeight);
    const float centreY = topHeight;

    switch (dock)
    {
    case EPanelDock::Left:
        return { 0.0f, centreY, leftWidth, centreHeight };
    case EPanelDock::Right:
        return { m_width - rightWidth, centreY, rightWidth, centreHeight };
    case EPanelDock::Top:
        // Full surface width: a top dock is a band across the window.
        return { 0.0f, 0.0f, m_width, topHeight };
    case EPanelDock::Bottom:
        return { 0.0f, m_height - bottomHeight, m_width, bottomHeight };
    case EPanelDock::Center:
        return { centreX, centreY, centreWidth, centreHeight };
    case EPanelDock::Floating:
    default:
        return { 0.0f, 0.0f, 0.0f, 0.0f };
    }
}

DockLayout::DockOccupancy DockLayout::ResolveOccupancy(const PanelRegistry& registry) const
{
    // Which docks hold an open panel this frame. Tabbed panels share a dock, so one is enough.
    DockOccupancy occupied{};
    for (const auto& panel : registry.GetPanels())
    {
        if (!panel || !panel->IsOpened())
            continue;

        if (FixedChromeHeight(*panel) > 0.0f)
            continue;

        switch (panel->GetDock())
        {
        case EPanelDock::Left: occupied.left = true; break;
        case EPanelDock::Right: occupied.right = true; break;
        case EPanelDock::Top: occupied.top = true; break;
        case EPanelDock::Bottom: occupied.bottom = true; break;
        case EPanelDock::Center:
        case EPanelDock::Floating:
        default: break;
        }
    }
    return occupied;
}

std::vector<DockSlotAssignment> DockLayout::Arrange(const PanelRegistry& registry) const
{
    std::vector<DockSlotAssignment> assignments;

    // A surface with no extent produces nothing. A window reports a few pixels on the frame it opens, and
    // splitting that sliver gives every panel a rectangle nobody can see; the host is better served by skipping
    // the frame than by drawing a mosaic of one-pixel panels.
    if (m_width <= 0.0f || m_height <= 0.0f)
        return assignments;

    float headerHeight = 0.0f;
    float footerHeight = 0.0f;
    for (const auto& panel : registry.GetPanels())
    {
        if (!panel || !panel->IsOpened()) continue;
        const float height = FixedChromeHeight(*panel);
        if (panel->GetDock() == EPanelDock::Top) headerHeight += height;
        if (panel->GetDock() == EPanelDock::Bottom) footerHeight += height;
    }
    headerHeight = (std::min)(headerHeight, m_height);
    footerHeight = (std::min)(footerHeight, m_height - headerHeight);
    DockLayout content = *this;
    content.SetSurface(m_width, m_height - headerHeight - footerHeight);
    const auto occupied = ResolveOccupancy(registry);
    float headerY = 0.0f;
    float footerY = m_height;

    // Several panels may share one dock -- two panels tabbed together, as far as the arrangement is concerned.
    // They all get the same rect, and the host decides which is on top; the arrangement does not know what a tab
    // is, and inventing a tab artefact here would put a UI concept into a geometry calculation.
    for (const auto& panel : registry.GetPanels())
    {
        if (!panel || !panel->IsOpened())
            continue;

        DockSlotAssignment assignment;
        assignment.panelIdentity = panel->GetIdentity();

        const float fixedHeight = FixedChromeHeight(*panel);
        if (fixedHeight > 0.0f && panel->GetDock() == EPanelDock::Top)
        {
            const float height = (std::min)(fixedHeight, headerHeight - headerY);
            assignment.rect = {0.0f, headerY, m_width, height};
            headerY += height;
        }
        else if (fixedHeight > 0.0f)
        {
            const float height = (std::min)(fixedHeight, footerY - (m_height - footerHeight));
            footerY -= height;
            assignment.rect = {0.0f, footerY, m_width, height};
        }
        else if (panel->GetDock() == EPanelDock::Floating)
        {
            // A floating panel keeps the rectangle its host gave it: it has been moved out of the arrangement on
            // purpose, and recomputing it here would drag it back.
            assignment.rect = panel->GetRect();
            assignment.splitRatio = 0.0f;
        }
        else
        {
            assignment.rect = content.RectForDock(panel->GetDock(), occupied);
            assignment.rect.y += headerHeight;
            assignment.splitRatio = GetSideRatio(panel->GetDock());
        }

        assignments.push_back(std::move(assignment));
    }

    return assignments;
}

bool DockLayout::HasAnyDocked(const PanelRegistry& registry) const
{
    for (const auto& panel : registry.GetPanels())
    {
        if (!panel || !panel->IsOpened())
            continue;
        if (panel->GetDock() != EPanelDock::Floating)
            return true;
    }
    return false;
}
} // namespace NLS::UI
