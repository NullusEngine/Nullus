#pragma once

#include "Panels/MenuBar.h"

#include <array>
#include <map>
#include <string_view>
#include <utility>

namespace NLS::Editor
{
class PanelsManager;
class IconPainter;

class EditorTopBar final : public UI::Panel
{
public:
    explicit EditorTopBar(PanelsManager& panels, IconPainter* icons = nullptr, EditorWindowRoot* windowRoot = nullptr);
    void RegisterWindowPanel(const std::string& name, UI::Panel& panel);
    bool RegisterCommand(const std::string& path, std::function<void()> execute);
    void UnregisterCommand(const std::string& path);
    [[nodiscard]] const std::map<std::string, std::function<void()>>& Commands() const { return m_commands; }
    bool HasOpenMenu() const;
    void SetPopupPresenter(MenuBar::PopupPresenter presenter) { m_menu.SetPopupPresenter(std::move(presenter)); }
    void DrainMenuActions();
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

    // One row of the bar: the category label, its left edge and its width.
    struct CategoryBand
    {
        std::string_view category;
        float x = 0.0f;
        float width = 0.0f;
    };
    [[nodiscard]] static std::vector<CategoryBand> BuildCategoryBands();

private:
    /// @brief Tracks the menu, playback controls, theme, and icon resources.
    void PrepareContent() override;

    // Collects one category's rows with the shared row shapes so each category builder only
    // describes its own commands.
    class EntryList;
    using CategoryBuilder = void (EditorTopBar::*)(EntryList&);

    std::vector<MenuBar::Entry> EntriesFor(std::string_view category);
    void AppendCategoryEntries(std::string_view category, EntryList& menu);
    void AppendRegisteredCommands(std::string_view category, EntryList& menu);
    void AppendCategoryTailEntries(std::string_view category, EntryList& menu);
    std::vector<MenuBar::Entry> BuildBuildEntries();
    std::vector<MenuBar::Entry> BuildLayoutEntries();
    void AppendFileEntries(EntryList& menu);
    void AppendEditEntries(EntryList& menu);
    void AppendAssetsEntries(EntryList& menu);
    void AppendGameObjectEntries(EntryList& menu);
    void AppendWindowEntries(EntryList& menu);
    void AppendToolsEntries(EntryList& menu);
    void AppendHelpEntries(EntryList& menu);
    static const std::array<std::pair<std::string_view, CategoryBuilder>, 7>& CategoryBuilders();

    void ShowMenu(std::string_view category, float position);
    // Switches the open menu to `category` when the pointer travels across the bar, the way a
    // menu bar behaves once one of its menus is open. A click still opens and closes.
    void HoverMenu(std::string_view category, float position);
    void OpenPanel(const std::string& label);

    PanelsManager& m_panels;
    IconPainter* m_icons = nullptr;
    EditorWindowRoot* m_windowRoot = nullptr;
    MenuBar& m_menu;
    std::string m_menuName;
    std::map<std::string, std::string> m_windowPanels;
    std::map<std::string, std::function<void()>> m_commands;
};
}
