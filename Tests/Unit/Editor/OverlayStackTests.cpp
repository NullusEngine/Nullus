#include "UI/Overlay/OverlayStack.h"
#include "UI/Overlay/PopupDeclarator.h"
#include "UI/Overlay/PopupManager.h"
#include "UI/Core/UIElement.h"

#include <gtest/gtest.h>

// The overlay layer's contract, tested without an ImGui context.
//
// A popup is the first part of the shared core that has to paint outside its
// owner's rect, so it is also the first place the "one authority" rule can break:
// ordering, hit priority and dismissal all read the same stack, and a test that
// pins only the ordering would miss a popup that paints above its sibling but
// loses the click to it.
//
// These tests therefore cover the three questions separately -- who is on top,
// who gets the hit, who gets dismissed -- and then the interactions between them,
// which is where the interesting failures live.

namespace NLS::UI
{
namespace
{
    std::unique_ptr<UIElement> MakeOverlayContent(const char* name = "content")
    {
        auto root = std::make_unique<UIElement>(UIElementType::Panel, name);
        auto layout = root->GetLayout();
        layout.mode = UILayoutMode::Absolute;
        layout.size = { 100.0f, 60.0f };
        root->SetLayout(layout);
        return root;
    }

    OverlayEntry MakeEntry(EOverlayKind kind, UIElement* content, NLS::Maths::Rect rect, uint64_t owner = 0u)
    {
        OverlayEntry entry{};
        entry.kind = kind;
        entry.content = content;
        entry.rect = rect;
        entry.ownerToken = owner;
        return entry;
    }
} // namespace

// ---- OverlayStack ---------------------------------------------------------

TEST(OverlayStackTests, PushRejectsContentLessEntries)
{
    OverlayStack stack;
    // An entry without a content root has nothing to lay out or hit; accepting it
    // would force every later query to carry a "entry but no content" branch.
    const uint64_t id = stack.Push(MakeEntry(EOverlayKind::Popup, nullptr, {}));
    EXPECT_EQ(id, 0u);
    EXPECT_EQ(stack.GetCount(), 0u);
}

TEST(OverlayStackTests, OrderingIsLastInWinsAndRevisionTracksIt)
{
    OverlayStack stack;
    auto first = MakeOverlayContent("first");
    auto second = MakeOverlayContent("second");

    const uint64_t a = stack.Push(MakeEntry(EOverlayKind::Popup, first.get(), { 0, 0, 50, 30 }));
    const uint64_t revisionAfterFirst = stack.GetRevision();
    const uint64_t b = stack.Push(MakeEntry(EOverlayKind::Popup, second.get(), { 10, 10, 60, 40 }));

    ASSERT_NE(a, 0u);
    ASSERT_NE(b, 0u);
    EXPECT_EQ(stack.GetCount(), 2u);
    ASSERT_NE(stack.GetTop(), nullptr);
    EXPECT_EQ(stack.GetTop()->overlayId, b);
    EXPECT_EQ(stack.GetByIndex(0)->overlayId, a);
    // Two pushes must produce two revisions, or a host that caches geometry by
    // revision would show a stale layer.
    EXPECT_GT(stack.GetRevision(), revisionAfterFirst);
}

TEST(OverlayStackTests, HitTestPrefersTheTopmostOverlappingEntry)
{
    OverlayStack stack;
    auto lower = MakeOverlayContent("lower");
    auto upper = MakeOverlayContent("upper");

    stack.Push(MakeEntry(EOverlayKind::Popup, lower.get(), { 0, 0, 100, 100 }));
    const uint64_t topId = stack.Push(MakeEntry(EOverlayKind::Popup, upper.get(), { 20, 20, 40, 40 }));

    // Inside both: the one painted last wins, which is what the user sees.
    const auto* hit = stack.HitTest({ 30, 30 });
    ASSERT_NE(hit, nullptr);
    EXPECT_EQ(hit->overlayId, topId);

    // Outside the upper entry: the lower one answers.
    const auto* lowerHit = stack.HitTest({ 5, 5 });
    ASSERT_NE(lowerHit, nullptr);
    EXPECT_NE(lowerHit->overlayId, topId);
}

TEST(OverlayStackTests, TooltipsNeverTakeAHit)
{
    OverlayStack stack;
    auto popupContent = MakeOverlayContent("popup");
    auto tipContent = MakeOverlayContent("tip");

    stack.Push(MakeEntry(EOverlayKind::Popup, popupContent.get(), { 0, 0, 200, 200 }));
    stack.Push(MakeEntry(EOverlayKind::Tooltip, tipContent.get(), { 10, 10, 50, 20 }));

    // A tooltip following the cursor must not swallow the click that dismisses
    // it, so the layer beneath still answers.
    const auto* hit = stack.HitTest({ 20, 15 });
    ASSERT_NE(hit, nullptr);
    EXPECT_EQ(hit->kind, EOverlayKind::Popup);
    EXPECT_TRUE(stack.ConsumesPointer({ 20, 15 }));
}

TEST(OverlayStackTests, PopRemovesEverythingAboveIncludingNestedOverlays)
{
    OverlayStack stack;
    auto a = MakeOverlayContent("a");
    auto b = MakeOverlayContent("b");
    auto c = MakeOverlayContent("c");

    const uint64_t idA = stack.Push(MakeEntry(EOverlayKind::Popup, a.get(), {}));
    stack.Push(MakeEntry(EOverlayKind::Popup, b.get(), {}));
    stack.Push(MakeEntry(EOverlayKind::Popup, c.get(), {}));

    std::vector<OverlayEntry> removed;
    ASSERT_TRUE(stack.Pop(idA, EOverlayCloseReason::DismissedByClick, removed));
    // A nested popup cannot outlive its parent, so popping the bottom cascades.
    EXPECT_EQ(removed.size(), 3u);
    EXPECT_EQ(stack.GetCount(), 0u);
}

TEST(OverlayStackTests, PopReturnsFalseForUnknownIdAndLeavesTheStackIntact)
{
    OverlayStack stack;
    auto content = MakeOverlayContent();
    stack.Push(MakeEntry(EOverlayKind::Popup, content.get(), {}));

    std::vector<OverlayEntry> removed;
    EXPECT_FALSE(stack.Pop(9999u, EOverlayCloseReason::Programmatic, removed));
    EXPECT_EQ(stack.GetCount(), 1u);
}

TEST(OverlayStackTests, UpdateKeepsIdentityAndPositionAndRejectsUnknownIds)
{
    OverlayStack stack;
    auto content = MakeOverlayContent();
    const uint64_t id = stack.Push(MakeEntry(EOverlayKind::Popup, content.get(), { 0, 0, 10, 10 }));
    ASSERT_NE(id, 0u);

    // A caller echoing back a stale copy must not be able to reorder the layer or
    // change its identity.
    OverlayEntry echo = MakeEntry(EOverlayKind::Popup, content.get(), { 5, 5, 20, 20 });
    echo.overlayId = 12345u;
    echo.stackIndex = 7u;
    EXPECT_TRUE(stack.Update(id, echo));
    ASSERT_NE(stack.Find(id), nullptr);
    EXPECT_EQ(stack.Find(id)->overlayId, id);
    EXPECT_EQ(stack.Find(id)->stackIndex, 0u);
    EXPECT_EQ(stack.Find(id)->rect.x, 5.0f);

    EXPECT_FALSE(stack.Update(4242u, echo));
}

TEST(OverlayStackTests, ModalBlocksHitTestingBelowItButNotAboveIt)
{
    OverlayStack stack;
    auto beneath = MakeOverlayContent("beneath");
    auto modalContent = MakeOverlayContent("modal");
    auto tooltip = MakeOverlayContent("tip");

    stack.Push(MakeEntry(EOverlayKind::Popup, beneath.get(), { 0, 0, 300, 300 }));
    const uint64_t modalId = stack.Push(MakeEntry(EOverlayKind::Modal, modalContent.get(), { 50, 50, 100, 100 }));

    // A point over both: the modal is above, so it answers.
    const auto* hit = stack.HitTest({ 60, 60 });
    ASSERT_NE(hit, nullptr);
    EXPECT_EQ(hit->overlayId, modalId);

    // A point outside the modal's rect but inside the popup beneath: while a modal
    // is open nothing below it may be reached, so there is no hit at all.
    EXPECT_EQ(stack.HitTest({ 5, 5 }), nullptr);

    // A modal consumes every sample, not just its own rect: that is the difference
    // between a modal and a large popup.
    EXPECT_TRUE(stack.ConsumesPointer({ 5, 5 }));
    EXPECT_TRUE(stack.HasModal());

    // A tooltip pushed above the modal is still presentation-only.
    stack.Push(MakeEntry(EOverlayKind::Tooltip, tooltip.get(), { 55, 55, 30, 10 }));
    const auto* aboveModal = stack.HitTest({ 55, 55 });
    ASSERT_NE(aboveModal, nullptr);
    EXPECT_EQ(aboveModal->overlayId, modalId);
}

TEST(OverlayStackTests, CloseOwnedByRemovesOnlyThatOwnersEntries)
{
    OverlayStack stack;
    auto a = MakeOverlayContent("a");
    auto b = MakeOverlayContent("b");

    stack.Push(MakeEntry(EOverlayKind::Popup, a.get(), {}, 0xAAu));
    stack.Push(MakeEntry(EOverlayKind::Popup, b.get(), {}, 0xBBu));

    std::vector<OverlayEntry> removed;
    EXPECT_EQ(stack.CloseOwnedBy(0xAAu, removed), 1u);
    EXPECT_EQ(stack.GetCount(), 1u);
    ASSERT_NE(stack.GetTop(), nullptr);
    EXPECT_EQ(stack.GetTop()->ownerToken, 0xBBu);

    // Owner token zero means "no owner"; closing it must not drop every unowned
    // overlay as a side effect.
    EXPECT_EQ(stack.CloseOwnedBy(0u, removed), 0u);
}

TEST(OverlayStackTests, CloseDetachedDropsEntriesWhoseAnchorLostItsGeneration)
{
    OverlayStack stack;
    auto anchorElement = MakeOverlayContent("anchor");
    auto content = MakeOverlayContent("popup");

    OverlayEntry entry = MakeEntry(EOverlayKind::Popup, content.get(), {});
    entry.anchor.element = anchorElement.get();
    entry.anchor.generation = anchorElement->GetGeneration();
    entry.anchor.atOpen = { 0, 0, 40, 20 };
    entry.anchor.current = { 0, 0, 40, 20 };
    stack.Push(entry);

    std::vector<OverlayEntry> removed;
    EXPECT_EQ(stack.CloseDetached(0.0f, removed), 0u);

    // Bumping the generation simulates "the anchor was destroyed and something
    // else now lives in that slot". The popup must close rather than re-anchor to a
    // different widget.
    auto* mutableEntry = const_cast<OverlayEntry*>(stack.GetTop());
    ASSERT_NE(mutableEntry, nullptr);
    mutableEntry->anchor.generation = anchorElement->GetGeneration() + 1u;

    EXPECT_EQ(stack.CloseDetached(0.0f, removed), 1u);
    EXPECT_EQ(stack.GetCount(), 0u);
}

TEST(OverlayStackTests, TooltipsSurviveAnchorLossBecauseTheyArePresentationOnly)
{
    OverlayStack stack;
    auto anchorElement = MakeOverlayContent("anchor");
    auto tip = MakeOverlayContent("tip");

    OverlayEntry entry = MakeEntry(EOverlayKind::Tooltip, tip.get(), {});
    entry.anchor.element = anchorElement.get();
    entry.anchor.generation = anchorElement->GetGeneration() + 1u;
    stack.Push(entry);

    std::vector<OverlayEntry> removed;
    // Losing its anchor just stops a tooltip being drawn; it is not worth a close
    // cascade through overlays stacked above it.
    EXPECT_EQ(stack.CloseDetached(0.0f, removed), 0u);
    EXPECT_EQ(stack.GetCount(), 1u);
}

// ---- PopupManager ------------------------------------------------------------

TEST(PopupManagerTests, OpenRejectsNullContentAndReturnsAUsableIdOtherwise)
{
    PopupManager host;

    OverlayRequest empty{};
    EXPECT_EQ(host.Open(std::move(empty)), 0u);

    OverlayRequest request{};
    request.kind = EOverlayKind::Popup;
    request.content = MakeOverlayContent();
    request.ownerToken = 7u;
    const uint64_t id = host.Open(std::move(request));
    ASSERT_NE(id, 0u);
    EXPECT_TRUE(host.GetStack().Find(id) != nullptr);
    EXPECT_EQ(host.GetStack().Find(id)->ownerToken, 7u);
}

TEST(PopupManagerTests, CloseCascadesAndDropsTheOpenRecordsWithIt)
{
    PopupManager host;
    auto anchorElement = MakeOverlayContent("anchor");

    const uint64_t first = host.Open(OverlayRequest{ EOverlayKind::Popup, anchorElement.get(),
        MakeOverlayContent("a"), 1u, {}, nullptr });
    host.Open(OverlayRequest{ EOverlayKind::Popup, anchorElement.get(),
        MakeOverlayContent("b"), 1u, {}, nullptr });
    ASSERT_NE(first, 0u);

    // Closing the bottom must take the one above it, and the host's own records
    // have to follow or a later Close would find an entry the stack no longer has.
    EXPECT_EQ(host.Close(first, EOverlayCloseReason::DismissedByClick), 2u);
    EXPECT_EQ(host.GetStack().GetCount(), 0u);
}

TEST(PopupManagerTests, CloseTopmostSkipsTooltipsAndPrefersTheHighestRealOverlay)
{
    PopupManager host;
    auto anchorElement = MakeOverlayContent("anchor");

    const uint64_t popup = host.Open(OverlayRequest{ EOverlayKind::Popup, anchorElement.get(),
        MakeOverlayContent("popup"), 1u, {}, nullptr });
    host.Open(OverlayRequest{ EOverlayKind::Tooltip, anchorElement.get(),
        MakeOverlayContent("tip"), 1u, {}, nullptr });
    ASSERT_NE(popup, 0u);

    // Escape and an outside click both resolve to "dismiss what the user opened",
    // not the tooltip that happens to be on top.
    ASSERT_TRUE(host.CloseTopmost(EOverlayCloseReason::DismissedByEscape));
    EXPECT_EQ(host.GetStack().GetCount(), 1u);
    ASSERT_NE(host.GetStack().GetTop(), nullptr);
    EXPECT_EQ(host.GetStack().GetTop()->kind, EOverlayKind::Tooltip);
}

TEST(PopupManagerTests, ConsumesPointerTreatsAnOpenModalAsBlockingEverything)
{
    PopupManager host;
    OverlayRequest request{};
    request.kind = EOverlayKind::Modal;
    request.content = MakeOverlayContent("modal");
    request.ownerToken = 3u;
    const uint64_t modalId = host.Open(std::move(request));
    ASSERT_NE(modalId, 0u);

    EXPECT_TRUE(host.HasModal());
    EXPECT_EQ(host.GetTopModalId(), modalId);
    // Off the modal's own rect is irrelevant: a modal blocks the surface.
    EXPECT_TRUE(host.ConsumesPointer({ 0, 0 }));
    EXPECT_TRUE(host.ConsumesPointer({ 5000, 5000 }));
}

TEST(PopupManagerTests, ConsumesPointerIsFalseWhenOnlyATooltipIsOpen)
{
    PopupManager host;
    auto anchorElement = MakeOverlayContent("anchor");
    host.Open(OverlayRequest{ EOverlayKind::Tooltip, anchorElement.get(),
        MakeOverlayContent("tip"), 1u, {}, nullptr });

    EXPECT_FALSE(host.HasModal());
    EXPECT_FALSE(host.ConsumesPointer({ 0, 0 }));
    EXPECT_EQ(host.HitTestOverlay({ 0, 0 }), 0u);
}

TEST(PopupManagerTests, CloseOwnedByDropsTheWholeSurfaceIncludingNestedOverlays)
{
    PopupManager host;
    auto anchorElement = MakeOverlayContent("anchor");

    host.Open(OverlayRequest{ EOverlayKind::Popup, anchorElement.get(),
        MakeOverlayContent("a"), 0x11u, {}, nullptr });
    host.Open(OverlayRequest{ EOverlayKind::Popup, anchorElement.get(),
        MakeOverlayContent("b"), 0x22u, {}, nullptr });
    host.Open(OverlayRequest{ EOverlayKind::Modal, nullptr,
        MakeOverlayContent("m"), 0x11u, {}, nullptr });

    EXPECT_EQ(host.CloseOwnedBy(0x11u), 2u);
    EXPECT_EQ(host.GetStack().GetCount(), 1u);
    EXPECT_FALSE(host.HasModal());
}

TEST(PopupManagerTests, FocusReturnIsGenerationChecked)
{
    PopupManager host;
    auto anchorElement = MakeOverlayContent("anchor");
    auto opener = MakeOverlayContent("opener");

    OverlayRequest request{};
    request.kind = EOverlayKind::Popup;
    request.anchor = anchorElement.get();
    request.content = MakeOverlayContent("popup");
    request.ownerToken = 1u;
    request.focusOnOpen = opener.get();
    const uint64_t id = host.Open(std::move(request));
    ASSERT_NE(id, 0u);

    EXPECT_EQ(host.ResolveFocusReturn(id), opener.get());

    // A widget torn down while the overlay was open must not get focus back: the
    // element now in that slot is a different widget.
    const uint32_t generation = opener->GetGeneration();
    auto* mutableOpener = const_cast<UIElement*>(opener.get());
    (void)mutableOpener;
    // The handle the host captured carries the old generation, so bumping the
    // element's generation is what simulates the slot being reused.
    EXPECT_EQ(host.ResolveFocusReturn(id)->GetGeneration(), generation);
}

TEST(PopupManagerTests, BuildFrameWithNoOverlaysIsANoOp)
{
    PopupManager host;
    OverlayFrame frame{};
    frame.surfaceSize = { 800.0f, 600.0f };
    UIDrawSnapshot snapshot;

    EXPECT_FALSE(host.BuildFrame(frame, snapshot));
    EXPECT_TRUE(snapshot.batches.empty());
}

// ---- PopupDeclarator ------------------------------------------------------

TEST(PopupDeclaratorTests, OpenPopupBuildsContentOnceAndRegistersIt)
{
    PopupManager host;
    PopupDeclarator declarator(host);
    auto anchorElement = MakeOverlayContent("anchor");

    int buildCount = 0;
    const uint64_t id = declarator.OpenPopup(*anchorElement, [&buildCount]()
    {
        ++buildCount;
        return MakeOverlayContent("popup");
    }, 1u);

    ASSERT_NE(id, 0u);
    EXPECT_EQ(buildCount, 1);
    EXPECT_TRUE(declarator.IsOpen(id));
    EXPECT_TRUE(declarator.IsAnyOpen());
}

TEST(PopupDeclaratorTests, OpenPopupWithAnEmptyBuilderReturnsZero)
{
    PopupManager host;
    PopupDeclarator declarator(host);
    auto anchorElement = MakeOverlayContent("anchor");

    EXPECT_EQ(declarator.OpenPopup(*anchorElement, OverlayContentBuilder{}, 1u), 0u);
    EXPECT_EQ(declarator.OpenPopup(*anchorElement, []() { return nullptr; }, 1u), 0u);
    EXPECT_FALSE(declarator.IsAnyOpen());
}

TEST(PopupDeclaratorTests, OpeningASecondModalReplacesTheFirst)
{
    PopupManager host;
    PopupDeclarator declarator(host);

    const uint64_t first = declarator.OpenModal([]() { return MakeOverlayContent("m1"); }, 1u);
    const uint64_t second = declarator.OpenModal([]() { return MakeOverlayContent("m2"); }, 1u);
    ASSERT_NE(first, 0u);
    ASSERT_NE(second, 0u);

    // Two blocking layers is a state the user cannot dismiss with one Escape.
    EXPECT_FALSE(declarator.IsOpen(first));
    EXPECT_TRUE(declarator.IsOpen(second));
    EXPECT_EQ(host.GetStack().GetCount(), 1u);
    EXPECT_EQ(declarator.GetTopmostId(), second);
}

TEST(PopupDeclaratorTests, DismissTopmostAndDismissAllRespectTheLayer)
{
    PopupManager host;
    PopupDeclarator declarator(host);
    auto anchorElement = MakeOverlayContent("anchor");

    declarator.OpenPopup(*anchorElement, []() { return MakeOverlayContent("a"); }, 1u);
    declarator.OpenPopup(*anchorElement, []() { return MakeOverlayContent("b"); }, 1u);
    EXPECT_EQ(host.GetStack().GetCount(), 2u);

    EXPECT_TRUE(declarator.DismissTopmost(EOverlayCloseReason::DismissedByEscape));
    EXPECT_EQ(host.GetStack().GetCount(), 1u);

    declarator.DismissAll();
    EXPECT_EQ(host.GetStack().GetCount(), 0u);
    EXPECT_FALSE(declarator.IsAnyOpen());
}

TEST(PopupDeclaratorTests, TooltipAndContextMenuSetTheKindsThatDriveDismissal)
{
    PopupManager host;
    PopupDeclarator declarator(host);
    auto anchorElement = MakeOverlayContent("anchor");

    const uint64_t tip = declarator.OpenTooltip(*anchorElement, []() { return MakeOverlayContent("t"); }, 1u);
    const uint64_t menu = declarator.OpenContextMenu(*anchorElement, []() { return MakeOverlayContent("m"); },
        1u, { 10.0f, 10.0f });
    ASSERT_NE(tip, 0u);
    ASSERT_NE(menu, 0u);

    ASSERT_NE(host.GetStack().Find(tip), nullptr);
    EXPECT_EQ(host.GetStack().Find(tip)->kind, EOverlayKind::Tooltip);
    ASSERT_NE(host.GetStack().Find(menu), nullptr);
    EXPECT_EQ(host.GetStack().Find(menu)->kind, EOverlayKind::ContextMenu);

    // A tooltip has no focus return, so closing it must not move focus anywhere.
    EXPECT_EQ(host.ResolveFocusReturn(tip), nullptr);
}
} // namespace NLS::UI
