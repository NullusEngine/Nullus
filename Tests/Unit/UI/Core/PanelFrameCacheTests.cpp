#include "UI/Core/VisualPanel.h"
#include "UI/Core/UIElement.h"
#include "UI/Controls/RectMask2D.h"
#include "UI/Controls/TextField.h"
#include "UI/Controls/Toggle.h"
#include "UI/Events/InputEventQueue.h"
#include "UI/Events/UIInputRouter.h"
#include "UI/Panels/Panel.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Styling/NSSParser.h"
#include "UI/Styling/UIStyleSheet.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace
{
using namespace NLS::UI;

std::unique_ptr<UIElement> MakeRootWithChild(UIElement** childOut)
{
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Vertical;
    rootLayout.size = { 100.0f, 100.0f };
    root->SetLayout(rootLayout);
    root->SetBackgroundColor({ 0.10f, 0.10f, 0.10f, 1.0f });

    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    UILayoutParams childLayout;
    childLayout.size = { 40.0f, 20.0f };
    child->SetLayout(childLayout);
    child->SetBackgroundColor({ 0.20f, 0.40f, 0.80f, 1.0f });
    if (childOut != nullptr)
        *childOut = child.get();
    root->AddChild(std::move(child));
    return root;
}

bool BuildFrame(VisualPanel& panel, UIDrawSnapshot& snapshot, const uint64_t frameId)
{
    panel.SetSettings({ 100.0f, 100.0f, 1.0f, frameId });
    snapshot.ResetGeometry();
    return panel.BuildFrame(snapshot);
}

TEST(PanelFrameCacheTests, CancellingDuringClickPreservesTheNextPress)
{
    VisualPanel panel;
    UIElement* child = nullptr;
    auto root = MakeRootWithChild(&child);
    child->SetInteractive(true);
    UIInputRouter router;
    UIInputEvent input;
    input.position = {10.0f, 10.0f};
    input.pointerId = 5u;
    int clicks = 0;
    child->AddEventListener(UIEventType::Click, [&](UIEvent&)
                            {
        ++clicks;
        router.CancelInput();
        if (clicks == 1)
        {
            auto next = input;
            next.type = UIEventType::PointerDown;
            router.Dispatch(next);
        } });
    panel.SetRoot(std::move(root));
    UIDrawSnapshot snapshot;
    ASSERT_TRUE(BuildFrame(panel, snapshot, 1u));
    router.SetRoot(panel.GetRoot());
    input.type = UIEventType::PointerDown;
    router.Dispatch(input);
    input.type = UIEventType::PointerUp;
    router.Dispatch(input);
    ASSERT_EQ(clicks, 1);
    EXPECT_TRUE(router.HasPointerDown(input.pointerId));
    EXPECT_TRUE(child->IsPressed());
    router.Dispatch(input);
    EXPECT_EQ(clicks, 2);
    EXPECT_FALSE(router.HasPointerDown(input.pointerId));
    EXPECT_FALSE(child->IsPressed());
}

TEST(PanelFrameCacheTests, StandaloneRootHasLayoutNodesBeforeFirstBuild)
{
    VisualPanel panel;
    UIElement* child = nullptr;
    panel.SetRoot(MakeRootWithChild(&child));
    ASSERT_NE(panel.GetRoot()->GetLayoutNode(), nullptr);
    ASSERT_NE(child->GetLayoutNode(), nullptr);
}

TEST(PanelFrameCacheTests, RebuiltContentUsesCurrentStyleOnItsFirstLayout)
{
    class StyledPanel final : public Panel
    {
    public:
        std::unique_ptr<UIElement> BuildContent(float, float) override
        {
            UIElement* child = nullptr;
            auto root = MakeRootWithChild(&child);
            if (accent)
                child->AddClass("accent");
            return root;
        }

        bool accent = true;
    };

    auto sheet = NSSParser::Parse(".accent { width: 58; height: 23; }");
    ASSERT_TRUE(sheet.has_value());
    StyledPanel panel;
    panel.SetStyleSheet(std::make_shared<UIStyleSheet>(std::move(*sheet)));
    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 1u, snapshot));
    const auto first = panel.GetVisualPanel()->GetRoot()->GetChildren().front()->GetLayoutRect();
    EXPECT_FLOAT_EQ(first.width, 58.0f);
    EXPECT_FLOAT_EQ(first.height, 23.0f);

    panel.accent = false;
    panel.MarkContentDirty();
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 2u, snapshot));
    const auto second = panel.GetVisualPanel()->GetRoot()->GetChildren().front()->GetLayoutRect();
    EXPECT_FLOAT_EQ(second.width, 40.0f);
    EXPECT_FLOAT_EQ(second.height, 20.0f);
}

TEST(PanelFrameCacheTests, RebuildingClearsOldStyleAndDispatchesOnlyToCurrentContent)
{
    class RebuildingPanel final : public Panel
    {
    public:
        RebuildingPanel()
            : Panel({.name = "Rebuild", .identity = "rebuild", .opened = true}) {}

        std::unique_ptr<UIElement> BuildContent(float, float) override
        {
            UIElement* child = nullptr;
            auto root = MakeRootWithChild(&child);
            if (generation < 3u)
            {
                UIStyle style;
                style.fontFamily = "previous-panel-content";
                style.transitionSpecs.resize(2u);
                style.enabled = false;
                style.opacity = 0.25f;
                root->SetStyle(style);
                child->SetStyle(style);
            }
            child->SetInteractive(true);
            child->AddEventListener(UIEventType::Click, [this, current = generation](UIEvent&)
                                    {
                ++clicks;
                clickedGeneration = current; });
            return root;
        }

        uint32_t generation = 0u;
        uint32_t clickedGeneration = 0u;
        uint32_t clicks = 0u;
    };

    RebuildingPanel panel;
    UIDrawSnapshot snapshot;
    for (uint32_t frame = 1u; frame <= 4u; ++frame)
    {
        panel.generation = frame;
        panel.MarkContentDirty();
        ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, frame, snapshot));
        if (frame < 3u)
            continue;

        auto* root = panel.GetVisualPanel()->GetRoot();
        ASSERT_NE(root, nullptr);
        ASSERT_EQ(root->GetChildren().size(), 1u);
        auto& child = *root->GetChildren().front();
        EXPECT_TRUE(child.GetAuthoredStyle().fontFamily.empty());
        EXPECT_TRUE(child.GetStyle().transitionSpecs.empty());
        EXPECT_TRUE(child.GetStyle().enabled);
        EXPECT_FLOAT_EQ(child.GetStyle().opacity, 1.0f);

        UIInputEvent input;
        input.position = {10.0f, 10.0f};
        input.type = UIEventType::PointerDown;
        panel.DispatchAt(input);
        input.type = UIEventType::PointerUp;
        panel.DispatchAt(input);
        EXPECT_EQ(panel.clicks, frame - 2u);
        EXPECT_EQ(panel.clickedGeneration, frame);
    }
}

TEST(PanelFrameCacheTests, NestedRebuildKeepsTheOuterPanelStyleIndependent)
{
    class NestedPanel final : public Panel
    {
    public:
        std::unique_ptr<UIElement> BuildContent(float, float) override
        {
            auto root = MakeRootWithChild(nullptr);
            if (inner)
            {
                UIDrawSnapshot snapshot;
                EXPECT_TRUE(inner->RepaintAt(100.0f, 100.0f, ++innerFrame, snapshot));
            }
            root->SetOpacity(opacity);
            return root;
        }

        Panel* inner = nullptr;
        float opacity = 1.0f;
        uint64_t innerFrame = 0u;
    };

    NestedPanel inner;
    NestedPanel outer;
    outer.inner = &inner;
    UIDrawSnapshot snapshot;
    for (uint32_t frame = 1u; frame <= 5u; ++frame)
    {
        inner.opacity = 0.1f * frame;
        outer.opacity = 1.0f - inner.opacity;
        inner.MarkContentDirty();
        outer.MarkContentDirty();
        ASSERT_TRUE(outer.RepaintAt(100.0f, 100.0f, frame, snapshot));
        EXPECT_FLOAT_EQ(outer.GetVisualPanel()->GetRoot()->GetStyle().opacity, outer.opacity);
        EXPECT_FLOAT_EQ(inner.GetVisualPanel()->GetRoot()->GetStyle().opacity, inner.opacity);
    }
}

TEST(PanelFrameCacheTests, ACleanTreeReusesTheCachedSnapshot)
{
    VisualPanel panel;
    panel.SetRoot(MakeRootWithChild(nullptr));

    UIDrawSnapshot first;
    ASSERT_TRUE(BuildFrame(panel, first, 1u));
    const auto& firstStats = panel.GetLastFrameStats();
    EXPECT_FALSE(firstStats.snapshotReused);
    EXPECT_EQ(firstStats.paintPassCount, 1u);
    EXPECT_EQ(firstStats.layoutPassCount, 1u);
    ASSERT_FALSE(first.batches.empty());
    const auto vertexCount = first.vertices.size();

    UIDrawSnapshot second;
    ASSERT_TRUE(BuildFrame(panel, second, 2u));
    const auto& secondStats = panel.GetLastFrameStats();
    EXPECT_TRUE(secondStats.snapshotReused);
    EXPECT_EQ(secondStats.paintPassCount, 0u);
    EXPECT_EQ(secondStats.layoutPassCount, 0u);
    EXPECT_EQ(secondStats.stylePassCount, 0u);
    EXPECT_EQ(secondStats.dirtyNodeCount, 0u);
    EXPECT_EQ(second.frameId, 2u);
    EXPECT_EQ(second.vertices.size(), vertexCount);
    EXPECT_EQ(second.batches.size(), first.batches.size());
}

TEST(PanelFrameCacheTests, ALeafOnlyPaintChangeInvalidatesTheFrame)
{
    VisualPanel panel;
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.size = { 100.0f, 100.0f };
    root->SetLayout(rootLayout);

    auto toggle = std::make_unique<Toggle>("toggle");
    UILayoutParams toggleLayout;
    toggleLayout.size = { 40.0f, 20.0f };
    toggle->SetLayout(toggleLayout);
    auto* toggleRaw = toggle.get();
    root->AddChild(std::move(toggle));
    panel.SetRoot(std::move(root));

    UIDrawSnapshot first;
    ASSERT_TRUE(BuildFrame(panel, first, 1u));

    // SetOn is a control that only changes its own paint; it must still reach the frame cache even though it does
    // not claim the ancestors' own geometry changed.
    ASSERT_TRUE(toggleRaw->SetOn(true));
    UIDrawSnapshot second;
    ASSERT_TRUE(BuildFrame(panel, second, 2u));
    EXPECT_FALSE(panel.GetLastFrameStats().snapshotReused);
    EXPECT_EQ(panel.GetLastFrameStats().paintPassCount, 1u);
}

TEST(PanelFrameCacheTests, ChangingAnAuthoredColorRebuildsTheGeometry)
{
    VisualPanel panel;
    UIElement* child = nullptr;
    panel.SetRoot(MakeRootWithChild(&child));
    ASSERT_NE(child, nullptr);

    UIDrawSnapshot first;
    ASSERT_TRUE(BuildFrame(panel, first, 1u));

    child->SetBackgroundColor({ 0.90f, 0.10f, 0.10f, 1.0f });
    UIDrawSnapshot second;
    ASSERT_TRUE(BuildFrame(panel, second, 2u));
    EXPECT_FALSE(panel.GetLastFrameStats().snapshotReused);
    EXPECT_EQ(panel.GetLastFrameStats().paintPassCount, 1u);
    ASSERT_FALSE(second.vertices.empty());
    EXPECT_FLOAT_EQ(second.vertices.back().color[0], 0.90f);
}

TEST(PanelFrameCacheTests, ALayoutChangeRunsLayoutAndRebuilds)
{
    VisualPanel panel;
    UIElement* child = nullptr;
    panel.SetRoot(MakeRootWithChild(&child));
    ASSERT_NE(child, nullptr);

    UIDrawSnapshot first;
    ASSERT_TRUE(BuildFrame(panel, first, 1u));

    UILayoutParams layout = child->GetLayout();
    layout.size = { 60.0f, 30.0f };
    child->SetLayout(layout);
    EXPECT_TRUE(child->IsLayoutDirty());
    EXPECT_TRUE(panel.GetRoot()->IsLayoutDirty());
    EXPECT_TRUE(child->IsStyleDirty());
    EXPECT_TRUE(panel.GetRoot()->IsStyleDirty());
    UIDrawSnapshot second;
    ASSERT_TRUE(BuildFrame(panel, second, 2u));
    const auto& stats = panel.GetLastFrameStats();
    EXPECT_EQ(stats.layoutPassCount, 1u);
    EXPECT_EQ(stats.paintPassCount, 1u);
    EXPECT_GT(stats.dirtyNodeCount, 0u);
    EXPECT_FLOAT_EQ(child->GetLayoutRect().width, 60.0f);
    EXPECT_FLOAT_EQ(child->GetLayoutRect().height, 30.0f);
}

TEST(PanelFrameCacheTests, StyleResolvesOnlyWhenTheTreeIsStyleDirty)
{
    VisualPanel panel;
    UIElement* child = nullptr;
    panel.SetRoot(MakeRootWithChild(&child));
    ASSERT_NE(child, nullptr);

    auto sheet = NSSParser::Parse(".accent { background-color: #ff0000; }");
    ASSERT_TRUE(sheet.has_value());
    panel.SetStyleSheet(std::make_shared<UIStyleSheet>(std::move(*sheet)));

    UIDrawSnapshot first;
    ASSERT_TRUE(BuildFrame(panel, first, 1u));
    EXPECT_EQ(panel.GetLastFrameStats().stylePassCount, 1u);

    UIDrawSnapshot second;
    ASSERT_TRUE(BuildFrame(panel, second, 2u));
    EXPECT_TRUE(panel.GetLastFrameStats().snapshotReused);
    EXPECT_EQ(panel.GetLastFrameStats().stylePassCount, 0u);

    child->AddClass("accent");
    UIDrawSnapshot third;
    ASSERT_TRUE(BuildFrame(panel, third, 3u));
    EXPECT_FALSE(panel.GetLastFrameStats().snapshotReused);
    EXPECT_EQ(panel.GetLastFrameStats().stylePassCount, 1u);
    EXPECT_FLOAT_EQ(child->GetStyle().backgroundColor.r, 1.0f);
    EXPECT_FLOAT_EQ(child->GetStyle().backgroundColor.g, 0.0f);

    UIDrawSnapshot fourth;
    ASSERT_TRUE(BuildFrame(panel, fourth, 4u));
    EXPECT_TRUE(panel.GetLastFrameStats().snapshotReused);
    EXPECT_EQ(panel.GetLastFrameStats().stylePassCount, 0u);
}

struct TwoChildTree
{
    std::unique_ptr<UIElement> root;
    UIElement* first = nullptr;
    UIElement* second = nullptr;
};

TwoChildTree MakeTwoChildTree()
{
    TwoChildTree tree;
    tree.root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Vertical;
    rootLayout.size = { 100.0f, 100.0f };
    tree.root->SetLayout(rootLayout);
    tree.root->SetBackgroundColor({ 0.10f, 0.10f, 0.10f, 1.0f });

    const auto addChild = [&tree](const char* name, const float red)
    {
        auto child = std::make_unique<UIElement>(UIElementType::Panel, name);
        UILayoutParams layout;
        layout.size = { 40.0f, 20.0f };
        child->SetLayout(layout);
        child->SetBackgroundColor({ red, 0.30f, 0.60f, 1.0f });
        UIElement* raw = child.get();
        tree.root->AddChild(std::move(child));
        return raw;
    };
    tree.first = addChild("first", 0.20f);
    tree.second = addChild("second", 0.40f);
    tree.root->LayoutWith({ 100.0f, 100.0f });
    return tree;
}

TEST(PanelFrameCacheTests, HoverRecolorsDescendantsWithoutChangingLayout)
{
    auto tree = MakeTwoChildTree();
    tree.first->AddClass("row");
    auto& label = tree.first->AddChild(std::make_unique<UIElement>(UIElementType::Panel, "caption"));
    label.AddClass("caption");
    auto sheet = NSSParser::Parse(".row:hover .caption { background-color: #00ff00; }");
    ASSERT_TRUE(sheet.has_value());
    VisualPanel panel;
    panel.SetStyleSheet(std::make_shared<UIStyleSheet>(std::move(*sheet)));
    panel.SetRoot(std::move(tree.root));
    UIDrawSnapshot snapshot;
    ASSERT_TRUE(BuildFrame(panel, snapshot, 1u));
    const auto original = label.GetStyle().backgroundColor.g;
    ASSERT_NE(original, 1.0f);

    tree.first->SetHovered(true);
    ASSERT_TRUE(BuildFrame(panel, snapshot, 2u));
    EXPECT_FLOAT_EQ(label.GetStyle().backgroundColor.g, 1.0f);
    EXPECT_EQ(panel.GetLastFrameStats().layoutPassCount, 0u);
    EXPECT_FLOAT_EQ(tree.second->GetStyle().backgroundColor.r, 0.40f);

    tree.first->SetHovered(false);
    ASSERT_TRUE(BuildFrame(panel, snapshot, 3u));
    EXPECT_FLOAT_EQ(label.GetStyle().backgroundColor.g, original);
    EXPECT_EQ(panel.GetLastFrameStats().layoutPassCount, 0u);
    ASSERT_TRUE(BuildFrame(panel, snapshot, 4u));
    EXPECT_TRUE(panel.GetLastFrameStats().snapshotReused);
}

TEST(PanelFrameCacheTests, GeometryChangingHoverReflowsFollowingSibling)
{
    auto tree = MakeTwoChildTree();
    tree.first->AddClass("row");
    auto sheet = NSSParser::Parse(".row:hover { height: 35px; }");
    ASSERT_TRUE(sheet.has_value());
    VisualPanel panel;
    panel.SetStyleSheet(std::make_shared<UIStyleSheet>(std::move(*sheet)));
    panel.SetRoot(std::move(tree.root));
    UIDrawSnapshot snapshot;
    ASSERT_TRUE(BuildFrame(panel, snapshot, 1u));
    const float top = tree.second->GetLayoutRect().y;
    tree.first->SetHovered(true);
    ASSERT_TRUE(BuildFrame(panel, snapshot, 2u));
    EXPECT_FLOAT_EQ(tree.first->GetLayoutRect().height, 35.0f);
    EXPECT_FLOAT_EQ(tree.second->GetLayoutRect().y, top + 15.0f);
    tree.first->SetHovered(false);
    ASSERT_TRUE(BuildFrame(panel, snapshot, 3u));
    EXPECT_FLOAT_EQ(tree.second->GetLayoutRect().y, top);
}

TEST(PaintBlockCacheTests, AChangedSiblingOnlyRebuildsItsOwnBlock)
{
    TwoChildTree tree = MakeTwoChildTree();
    UIDrawSnapshot first;
    tree.root->BuildDrawSnapshot(first, UIPaintSchedule::Serial);
    tree.root->ClearDirtyFlags();
    EXPECT_EQ(first.diagnostics.paintBlockHitCount, 0u);
    EXPECT_EQ(first.diagnostics.paintBlockRebuildCount, 3u);

    tree.first->SetBackgroundColor({ 0.90f, 0.10f, 0.10f, 1.0f });
    UIDrawSnapshot second;
    tree.root->BuildDrawSnapshot(second, UIPaintSchedule::Serial);
    tree.root->ClearDirtyFlags();

    // Only the changed element re-tessellated; the root's own background and the untouched sibling reused their
    // cached blocks.
    EXPECT_EQ(second.diagnostics.paintBlockRebuildCount, 1u);
    EXPECT_EQ(second.diagnostics.paintBlockHitCount, 2u);
    ASSERT_EQ(first.batches.size(), second.batches.size());
    ASSERT_GE(second.vertices.size(), 8u);
    EXPECT_FLOAT_EQ(second.vertices[4].color[0], 0.90f);
}

TEST(PaintBlockCacheTests, AContextChangeInvalidatesTheSubtreeBlocks)
{
    auto root = MakeRootWithChild(nullptr);
    root->LayoutWith({ 100.0f, 100.0f });
    UIDrawSnapshot first;
    root->BuildDrawSnapshot(first, UIPaintSchedule::Serial);
    root->ClearDirtyFlags();
    EXPECT_EQ(first.diagnostics.paintBlockRebuildCount, 2u);

    // The child's own version did not change, but the inherited opacity it paints at did; its cached block is not
    // valid at the new context.
    root->SetOpacity(0.5f);
    UIDrawSnapshot second;
    root->BuildDrawSnapshot(second, UIPaintSchedule::Serial);
    root->ClearDirtyFlags();
    EXPECT_EQ(second.diagnostics.paintBlockHitCount, 0u);
    EXPECT_EQ(second.diagnostics.paintBlockRebuildCount, 2u);
}

TEST(PaintBlockCacheTests, ClippedBlocksRemapTheirClipIndices)
{
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "clipped");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.size = { 100.0f, 100.0f };
    rootLayout.clipChildren = true;
    root->SetLayout(rootLayout);
    root->SetBackgroundColor({ 0.10f, 0.10f, 0.10f, 1.0f });

    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    UILayoutParams childLayout;
    childLayout.size = { 40.0f, 20.0f };
    child->SetLayout(childLayout);
    child->SetBackgroundColor({ 0.20f, 0.40f, 0.80f, 1.0f });
    root->AddChild(std::move(child));
    root->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot first;
    root->BuildDrawSnapshot(first, UIPaintSchedule::Serial);
    root->ClearDirtyFlags();
    ASSERT_FALSE(first.clips.empty());

    UIDrawSnapshot second;
    root->BuildDrawSnapshot(second, UIPaintSchedule::Serial);
    root->ClearDirtyFlags();
    EXPECT_EQ(second.diagnostics.paintBlockRebuildCount, 0u);
    EXPECT_EQ(second.diagnostics.paintBlockHitCount, 2u);
    EXPECT_FALSE(second.clips.empty());
    ASSERT_FALSE(second.batches.empty());
    EXPECT_LT(second.batches.front().clipIndex, second.clips.size());
}

TEST(PaintBlockCacheTests, ContentInsideAMaskCachesAndRemapsItsStack)
{
    auto mask = std::make_unique<RectMask2D>("mask");
    UILayoutParams maskLayout;
    maskLayout.size = { 100.0f, 100.0f };
    mask->SetLayout(maskLayout);
    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    UILayoutParams childLayout;
    childLayout.size = { 40.0f, 20.0f };
    child->SetLayout(childLayout);
    child->SetBackgroundColor({ 0.20f, 0.40f, 0.80f, 1.0f });
    mask->AddChild(std::move(child));
    mask->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot first;
    mask->BuildDrawSnapshot(first, UIPaintSchedule::Serial);
    mask->ClearDirtyFlags();
    ASSERT_FALSE(first.maskStacks.empty());

    UIDrawSnapshot second;
    mask->BuildDrawSnapshot(second, UIPaintSchedule::Serial);
    mask->ClearDirtyFlags();
    EXPECT_GT(second.diagnostics.paintBlockHitCount, 0u);
    EXPECT_EQ(second.diagnostics.paintBlockRebuildCount, 0u);
    ASSERT_FALSE(second.batches.empty());
    for (const auto& batch : second.batches)
    {
        if (batch.maskStackIndex != UIMaskStackNone)
            EXPECT_LT(batch.maskStackIndex, second.maskStacks.size());
    }
    // Re-interning the inherited stack must not grow the layer/stack tables every frame.
    EXPECT_EQ(second.maskLayers.size(), first.maskLayers.size());
    EXPECT_EQ(second.maskStacks.size(), first.maskStacks.size());
}

TEST(PaintBlockCacheTests, ACleanSubtreeBlockSkipsTheWalk)
{
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Horizontal;
    rootLayout.size = { 200.0f, 100.0f };
    root->SetLayout(rootLayout);

    const auto makeGroup = [](const char* name, const float red)
    {
        auto group = std::make_unique<UIElement>(UIElementType::Panel, name);
        UILayoutParams layout;
        layout.mode = UILayoutMode::Stack;
        layout.direction = UIStackDirection::Vertical;
        layout.size = { 80.0f, 80.0f };
        group->SetLayout(layout);
        group->SetBackgroundColor({ red, 0.30f, 0.60f, 1.0f });
        for (int index = 0; index < 3; ++index)
        {
            auto child = std::make_unique<UIElement>(UIElementType::Panel,
                std::string(name) + "-" + std::to_string(index));
            UILayoutParams childLayout;
            childLayout.size = { 20.0f, 10.0f };
            child->SetLayout(childLayout);
            child->SetBackgroundColor({ red, 0.50f, 0.20f, 1.0f });
            group->AddChild(std::move(child));
        }
        group->SetSubtreePaintCacheEnabled(true);
        return group;
    };

    auto groupA = makeGroup("A", 0.20f);
    auto groupB = makeGroup("B", 0.40f);
    UIElement* groupAPtr = groupA.get();
    UIElement* groupBPtr = groupB.get();
    root->AddChild(std::move(groupA));
    root->AddChild(std::move(groupB));
    root->LayoutWith({ 200.0f, 100.0f });

    UIDrawSnapshot first;
    root->BuildDrawSnapshot(first, UIPaintSchedule::Serial);
    root->ClearDirtyFlags();
    EXPECT_EQ(first.diagnostics.subtreeBlockRebuildCount, 2u);
    EXPECT_EQ(first.diagnostics.subtreeBlockHitCount, 0u);

    groupAPtr->GetChildren()[0]->SetBackgroundColor({ 0.90f, 0.10f, 0.10f, 1.0f });
    UIDrawSnapshot second;
    root->BuildDrawSnapshot(second, UIPaintSchedule::Serial);
    root->ClearDirtyFlags();
    // Only A's subtree changed; B's cached block skipped its four nodes.
    EXPECT_EQ(second.diagnostics.subtreeBlockHitCount, 1u);
    EXPECT_EQ(second.diagnostics.subtreeBlockRebuildCount, 1u);
    EXPECT_GT(second.diagnostics.subtreeBlockSkippedNodeCount, 0u);

    UILayoutParams changedLayout = groupBPtr->GetChildren()[0]->GetLayout();
    changedLayout.size = { 30.0f, 15.0f };
    groupBPtr->GetChildren()[0]->SetLayout(changedLayout);
    UIDrawSnapshot third;
    root->BuildDrawSnapshot(third, UIPaintSchedule::Serial);
    root->ClearDirtyFlags();
    EXPECT_EQ(third.diagnostics.subtreeBlockHitCount, 1u);
    EXPECT_EQ(third.diagnostics.subtreeBlockRebuildCount, 1u);
}

std::unique_ptr<UIElement> MakePolicyGroup(const char* name, const int childCount)
{
    auto group = std::make_unique<UIElement>(UIElementType::Panel, name);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Vertical;
    layout.size = { 180.0f, 180.0f };
    group->SetLayout(layout);
    group->SetBackgroundColor({ 0.20f, 0.30f, 0.40f, 1.0f });
    for (int index = 0; index < childCount; ++index)
    {
        auto child = std::make_unique<UIElement>(UIElementType::Panel,
            std::string(name) + "-" + std::to_string(index));
        UILayoutParams childLayout;
        childLayout.size = { 20.0f, 10.0f };
        child->SetLayout(childLayout);
        child->SetBackgroundColor({ 0.40f, 0.50f, 0.60f, 1.0f });
        group->AddChild(std::move(child));
    }
    return group;
}

TEST(AutomaticSubtreeCacheTests, BranchingContainersAreEnabledByThePanelPolicy)
{
    VisualPanel panel;
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Horizontal;
    rootLayout.size = { 400.0f, 200.0f };
    root->SetLayout(rootLayout);

    auto groupA = MakePolicyGroup("A", 8);
    auto groupB = MakePolicyGroup("B", 8);
    UIElement* groupAPtr = groupA.get();
    UIElement* groupBPtr = groupB.get();
    root->AddChild(std::move(groupA));
    root->AddChild(std::move(groupB));
    panel.SetRoot(std::move(root));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(BuildFrame(panel, snapshot, 1u));
    EXPECT_TRUE(groupAPtr->IsSubtreePaintCacheEnabled());
    EXPECT_TRUE(groupBPtr->IsSubtreePaintCacheEnabled());

    groupAPtr->GetChildren()[0]->SetBackgroundColor({ 0.90f, 0.10f, 0.10f, 1.0f });
    UIDrawSnapshot changed;
    ASSERT_TRUE(BuildFrame(panel, changed, 2u));
    EXPECT_GT(changed.diagnostics.subtreeBlockHitCount, 0u);
}

TEST(AutomaticSubtreeCacheTests, SubtreeWithATextFieldIsNotCached)
{
    VisualPanel panel;
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.size = { 400.0f, 200.0f };
    root->SetLayout(rootLayout);

    auto group = MakePolicyGroup("Form", 7);
    auto field = std::make_unique<TextField>("field");
    UILayoutParams fieldLayout;
    fieldLayout.size = { 80.0f, 20.0f };
    field->SetLayout(fieldLayout);
    group->AddChild(std::move(field));
    UIElement* groupPtr = group.get();
    root->AddChild(std::move(group));
    panel.SetRoot(std::move(root));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(BuildFrame(panel, snapshot, 1u));
    EXPECT_FALSE(groupPtr->IsSubtreePaintCacheEnabled());
}

TEST(AutomaticSubtreeCacheTests, AddingATextFieldDisablesAnEnabledContainer)
{
    VisualPanel panel;
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.size = { 400.0f, 200.0f };
    root->SetLayout(rootLayout);

    auto group = MakePolicyGroup("Stable", 8);
    UIElement* groupPtr = group.get();
    root->AddChild(std::move(group));
    panel.SetRoot(std::move(root));

    UIDrawSnapshot first;
    ASSERT_TRUE(BuildFrame(panel, first, 1u));
    ASSERT_TRUE(groupPtr->IsSubtreePaintCacheEnabled());

    auto field = std::make_unique<TextField>("late-field");
    UILayoutParams fieldLayout;
    fieldLayout.size = { 80.0f, 20.0f };
    field->SetLayout(fieldLayout);
    groupPtr->AddChild(std::move(field));

    UIDrawSnapshot second;
    ASSERT_TRUE(BuildFrame(panel, second, 2u));
    EXPECT_FALSE(groupPtr->IsSubtreePaintCacheEnabled());
}

TEST(AutomaticSubtreeCacheTests, ThePanelSettingCanDisableThePolicy)
{
    VisualPanel panel;
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.size = { 400.0f, 200.0f };
    root->SetLayout(rootLayout);
    auto group = MakePolicyGroup("Stable", 8);
    UIElement* groupPtr = group.get();
    root->AddChild(std::move(group));
    panel.SetRoot(std::move(root));

    UIDrawSnapshot first;
    ASSERT_TRUE(BuildFrame(panel, first, 1u));
    ASSERT_TRUE(groupPtr->IsSubtreePaintCacheEnabled());

    panel.SetSettings({ 400.0f, 200.0f, 1.0f, 2u, false });
    UIDrawSnapshot second;
    second.ResetGeometry();
    ASSERT_TRUE(panel.BuildFrame(second));
    EXPECT_FALSE(groupPtr->IsSubtreePaintCacheEnabled());
}

TEST(ArrangePassTests, ContentBuiltWhileArrangingIsArrangedInTheSameFrame)
{
    // A virtualised list learns its viewport while being arranged and then adds its rows. Those
    // rows have never had a box, so painting them without another arrange pass leaves them at
    // zero size until some later input rebuilds the frame -- which reads as a list that only
    // appears once the pointer moves over it.
    VisualPanel panel;
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Vertical;
    root->SetLayout(rootLayout);
    UIElement* rootPtr = root.get();
    panel.SetRoot(std::move(root));

    UIElement* row = nullptr;
    rootPtr->AddEventCallback(UIEventClass::GeometryChanged, [rootPtr, &row](EventBase&)
    {
        if (row != nullptr)
            return;
        auto added = std::make_unique<UIElement>(UIElementType::Panel, "row");
        UILayoutParams rowLayout;
        rowLayout.mode = UILayoutMode::Stack;
        rowLayout.direction = UIStackDirection::Horizontal;
        rowLayout.size = { 120.0f, 30.0f };
        rowLayout.flexShrink = 0.0f;
        added->SetLayout(rowLayout);
        added->SetBackgroundColor({ 0.30f, 0.50f, 0.70f, 1.0f });
        row = added.get();
        rootPtr->AddChild(std::move(added));
    });

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(BuildFrame(panel, snapshot, 1u));
    ASSERT_NE(row, nullptr);
    // The row was built during the first arrange pass and must already own its box.
    EXPECT_FLOAT_EQ(row->GetLayoutRect().width, 120.0f);
    EXPECT_FLOAT_EQ(row->GetLayoutRect().height, 30.0f);
    EXPECT_FALSE(snapshot.vertices.empty());
}

class ContentCachePanel final : public Panel
{
public:
    ContentCachePanel()
        : Panel(MakeSpec()) {}

    std::unique_ptr<UIElement> BuildContent(float width, float height) override
    {
        ++buildCount;
        auto root = std::make_unique<UIElement>(UIElementType::Panel, "content");
        UILayoutParams layout;
        layout.size = { width, height };
        root->SetLayout(layout);
        root->SetBackgroundColor({ 0.20f, 0.30f, 0.40f, 1.0f });
        return root;
    }

    void PrepareContent() override
    {
        ++prepareCount;
        if (invalidateOnPrepare)
            Touch();
    }

    void Touch() { MarkContentDirty(); }

    int buildCount = 0;
    int prepareCount = 0;
    bool invalidateOnPrepare = false;

private:
    static PanelSpec MakeSpec()
    {
        PanelSpec spec;
        spec.name = "ContentCache";
        spec.identity = "content-cache";
        return spec;
    }
};

TEST(PanelContentCacheTests, LiveUpdatesAndStructuralChangesShareOneFrame)
{
    class DynamicPanel final : public Panel
    {
    public:
        std::unique_ptr<UIElement> BuildContent(float, float) override
        {
            ++builds;
            auto next = MakeRootWithChild(nullptr);
            if (replace)
                next->GetChildren().front()->SetName("replacement");
            return next;
        }

        void UpdateContent(UIElement& root, float, float) override
        {
            ++updates;
            if (replace)
                MarkContentDirty();
            else
                root.GetChildren().front()->SetOpacity(0.5f);
        }

        bool replace = false;
        int builds = 0;
        int updates = 0;
    };

    DynamicPanel panel;
    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.RepaintAt(100, 100, 1, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();
    auto* original = root->FindByName("child");
    ASSERT_NE(original, nullptr);
    ASSERT_TRUE(panel.RepaintAt(100, 100, 2, snapshot));
    ASSERT_EQ(root->FindByName("child"), original);
    EXPECT_FLOAT_EQ(original->GetStyle().opacity, 0.5f);
    EXPECT_EQ(panel.GetVisualPanel()->GetLastFrameStats().paintPassCount, 1u);

    panel.replace = true;
    ASSERT_TRUE(panel.RepaintAt(100, 100, 3, snapshot));
    EXPECT_EQ(root->FindByName("child"), nullptr);
    ASSERT_NE(root->FindByName("replacement"), nullptr);
    EXPECT_FLOAT_EQ(root->FindByName("replacement")->GetLayoutRect().width, 40.0f);
    EXPECT_EQ(panel.builds, 2);
    EXPECT_EQ(panel.updates, 2);
    ASSERT_TRUE(panel.RepaintAt(120, 100, 4, snapshot));
    EXPECT_EQ(panel.builds, 3);
    EXPECT_EQ(panel.updates, 2);
}

TEST(PanelContentCacheTests, ObservationsOwnViewsAndNoticeRemovedDependencies)
{
    class Rows final : public Panel
    {
    public:
        void PrepareContent() override
        {
            for (const auto& name : names)
                ObserveContent(std::string_view(name));
        }

        std::unique_ptr<UIElement> BuildContent(float, float) override
        {
            ++builds;
            auto root = std::make_unique<UIElement>(UIElementType::Panel, "rows");
            for (const auto& name : names)
                root->AddChild(std::make_unique<UIElement>(UIElementType::Panel, name));
            return root;
        }

        std::vector<std::string> names{"one", "two"};
        int builds = 0;
    };

    Rows panel;
    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.RepaintAt(100, 100, 1, snapshot));
    ASSERT_TRUE(panel.RepaintAt(100, 100, 2, snapshot));
    EXPECT_EQ(panel.builds, 1);
    panel.names[0][0] = 'O';
    ASSERT_TRUE(panel.RepaintAt(100, 100, 3, snapshot));
    ASSERT_NE(panel.GetVisualPanel()->GetRoot()->FindByName("One"), nullptr);
    panel.names.pop_back();
    ASSERT_TRUE(panel.RepaintAt(100, 100, 4, snapshot));
    EXPECT_EQ(panel.GetVisualPanel()->GetRoot()->GetChildren().size(), 1u);
    ASSERT_TRUE(panel.RepaintAt(100, 100, 5, snapshot));
    EXPECT_EQ(panel.builds, 3);
}

TEST(PanelContentCacheTests, PanelsRetainContentByDefaultUntilDirtyOrResized)
{
    ContentCachePanel panel;
    UIDrawSnapshot first;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 1u, first));
    EXPECT_EQ(panel.buildCount, 1);

    UIDrawSnapshot second;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 2u, second));
    EXPECT_EQ(panel.buildCount, 1);

    panel.Touch();
    UIDrawSnapshot third;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 3u, third));
    EXPECT_EQ(panel.buildCount, 2);

    UIDrawSnapshot fourth;
    ASSERT_TRUE(panel.RepaintAt(120.0f, 100.0f, 4u, fourth));
    EXPECT_EQ(panel.buildCount, 3);
}

TEST(PanelContentCacheTests, PrepareContentRunsOnCachedFrames)
{
    ContentCachePanel panel;
    UIDrawSnapshot first;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 1u, first));
    EXPECT_EQ(panel.buildCount, 1);
    EXPECT_EQ(panel.prepareCount, 1);

    UIDrawSnapshot second;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 2u, second));
    EXPECT_EQ(panel.buildCount, 1);
    EXPECT_EQ(panel.prepareCount, 2);
}

TEST(PanelContentCacheTests, PrepareContentCanInvalidateContentForTheSameFrame)
{
    ContentCachePanel panel;
    UIDrawSnapshot first;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 1u, first));
    EXPECT_EQ(panel.buildCount, 1);

    panel.invalidateOnPrepare = true;
    UIDrawSnapshot second;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 2u, second));
    EXPECT_EQ(panel.prepareCount, 2);
    EXPECT_EQ(panel.buildCount, 2);

    panel.invalidateOnPrepare = false;
    UIDrawSnapshot third;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 3u, third));
    EXPECT_EQ(panel.buildCount, 2);
}

TEST(PanelContentCacheTests, FocusChangesRebuildContent)
{
    ContentCachePanel panel;
    UIDrawSnapshot first;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 1u, first));
    EXPECT_EQ(panel.buildCount, 1);

    panel.SetFocused(true);
    UIDrawSnapshot second;
    ASSERT_TRUE(panel.RepaintAt(100.0f, 100.0f, 2u, second));
    EXPECT_EQ(panel.buildCount, 2);
}
}
