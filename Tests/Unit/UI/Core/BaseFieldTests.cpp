#include "UI/Controls/BaseField.h"
#include "UI/Controls/SliderInt.h"
#include "UI/Events/EventBase.h"
#include "UI/Rendering/UiPaintContext.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(BaseFieldTests, SetValueNotifiesCallbackAndChangeEvent)
{
    BaseField<int> field("field");
    int callbackPrevious = 0;
    int callbackCurrent = 0;
    field.OnValueChanged = [&callbackPrevious, &callbackCurrent](const int previous, const int current)
    {
        callbackPrevious = previous;
        callbackCurrent = current;
    };

    int eventCurrent = 0;
    field.AddEventCallback(UIEventClass::Change, [&eventCurrent](EventBase& event)
    {
        eventCurrent = static_cast<ChangeEvent<int>&>(event).newValue;
    }, false);

    field.SetFieldValue(4);
    EXPECT_EQ(field.GetValue(), 4);
    EXPECT_EQ(callbackPrevious, 0);
    EXPECT_EQ(callbackCurrent, 4);
    EXPECT_EQ(eventCurrent, 4);
}

TEST(SliderIntTests, RangeClampsValueAndPaintUsesLayout)
{
    SliderInt slider("slider");
    slider.SetRange(10, 90);
    EXPECT_EQ(slider.GetMinimum(), 10);
    EXPECT_EQ(slider.GetMaximum(), 90);
    slider.SetSliderValue(5);
    EXPECT_EQ(slider.GetSliderValue(), 10);
    slider.SetSliderValue(100);
    EXPECT_EQ(slider.GetSliderValue(), 90);
    EXPECT_FLOAT_EQ(slider.GetNormalizedValue(), 1.0f);

    UILayoutParams layout;
    layout.size = { 200.0f, 24.0f };
    slider.SetLayout(layout);
    slider.LayoutWith({ 200.0f, 200.0f });
    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);
    slider.OnPaint(context);
    EXPECT_FALSE(snapshot.vertices.empty());
}
}
