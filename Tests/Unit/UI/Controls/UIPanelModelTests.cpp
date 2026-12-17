#include "UI/Panels/Panel.h"

#include <gtest/gtest.h>

namespace NLS::UI
{
TEST(PanelTests, EmptyContentRemovesPreviousInputAndRetriesNextFrame)
{
    class IntermittentPanel final : public Panel
    {
    public:
        std::unique_ptr<UIElement> BuildContent(float, float) override
        {
            if (empty)
                return {};
            return std::make_unique<UIElement>(UIElementType::Panel, "body");
        }

        bool empty = false;
    };

    IntermittentPanel panel;
    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.RepaintAt(80, 40, 1, snapshot));
    panel.empty = true;
    panel.MarkContentDirty();
    EXPECT_FALSE(panel.RepaintAt(80, 40, 2, snapshot));
    EXPECT_EQ(panel.GetVisualPanel(), nullptr);
    panel.empty = false;
    ASSERT_TRUE(panel.RepaintAt(80, 40, 3, snapshot));
    EXPECT_EQ(panel.GetVisualPanel()->GetRoot()->GetName(), "body");
}

TEST(PanelTests, APanelFromASpecCarriesTheSpec)
{
    // The spec is where a panel's presentation comes from now: the dock it belongs to, whether it starts open,
    // and the floor its size may be dragged to. It used to be a settings struct the window system owned.
    PanelSpec spec;
    spec.name = "Console";
    spec.identity = "console";
    spec.dock = EPanelDock::Bottom;
    spec.opened = false;

    Panel panel(std::move(spec));
    EXPECT_EQ(panel.GetName(), std::string("Console"));
    EXPECT_EQ(panel.GetIdentity(), std::string("console"));
    EXPECT_EQ(panel.GetDock(), EPanelDock::Bottom);
    EXPECT_FALSE(panel.IsOpened());
}

TEST(PanelTests, OpeningAndClosingAreWhatTheHostAndTheUserDo)
{
    PanelSpec spec;
    spec.opened = false;
    Panel panel(std::move(spec));

    panel.Open();
    EXPECT_TRUE(panel.IsOpened());

    panel.Close();
    EXPECT_FALSE(panel.IsOpened());
}

TEST(PanelTests, HidingWithoutClosingDoesNotRunTheCloseHandlers)
{
    // A host hiding a panel while it computes something must not run the close handlers: from the user's side
    // nothing happened, and a panel that treated a hide as a close would drop state it was asked to keep.
    PanelSpec spec;
    spec.opened = true;
    Panel panel(std::move(spec));

    int closeCalls = 0;
    panel.OnClosed() = [&closeCalls]() { ++closeCalls; };

    // The host hiding the panel: no handler, because from the user's side nothing happened.
    panel.SetOpened(false);
    EXPECT_FALSE(panel.IsOpened());
    EXPECT_EQ(closeCalls, 0);

    // And a second close is a no-op rather than a second handler call: the panel was already closed, and a
    // handler that fired twice would do whatever it does to a state it already handled once.
    panel.Close();
    EXPECT_EQ(closeCalls, 0);
}

TEST(PanelTests, TheUsersCloseDoesRunTheCloseHandler)
{
    // The other half of the same distinction: a close that comes from the user runs the handler, because from the
    // user's side the panel is gone.
    PanelSpec spec;
    spec.opened = true;
    Panel panel(std::move(spec));

    int closeCalls = 0;
    panel.OnClosed() = [&closeCalls]() { ++closeCalls; };

    panel.Close();
    EXPECT_FALSE(panel.IsOpened());
    EXPECT_EQ(closeCalls, 1);
}

TEST(PanelTests, FocusIsToldRatherThanDecided)
{
    // The host knows which panel the pointer and keyboard are on, and tells the others they are not focused. A
    // panel that decided this itself would need to see the whole layout.
    PanelSpec spec;
    Panel panel(std::move(spec));

    EXPECT_FALSE(panel.IsFocused());
    panel.SetFocused(true);
    EXPECT_TRUE(panel.IsFocused());
    panel.SetFocused(false);
    EXPECT_FALSE(panel.IsFocused());
}

TEST(PanelTests, TheHostGivesThePanelItsRectangle)
{
    // A panel has no rectangle until the host arranges it -- the arrangement is DockLayout's job, and a panel that
    // computed its own rect would be a second place the split is spelled.
    PanelSpec spec;
    Panel panel(std::move(spec));

    EXPECT_FLOAT_EQ(panel.GetRect().width, 0.0f);

    panel.SetRect({ 10.0f, 20.0f, 300.0f, 400.0f });
    EXPECT_FLOAT_EQ(panel.GetRect().x, 10.0f);
    EXPECT_FLOAT_EQ(panel.GetRect().width, 300.0f);
}

TEST(PanelTests, ARenameKeepsTheIdentity)
{
    // A rename must not lose the user's layout or a reference another panel holds: those are keyed by identity.
    PanelSpec spec;
    spec.name = "Old";
    spec.identity = "stable";
    Panel panel(std::move(spec));

    panel.SetName("New");
    EXPECT_EQ(panel.GetName(), std::string("New"));
    EXPECT_EQ(panel.GetIdentity(), std::string("stable"));
}
} // namespace NLS::UI
