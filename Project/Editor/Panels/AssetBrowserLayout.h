#pragma once

#include <UI/Documents/UIDocument.h>

#include <array>
#include <filesystem>
#include <memory>
#include <optional>

namespace NLS::UI
{
class Button;
class Dropdown;
class Image;
class Label;
class Scroller;
class ScrollView;
class Slider;
class TextField;
} // namespace NLS::UI

namespace NLS::Editor
{
struct AssetBrowserGridLayout;
struct AssetBrowserGroupSegment;

/** @brief Presentation state that changes the space available to the asset grid. */
struct AssetBrowserLayoutState
{
    bool twoColumns = true;
    bool searching = false;
    bool hasQuery = false;
    bool editingName = false;
    float sidebarWidth = 0.0f;
};

/** @brief Named controls borrowed from the root until it is handed to the panel. */
struct AssetBrowserView
{
    std::unique_ptr<UI::UIElement> root;
    UI::ScrollView* folders = nullptr;
    UI::UIElement* splitter = nullptr;
    UI::Button* create = nullptr;
    UI::TextField* search = nullptr;
    UI::Button* clearSearch = nullptr;
    UI::Button* saveSearch = nullptr;
    UI::Button* typeFilter = nullptr;
    UI::Button* labelFilter = nullptr;
    UI::UIElement* breadcrumbs = nullptr;
    std::array<UI::Button*, 4> scopeButtons{};
    UI::Dropdown* scopeDropdown = nullptr;
    UI::TextField* name = nullptr;
    UI::Button* acceptName = nullptr;
    UI::Button* cancelName = nullptr;
    UI::UIElement* grid = nullptr;
    UI::Scroller* scrollbar = nullptr;
    UI::UIElement* pathSegments = nullptr;
    UI::Image* pathIcon = nullptr;
    UI::Label* pathLabel = nullptr;
    UI::Slider* iconSize = nullptr;

    /**
     * @brief Reserves a scrollbar column only when the virtual content overflows.
     * @param visible Whether scrolling is possible.
     */
    void ShowScrollbar(bool visible);

    /**
     * @brief Draws one visible row of child previews behind the interactive grid cards.
     * @param layout Grid in logical units.
     * @param segment Children of a single asset within this row.
     * @param scrollOffset Distance scrolled from the top of the grid.
     * @param styles Active browser theme.
     */
    void AddSubAssetStrip(const AssetBrowserGridLayout& layout, const AssetBrowserGroupSegment& segment,
                          float scrollOffset, const UI::UIStyleSheet& styles);
};

/** @brief Caches the browser document and its cascade for a panel instance. */
class AssetBrowserLayout
{
public:
    /**
     * @brief Loads the editor's browser template and its referenced styles.
     * @param editorAssets Directory containing the editor UI resources.
     */
    explicit AssetBrowserLayout(const std::filesystem::path& editorAssets);

    /**
     * @brief Combines document rules with the host theme when the theme changes.
     * @param theme Active editor style sheet.
     * @return The sheet to keep installed for subsequent panel style passes.
     */
    [[nodiscard]] std::shared_ptr<const UI::UIStyleSheet> ResolveStyles(const std::shared_ptr<const UI::UIStyleSheet>& theme);

    /**
     * @brief Measures the fixed controls before populating the virtual rows.
     * @param state Visible browser sections and the user-selected sidebar width.
     * @param surface Available panel size in logical units.
     * @return Bound controls or a view with no root if the document is invalid.
     */
    [[nodiscard]] AssetBrowserView Instantiate(const AssetBrowserLayoutState& state, Maths::Vector2 surface) const;

private:
    std::optional<UI::UIDocument> m_document;
    std::shared_ptr<const UI::UIStyleSheet> m_theme;
    std::shared_ptr<const UI::UIStyleSheet> m_styles;
};
} // namespace NLS::Editor
