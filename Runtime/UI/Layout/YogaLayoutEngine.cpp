#include "UI/Layout/YogaLayoutEngine.h"

#include "UI/Core/UIElement.h"
#include "UI/Layout/LayoutNode.h"

#include <yoga/Yoga.h>

#include <algorithm>

namespace NLS::UI
{
namespace
{
    std::vector<float> ResolveGridColumnsForYoga(const UILayoutParams& layout, const float availableWidth)
    {
        const auto columns = std::max(1u, layout.gridColumns);
        std::vector<float> widths(columns, 0.0f);
        if (layout.gridColumnWidths.size() != columns)
        {
            const auto each = availableWidth / static_cast<float>(columns);
            std::fill(widths.begin(), widths.end(), each);
            return widths;
        }
        float fixedTotal = 0.0f;
        float shareableWeight = 0.0f;
        for (const auto& column : layout.gridColumnWidths)
        {
            if (column.kind == UIGridColumnKind::Fixed)
                fixedTotal += std::max(0.0f, column.extent);
            else if (column.kind == UIGridColumnKind::Proportional || column.kind == UIGridColumnKind::Stretch)
                shareableWeight += std::max(0.0f, column.weight);
        }
        const auto remaining = std::max(0.0f, availableWidth - fixedTotal -
            layout.spacing * static_cast<float>(columns - 1u));
        for (size_t index = 0u; index < columns; ++index)
        {
            const auto& column = layout.gridColumnWidths[index];
            if (column.kind == UIGridColumnKind::Fixed)
                widths[index] = std::max(0.0f, column.extent);
            else if (column.kind == UIGridColumnKind::Same)
                widths[index] = shareableWeight > 0.0f ? 0.0f : remaining / static_cast<float>(columns);
            else
                widths[index] = shareableWeight > 0.0f
                    ? remaining * std::max(0.0f, column.weight) / shareableWeight : 0.0f;
        }
        return widths;
    }

    // The Yoga enum that matches an element's stack direction.
    YGFlexDirection ToFlexDirection(const UIStackDirection direction)
    {
        return direction == UIStackDirection::Horizontal ? YGFlexDirectionRow : YGFlexDirectionColumn;
    }


    YGAlign ToAlign(const UIAlign align)
    {
        // The cross axis. Stretch is a real Yoga value here, unlike on the main axis where stretching a child
        // along the main axis is what flexGrow is for.
        switch (align)
        {
        case UIAlign::Center: return YGAlignCenter;
        case UIAlign::End: return YGAlignFlexEnd;
        case UIAlign::Stretch: return YGAlignStretch;
        case UIAlign::Start:
        default: return YGAlignFlexStart;
        }
    }

    YGJustify ToJustify(const UIJustify justify)
    {
        switch (justify)
        {
        case UIJustify::Center: return YGJustifyCenter;
        case UIJustify::End: return YGJustifyFlexEnd;
        case UIJustify::SpaceBetween: return YGJustifySpaceBetween;
        case UIJustify::SpaceAround: return YGJustifySpaceAround;
        case UIJustify::Start:
        default: return YGJustifyFlexStart;
        }
    }

    YGAlign ToAlignSelf(const UIAlignSelf align)
    {
        switch (align)
        {
        case UIAlignSelf::Start: return YGAlignFlexStart;
        case UIAlignSelf::Center: return YGAlignCenter;
        case UIAlignSelf::End: return YGAlignFlexEnd;
        case UIAlignSelf::Stretch: return YGAlignStretch;
        case UIAlignSelf::Auto:
        default: return YGAlignAuto;
        }
    }

    YGWrap ToWrap(const UIFlexWrap wrap)
    {
        return wrap == UIFlexWrap::Wrap ? YGWrapWrap : YGWrapNoWrap;
    }

    YGPositionType ToPositionType(const UIPositionType type)
    {
        return type == UIPositionType::Absolute ? YGPositionTypeAbsolute : YGPositionTypeRelative;
    }

    YGDisplay ToDisplay(const UIDisplay display)
    {
        return display == UIDisplay::None ? YGDisplayNone : YGDisplayFlex;
    }

    YGOverflow ToOverflow(const UIOverflow overflow)
    {
        switch (overflow)
        {
        case UIOverflow::Hidden: return YGOverflowHidden;
        case UIOverflow::Scroll: return YGOverflowScroll;
        case UIOverflow::Visible:
        default: return YGOverflowVisible;
        }
    }
} // namespace

struct YogaLayoutEngine::Impl
{
    // One Yoga config for the whole engine. A point-scale keeps Yoga from rounding a layout to whole pixels
    // when a fractional scale is in use, which would make two elements that should align drift apart by a
    // pixel at 125% or 150%.
    YGConfigRef config = nullptr;

    const UIElement* root = nullptr;
};

YogaLayoutEngine::YogaLayoutEngine()
    : m_impl(std::make_unique<Impl>())
{
    m_impl->config = YGConfigNew();
    YGConfigSetPointScaleFactor(m_impl->config, 0.0f);
    // Yoga's own metrics measurement is not used: the framework measures text through its shaper and passes
    // the result as an explicit size, so a leaf whose size is undefined resolves to zero rather than to an
    // implicit text measurement taken from a font Yoga cannot see.
    YGConfigSetUseWebDefaults(m_impl->config, false);
}

YogaLayoutEngine::~YogaLayoutEngine()
{
    if (m_impl != nullptr && m_impl->config != nullptr)
        YGConfigFree(m_impl->config);
}

namespace
{
    // Applies an element's UILayoutParams to its Yoga node. Called on attach and on a Layout-dirty element;
    // not every frame, because a style write invalidates Yoga's cached layout and would make every frame a
    // full relayout.
    void ApplyLayoutStyle(YGNode* node, const UILayoutParams& layout, const float scale)
    {
        const auto flexDirection = ToFlexDirection(layout.direction);

        switch (layout.mode)
        {
        case UILayoutMode::Stack:
        case UILayoutMode::Flex:
        case UILayoutMode::Scroll:
        {
            // All three are a flex container with a direction. Scroll differs in that its content is offset by
            // the scroll position rather than in how its children are placed, so Yoga sees the same box.
            YGNodeStyleSetFlexDirection(node, flexDirection);
            // Main-axis placement is the stack order itself: children follow one another from the start. UIAlign
            // is the cross axis only -- there is no main-axis alignment in UILayoutParams, so mapping it onto
            // justifyContent would centre the children as a group instead of stacking them.
            YGNodeStyleSetJustifyContent(node, ToJustify(layout.justify));
            YGNodeStyleSetAlignItems(node, ToAlign(layout.align));
            YGNodeStyleSetAlignContent(node, ToAlign(layout.alignContent));
            YGNodeStyleSetFlexWrap(node, ToWrap(layout.wrap));
            if (layout.spacing > 0.0f)
                YGNodeStyleSetGap(node, flexDirection == YGFlexDirectionRow ? YGGutterColumn : YGGutterRow,
                    layout.spacing * scale);
            break;
        }
        case UILayoutMode::Grid:
        {
            // Yoga's grid support is newer than some call sites need; a grid is expressed as a wrapping row
            // whose children have a percentage width. That keeps one layout engine rather than two: the cell
            // arithmetic happens in Yoga, not in a second resolver.
            YGNodeStyleSetFlexDirection(node, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(node, YGWrapWrap);
            if (layout.spacing > 0.0f)
            {
                YGNodeStyleSetGap(node, YGGutterColumn, layout.spacing * scale);
                YGNodeStyleSetGap(node, YGGutterRow, layout.spacing * scale);
            }
            break;
        }
        case UILayoutMode::Overlay:
        case UILayoutMode::Absolute:
        default:
        {
            // Absolute is how a container places the children it holds, not how a child places itself. A child
            // always takes part in its parent's flow -- the parent's mode decides the arrangement, which is
            // what the previous layout code did and what a stack of Panels depends on. Only the two container
            // modes below take a child out of that flow.
            if (layout.mode == UILayoutMode::Overlay)
            {
                // An overlay draws its children on top of each other, so they get the container's box rather
                // than a slot in a sequence.
                YGNodeStyleSetPositionType(node, YGPositionTypeAbsolute);
                YGNodeStyleSetPosition(node, YGEdgeLeft, 0.0f);
                YGNodeStyleSetPosition(node, YGEdgeTop, 0.0f);
                YGNodeStyleSetPosition(node, YGEdgeRight, 0.0f);
                YGNodeStyleSetPosition(node, YGEdgeBottom, 0.0f);
            }
            else
            {
                // An absolute element is placed by its own offsetMin, which is what the mode has always meant to a
                // caller -- a demo arranges a fixed layout, a panel pins a status bar, a canvas places nodes at
                // coordinates it computed. It used to fall through here and be stacked in its parent's flow
                // instead, so every one of those callers was placing by intent and getting flow order back.
                //
                // Absolute POSITIONING, not absolute layout: the node still participates in its parent's
                // measure pass, so a parent that sizes itself to its children still sees it.
                if (layout.offsetMin.x != 0.0f || layout.offsetMin.y != 0.0f)
                {
                    YGNodeStyleSetPositionType(node, YGPositionTypeAbsolute);
                    YGNodeStyleSetPosition(node, YGEdgeLeft, layout.offsetMin.x * scale);
                    YGNodeStyleSetPosition(node, YGEdgeTop, layout.offsetMin.y * scale);
                }
            }
            break;
        }
        }

        // A stated offset positions the element whatever its own mode is.
        //
        // This used to live inside the Absolute case only, so an element that said where it belongs AND said how it
        // arranges its children -- a scrolling rows host placed under a search field is exactly that -- was arranged
        // as a container and then put at the origin regardless. The two are different decisions: `mode` says how this
        // element lays out what it holds, `offsetMin` says where the element itself sits. Reading one as the other
        // made the rows host land at y=0 and cover the field it was supposed to sit below.
        //
        // Not applied when the mode already pinned the node (Overlay) or when the offset is zero: an element at the
        // origin with no offset has nothing to place, and marking it absolute anyway would take a panel out of the
        // flow it was relying on.
        if (layout.mode != UILayoutMode::Overlay &&
            (layout.offsetMin.x != 0.0f || layout.offsetMin.y != 0.0f))
        {
            YGNodeStyleSetPositionType(node, YGPositionTypeAbsolute);
            YGNodeStyleSetPosition(node, YGEdgeLeft, layout.offsetMin.x * scale);
            YGNodeStyleSetPosition(node, YGEdgeTop, layout.offsetMin.y * scale);
        }

                if (layout.positionEdgeMask != 0u)
        {
            YGNodeStyleSetPositionType(node, YGPositionTypeAbsolute);
            if ((layout.positionEdgeMask & (1u << 0u)) != 0u)
                YGNodeStyleSetPosition(node, YGEdgeLeft, layout.positionEdges.x * scale);
            if ((layout.positionEdgeMask & (1u << 1u)) != 0u)
                YGNodeStyleSetPosition(node, YGEdgeTop, layout.positionEdges.y * scale);
            if ((layout.positionEdgeMask & (1u << 2u)) != 0u)
                YGNodeStyleSetPosition(node, YGEdgeRight, layout.positionEdges.z * scale);
            if ((layout.positionEdgeMask & (1u << 3u)) != 0u)
                YGNodeStyleSetPosition(node, YGEdgeBottom, layout.positionEdges.w * scale);
        }

        // Reused Yoga nodes must also lose any constraint whose selector stopped matching.
        const auto dimension = [node, scale](float value, UILengthUnit unit, auto pixels, auto percent)
        {
            if (unit == UILengthUnit::Percent)
                percent(node, value);
            else
                pixels(node, value > 0 || unit == UILengthUnit::Pixel ? value * scale : YGUndefined);
        };
        const auto& units = layout.lengthUnits;
        dimension(layout.size.x, units.width, YGNodeStyleSetWidth, YGNodeStyleSetWidthPercent);
        dimension(layout.size.y, units.height, YGNodeStyleSetHeight, YGNodeStyleSetHeightPercent);
        dimension(layout.minSize.x, units.minWidth, YGNodeStyleSetMinWidth, YGNodeStyleSetMinWidthPercent);
        dimension(layout.maxSize.x, units.maxWidth, YGNodeStyleSetMaxWidth, YGNodeStyleSetMaxWidthPercent);
        dimension(layout.minSize.y, units.minHeight, YGNodeStyleSetMinHeight, YGNodeStyleSetMinHeightPercent);
        dimension(layout.maxSize.y, units.maxHeight, YGNodeStyleSetMaxHeight, YGNodeStyleSetMaxHeightPercent);

        if (layout.paddingEdgeMask != 0u)
        {
            YGNodeStyleSetPadding(node, YGEdgeLeft,
                ((layout.paddingEdgeMask & (1u << 0u)) != 0u ? layout.paddingEdges.x : layout.padding.x) * scale);
            YGNodeStyleSetPadding(node, YGEdgeTop,
                ((layout.paddingEdgeMask & (1u << 1u)) != 0u ? layout.paddingEdges.y : layout.padding.y) * scale);
            YGNodeStyleSetPadding(node, YGEdgeRight,
                ((layout.paddingEdgeMask & (1u << 2u)) != 0u ? layout.paddingEdges.z : layout.padding.x) * scale);
            YGNodeStyleSetPadding(node, YGEdgeBottom,
                ((layout.paddingEdgeMask & (1u << 3u)) != 0u ? layout.paddingEdges.w : layout.padding.y) * scale);
        }
        else if (layout.padding.x > 0.0f || layout.padding.y > 0.0f)
        {
            YGNodeStyleSetPadding(node, YGEdgeLeft, layout.padding.x * scale);
            YGNodeStyleSetPadding(node, YGEdgeRight, layout.padding.x * scale);
            YGNodeStyleSetPadding(node, YGEdgeTop, layout.padding.y * scale);
            YGNodeStyleSetPadding(node, YGEdgeBottom, layout.padding.y * scale);
        }

        if (layout.marginEdgeMask != 0u)
        {
            YGNodeStyleSetMargin(node, YGEdgeLeft,
                ((layout.marginEdgeMask & (1u << 0u)) != 0u ? layout.marginEdges.x : layout.margin.x) * scale);
            YGNodeStyleSetMargin(node, YGEdgeTop,
                ((layout.marginEdgeMask & (1u << 1u)) != 0u ? layout.marginEdges.y : layout.margin.y) * scale);
            YGNodeStyleSetMargin(node, YGEdgeRight,
                ((layout.marginEdgeMask & (1u << 2u)) != 0u ? layout.marginEdges.z : layout.margin.x) * scale);
            YGNodeStyleSetMargin(node, YGEdgeBottom,
                ((layout.marginEdgeMask & (1u << 3u)) != 0u ? layout.marginEdges.w : layout.margin.y) * scale);
        }
        else if (layout.margin.x > 0.0f || layout.margin.y > 0.0f)
        {
            YGNodeStyleSetMargin(node, YGEdgeLeft, layout.margin.x * scale);
            YGNodeStyleSetMargin(node, YGEdgeRight, layout.margin.x * scale);
            YGNodeStyleSetMargin(node, YGEdgeTop, layout.margin.y * scale);
            YGNodeStyleSetMargin(node, YGEdgeBottom, layout.margin.y * scale);
        }

        if (layout.flexGrow > 0.0f)
            YGNodeStyleSetFlexGrow(node, layout.flexGrow);
        if (layout.flexShrink > 0.0f)
            YGNodeStyleSetFlexShrink(node, layout.flexShrink);
        if (units.flexBasis == UILengthUnit::Percent)
            YGNodeStyleSetFlexBasisPercent(node, layout.flexBasis);
        else if (layout.flexBasis >= 0.0f)
            YGNodeStyleSetFlexBasis(node, layout.flexBasis * scale);
        else
            YGNodeStyleSetFlexBasisAuto(node);
        YGNodeStyleSetAlignSelf(node, ToAlignSelf(layout.alignSelf));
        YGNodeStyleSetDisplay(node, ToDisplay(layout.display));
        YGNodeStyleSetOverflow(node, ToOverflow(layout.overflow));
        if (layout.positionType == UIPositionType::Absolute)
            YGNodeStyleSetPositionType(node, YGPositionTypeAbsolute);

        if (layout.aspectRatio > 0.0f)
            YGNodeStyleSetAspectRatio(node, layout.aspectRatio);
    }
} // namespace

void YogaLayoutEngine::Attach(const UIElement& root)
{
    m_impl->root = &root;

    // An element owns its LayoutNode, so this only creates nodes for elements that have none. A caller that
    // rebuilds its tree every frame therefore creates a fresh tree every frame, and a caller that keeps its
    // tree keeps the Yoga nodes in it -- the dirty tracker decides how much of it is re-resolved.
    const auto visit = [this](const UIElement& element, YGNodeRef parent,
        const UILayoutParams* parentLayout, const size_t elementIndex, auto&& self) -> void
    {
        const_cast<UIElement&>(element).EnsureLayoutNode();
        auto* layoutNode = element.GetLayoutNode();
        auto* yg = layoutNode->GetYogaNode();
        if (yg == nullptr)
            return;

        if (parent != nullptr)
        {
            // Re-attaching must not insert a node that already has an owner: Yoga throws "Child already has a
            // owner, it must be removed first". A scale change re-runs Attach to rewrite every scaled extent,
            // and the tree is the same tree, so the nodes are already in place.
            if (YGNodeGetOwner(yg) == nullptr)
                YGNodeInsertChild(parent, yg, YGNodeGetChildCount(parent));
        }

        const auto& elementLayout = element.GetLayout();
        ApplyLayoutStyle(yg, elementLayout, m_scale);
        size_t childIndex = 0u;
        // A grid's column widths belong to its cells, not to the grid node. Yoga expresses a grid as a
        // wrapping row, so each cell's width has to be written onto the child here -- the child's own
        // layout record says nothing about which column it lands in. Without this the grid only knew
        // its column widths while measuring (ResolveGridColumns) and the arrange pass left every cell
        // to size itself by content, which is the zero-width cell the grid geometry tests report.
        if (parentLayout != nullptr && parentLayout->mode == UILayoutMode::Grid)
        {
            const auto columns = std::max(1u, parentLayout->gridColumns);
            const auto columnIndex = elementIndex % columns;
            if (parentLayout->gridColumnWidths.size() == columns)
            {
                const auto& column = parentLayout->gridColumnWidths[columnIndex];
                if (column.kind == UIGridColumnKind::Fixed)
                {
                    YGNodeStyleSetWidth(yg, std::max(0.0f, column.extent) * m_scale);
                }
                else if (column.kind == UIGridColumnKind::Proportional ||
                    column.kind == UIGridColumnKind::Stretch)
                {
                    // Flex-grow alone makes this cell take the leftover width on the row it lands in, so
                    // the same column could end up a different width on a later row. A basis of zero plus
                    // grow keeps the split decided by the grid rather than by what each row contains.
                    YGNodeStyleSetFlexBasisPercent(yg, 0.0f);
                    YGNodeStyleSetFlexGrow(yg, std::max(0.0f, column.weight));
                }
            }
            else
            {
                // No usable specification: the columns divide the width equally, matching ResolveGridColumns.
                // The basis has to be the column's share, not zero: with a zero basis a wrapping row keeps
                // accepting cells until the free space runs out, so a four-cell two-column grid ended up
                // on one row instead of breaking after the second cell.
                YGNodeStyleSetFlexBasisPercent(yg, 100.0f / static_cast<float>(columns));
                YGNodeStyleSetFlexGrow(yg, 1.0f);
            }
        }

        const bool revealChildren = element.AreChildrenRevealed();
        for (const auto& child : element.GetChildren())
        {
            if (child)
            {
                self(*child, yg, &elementLayout, childIndex, self);
                if (!revealChildren)
                {
                    if (auto* childNode = child->GetLayoutNode(); childNode != nullptr)
                        YGNodeStyleSetDisplay(childNode->GetYogaNode(), YGDisplayNone);
                }
            }
            ++childIndex;
        }
    };

    // The root has no parent. Its node is the whole surface, so it is sized by Calculate rather than by style.
    visit(root, nullptr, nullptr, 0u, visit);
}

bool YogaLayoutEngine::Calculate(const float surfaceWidth, const float surfaceHeight, const float scale)
{
    if (m_impl->root == nullptr || surfaceWidth <= 0.0f || surfaceHeight <= 0.0f)
        return false;

    auto* rootNode = m_impl->root->GetLayoutNode();
    if (rootNode == nullptr || rootNode->GetYogaNode() == nullptr)
        return false;

    // A scale change re-resolves everything: every extent written into Yoga was scaled by the previous one.
    if (scale != m_scale)
    {
        m_scale = scale;
        m_dirty.MarkAll();
        Attach(*m_impl->root);
    }
    if (surfaceWidth != m_surfaceWidth || surfaceHeight != m_surfaceHeight)
        m_dirty.MarkAll();

    // Nothing owed means the previous layout still stands. Reporting true keeps the caller's flow unchanged;
    // it then reads the same boxes it read last frame.
    if (!m_dirty.IsWholeTreeDirty())
    {
        m_surfaceWidth = surfaceWidth;
        m_surfaceHeight = surfaceHeight;
        return m_hasLayout;
    }

    // The attached root is the surface boundary. Its authored child layout
    // remains intact, but its own width/height always match the host surface.
    YGNodeStyleSetWidth(rootNode->GetYogaNode(), surfaceWidth * m_scale);
    YGNodeStyleSetHeight(rootNode->GetYogaNode(), surfaceHeight * m_scale);
    YGNodeCalculateLayout(rootNode->GetYogaNode(),
        surfaceWidth * m_scale, surfaceHeight * m_scale, YGDirectionLTR);

    // Yoga's wrapping flex rows can distribute a zero-basis Stretch column
    // differently on a later row when the row has a different intrinsic width.
    // Resolve every grid against its computed parent width, write exact cell
    // widths, and calculate once more so each logical column is stable across
    // all rows.
    const auto stabilizeGridWidths = [this, surfaceWidth](const UIElement& element, const auto& self) -> void
    {
        auto* node = element.GetLayoutNode();
        if (node != nullptr && element.GetLayout().mode == UILayoutMode::Grid)
        {
            const auto columns = std::max(1u, element.GetLayout().gridColumns);
            const auto availableWidth = (&element == m_impl->root)
                ? surfaceWidth
                : node->GetWidth() / m_scale;
            const auto widths = ResolveGridColumnsForYoga(element.GetLayout(), availableWidth);
            size_t childIndex = 0u;
            for (const auto& child : element.GetChildren())
            {
                if (child != nullptr && !widths.empty())
                {
                    auto* childNode = child->GetLayoutNode();
                    if (childNode != nullptr)
                    {
                        YGNodeStyleSetFlexGrow(childNode->GetYogaNode(), 0.0f);
                        YGNodeStyleSetFlexBasisAuto(childNode->GetYogaNode());
                        YGNodeStyleSetWidth(
                            childNode->GetYogaNode(), widths[childIndex % columns] * m_scale);
                    }
                }
                ++childIndex;
            }
        }
        for (const auto& child : element.GetChildren())
            if (child != nullptr)
                self(*child, self);
    };
    stabilizeGridWidths(*m_impl->root, stabilizeGridWidths);

    // Nested anchors need the parent's resolved size before the second Yoga pass.
    const auto stabilizeAnchors = [this](const UIElement& element, float parentWidth, float parentHeight, const auto& self) -> void
    {
        for (const auto& child : element.GetChildren())
        {
            if (child == nullptr || child->GetLayoutNode() == nullptr)
                continue;
            auto* node = child->GetLayoutNode()->GetYogaNode();
            const auto& layout = child->GetLayout();
            const float spanX = layout.anchorMax.x - layout.anchorMin.x;
            const float spanY = layout.anchorMax.y - layout.anchorMin.y;
            const bool anchored = layout.mode == UILayoutMode::Absolute && (spanX > 0.0001f || spanY > 0.0001f);
            if (anchored)
                YGNodeStyleSetPositionType(node, YGPositionTypeAbsolute);

            float width = YGNodeLayoutGetWidth(node);
            float height = YGNodeLayoutGetHeight(node);
            if (spanX > 0.0001f)
            {
                width = (std::max)(0.0f, spanX * parentWidth + (layout.offsetMax.x - layout.offsetMin.x) * m_scale);
                YGNodeStyleSetFlexGrow(node, 0.0f);
                YGNodeStyleSetFlexBasisAuto(node);
                YGNodeStyleSetWidth(node, width);
                if (anchored && (layout.positionEdgeMask & 1u) == 0u)
                    YGNodeStyleSetPosition(node, YGEdgeLeft, layout.anchorMin.x * parentWidth + layout.offsetMin.x * m_scale);
            }
            if (spanY > 0.0001f)
            {
                height = (std::max)(0.0f, spanY * parentHeight + (layout.offsetMax.y - layout.offsetMin.y) * m_scale);
                YGNodeStyleSetHeight(node, height);
                if (anchored && (layout.positionEdgeMask & 2u) == 0u)
                    YGNodeStyleSetPosition(node, YGEdgeTop, layout.anchorMin.y * parentHeight + layout.offsetMin.y * m_scale);
            }
            if (!child->GetChildren().empty())
                self(*child, width, height, self);
        }
    };
    stabilizeAnchors(*m_impl->root, surfaceWidth * m_scale, surfaceHeight * m_scale, stabilizeAnchors);
    // The attached root is the surface boundary. Its authored child layout
    // remains intact, but its own width/height always match the host surface.
    YGNodeStyleSetWidth(rootNode->GetYogaNode(), surfaceWidth * m_scale);
    YGNodeStyleSetHeight(rootNode->GetYogaNode(), surfaceHeight * m_scale);
    YGNodeCalculateLayout(rootNode->GetYogaNode(),
        surfaceWidth * m_scale, surfaceHeight * m_scale, YGDirectionLTR);

    // Every node now has a box, so every node reports one. A node inside a collapsed subtree is never
    // measured by Yoga and keeps answering zero, which is why the flag is per node rather than implied by
    // the engine having run.
    const auto markComputed = [](const UIElement& element, auto&& self) -> void
    {
        if (auto* node = element.GetLayoutNode(); node != nullptr)
            node->SetHasComputedLayout(true);
        for (const auto& child : element.GetChildren())
        {
            if (child)
                self(*child, self);
        }
    };
    markComputed(*m_impl->root, markComputed);

    m_surfaceWidth = surfaceWidth;
    m_surfaceHeight = surfaceHeight;
    m_hasLayout = true;
    m_dirty.ClearAfterLayout();
    return true;
}

float YogaLayoutEngine::GetRootWidth() const
{
    if (m_impl->root == nullptr)
        return 0.0f;
    const auto* node = m_impl->root->GetLayoutNode();
    return node != nullptr ? node->GetWidth() : 0.0f;
}

float YogaLayoutEngine::GetRootHeight() const
{
    if (m_impl->root == nullptr)
        return 0.0f;
    const auto* node = m_impl->root->GetLayoutNode();
    return node != nullptr ? node->GetHeight() : 0.0f;
}
} // namespace NLS::UI
