#include <gtest/gtest.h>
#include "Core/PresentedFrameRate.h"

TEST(PresentedFrameRateTests, CountsPresentedFramesRatherThanEditorUpdates)
{
    NLS::Editor::PresentedFrameRate rate;
    EXPECT_FLOAT_EQ(rate.Update(0, 100), 0);
    for (int update = 1; update < 100; ++update)
        rate.Update(update * .005, 100 + update / 5);
    EXPECT_FLOAT_EQ(rate.Update(.5, 120), 40);
    EXPECT_FLOAT_EQ(rate.Update(1, 150), 60);
}

TEST(PresentedFrameRateTests, IncludesStallsAndBecomesZeroWhenNothingIsPresented)
{
    NLS::Editor::PresentedFrameRate rate;
    rate.Update(0, 0);
    EXPECT_FLOAT_EQ(rate.Update(.5, 30), 60);
    EXPECT_FLOAT_EQ(rate.Update(2.5, 31), .5f);
    EXPECT_FLOAT_EQ(rate.Update(3, 31), 0);
}

TEST(PresentedFrameRateTests, ReinitializesWhenTheDriverCounterOrClockResets)
{
    NLS::Editor::PresentedFrameRate rate;
    rate.Update(0, 1000);
    EXPECT_FLOAT_EQ(rate.Update(.5, 1030), 60);
    EXPECT_FLOAT_EQ(rate.Update(1, 2), 0);
    EXPECT_FLOAT_EQ(rate.Update(1.5, 12), 20);
    EXPECT_FLOAT_EQ(rate.Update(.1, 13), 0);
}
