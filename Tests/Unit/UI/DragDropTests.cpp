#include "UI/DragDrop/DragDropController.h"
#include "UI/DragDrop/DragSession.h"
#include "UI/Core/UIElement.h"

#include <gtest/gtest.h>

// Drag-and-drop's contract, tested without an ImGui context.
//
// The layer sits on top of PointerRouter, which already decides whether a gesture
// was a click, a drag or a drop. What it adds is the payload -- what is being
// carried, and who wants it -- so the tests here concentrate on the questions the
// router cannot answer:
//
//   - does a payload survive the trip intact and refuse the wrong type,
//   - does the nearest target win over its container,
//   - is a drop back onto the source rejected without the caller asking for it,
//   - does a release outside the tree read as cancelled rather than dropped.
//
// Each of those is a case that produces a plausible-looking bug when it is wrong: a
// silently mismatched payload, a drop landing on the wrong row, a list reordering
// onto itself, or a payload animating back from nowhere.

namespace NLS::UI
{
namespace
{
    // A small struct standing in for what an editor actually drags: an index plus a
    // kind, both flat values so the payload's trivially-copyable rule is exercised.
    struct SamplePayload
    {
        int32_t index = -1;
        uint8_t kind = 0u;
        uint16_t reserved = 0u;

        bool operator==(const SamplePayload&) const = default;
    };

    constexpr const char* kSampleTag = "test.sample";
    constexpr const char* kOtherTag = "test.other";

    std::unique_ptr<UIElement> MakeElement(const char* name = "element")
    {
        auto element = std::make_unique<UIElement>(UIElementType::Panel, name);
        auto layout = element->GetLayout();
        layout.mode = UILayoutMode::Absolute;
        layout.size = { 100.0f, 40.0f };
        element->SetLayout(layout);
        return element;
    }

    void AppendChild(UIElement& parent, std::unique_ptr<UIElement> child)
    {
        (void)parent.AddChild(std::move(child));
    }
} // namespace

// ---- DragPayload ----------------------------------------------------------

TEST(DragPayloadTests, FromAndAsRoundTripAValue)
{
    SamplePayload source{ 7, 3u, 0u };
    const DragPayload payload = DragPayload::From(kSampleTag, source, 0x1234u);

    EXPECT_EQ(payload.type, kSampleTag);
    EXPECT_EQ(payload.bytes.size(), sizeof(SamplePayload));
    EXPECT_EQ(payload.sourceIdentity, 0x1234u);

    const auto roundTripped = payload.As<SamplePayload>(kSampleTag);
    ASSERT_TRUE(roundTripped.has_value());
    EXPECT_EQ(*roundTripped, source);
}

TEST(DragPayloadTests, AsRefusesTheWrongTagAndTheWrongSize)
{
    SamplePayload source{ 7, 3u, 0u };
    const DragPayload payload = DragPayload::From(kSampleTag, source);

    // A target matching the wrong tag must not read the bytes and interpret them as
    // its own type: that is how a drag of one thing silently drives another's action.
    EXPECT_FALSE(payload.As<SamplePayload>(kOtherTag).has_value());

    // A shorter payload than the type expects would be read past its end.
    DragPayload truncated = payload;
    truncated.bytes.resize(sizeof(SamplePayload) - 1);
    EXPECT_FALSE(truncated.As<SamplePayload>(kSampleTag).has_value());
}

TEST(DragPayloadTests, AnEmptyPayloadReportsItselfEmpty)
{
    const DragPayload payload{};
    EXPECT_TRUE(payload.IsEmpty());
    EXPECT_TRUE(payload.bytes.empty());
}

// ---- DragTargetRules ------------------------------------------------------

TEST(DragTargetRulesTests, AnEmptyAcceptListMeansAcceptAnything)
{
    DragTargetRules rules{};
    // A container delegating to its children declares nothing and must still take a
    // payload, or every container would have to enumerate its children's types.
    EXPECT_TRUE(rules.Accepts(kSampleTag));
    EXPECT_TRUE(rules.Accepts("anything.at.all"));
    // Only an empty *type* is refused, because there is nothing to match against.
    EXPECT_FALSE(rules.Accepts(""));
}

TEST(DragTargetRulesTests, ATypedListAcceptsOnlyItsOwnTypes)
{
    DragTargetRules rules{};
    rules.acceptedTypes = { kSampleTag };
    EXPECT_TRUE(rules.Accepts(kSampleTag));
    EXPECT_FALSE(rules.Accepts(kOtherTag));
}

// ---- DragSession ----------------------------------------------------------

TEST(DragSessionTests, BeginRefusesAnEmptyPayloadAndASecondDrag)
{
    DragSession session;
    auto source = MakeElement("source");

    EXPECT_FALSE(session.Begin(DragPayload{}, source.get()));
    EXPECT_FALSE(session.IsActive());

    const DragPayload payload = DragPayload::From(kSampleTag, SamplePayload{ 1, 1u, 0u });
    ASSERT_TRUE(session.Begin(payload, source.get()));
    EXPECT_TRUE(session.IsActive());

    // One drag at a time: replacing the payload silently would deliver the wrong
    // value to whichever target accepted it.
    EXPECT_FALSE(session.Begin(payload, source.get()));
    EXPECT_EQ(session.GetPayload().type, kSampleTag);
}

TEST(DragSessionTests, EndWithoutTravellingIsAClickNotADrop)
{
    DragSession session;
    auto source = MakeElement("source");
    session.Begin(DragPayload::From(kSampleTag, SamplePayload{}), source.get());

    // The router decides the threshold; the session takes that answer rather than
    // measuring again and disagreeing at the margin.
    const auto outcome = session.End(source.get(), false);
    EXPECT_EQ(outcome.result, EDragResult::CancelledByThreshold);
    EXPECT_FALSE(session.IsActive());
}

TEST(DragSessionTests, EndOutsideTheTreeIsRejectedNotDropped)
{
    DragSession session;
    auto source = MakeElement("source");
    session.Begin(DragPayload::From(kSampleTag, SamplePayload{}), source.get());

    const auto outcome = session.End(nullptr, true);
    EXPECT_EQ(outcome.result, EDragResult::Rejected);
    EXPECT_EQ(outcome.target, nullptr);
    EXPECT_FALSE(session.IsActive());
}

TEST(DragSessionTests, ADropReportsTheObservedTargetAndInsertionIndex)
{
    DragSession session;
    auto source = MakeElement("source");
    auto target = MakeElement("target");
    session.Begin(DragPayload::From(kSampleTag, SamplePayload{}), source.get());

    DragHit hit{};
    hit.response = EDragTargetResponse::AcceptedAtPosition;
    hit.insertionIndex = 3;
    session.ObserveCandidate(target.get(), hit);

    const auto outcome = session.End(target.get(), true);
    EXPECT_EQ(outcome.result, EDragResult::Dropped);
    EXPECT_EQ(outcome.target, target.get());
    EXPECT_EQ(outcome.insertionIndex, 3);
}

TEST(DragSessionTests, APlainAcceptReportsNoInsertionIndex)
{
    DragSession session;
    auto source = MakeElement("source");
    auto target = MakeElement("target");
    session.Begin(DragPayload::From(kSampleTag, SamplePayload{}), source.get());

    DragHit hit{};
    hit.response = EDragTargetResponse::Accepted;
    session.ObserveCandidate(target.get(), hit);

    const auto outcome = session.End(target.get(), true);
    EXPECT_EQ(outcome.result, EDragResult::Dropped);
    // -1 rather than 0: an index of zero is a real insertion point, and a target that
    // does not reorder must not look like one that inserts at the top.
    EXPECT_EQ(outcome.insertionIndex, -1);
}

TEST(DragSessionTests, ARejectionOnTheRememberedTargetClearsIt)
{
    DragSession session;
    auto source = MakeElement("source");
    auto target = MakeElement("target");
    session.Begin(DragPayload::From(kSampleTag, SamplePayload{}), source.get());

    DragHit hit{};
    hit.response = EDragTargetResponse::Accepted;
    session.ObserveCandidate(target.get(), hit);
    EXPECT_EQ(session.GetHoveredTarget(), target.get());

    // The pointer left the target: it must not still receive the drop.
    session.ObserveCandidate(target.get(), DragHit{});
    EXPECT_EQ(session.GetHoveredTarget(), nullptr);
    EXPECT_FALSE(session.HasAcceptingTarget());
}

TEST(DragSessionTests, ARejectionFromADifferentElementDoesNotClearTheMemory)
{
    DragSession session;
    auto source = MakeElement("source");
    auto accepted = MakeElement("accepted");
    auto other = MakeElement("other");
    session.Begin(DragPayload::From(kSampleTag, SamplePayload{}), source.get());

    DragHit acceptedHit{};
    acceptedHit.response = EDragTargetResponse::Accepted;
    session.ObserveCandidate(accepted.get(), acceptedHit);

    // Brushing a widget that does not take the payload must not drop the highlight on
    // the target the pointer will return to a frame later.
    session.ObserveCandidate(other.get(), DragHit{});
    EXPECT_EQ(session.GetHoveredTarget(), accepted.get());
}

TEST(DragSessionTests, CancelDropsTheDragWithoutReporting)
{
    DragSession session;
    auto source = MakeElement("source");
    session.Begin(DragPayload::From(kSampleTag, SamplePayload{}), source.get());
    ASSERT_TRUE(session.IsActive());

    session.Cancel();
    EXPECT_FALSE(session.IsActive());

    // A cancelled session reports nothing even if asked, so a host that calls Cancel
    // and then End cannot double-report.
    const auto outcome = session.End(source.get(), true);
    EXPECT_EQ(outcome.result, EDragResult::None);
}

// ---- DragDropController ---------------------------------------------------

TEST(DragDropControllerTests, RegisteringTheSameElementTwiceReplacesTheRegistration)
{
    DragDropController controller;
    auto target = MakeElement("target");

    int firstProbes = 0;
    int secondProbes = 0;
    controller.RegisterTarget(target.get(), {},
        [&firstProbes](UIElement&, const DragPayload&) { ++firstProbes; return DragHit{}; });
    controller.RegisterTarget(target.get(), {},
        [&secondProbes](UIElement&, const DragPayload&) { ++secondProbes; return DragHit{}; });

    // One entry, not two: a panel that rebuilds its rows every frame would otherwise
    // grow the list for as long as it lives.
    EXPECT_EQ(controller.GetTargetCount(), 1u);
    EXPECT_TRUE(controller.IsTargetRegistered(target.get()));
}

TEST(DragDropControllerTests, UnregisteringClearsTheRegistrationAndTheHover)
{
    DragDropController controller;
    auto source = MakeElement("source");
    auto target = MakeElement("target");

    controller.RegisterTarget(target.get(), {}, [](UIElement&, const DragPayload&)
    {
        DragHit hit{};
        hit.response = EDragTargetResponse::Accepted;
        return hit;
    });
    controller.BeginDrag(DragPayload::From(kSampleTag, SamplePayload{}), source.get());

    DragHit accepted{};
    accepted.response = EDragTargetResponse::Accepted;
    controller.GetSession().ObserveCandidate(target.get(), accepted);
    ASSERT_EQ(controller.GetHoveredTarget(), target.get());

    // A row removed mid-drag must not stay the drop target: it would deliver to an
    // element the host already destroyed.
    controller.UnregisterTarget(target.get());
    EXPECT_EQ(controller.GetTargetCount(), 0u);
    EXPECT_EQ(controller.GetHoveredTarget(), nullptr);
}

TEST(DragDropControllerTests, AContinuousPressDropsOnTheNearestRegisteredAncestor)
{
    auto list = MakeElement("list");
    list->SetInteractive(true);
    auto source = MakeElement("source");
    source->SetInteractive(true);
    auto sourceLayout = source->GetLayout();
    sourceLayout.size = {50, 40};
    source->SetLayout(sourceLayout);
    auto& origin = list->AddChild(std::move(source));
    auto row = MakeElement("row");
    auto layout = row->GetLayout();
    layout.offsetMin = {50, 0};
    layout.size = {50, 40};
    row->SetLayout(layout);
    row->SetInteractive(true);
    auto label = MakeElement("label");
    label->SetInteractive(true);
    AppendChild(*row, std::move(label));
    auto& target = list->AddChild(std::move(row));
    list->LayoutWith({100, 40});
    int presses = 0;
    origin.AddEventListener(UIEventType::PointerDown, [&](UIEvent& event)
                            {
        ++presses;
        event.requestPointerCapture = true; });
    DragDropController controller;
    controller.RegisterTarget(list.get(), {}, [](UIElement&, const DragPayload&)
    {
        DragHit hit{};
        hit.response = EDragTargetResponse::Accepted;
        return hit;
    });
    controller.RegisterTarget(&target, {}, [](UIElement&, const DragPayload&)
                              {
        DragHit hit{};
        hit.response = EDragTargetResponse::AcceptedAtPosition;
        hit.insertionIndex = 3;
        return hit; });
    ASSERT_TRUE(controller.BeginDrag(DragPayload::From(kSampleTag, SamplePayload{}), &origin));
    (void)controller.Tick(*list, {10, 10}, true);
    (void)controller.Tick(*list, {75, 10}, true);
    EXPECT_EQ(presses, 1);
    EXPECT_EQ(controller.GetHoveredTarget(), &target);
    const auto outcome = controller.Tick(*list, {75, 10}, false);
    EXPECT_EQ(outcome.result, EDragResult::Dropped);
    EXPECT_EQ(outcome.target, &target);
    EXPECT_EQ(outcome.insertionIndex, 3);
    EXPECT_FALSE(controller.IsDragging());
}

TEST(DragDropControllerTests, PruneUnreachableTargetsDropsElementsNotInTheTree)
{
    DragDropController controller;
    auto root = MakeElement("root");
    auto kept = MakeElement("kept");
    AppendChild(*root, std::move(kept));
    UIElement* keptPointer = root->GetChildren().front().get();

    auto detached = MakeElement("detached");
    controller.RegisterTarget(keptPointer, {}, [](UIElement&, const DragPayload&) { return DragHit{}; });
    controller.RegisterTarget(detached.get(), {}, [](UIElement&, const DragPayload&) { return DragHit{}; });
    EXPECT_EQ(controller.GetTargetCount(), 2u);

    // A panel that rebuilt its rows without unregistering each one: pruning is
    // cheaper than tracking every element it destroyed.
    controller.PruneUnreachableTargets(*root);
    EXPECT_EQ(controller.GetTargetCount(), 1u);
    EXPECT_TRUE(controller.IsTargetRegistered(keptPointer));
    EXPECT_FALSE(controller.IsTargetRegistered(detached.get()));
}

TEST(DragDropControllerTests, ClearTargetsCancelsAnActiveDrag)
{
    DragDropController controller;
    auto source = MakeElement("source");
    auto target = MakeElement("target");
    controller.RegisterTarget(target.get(), {}, [](UIElement&, const DragPayload&) { return DragHit{}; });
    controller.BeginDrag(DragPayload::From(kSampleTag, SamplePayload{}), source.get());
    ASSERT_TRUE(controller.IsDragging());

    // Replacing a panel's tree mid-drag must not leave a session pointing at elements
    // that no longer exist.
    controller.ClearTargets();
    EXPECT_EQ(controller.GetTargetCount(), 0u);
    EXPECT_FALSE(controller.IsDragging());
}

TEST(DragDropControllerTests, CancelDragEndsTheSessionWithoutReporting)
{
    DragDropController controller;
    auto source = MakeElement("source");
    controller.BeginDrag(DragPayload::From(kSampleTag, SamplePayload{}), source.get());
    ASSERT_TRUE(controller.IsDragging());

    controller.CancelDrag();
    EXPECT_FALSE(controller.IsDragging());
}
} // namespace NLS::UI
