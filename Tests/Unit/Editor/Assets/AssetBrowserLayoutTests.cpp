#include <gtest/gtest.h>

#include "Core/EditorStyle.h"
#include "Panels/AssetBrowserLayout.h"
#include <Platform/Process/Process.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/Scroller.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/Slider.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Core/VisualPanel.h>
#include <UI/Events/UIInputRouter.h>
#include <UI/Styling/UIStyleSheet.h>

namespace NLS::Tests
{
namespace
{
class AssetBrowserLayoutTests : public testing::Test
{
protected:
    UI::IdentityScopeGuard identity{"asset-browser-test"};
    Editor::AssetBrowserLayout layout{Platform::ResolveInstallResourceRoots().editorAssetsRoot};
    std::shared_ptr<const UI::UIStyleSheet> styles = layout.ResolveStyles(Editor::GetEditorNSSTheme());
};

Maths::Rect BoundsInPanel(const UI::UIElement& element)
{
    auto bounds = element.GetLayoutRect();
    for (auto* parent = element.GetParent(); parent; parent = parent->GetParent())
    {
        bounds.x += parent->GetLayoutRect().x;
        bounds.y += parent->GetLayoutRect().y;
    }
    return bounds;
}

TEST_F(AssetBrowserLayoutTests, SplitterMovesContentAndKeepsBothViewportsClipped)
{
    auto initial = layout.Instantiate({}, {1000, 400});
    auto resized = layout.Instantiate({.sidebarWidth = 330}, {1000, 400});
    ASSERT_TRUE(initial.root && resized.root);
    const auto* toolbarElement = resized.root->FindByName("browser-toolbar");
    ASSERT_NE(toolbarElement, nullptr);
    const auto toolbar = BoundsInPanel(*toolbarElement);
    const auto folders = BoundsInPanel(*resized.folders);
    EXPECT_FLOAT_EQ(toolbar.x, 0.0f);
    EXPECT_FLOAT_EQ(toolbar.width, 1000.0f);
    EXPECT_FLOAT_EQ(folders.y, toolbar.y + toolbar.height);
    EXPECT_FLOAT_EQ(folders.y + folders.height, 400.0f);
    EXPECT_LT(BoundsInPanel(*resized.create).x, folders.width);
    EXPECT_FLOAT_EQ(BoundsInPanel(*initial.search).x, BoundsInPanel(*resized.search).x);
    EXPECT_FLOAT_EQ(initial.folders->GetViewExtent().x, 204.0f);
    EXPECT_FLOAT_EQ(resized.folders->GetViewExtent().x, 330.0f);
    const auto splitter = BoundsInPanel(*resized.splitter);
    const auto grid = BoundsInPanel(*resized.grid);
    EXPECT_FLOAT_EQ(splitter.x, resized.folders->GetViewExtent().x);
    EXPECT_FLOAT_EQ(splitter.x + splitter.width, grid.x);
    EXPECT_FLOAT_EQ(initial.grid->GetLayoutRect().width - grid.width, folders.width - initial.folders->GetViewExtent().x);
    EXPECT_EQ(resized.root->HitTest({splitter.x + 1, 100}), resized.splitter);
    EXPECT_EQ(resized.root->HitTest({grid.x + 1, grid.y + 1}), resized.grid);
    EXPECT_TRUE(resized.grid->GetLayout().clipChildren);
    EXPECT_TRUE(resized.folders->UsesLayoutExtent());
}

TEST_F(AssetBrowserLayoutTests, SingleColumnReclaimsNavigationAndFooterSpace)
{
    auto normal = layout.Instantiate({}, {650, 320});
    auto single = layout.Instantiate({.twoColumns = false}, {650, 320});
    ASSERT_TRUE(normal.root && single.root);
    EXPECT_FALSE(single.folders->IsVisibleInHierarchy());
    EXPECT_FALSE(single.splitter->IsVisibleInHierarchy());
    EXPECT_FALSE(single.saveSearch->IsVisibleInHierarchy());
    EXPECT_FALSE(single.breadcrumbs->IsVisibleInHierarchy());
    EXPECT_FALSE(single.iconSize->IsVisibleInHierarchy());
    const auto grid = BoundsInPanel(*single.grid);
    const auto toolbar = BoundsInPanel(*single.create);
    EXPECT_LT(grid.y, BoundsInPanel(*normal.grid).y);
    EXPECT_GT(grid.width, normal.grid->GetLayoutRect().width);
    EXPECT_GE(grid.y, toolbar.y + toolbar.height);
    EXPECT_FLOAT_EQ(grid.y + grid.height, 320.0f);
}

TEST_F(AssetBrowserLayoutTests, RangeFollowsAvailableWidthAndDialogOccupiesItsOwnRow)
{
    auto wide = layout.Instantiate({.searching = true}, {940, 400});
    auto narrow = layout.Instantiate({.searching = true, .hasQuery = true, .editingName = true}, {320, 400});
    ASSERT_TRUE(wide.root && narrow.root);
    EXPECT_FALSE(wide.breadcrumbs->IsVisibleInHierarchy());
    EXPECT_TRUE(wide.scopeButtons.back()->IsVisibleInHierarchy());
    EXPECT_FALSE(wide.scopeDropdown->IsVisibleInHierarchy());
    EXPECT_FALSE(wide.clearSearch->IsVisibleInHierarchy());
    EXPECT_FALSE(wide.name->IsVisibleInHierarchy());
    EXPECT_FALSE(narrow.scopeButtons.front()->IsVisibleInHierarchy());
    EXPECT_TRUE(narrow.scopeDropdown->IsVisibleInHierarchy());
    EXPECT_TRUE(narrow.clearSearch->IsVisibleInHierarchy());
    const auto range = BoundsInPanel(*narrow.scopeDropdown);
    const auto name = BoundsInPanel(*narrow.name);
    const auto cancel = BoundsInPanel(*narrow.cancelName);
    const auto grid = BoundsInPanel(*narrow.grid);
    EXPECT_GT(range.width, 0);
    EXPECT_GE(name.y, range.y + range.height);
    EXPECT_GE(grid.y, cancel.y + cancel.height);
    EXPECT_LE(cancel.x + cancel.width, grid.x + grid.width);
    EXPECT_FLOAT_EQ(grid.y + grid.height, BoundsInPanel(*narrow.iconSize).y);
}

TEST_F(AssetBrowserLayoutTests, ToolbarAdaptsToMinimumPanelWidthAndWideWindows)
{
    for (const float width : {230.0f, 460.0f, 1400.0f})
    {
        SCOPED_TRACE(width);
        auto view = layout.Instantiate({.hasQuery = true, .sidebarWidth = 380}, {width, 300});
        ASSERT_TRUE(view.root);
        SCOPED_TRACE(testing::Message() << "sidebar=" << view.folders->GetLayoutRect().width
                                        << " grid=" << view.grid->GetLayoutRect().width);
        const UI::UIElement* controls[] = {view.create, view.search, view.clearSearch, view.typeFilter, view.labelFilter, view.saveSearch};
        float right = 0;
        for (const auto* control : controls)
        {
            const auto bounds = BoundsInPanel(*control);
            SCOPED_TRACE(control->GetName());
            EXPECT_GT(bounds.width, 0);
            EXPECT_GE(bounds.x, right);
            EXPECT_LE(bounds.x + bounds.width, width);
            right = bounds.x + bounds.width;
        }
        EXPECT_GE(view.search->GetLayoutRect().width, 54.0f);
        EXPECT_LE(view.search->GetLayoutRect().width, 320.0f);
    }
}

TEST_F(AssetBrowserLayoutTests, ScrollbarReservesItsOwnColumnAndRetainsItThroughHostStyling)
{
    auto view = layout.Instantiate({}, {800, 360});
    ASSERT_TRUE(view.root);
    const auto extent = view.grid->GetLayoutRect();
    EXPECT_FALSE(view.scrollbar->IsVisibleInHierarchy());
    view.ShowScrollbar(true);
    const auto expected = BoundsInPanel(*view.grid);
    EXPECT_LT(expected.width, extent.width);
    EXPECT_FLOAT_EQ(expected.height, extent.height);
    UI::VisualPanel panel;
    panel.SetStyleSheet(styles);
    panel.SetRoot(std::move(view.root));
    panel.SetSettings({800, 360, 1.0f, 1});
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));
    const auto grid = BoundsInPanel(*view.grid);
    const auto bar = BoundsInPanel(*view.scrollbar);
    EXPECT_FLOAT_EQ(grid.width, expected.width);
    EXPECT_FLOAT_EQ(grid.height, expected.height);
    EXPECT_FLOAT_EQ(grid.x + grid.width, bar.x);
    EXPECT_FLOAT_EQ(grid.width + bar.width, extent.width);
    EXPECT_FLOAT_EQ(grid.y, bar.y);
    EXPECT_FLOAT_EQ(grid.height, bar.height);
    EXPECT_EQ(panel.GetRoot()->HitTest({bar.x + 1, bar.y + 1}), view.scrollbar);
}
TEST_F(AssetBrowserLayoutTests, LongFooterPathIsClippedBeforeTheSizeSlider)
{
    auto view = layout.Instantiate({}, {460, 300});
    ASSERT_TRUE(view.root);
    view.pathLabel->SetText(std::string(300, 'W'));

    UI::VisualPanel panel;
    panel.SetStyleSheet(styles);
    panel.SetRoot(std::move(view.root));
    panel.SetSettings({460, 300, 1.0f, 1});
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));
    const auto path = BoundsInPanel(*view.pathLabel);
    const auto slider = BoundsInPanel(*view.iconSize);
    EXPECT_GT(path.width, 0);
    EXPECT_LE(path.x + path.width, slider.x);
    EXPECT_EQ(view.pathLabel->GetStyle().textOverflow, UI::UITextOverflow::Ellipsis);
    EXPECT_EQ(view.pathLabel->GetStyle().whiteSpace, UI::UITextWhiteSpace::NoWrap);
    EXPECT_TRUE(view.pathLabel->GetLayout().clipChildren);
}

TEST_F(AssetBrowserLayoutTests, BrowserMatchesEditorSurfacesInBothThemesWithoutChangingLayout)
{
    struct RestoreTheme
    {
        Editor::EditorThemeKind original = Editor::GetEditorThemeKind();
        ~RestoreTheme() { Editor::SetEditorThemeKind(original); }
    } restore;
    const auto checkTheme = [&](Editor::EditorThemeKind kind, const Editor::AssetBrowserView& view)
    {
        SCOPED_TRACE(static_cast<int>(kind));
        ASSERT_TRUE(view.root);
        const auto* toolbar = view.root->FindByName("browser-toolbar");
        const auto* searchBox = view.root->FindByName("search-box");
        ASSERT_NE(toolbar, nullptr);
        ASSERT_NE(searchBox, nullptr);

        const auto theme = Editor::GetEditorNSSTheme();
        UI::UIElement panel(UI::UIElementType::Panel, "reference-panel");
        panel.AddClass("editor-surface");
        UI::UIElement topbar(UI::UIElementType::Panel, "reference-toolbar");
        topbar.AddClass("editor-topbar");
        UI::TextField search("reference-search");
        search.AddClass("editor-search");
        const auto background = theme->Resolve(panel).backgroundColor;
        EXPECT_EQ(view.root->GetStyle().backgroundColor, background);
        EXPECT_EQ(view.folders->GetStyle().backgroundColor, background);
        for (auto* node = view.grid; node != nullptr; node = node->GetParent())
        {
            SCOPED_TRACE(node->GetName());
            const auto color = node->GetStyle().backgroundColor;
            EXPECT_TRUE(color.a == 0.0f || color == background);
        }
        EXPECT_EQ(toolbar->GetStyle().backgroundColor, theme->Resolve(topbar).backgroundColor);
        EXPECT_EQ(searchBox->GetStyle().backgroundColor, theme->Resolve(search).backgroundColor);
    };
    const auto createView = [&](Editor::EditorThemeKind kind)
    {
        Editor::SetEditorThemeKind(kind);
        (void)layout.ResolveStyles(Editor::GetEditorNSSTheme());
        auto view = layout.Instantiate({}, {800, 360});
        checkTheme(kind, view);
        return view;
    };
    auto dark = createView(Editor::EditorThemeKind::Dark);
    auto light = createView(Editor::EditorThemeKind::Light);
    ASSERT_TRUE(dark.root && light.root);
    EXPECT_NE(dark.root->GetStyle().backgroundColor, light.root->GetStyle().backgroundColor);
    EXPECT_FLOAT_EQ(dark.grid->GetLayoutRect().width, light.grid->GetLayoutRect().width);
    EXPECT_FLOAT_EQ(dark.grid->GetLayoutRect().height, light.grid->GetLayoutRect().height);
}

TEST_F(AssetBrowserLayoutTests, RebuiltToolbarKeepsItsButtonAndRefreshesTheClickHandler)
{
    auto first = layout.Instantiate({}, {800, 360});
    ASSERT_TRUE(first.root);
    auto* originalButton = first.create;
    int oldClicks = 0;
    int newClicks = 0;
    first.create->AddEventListener(UI::UIEventType::Click, [&](UI::UIEvent&)
                                   { ++oldClicks; });

    UI::VisualPanel panel;
    panel.SetStyleSheet(styles);
    panel.SetRoot(std::move(first.root), true);
    panel.SetSettings({800, 360, 1.0f, 1});
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    auto next = layout.Instantiate({.searching = true, .hasQuery = true}, {800, 360});
    ASSERT_TRUE(next.root);
    UI::UIElement* clicked = nullptr;
    next.create->AddEventListener(UI::UIEventType::Click, [&](UI::UIEvent& event)
                                  {
        ++newClicks;
        clicked = event.currentTarget; });
    panel.SetRoot(std::move(next.root), true);
    ASSERT_TRUE(panel.BuildFrame(snapshot));
    auto* button = panel.GetRoot()->FindByName("create-menu");
    ASSERT_EQ(button, originalButton);
    const auto bounds = BoundsInPanel(*button);
    UI::UIInputRouter input;
    input.SetRoot(panel.GetRoot());
    ASSERT_TRUE(input.DispatchPointer(UI::UIEventType::PointerDown, {bounds.x + 4, bounds.y + 4}));
    ASSERT_TRUE(input.DispatchPointer(UI::UIEventType::PointerUp, {bounds.x + 4, bounds.y + 4}));
    EXPECT_EQ(oldClicks, 0);
    EXPECT_EQ(newClicks, 1);
    EXPECT_EQ(clicked, button);
}
} // namespace
} // namespace NLS::Tests
