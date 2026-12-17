#include "UI/Panels/DockArea.h"
#include "UI/Panels/DockWindow.h"
#include "UI/Panels/GUIView.h"
#include "UI/Panels/SplitView.h"

#include <gtest/gtest.h>

#include <cmath>
#include <memory>

namespace
{
using namespace NLS::UI;

TEST(DockViewTests, DockingCreatesSplitAndComputesRects)
{
    GUIView first("first", "First");
    GUIView second("second", "Second");
    GUIView third("third", "Third");

    DockWindow window("main");
    auto root = std::make_unique<DockArea>("root");
    DockArea* rootPointer = root.get();
    root->AddPane(first);
    window.SetRoot(std::move(root));
    window.SetRect({ 0.0f, 0.0f, 200.0f, 100.0f });

    ASSERT_TRUE(window.DockPane(second, DockDropZone::Left, rootPointer));
    auto* firstArea = window.FindAreaContaining(first);
    const auto* secondArea = window.FindAreaContaining(second);
    ASSERT_NE(firstArea, nullptr);
    ASSERT_NE(secondArea, nullptr);
    EXPECT_FLOAT_EQ(secondArea->GetRect().width, 100.0f);
    EXPECT_FLOAT_EQ(firstArea->GetRect().x, 100.0f);

    ASSERT_TRUE(window.DockPane(third, DockDropZone::Bottom, firstArea));
    const auto* thirdArea = window.FindAreaContaining(third);
    ASSERT_NE(thirdArea, nullptr);
    EXPECT_GT(thirdArea->GetRect().y, 0.0f);
    EXPECT_TRUE(window.RemovePane(second));
    EXPECT_EQ(window.GetPaneCount(), 2u);
}

TEST(DockViewTests, TabsShareALeafAndSplittingKeepsTheGroup)
{
    GUIView first("first", "First");
    GUIView second("second", "Second");
    GUIView third("third", "Third");

    DockWindow window("main");
    auto root = std::make_unique<DockArea>("root");
    DockArea* rootPointer = root.get();
    root->AddPane(first);
    root->AddPane(second);
    ASSERT_TRUE(root->Select(1u));
    window.SetRoot(std::move(root));
    window.SetRect({ 0.0f, 0.0f, 200.0f, 100.0f });

    ASSERT_TRUE(window.DockPane(third, DockDropZone::Left, rootPointer));
    const auto* group = window.FindAreaContaining(first);
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->GetPaneCount(), 2u);
    EXPECT_EQ(group->GetSelectedIndex(), 1u);
    EXPECT_FLOAT_EQ(group->GetRect().width, 100.0f);
    const auto* thirdArea = window.FindAreaContaining(third);
    ASSERT_NE(thirdArea, nullptr);
    EXPECT_FLOAT_EQ(thirdArea->GetRect().width, 100.0f);
}

TEST(DockViewTests, SplitterDragMovesTheBoundaryAndHonorsMinSize)
{
    GUIView first("first", "First");
    GUIView second("second", "Second");

    DockWindow window("main");
    auto root = std::make_unique<SplitView>(DockSplitOrientation::Horizontal);
    auto left = std::make_unique<DockArea>("left");
    auto right = std::make_unique<DockArea>("right");
    left->AddPane(first);
    right->AddPane(second);
    root->AddChild(std::move(left), 0u, 1.0f);
    root->AddChild(std::move(right), 1u, 1.0f);
    auto* split = root.get();
    window.SetRoot(std::move(root));
    window.SetRect({ 0.0f, 0.0f, 300.0f, 100.0f });

    ASSERT_FLOAT_EQ(window.FindAreaContaining(first)->GetRect().width, 150.0f);
    ASSERT_TRUE(split->BeginSplitterDrag({ 150.0f, 50.0f }, 1u));
    EXPECT_TRUE(split->IsSplitterDragging());
    ASSERT_TRUE(split->UpdateSplitterDrag({ 170.0f, 50.0f }));
    EXPECT_FLOAT_EQ(window.FindAreaContaining(first)->GetRect().width, 170.0f);
    EXPECT_FLOAT_EQ(window.FindAreaContaining(second)->GetRect().width, 130.0f);

    // The left pane's dock minimum is 100 points; dragging beyond it stops there and the
    // neighbour takes the rest.
    ASSERT_TRUE(split->UpdateSplitterDrag({ 0.0f, 50.0f }));
    EXPECT_FLOAT_EQ(window.FindAreaContaining(first)->GetRect().width, 100.0f);
    EXPECT_FLOAT_EQ(window.FindAreaContaining(second)->GetRect().width, 200.0f);
    EXPECT_TRUE(split->EndSplitterDrag());
    EXPECT_FALSE(split->IsSplitterDragging());
}

TEST(DockViewTests, SplitterHoverReportsTheResizeCursor)
{
    GUIView first("first", "First");
    GUIView second("second", "Second");

    DockWindow window("main");
    auto root = std::make_unique<SplitView>(DockSplitOrientation::Horizontal);
    auto left = std::make_unique<DockArea>("left");
    auto right = std::make_unique<DockArea>("right");
    left->AddPane(first);
    right->AddPane(second);
    root->AddChild(std::move(left), 0u, 1.0f);
    root->AddChild(std::move(right), 1u, 1.0f);
    window.SetRoot(std::move(root));
    window.SetRect({0.0f, 0.0f, 300.0f, 100.0f});

    UICursor seen = UICursor::Default;
    window.SetCursorChangedCallback([&seen](UICursor cursor)
                                    { seen = cursor; });
    UIInputEvent move;
    move.type = UIEventType::PointerMove;
    move.position = {150.0f, 50.0f};
    EXPECT_TRUE(window.Dispatch(move));
    EXPECT_EQ(seen, UICursor::ResizeHorizontal);

    // Moving off the splitter into a pane restores the default cursor instead of leaving
    // the resize cursor stuck (pane input never learns the splitter claimed it).
    move.position = {50.0f, 50.0f};
    (void)window.Dispatch(move);
    EXPECT_EQ(seen, UICursor::Default);
}

TEST(DockViewTests, SplitterHoverCursorRestoresAfterDragCancel)
{
    GUIView first("first", "First");
    GUIView second("second", "Second");

    DockWindow window("main");
    auto root = std::make_unique<SplitView>(DockSplitOrientation::Horizontal);
    auto left = std::make_unique<DockArea>("left");
    auto right = std::make_unique<DockArea>("right");
    left->AddPane(first);
    right->AddPane(second);
    root->AddChild(std::move(left), 0u, 1.0f);
    root->AddChild(std::move(right), 1u, 1.0f);
    auto* split = root.get();
    window.SetRoot(std::move(root));
    window.SetRect({0.0f, 0.0f, 300.0f, 100.0f});

    UICursor seen = UICursor::Default;
    window.SetCursorChangedCallback([&seen](UICursor cursor)
                                    { seen = cursor; });
    ASSERT_TRUE(split->BeginSplitterDrag({150.0f, 50.0f}, 1u));
    EXPECT_EQ(seen, UICursor::ResizeHorizontal);
    split->CancelSplitterDrag();
    EXPECT_EQ(seen, UICursor::Default);
}

TEST(DockViewTests, WindowHoverEvalAppliesAndReleasesSplitterCursor)
{
    GUIView first("first", "First");
    GUIView second("second", "Second");
    GUIView third("third", "Third");

    DockWindow window("main");
    auto root = std::make_unique<SplitView>(DockSplitOrientation::Horizontal);
    auto left = std::make_unique<DockArea>("left");
    auto inner = std::make_unique<SplitView>(DockSplitOrientation::Vertical);
    auto top = std::make_unique<DockArea>("top");
    auto bottom = std::make_unique<DockArea>("bottom");
    left->AddPane(first);
    top->AddPane(second);
    bottom->AddPane(third);
    inner->AddChild(std::move(top), 0u, 1.0f);
    inner->AddChild(std::move(bottom), 1u, 1.0f);
    root->AddChild(std::move(left), 0u, 1.0f);
    root->AddChild(std::move(inner), 1u, 1.0f);
    window.SetRoot(std::move(root));
    window.SetRect({0.0f, 0.0f, 300.0f, 100.0f});

    UICursor seen = UICursor::Default;
    window.SetCursorChangedCallback([&seen](UICursor cursor)
                                    { seen = cursor; });

    // The inner vertical split boundary (y=50 inside the right half) reports vertical resize.
    window.UpdateSplitterCursorHover({225.0f, 50.0f});
    EXPECT_EQ(seen, UICursor::ResizeVertical);
    // Moving into the pane releases it.
    window.UpdateSplitterCursorHover({225.0f, 25.0f});
    EXPECT_EQ(seen, UICursor::Default);
    // The outer horizontal boundary still reports through the same evaluation.
    window.UpdateSplitterCursorHover({150.0f, 50.0f});
    EXPECT_EQ(seen, UICursor::ResizeHorizontal);
    window.UpdateSplitterCursorHover({0.0f, 0.0f});
    EXPECT_EQ(seen, UICursor::Default);
}

TEST(DockViewTests, SplitterHoverCursorRestoresAfterFastJumpAcrossBranches)
{
    GUIView first("first", "First");
    GUIView second("second", "Second");
    GUIView third("third", "Third");

    DockWindow window("main");
    auto root = std::make_unique<SplitView>(DockSplitOrientation::Horizontal);
    auto left = std::make_unique<DockArea>("left");
    auto inner = std::make_unique<SplitView>(DockSplitOrientation::Vertical);
    auto top = std::make_unique<DockArea>("top");
    auto bottom = std::make_unique<DockArea>("bottom");
    left->AddPane(first);
    top->AddPane(second);
    bottom->AddPane(third);
    inner->AddChild(std::move(top), 0u, 1.0f);
    inner->AddChild(std::move(bottom), 1u, 1.0f);
    root->AddChild(std::move(left), 0u, 1.0f);
    root->AddChild(std::move(inner), 1u, 1.0f);
    window.SetRoot(std::move(root));
    window.SetRect({ 0.0f, 0.0f, 300.0f, 100.0f });

    UICursor seen = UICursor::Default;
    window.SetCursorChangedCallback([&seen](UICursor cursor) { seen = cursor; });
    UIInputEvent move;
    move.type = UIEventType::PointerMove;
    // Land on the inner boundary, then jump straight across branches past every
    // intermediate miss move a slow drag would have delivered.
    move.position = { 225.0f, 50.0f };
    EXPECT_TRUE(window.Dispatch(move));
    EXPECT_EQ(seen, UICursor::ResizeVertical);
    move.position = { 25.0f, 25.0f };
    (void)window.Dispatch(move);
    EXPECT_EQ(seen, UICursor::Default);
    // The per-frame hover evaluation releases a claim left by a drag that ended
    // without a following miss move through the owning split view.
    UIInputEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 150.0f, 50.0f };
    down.pointerId = 1u;
    EXPECT_TRUE(window.Dispatch(down));
    EXPECT_EQ(seen, UICursor::ResizeHorizontal);
    UIInputEvent up;
    up.type = UIEventType::PointerUp;
    up.position = { 25.0f, 25.0f };
    up.pointerId = 1u;
    EXPECT_TRUE(window.Dispatch(up));
    window.UpdateSplitterCursorHover({ 25.0f, 25.0f });
    EXPECT_EQ(seen, UICursor::Default);
}

TEST(DockViewTests, FloatingDockBuildsTabStripHeader)
{
    GUIView hierarchy("Hierarchy", "Hierarchy");

    DockWindow window("float/Hierarchy", false);
    window.SetFloatingBorder(true);
    auto area = std::make_unique<DockArea>("float/Hierarchy/root");
    area->SetTabStripVisible(true);
    area->SetTabHeight(24.0f);
    area->AddPane(hierarchy);
    window.SetRoot(std::move(area));
    window.SetRect({830.0f, 98.0f, 900.0f, 1319.0f});

    UIDrawSnapshot snapshot;
    snapshot.frameId = 1u;
    ASSERT_TRUE(window.BuildFrame(snapshot, 1u));
    bool hasHeaderQuad = false;
    for (const auto& vertex : snapshot.vertices)
        if (std::abs(vertex.color[0] - 0.145f) < 0.001f && vertex.position[1] < 200.0f)
            hasHeaderQuad = true;
    EXPECT_TRUE(hasHeaderQuad);
    bool hasTabText = false;
    for (const auto& run : snapshot.textRuns)
        if (run.text == "Hierarchy")
            hasTabText = true;
    EXPECT_TRUE(hasTabText);
}

TEST(DockViewTests, SplitterLayoutRoundsToTheDevicePixelGrid)
{
    GUIView first("first", "First");
    GUIView second("second", "Second");

    DockWindow window("main");
    auto root = std::make_unique<SplitView>(DockSplitOrientation::Horizontal);
    auto left = std::make_unique<DockArea>("left");
    auto right = std::make_unique<DockArea>("right");
    left->AddPane(first);
    right->AddPane(second);
    root->AddChild(std::move(left), 0u, 1.0f);
    root->AddChild(std::move(right), 1u, 1.0f);
    window.SetRoot(std::move(root));
    window.SetDPI(2.0f);
    window.SetRect({ 0.0f, 0.0f, 301.0f, 100.0f });

    const float width = window.FindAreaContaining(first)->GetRect().width;
    EXPECT_FLOAT_EQ(std::round(width * 2.0f) / 2.0f, width);
}

TEST(DockViewTests, SplittingIntoTheSameOrientationAddsASibling)
{
    GUIView first("first", "First");
    GUIView second("second", "Second");
    GUIView third("third", "Third");

    DockWindow window("main");
    auto root = std::make_unique<SplitView>(DockSplitOrientation::Horizontal);
    auto left = std::make_unique<DockArea>("left");
    auto right = std::make_unique<DockArea>("right");
    left->AddPane(first);
    right->AddPane(second);
    auto* rightPointer = right.get();
    root->AddChild(std::move(left), 0u, 1.0f);
    root->AddChild(std::move(right), 1u, 1.0f);
    window.SetRoot(std::move(root));
    window.SetRect({ 0.0f, 0.0f, 300.0f, 100.0f });

    ASSERT_TRUE(window.DockPane(third, DockDropZone::Right, rightPointer));
    auto* split = dynamic_cast<SplitView*>(window.GetRoot());
    ASSERT_NE(split, nullptr);
    EXPECT_EQ(split->GetChildCount(), 3u);
    EXPECT_EQ(split->GetOrientation(), DockSplitOrientation::Horizontal);
}
} // namespace
