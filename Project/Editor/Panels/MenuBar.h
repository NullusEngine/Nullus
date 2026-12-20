#pragma once

#include <UI/Controls/GenericMenu.h>
#include <UI/Panels/Panel.h>

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace NLS::Editor
{
class EditorWindowRoot;

class MenuBar final : public UI::Panel
{
public:
    // A menu row: a label, an optional right-aligned shortcut, a checked state, an enabled state,
    // or a separator between groups. A row without an action is disabled even when the caller
    // did not say so.
    struct Entry
    {
        std::string id;
        std::string label;
        std::function<void()> execute;
        bool selected = false;
        std::string shortcut;
        bool separator = false;
        bool enabled = true;
        // Nested items open as a submenu. A submenu entry's own execute is ignored; its children
        // carry the actions.
        std::vector<Entry> submenu;
    };

    explicit MenuBar(EditorWindowRoot* windowRoot = nullptr);
    void Show(std::vector<Entry> entries, Maths::Vector2 anchor, Maths::Vector2 surface);
    /**
     * @brief Hosts a panel's menu above the dock windows.
     * @param menu Open menu in main-window logical coordinates.
     */
    void ShowContextMenu(std::shared_ptr<UI::GenericMenu> menu);
    /**
     * @brief Identifies a panel popup sharing the top bar's menu window.
     * @return True while a panel menu is open.
     */
    [[nodiscard]] bool IsContextMenu() const { return IsOpened() && m_contextMenu != nullptr; }
    /**
     * @brief Reports whether the visible menu surface belongs to the native popup host.
     * @return False when the host refused the window and the docked panel paints the menu.
     */
    [[nodiscard]] bool IsHostedNatively() const { return m_hostedNatively; }
    using PopupPresenter = std::function<bool(MenuBar&, Maths::Rect, std::function<void()>)>;
    void SetPopupPresenter(PopupPresenter presenter) { m_popupPresenter = std::move(presenter); }
    void DrainActions();
    /**
     * @brief Provides the visible menu outlines for native popup clipping.
     * @return Main-window logical rectangles ordered from root to deepest submenu.
     */
    [[nodiscard]] const std::vector<Maths::Rect>& GetPopupRects() const { return m_popupRects; }
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

protected:
    /**
     * @brief Cancels a hosted menu when its window is dismissed.
     * @param opened Whether the popup is visible.
     */
    void OnOpenChanged(bool opened) override;
    void OnFocusChanged(bool focused) override;

private:
    UI::GenericMenu& ActiveMenu() { return m_contextMenu ? *m_contextMenu : m_menu; }
    void OpenMenu();
    void UpdatePopupBounds(bool opening);

    EditorWindowRoot* m_windowRoot = nullptr;
    std::vector<Maths::Rect> m_popupRects;
    UI::GenericMenu m_menu;
    std::shared_ptr<UI::GenericMenu> m_contextMenu;
    std::function<void()> m_pendingAction;
    bool m_closeAfterInput = false;
    // True when the native popup host owns the visible menu surface; the docked panel only
    // paints the menu itself when hosting failed.
    bool m_hostedNatively = false;
    PopupPresenter m_popupPresenter;
};
}
