#include "UI/Controls/GenericMenu.h"

#include "UI/Controls/DisclosureArrow.h"
#include "UI/Text/UITextMeasure.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace NLS::UI
{
namespace
{
constexpr float kCheckGutter = 20.0f;
constexpr float kRightPadding = 12.0f;
constexpr float kShortcutGap = 24.0f;
constexpr float kSubmenuArrowWidth = 16.0f;
constexpr float kMinWidth = 150.0f;
constexpr float kScrollStep = 40.0f;
constexpr auto kSubmenuDelay = std::chrono::milliseconds(150);

bool Inside(const NLS::Maths::Rect& rect, const NLS::Maths::Vector2 point)
{
    return point.x >= rect.x && point.x < rect.x + rect.width &&
        point.y >= rect.y && point.y < rect.y + rect.height;
}
} // namespace

void GenericMenu::Clear()
{
    Close();
    m_items.clear();
}

void GenericMenu::AddItem(std::string label, std::function<void()> action, const bool checked,
    const bool enabled, std::string shortcut)
{
    GenericMenuItem item;
    item.label = std::move(label);
    item.shortcut = std::move(shortcut);
    item.checked = checked;
    item.enabled = enabled;
    item.action = std::move(action);
    m_items.push_back(std::move(item));
}

void GenericMenu::AddDisabledItem(std::string label, std::string shortcut)
{
    AddItem(std::move(label), {}, false, false, std::move(shortcut));
}

void GenericMenu::AddSeparator()
{
    GenericMenuItem item;
    item.separator = true;
    item.enabled = false;
    m_items.push_back(std::move(item));
}

void GenericMenu::AddSubmenu(std::string label, std::vector<GenericMenuItem> items, const bool enabled)
{
    GenericMenuItem item;
    item.label = std::move(label);
    item.enabled = enabled;
    item.submenu = std::move(items);
    m_items.push_back(std::move(item));
}

const GenericMenuItem* GenericMenu::GetItem(const std::size_t index) const
{
    return index < m_items.size() ? &m_items[index] : nullptr;
}

bool GenericMenu::IsItemEnabled(const std::size_t index) const
{
    return index < m_items.size() && m_items[index].enabled;
}

bool GenericMenu::IsItemChecked(const std::size_t index) const
{
    return index < m_items.size() && m_items[index].checked;
}

void GenericMenu::SetFontSize(const uint16_t pixelSize)
{
    if (pixelSize > 0u)
        m_fontSize = pixelSize;
}

void GenericMenu::SetMaxHeight(const float height)
{
    m_maxHeight = (std::max)(0.0f, height);
}

void GenericMenu::SetMetrics(const float itemHeight, const float separatorHeight, const float padding)
{
    m_itemHeight = (std::max)(1.0f, itemHeight);
    m_separatorHeight = (std::max)(1.0f, separatorHeight);
    m_padding = (std::max)(0.0f, padding);
}

void GenericMenu::SetHighlightColors(const NLS::Maths::Color background, const NLS::Maths::Color text)
{
    m_highlightBackground = background;
    m_highlightText = text;
}

void GenericMenu::ShowAt(const NLS::Maths::Vector2 position, const NLS::Maths::Rect& bounds)
{
    m_bounds = bounds;
    m_position = position;
    m_open = true;
    m_levels.clear();
    m_root = {};
    m_root.items = &m_items;
    m_root.hover = -1;
    m_root.scroll = 0.0f;
    CancelPendingSubmenu();
    LayoutAll();
}

void GenericMenu::Close()
{
    m_open = false;
    m_levels.clear();
    m_root = {};
    CancelPendingSubmenu();
}

float GenericMenu::ItemHeight(const GenericMenuItem& item) const
{
    return item.separator ? m_separatorHeight : m_itemHeight;
}

float GenericMenu::ContentHeight(const std::vector<GenericMenuItem>& items) const
{
    float height = 0.0f;
    for (const auto& item : items)
        height += ItemHeight(item);
    return height;
}

float GenericMenu::ContentWidth(const std::vector<GenericMenuItem>& items) const
{
    float width = kMinWidth - kCheckGutter - kRightPadding;
    for (const auto& item : items)
    {
        if (item.separator)
            continue;
        float row = MeasureTextWidth(item.label, m_fontSize) + kCheckGutter + kRightPadding;
        if (!item.shortcut.empty())
            row += kShortcutGap + MeasureTextWidth(item.shortcut, m_fontSize);
        if (!item.submenu.empty())
            row += kSubmenuArrowWidth;
        width = (std::max)(width, row);
    }
    return width;
}

std::vector<NLS::Maths::Rect> GenericMenu::GetLevelRects() const
{
    std::vector<NLS::Maths::Rect> rects;
    if (!m_open)
        return rects;
    rects.reserve(m_levels.size() + 1u);
    rects.push_back(m_root.rect);
    for (const auto& level : m_levels)
        rects.push_back(level.rect);
    return rects;
}

NLS::Maths::Rect GenericMenu::MeasurePopupBounds() const
{
    if (!m_open)
        return {};

    auto bounds = m_root.rect;
    const auto visit = [&](const auto& self, const Level& parent) -> void
    {
        for (std::size_t index = 0; index < parent.items->size(); ++index)
        {
            const auto& item = (*parent.items)[index];
            if (!item.enabled || item.separator || item.submenu.empty())
                continue;

            Level child;
            child.items = &item.submenu;
            child.parentIndex = index;
            LayoutLevel(child, &parent);
            const auto& rect = child.rect;
            const float right = (std::max)(bounds.x + bounds.width, rect.x + rect.width);
            const float bottom = (std::max)(bounds.y + bounds.height, rect.y + rect.height);
            bounds.x = (std::min)(bounds.x, rect.x);
            bounds.y = (std::min)(bounds.y, rect.y);
            bounds.width = right - bounds.x;
            bounds.height = bottom - bounds.y;
            // A scrolling parent can move its child's anchor anywhere along the viewport.
            if (parent.maxScroll > 0.0f)
            {
                bounds.y = m_bounds.y;
                bounds.height = m_bounds.height;
            }
            self(self, child);
        }
    };
    visit(visit, m_root);
    return bounds;
}

void GenericMenu::LayoutLevel(Level& level, const Level* parent) const
{
    const float contentHeight = ContentHeight(*level.items) + m_padding * 2.0f;
    const float heightLimit = m_maxHeight > 0.0f ? (std::min)(m_maxHeight, m_bounds.height) : m_bounds.height;
    // Glyph measurement may warm up between frames. Keep each open column anchored.
    const float width = level.rect.width > 0.0f ? level.rect.width :
                                                  (std::min)((std::max)(kMinWidth, ContentWidth(*level.items) + m_padding * 2.0f),
                                                             (std::max)(1.0f, m_bounds.width));
    const float height = (std::min)(contentHeight, (std::max)(1.0f, heightLimit));
    level.maxScroll = (std::max)(0.0f, contentHeight - height);
    level.scroll = (std::clamp)(level.scroll, 0.0f, level.maxScroll);

    auto position = m_position;
    if (parent != nullptr)
    {
        const float left = parent->rect.x - m_bounds.x;
        const float right = m_bounds.width - left - parent->rect.width;
        level.opensLeft = parent->opensLeft;
        if ((level.opensLeft ? left : right) < width)
            level.opensLeft = left > right;
        position.x = parent->rect.x + (level.opensLeft ? -width : parent->rect.width);
        position.y = parent->rects[level.parentIndex].y - m_padding;
    }

    const float maxX = m_bounds.x + (std::max)(0.0f, m_bounds.width - width);
    const float maxY = m_bounds.y + (std::max)(0.0f, m_bounds.height - height);
    level.rect = {(std::clamp)(position.x, m_bounds.x, maxX),
                  (std::clamp)(position.y, m_bounds.y, maxY),
                  width,
                  height};

    level.rects.clear();
    level.rects.reserve(level.items->size());
    float y = level.rect.y + m_padding - level.scroll;
    for (const auto& item : *level.items)
    {
        const float itemHeight = ItemHeight(item);
        level.rects.push_back({level.rect.x + m_padding, y, level.rect.width - m_padding * 2.0f, itemHeight});
        y += itemHeight;
    }
}

void GenericMenu::LayoutAll()
{
    LayoutLevel(m_root, nullptr);
    const Level* parent = &m_root;
    for (auto& level : m_levels)
    {
        LayoutLevel(level, parent);
        parent = &level;
    }
}

void GenericMenu::FocusFirstItem(Level& level)
{
    level.hover = -1;
    if (level.items == nullptr)
        return;
    for (std::size_t index = 0u; index < level.items->size(); ++index)
    {
        const auto& item = (*level.items)[index];
        if (item.separator || !item.enabled)
            continue;
        level.hover = static_cast<int>(index);
        EnsureHighlightVisible(level);
        return;
    }
}

void GenericMenu::OpenSubmenu(const std::size_t index, const bool focusFirst)
{
    Level* parent = m_levels.empty() ? &m_root : &m_levels.back();
    if (parent->items == nullptr || index >= parent->items->size())
        return;
    const auto& item = (*parent->items)[index];
    if (item.submenu.empty() || !item.enabled)
        return;

    parent->hover = static_cast<int>(index);
    Level level;
    level.items = &item.submenu;
    level.parentIndex = index;
    level.hover = -1;
    level.scroll = 0.0f;
    m_levels.push_back(std::move(level));
    CancelPendingSubmenu();
    LayoutAll();
    if (focusFirst)
        FocusFirstItem(m_levels.back());
}

void GenericMenu::CloseDeepestSubmenu()
{
    if (m_levels.empty())
        return;
    m_levels.pop_back();
    CancelPendingSubmenu();
    LayoutAll();
}

void GenericMenu::EnsureHighlightVisible(Level& level)
{
    if (level.hover < 0 || static_cast<std::size_t>(level.hover) >= level.rects.size())
        return;
    const auto& rect = level.rects[static_cast<std::size_t>(level.hover)];
    const float bodyTop = level.rect.y + m_padding;
    const float bodyBottom = level.rect.y + level.rect.height - m_padding;
    if (rect.y < bodyTop)
        level.scroll = (std::max)(0.0f, level.scroll - (bodyTop - rect.y));
    else if (rect.y + rect.height > bodyBottom)
        level.scroll = (std::min)(level.maxScroll,
            level.scroll + rect.y + rect.height - bodyBottom);
    LayoutAll();
}

void GenericMenu::MoveHighlight(const int direction)
{
    Level* level = m_levels.empty() ? &m_root : &m_levels.back();
    if (level->items == nullptr || level->items->empty())
        return;
    const auto count = static_cast<int>(level->items->size());
    int index = level->hover;
    for (int step = 0; step < count; ++step)
    {
        index = (index + direction + count) % count;
        const auto& item = (*level->items)[static_cast<std::size_t>(index)];
        if (!item.separator && item.enabled)
        {
            level->hover = index;
            EnsureHighlightVisible(*level);
            return;
        }
    }
}

void GenericMenu::ActivateHighlighted()
{
    Level* level = m_levels.empty() ? &m_root : &m_levels.back();
    if (level->items == nullptr || level->hover < 0 ||
        static_cast<std::size_t>(level->hover) >= level->items->size())
        return;
    const auto index = static_cast<std::size_t>(level->hover);
    const auto& item = (*level->items)[index];
    if (item.separator || !item.enabled)
        return;
    if (!item.submenu.empty())
    {
        OpenSubmenu(index, true);
        return;
    }
    auto action = item.action;
    Close();
    if (action)
        action();
}

int GenericMenu::HitTestLevel(const NLS::Maths::Vector2 point) const
{
    for (std::size_t index = m_levels.size(); index > 0u; --index)
        if (Inside(m_levels[index - 1u].rect, point))
            return static_cast<int>(index - 1u);
    if (Inside(m_root.rect, point))
        return -1;
    return -2;
}

int GenericMenu::HitTestItem(const Level& level, const NLS::Maths::Vector2 point) const
{
    // The horizontal padding bridges the parent row and the edge of its child.
    for (std::size_t index = 0u; index < level.rects.size(); ++index)
    {
        const auto& row = level.rects[index];
        if (point.y >= row.y && point.y < row.y + row.height)
            return static_cast<int>(index);
    }
    return -1;
}

void GenericMenu::CancelPendingSubmenu()
{
    m_pendingSubmenu = static_cast<std::size_t>(-1);
    m_pendingSubmenuLevel = -1;
}

void GenericMenu::Tick()
{
    if (!m_open || m_pendingSubmenuLevel < 0)
        return;
    if (std::chrono::steady_clock::now() - m_pendingSubmenuSince < kSubmenuDelay)
        return;

    const auto depth = static_cast<std::size_t>(m_pendingSubmenuLevel);
    const auto index = m_pendingSubmenu;
    CancelPendingSubmenu();
    if (depth == m_levels.size())
        OpenSubmenu(index);
}

bool GenericMenu::Dispatch(const UIInputEvent& input)
{
    if (!m_open)
        return false;

    if (input.type == UIEventType::PointerMove)
    {
        const int levelIndex = HitTestLevel(input.position);
        if (levelIndex == -2)
        {
            CancelPendingSubmenu();
            Level& active = m_levels.empty() ? m_root : m_levels.back();
            active.hover = -1;
            return true;
        }

        const int depth = levelIndex + 1;
        const auto child = static_cast<std::size_t>(depth);
        Level& level = depth == 0 ? m_root : m_levels[child - 1u];
        const int item = HitTestItem(level, input.position);
        const auto index = static_cast<std::size_t>(item);
        if (m_pendingSubmenuLevel == depth && m_pendingSubmenu == index)
            return true;

        CancelPendingSubmenu();
        if (child < m_levels.size())
        {
            if (item < 0 || m_levels[child].parentIndex == index)
                return true;
            m_levels.resize(child);
        }
        level.hover = item;
        if (item < 0)
            return true;
        const auto& entry = (*level.items)[index];
        if (entry.enabled && !entry.submenu.empty())
        {
            m_pendingSubmenu = index;
            m_pendingSubmenuLevel = depth;
            m_pendingSubmenuSince = std::chrono::steady_clock::now();
        }
        return true;
    }

    if (input.type == UIEventType::PointerDown || input.type == UIEventType::Click)
    {
        CancelPendingSubmenu();
        const int levelIndex = HitTestLevel(input.position);
        if (levelIndex == -2)
        {
            Close();
            return true;
        }
        Level& level = levelIndex < 0 ? m_root : m_levels[static_cast<std::size_t>(levelIndex)];
        const int item = HitTestItem(level, input.position);
        if (item < 0)
            return true;
        const auto& entry = (*level.items)[static_cast<std::size_t>(item)];
        if (entry.separator || !entry.enabled)
            return true;
        if (!entry.submenu.empty())
        {
            const auto child = static_cast<std::size_t>(levelIndex + 1);
            if (child < m_levels.size() && m_levels[child].parentIndex == static_cast<std::size_t>(item))
                return true;
            m_levels.resize(child);
            OpenSubmenu(static_cast<std::size_t>(item));
            return true;
        }
        auto action = entry.action;
        Close();
        if (action)
            action();
        return true;
    }

    if (input.type == UIEventType::Scroll)
    {
        const int levelIndex = HitTestLevel(input.position);
        if (levelIndex == -2)
            return false;
        Level& level = levelIndex < 0 ? m_root : m_levels[static_cast<std::size_t>(levelIndex)];
        if (level.maxScroll <= 0.0f)
            return true;
        const float scroll = (std::clamp)(level.scroll - input.wheel * kScrollStep, 0.0f, level.maxScroll);
        if (scroll != level.scroll)
        {
            CancelPendingSubmenu();
            m_levels.resize(static_cast<std::size_t>(levelIndex + 1));
            level.scroll = scroll;
            LayoutAll();
            level.hover = HitTestItem(level, input.position);
        }
        return true;
    }

    if (input.type == UIEventType::KeyDown)
    {
        CancelPendingSubmenu();
        switch (input.keyCode)
        {
        case 27u: // Escape
            if (!m_levels.empty())
                CloseDeepestSubmenu();
            else
                Close();
            return true;
        case 38u: // Up
            MoveHighlight(-1);
            return true;
        case 40u: // Down
            MoveHighlight(1);
            return true;
        case 39u: // Right
        {
            const Level* level = m_levels.empty() ? &m_root : &m_levels.back();
            if (level->items != nullptr && level->hover >= 0 &&
                static_cast<std::size_t>(level->hover) < level->items->size() &&
                !(*level->items)[static_cast<std::size_t>(level->hover)].submenu.empty())
            {
                OpenSubmenu(static_cast<std::size_t>(level->hover), true);
            }
            return true;
        }
        case 37u: // Left
            if (!m_levels.empty())
                CloseDeepestSubmenu();
            else
                Close();
            return true;
        case 36u: // Home
        {
            Level* level = m_levels.empty() ? &m_root : &m_levels.back();
            level->hover = -1;
            MoveHighlight(1);
            return true;
        }
        case 35u: // End
        {
            Level* level = m_levels.empty() ? &m_root : &m_levels.back();
            if (level->items != nullptr)
                level->hover = static_cast<int>(level->items->size());
            MoveHighlight(-1);
            return true;
        }
        case 13u: // Return
        case 32u: // Space
            ActivateHighlighted();
            return true;
        default:
            break;
        }
    }

    return true;
}

void GenericMenu::Draw(UIDrawSnapshot& snapshot, const NLS::Maths::Vector2 origin) const
{
    if (!m_open)
        return;
    uint64_t sortKey = 1u;
    for (const auto& batch : snapshot.batches)
        sortKey = (std::max)(sortKey, batch.sortKey + 1u);

    DrawLevel(snapshot, m_root, sortKey, origin, 0u);
    for (std::size_t index = 0u; index < m_levels.size(); ++index)
        DrawLevel(snapshot, m_levels[index], sortKey + 8u + index * 8u, origin, index + 1u);
}

void GenericMenu::DrawLevel(UIDrawSnapshot& snapshot, const Level& level,
                            const uint64_t sortKey, const NLS::Maths::Vector2 origin, const std::size_t levelIndex) const
{
    if (level.items == nullptr)
        return;
    const std::array<float, 4> background{ 0.13f, 0.135f, 0.15f, 0.98f };
    const std::array<float, 4> border{ 0.30f, 0.31f, 0.34f, 1.0f };
    const std::array<float, 4> text{ 0.92f, 0.92f, 0.93f, 1.0f };
    const std::array<float, 4> disabledText{ 0.52f, 0.53f, 0.55f, 1.0f };
    const std::array<float, 4> check{ 0.62f, 0.78f, 1.0f, 1.0f };

    auto rect = level.rect;
    rect.x -= origin.x;
    rect.y -= origin.y;
    const uint32_t clip = snapshot.AddClip({ rect.x, rect.y, rect.x + rect.width,
        rect.y + rect.height });
    snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
        background, clip, 0u, sortKey);
    snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + 1.0f, border, clip, 0u,
        sortKey + 1u);
    snapshot.AddQuad(rect.x, rect.y + rect.height - 1.0f, rect.x + rect.width,
        rect.y + rect.height, border, clip, 0u, sortKey + 1u);
    snapshot.AddQuad(rect.x, rect.y, rect.x + 1.0f, rect.y + rect.height, border, clip, 0u,
        sortKey + 1u);
    snapshot.AddQuad(rect.x + rect.width - 1.0f, rect.y, rect.x + rect.width,
        rect.y + rect.height, border, clip, 0u, sortKey + 1u);

    for (std::size_t index = 0u; index < level.items->size() && index < level.rects.size(); ++index)
    {
        const auto& item = (*level.items)[index];
        auto itemRect = level.rects[index];
        itemRect.x -= origin.x;
        itemRect.y -= origin.y;
        if (itemRect.y + itemRect.height < rect.y || itemRect.y > rect.y + rect.height)
            continue;
        if (item.separator)
        {
            const float lineY = itemRect.y + itemRect.height * 0.5f;
            snapshot.AddQuad(itemRect.x + 6.0f, lineY, itemRect.x + itemRect.width - 6.0f,
                lineY + 1.0f, { 0.26f, 0.27f, 0.30f, 1.0f }, clip, 0u, sortKey + 2u);
            continue;
        }
        // The hovered row is the one the pointer or keyboard is on, matching the editor's
        // MenuItem:hover:enabled rule: disabled rows never light, so a dimmed command does not
        // look clickable.
        const bool highlighted = level.hover == static_cast<int>(index) && item.enabled;
        if (highlighted)
        {
            snapshot.AddQuad(itemRect.x, itemRect.y, itemRect.x + itemRect.width,
                itemRect.y + itemRect.height,
                { m_highlightBackground.r, m_highlightBackground.g, m_highlightBackground.b,
                    m_highlightBackground.a },
                clip, 0u, sortKey + 2u);
        }
        if (item.checked)
        {
            const auto checkColor = highlighted
                ? std::array<float, 4>{ m_highlightText.r, m_highlightText.g, m_highlightText.b,
                                        m_highlightText.a }
                : check;
            const float x = itemRect.x + 5.0f;
            const float y = itemRect.y + itemRect.height * 0.5f - 3.0f;
            snapshot.AddQuad(x, y + 4.0f, x + 2.0f, y + 6.0f, checkColor, clip, 0u, sortKey + 3u);
            snapshot.AddQuad(x + 2.0f, y + 2.0f, x + 4.0f, y + 4.0f, checkColor, clip, 0u, sortKey + 3u);
            snapshot.AddQuad(x + 4.0f, y, x + 8.0f, y + 2.0f, checkColor, clip, 0u, sortKey + 3u);
        }

        const float shortcutWidth = item.shortcut.empty()
            ? 0.0f : MeasureTextWidth(item.shortcut, m_fontSize);
        const float arrowWidth = item.submenu.empty() ? 0.0f : kSubmenuArrowWidth;
        const float labelWidth = (std::max)(1.0f, itemRect.width - kCheckGutter -
            kRightPadding - shortcutWidth - arrowWidth);
        NLS::UI::UIDrawTextRun run;
        run.text = MeasureTextWidth(item.label, m_fontSize) > labelWidth
            ? ElideToWidth(item.label, labelWidth, m_fontSize) : item.label;
        run.x = itemRect.x + kCheckGutter;
        run.y = itemRect.y + 4.0f;
        run.width = labelWidth;
        run.height = itemRect.height;
        run.fontSize = static_cast<float>(m_fontSize);
        run.fontPixelSize = m_fontSize;
        run.color = !item.enabled ? disabledText
            : highlighted         ? std::array<float, 4>{ m_highlightText.r, m_highlightText.g,
                                                          m_highlightText.b, m_highlightText.a }
                                  : text;
        run.clipIndex = clip;
        run.sortKey = sortKey + 4u;
        run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
        snapshot.AddTextRun(std::move(run));

        if (!item.shortcut.empty())
        {
            NLS::UI::UIDrawTextRun shortcut;
            shortcut.text = item.shortcut;
            shortcut.x = itemRect.x + itemRect.width - kRightPadding - shortcutWidth - arrowWidth;
            shortcut.y = itemRect.y + 4.0f;
            shortcut.width = shortcutWidth;
            shortcut.height = itemRect.height;
            shortcut.fontSize = static_cast<float>(m_fontSize);
            shortcut.fontPixelSize = m_fontSize;
            shortcut.color = !item.enabled ? disabledText
                : highlighted            ? std::array<float, 4>{ m_highlightText.r, m_highlightText.g,
                                                                 m_highlightText.b, m_highlightText.a }
                                         : std::array<float, 4>{ 0.62f, 0.63f, 0.66f, 1.0f };
            shortcut.clipIndex = clip;
            shortcut.sortKey = sortKey + 4u;
            shortcut.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
            snapshot.AddTextRun(std::move(shortcut));
        }

        if (!item.submenu.empty())
        {
            const bool opensLeft = levelIndex < m_levels.size()
                                   && m_levels[levelIndex].parentIndex == index && m_levels[levelIndex].opensLeft;
            const float arrowX = itemRect.x + itemRect.width - kRightPadding - arrowWidth * 0.5f;
            DrawDisclosureArrow(snapshot,
                                {arrowX, itemRect.y, arrowWidth, itemRect.height},
                                opensLeft ? DisclosureArrowDirection::Left : DisclosureArrowDirection::Right,
                                !item.enabled ? disabledText
                                    : highlighted ? std::array<float, 4>{ m_highlightText.r,
                                                                          m_highlightText.g,
                                                                          m_highlightText.b,
                                                                          m_highlightText.a }
                                                  : text,
                                clip,
                                sortKey + 4u);
        }
    }
}
} // namespace NLS::UI
