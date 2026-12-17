#include "UI/Controls/Button.h"
#include "UI/Core/UIElement.h"
#include "UI/Layout/UICommon.h"
#include "UI/Panels/DockArea.h"
#include "IMGUI/GUI.h"
#include "IMGUI/GUIStyle.h"
#include "IMGUI/IMGUIContainer.h"
#include "UI/Panels/GUIView.h"
#include "UI/Panels/GUIView.h"

#include <gtest/gtest.h>

#include <memory>

namespace
{
using namespace NLS::UI;

std::unique_ptr<UIElement> BuildButton(std::string name, bool* clicked)
{
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Vertical;
    root->SetLayout(rootLayout);

    auto button = std::make_unique<Button>(std::move(name));
    UILayoutParams buttonLayout;
    buttonLayout.size = { 100.0f, 40.0f };
    button->SetLayout(buttonLayout);
    if (clicked != nullptr)
    {
        button->AddEventListener(UIEventType::Click, [clicked](UIEvent&) { *clicked = true; });
    }
    root->AddChild(std::move(button));
    return root;
}

TEST(GUIViewTests, TwoViewsKeepIndependentFocusAndClicks)
{
    bool clickedA = false;
    bool clickedB = false;
    GUIView viewA("A");
    GUIView viewB("B");
    viewA.SetRect({ 0.0f, 0.0f, 100.0f, 40.0f });
    viewB.SetRect({ 100.0f, 0.0f, 100.0f, 40.0f });
    viewA.SetRoot(BuildButton("buttonA", &clickedA));
    viewB.SetRoot(BuildButton("buttonB", &clickedB));

    UIDrawSnapshot snapshotA;
    UIDrawSnapshot snapshotB;
    ASSERT_TRUE(viewA.BuildFrame(snapshotA, 1u));
    ASSERT_TRUE(viewB.BuildFrame(snapshotB, 1u));

    UIInputEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 50.0f, 20.0f };
    down.pointerId = 1u;
    ASSERT_TRUE(viewA.Dispatch(down));
    EXPECT_TRUE(viewA.GetInputRouter().GetFocusedElement() != nullptr);
    EXPECT_TRUE(viewB.GetInputRouter().GetFocusedElement() == nullptr);

    UIInputEvent up = down;
    up.type = UIEventType::PointerUp;
    ASSERT_TRUE(viewA.Dispatch(up));
    EXPECT_TRUE(clickedA);
    EXPECT_FALSE(clickedB);
}

TEST(GUIViewTests, DispatchOutsideTheViewIsIgnored)
{
    bool clicked = false;
    GUIView view("A");
    view.SetRect({ 10.0f, 10.0f, 100.0f, 40.0f });
    view.SetRoot(BuildButton("button", &clicked));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(view.BuildFrame(snapshot, 1u));

    UIInputEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 0.0f, 0.0f };
    EXPECT_FALSE(view.Dispatch(down));

    down.position = { 60.0f, 30.0f };
    EXPECT_TRUE(view.Dispatch(down));
}

TEST(DockAreaTests, ComposingAPaneOffsetsOnlyItsOwnGeometryAndPreservesTheBackend)
{
    DockArea area("offset");
    area.SetTabStripVisible(false);
    area.SetRect({37.0f, 21.0f, 100.0f, 40.0f});
    auto view = std::make_unique<GUIView>("pane");
    auto root = BuildButton("action", nullptr);
    auto layout = root->GetLayout();
    layout.clipChildren = true;
    root->SetLayout(layout);
    root->SetBackgroundColor({0.2f, 0.4f, 0.8f, 1.0f});
    view->SetRoot(std::move(root));
    area.AddPane(std::move(view));

    UIDrawSnapshot output;
    output.AddQuad(3, 5, 11, 13, {1, 1, 1, 1}, UIClipIndexNone, 0u, 0u);
    const auto vertexBase = output.vertices.size();
    const auto indexBase = output.indices.size();
    const auto batchBase = output.batches.size();
    ASSERT_TRUE(area.BuildFrame(output, 1u));
    const auto& pane = area.GetSelected()->GetBackend().GetSnapshot();
    ASSERT_FALSE(pane.vertices.empty());
    ASSERT_FALSE(pane.batches.empty());
    ASSERT_EQ(output.vertices.size(), vertexBase + pane.vertices.size());
    ASSERT_EQ(output.indices.size(), indexBase + pane.indices.size());
    ASSERT_EQ(output.batches.size(), batchBase + pane.batches.size());
    EXPECT_FLOAT_EQ(output.vertices.front().position[0], 3);
    EXPECT_FLOAT_EQ(output.vertices.front().position[1], 5);
    EXPECT_FLOAT_EQ(output.vertices[vertexBase].position[0], pane.vertices.front().position[0] + 37);
    EXPECT_FLOAT_EQ(output.vertices[vertexBase].position[1], pane.vertices.front().position[1] + 21);
    EXPECT_EQ(output.batches[batchBase].firstVertex, vertexBase + pane.batches.front().firstVertex);
    EXPECT_EQ(output.batches[batchBase].firstIndex, indexBase + pane.batches.front().firstIndex);
    ASSERT_FALSE(pane.clips.empty());
    ASSERT_EQ(output.clips.size(), pane.clips.size());
    EXPECT_FLOAT_EQ(output.clips.front().left, pane.clips.front().left + 37);
    EXPECT_FLOAT_EQ(output.clips.front().top, pane.clips.front().top + 21);
}

TEST(DockAreaTests, OnlyTheSelectedPaneReceivesInputAndFrames)
{
    bool clickedA = false;
    bool clickedB = false;
    DockArea area("dock");
    area.SetRect({ 10.0f, 10.0f, 100.0f, 40.0f });

    auto paneA = std::make_unique<GUIView>("A", "A");
    auto paneB = std::make_unique<GUIView>("B", "B");
    paneA->SetRoot(BuildButton("buttonA", &clickedA));
    paneB->SetRoot(BuildButton("buttonB", &clickedB));
    area.AddPane(std::move(paneA));
    area.AddPane(std::move(paneB));
    ASSERT_TRUE(area.Select(1u));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(area.BuildFrame(snapshot, 1u));

    UIInputEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 60.0f, 30.0f };
    ASSERT_TRUE(area.Dispatch(down));
    UIInputEvent up = down;
    up.type = UIEventType::PointerUp;
    ASSERT_TRUE(area.Dispatch(up));

    EXPECT_TRUE(clickedB);
    EXPECT_FALSE(clickedA);
    EXPECT_EQ(area.GetSelected()->GetIdentity(), "B");
    EXPECT_EQ(area.GetSelected()->GetInputRouter().GetFocusedElement() != nullptr, true);
}
}
