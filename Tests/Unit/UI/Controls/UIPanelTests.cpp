#include "UI/Panels/Panel.h"

#include <gtest/gtest.h>

// The panel's state and the registry's focus rules.
//
// A panel is the part of a window that the window system does not own -- whether it is open, whether it has
// focus, what it is called, what it contains -- so these tests run without a window system at all. The focus
// rules are the ones that bite: a host assigns focus every frame, and two panels believing they are focused
// means keyboard input goes to whichever one the host happened to check last.

namespace NLS::UI
{
namespace
{
    // A panel with content, to check the part of the contract a derived panel inherits.
    class TestPanel final : public Panel
    {
    public:
        explicit TestPanel(const PanelSpec spec) : Panel(spec) {}

        int openChanges = 0;
        int focusChanges = 0;
        bool lastOpenState = false;
        bool lastFocusState = false;

    protected:
        void OnOpenChanged(bool opened) override
        {
            ++openChanges;
            lastOpenState = opened;
        }

        void OnFocusChanged(bool focused) override
        {
            ++focusChanges;
            lastFocusState = focused;
        }
    };
}

TEST(PanelTests, APanelReportsTheStateItWasCreatedWith)
{
    PanelSpec spec;
    spec.name = "Scene View";
    spec.identity = "sceneView";
    spec.dock = EPanelDock::Center;

    Panel panel(spec);
    EXPECT_EQ(panel.GetName(), "Scene View");
    EXPECT_EQ(panel.GetIdentity(), "sceneView");
    EXPECT_TRUE(panel.IsOpened());
    EXPECT_FALSE(panel.IsFocused());
}

TEST(PanelTests, AnUnnamedPanelFallsBackToItsNameForIdentity)
{
    // Focus and the host's layout are keyed by identity. Two panels both answering to "" would fight over
    // focus, so one has to be derived.
    PanelSpec spec;
    spec.name = "Inspector";

    Panel panel(spec);
    EXPECT_EQ(panel.GetIdentity(), "Inspector");
}

TEST(PanelTests, ClosingThenOpeningRunsTheHandlersOnceEach)
{
    PanelSpec spec;
    spec.name = "Console";
    TestPanel panel(spec);

    ASSERT_TRUE(panel.IsOpened());
    panel.Close();
    EXPECT_FALSE(panel.IsOpened());
    EXPECT_EQ(panel.openChanges, 1);
    EXPECT_FALSE(panel.lastOpenState);

    panel.Open();
    EXPECT_TRUE(panel.IsOpened());
    EXPECT_EQ(panel.openChanges, 2);
    EXPECT_TRUE(panel.lastOpenState);
}

TEST(PanelTests, SettingTheSameStateTwiceDoesNotRunTheHandlerAgain)
{
    // A host that assigns the panel's state every frame must not produce an undo step or a reflow per frame.
    PanelSpec spec;
    spec.name = "Console";
    TestPanel panel(spec);

    panel.SetOpened(true);
    panel.SetOpened(true);
    EXPECT_EQ(panel.openChanges, 0);
}

TEST(PanelTests, AHandlerSeesTheNewStateWhenItRuns)
{
    // The handler runs after the state is updated. A handler that reads the panel and sees the old value
    // would make every caller write its own "did this actually change" check.
    PanelSpec spec;
    spec.name = "Console";
    spec.opened = false;
    TestPanel panel(spec);

    panel.Open();
    EXPECT_TRUE(panel.IsOpened());
    EXPECT_TRUE(panel.lastOpenState);
}

TEST(PanelTests, ClosingAFocusedPanelGivesUpFocus)
{
    // A closed panel that still holds focus swallows keyboard input: nothing is visible to receive it, and
    // the host keeps routing to it because it believes it is focused.
    PanelSpec spec;
    spec.name = "Console";
    TestPanel panel(spec);

    panel.Focus();
    EXPECT_TRUE(panel.IsFocused());

    panel.Close();
    EXPECT_FALSE(panel.IsFocused());
}

TEST(PanelTests, RenamingAPanelKeepsItsIdentity)
{
    // The identity is what focus and the saved layout are keyed by. The old panel type rebuilt its label
    // from the name, so a rename lost both.
    PanelSpec spec;
    spec.name = "Old Name";
    spec.identity = "stable";

    Panel panel(spec);
    panel.SetName("New Name");

    EXPECT_EQ(panel.GetName(), "New Name");
    EXPECT_EQ(panel.GetIdentity(), "stable");
}

TEST(PanelTests, AContentIdentityIsStableAcrossRenames)
{
    PanelSpec spec;
    spec.name = "Old Name";
    spec.identity = "stable";

    Panel panel(spec);
    const uint64_t before = panel.GetContentIdentity();
    panel.SetName("New Name");
    EXPECT_EQ(panel.GetContentIdentity(), before);
}

TEST(PanelTests, PanelRegistryFindsByStableIdentityNotByName)
{
    PanelSpec spec;
    spec.name = "Scene View";
    spec.identity = "sceneView";

    PanelRegistry registry;
    registry.Add(std::make_unique<Panel>(spec));

    auto* found = registry.Find("sceneView");
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->GetName(), "Scene View");

    EXPECT_EQ(registry.Find("Scene View"), nullptr);
}

TEST(PanelRegistryTests, FocusingAnotherPanelClearsTheFirst)
{
    // Only one panel holds focus. A host that assigns focus every frame would otherwise leave two panels
    // believing they are focused.
    PanelRegistry registry;

    PanelSpec first;
    first.name = "A";
    first.identity = "a";
    PanelSpec second;
    second.name = "B";
    second.identity = "b";

    Panel& panelA = registry.Add(std::make_unique<Panel>(first));
    Panel& panelB = registry.Add(std::make_unique<Panel>(second));

    registry.SetFocused("a");
    EXPECT_TRUE(panelA.IsFocused());
    EXPECT_FALSE(panelB.IsFocused());

    registry.SetFocused("b");
    EXPECT_FALSE(panelA.IsFocused());
    EXPECT_TRUE(panelB.IsFocused());
}

TEST(PanelRegistryTests, ReassigningTheSameFocusIsANoOp)
{
    PanelRegistry registry;
    PanelSpec spec;
    spec.name = "A";
    spec.identity = "a";
    Panel& panel = registry.Add(std::make_unique<Panel>(spec));

    registry.SetFocused("a");
    EXPECT_TRUE(panel.IsFocused());

    // Calling it again must not toggle anything off and back on.
    registry.SetFocused("a");
    EXPECT_TRUE(panel.IsFocused());
}

TEST(PanelRegistryTests, ClearFocusLeavesNoPanelFocused)
{
    // The host calls this when focus leaves the panels entirely -- a modal opening, for example.
    PanelRegistry registry;
    PanelSpec spec;
    spec.name = "A";
    spec.identity = "a";
    Panel& panel = registry.Add(std::make_unique<Panel>(spec));

    registry.SetFocused("a");
    ASSERT_TRUE(panel.IsFocused());

    registry.ClearFocus();
    EXPECT_FALSE(panel.IsFocused());
    EXPECT_EQ(registry.GetFocused(), nullptr);
}

TEST(PanelRegistryTests, ForEachOpenSkipsClosedPanels)
{
    PanelRegistry registry;

    PanelSpec open;
    open.name = "Open";
    open.identity = "open";
    PanelSpec closed;
    closed.name = "Closed";
    closed.identity = "closed";
    closed.opened = false;

    Panel& openPanel = registry.Add(std::make_unique<Panel>(open));
    registry.Add(std::make_unique<Panel>(closed));

    int visited = 0;
    registry.ForEachOpen([&visited, &openPanel](Panel& panel)
    {
        ++visited;
        EXPECT_EQ(&panel, &openPanel);
    });

    EXPECT_EQ(visited, 1);
}

TEST(PanelRegistryTests, FocusingAMissingIdentityLeavesFocusCleared)
{
    // A panel closing underneath a caller is ordinary; assigning focus to it must not leave the previous
    // panel thinking it is still focused, and must not crash.
    PanelRegistry registry;
    PanelSpec spec;
    spec.name = "A";
    spec.identity = "a";
    Panel& panel = registry.Add(std::make_unique<Panel>(spec));

    registry.SetFocused("a");
    ASSERT_TRUE(panel.IsFocused());

    registry.SetFocused("doesNotExist");
    EXPECT_FALSE(panel.IsFocused());
    EXPECT_EQ(registry.GetFocused(), nullptr);
}

TEST(PanelTests, ADefaultPanelHasNoContent)
{
    // The base class builds nothing; a host skipping a null tree is what keeps a panel that has not been
    // implemented from appearing as an empty box over the others.
    Panel panel{PanelSpec{}};
    EXPECT_EQ(panel.BuildContent(100.0f, 100.0f), nullptr);
}
} // namespace NLS::UI
