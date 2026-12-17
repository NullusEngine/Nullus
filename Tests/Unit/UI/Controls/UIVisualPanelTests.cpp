#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"

#include <gtest/gtest.h>

// The panel end to end: a tree goes in, the panel lays it out through Yoga and produces the snapshot the
// renderer consumes.
//
// This is the test that makes the engine adoption real rather than nominal. Before it, YogaLayoutEngine
// existed and passed its own tests while VisualPanel still resolved the tree with its own arithmetic -- the
// engine was unused infrastructure, and a panel and a document would have placed the same elements in
// different boxes.

namespace NLS::UI
{
namespace
{
    std::unique_ptr<UIElement> BuildColumn(std::unique_ptr<UIElement> first, std::unique_ptr<UIElement> second)
    {
        UILayoutParams layout;
        layout.mode = UILayoutMode::Stack;
        layout.direction = UIStackDirection::Vertical;
        layout.spacing = 4.0f;

        auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
        root->SetLayout(layout);

        UIStyle background = root->GetStyle();
        background.backgroundColor = { 0.10f, 0.10f, 0.12f, 1.0f };
        root->SetStyle(background);

        root->AddChild(std::move(first));
        root->AddChild(std::move(second));
        return root;
    }

    std::unique_ptr<UIElement> BuildLeaf(const float height, const char* name)
    {
        auto leaf = std::make_unique<UIElement>(UIElementType::Panel, name);
        UILayoutParams layout;
        layout.size.y = height;
        leaf->SetLayout(layout);

        UIStyle style = leaf->GetStyle();
        style.backgroundColor = { 0.30f, 0.30f, 0.34f, 1.0f };
        leaf->SetStyle(style);
        return leaf;
    }
}

TEST(VisualPanelTests, ThePanelLaysItsTreeOutThroughTheEngine)
{
    // The panel's geometry has to come from Yoga now. If it still called the element's own resolver this test
    // would pass for the stack case and silently disagree with the document path in every other case, so what
    // is asserted is the box the engine writes back, not merely that a frame was produced.
    auto root = BuildColumn(BuildLeaf(20.0f, "a"), BuildLeaf(30.0f, "b"));
    auto* rootRaw = root.get();

    VisualPanel panel;
    panel.SetRoot(std::move(root));

    PanelSettings settings;
    settings.width = 120.0f;
    settings.height = 100.0f;
    settings.dpiScale = 1.0f;
    panel.SetSettings(settings);

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    const auto& children = rootRaw->GetChildren();
    ASSERT_EQ(children.size(), 2u);

    // The engine resolved these before the panel applied them; the panel's job was only to ask.
    EXPECT_FLOAT_EQ(children[0]->GetLayoutRect().y, 0.0f);
    EXPECT_FLOAT_EQ(children[0]->GetLayoutRect().height, 20.0f);
    EXPECT_FLOAT_EQ(children[1]->GetLayoutRect().y, 24.0f);
    EXPECT_FLOAT_EQ(children[1]->GetLayoutRect().height, 30.0f);
}

TEST(VisualPanelTests, AFrameWithNoSurfaceIsRefused)
{
    // A window reports a few pixels on the frame it opens. A panel that laid a tree out in that sliver would
    // paint something nobody can see, so it reports the frame as not built rather than producing it.
    auto root = BuildColumn(BuildLeaf(20.0f, "a"), BuildLeaf(30.0f, "b"));

    VisualPanel panel;
    panel.SetRoot(std::move(root));

    PanelSettings settings;
    settings.width = 0.0f;
    settings.height = 0.0f;
    panel.SetSettings(settings);

    UIDrawSnapshot snapshot;
    EXPECT_FALSE(panel.BuildFrame(snapshot));
}

TEST(VisualPanelTests, ASecondFrameAtTheSameSurfaceKeepsTheGeometry)
{
    auto root = BuildColumn(BuildLeaf(20.0f, "a"), BuildLeaf(30.0f, "b"));
    auto* rootRaw = root.get();

    VisualPanel panel;
    panel.SetRoot(std::move(root));

    PanelSettings settings;
    settings.width = 120.0f;
    settings.height = 100.0f;
    panel.SetSettings(settings);

    UIDrawSnapshot first;
    ASSERT_TRUE(panel.BuildFrame(first));

    const float heightBefore = rootRaw->GetChildren()[1]->GetLayoutRect().height;

    UIDrawSnapshot second;
    ASSERT_TRUE(panel.BuildFrame(second));

    EXPECT_FLOAT_EQ(rootRaw->GetChildren()[1]->GetLayoutRect().height, heightBefore);
}

TEST(VisualPanelTests, ANewTreeIsLaidOutEvenAtTheSameSurfaceSize)
{
    // A host that swaps the tree -- a different document, a different panel content -- must get real geometry
    // on the next frame. A panel that only laid out when its surface changed would paint the new tree at the
    // old tree's rectangles.
    VisualPanel panel;

    PanelSettings settings;
    settings.width = 120.0f;
    settings.height = 100.0f;
    panel.SetSettings(settings);

    UIDrawSnapshot first;
    panel.SetRoot(BuildColumn(BuildLeaf(20.0f, "a"), BuildLeaf(30.0f, "b")));
    ASSERT_TRUE(panel.BuildFrame(first));

    auto replacement = BuildColumn(BuildLeaf(20.0f, "c"), BuildLeaf(50.0f, "d"));
    panel.SetRoot(std::move(replacement));

    UIDrawSnapshot second;
    ASSERT_TRUE(panel.BuildFrame(second));

    // The pointer has to be read back from the panel: reconciling consumes the new tree, so a pointer taken
    // before SetRoot named an element that no longer exists. What the test is about is the height, and the
    // panel's own tree is where the surviving element lives.
    ASSERT_NE(panel.GetRoot(), nullptr);
    ASSERT_GE(panel.GetRoot()->GetChildren().size(), 2u);
    EXPECT_FLOAT_EQ(panel.GetRoot()->GetChildren()[1]->GetLayoutRect().height, 50.0f);
}

TEST(VisualPanelTests, TheSnapshotReportsTheSurfaceItWasBuiltFor)
{
    auto root = BuildColumn(BuildLeaf(20.0f, "a"), BuildLeaf(30.0f, "b"));

    VisualPanel panel;
    panel.SetRoot(std::move(root));

    PanelSettings settings;
    settings.width = 120.0f;
    settings.height = 100.0f;
    settings.frameId = 7u;
    panel.SetSettings(settings);

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    // The renderer sizes its buffers from these, so a snapshot that reported the wrong surface draws at the
    // wrong scale.
    EXPECT_FLOAT_EQ(snapshot.viewportWidth, 120.0f);
    EXPECT_FLOAT_EQ(snapshot.viewportHeight, 100.0f);
}

TEST(VisualPanelTests, ThePanelOwnsATreeThatResolvesHandlesAcrossFrames)
{
    // This is what the tree is for. A panel that only held a root pointer would destroy every element on the
    // next SetRoot, and a caller that kept a handle to the row the user selected would have to re-find it by
    // index -- which is exactly the bookkeeping VisualElementHandle removes.
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->SetIdentity(1u);
    auto* first = &root->AddChild(std::make_unique<UIElement>(UIElementType::Panel, "row"));
    first->SetIdentity(11u);

    VisualPanel panel;
    panel.SetRoot(std::move(root));

    const auto handle = panel.GetTree().MakeHandle(*panel.GetTree().FindByIdentity(11u));
    ASSERT_TRUE(handle.IsValid());
    ASSERT_EQ(handle.Resolve(), first);

    // The frame runs on the same tree, so the handle still refers to the same row.
    PanelSettings settings;
    settings.width = 120.0f;
    settings.height = 100.0f;
    panel.SetSettings(settings);

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));
    EXPECT_EQ(handle.Resolve(), first);
}

TEST(VisualPanelTests, AHandleSurvivesThePanelBeingHandedAReplacementTree)
{
    // A panel handed a rebuilt tree keeps the rows whose identities it rebuilt. That is the difference from
    // replacing the tree outright: the old row object survives when its identity survives, so a selection kept
    // as a handle still refers to the same object rather than to a new one that happens to share its identity.
    auto firstTree = std::make_unique<UIElement>(UIElementType::Panel, "root");
    firstTree->SetIdentity(1u);
    auto* oldRow = &firstTree->AddChild(std::make_unique<UIElement>(UIElementType::Panel, "row"));
    oldRow->SetIdentity(11u);

    VisualPanel panel;
    panel.SetRoot(std::move(firstTree));

    const auto selected = panel.GetTree().MakeHandle(*panel.GetTree().FindByIdentity(11u));
    ASSERT_TRUE(selected.IsValid());
    ASSERT_EQ(selected.Resolve(), oldRow);

    auto secondTree = std::make_unique<UIElement>(UIElementType::Panel, "root");
    secondTree->SetIdentity(1u);
    auto rebuiltRow = std::make_unique<UIElement>(UIElementType::Panel, "row");
    rebuiltRow->SetIdentity(11u);
    secondTree->AddChild(std::move(rebuiltRow));
    panel.SetRoot(std::move(secondTree));

    // Reused, not replaced: same object, same handle, same identity.
    EXPECT_EQ(selected.Resolve(), oldRow);
    EXPECT_EQ(selected.Resolve()->GetIdentity(), 11u);
}

TEST(VisualPanelTests, AHandleToARowThatWentAwayResolvesToNothing)
{
    // The other side of reuse: a row the rebuild did not produce is gone, and a handle to it must not resolve
    // to whatever was allocated in its place.
    auto firstTree = std::make_unique<UIElement>(UIElementType::Panel, "root");
    firstTree->SetIdentity(1u);
    auto* doomed = &firstTree->AddChild(std::make_unique<UIElement>(UIElementType::Panel, "row"));
    doomed->SetIdentity(11u);

    VisualPanel panel;
    panel.SetRoot(std::move(firstTree));

    const auto selected = panel.GetTree().MakeHandle(*panel.GetTree().FindByIdentity(11u));
    ASSERT_TRUE(selected.IsValid());

    auto secondTree = std::make_unique<UIElement>(UIElementType::Panel, "root");
    secondTree->SetIdentity(1u);
    auto* other = &secondTree->AddChild(std::make_unique<UIElement>(UIElementType::Panel, "row"));
    other->SetIdentity(12u);
    panel.SetRoot(std::move(secondTree));

    EXPECT_EQ(selected.Resolve(), nullptr);
    EXPECT_NE(panel.GetTree().FindByIdentity(12u), nullptr);
    (void)other;
}

TEST(VisualPanelTests, TreeMutationEntrypointsRefreshIdentityHandles)
{
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->SetIdentity(1u);
    VisualPanel panel;
    panel.SetRoot(std::move(root));

    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    child->SetIdentity(11u);
    auto& attached = panel.GetTree().AddChild(*panel.GetRoot(), std::move(child));
    EXPECT_EQ(panel.GetTree().FindByIdentity(11u), &attached);
    const auto handle = panel.GetTree().MakeHandle(attached);
    ASSERT_TRUE(handle.IsValid());

    auto removed = panel.GetTree().RemoveChild(*panel.GetRoot(), attached);
    ASSERT_NE(removed, nullptr);
    EXPECT_EQ(panel.GetTree().FindByIdentity(11u), nullptr);
    EXPECT_EQ(handle.Resolve(), nullptr);
}

TEST(VisualPanelTests, TheTreeIsEmptyUntilARootIsSet)
{
    // A panel is created before its host has content for it. Asking for its root and tree must be safe in that
    // window, because every host does it that way.
    VisualPanel panel;
    EXPECT_EQ(panel.GetRoot(), nullptr);
    EXPECT_TRUE(panel.GetTree().IsEmpty());
    EXPECT_EQ(panel.GetTree().GetElementCount(), 0u);
}
} // namespace NLS::UI
