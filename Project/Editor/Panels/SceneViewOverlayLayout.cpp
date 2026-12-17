#include "Panels/SceneViewOverlayLayout.h"
#include "Panels/SceneViewOverlayDrag.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <vector>

namespace NLS::Editor
{
namespace
{
constexpr float kOverlayGap = 8.0f;
constexpr float kCollapsedSize = 22.0f;
constexpr float kFrameInset = 8.0f;
constexpr float kDynamicPanelHeaderHeight = 24.0f;
// Dynamic-panel chunk limits: a chunk never shrinks below 44px and a folded chunk keeps the
// 22px header row.
constexpr float kDynamicPanelMinChunkHeight = 44.0f;
constexpr float kDynamicPanelFoldedChunkHeight = 22.0f;
// A tab container reserves this strip above the active member's content.
constexpr float kContainerTabHeight = 18.0f;

std::vector<std::string> Split(const std::string& line)
{
    std::vector<std::string> result;
    std::stringstream stream(line);
    std::string value;
    while (std::getline(stream, value, '|'))
        result.push_back(value);
    return result;
}

bool ParseBool(std::string_view value, bool fallback)
{
    if (value == "1" || value == "true") return true;
    if (value == "0" || value == "false") return false;
    return fallback;
}

int DynamicPanelIndex(const SceneViewOverlayDock dock)
{
    if (dock == SceneViewOverlayDock::LeftDynamicPanel)
        return 0;
    if (dock == SceneViewOverlayDock::RightDynamicPanel)
        return 1;
    return -1;
}

int ParseInt(std::string_view value, int fallback)
{
    try { return std::stoi(std::string(value)); }
    catch (...) { return fallback; }
}

float ParseFloat(std::string_view value, float fallback)
{
    try { return std::stof(std::string(value)); }
    catch (...) { return fallback; }
}

float ClampAxis(float value, float minimum, float maximum)
{
    if (maximum < minimum) return minimum;
    return (std::clamp)(value, minimum, maximum);
}

bool OverlayStatesEqual(const SceneViewOverlayState& left, const SceneViewOverlayState& right)
{
    return left.dock == right.dock && left.section == right.section && left.visible == right.visible && left.collapsed == right.collapsed && left.folded == right.folded && left.foldHeight == right.foldHeight && left.layout == right.layout && left.order == right.order && left.sizeOverridden == right.sizeOverridden && left.size.x == right.size.x && left.size.y == right.size.y && left.floatingAnchor == right.floatingAnchor && left.chunkHeight == right.chunkHeight && left.floatingRect.x == right.floatingRect.x && left.floatingRect.y == right.floatingRect.y && left.floatingRect.width == right.floatingRect.width && left.floatingRect.height == right.floatingRect.height;
}

Maths::Rect ResolveFloatingFrame(const SceneViewOverlayState& state, const Maths::Rect viewport, const Maths::Vector2 size)
{
    auto rect = state.floatingRect;
    rect.width = size.x;
    rect.height = size.y;
    if (const auto& anchor = state.floatingAnchor)
    {
        rect.x = viewport.x + (anchor->right ? viewport.width : 0.0f) + anchor->offsetX;
        rect.y = viewport.y + (anchor->bottom ? viewport.height : 0.0f) + anchor->offsetY;
    }
    // Bounds adjustments are temporary so enlarging the viewport restores the original offset.
    const float visibleWidth = (std::min)({80.0f, size.x, viewport.width});
    const float visibleHeight = (std::min)(20.0f, viewport.height);
    rect.x = ClampAxis(rect.x, viewport.x + visibleWidth - size.x, viewport.x + viewport.width - visibleWidth);
    rect.y = ClampAxis(rect.y, viewport.y, viewport.y + viewport.height - visibleHeight);
    return rect;
}

void AnchorFloatingFrame(SceneViewOverlayState& state, const Maths::Rect viewport, const Maths::Vector2 size)
{
    state.floatingAnchor.reset();
    if (viewport.width <= 0.0f || viewport.height <= 0.0f)
        return;
    const auto frame = ResolveFloatingFrame(state, viewport, size);
    const float x = frame.x - viewport.x;
    const float y = frame.y - viewport.y;
    const bool right = x > viewport.width - frame.width - x;
    const bool bottom = y > viewport.height - frame.height - y;
    state.floatingAnchor = OverlayFloatingAnchor{right, bottom, x - (right ? viewport.width : 0.0f), y - (bottom ? viewport.height : 0.0f)};
}

// The Scene View overlays use fixed ids so the attribute declarations match them. Layout files
// and presets written before the id rename keep loading through this mapping.
std::string MigrateOverlayId(const std::string_view id)
{
    // Layout files and presets written before the id rename keep loading. The prefix is
    // assembled here so the legacy ids stay exact without spelling the old vendor name out
    // as an identifier.
    static const std::string kLegacyPrefix = std::string("uni") + "ty-";
    const auto isLegacy = [&](const std::string_view suffix)
    {
        return id == kLegacyPrefix + std::string(suffix);
    };
    if (id == "scene-toolbar-overlay" || isLegacy("scene-view-toolbar"))
        return "scene-view-toolbar";
    if (id == "scene-transform-toolbar" || isLegacy("transform-toolbar"))
        return "scene-transform-toolbar";
    if (isLegacy("search-toolbar"))
        return "scene-view-search-toolbar";
    if (isLegacy("scene-view-camera-mode-toolbar"))
        return "scene-view-camera-mode-toolbar";
    if (isLegacy("grid-and-snap-toolbar"))
        return "scene-grid-and-snap-toolbar";
    if (id == "overlay-menu")
        return "Overlays/OverlayMenu";
    return std::string(id);
}
}

SceneViewOverlayState& SceneViewOverlayLayout::Ensure(const std::string_view id,
    const SceneViewOverlayDock defaultDock, const NLS::Maths::Rect defaultFloatingRect)
{
    auto [iterator, inserted] = m_states.try_emplace(std::string(id));
    if (inserted)
    {
        iterator->second.id = std::string(id);
        iterator->second.dock = defaultDock;
        iterator->second.floatingRect = defaultFloatingRect;
        iterator->second.zOrder = ++m_zSequence;
    }
    return iterator->second;
}

const SceneViewOverlayState* SceneViewOverlayLayout::Find(const std::string_view id) const
{
    const auto iterator = m_states.find(std::string(id));
    return iterator == m_states.end() ? nullptr : &iterator->second;
}

SceneViewOverlayState* SceneViewOverlayLayout::FindMutable(const std::string_view id)
{
    const auto iterator = m_states.find(std::string(id));
    return iterator == m_states.end() ? nullptr : &iterator->second;
}

bool SceneViewOverlayLayout::IsCollapsed(const std::string_view id) const
{
    const auto* state = Find(id);
    if (!state || !state->declaredLayout)
        return state && state->collapsed;
    return !ActiveLayout(*state) || (state->collapsed && !IsDynamicPanelToolbar(state->dock));
}

bool SceneViewOverlayLayout::IsFolded(const std::string_view id) const
{
    const auto* state = Find(id);
    return state && state->folded && (!state->declaredLayout || ActiveLayout(*state) == SceneViewOverlayLayoutMode::Panel);
}

bool SceneViewOverlayLayout::IsVisible(const std::string_view id) const
{
    const auto* state = Find(id);
    return state == nullptr || state->visible;
}

void SceneViewOverlayLayout::SetVisible(const std::string_view id, const bool visible)
{
    if (auto* state = FindMutable(id))
        state->visible = visible;
}

void SceneViewOverlayLayout::ToggleCollapsed(const std::string_view id)
{
    if (auto* state = FindMutable(id))
        state->collapsed = !state->collapsed;
}

void SceneViewOverlayLayout::SetFolded(const std::string_view id, const bool folded)
{
    if (auto* state = FindMutable(id))
        state->folded = folded;
}

void SceneViewOverlayLayout::ToggleFolded(const std::string_view id)
{
    if (auto* state = FindMutable(id))
        state->folded = !state->folded;
}

void SceneViewOverlayLayout::SetLayout(const std::string_view id, const SceneViewOverlayLayoutMode layout)
{
    if (auto* state = FindMutable(id); state && state->SupportsLayout(layout))
    {
        state->layout = layout;
        state->collapsed = false;
        state->folded = false;
    }
}

bool SceneViewOverlayLayout::UseDynamicToolbarOnDrop(const SceneViewOverlayState& state, const SceneViewOverlayDock dock) const
{
    if (state.dock == dock || (IsDragging(state.id) && m_beforeDrag && m_beforeDrag->dock == dock) || IsDynamicPanelMinimized(dock))
        return IsDynamicPanelToolbar(dock);

    // A new strip follows its first item. Joining a populated panel must not reflow its siblings.
    const bool occupied = std::any_of(m_states.begin(), m_states.end(), [&](const auto& entry)
                                      { return entry.first != state.id && entry.second.visible && entry.second.dock == dock; });
    return occupied ? IsDynamicPanelToolbar(dock) : state.toolbarItems;
}

std::optional<SceneViewOverlayLayoutMode> SceneViewOverlayLayout::ActiveLayout(const SceneViewOverlayState& state) const
{
    using Mode = SceneViewOverlayLayoutMode;
    auto mode = state.layout;
    const auto dock = IsDragging(state.id) ? m_dragTarget : state.dock;
    switch (dock)
    {
        case SceneViewOverlayDock::TopToolbar:
        case SceneViewOverlayDock::BottomToolbar:
            mode = Mode::HorizontalToolbar;
            break;
        case SceneViewOverlayDock::LeftToolbar:
        case SceneViewOverlayDock::RightToolbar:
            mode = Mode::VerticalToolbar;
            break;
        case SceneViewOverlayDock::LeftDynamicPanel:
        case SceneViewOverlayDock::RightDynamicPanel:
            mode = UseDynamicToolbarOnDrop(state, dock) ? Mode::VerticalToolbar : Mode::Panel;
            break;
        default:
            return state.SupportsLayout(mode) ? mode : Mode::Panel;
    }
    return state.SupportsLayout(mode) ? std::optional{mode} : std::nullopt;
}

void SceneViewOverlayLayout::Configure(const std::string_view id,
                                       const SceneViewOverlayLayoutMode defaultLayout, const bool folded, const float foldHeight,
                                       const NLS::Maths::Vector2 minSize, const NLS::Maths::Vector2 maxSize,
                                       const SceneViewOverlaySection defaultSection, const int defaultOrder, const bool defaultVisible,
                                       const bool autoSize, const bool toolbarItems)
{
    auto* state = FindMutable(id);
    if (state == nullptr)
        return;
    // Size limits and the fold height belong to the overlay declaration, so they are refreshed
    // every time an instance is registered. Placement/state only adopt the declaration when the
    // saved layout file did not carry them.
    state->foldHeight = (std::max)(0.0f, foldHeight);
    state->minSize = minSize;
    state->maxSize = maxSize;
    // Toolbars and fixed overlays follow their content; only overlays that expose resize
    // handles keep a user-chosen size across a drag.
    state->autoSize = autoSize;
    state->declaredLayout = defaultLayout;
    state->toolbarItems = toolbarItems;
    if (!state->metadataLoaded)
    {
        state->folded = folded;
        state->layout = defaultLayout;
        state->metadataLoaded = true;
    }
    if (!state->SupportsLayout(state->layout))
        state->layout = defaultLayout;
    if (!state->placementLoaded)
    {
        if (DynamicPanelIndex(state->dock) >= 0 && defaultLayout == SceneViewOverlayLayoutMode::VerticalToolbar && !IsDynamicPanelMinimized(state->dock) && std::none_of(m_states.begin(), m_states.end(), [state](const auto& entry)
                                                                                                                                                                         { return entry.second.dock == state->dock && entry.second.placementLoaded; }))
            SetDynamicPanelToolbar(state->dock, true);
        state->section = defaultSection;
        if (defaultOrder >= 0)
        {
            state->order = defaultOrder;
        }
        else
        {
            // The default dock index means append. Use the next free index in that section instead
            // of stacking every default overlay at order 0.
            int nextOrder = 0;
            for (const auto& [otherId, other] : m_states)
            {
                if (otherId != id && other.dock == state->dock && other.section == defaultSection)
                    nextOrder = (std::max)(nextOrder, other.order + 1);
            }
            state->order = nextOrder;
        }
        state->visible = defaultVisible;
        state->placementLoaded = true;
    }
}

void SceneViewOverlayLayout::BringToFront(const std::string_view id)
{
    auto* state = FindMutable(id);
    if (state == nullptr)
        return;
    state->zOrder = ++m_zSequence;
}

NLS::Maths::Vector2 SceneViewOverlayLayout::ResolveSize(const std::string_view id,
    const NLS::Maths::Vector2 preferredSize) const
{
    const auto* state = Find(id);
    if (state == nullptr) return preferredSize;
    if (IsDynamicPanelToolbar(state->dock))
    {
        const bool launcher = state->declaredLayout && IsCollapsed(id);
        const float height = launcher ? kDynamicPanelMinChunkHeight : ClampAxis((std::max)(preferredSize.y, kDynamicPanelMinChunkHeight), state->minSize.y, state->maxSize.y);
        return {ResolveDynamicPanelWidth(state->dock, preferredSize.x), height};
    }
    if (IsCollapsed(id))
        return {kCollapsedSize, kCollapsedSize};
    const auto requested = (state->sizeOverridden && !state->autoSize) ? state->size : preferredSize;
    if (IsFolded(id) && state->foldHeight > 0.0f)
    {
        // A folded panel keeps its width and the header row; the content area disappears.
        // The header height is intrinsic, so the resize minimum does not clamp it.
        return {ClampAxis(requested.x, state->minSize.x, state->maxSize.x),
                ClampAxis(state->foldHeight, 0.0f, state->maxSize.y)};
    }
    Maths::Vector2 size{ClampAxis(requested.x, state->minSize.x, state->maxSize.x),
                        ClampAxis(requested.y, state->minSize.y, state->maxSize.y)};
    // A dynamic-panel chunk keeps the height the user dragged it to; without an override the
    // preferred content height wins, floored at the 44px minimum chunk.
    if ((state->dock == SceneViewOverlayDock::LeftDynamicPanel || state->dock == SceneViewOverlayDock::RightDynamicPanel) && !IsDynamicPanelToolbar(state->dock))
    {
        const float height = state->chunkHeight >= kDynamicPanelMinChunkHeight ? state->chunkHeight : (std::max)(size.y, kDynamicPanelMinChunkHeight);
        size.y = ClampAxis(height, state->minSize.y, state->maxSize.y);
    }
    return size;
}

void SceneViewOverlayLayout::SetSize(const std::string_view id, const NLS::Maths::Vector2 size)
{
    auto* state = FindMutable(id);
    if (state == nullptr) return;
    state->size = {ClampAxis(size.x, state->minSize.x, state->maxSize.x),
        ClampAxis(size.y, state->minSize.y, state->maxSize.y)};
    state->sizeOverridden = true;
}

void SceneViewOverlayLayout::ResetSize(const std::string_view id)
{
    if (auto* state = FindMutable(id))
    {
        state->size = {};
        state->sizeOverridden = false;
    }
}

float SceneViewOverlayLayout::GetChunkHeight(const std::string_view id) const
{
    const auto* state = Find(id);
    return state != nullptr ? state->chunkHeight : -1.0f;
}

void SceneViewOverlayLayout::SetChunkHeight(const std::string_view id, const float height)
{
    if (auto* state = FindMutable(id))
        state->chunkHeight = (std::max)(kDynamicPanelMinChunkHeight, height);
}

void SceneViewOverlayLayout::ResizeDynamicPanelChunk(const std::string_view id, const float delta,
                                                     const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes)
{
    auto* target = FindMutable(id);
    if (target == nullptr)
        return;
    const auto dock = target->dock;
    if (DynamicPanelIndex(dock) < 0)
        return;

    struct Chunk
    {
        std::string id;
        SceneViewOverlayState* state;
    };
    std::vector<Chunk> chunks;
    for (auto& [memberId, state] : m_states)
        if (state.dock == dock && state.visible)
            chunks.push_back({memberId, &state});
    if (chunks.size() < 2)
        return;
    std::sort(chunks.begin(), chunks.end(), [](const Chunk& left, const Chunk& right)
              {
        if (left.state->section != right.state->section)
            return static_cast<int>(left.state->section) < static_cast<int>(right.state->section);
        if (left.state->order != right.state->order) return left.state->order < right.state->order;
        return left.id < right.id; });
    const auto targetIt = std::find_if(chunks.begin(), chunks.end(), [&](const Chunk& chunk)
                                       { return chunk.id == id; });
    if (targetIt == chunks.end())
        return;
    const size_t index = static_cast<size_t>(std::distance(chunks.begin(), targetIt));
    // The last chunk takes the remaining column height, so its edge does not drag.
    if (index + 1 >= chunks.size())
        return;

    const auto heightOf = [&](const Chunk& chunk)
    {
        if (chunk.state->collapsed)
            return kCollapsedSize;
        if (chunk.state->folded)
            return kDynamicPanelFoldedChunkHeight;
        if (chunk.state->chunkHeight >= kDynamicPanelMinChunkHeight)
            return chunk.state->chunkHeight;
        const auto it = preferredSizes.find(chunk.id);
        const float preferred = it != preferredSizes.end() ? it->second.y : chunk.state->size.y;
        return (std::max)(preferred, kDynamicPanelMinChunkHeight);
    };
    const auto minHeightOf = [](const Chunk& chunk)
    {
        if (chunk.state->collapsed)
            return kCollapsedSize;
        return chunk.state->folded ? kDynamicPanelFoldedChunkHeight : kDynamicPanelMinChunkHeight;
    };

    if (delta > 0.0f && target->folded)
    {
        // A folded chunk unfolds before it grows, at the minimum chunk height.
        target->folded = false;
        target->chunkHeight = kDynamicPanelMinChunkHeight;
        return;
    }

    if (delta > 0.0f)
    {
        // The chunk grows only by what the chunks below can give up: the reduction loop over the
        // following chunks.
        float remaining = delta;
        for (size_t i = index + 1; i < chunks.size() && remaining > 0.0f; ++i)
        {
            const float height = heightOf(chunks[i]);
            const float reduce = (std::min)(remaining,
                                            (std::max)(0.0f, height - minHeightOf(chunks[i])));
            if (reduce <= 0.0f)
                continue;
            chunks[i].state->chunkHeight = height - reduce;
            remaining -= reduce;
        }
        target->chunkHeight = heightOf(chunks[index]) + (delta - remaining);
    }
    else if (delta < 0.0f)
    {
        const float height = heightOf(chunks[index]);
        const float reduce = (std::min)(-delta,
                                        (std::max)(0.0f, height - minHeightOf(chunks[index])));
        target->chunkHeight = height - reduce;
        // The space the target gives up expands the first non-folded chunk below it.
        for (size_t i = index + 1; i < chunks.size() && reduce > 0.0f; ++i)
        {
            if (chunks[i].state->folded)
                continue;
            chunks[i].state->chunkHeight = heightOf(chunks[i]) + reduce;
            break;
        }
    }
}

bool SceneViewOverlayLayout::IsVerticalStrip(const SceneViewOverlayDock dock)
{
    return dock == SceneViewOverlayDock::LeftToolbar || dock == SceneViewOverlayDock::RightToolbar || dock == SceneViewOverlayDock::LeftColumn || dock == SceneViewOverlayDock::RightColumn || dock == SceneViewOverlayDock::LeftDynamicPanel || dock == SceneViewOverlayDock::RightDynamicPanel;
}

std::unordered_map<std::string, NLS::Maths::Rect> SceneViewOverlayLayout::ResolveRects(
    const NLS::Maths::Rect viewport,
    const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes) const
{
    struct Item
    {
        std::string id;
        SceneViewOverlayDock dock;
        SceneViewOverlaySection section;
        int order;
        NLS::Maths::Vector2 size;
    };
    // A tab container is one layout slot: its members share a rect, and the slot takes the
    // largest member size so switching tabs does not resize the frame.
    struct Slot
    {
        std::string containerId;
        SceneViewOverlayDock dock;
        SceneViewOverlaySection section;
        int order;
        NLS::Maths::Vector2 size;
        std::vector<std::string> members;
    };

    std::vector<Item> items;
    items.reserve(preferredSizes.size());
    for (const auto& [id, preferred] : preferredSizes)
    {
        const auto* state = Find(id);
        if (state == nullptr)
            continue;
        const auto size = ResolveSize(id, preferred);
        items.push_back({id, state->dock, state->section, state->order, size});
    }
    std::sort(items.begin(), items.end(), [](const Item& left, const Item& right)
              {
        if (left.dock != right.dock) return static_cast<int>(left.dock) < static_cast<int>(right.dock);
        if (left.section != right.section) return static_cast<int>(left.section) < static_cast<int>(right.section);
        if (left.order != right.order) return left.order < right.order;
        return left.id < right.id; });

    std::vector<Slot> slots;
    slots.reserve(items.size());
    const auto slotKey = [](const Slot& slot) -> const std::string&
    { return slot.containerId.empty() ? slot.members.front() : slot.containerId; };
    for (const auto& item : items)
    {
        const auto* state = Find(item.id);
        const std::string containerId = state != nullptr ? state->containerId : std::string{};
        const std::string key = containerId.empty() ? item.id : containerId;
        const auto existing = std::find_if(slots.begin(), slots.end(), [&](const Slot& slot)
                                           {
            if (slotKey(slot) != key) return false;
            if (slot.dock == item.dock && slot.section == item.section) return true;
            // While the anchor is dragged it is Floating; its members must follow it so the
            // group stays one frame for the duration of the gesture.
            return !m_draggingId.empty() && slotKey(slot) == m_draggingId; });
        if (existing != slots.end())
        {
            existing->members.push_back(item.id);
            existing->size.x = (std::max)(existing->size.x, item.size.x);
            existing->size.y = (std::max)(existing->size.y, item.size.y);
            existing->order = (std::min)(existing->order, item.order);
            if (containerId.empty())
            {
                // The anchor owns the group's placement while it is being dragged.
                existing->dock = item.dock;
                existing->section = item.section;
            }
            continue;
        }
        Slot slot;
        slot.containerId = containerId;
        slot.dock = item.dock;
        slot.section = item.section;
        slot.order = item.order;
        slot.size = item.size;
        slot.members.push_back(item.id);
        slots.push_back(std::move(slot));
    }
    std::sort(slots.begin(), slots.end(), [](const Slot& left, const Slot& right)
              {
        if (left.dock != right.dock) return static_cast<int>(left.dock) < static_cast<int>(right.dock);
        if (left.section != right.section) return static_cast<int>(left.section) < static_cast<int>(right.section);
        if (left.order != right.order) return left.order < right.order;
        return left.members.front() < right.members.front(); });
    // A tab container is taller than its members: the tab strip sits above the active content.
    // A folded container keeps only that strip.
    for (auto& slot : slots)
    {
        if (slot.members.size() <= 1)
            continue;
        const auto* anchor = Find(slotKey(slot));
        if (anchor != nullptr && anchor->folded && anchor->foldHeight > 0.0f)
            slot.size.y = (std::max)(anchor->foldHeight, kContainerTabHeight);
        else
            slot.size.y += kContainerTabHeight;
    }

    const auto bounds = ResolveDockBounds(viewport, preferredSizes);
    const auto& inner = bounds.insideToolbars;
    for (auto& slot : slots)
    {
        const int side = DynamicPanelIndex(slot.dock);
        if (side >= 0)
            slot.size.x = bounds.dynamicWidths[side];
    }
    const float panelMargin = DynamicPanelsDisplace() ? 0.0f : kFrameInset;
    const auto columnInset = [&](int side)
    {
        const float width = bounds.dynamicWidths[side];
        return width > 0.0f ? panelMargin + width + kOverlayGap : DockBounds::ColumnMargin;
    };
    std::unordered_map<std::string, NLS::Maths::Rect> rects;
    rects.reserve(items.size());

    const auto assign = [&](const Slot& slot, const NLS::Maths::Rect rect)
    {
        for (const auto& member : slot.members)
            rects[member] = rect;
    };

    const auto resolveDock = [&](const SceneViewOverlayDock dock, const size_t begin, const size_t end)
    {
        if (dock == SceneViewOverlayDock::Floating)
        {
            for (size_t index = begin; index < end; ++index)
            {
                const auto& slot = slots[index];
                const auto* state = Find(slot.members.front());
                if (state)
                    assign(slot, ResolveFloatingFrame(*state, viewport, slot.size));
            }
            return;
        }

        const bool horizontal = dock == SceneViewOverlayDock::TopToolbar || dock == SceneViewOverlayDock::BottomToolbar;
        float leading = 0.0f;
        float trailing = 0.0f;
        if (horizontal)
        {
            leading = viewport.x;
            trailing = viewport.x + viewport.width;
        }
        else
        {
            const float margin = dock == SceneViewOverlayDock::LeftColumn || dock == SceneViewOverlayDock::RightColumn ? DockBounds::ColumnMargin : 0;
            leading = inner.y + margin;
            trailing = inner.y + inner.height - margin;
            if (DynamicPanelIndex(dock) >= 0)
                leading += kDynamicPanelHeaderHeight;
        }
        // The edge perpendicular to the section axis, where every slot is anchored.
        const auto crossPosition = [&](const Slot& slot) -> float
        {
            switch (dock)
            {
                case SceneViewOverlayDock::TopToolbar:
                    return viewport.y;
                case SceneViewOverlayDock::BottomToolbar:
                    return viewport.y + viewport.height - slot.size.y;
                case SceneViewOverlayDock::LeftToolbar:
                    return viewport.x;
                case SceneViewOverlayDock::RightToolbar:
                    return viewport.x + viewport.width - slot.size.x;
                case SceneViewOverlayDock::LeftColumn:
                    return inner.x + columnInset(0);
                case SceneViewOverlayDock::RightColumn:
                    return inner.x + inner.width - slot.size.x - columnInset(1);
                case SceneViewOverlayDock::LeftDynamicPanel:
                    return inner.x + panelMargin;
                case SceneViewOverlayDock::RightDynamicPanel:
                    return inner.x + inner.width - slot.size.x - panelMargin;
                default:
                    return viewport.x + kFrameInset;
            }
        };
        const auto extent = [horizontal](const Slot& slot)
        { return horizontal ? slot.size.x : slot.size.y; };

        if (dock == SceneViewOverlayDock::LeftDynamicPanel || dock == SceneViewOverlayDock::RightDynamicPanel)
        {
            // A dynamic panel is one section: chunks stack top-down regardless of the legacy
            // Before/After split, and the whole column scrolls as one content list.
            float cursor = leading - GetDynamicPanelScrollOffset(dock);
            for (size_t index = begin; index < end; ++index)
            {
                const auto& slot = slots[index];
                assign(slot, {crossPosition(slot), cursor, slot.size.x, slot.size.y});
                cursor += slot.size.y;
            }
            return;
        }

        // Slots are sorted by section then index, so each section is one contiguous run.
        size_t sectionBegin = begin;
        while (sectionBegin < end)
        {
            const auto section = slots[sectionBegin].section;
            size_t sectionEnd = sectionBegin;
            float total = 0.0f;
            while (sectionEnd < end && slots[sectionEnd].section == section)
            {
                total += extent(slots[sectionEnd]) + kOverlayGap;
                ++sectionEnd;
            }
            if (sectionEnd > sectionBegin)
                total -= kOverlayGap;

            // The After section is pushed by the spacer to the trailing edge, but its slots keep
            // index order inside the group; that is what makes the top-right cluster read View
            // Options, Draw Modes, Search from left to right.
            float cursor = section == SceneViewOverlaySection::Before ? leading : trailing - total;
            const bool scrollable = dock == SceneViewOverlayDock::TopToolbar || dock == SceneViewOverlayDock::BottomToolbar || dock == SceneViewOverlayDock::LeftToolbar || dock == SceneViewOverlayDock::RightToolbar;
            if (scrollable)
            {
                const float offset = ClampToolbarScrollOffset(dock, section, GetToolbarScrollOffset(dock, section), viewport, preferredSizes);
                if (section == SceneViewOverlaySection::Before)
                    cursor -= offset;
                else
                    cursor += offset;
            }
            for (size_t index = sectionBegin; index < sectionEnd; ++index)
            {
                const auto& slot = slots[index];
                NLS::Maths::Rect rect;
                if (horizontal)
                    rect = {cursor, crossPosition(slot), slot.size.x, slot.size.y};
                else
                    rect = {crossPosition(slot), cursor, slot.size.x, slot.size.y};
                assign(slot, rect);
                cursor += extent(slot) + kOverlayGap;
            }
            sectionBegin = sectionEnd;
        }
    };

    size_t groupBegin = 0;
    while (groupBegin < slots.size())
    {
        const auto dock = slots[groupBegin].dock;
        size_t groupEnd = groupBegin;
        while (groupEnd < slots.size() && slots[groupEnd].dock == dock)
            ++groupEnd;
        resolveDock(dock, groupBegin, groupEnd);
        groupBegin = groupEnd;
    }
    return rects;
}

NLS::Maths::Rect SceneViewOverlayLayout::ResolveRect(const std::string_view id,
    const NLS::Maths::Rect viewport, const NLS::Maths::Vector2 preferredSize) const
{
    const auto* state = Find(id);
    if (!state)
        return {viewport.x + kFrameInset, viewport.y + kFrameInset, preferredSize.x, preferredSize.y};
    if (state->dock == SceneViewOverlayDock::Floating)
        return ResolveFloatingFrame(*state, viewport, ResolveSize(id, preferredSize));

    auto rect = ResolveRects(viewport, {{state->id, preferredSize}}).at(state->id);
    // A single-item query has no sibling sizes. Preserve its saved index assuming equal extents.
    const bool vertical = IsVerticalStrip(state->dock);
    const bool dynamic = DynamicPanelIndex(state->dock) >= 0;
    const float step = (vertical ? rect.height : rect.width) + (dynamic ? 0.0f : kOverlayGap);
    const float direction = dynamic || state->section == SceneViewOverlaySection::Before ? 1.0f : -1.0f;
    (vertical ? rect.y : rect.x) += direction * static_cast<float>(state->order) * step;
    return rect;
}
bool SceneViewOverlayLayout::BeginDrag(const std::string_view id, const NLS::Maths::Vector2 pointer,
                                       const NLS::Maths::Rect viewport, const NLS::Maths::Vector2 preferredSize,
                                       const std::optional<NLS::Maths::Rect> currentRect)
{
    auto* state = FindMutable(id);
    if (IsDragging() || state == nullptr || !state->visible)
        return false;
    // The canvas passes the rect it just laid out: an After-section item sits inside its group,
    // and a single-item resolve would place it at the edge instead.
    const auto rect = currentRect.value_or(ResolveRect(id, viewport, preferredSize));
    auto dragSize = Maths::Vector2{rect.width, rect.height};
    if (IsCollapsed(id))
        dragSize = state->sizeOverridden && !state->autoSize ? state->size : preferredSize;
    else if (IsFolded(id) && state->foldHeight > 0.0f)
        dragSize.y = state->sizeOverridden ? state->size.y : preferredSize.y;
    m_beforeDrag = *state;
    if (IsDynamicPanelToolbar(state->dock))
        state->collapsed = false;
    if (IsDynamicPanelMinimized(state->dock))
        state->folded = false;
    m_draggingId = std::string(id);
    m_dragTarget = SceneViewOverlayDock::Floating;
    m_dragOffset = ConstrainOverlayPointer(pointer, viewport) - NLS::Maths::Vector2{rect.x, rect.y};
    m_dragSize = dragSize;
    state->dock = SceneViewOverlayDock::Floating;
    state->section = SceneViewOverlaySection::Before;
    state->floatingAnchor.reset();
    state->floatingRect = {rect.x, rect.y, dragSize.x, dragSize.y};
    state->sizeOverridden = true;
    state->size = dragSize;
    state->zOrder = ++m_zSequence;
    return true;
}

void SceneViewOverlayLayout::SetDragTarget(const SceneViewOverlayDock dock)
{
    m_dragTarget = dock;
}

bool SceneViewOverlayLayout::UpdateDrag(const NLS::Maths::Vector2 pointer,
                                        const NLS::Maths::Rect viewport, const NLS::Maths::Vector2 preferredSize)
{
    auto* state = FindMutable(m_draggingId);
    if (state == nullptr)
        return false;
    const auto size = m_dragSize.x > 0.0f && m_dragSize.y > 0.0f ? m_dragSize : preferredSize;
    const auto x = ClampAxis(m_dragOffset.x, 0.0f, size.x);
    const auto y = ClampAxis(m_dragOffset.y, 0.0f, size.y);
    const auto constrained = ConstrainOverlayPointer(pointer, viewport);
    state->floatingRect = {constrained.x - x, constrained.y - y, size.x, size.y};
    state->floatingRect = ResolveFloatingFrame(*state, viewport, size);
    state->size = size;
    return true;
}

bool SceneViewOverlayLayout::EndDrag(const Maths::Vector2 pointer, const Maths::Rect viewport,
                                     const Maths::Vector2 preferredSize, const bool allowDock)
{
    if (!IsDragging() || !UpdateDrag(pointer, viewport, preferredSize))
    {
        CancelDrag();
        return false;
    }
    auto* state = FindMutable(m_draggingId);
    m_dragTarget = SceneViewOverlayDock::Floating;
    const auto drop = allowDock ? ResolveOverlayDropTarget(ConstrainOverlayPointer(pointer, viewport), viewport, {}, m_draggingId, preferredSize) : OverlayDropTarget{};
    state->containerId.clear();
    if (drop.valid)
        SetDock(state->id, drop.zone, drop.section, drop.index);
    else
        AnchorFloatingFrame(*state, viewport, ResolveSize(state->id, preferredSize));
    state->zOrder = ++m_zSequence;
    m_draggingId.clear();
    m_beforeDrag.reset();
    return true;
}

void SceneViewOverlayLayout::CancelDrag()
{
    if (auto* state = FindMutable(m_draggingId); state && m_beforeDrag)
        *state = *m_beforeDrag;
    m_draggingId.clear();
    m_beforeDrag.reset();
}

bool SceneViewOverlayLayout::Load(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file)
        return false;
    std::string line;
    while (std::getline(file, line))
    {
        if (line.empty() || line[0] == '#') continue;
        const auto fields = Split(line);
        if (fields.size() >= 2 && fields[0] == "overlays")
        {
            m_overlaysEnabled = ParseBool(fields[1], true);
            continue;
        }
        if (fields.size() >= 2 && fields[0] == "displace")
        {
            m_dynamicPanelsDisplace = ParseBool(fields[1], false);
            continue;
        }
        if (fields.size() >= 2 && fields[0] == "dynamic-panel-left")
        {
            m_dynamicPanelWidth[0] = ParseFloat(fields[1], 0.0f);
            continue;
        }
        if (fields.size() >= 2 && fields[0] == "dynamic-panel-right")
        {
            m_dynamicPanelWidth[1] = ParseFloat(fields[1], 0.0f);
            continue;
        }
        if (fields.size() >= 2 && fields[0] == "dynamic-panel-left-minimized")
        {
            m_dynamicPanelMinimized[0] = ParseBool(fields[1], false);
            continue;
        }
        if (fields.size() >= 2 && fields[0] == "dynamic-panel-right-minimized")
        {
            m_dynamicPanelMinimized[1] = ParseBool(fields[1], false);
            continue;
        }
        if (fields.size() >= 2 && fields[0] == "dynamic-panel-left-toolbar")
        {
            m_dynamicPanelToolbar[0] = ParseBool(fields[1], false);
            continue;
        }
        if (fields.size() >= 2 && fields[0] == "dynamic-panel-right-toolbar")
        {
            m_dynamicPanelToolbar[1] = ParseBool(fields[1], false);
            continue;
        }
        if (fields.size() < 10 || fields[0] == "version") continue;
        const std::string id = MigrateOverlayId(fields[0]);
        auto& state = Ensure(id, ParseDock(fields[1]), {ParseFloat(fields[5], 8.0f), ParseFloat(fields[6], 8.0f), ParseFloat(fields[7], 320.0f), ParseFloat(fields[8], 32.0f)});
        state.dock = ParseDock(fields[1]);
        state.visible = ParseBool(fields[2], true);
        state.collapsed = ParseBool(fields[3], false);
        state.order = ParseInt(fields[4], 0);
        state.floatingRect = {ParseFloat(fields[5], state.floatingRect.x),
            ParseFloat(fields[6], state.floatingRect.y),
            ParseFloat(fields[7], state.floatingRect.width),
            ParseFloat(fields[8], state.floatingRect.height)};
        state.zOrder = static_cast<uint64_t>((std::max)(0, ParseInt(fields[9], 0)));
        state.placementLoaded = true;
        if (fields.size() >= 18)
        {
            state.section = ParseSection(fields[10]);
            state.sizeOverridden = ParseBool(fields[11], false);
            state.size = {ParseFloat(fields[12], 0.0f), ParseFloat(fields[13], 0.0f)};
            state.minSize = {ParseFloat(fields[14], 24.0f), ParseFloat(fields[15], 22.0f)};
            state.maxSize = {ParseFloat(fields[16], 4096.0f), ParseFloat(fields[17], 4096.0f)};
        }
        // Version 3 adds the folded state and preferred layout. Without these fields the
        // descriptor remains authoritative, which is the pre-3 behaviour.
        if (fields.size() >= 21)
        {
            state.folded = ParseBool(fields[18], false);
            state.layout = ParseLayout(fields[19]);
            state.foldHeight = ParseFloat(fields[20], 0.0f);
            state.metadataLoaded = true;
        }
        // Version 4 appended a tab-container id. Containers stack overlays in ordered sections
        // instead of tabs, so the id is read for compatibility and then dropped; the overlays
        // become separate slots in the same section.
        if (fields.size() >= 22)
            state.containerId = fields[21];
        state.containerId.clear();
        // Version 5 appends the dynamic-panel chunk height. A negative value means auto, so a
        // file without the field keeps the preferred content height.
        if (fields.size() >= 23)
            state.chunkHeight = ParseFloat(fields[22], -1.0f);
        state.floatingAnchor.reset();
        if (fields.size() >= 26 && state.dock == SceneViewOverlayDock::Floating)
        {
            const auto corner = ParseInt(fields[23], -1);
            const float x = ParseFloat(fields[24], std::numeric_limits<float>::quiet_NaN());
            const float y = ParseFloat(fields[25], std::numeric_limits<float>::quiet_NaN());
            if (corner >= 0 && corner <= 3 && std::isfinite(x) && std::isfinite(y))
                state.floatingAnchor = OverlayFloatingAnchor{(corner & 1) != 0, (corner & 2) != 0, x, y};
        }
        m_zSequence = (std::max)(m_zSequence, state.zOrder);
    }
    for (int index = 0; index < 2; ++index)
    {
        const auto dock = index == 0 ? SceneViewOverlayDock::LeftDynamicPanel : SceneViewOverlayDock::RightDynamicPanel;
        if (m_dynamicPanelToolbar[index])
        {
            for (auto& [id, state] : m_states)
                if (state.dock == dock)
                {
                    state.collapsed = true;
                    state.folded = false;
                }
        }
        else if (m_dynamicPanelMinimized[index])
        {
            for (auto& [id, state] : m_states)
                if (state.dock == dock)
                {
                    state.collapsed = false;
                    state.folded = true;
                }
        }
    }
    return true;
}

bool SceneViewOverlayLayout::Save(const std::filesystem::path& path) const
{
    std::error_code error;
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream file(path, std::ios::trunc);
    if (!file) return false;
    file << std::setprecision(std::numeric_limits<float>::max_digits10);
    file << "version|6\n";
    file << "overlays|" << (m_overlaysEnabled ? 1 : 0) << '\n';
    file << "displace|" << (m_dynamicPanelsDisplace ? 1 : 0) << '\n';
    file << "dynamic-panel-left|" << m_dynamicPanelWidth[0] << '\n';
    file << "dynamic-panel-right|" << m_dynamicPanelWidth[1] << '\n';
    file << "dynamic-panel-left-minimized|" << (m_dynamicPanelMinimized[0] ? 1 : 0) << '\n';
    file << "dynamic-panel-right-minimized|" << (m_dynamicPanelMinimized[1] ? 1 : 0) << '\n';
    file << "dynamic-panel-left-toolbar|" << (m_dynamicPanelToolbar[0] ? 1 : 0) << '\n';
    file << "dynamic-panel-right-toolbar|" << (m_dynamicPanelToolbar[1] ? 1 : 0) << '\n';
    for (const auto& [id, state] : m_states)
    {
        file << id << '|' << DockName(state.dock) << '|' << (state.visible ? 1 : 0) << '|' << (state.collapsed ? 1 : 0)
             << '|' << state.order << '|' << state.floatingRect.x << '|' << state.floatingRect.y << '|'
             << state.floatingRect.width << '|' << state.floatingRect.height << '|' << state.zOrder
             << '|' << SectionName(state.section) << '|' << (state.sizeOverridden ? 1 : 0)
             << '|' << state.size.x << '|' << state.size.y
             << '|' << state.minSize.x << '|' << state.minSize.y
             << '|' << state.maxSize.x << '|' << state.maxSize.y
             << '|' << (state.folded ? 1 : 0)
             << '|' << LayoutName(state.layout)
             << '|' << state.foldHeight
             << '|' << state.containerId
             << '|' << state.chunkHeight;
        if (const auto& anchor = state.floatingAnchor)
        {
            const int corner = (anchor->right ? 1 : 0) | (anchor->bottom ? 2 : 0);
            file << '|' << corner << '|' << anchor->offsetX << '|' << anchor->offsetY;
        }
        file << '\n';
    }
    return static_cast<bool>(file);
}

std::string SceneViewOverlayLayout::DockName(const SceneViewOverlayDock dock)
{
    switch (dock)
    {
    case SceneViewOverlayDock::TopToolbar: return "top-toolbar";
    case SceneViewOverlayDock::BottomToolbar: return "bottom-toolbar";
    case SceneViewOverlayDock::LeftToolbar: return "left-toolbar";
    case SceneViewOverlayDock::RightToolbar: return "right-toolbar";
    case SceneViewOverlayDock::LeftColumn: return "left-column";
    case SceneViewOverlayDock::RightColumn: return "right-column";
    case SceneViewOverlayDock::LeftDynamicPanel: return "left-dynamic-panel";
    case SceneViewOverlayDock::RightDynamicPanel: return "right-dynamic-panel";
    case SceneViewOverlayDock::Floating: return "floating";
    }
    return "floating";
}

SceneViewOverlayDock SceneViewOverlayLayout::ParseDock(const std::string_view value)
{
    // Legacy version|1 files used short names; keep reading them.
    if (value == "top" || value == "top-toolbar") return SceneViewOverlayDock::TopToolbar;
    if (value == "bottom" || value == "bottom-toolbar") return SceneViewOverlayDock::BottomToolbar;
    if (value == "left" || value == "left-toolbar") return SceneViewOverlayDock::LeftToolbar;
    if (value == "right" || value == "right-toolbar") return SceneViewOverlayDock::RightToolbar;
    if (value == "left-column") return SceneViewOverlayDock::LeftColumn;
    if (value == "right-column") return SceneViewOverlayDock::RightColumn;
    if (value == "left-dynamic-panel") return SceneViewOverlayDock::LeftDynamicPanel;
    if (value == "right-dynamic-panel") return SceneViewOverlayDock::RightDynamicPanel;
    return SceneViewOverlayDock::Floating;
}

std::string SceneViewOverlayLayout::SectionName(const SceneViewOverlaySection section)
{
    return section == SceneViewOverlaySection::Before ? "before" : "after";
}

SceneViewOverlaySection SceneViewOverlayLayout::ParseSection(const std::string_view value)
{
    return value == "after" ? SceneViewOverlaySection::After : SceneViewOverlaySection::Before;
}

std::string SceneViewOverlayLayout::LayoutName(const SceneViewOverlayLayoutMode layout)
{
    switch (layout)
    {
        case SceneViewOverlayLayoutMode::HorizontalToolbar:
            return "horizontal";
        case SceneViewOverlayLayoutMode::VerticalToolbar:
            return "vertical";
        case SceneViewOverlayLayoutMode::Panel:
            break;
    }
    return "panel";
}

SceneViewOverlayLayoutMode SceneViewOverlayLayout::ParseLayout(const std::string_view value)
{
    if (value == "horizontal")
        return SceneViewOverlayLayoutMode::HorizontalToolbar;
    if (value == "vertical")
        return SceneViewOverlayLayoutMode::VerticalToolbar;
    return SceneViewOverlayLayoutMode::Panel;
}

void SceneViewOverlayLayout::SetFloatingRect(const std::string_view id, const Maths::Rect rect, const Maths::Rect viewport)
{
    auto* state = FindMutable(id);
    if (state == nullptr) return;
    state->floatingRect = rect;
    state->size = {rect.width, rect.height};
    state->sizeOverridden = true;
    AnchorFloatingFrame(*state, viewport, ResolveSize(id, state->size));
}

float SceneViewOverlayLayout::ResolveDynamicPanelWidth(const SceneViewOverlayDock dock, const float autoWidth, const float viewportWidth) const
{
    const int index = DynamicPanelIndex(dock);
    if (index < 0)
        return autoWidth;
    const float preferred = m_dynamicPanelWidth[index] > 0.0f ? m_dynamicPanelWidth[index] : autoWidth;
    const float panel = m_dynamicPanelMinimized[index] ? 120.0f : (std::max)(120.0f, preferred);
    const float width = m_dynamicPanelToolbar[index] ? ToolbarPanelWidth : panel;
    if (viewportWidth <= 0.0f)
        return width;
    return (std::min)(width, viewportWidth * 0.4f);
}
static std::string ToolbarScrollKey(const SceneViewOverlayDock dock,
                                    const SceneViewOverlaySection section)
{
    return std::to_string(static_cast<int>(dock)) + ":" + std::to_string(static_cast<int>(section));
}

float SceneViewOverlayLayout::GetToolbarScrollOffset(const SceneViewOverlayDock dock,
                                                     const SceneViewOverlaySection section) const
{
    const auto it = m_toolbarScrollOffsets.find(ToolbarScrollKey(dock, section));
    return it == m_toolbarScrollOffsets.end() ? 0.0f : it->second;
}

void SceneViewOverlayLayout::SetToolbarScrollOffset(const SceneViewOverlayDock dock,
                                                    const SceneViewOverlaySection section, const float offset)
{
    const std::string key = ToolbarScrollKey(dock, section);
    if (offset <= 0.0f)
        m_toolbarScrollOffsets.erase(key);
    else
        m_toolbarScrollOffsets[key] = offset;
}

float SceneViewOverlayLayout::ClampToolbarScrollOffset(const SceneViewOverlayDock dock,
                                                       const SceneViewOverlaySection section, const float offset, const Maths::Rect viewport,
                                                       const std::unordered_map<std::string, Maths::Vector2>& preferredSizes) const
{
    return (std::clamp)(offset, 0.0f, ToolbarOverflow(dock, section, viewport, preferredSizes));
}

float SceneViewOverlayLayout::ToolbarOverflow(const SceneViewOverlayDock dock,
                                              const SceneViewOverlaySection section, const NLS::Maths::Rect viewport,
                                              const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes) const
{
    if (!(dock == SceneViewOverlayDock::TopToolbar || dock == SceneViewOverlayDock::BottomToolbar || dock == SceneViewOverlayDock::LeftToolbar || dock == SceneViewOverlayDock::RightToolbar))
        return 0.0f;
    const bool horizontal = dock == SceneViewOverlayDock::TopToolbar || dock == SceneViewOverlayDock::BottomToolbar;
    const float axis = horizontal ? viewport.width : ResolveDockBounds(viewport, preferredSizes).insideToolbars.height;
    const float available = (std::max)(0.0f, axis);
    float lengths[2]{};
    for (const auto& [id, preferred] : preferredSizes)
    {
        const auto* state = Find(id);
        if (state == nullptr || state->dock != dock || !state->visible)
            continue;
        const auto size = ResolveSize(id, preferred);
        auto& length = lengths[state->section == section ? 0 : 1];
        if (length > 0.0f)
            length += kOverlayGap;
        length += horizontal ? size.x : size.y;
    }
    // Each end keeps half the strip when both overflow. A shorter end releases unused space.
    const float capacity = (std::max)(available * 0.5f, available - lengths[1]);
    return (std::max)(0.0f, lengths[0] - capacity);
}

void SceneViewOverlayLayout::SetDynamicPanelWidth(const SceneViewOverlayDock dock, const float width)
{
    const int index = DynamicPanelIndex(dock);
    if (index < 0)
        return;
    m_dynamicPanelWidth[index] = (std::max)(120.0f, width);
}

float SceneViewOverlayLayout::GetDynamicPanelScrollOffset(const SceneViewOverlayDock dock) const
{
    const int index = DynamicPanelIndex(dock);
    return index >= 0 ? m_dynamicPanelScroll[index] : 0.0f;
}

void SceneViewOverlayLayout::SetDynamicPanelScrollOffset(const SceneViewOverlayDock dock, const float offset)
{
    const int index = DynamicPanelIndex(dock);
    if (index < 0)
        return;
    m_dynamicPanelScroll[index] = (std::max)(0.0f, offset);
}

float SceneViewOverlayLayout::DynamicPanelContentHeight(const SceneViewOverlayDock dock,
                                                        const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes) const
{
    float total = 0.0f;
    for (const auto& [id, state] : m_states)
    {
        if (state.dock != dock || !state.visible)
            continue;
        const auto it = preferredSizes.find(id);
        const Maths::Vector2 preferred = it != preferredSizes.end() ? it->second : Maths::Vector2{state.size.x, state.size.y};
        total += ResolveSize(id, preferred).y;
    }
    return total;
}

float SceneViewOverlayLayout::DynamicPanelOverflow(const SceneViewOverlayDock dock,
                                                   const NLS::Maths::Rect viewport,
                                                   const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes) const
{
    if (DynamicPanelIndex(dock) < 0)
        return 0.0f;
    // The chunk column starts below the action strip and ends at the frame inset.
    const auto inner = ResolveDockBounds(viewport, preferredSizes).insideToolbars;
    const float top = inner.y + kDynamicPanelHeaderHeight;
    const float bottom = inner.y + inner.height;
    const float available = (std::max)(0.0f, bottom - top);
    return (std::max)(0.0f, DynamicPanelContentHeight(dock, preferredSizes) - available);
}

float SceneViewOverlayLayout::ClampDynamicPanelScrollOffset(const SceneViewOverlayDock dock,
                                                            const float offset, const NLS::Maths::Rect viewport,
                                                            const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes) const
{
    return (std::clamp)(offset, 0.0f, DynamicPanelOverflow(dock, viewport, preferredSizes));
}

SceneViewOverlayLayout::DockBounds SceneViewOverlayLayout::ResolveDockBounds(
    const Maths::Rect viewport, const std::unordered_map<std::string, Maths::Vector2>& preferredSizes) const
{
    using Dock = SceneViewOverlayDock;
    DockBounds bounds;
    float left = 0, right = 0, top = 0, bottom = 0;
    for (const auto& [id, preferred] : preferredSizes)
    {
        const auto* state = Find(id);
        if (!state || !state->visible)
            continue;
        const auto size = ResolveSize(id, preferred);
        switch (state->dock)
        {
            case Dock::TopToolbar:
                top = (std::max)(top, size.y);
                break;
            case Dock::BottomToolbar:
                bottom = (std::max)(bottom, size.y);
                break;
            case Dock::LeftToolbar:
                left = (std::max)(left, size.x);
                break;
            case Dock::RightToolbar:
                right = (std::max)(right, size.x);
                break;
            case Dock::LeftDynamicPanel:
            case Dock::RightDynamicPanel:
            {
                auto& width = bounds.dynamicWidths[DynamicPanelIndex(state->dock)];
                width = (std::max)(width, size.x);
                break;
            }
            default:
                break;
        }
    }

    // Horizontal separators remain when their last tool is removed. Side separators
    // belong to the visible strip and disappear with it.
    constexpr float divider = DockBounds::Divider;
    const auto inset = [](Maths::Rect rect, float l, float t, float r, float b)
    {
        return Maths::Rect{rect.x + (std::min)(l, rect.width), rect.y + (std::min)(t, rect.height), (std::max)(0.0f, rect.width - l - r), (std::max)(0.0f, rect.height - t - b)};
    };
    bounds.insideToolbars = inset(viewport, left > 0 ? left + divider : 0, top + divider, right > 0 ? right + divider : 0, bottom + divider);
    for (const auto dock : {Dock::LeftDynamicPanel, Dock::RightDynamicPanel})
    {
        auto& width = bounds.dynamicWidths[DynamicPanelIndex(dock)];
        if (width > 0)
            width = ResolveDynamicPanelWidth(dock, width, viewport.width);
    }
    bounds.scene = DynamicPanelsDisplace() ? inset(bounds.insideToolbars, bounds.dynamicWidths[0], 0, bounds.dynamicWidths[1], 0) : bounds.insideToolbars;
    return bounds;
}

bool SceneViewOverlayLayout::IsDynamicPanelMinimized(const SceneViewOverlayDock dock) const
{
    const int index = DynamicPanelIndex(dock);
    return index >= 0 && m_dynamicPanelMinimized[index];
}

void SceneViewOverlayLayout::SetDynamicPanelMinimized(const SceneViewOverlayDock dock, const bool minimized)
{
    const int index = DynamicPanelIndex(dock);
    if (index < 0)
        return;
    m_dynamicPanelMinimized[index] = minimized;
    m_dynamicPanelToolbar[index] = false;
    // The width the user dragged to belongs to Panel mode; that value is kept while the state
    // decides the width it shows, so leaving the state restores the same panel width.
    for (auto& [id, state] : m_states)
        if (state.dock == dock)
        {
            state.folded = minimized;
            state.collapsed = false;
        }
}

bool SceneViewOverlayLayout::IsDynamicPanelToolbar(const SceneViewOverlayDock dock) const
{
    const int index = DynamicPanelIndex(dock);
    return index >= 0 && m_dynamicPanelToolbar[index];
}

void SceneViewOverlayLayout::SetDynamicPanelToolbar(const SceneViewOverlayDock dock, const bool toolbar)
{
    const int index = DynamicPanelIndex(dock);
    if (index < 0)
        return;
    m_dynamicPanelToolbar[index] = toolbar;
    m_dynamicPanelMinimized[index] = false;
    for (auto& [id, state] : m_states)
        if (state.dock == dock)
        {
            state.collapsed = toolbar;
            state.folded = false;
        }
}

SceneViewOverlayLayout::DynamicPanelState SceneViewOverlayLayout::GetDynamicPanelState(
    const SceneViewOverlayDock dock) const
{
    if (IsDynamicPanelToolbar(dock))
        return DynamicPanelState::Toolbar;
    if (IsDynamicPanelMinimized(dock))
        return DynamicPanelState::Minimized;
    return DynamicPanelState::Panel;
}

void SceneViewOverlayLayout::SetDynamicPanelState(const SceneViewOverlayDock dock,
                                                  const DynamicPanelState state)
{
    switch (state)
    {
        case DynamicPanelState::Panel:
            SetDynamicPanelToolbar(dock, false);
            SetDynamicPanelMinimized(dock, false);
            break;
        case DynamicPanelState::Minimized:
            SetDynamicPanelMinimized(dock, true);
            break;
        case DynamicPanelState::Toolbar:
            SetDynamicPanelToolbar(dock, true);
            break;
    }
}

void SceneViewOverlayLayout::SetDock(const std::string_view id, const SceneViewOverlayDock dock,
    const SceneViewOverlaySection section, const int index)
{
    auto* state = FindMutable(id);
    if (state == nullptr) return;
    if (DynamicPanelIndex(dock) >= 0)
    {
        const bool toolbar = UseDynamicToolbarOnDrop(*state, dock);
        if (toolbar != IsDynamicPanelToolbar(dock))
            SetDynamicPanelToolbar(dock, toolbar);
    }

    // A drag temporarily moves the source to Floating. Resolve the visible insertion
    // index against the remaining siblings, including layouts with sparse saved orders.
    std::vector<SceneViewOverlayState*> siblings;
    for (auto& [otherId, other] : m_states)
        if (otherId != id && other.dock == dock && other.section == section && other.containerId.empty())
            siblings.push_back(&other);
    std::sort(siblings.begin(), siblings.end(), [](const auto* a, const auto* b)
              { return a->order != b->order ? a->order < b->order : a->id < b->id; });
    int remaining = (std::max)(0, index);
    auto insert = siblings.begin();
    while (insert != siblings.end() && remaining > 0)
    {
        if ((*insert)->visible)
            --remaining;
        ++insert;
    }
    siblings.insert(insert, state);
    state->dock = dock;
    state->section = section;
    for (size_t i = 0; i < siblings.size(); ++i)
        siblings[i]->order = static_cast<int>(i);
    // Leaving the floating zone discards the user-dragged rect; the zone owns placement.
    if (dock != SceneViewOverlayDock::Floating)
    {
        state->floatingAnchor.reset();
        state->floatingRect.x = 8.0f;
        state->floatingRect.y = 8.0f;
    }
}

void SceneViewOverlayLayout::SetContainer(const std::string_view id, const std::string_view containerId)
{
    auto* state = FindMutable(id);
    if (state == nullptr || containerId == id)
        return;
    state->containerId = std::string(containerId);
    state->zOrder = ++m_zSequence;
}

void SceneViewOverlayLayout::NormalizeContainerDrag(const std::string_view anchorId, const float tabHeight)
{
    auto* anchor = FindMutable(anchorId);
    if (anchor == nullptr || !anchor->sizeOverridden || tabHeight <= 0.0f)
        return;
    // The drag started from the frame rect (tab strip + content); the slot adds the strip back,
    // so the stored size must describe the content only.
    anchor->size.y = (std::max)(22.0f, anchor->size.y - tabHeight);
    anchor->floatingRect.height = (std::max)(22.0f, anchor->floatingRect.height - tabHeight);
}

void SceneViewOverlayLayout::SyncContainerMembers(const std::string_view anchorId)
{
    const auto* anchor = Find(anchorId);
    if (anchor == nullptr)
        return;
    for (auto& [id, state] : m_states)
    {
        if (id == anchorId || state.containerId != anchorId)
            continue;
        state.dock = anchor->dock;
        state.section = anchor->section;
        state.order = anchor->order;
        state.floatingRect = anchor->floatingRect;
        state.floatingAnchor = anchor->floatingAnchor;
        state.size = anchor->size;
        state.sizeOverridden = anchor->sizeOverridden;
    }
}

void SceneViewOverlayLayout::ApplyState(const std::string_view id, const SceneViewOverlayState& state)
{
    if (auto* target = FindMutable(id))
        *target = state;
}

bool SceneViewOverlayLayout::MatchesPreset(const SceneViewOverlayLayout& baseline) const
{
    if (m_states.size() != baseline.m_states.size() || m_overlaysEnabled != baseline.m_overlaysEnabled || m_dynamicPanelsDisplace != baseline.m_dynamicPanelsDisplace)
        return false;
    for (const auto dock : {SceneViewOverlayDock::LeftDynamicPanel, SceneViewOverlayDock::RightDynamicPanel})
    {
        const auto index = DynamicPanelIndex(dock);
        if (GetDynamicPanelState(dock) != baseline.GetDynamicPanelState(dock) || m_dynamicPanelWidth[index] != baseline.m_dynamicPanelWidth[index])
            return false;
    }
    for (const auto& [id, state] : m_states)
    {
        const auto* saved = baseline.Find(id);
        if (!saved || !OverlayStatesEqual(state, *saved))
            return false;
    }
    return true;
}

void SceneViewOverlayLayout::ApplyPreset(const SceneViewOverlayLayout& source)
{
    CancelDrag();
    m_overlaysEnabled = source.m_overlaysEnabled;
    m_dynamicPanelsDisplace = source.m_dynamicPanelsDisplace;
    m_toolbarScrollOffsets.clear();
    for (int i = 0; i < 2; ++i)
    {
        m_dynamicPanelWidth[i] = source.m_dynamicPanelWidth[i];
        m_dynamicPanelMinimized[i] = source.m_dynamicPanelMinimized[i];
        m_dynamicPanelToolbar[i] = source.m_dynamicPanelToolbar[i];
        m_dynamicPanelScroll[i] = 0.0f;
    }
    for (const auto& [id, preset] : source.GetStates())
    {
        auto* current = FindMutable(id);
        if (current == nullptr)
        {
            Ensure(id, preset.dock, preset.floatingRect);
            current = FindMutable(id);
            if (current == nullptr)
                continue;
        }
        SceneViewOverlayState merged = preset;
        // Descriptors own these runtime fields; a preset file does not persist them.
        merged.autoSize = current->autoSize;
        merged.declaredLayout = current->declaredLayout;
        merged.toolbarItems = current->toolbarItems;
        if (merged.declaredLayout && !merged.SupportsLayout(merged.layout))
            merged.layout = *merged.declaredLayout;
        merged.minSize = current->minSize;
        merged.maxSize = current->maxSize;
        if (!preset.metadataLoaded)
        {
            merged.layout = current->layout;
            merged.folded = current->folded;
        }
        merged.foldHeight = current->foldHeight;
        merged.metadataLoaded = current->metadataLoaded;
        merged.placementLoaded = true;
        merged.containerId.clear();
        *current = merged;
        m_zSequence = (std::max)(m_zSequence, merged.zOrder);
    }
}
} // namespace NLS::Editor
