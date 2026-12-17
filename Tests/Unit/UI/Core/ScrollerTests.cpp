#include "UI/Controls/BaseSlider.h"
#include "UI/Controls/Scroller.h"
#include "UI/Rendering/UiPaintContext.h"

#include <gtest/gtest.h>

#include <algorithm>

namespace
{
using namespace NLS::UI;

TEST(BaseSliderTests, RangeClampsAndNormalizes)
{
    BaseSlider<float> slider("slider");
    slider.SetRange(0.0f, 10.0f);
    slider.SetSliderValue(-2.0f);
    EXPECT_FLOAT_EQ(slider.GetSliderValue(), 0.0f);
    slider.SetSliderValue(12.0f);
    EXPECT_FLOAT_EQ(slider.GetSliderValue(), 10.0f);
    slider.SetSliderValue(5.0f);
    EXPECT_FLOAT_EQ(slider.GetNormalizedValue(), 0.5f);
    EXPECT_EQ(slider.GetDirection(), UISliderDirection::Horizontal);
    slider.SetDirection(UISliderDirection::Vertical);
    EXPECT_EQ(slider.GetDirection(), UISliderDirection::Vertical);
}

TEST(ScrollerTests, ValueClampsNotifiesAndPaintsThumb)
{
    Scroller scroller("scroll");
    float reported = -1.0f;
    scroller.OnValueChanged = [&reported](float value) { reported = value; };
    scroller.SetFieldValue(1.4f);
    EXPECT_FLOAT_EQ(scroller.GetValue(), 1.0f);
    EXPECT_FLOAT_EQ(reported, 1.0f);
    scroller.SetFieldValue(-0.2f);
    EXPECT_FLOAT_EQ(scroller.GetValue(), 0.0f);

    UILayoutParams layout;
    layout.size = { 16.0f, 120.0f };
    scroller.SetLayout(layout);
    scroller.LayoutWith({ 16.0f, 120.0f });
    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);
    scroller.OnPaint(context);
    EXPECT_GE(snapshot.vertices.size(), 8u);
}

TEST(ScrollerTests, ThumbMatchesTheScrollerGeometry)
{
    // The UI Toolkit default: a 13px strip with a near-transparent groove, 16px end
    // buttons, and a 12px thumb between them. A quarter page at value 0.5 in a 120px strip
    // travels 88px, so the 22px thumb spans y 49..71 with its fill inset by the 1px border.
    Scroller scroller("scroll");
    scroller.SetPageSize(0.25f);
    scroller.SetFieldValue(0.5f);

    UILayoutParams layout;
    layout.size = { 13.0f, 120.0f };
    scroller.SetLayout(layout);
    scroller.LayoutWith({ 13.0f, 120.0f });
    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);
    scroller.OnPaint(context);

    ASSERT_GE(snapshot.batches.size(), 5u);
    const auto& groove = snapshot.batches.front();
    ASSERT_EQ(groove.vertexCount, 4u);
    EXPECT_NEAR(snapshot.vertices[groove.firstVertex].color[3], 0.051f, 0.001f);

    bool foundThumbFill = false;
    for (const auto& batch : snapshot.batches)
    {
        if (batch.vertexCount <= 4u)
            continue;
        float minX = snapshot.vertices[batch.firstVertex].position[0];
        float maxX = minX;
        float minY = snapshot.vertices[batch.firstVertex].position[1];
        float maxY = minY;
        for (uint32_t index = 1u; index < batch.vertexCount; ++index)
        {
            const auto& vertex = snapshot.vertices[batch.firstVertex + index];
            minX = (std::min)(minX, vertex.position[0]);
            maxX = (std::max)(maxX, vertex.position[0]);
            minY = (std::min)(minY, vertex.position[1]);
            maxY = (std::max)(maxY, vertex.position[1]);
        }
        if (std::abs(minX - 1.5f) < 0.01f && std::abs(maxX - 11.5f) < 0.01f)
        {
            EXPECT_NEAR(minY, 50.0f, 0.01f);
            EXPECT_NEAR(maxY, 70.0f, 0.01f);
            EXPECT_NEAR(snapshot.vertices[batch.firstVertex].color[0], 0.3725f, 0.001f);
            foundThumbFill = true;
        }
    }
    EXPECT_TRUE(foundThumbFill);
}

TEST(ScrollerTests, AuthoredBackgroundPaintsTheGroove)
{
    Scroller scroller("scroll");
    scroller.SetBackgroundColor({0.1f, 0.1f, 0.12f, 1.0f});

    UILayoutParams layout;
    layout.size = { 16.0f, 120.0f };
    scroller.SetLayout(layout);
    scroller.LayoutWith({ 16.0f, 120.0f });
    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);
    scroller.OnPaint(context);

    ASSERT_GE(snapshot.batches.size(), 2u);
    const auto& groove = snapshot.batches.front();
    ASSERT_EQ(groove.vertexCount, 4u);
    float minX = snapshot.vertices[groove.firstVertex].position[0];
    float maxX = minX;
    for (uint32_t index = 1u; index < groove.vertexCount; ++index)
    {
        minX = (std::min)(minX, snapshot.vertices[groove.firstVertex + index].position[0]);
        maxX = (std::max)(maxX, snapshot.vertices[groove.firstVertex + index].position[0]);
    }
    EXPECT_FLOAT_EQ(minX, 0.0f);
    EXPECT_FLOAT_EQ(maxX, 16.0f);
    EXPECT_FLOAT_EQ(snapshot.vertices[groove.firstVertex].color[0], 0.1f);
}

TEST(ScrollerTests, ClickingTheTrackJumpsTheThumbAndDraggingKeepsTheGrabOffset)
{
    Scroller scroller("scroll");
    scroller.SetPageSize(0.25f);
    scroller.SetFieldValue(0.5f);

    UILayoutParams layout;
    layout.size = { 13.0f, 120.0f };
    scroller.SetLayout(layout);
    scroller.LayoutWith({ 13.0f, 120.0f });

    // Track click at y=30 centres the 22px thumb there: start 19, value (19-16)/66.
    UIEvent down;
    down.type = UIEventType::PointerDown;
    down.position = {6.0f, 30.0f};
    scroller.OnDefaultAction(down);
    EXPECT_NEAR(scroller.GetValue(), 3.0f / 66.0f, 0.001f);

    UIEvent move;
    move.type = UIEventType::PointerMove;
    move.position = {6.0f, 48.0f};
    scroller.OnDefaultAction(move);
    EXPECT_NEAR(scroller.GetValue(), 21.0f / 66.0f, 0.001f);

    UIEvent up;
    up.type = UIEventType::PointerUp;
    up.position = {6.0f, 48.0f};
    scroller.OnDefaultAction(up);

    // Grabbing the thumb itself keeps the grab offset: at 0.5 the thumb spans y 49..71,
    // so a press at 55 and a move to 71 puts its start at 65, value (65-16)/66.
    scroller.SetFieldValue(0.5f);
    down.position = {6.0f, 55.0f};
    scroller.OnDefaultAction(down);
    EXPECT_FLOAT_EQ(scroller.GetValue(), 0.5f);
    move.position = {6.0f, 71.0f};
    scroller.OnDefaultAction(move);
    EXPECT_NEAR(scroller.GetValue(), 49.0f / 66.0f, 0.001f);
}

TEST(ScrollerTests, EndButtonsStepByThePage)
{
    Scroller scroller("scroll");
    scroller.SetPageSize(0.25f);
    scroller.SetFieldValue(0.5f);

    UILayoutParams layout;
    layout.size = { 13.0f, 120.0f };
    scroller.SetLayout(layout);
    scroller.LayoutWith({ 13.0f, 120.0f });

    UIEvent down;
    down.type = UIEventType::PointerDown;
    down.position = {6.0f, 8.0f};
    scroller.OnDefaultAction(down);
    EXPECT_FLOAT_EQ(scroller.GetValue(), 0.25f);

    down.position = {6.0f, 112.0f};
    scroller.OnDefaultAction(down);
    EXPECT_FLOAT_EQ(scroller.GetValue(), 0.5f);
}
}
