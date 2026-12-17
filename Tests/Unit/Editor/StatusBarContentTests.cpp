#include "UI/Controls/StatusBarContent.h"

#include <gtest/gtest.h>

// The status bar's wording, tested without a window.
//
// Why this is worth a test file: the words on the bar were decided inside the drawing
// code, so the only way to check them was to run the editor and read the screen. Moving
// the decisions here is what makes them assertable, and the assertions are what keep the
// editor's bar and any future host's bar saying the same thing.

namespace NLS::UI
{
namespace
{
    StatusBarInput MakeInput()
    {
        StatusBarInput input;
        input.level = EStatusLevel::Info;
        return input;
    }
} // namespace

// ---- Message ---------------------------------------------------------------

TEST(StatusBarContentTests, NoMessageSaysReadyRatherThanNothing)
{
    const auto content = BuildStatusBarContent(MakeInput());
    // An empty bar section reads as a broken bar; "Ready" is what it has always shown.
    EXPECT_EQ(content.message, "Ready");
}

TEST(StatusBarContentTests, AMessageKeepsItsText)
{
    auto input = MakeInput();
    input.hasMessage = true;
    input.message = "Imported scene";
    const auto content = BuildStatusBarContent(input);
    EXPECT_EQ(content.message, "Imported scene");
    EXPECT_EQ(content.level, EStatusLevel::Info);
}

TEST(StatusBarContentTests, AMultiLineMessageIsCollapsedToOneLine)
{
    auto input = MakeInput();
    input.hasMessage = true;
    input.message = "first\r\nsecond\tthird";
    // The bar is one line tall. A message carrying a newline would either draw past it or be
    // clipped mid-glyph, so the collapse happens before the text reaches the layout.
    const auto content = BuildStatusBarContent(input);
    EXPECT_EQ(content.message, "first  second third");
}

// ---- Tasks -----------------------------------------------------------------

TEST(StatusBarContentTests, AnIdleTaskColumnSaysBackgroundTasks)
{
    const auto content = BuildStatusBarContent(MakeInput());
    EXPECT_EQ(content.taskText, "Background Tasks");
    EXPECT_EQ(content.runningTaskCount, 0u);
    EXPECT_FALSE(content.hasTaskProgress);
}

TEST(StatusBarContentTests, OneTaskShowsItsOwnTitleAndCount)
{
    auto input = MakeInput();
    input.runningTaskCount = 1u;
    input.singleTaskTitle = "Import model";
    const auto content = BuildStatusBarContent(input);
    // The count is part of the text so the column does not look like the panel's title; it
    // says what is running and how many.
    EXPECT_EQ(content.taskText, "1 task: Import model");
}

TEST(StatusBarContentTests, OneTaskWithProgressAppendsAPercentage)
{
    auto input = MakeInput();
    input.runningTaskCount = 1u;
    input.singleTaskTitle = "Import model";
    input.hasSingleTaskProgress = true;
    input.singleTaskProgress = 0.42f;
    const auto content = BuildStatusBarContent(input);
    EXPECT_EQ(content.taskText, "1 task: Import model 42%");
    EXPECT_TRUE(content.hasTaskProgress);
    EXPECT_NEAR(content.taskProgress, 0.42f, 1e-6f);
}

TEST(StatusBarContentTests, AProgressValueOutsideTheRangeIsClamped)
{
    auto input = MakeInput();
    input.runningTaskCount = 1u;
    input.hasSingleTaskProgress = true;
    // A producer that reported 1.2 for a finished task would otherwise draw a bar past the
    // column. Clamping here keeps every consumer from repeating it.
    input.singleTaskProgress = 1.2f;
    const auto content = BuildStatusBarContent(input);
    EXPECT_LE(content.taskProgress, 1.0f);
}

TEST(StatusBarContentTests, ACancellingTaskSaysSoInsteadOfItsTitle)
{
    auto input = MakeInput();
    input.runningTaskCount = 1u;
    input.singleTaskTitle = "Import model";
    input.singleTaskCancellationRequested = true;
    const auto content = BuildStatusBarContent(input);
    // The title means nothing to a user who has already pressed cancel; what matters is that
    // the request has not landed yet.
    EXPECT_EQ(content.taskText, "Cancelling...");
}

TEST(StatusBarContentTests, ACancellingTaskDoesNotAppendAStalePercentage)
{
    auto input = MakeInput();
    input.runningTaskCount = 1u;
    input.singleTaskCancellationRequested = true;
    input.hasSingleTaskProgress = true;
    input.singleTaskProgress = 0.6f;
    const auto content = BuildStatusBarContent(input);
    // A percentage next to "Cancelling..." claims the work is still advancing from it.
    EXPECT_EQ(content.taskText, "Cancelling...");
}

TEST(StatusBarContentTests, SeveralTasksBecomeACount)
{
    auto input = MakeInput();
    input.runningTaskCount = 3u;
    const auto content = BuildStatusBarContent(input);
    EXPECT_EQ(content.taskText, "3 tasks running");
    EXPECT_FALSE(content.hasTaskProgress);
}

// ---- Reflection ------------------------------------------------------------

TEST(StatusBarContentTests, CleanReflectionTakesNoColumn)
{
    const auto content = BuildStatusBarContent(MakeInput());
    // A column that always says "0 E / 0 W" takes width from the message to tell the user
    // nothing has happened.
    EXPECT_TRUE(content.reflectionText.empty());
}

TEST(StatusBarContentTests, WarningsAloneStillGetAColumn)
{
    auto input = MakeInput();
    input.reflectionWarnings = 2u;
    const auto content = BuildStatusBarContent(input);
    EXPECT_EQ(content.reflectionText, "Reflection: 0 E / 2 W");
}

TEST(StatusBarContentTests, ErrorsAndWarningsAreBothCounted)
{
    auto input = MakeInput();
    input.reflectionErrors = 1u;
    input.reflectionWarnings = 2u;
    const auto content = BuildStatusBarContent(input);
    EXPECT_EQ(content.reflectionText, "Reflection: 1 E / 2 W");
}

// ---- Frame rate ------------------------------------------------------------

TEST(StatusBarContentTests, AnUnknownFrameRateSaysDashes)
{
    const auto content = BuildStatusBarContent(MakeInput());
    // Zero frames per second is a real state; "unknown" is not. Printing "FPS: 0.0" during
    // startup would claim the editor is frozen.
    EXPECT_EQ(content.frameRateText, "FPS: --");
}

TEST(StatusBarContentTests, AKnownFrameRateIsPrintedToOneDecimal)
{
    auto input = MakeInput();
    input.frameRate = 59.94f;
    const auto content = BuildStatusBarContent(input);
    EXPECT_EQ(content.frameRateText, "FPS: 59.9");
}

// ---- Single line -----------------------------------------------------------

TEST(StatusBarContentTests, ToSingleLineLeavesOrdinaryTextAlone)
{
    EXPECT_EQ(ToSingleLine("Ready"), "Ready");
}

TEST(StatusBarContentTests, ToSingleLineCollapsesEveryControlBreak)
{
    EXPECT_EQ(ToSingleLine("a\rb\nc\td"), "a b c d");
}

TEST(StatusBarContentTests, ToSingleLineKeepsUtf8Intact)
{
    // The collapse is per byte, but only the three control bytes are replaced, so a multi-byte
    // sequence is untouched. Replacing more than these three would mangle it.
    const std::string text = "Long UTF-8 \xe4\xb8\xad\xe6\x96\x87 message\nwith\ttabs";
    const auto line = ToSingleLine(text);
    EXPECT_EQ(line.find_first_of("\r\n\t"), std::string::npos);
    EXPECT_NE(line.find("\xe4\xb8\xad\xe6\x96\x87"), std::string::npos);
}
} // namespace NLS::UI
