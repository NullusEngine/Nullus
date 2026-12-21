#pragma once

#include "UI/Events/InputEventQueue.h"
#include "UI/Layout/UIScrollRange.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/UIDef.h"

#include <Math/Rect.h>
#include <Math/Vector2.h>
#include <Math/Color.h>

#include <chrono>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace NLS::UI
{
// One entry in a GenericMenu. A separator ignores every other field. A submenu is a nested list;
// the menu opens it beside its parent row and keeps the parent highlighted.
struct GenericMenuItem
{
    std::string label;
    std::string shortcut;
    bool separator = false;
    bool enabled = true;
    bool checked = false;
    std::function<void()> action;
    std::vector<GenericMenuItem> submenu;
};

// The popup menu, shared by every editor popup.
//
// The control owns the item list, layout, hover, submenu stack, scrolling and keyboard state. It
// draws into a UIDrawSnapshot in surface coordinates and consumes UIInputEvent, so both a DockArea
// (which paints its own tab strip) and a Panel (which composes a snapshot) can use the same menu
// without a second popup implementation.
class NLS_UI_API GenericMenu
{
public:
    GenericMenu() = default;
    ~GenericMenu() = default;

    GenericMenu(const GenericMenu&) = delete;
    GenericMenu& operator=(const GenericMenu&) = delete;

    void Clear();
    void AddItem(std::string label, std::function<void()> action, bool checked = false,
        bool enabled = true, std::string shortcut = {});
    void AddDisabledItem(std::string label, std::string shortcut = {});
    void AddSeparator();
    void AddSubmenu(std::string label, std::vector<GenericMenuItem> items, bool enabled = true);

    // Opens the menu at `position`, clamped inside `bounds`. Any previously open state is replaced.
    void ShowAt(NLS::Maths::Vector2 position, const NLS::Maths::Rect& bounds);
    void Close();
    [[nodiscard]] bool IsOpen() const { return m_open; }

    [[nodiscard]] const NLS::Maths::Rect& GetRect() const { return m_root.rect; }
    /**
     * @brief Returns the open menus in stacking order.
     * @return Surface rectangles starting with the root, or an empty list when closed.
     */
    [[nodiscard]] std::vector<NLS::Maths::Rect> GetLevelRects() const;
    /**
     * @brief Measures the fixed drawing surface needed by the entire popup tree.
     * @return Bounds of all reachable levels in the coordinate system passed to ShowAt.
     */
    [[nodiscard]] NLS::Maths::Rect MeasurePopupBounds() const;
    [[nodiscard]] std::size_t GetItemCount() const { return m_items.size(); }
    [[nodiscard]] const GenericMenuItem* GetItem(std::size_t index) const;
    [[nodiscard]] std::vector<NLS::Maths::Rect> GetItemRects() const { return m_root.rects; }
    [[nodiscard]] bool IsItemEnabled(std::size_t index) const;
    [[nodiscard]] bool IsItemChecked(std::size_t index) const;
    [[nodiscard]] std::size_t GetOpenSubmenuCount() const { return m_levels.size(); }
    [[nodiscard]] int GetHighlightedIndex() const { return m_root.hover; }
    // The active (deepest) level: 0 is the root, 1 the first submenu, and so on.
    [[nodiscard]] std::size_t GetActiveLevelIndex() const { return m_levels.size(); }
    [[nodiscard]] int GetActiveHighlightedIndex() const
    {
        return m_levels.empty() ? m_root.hover : m_levels.back().hover;
    }
    [[nodiscard]] std::vector<NLS::Maths::Rect> GetSubmenuItemRects() const
    {
        return m_levels.empty() ? std::vector<NLS::Maths::Rect>{} : m_levels.back().rects;
    }
    [[nodiscard]] float GetScrollOffset() const { return m_root.scroll; }
    [[nodiscard]] std::size_t GetPendingSubmenuIndex() const { return m_pendingSubmenu; }

    void SetFontSize(uint16_t pixelSize);
    void SetMaxHeight(float height);
    // Row metrics so an editor popup can match its own style sheet instead of the control default.
    void SetMetrics(float itemHeight, float separatorHeight, float padding);
    /**
     * @brief Sets the hovered-row fill and label colours.
     * @param background Fill painted behind the hovered enabled row.
     * @param text Label and shortcut colour on that row.
     * @note Disabled and separator rows never take the highlight, matching the editor's
     *       `MenuItem:hover:enabled` rule.
     */
    void SetHighlightColors(NLS::Maths::Color background, NLS::Maths::Color text);

    // Advances hover timers and the submenu delay. A host calls this once per frame before Draw.
    void Tick();
    // Consumes pointer, wheel and keyboard input. Returns true when the event belonged to the menu.
    bool Dispatch(const UIInputEvent& input);
    /**
     * @brief Paints all open levels relative to the destination surface.
     * @param snapshot Destination draw list.
     * @param origin Surface origin in the coordinate system passed to ShowAt.
     */
    void Draw(UIDrawSnapshot& snapshot, NLS::Maths::Vector2 origin = {}) const;

private:
    struct Level
    {
        const std::vector<GenericMenuItem>* items = nullptr;
        std::vector<NLS::Maths::Rect> rects;
        NLS::Maths::Rect rect{};
        int hover = -1;
        float scroll = 0.0f;
        UIScrollRange scrollRange{};
        bool opensLeft = false;
        std::size_t parentIndex = static_cast<std::size_t>(-1);
    };

    [[nodiscard]] float ItemHeight(const GenericMenuItem& item) const;
    [[nodiscard]] float ContentHeight(const std::vector<GenericMenuItem>& items) const;
    [[nodiscard]] float ContentWidth(const std::vector<GenericMenuItem>& items) const;
    void LayoutLevel(Level& level, const Level* parent) const;
    void CancelPendingSubmenu();
    void LayoutAll();
    void OpenSubmenu(std::size_t index, bool focusFirst = false);
    void FocusFirstItem(Level& level);
    void CloseDeepestSubmenu();
    void EnsureHighlightVisible(Level& level);
    void MoveHighlight(int direction);
    void ActivateHighlighted();
    [[nodiscard]] int HitTestLevel(NLS::Maths::Vector2 point) const;
    [[nodiscard]] int HitTestItem(const Level& level, NLS::Maths::Vector2 point) const;
    void DrawLevel(UIDrawSnapshot& snapshot, const Level& level, uint64_t sortKey,
                   NLS::Maths::Vector2 origin, std::size_t levelIndex) const;

    std::vector<GenericMenuItem> m_items;
    Level m_root;
    std::vector<Level> m_levels;
    NLS::Maths::Rect m_bounds{};
    NLS::Maths::Vector2 m_position{};
    bool m_open = false;
    uint16_t m_fontSize = 12u;
    float m_maxHeight = 0.0f;
    float m_itemHeight = 22.0f;
    float m_separatorHeight = 9.0f;
    float m_padding = 4.0f;
    NLS::Maths::Color m_highlightBackground{0.243f, 0.373f, 0.588f, 1.0f};
    NLS::Maths::Color m_highlightText{1.0f, 1.0f, 1.0f, 1.0f};
    std::size_t m_pendingSubmenu = static_cast<std::size_t>(-1);
    int m_pendingSubmenuLevel = -1;
    std::chrono::steady_clock::time_point m_pendingSubmenuSince{};
};
} // namespace NLS::UI
