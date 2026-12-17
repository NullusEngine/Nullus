#include "UI/Controls/DisclosureArrow.h"
#include "UI/Controls/Label.h"
#include "UI/Controls/MinMaxSlider.h"
#include "UI/Controls/ScrollView.h"
#include "UI/Controls/Slider.h"
#include "UI/Controls/Toggle.h"
#include "UI/Core/UIElement.h"
#include "UI/Documents/UITreeReconciler.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>

// Trees reconciled against a rebuilt version of themselves.
//
// The point of this is that an element survives when its identity survives: a list rebuilt with the same row
// keys reuses the rows instead of replacing them, so a scroll position, a caret or a selection carried on the
// row keeps working. What the tests below pin down is the matching, the reuse count, and the two cases where
// reuse must NOT happen -- a different control type, and an element with no identity.

namespace NLS::UI
{
namespace
{
    std::unique_ptr<UIElement> MakeRow(const uint64_t identity, const char* name, const std::string& text = {})
    {
        auto row = std::make_unique<Label>(name);
        row->SetIdentity(identity);
        if (!text.empty())
            row->SetText(text);
        return row;
    }

    std::unique_ptr<UIElement> MakeRoot()
    {
        auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
        root->SetIdentity(1u);
        return root;
    }
    } // namespace

    TEST(ReconcilerTests, ReusedLabelMovesItsTextAndBackgroundTogetherAndResetsOnRebuild)
    {
        auto label = std::make_unique<Label>("axis");
        const auto paint = [&](UITransform2D transform)
        {
            auto next = std::make_unique<Label>("axis");
            next->SetText("X");
            next->SetBackgroundColor({1, 0, 0, 1});
            next->SetTransform(transform);
            UITreeReconciler{}.Reconcile(*label, std::move(next), true);
            label->LayoutWith({80.0f, 30.0f});
            UIDrawSnapshot snapshot;
            label->BuildDrawSnapshot(snapshot);
            return snapshot;
        };
        const auto moved = paint({.translation = {14.0f, 7.0f}});
        const auto reset = paint({});
        ASSERT_EQ(moved.textRuns.size(), 1u);
        ASSERT_EQ(reset.textRuns.size(), 1u);
        ASSERT_FALSE(moved.vertices.empty());
        ASSERT_FALSE(reset.vertices.empty());
        EXPECT_FLOAT_EQ(moved.textRuns[0].transform.translation.x, 14.0f);
        EXPECT_FLOAT_EQ(moved.textRuns[0].transform.translation.y, 7.0f);
        EXPECT_TRUE(reset.textRuns[0].transform.IsIdentity());
        EXPECT_FLOAT_EQ(moved.vertices.front().position[0] - reset.vertices.front().position[0], 14.0f);
        EXPECT_FLOAT_EQ(moved.vertices.front().position[1] - reset.vertices.front().position[1], 7.0f);
    }

TEST(ReconcilerTests, RangeSliderRebindsWithoutNotifyingAndUsesSurfaceCoordinates)
{
    int oldCalls = 0;
    int newCalls = 0;
    const auto build = [](int& calls, const float low, const float high)
    {
        auto root = MakeRoot();
        UILayoutParams rootLayout;
        rootLayout.size = {500, 160};
        root->SetLayout(rootLayout);
        auto container = std::make_unique<ScrollView>("scrolled");
        container->SetIdentity(2);
        ScrollViewOptions options;
        options.region.offset = {160, 16};
        options.region.size = {300, 100};
        options.region.border = false;
        container->Synchronize(options);
        container->SetContentExtent({300, 280});
        container->SetOffset({0, 80});
        auto slider = std::make_unique<MinMaxSlider>("levels");
        slider->SetIdentity(3);
        UILayoutParams layout;
        layout.offsetMin = {20, 110};
        layout.size = {200, 20};
        slider->SetLayout(layout);
        slider->SetRange(0, 16);
        slider->SetValues(low, high);
        slider->OnValueChanged = [&calls](float, float)
        { ++calls; };
        container->AddChild(std::move(slider));
        root->AddChild(std::move(container));
        return root;
    };
    auto root = build(oldCalls, 0, 1);
    UITreeReconciler reconciler;
    auto* slider = dynamic_cast<MinMaxSlider*>(root->FindByName("levels"));
    ASSERT_NE(slider, nullptr);
    reconciler.Reconcile(*root, build(newCalls, 4, 12), true);
    ASSERT_EQ(slider, root->FindByName("levels"));
    EXPECT_EQ(oldCalls, 0);
    EXPECT_EQ(newCalls, 0);
    EXPECT_FLOAT_EQ(slider->GetLowValue(), 4);
    root->LayoutWith({500, 160});
    UIEvent pointer;
    pointer.type = UIEventType::PointerDown;
    // The thumb centre travels from x=188 to x=372 after scrolling.
    pointer.position = {211, 56};
    slider->OnDefaultAction(pointer);
    EXPECT_TRUE(pointer.requestPointerCapture);
    EXPECT_FLOAT_EQ(slider->GetLowValue(), 2);
    EXPECT_FLOAT_EQ(slider->GetHighValue(), 12);
    EXPECT_EQ(newCalls, 1);
    slider->SetEnabled(false);
    pointer.position.x = 300;
    slider->OnDefaultAction(pointer);
    EXPECT_EQ(newCalls, 1);
}

TEST(ReconcilerTests, RetainedScrollOffsetCanBeDrivenByVirtualizedRows)
{
    const auto build = [](float offset, bool synchronize)
    {
        auto root = MakeRoot();
        auto scroll = std::make_unique<ScrollView>("events");
        scroll->SetIdentity(2u);
        ScrollViewOptions options;
        options.region.size = {400, 100};
        options.syncOffsetOnReconcile = synchronize;
        scroll->Synchronize(options);
        scroll->SetContentExtent({400, 800});
        scroll->SetOffset({0, offset});
        root->AddChild(std::move(scroll));
        return root;
    };
    UITreeReconciler reconciler;
    auto root = build(60, false);
    auto* view = root->FindByName("events");
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(reconciler.Reconcile(*root, build(0, false)).reusedCount, 1u);
    EXPECT_FLOAT_EQ(view->GetScrollOffset().y, 60);
    EXPECT_EQ(reconciler.Reconcile(*root, build(520, true)).reusedCount, 1u);
    EXPECT_FLOAT_EQ(view->GetScrollOffset().y, 520);
}

TEST(ReconcilerTests, SliderTracksNewRangeAndSelectionOnReuse)
{
    const auto build = [](double maximum, double value)
    {
        auto root = MakeRoot();
        auto slider = std::make_unique<Slider>("limit");
        slider->SetIdentity(2u);
        SliderOptions options;
        options.range = {1, maximum, 1};
        options.value = value;
        slider->Synchronize(options);
        root->AddChild(std::move(slider));
        return root;
    };
    UITreeReconciler reconciler;
    auto root = build(2, 1);
    auto* slider = dynamic_cast<Slider*>(root->FindByName("limit"));
    ASSERT_NE(slider, nullptr);
    EXPECT_EQ(reconciler.Reconcile(*root, build(900, 750)).reusedCount, 1u);
    EXPECT_DOUBLE_EQ(slider->GetRange().maximum, 900);
    EXPECT_DOUBLE_EQ(slider->GetValue(), 750);
}

TEST(ReconcilerTests, AnUnchangedTreeIsReusedEntirely)
{
    // The case that matters most: a panel rebuilding the same content every frame should reuse every row.
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    existing.AddChild(MakeRow(10u, "a"));
    existing.AddChild(MakeRow(11u, "b"));

    auto next = MakeRoot();
    next->AddChild(MakeRow(10u, "a"));
    next->AddChild(MakeRow(11u, "b"));

    UITreeReconciler reconciler;
    const auto report = reconciler.Reconcile(existing, std::move(next));

    EXPECT_EQ(report.reusedCount, 2u);
    EXPECT_EQ(report.addedCount, 0u);
    EXPECT_EQ(report.removedCount, 0u);
}

TEST(ReconcilerTests, AReusedElementIsTheSameObjectItWasBefore)
{
    // Reuse has to mean the object survives, not that an equivalent object was built. A caller holding a
    // handle, or a row carrying its own scroll state, is relying on exactly that.
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    auto* oldRow = &existing.AddChild(MakeRow(10u, "a"));

    auto next = MakeRoot();
    next->AddChild(MakeRow(10u, "a"));

    UITreeReconciler reconciler;
    reconciler.Reconcile(existing, std::move(next));

    ASSERT_EQ(existing.GetChildren().size(), 1u);
    EXPECT_EQ(existing.GetChildren()[0].get(), oldRow);
}

TEST(ReconcilerTests, AChangedTextIsWrittenOntoTheReusedElement)
{
    // The element is reused but its contents are not: a row whose label changed has to show the new label, or
    // reuse would mean the panel never updates.
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    existing.AddChild(MakeRow(10u, "a", "old label"));

    auto next = MakeRoot();
    next->AddChild(MakeRow(10u, "a", "new label"));

    UITreeReconciler reconciler;
    reconciler.Reconcile(existing, std::move(next));

    ASSERT_EQ(existing.GetChildren().size(), 1u);
    EXPECT_EQ(existing.GetChildren()[0]->GetText(), "new label");
}

TEST(ReconcilerTests, AllAuthoredAndStateClassesAreCopiedOnAReusedElement)
{
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    auto oldRow = MakeRow(10u, "row");
    oldRow->SetClassName("old-component");
    oldRow->AddClass("stale-state");
    existing.AddChild(std::move(oldRow));

    auto next = MakeRoot();
    auto nextRow = MakeRow(10u, "row");
    nextRow->SetClassName("hub-icon-button");
    nextRow->AddClass("project-view-button");
    nextRow->AddClass("selected");
    next->AddChild(std::move(nextRow));

    UITreeReconciler reconciler;
    reconciler.Reconcile(existing, std::move(next));

    ASSERT_EQ(existing.GetChildren().size(), 1u);
    const auto* row = existing.GetChildren()[0].get();
    ASSERT_NE(row, nullptr);
    EXPECT_EQ(row->GetClassName(), "hub-icon-button");
    ASSERT_EQ(row->GetClasses().size(), 3u);
    EXPECT_EQ(row->GetClasses()[0], "hub-icon-button");
    EXPECT_EQ(row->GetClasses()[1], "project-view-button");
    EXPECT_EQ(row->GetClasses()[2], "selected");
    EXPECT_FALSE(row->HasClass("stale-state"));
}

TEST(ReconcilerTests, ANewIdentityIsAddedAndTheMissingOneRemoved)
{
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    existing.AddChild(MakeRow(10u, "gone"));

    auto next = MakeRoot();
    next->AddChild(MakeRow(11u, "added"));

    UITreeReconciler reconciler;
    const auto report = reconciler.Reconcile(existing, std::move(next));

    EXPECT_EQ(report.addedCount, 1u);
    EXPECT_EQ(report.removedCount, 1u);
    EXPECT_EQ(report.reusedCount, 0u);

    ASSERT_EQ(existing.GetChildren().size(), 1u);
    EXPECT_EQ(existing.GetChildren()[0]->GetIdentity(), 11u);
}

TEST(ReconcilerTests, AChangedElementTypeIsReplacedRatherThanReused)
{
    // A row that became a button is a different control; reusing the row's object would leave a button carrying
    // a row's behaviour.
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    existing.AddChild(MakeRow(10u, "slot"));

    auto next = MakeRoot();
    auto replacement = std::make_unique<UIElement>(UIElementType::Button, "slot");
    replacement->SetIdentity(10u);
    next->AddChild(std::move(replacement));

    UITreeReconciler reconciler;
    const auto report = reconciler.Reconcile(existing, std::move(next));

    EXPECT_EQ(report.reusedCount, 0u);
    EXPECT_EQ(report.addedCount, 1u);
    EXPECT_EQ(report.removedCount, 1u);

    ASSERT_EQ(existing.GetChildren().size(), 1u);
    EXPECT_EQ(existing.GetChildren()[0]->GetElementType(), UIElementType::Button);
}

TEST(ReconcilerTests, AnElementWithoutIdentityIsNeverMatched)
{
    // Two unidentified elements would collide under identity 0, so the only safe thing is to treat them as new.
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    auto* anonymous = &existing.AddChild(std::make_unique<UIElement>(UIElementType::Panel, "anon"));

    auto next = MakeRoot();
    next->AddChild(std::make_unique<UIElement>(UIElementType::Panel, "anon"));

    UITreeReconciler reconciler;
    reconciler.Reconcile(existing, std::move(next));

    ASSERT_EQ(existing.GetChildren().size(), 1u);
    EXPECT_NE(existing.GetChildren()[0].get(), anonymous);
}

TEST(ReconcilerTests, NestedChildrenAreReconciledToo)
{
    // A reused container reconciles its own children rather than replacing its subtree, or reuse would stop at
    // the first level and a list of groups would rebuild every row inside every group.
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    auto* group = &existing.AddChild(MakeRow(10u, "group"));
    auto* innerRow = &group->AddChild(MakeRow(20u, "inner"));

    auto next = MakeRoot();
    auto nextGroup = MakeRow(10u, "group");
    nextGroup->AddChild(MakeRow(20u, "inner"));
    next->AddChild(std::move(nextGroup));

    UITreeReconciler reconciler;
    const auto report = reconciler.Reconcile(existing, std::move(next));

    EXPECT_EQ(report.reusedCount, 2u);
    EXPECT_EQ(group->GetChildren()[0].get(), innerRow);
}

TEST(ReconcilerTests, TheRootIsReusedRatherThanReplaced)
{
    // The panel holds the root. Replacing it would throw away the element a handle refers to, which is the
    // opposite of what reuse is for.
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    auto* original = &existing;

    auto next = MakeRoot();

    UITreeReconciler reconciler;
    reconciler.Reconcile(existing, std::move(next));

    EXPECT_EQ(&existing, original);
    EXPECT_EQ(existing.GetIdentity(), 1u);
}

TEST(ReconcilerTests, AReconciledTreeHasOneParentPerChild)
{
    // TakeChildren and SetChildren both fix up parent pointers; a child that still believed it had a parent
    // after being moved would be reachable from two places.
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    existing.AddChild(MakeRow(10u, "a"));

    auto next = MakeRoot();
    next->AddChild(MakeRow(11u, "b"));

    UITreeReconciler reconciler;
    reconciler.Reconcile(existing, std::move(next));

    for (const auto& child : existing.GetChildren())
    {
        ASSERT_NE(child, nullptr);
        EXPECT_EQ(child->GetParent(), &existing);
    }
}

TEST(ReconcilerTests, ReuseCountsSurviveAMixedRebuild)
{
    // A rebuild that keeps some rows and replaces others has to report both accurately, or a caller cannot tell
    // churn from growth.
    UIElement existing(UIElementType::Panel, "root");
    existing.SetIdentity(1u);
    existing.AddChild(MakeRow(10u, "kept"));
    existing.AddChild(MakeRow(11u, "dropped"));

    auto next = MakeRoot();
    next->AddChild(MakeRow(10u, "kept"));
    next->AddChild(MakeRow(12u, "new"));

    UITreeReconciler reconciler;
    const auto report = reconciler.Reconcile(existing, std::move(next));

    EXPECT_EQ(report.reusedCount, 1u);
    EXPECT_EQ(report.addedCount, 1u);
    EXPECT_EQ(report.removedCount, 1u);
    EXPECT_EQ(existing.GetChildren().size(), 2u);
}

TEST(ReconcilerTests, ReusedInspectorControlsReflectMixedValuesAndFoldoutChanges)
{
    const auto buildHeader = [](bool mixed, DisclosureArrowDirection direction)
    {
        auto root = MakeRoot();
        auto toggle = std::make_unique<Toggle>("enabled");
        toggle->SetIdentity(10u);
        ToggleOptions options;
        options.isOn = true;
        options.isMixed = mixed;
        toggle->Synchronize(options);
        root->AddChild(std::move(toggle));
        auto arrow = std::make_unique<DisclosureArrow>("arrow", direction);
        arrow->SetIdentity(11u);
        root->AddChild(std::move(arrow));
        return root;
    };
    auto root = buildHeader(false, DisclosureArrowDirection::Right);
    auto* toggle = dynamic_cast<Toggle*>(root->FindByName("enabled"));
    auto* arrow = dynamic_cast<DisclosureArrow*>(root->FindByName("arrow"));
    ASSERT_NE(toggle, nullptr);
    ASSERT_NE(arrow, nullptr);
    UITreeReconciler reconciler;
    EXPECT_EQ(reconciler.Reconcile(*root, buildHeader(true, DisclosureArrowDirection::Down)).reusedCount, 2u);
    EXPECT_TRUE(toggle->GetOptions().isMixed);
    EXPECT_EQ(arrow->GetDirection(), DisclosureArrowDirection::Down);
    EXPECT_EQ(reconciler.Reconcile(*root, buildHeader(false, DisclosureArrowDirection::Right)).reusedCount, 2u);
    EXPECT_FALSE(toggle->GetOptions().isMixed);
    EXPECT_TRUE(toggle->IsOn());
    EXPECT_EQ(arrow->GetDirection(), DisclosureArrowDirection::Right);
}
} // namespace NLS::UI
