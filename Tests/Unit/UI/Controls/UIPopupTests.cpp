#include "UI/Controls/Popup.h"

#include "UI/Core/UIElement.h"

#include <gtest/gtest.h>

// A popup joins a PopupManager's overlay stack to a lifecycle a host would otherwise keep itself. Most of these
// tests are about the join: that a popup's own idea of whether it is open does not drift from the manager's.

namespace NLS::UI
{
namespace
{
    // A popup must have content: the manager refuses an overlay with nothing to show, which is correct -- an overlay
    // that occupied a stack slot and was dismissed without the user ever seeing anything would be a leak the user
    // cannot see.
    std::unique_ptr<UIElement> PopupContent()
    {
        return std::make_unique<UIElement>(UIElementType::Panel, "popup-content");
    }
}
TEST(PopupTests, OpeningAnAlreadyOpenPopupProducesNoSecondOverlay)
{
    // A caller saying "show this" while it is already showing must not stack two overlays. That is the whole reason
    // the popup keeps its own open flag.
    Popup popup;
    popup.Synchronize(PopupOptions{});

    PopupManager manager;
    ASSERT_TRUE(popup.Open(PopupContent(), manager).changed);
    EXPECT_TRUE(popup.IsOpen());

    EXPECT_FALSE(popup.Open(PopupContent(), manager).changed);
    EXPECT_TRUE(popup.IsOpen());
}

TEST(PopupTests, ClosingAnAlreadyClosedPopupReportsNothing)
{
    Popup popup;
    popup.Synchronize(PopupOptions{});
    PopupManager manager;

    EXPECT_FALSE(popup.Close(manager).changed);
    EXPECT_FALSE(popup.IsOpen());
}

TEST(PopupTests, AnOutsideClickClosesAPopupThatAllowsIt)
{
    Popup popup;
    PopupOptions options;
    options.closeOnOutsideClick = true;
    popup.Synchronize(options);

    PopupManager manager;
    ASSERT_TRUE(popup.Open(PopupContent(), manager).changed);

    const auto result = popup.OnOutsideClick(manager);
    EXPECT_TRUE(result.changed);
    EXPECT_FALSE(popup.IsOpen());
}

TEST(PopupTests, AnOutsideClickLeavesAStickyPopupUp)
{
    // The host said this popup stays. A caller that routes every click must not be able to dismiss it, or the host's
    // decision is not one.
    Popup popup;
    PopupOptions options;
    options.closeOnOutsideClick = false;
    popup.Synchronize(options);

    PopupManager manager;
    ASSERT_TRUE(popup.Open(PopupContent(), manager).changed);

    EXPECT_FALSE(popup.OnOutsideClick(manager).changed);
    EXPECT_TRUE(popup.IsOpen());
}

TEST(PopupTests, EscapeClosesAPopupThatAllowsIt)
{
    Popup popup;
    PopupOptions options;
    options.closeOnEscape = true;
    popup.Synchronize(options);

    PopupManager manager;
    ASSERT_TRUE(popup.Open(PopupContent(), manager).changed);

    EXPECT_TRUE(popup.OnEscape(manager).changed);
    EXPECT_FALSE(popup.IsOpen());
}

TEST(PopupTests, AModalCanIgnoreEscape)
{
    // The mirror of the sticky case: a modal that must be answered does not close on Escape.
    Popup popup;
    PopupOptions options;
    options.closeOnEscape = false;
    popup.Synchronize(options);

    PopupManager manager;
    ASSERT_TRUE(popup.Open(PopupContent(), manager).changed);

    EXPECT_FALSE(popup.OnEscape(manager).changed);
    EXPECT_TRUE(popup.IsOpen());
}

TEST(PopupTests, SynchronisingDoesNotCloseAnOpenPopup)
{
    // The anchor can move under a popup -- a row that scrolled, a field that moved -- and taking that as a close
    // would dismiss the popup whenever the underlying panel rebuilt, which for most panels is every frame.
    Popup popup;
    popup.Synchronize(PopupOptions{});

    PopupManager manager;
    ASSERT_TRUE(popup.Open(PopupContent(), manager).changed);

    popup.Synchronize(PopupOptions{});
    EXPECT_TRUE(popup.IsOpen());
}

TEST(PopupTests, AnOverlayClosedElsewhereStopsThePopupClaimingToBeOpen)
{
    // The manager can close the overlay for reasons the popup did not choose -- an anchor that was destroyed, an
    // owner token that went away. If the popup kept its flag, the next Open would be refused as already-open and the
    // overlay could never come back.
    Popup popup;
    popup.Synchronize(PopupOptions{});
    PopupManager manager;

    ASSERT_TRUE(popup.Open(PopupContent(), manager).changed);
    popup.OnOverlayClosed();
    EXPECT_FALSE(popup.IsOpen());

    // And it can be opened again.
    EXPECT_TRUE(popup.Open(PopupContent(), manager).changed);
}

TEST(PopupTests, ClosingForgetsTheOverlayId)
{
    // The id names an overlay the manager has freed. Keeping it would make a later ReplaceContent address whatever
    // took its slot.
    Popup popup;
    popup.Synchronize(PopupOptions{});
    PopupManager manager;

    ASSERT_TRUE(popup.Open(PopupContent(), manager).changed);
    ASSERT_NE(popup.GetOverlayId(), 0u);

    popup.Close(manager);
    EXPECT_EQ(popup.GetOverlayId(), 0u);
}
} // namespace NLS::UI
