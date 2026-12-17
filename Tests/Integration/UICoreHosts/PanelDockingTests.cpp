#include "Core/PanelsManager.h"
#include "Settings/EditorPrefs.h"
#include "UI/EditorViewHost.h"
#include "UI/PanelDocking.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>

namespace NLS::Tests
{
namespace
{
using namespace NLS::Editor;
using UI::EPanelDock;

class PanelDockingTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        auto& prefs = EditorPrefs::Instance();
        previous = prefs.GetPath();
        directory = std::filesystem::temp_directory_path() / ("NullusDockPrefs-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        prefs.SetPath(directory / "prefs.json");
    }

    void TearDown() override
    {
        EditorPrefs::Instance().SetPath(previous);
        std::filesystem::remove(directory / "prefs.json");
        std::filesystem::remove(directory);
    }

    UI::Panel& Add(UI::PanelSpec spec)
    {
        const auto name = spec.name;
        return panels.AddPanel(name, std::make_unique<UI::Panel>(std::move(spec)));
    }

    void Sync()
    {
        host.Sync(panels, {1000.0f, 600.0f}, ++frame);
    }

    void Choose(const UI::Panel& panel, const std::string& label, const std::string& target = {})
    {
        UI::GenericMenu menu;
        AppendPanelDockMenu(panel, panels.GetRegistry(), menu);
        const auto* root = menu.GetItem(0u);
        ASSERT_NE(root, nullptr);
        ASSERT_EQ(root->label, "Default Dock");
        const auto item = std::find_if(root->submenu.begin(), root->submenu.end(), [&](const auto& entry)
                                       { return entry.label == label; });
        ASSERT_NE(item, root->submenu.end());
        const auto* choice = &*item;
        if (!target.empty())
        {
            const auto it = std::find_if(item->submenu.begin(), item->submenu.end(), [&](const auto& entry)
                                         { return entry.label == target; });
            ASSERT_NE(it, item->submenu.end());
            choice = &*it;
        }
        ASSERT_TRUE(choice->action);
        choice->action();
    }

    void Reopen(UI::Panel& panel)
    {
        panel.Close();
        Sync();
        panel.Open();
        Sync();
    }

    PanelsManager panels;
    EditorViewHost host;
    uint64_t frame = 0u;
    std::filesystem::path previous;
    std::filesystem::path directory;
};

TEST_F(PanelDockingTests, ResolvesLaterRegisteredAnchorByIdentityAndDoesNotMoveExistingTabs)
{
    Add({.name = "Console", .identity = "console", .dock = EPanelDock::Bottom, .dockWith = "assets"});
    Add({.name = "Workspace", .identity = "main"});
    Add({.name = "Files", .identity = "assets", .dock = EPanelDock::Bottom});
    Sync();
    auto* area = host.FindDockContaining("Console");
    ASSERT_NE(area, nullptr);
    EXPECT_EQ(area, host.FindDockContaining("Files"));
    EXPECT_NE(area, host.FindDockContaining("Workspace"));
    EXPECT_GT(area->GetRect().y, 0.0f);
    const auto tree = host.GetWorkspaceDock()->CaptureLayout();
    Sync();
    EXPECT_EQ(host.GetWorkspaceDock()->CaptureLayout(), tree);
    panels.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tmain\tconsole\nL\t0\tassets\n");
    Sync();
    EXPECT_EQ(host.FindDockContaining("Console"), host.FindDockContaining("Workspace"));
    EXPECT_NE(host.FindDockContaining("Console"), host.FindDockContaining("Files"));
}

TEST_F(PanelDockingTests, CreatesMissingEdgesAndReusesTheRequestedGroup)
{
    Add({.name = "Document"});
    Sync();
    auto& panel = Add({.name = "Tool", .dock = EPanelDock::Right});
    Sync();
    auto* right = host.FindDockContaining("Tool");
    ASSERT_NE(right, nullptr);
    EXPECT_GT(right->GetRect().x, 0.0f);
    Add({.name = "Other", .dock = EPanelDock::Right});
    Sync();
    EXPECT_EQ(host.FindDockContaining("Other"), right);
    Choose(panel, "Left");
    Sync();
    EXPECT_EQ(host.FindDockContaining("Tool"), right);
    Reopen(panel);
    auto* left = host.FindDockContaining("Tool");
    ASSERT_NE(left, nullptr);
    EXPECT_FLOAT_EQ(left->GetRect().x, 0.0f);
    EXPECT_GT(host.FindDockContaining("Document")->GetRect().x, 0.0f);
    Choose(panel, "Top");
    Reopen(panel);
    EXPECT_FLOAT_EQ(host.FindDockContaining("Tool")->GetRect().y, 0.0f);
    EXPECT_GT(host.FindDockContaining("Document")->GetRect().y, 0.0f);
    Choose(panel, "Center");
    Reopen(panel);
    EXPECT_EQ(host.FindDockContaining("Tool"), host.FindDockContaining("Document"));
}

TEST_F(PanelDockingTests, MenuOverrideSurvivesReloadRenameAndReset)
{
    Add({.name = "Document", .identity = "doc"});
    auto& tools = Add({.name = "Tools", .identity = "tools", .dock = EPanelDock::Right});
    auto& panel = Add({.name = "Log", .identity = "log", .dock = EPanelDock::Bottom});
    Sync();
    Choose(panel, "Tab With", "Tools");
    ASSERT_TRUE(EditorPrefs::Instance().Load());
    tools.SetName("Renamed");
    Reopen(panel);
    EXPECT_EQ(host.FindDockContaining("Log"), host.FindDockContaining("Renamed"));
    Choose(panel, "Panel Default");
    Reopen(panel);
    EXPECT_FALSE(GetPanelDockPreference(panel));
    EXPECT_GT(host.FindDockContaining("Log")->GetRect().y, 0.0f);
    EXPECT_NE(host.FindDockContaining("Log"), host.FindDockContaining("Renamed"));
}

TEST_F(PanelDockingTests, MissingAndCyclicAnchorsDoNotOpenHiddenPanelsOrDuplicateTabs)
{
    Add({.name = "Document"});
    auto& hidden = Add({.name = "Hidden", .opened = false});
    Add({.name = "Bottom", .dock = EPanelDock::Bottom, .dockWith = "Hidden"});
    Add({.name = "A", .dockWith = "B"});
    Add({.name = "B", .dockWith = "A"});
    Sync();
    EXPECT_FALSE(hidden.IsOpened());
    EXPECT_EQ(host.GetWorkspaceDock()->GetPaneCount(), 4u);
    EXPECT_EQ(host.FindDockContaining("A"), host.FindDockContaining("B"));
    EXPECT_GT(host.FindDockContaining("Bottom")->GetRect().y, 0.0f);
}

TEST_F(PanelDockingTests, FloatingDefaultCentersAndRespectsAnExplicitRect)
{
    Add({.name = "Document"});
    auto& tool = Add({.name = "Tool", .floatingSize = {480.0f, 320.0f}});
    Sync();
    Choose(tool, "Floating");
    Reopen(tool);
    EXPECT_EQ(tool.GetDock(), EPanelDock::Floating);
    EXPECT_FLOAT_EQ(tool.GetRect().x, 260.0f);
    EXPECT_FLOAT_EQ(tool.GetRect().y, 140.0f);
    EXPECT_FLOAT_EQ(tool.GetRect().width, 480.0f);
    EXPECT_FLOAT_EQ(tool.GetRect().height, 320.0f);
    tool.Close();
    Sync();
    tool.SetRect({40.0f, 30.0f, 360.0f, 240.0f});
    tool.Open();
    Sync();
    EXPECT_FLOAT_EQ(tool.GetRect().x, 40.0f);
    EXPECT_FLOAT_EQ(tool.GetRect().width, 360.0f);
    Choose(tool, "Panel Default");
    Reopen(tool);
    EXPECT_EQ(host.FindDockContaining("Tool"), host.FindDockContaining("Document"));
}

TEST_F(PanelDockingTests, StartupUsesTheOverrideOnlyWhenTheLayoutHasNoPlacement)
{
    Add({.name = "Document"});
    auto& placed = Add({.name = "Placed"});
    auto& missing = Add({.name = "Missing"});
    auto& restored = Add({.name = "Restored", .dock = EPanelDock::Floating});
    restored.SetRect({75.0f, 50.0f, 440.0f, 260.0f});
    Choose(placed, "Floating");
    Choose(missing, "Floating");
    Choose(restored, "Center");
    ASSERT_TRUE(EditorPrefs::Instance().Load());
    panels.SetWorkspaceLayout("L\t0\tDocument\tPlaced\n");
    Sync();
    EXPECT_EQ(host.FindDockContaining("Placed"), host.FindDockContaining("Document"));
    EXPECT_EQ(missing.GetDock(), EPanelDock::Floating);
    EXPECT_FLOAT_EQ(missing.GetRect().x, 300.0f);
    EXPECT_EQ(restored.GetDock(), EPanelDock::Floating);
    EXPECT_FLOAT_EQ(restored.GetRect().x, 75.0f);
    EXPECT_FLOAT_EQ(restored.GetRect().width, 440.0f);
}

TEST_F(PanelDockingTests, ANormallyFloatingToolCanJoinADocumentAndFallBackWhenItCloses)
{
    auto& document = Add({.name = "Document"});
    auto& tool = Add({.name = "Palette", .dock = EPanelDock::Floating, .opened = false});
    Sync();
    Choose(tool, "Tab With", "Document");
    tool.Open();
    Sync();
    EXPECT_EQ(host.FindDockContaining("Palette"), host.FindDockContaining("Document"));
    EXPECT_EQ(tool.GetDock(), EPanelDock::Center);
    document.Close();
    Reopen(tool);
    EXPECT_EQ(tool.GetDock(), EPanelDock::Floating);
    EXPECT_FALSE(document.IsOpened());
}

TEST_F(PanelDockingTests, ExplicitAddTabWinsOverFloatingPreference)
{
    Add({.name = "Document"});
    auto& tool = Add({.name = "Tool", .opened = false});
    Choose(tool, "Floating");
    Sync();
    auto* area = host.FindDockContaining("Document");
    ASSERT_NE(area, nullptr);
    UI::UIInputEvent event;
    event.type = UI::UIEventType::ContextMenu;
    event.position = {10.0f, 8.0f};
    ASSERT_TRUE(host.Dispatch(event));
    const auto rows = area->GetTabMenuItemRects();
    ASSERT_GE(rows.size(), 4u);
    event.type = UI::UIEventType::PointerDown;
    event.position = {rows[3].x + 10.0f, rows[3].y + 8.0f};
    ASSERT_TRUE(host.Dispatch(event));
    const auto choices = area->GetTabMenuSubmenuItemRects();
    ASSERT_EQ(choices.size(), 1u);
    event.position = {choices[0].x + 10.0f, choices[0].y + 8.0f};
    ASSERT_TRUE(host.Dispatch(event));
    Sync();
    EXPECT_EQ(host.FindDockContaining("Tool"), area);
    EXPECT_EQ(tool.GetDock(), EPanelDock::Center);
    Reopen(tool);
    EXPECT_EQ(tool.GetDock(), EPanelDock::Floating);
}

TEST_F(PanelDockingTests, ContextMenuExcludesChromeAndTransientWindows)
{
    auto& chrome = Add({.name = "Bar", .dock = EPanelDock::Top, .fixedHeight = 24.0f});
    auto& popup = Add({.name = "Popup", .dock = EPanelDock::Floating, .opened = false, .persistLayout = false});
    Add({.name = "Document"});
    Sync();
    UI::GenericMenu menu;
    AppendPanelDockMenu(chrome, panels.GetRegistry(), menu);
    AppendPanelDockMenu(popup, panels.GetRegistry(), menu);
    EXPECT_EQ(menu.GetItemCount(), 0u);
    auto* area = host.FindDockContaining("Document");
    ASSERT_NE(area, nullptr);
    const auto tab = area->GetTabRect(0u);
    UI::UIInputEvent input;
    input.type = UI::UIEventType::ContextMenu;
    input.position = {tab.x + 10.0f, tab.y + 8.0f};
    ASSERT_TRUE(host.Dispatch(input));
    const auto labels = area->GetTabMenuLabels();
    EXPECT_NE(std::find(labels.begin(), labels.end(), "Default Dock"), labels.end());
}
} // namespace
} // namespace NLS::Tests
