#include <gtest/gtest.h>
#include <Platform/Windowing/Inputs/TextInputService.h>
#include <Input/InputSystem.h>

using namespace NLS;
TEST(InputNativeTextTests, CommittedTextSurvivesTheFrameCutoffUntilItsSequencePasses)
{
    Windowing::TextInputService text; const Input::WindowId window{1};
    ASSERT_TRUE(text.Commit(U'a', window, 3, .1));
    ASSERT_TRUE(text.Commit(U'中', window, 8, .2));
    text.EndFrame(5);
    EXPECT_EQ(text.GetCommittedText(), "中"); ASSERT_EQ(text.GetEvents().size(), 1u); EXPECT_EQ(text.GetEvents()[0].sequence, 8u);
    ASSERT_EQ(text.GetOperations().size(), 1u); EXPECT_EQ(text.GetOperations()[0].text, "中");
    text.EndFrame(); EXPECT_TRUE(text.GetEvents().empty());
    EXPECT_TRUE(text.GetCommittedText().empty());
}
TEST(InputNativeTextTests, CommitOperationsKeepTheirOriginalOrder)
{
    Windowing::TextInputService text; const Input::WindowId window{1};
    ASSERT_TRUE(text.Commit(U'中',window,1,.1));
    ASSERT_TRUE(text.Commit(U'文',window,3,.1));
    const auto operations = text.GetOperations(); ASSERT_EQ(operations.size(),2u);
    EXPECT_EQ(operations[0].text,"中"); EXPECT_EQ(operations[1].text,"文");
}
TEST(InputNativeTextTests, CompositionActivityWakesAFrameAndLateActivityRemainsPending)
{
    Input::InputSystem input;
    EXPECT_FALSE(input.HasTransientEvents());
    input.AllocateActivitySequence(); EXPECT_TRUE(input.HasTransientEvents());
    input.FinishEventPump(); input.AllocateActivitySequence(); input.EndFrame();
    EXPECT_TRUE(input.HasTransientEvents());
    input.FinishEventPump(); input.EndFrame(); EXPECT_FALSE(input.HasTransientEvents());
}
