#include "Panels/SceneViewOverlayDrag.h"

#include <algorithm>
#include <array>

namespace NLS::Editor
{
namespace
{
using Dock = SceneViewOverlayDock;
using Section = SceneViewOverlaySection;
using Kind = OverlayDropZoneKind;

constexpr float kEdge = 6.0f;
constexpr float kCorner = 44.0f;
constexpr float kPanel = 20.0f;
constexpr float kGap = 4.0f;
constexpr float kMarker = 2.0f;

bool Horizontal(Dock dock)
{
    return dock == Dock::TopToolbar || dock == Dock::BottomToolbar;
}

bool Dynamic(Dock dock)
{
    return dock == Dock::LeftDynamicPanel || dock == Dock::RightDynamicPanel;
}

bool Contains(Maths::Rect r, Maths::Vector2 p)
{
    return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
}

struct Container
{
    std::vector<const OverlayDropCandidate*> items;
    Maths::Rect bounds{};
    bool before = false;
    bool after = false;

    void Add(const OverlayDropCandidate& item)
    {
        const auto r = item.rect;
        if (items.empty())
            bounds = r;
        const float x = (std::min)(bounds.x, r.x);
        const float y = (std::min)(bounds.y, r.y);
        bounds = {x, y, (std::max)(bounds.x + bounds.width, r.x + r.width) - x, (std::max)(bounds.y + bounds.height, r.y + r.height) - y};
        items.push_back(&item);
        before |= item.section == Section::Before;
        after |= item.section == Section::After;
    }
};

Maths::Rect Intersect(Maths::Rect a, Maths::Rect b)
{
    const auto x = (std::max)(a.x, b.x);
    const auto y = (std::max)(a.y, b.y);
    return {x, y, (std::min)(a.x + a.width, b.x + b.width) - x, (std::min)(a.y + a.height, b.y + b.height) - y};
}

Maths::Rect Marker(Dock dock, Maths::Rect rect, float coordinate, Maths::Vector2 size)
{
    if (Horizontal(dock))
        return {coordinate - kMarker / 2, rect.y, kMarker, rect.height};
    const bool column = dock == Dock::LeftColumn || dock == Dock::RightColumn;
    const float width = column && size.x > 0 ? size.x : (Dynamic(dock) ? (std::max)(rect.width, size.x) : rect.width);
    const bool right = dock == Dock::RightColumn || dock == Dock::RightDynamicPanel;
    return {rect.x + (right ? rect.width - width : 0.0f), coordinate - kMarker / 2, width, kMarker};
}
} // namespace

Maths::Vector2 ConstrainOverlayPointer(Maths::Vector2 pointer, Maths::Rect viewport)
{
    const auto axis = [](float p, float start, float length)
    {
        const float margin = (std::min)(0.001f, length * 0.5f);
        return length > 0 ? (std::clamp)(p, start + margin, start + length - margin) : start;
    };
    return {axis(pointer.x, viewport.x, viewport.width), axis(pointer.y, viewport.y, viewport.height)};
}

OverlayDropTarget ResolveOverlayDropTarget(Maths::Vector2 pointer, Maths::Rect view, std::span<const OverlayDropCandidate> candidates,
                                           std::string_view draggingId, Maths::Vector2 draggedSize, bool leftToolbar, bool rightToolbar)
{
    OverlayDropTarget target;
    if (view.width <= 0 || view.height <= 0)
        return target;

    std::array<Container, static_cast<size_t>(Dock::RightDynamicPanel) + 1> containers;
    const auto container = [&](Dock zone) -> Container&
    { return containers[static_cast<size_t>(zone)]; };
    for (const auto& item : candidates)
    {
        if ((item.id == draggingId && !item.origin) || item.zone == Dock::Floating || item.rect.width <= 0 || item.rect.height <= 0)
            continue;
        container(item.zone).Add(item);
    }

    const auto add = [&](Dock zone, Kind kind, Maths::Rect rect, Section section = Section::Before)
    {
        rect = Intersect(rect, view);
        if (rect.width > 0 && rect.height > 0)
            target.regions.push_back({zone, rect, kind, section});
    };
    const float right = view.x + view.width;
    const float bottom = view.y + view.height;
    const float edge = (std::min)({kEdge, view.width * 0.1f, view.height * 0.1f});
    const auto& topRow = container(Dock::TopToolbar);
    const auto& bottomRow = container(Dock::BottomToolbar);
    constexpr float divider = SceneViewOverlayLayout::DockBounds::Divider;
    const float top = topRow.items.empty() ? view.y + edge : topRow.bounds.y + topRow.bounds.height + divider;
    const float end = bottomRow.items.empty() ? bottom - edge : bottomRow.bounds.y - divider;
    if (topRow.items.empty())
        add(Dock::TopToolbar, Kind::Toolbar, {view.x, view.y, view.width, edge});
    if (bottomRow.items.empty())
        add(Dock::BottomToolbar, Kind::Toolbar, {view.x, end, view.width, edge});

    // Empty toolbar targets sit outside the anchored area. Occupied containers contribute
    // their actual cross-axis extent, including any user-resized dynamic panel.
    for (bool left : {true, false})
    {
        const auto vertical = left ? Dock::LeftToolbar : Dock::RightToolbar;
        const auto dynamic = left ? Dock::LeftDynamicPanel : Dock::RightDynamicPanel;
        const auto column = left ? Dock::LeftColumn : Dock::RightColumn;
        const auto& tools = container(vertical);
        const auto& panel = container(dynamic);
        const auto& anchored = container(column);
        if (tools.items.empty())
            add(vertical, Kind::Toolbar, {left ? view.x : right - edge, top, edge, end - top});

        float inset = tools.items.empty() ? edge : 0.0f;
        for (const auto* strip : {&tools, &panel})
            if (!strip->items.empty())
                inset = (std::max)(inset, left ? strip->bounds.x + strip->bounds.width - view.x : right - strip->bounds.x);
        const float gap = (std::min)({kGap, view.width * 0.04f, (end - top) * 0.04f});
        const float corner = (std::min)({kCorner, (end - top) * 0.24f, view.width * 0.24f});
        const auto sideRect = [&](float y, float width, float height)
        {
            return Maths::Rect{left ? view.x + inset + gap : right - inset - gap - width, y, width, height};
        };
        float startY = top + gap;
        float endY = end - gap;
        if (!anchored.before)
        {
            add(column, Kind::Column, sideRect(startY, corner, corner));
            startY += corner + gap;
        }
        if (!anchored.after)
        {
            add(column, Kind::Column, sideRect(endY - corner, corner, corner), Section::After);
            endY -= corner + gap;
        }
        if (panel.items.empty())
            add(dynamic, Kind::DynamicPanel, sideRect(startY, (std::min)(kPanel, corner), endY - startY));
    }

    for (auto& group : containers)
    {
        if (group.items.empty())
            continue;
        const auto dock = group.items.front()->zone;
        const bool horizontal = Horizontal(dock);
        const bool dynamic = Dynamic(dock);
        const bool toolbar = horizontal || dock == Dock::LeftToolbar || dock == Dock::RightToolbar;
        const auto& bounds = group.bounds;
        const auto band = horizontal ? Maths::Rect{view.x, bounds.y, view.width, bounds.height} : Maths::Rect{bounds.x, top, bounds.width, end - top};
        float first = horizontal ? band.x : band.y;
        float last = first + (horizontal ? band.width : band.height);
        for (const auto* item : group.items)
        {
            const auto& r = item->rect;
            const auto kind = item->origin ? Kind::Origin : Kind::Overlay;
            add(dock, kind, Intersect(r, band), item->section);
            const float start = horizontal ? r.x : r.y;
            const float finish = start + (horizontal ? r.width : r.height);
            if (item->section == Section::Before || dynamic)
                first = (std::max)(first, finish);
            else
                last = (std::min)(last, start);
        }
        const bool panelToolbar = dock == Dock::LeftDynamicPanel ? leftToolbar : rightToolbar;
        if ((!toolbar && !(dynamic && panelToolbar)) || last <= first)
            continue;
        const float mid = dynamic ? last : (first + last) * 0.5f;
        const auto spacer = [&](float from, float to, Section section)
        {
            const auto rect = horizontal ? Maths::Rect{from, band.y, to - from, band.height} : Maths::Rect{band.x, from, band.width, to - from};
            const bool disabled = std::any_of(group.items.begin(), group.items.end(), [&](const auto* item)
                                              {
                if (!item->origin || item->section != section)
                    return false;
                const auto& r = item->rect;
                const float start = horizontal ? r.x : r.y;
                return section == Section::Before ? start + (horizontal ? r.width : r.height) == first : start == last; });
            if (!disabled)
                add(dock, Kind::Spacer, rect, section);
        };
        spacer(first, mid, Section::Before);
        if (!dynamic)
            spacer(mid, last, Section::After);
    }

    OverlayDropRegion* picked = nullptr;
    for (auto& region : target.regions)
        if (Contains(region.bounds, pointer) && (!picked || region.kind < picked->kind))
            picked = &region;
    if (!picked)
        return target;
    picked->hovered = true;
    target.valid = true;
    target.kind = picked->kind;
    target.zone = picked->zone;
    target.section = picked->section;
    const auto& group = container(target.zone);
    const bool horizontal = Horizontal(target.zone);
    if (target.kind == Kind::Overlay)
    {
        const auto hit = std::find_if(group.items.begin(), group.items.end(), [&](const auto* item)
                                      { return !item->origin && item->section == target.section && Contains(item->rect, pointer); });
        const auto& item = **hit;
        target.targetId = item.id;
        const auto& r = item.rect;
        const float start = horizontal ? r.x : r.y;
        const float length = horizontal ? r.width : r.height;
        const bool after = (horizontal ? pointer.x : pointer.y) >= start + length * 0.5f;
        // Nullus persists both sections in visual order, including the trailing group.
        target.index = static_cast<int>(std::count_if(group.items.begin(), group.items.end(), [&](const auto* other)
                                                      { return !other->origin && other->section == item.section && (other->order < item.order || (other->order == item.order && other->id < item.id)); }))
                       + (after ? 1 : 0);
        target.indicator = Marker(target.zone, r, start + (after ? length : 0.0f), draggedSize);
    }
    if (target.kind == Kind::Spacer)
    {
        const bool before = target.section == Section::Before;
        if (before)
            target.index = static_cast<int>(std::count_if(group.items.begin(), group.items.end(), [](const auto* item)
                                                          { return !item->origin && item->section == Section::Before; }));
        const auto& r = picked->bounds;
        const float start = horizontal ? r.x : r.y;
        const float length = horizontal ? r.width : r.height;
        target.spacer = r;
        target.indicator = Marker(target.zone, r, start + (before ? 0 : length), draggedSize);
    }
    return target;
}
} // namespace NLS::Editor
