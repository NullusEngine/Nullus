#include "UI/Controls/SplitContainer.h"
#include "UI/Rendering/UiPaintContext.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(SplitContainerTests, HorizontalSplitLaysPanesByRatio)
{
    SplitContainer split("split");
    UILayoutParams layout;
    layout.size = { 200.0f, 100.0f };
    split.SetLayout(layout);
    split.SetRatio(0.3f);
    split.LayoutWith({ 200.0f, 100.0f });

    ASSERT_NE(split.GetFirstPane(), nullptr);
    ASSERT_NE(split.GetSecondPane(), nullptr);
    EXPECT_NEAR(split.GetFirstPane()->GetLayoutRect().width, 58.0f, 2.0f);
    EXPECT_NEAR(split.GetSecondPane()->GetLayoutRect().x, 60.0f, 2.0f);
    EXPECT_FLOAT_EQ(split.GetFirstPane()->GetLayoutRect().height, 100.0f);
}

TEST(SplitContainerTests, VerticalSplitAndDividerPaint)
{
    SplitContainer split("split");
    split.SetOrientation(UISplitOrientation::Vertical);
    UILayoutParams layout;
    layout.size = { 100.0f, 200.0f };
    split.SetLayout(layout);
    split.LayoutWith({ 100.0f, 200.0f });
    EXPECT_NEAR(split.GetFirstPane()->GetLayoutRect().height, 98.0f, 2.0f);
    EXPECT_NEAR(split.GetSecondPane()->GetLayoutRect().y, 100.0f, 2.0f);

    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);
    split.OnPaint(context);
    EXPECT_EQ(snapshot.vertices.size(), 4u);
}

TEST(SplitContainerTests, RatioIsClamped)
{
    SplitContainer split("split");
    split.SetRatio(0.01f);
    EXPECT_FLOAT_EQ(split.GetRatio(), 0.1f);
    split.SetRatio(2.0f);
    EXPECT_FLOAT_EQ(split.GetRatio(), 0.9f);
}
}

TEST(SplitContainerTests, DividerDragUpdatesRatio)
{
    SplitContainer split("split");
    UILayoutParams layout;
    layout.size = { 200.0f, 100.0f };
    split.SetLayout(layout);
    split.LayoutWith({ 200.0f, 100.0f });

    EXPECT_TRUE(split.IsOverDivider({ 100.0f, 50.0f }));

    UIEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 100.0f, 50.0f };
    split.OnDefaultAction(down);
    EXPECT_TRUE(split.IsDragging());
    EXPECT_TRUE(down.consumed);

    UIEvent move;
    move.type = UIEventType::PointerMove;
    move.position = { 160.0f, 50.0f };
    split.OnDefaultAction(move);
    EXPECT_FLOAT_EQ(split.GetRatio(), 0.8f);

    UIEvent up;
    up.type = UIEventType::PointerUp;
    split.OnDefaultAction(up);
    EXPECT_FALSE(split.IsDragging());
}

TEST(SplitContainerTests, SplitterLineTakesTheStyleColourIncludingAlpha)
{
    using namespace NLS::UI;
    SplitContainer split("split");
    auto style = split.GetStyle();
    style.color = { 0.2f, 0.3f, 0.4f, 0.5f };
    split.SetStyle(style);
    UILayoutParams layout;
    layout.size = { 200.0f, 100.0f };
    split.SetLayout(layout);
    split.LayoutWith({ 200.0f, 100.0f });

    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);
    split.OnPaint(context);
    ASSERT_EQ(snapshot.vertices.size(), 4u);
    EXPECT_NEAR(snapshot.vertices[0].color[0], 0.2f, 0.01f);
    EXPECT_NEAR(snapshot.vertices[0].color[3], 0.5f, 0.01f);
    EXPECT_NEAR(snapshot.vertices[0].position[0], 99.0f, 0.1f);
    EXPECT_NEAR(snapshot.vertices[0].position[1], 0.0f, 0.1f);
}
