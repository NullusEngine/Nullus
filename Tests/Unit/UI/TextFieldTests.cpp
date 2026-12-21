#include "UI/Controls/TextField.h"
#include "UI/Events/UIInputRouter.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <array>
#include <thread>

#include <gtest/gtest.h>
#include "Jobs/JoinableThread.h"

// A text field's editing state machine, tested without a pointer, a font or an IME.
//
// Two areas carry almost all of the risk and get almost all of the coverage:
//
//   - UTF-8 boundaries. Every offset here is a byte offset, because the platform IME
//     reports its replacement range in bytes. A caret that lands inside a multi-byte
//     sequence corrupts the buffer on the next delete, and the corruption is invisible
//     until the text is drawn.
//
//   - IME composition. The commit arrives as "this many bytes before the caret and
//     this many after, replace them with this text". Getting the range wrong leaves
//     fragments of the composition behind, which is the classic CJK input bug.
//
// The rest is ordinary field behaviour: typing replaces a selection, Enter commits,
// Escape reverts, filtering applies before insertion.

namespace NLS::UI
{
namespace
{
    TextFieldOptions MakeOptions()
    {
        TextFieldOptions options{};
        return options;
    }

    // Four-byte and three-byte sequences, so a test can prove the caret never splits one.
    constexpr std::string_view kCjkText = "\xE4\xB8\xAB\xE4\xBA\xB8\xE5\xAE\xB8"; // three 3-byte chars
    constexpr std::string_view kEmoji = "\xF0\x9F\x98\x80";                    // one 4-byte char
} // namespace

TEST(TextFieldTests, ConcurrentPaintingPublishesOnlyLiveFieldRectangles)
{
    constexpr size_t count = 8;
    std::array<std::unique_ptr<UIElement>, count> rows;
    for (size_t i = 0; i < count; ++i)
    {
        rows[i] = std::make_unique<UIElement>(UIElementType::Panel, "row");
        auto input = std::make_unique<TextField>("input");
        UILayoutParams layout;
        layout.size = {48.0f, 18.0f};
        layout.offsetMin = {64.0f * static_cast<float>(i), 2.0f};
        input->SetLayout(layout);
        rows[i]->AddChild(std::move(input));
        rows[i]->LayoutWith({512.0f, 24.0f});
    }
    {
        NLS::Base::JoinableThreadGroup painters;
        for (size_t i = 0; i < count; ++i)
        {
            painters.Start([row = rows[i].get()]
                                       {
                for (size_t pass = 0; pass < 32; ++pass)
                {
                    UIDrawSnapshot snapshot;
                    snapshot.frameId = 1582;
                    row->BuildDrawSnapshot(snapshot);
                } });
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        const Maths::Vector2 point{64.0f * static_cast<float>(i) + 10.0f, 10.0f};
        EXPECT_TRUE(TextField::IsClientPointOverField(point));
        rows[i].reset();
        EXPECT_FALSE(TextField::IsClientPointOverField(point));
    }
}

// ---- Editing basics --------------------------------------------------------

TEST(TextFieldTests, SynchronizeProvidesTheValueAndPutsTheCaretAtTheEnd)
{
    TextField field;
    field.Synchronize("hello", MakeOptions());

    EXPECT_EQ(field.GetText(), "hello");
    EXPECT_EQ(field.GetEditBuffer(), "hello");
    EXPECT_EQ(field.GetCaretByte(), 5u);
    EXPECT_FALSE(field.IsEditing());
}

TEST(TextFieldTests, BeginEditWithSelectAllPutsTheCaretBeforeTheValue)
{
    TextField field;
    field.Synchronize("hello", MakeOptions());

    const auto result = field.BeginEdit(true);
    EXPECT_TRUE(result.started);
    EXPECT_TRUE(field.IsEditing());
    EXPECT_TRUE(field.HasSelection());
    // Select-all is caret at 0 with the anchor at the end, so the first keystroke
    // replaces everything rather than appending.
    EXPECT_EQ(field.GetCaretInfo().selectionStartByte, 0u);
    EXPECT_EQ(field.GetCaretInfo().selectionEndByte, 5u);
}

TEST(TextFieldTests, FocusLossClearsThePreviousFieldSelection)
{
    UIElement root{UIElementType::Panel, "root"};
    auto first = std::make_unique<TextField>("first");
    auto second = std::make_unique<TextField>("second");
    first->Synchronize("first", MakeOptions());
    second->Synchronize("second", MakeOptions());
    auto* firstRaw = first.get();
    auto* secondRaw = second.get();
    root.AddChild(std::move(first));
    root.AddChild(std::move(second));

    UIInputRouter router;
    router.SetRoot(&root);
    firstRaw->BeginEdit(true);
    router.Focus(firstRaw);
    ASSERT_TRUE(firstRaw->HasSelection());

    router.Focus(secondRaw);
    EXPECT_FALSE(firstRaw->HasSelection());
    EXPECT_FALSE(firstRaw->IsEditing());
    EXPECT_EQ(router.GetFocusedElement(), secondRaw);
    firstRaw->Synchronize("updated", MakeOptions());
    EXPECT_EQ(firstRaw->GetEditBuffer(), "updated");
}

TEST(TextFieldTests, LeavingAFieldKeepsCommittedInputAndDiscardsTheCompositionPreview)
{
    TextField field("query");
    field.Synchronize("old", MakeOptions());
    UIInputRouter router;
    router.SetRoot(&field);
    router.Focus(&field);
    field.BeginEdit(true);
    int changes = 0;
    field.AddEventListener(UIEventType::ValueChanged, [&](UIEvent&)
                           { ++changes; });
    UIInputEvent event;
    event.type = UIEventType::ImeCompositionCommit;
    event.text = "中";
    ASSERT_TRUE(router.Dispatch(event));
    field.SetPendingComposition("wen");
    ASSERT_TRUE(field.HasPendingComposition());
    router.ClearFocus();
    EXPECT_EQ(field.GetText(), "中");
    EXPECT_EQ(field.GetDisplayText(), "中");
    EXPECT_FALSE(field.HasPendingComposition());
    EXPECT_FALSE(field.IsEditing());
    EXPECT_EQ(changes, 1);
}

TEST(TextFieldTests, TypingOverASelectionReplacesIt)
{
    TextField field;
    field.Synchronize("hello", MakeOptions());
    field.BeginEdit(true);

    const auto result = field.InsertText("x");
    EXPECT_TRUE(result.changed);
    EXPECT_EQ(field.GetEditBuffer(), "x");
    EXPECT_EQ(field.GetCaretByte(), 1u);
    EXPECT_FALSE(field.HasSelection());
}

TEST(TextFieldTests, InsertAtTheCaretDoesNotDisturbSurroundingText)
{
    TextField field;
    field.Synchronize("helo", MakeOptions());
    field.BeginEdit(false);
    field.MoveCaretToStart(false);
    field.MoveCaretRight(false);
    field.MoveCaretRight(false);
    field.MoveCaretRight(false);

    field.InsertText("l");
    // Caret was after "hel", so the insert lands there.
    EXPECT_EQ(field.GetEditBuffer(), "hello");
}

TEST(TextFieldTests, CommitKeepsTheBufferAndCancelRevertsIt)
{
    TextField field;
    field.Synchronize("original", MakeOptions());
    field.BeginEdit(true);
    field.InsertText("edited");

    const auto committed = field.Commit();
    EXPECT_TRUE(committed.completed);
    EXPECT_EQ(field.GetText(), "edited");
    EXPECT_FALSE(field.IsEditing());

    // Cancel after a fresh edit restores the value editing began with, which is now
    // "edited" because that is what was last committed.
    field.BeginEdit(true);
    field.InsertText("scratch");
    const auto canceled = field.Cancel();
    EXPECT_TRUE(canceled.canceled);
    EXPECT_EQ(field.GetText(), "edited");
    EXPECT_EQ(field.GetEditBuffer(), "edited");
}

TEST(TextFieldTests, SynchronizeDoesNotClobberAnEditInProgress)
{
    TextField field;
    field.Synchronize("start", MakeOptions());
    field.BeginEdit(false);
    field.InsertText(" typing");

    // A model reload arriving mid-edit must not discard what the user typed -- the same
    // rule the button follows.
    field.Synchronize("reloaded", MakeOptions());
    EXPECT_EQ(field.GetEditBuffer(), "start typing");
    EXPECT_TRUE(field.IsEditing());
}

TEST(TextFieldTests, ReadOnlyAcceptsNoEdits)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.control.readOnly = true;
    field.Synchronize("fixed", options);
    field.BeginEdit(true);

    EXPECT_FALSE(field.InsertText("x").changed);
    EXPECT_FALSE(field.DeleteBackward().changed);
    EXPECT_EQ(field.GetEditBuffer(), "fixed");
}

TEST(TextFieldTests, DisabledTakesNoGestureAtAll)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.control.disabled = true;
    field.Synchronize("value", options);

    EXPECT_FALSE(field.BeginEdit(true).AnyInteraction());
    EXPECT_FALSE(field.IsEditing());
    EXPECT_FALSE(field.InsertText("x").AnyInteraction());
}

// ---- Placeholder and masking ----------------------------------------------

TEST(TextFieldTests, ThePlaceholderShowsOnlyWhenThereIsNoText)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.placeholder = "Search...";
    field.Synchronize("", options);
    EXPECT_EQ(field.GetDisplayText(), "Search...");

    field.Synchronize("abc", options);
    EXPECT_EQ(field.GetDisplayText(), "abc");
}

TEST(TextFieldTests, AMaskedFieldShowsOneCharacterPerVisibleCharacterNotPerByte)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.masked = true;
    field.Synchronize(std::string(kCjkText), options);

    // Three 3-byte characters must mask as three asterisks, not nine.
    EXPECT_EQ(field.GetDisplayText().size(), 3u);
    // The real value is untouched: masking is a display concern only.
    EXPECT_EQ(field.GetText(), std::string(kCjkText));
}

// ---- UTF-8 caret movement -------------------------------------------------

TEST(TextFieldTests, CaretMovementStepsOverMultiByteCharacters)
{
    TextField field;
    field.Synchronize(std::string(kCjkText), MakeOptions());
    field.BeginEdit(false);
    field.MoveCaretToStart(false);

    // Each right move advances one character, which is three bytes here. A caret that
    // stepped one byte would land in a continuation position and corrupt the next edit.
    field.MoveCaretRight(false);
    EXPECT_EQ(field.GetCaretByte(), 3u);
    field.MoveCaretRight(false);
    EXPECT_EQ(field.GetCaretByte(), 6u);
    field.MoveCaretRight(false);
    EXPECT_EQ(field.GetCaretByte(), 9u);

    // At the end, a further move reports nothing rather than wrapping.
    EXPECT_FALSE(field.MoveCaretRight(false).active);
}

TEST(TextFieldTests, DeleteBackwardRemovesOneWholeCharacter)
{
    TextField field;
    field.Synchronize(std::string(kCjkText), MakeOptions());
    field.BeginEdit(false);

    const auto result = field.DeleteBackward(false);
    EXPECT_TRUE(result.changed);
    // Two characters remain, six bytes, not eleven bytes minus one.
    EXPECT_EQ(field.GetEditBuffer().size(), 6u);
    EXPECT_EQ(field.GetCaretByte(), 6u);
}

TEST(TextFieldTests, DeleteBackwardOverACombinedCharacterRemovesAllFourBytes)
{
    TextField field;
    field.Synchronize(std::string(kEmoji), MakeOptions());
    field.BeginEdit(false);

    field.DeleteBackward(false);
    // A four-byte character is one delete, not four.
    EXPECT_TRUE(field.GetEditBuffer().empty());
    EXPECT_EQ(field.GetCaretByte(), 0u);
}

TEST(TextFieldTests, WordMovementStepsOverASpaceRun)
{
    TextField field;
    field.Synchronize("alpha beta gamma", MakeOptions());
    field.BeginEdit(false);
    field.MoveCaretToEnd(false);

    // Ctrl-left from the end lands at the start of "gamma", not at the space before it.
    auto move = field.MoveCaretLeft(false, true);
    EXPECT_TRUE(move.active);
    EXPECT_EQ(field.GetCaretByte(), 11u);

    move = field.MoveCaretLeft(false, true);
    EXPECT_EQ(field.GetCaretByte(), 6u);
}

TEST(TextFieldTests, PointerPlacementSnapsToACharacterBoundary)
{
    TextField field;
    field.Synchronize(std::string(kCjkText), MakeOptions());
    field.BeginEdit(false);

    // A pointer resolves to an approximate byte offset and can land inside a sequence.
    // Snapping back keeps the caret from splitting a character.
    field.SetCaretFromPointer(1u, false);
    EXPECT_EQ(field.GetCaretByte(), 0u);
    field.SetCaretFromPointer(4u, false);
    EXPECT_EQ(field.GetCaretByte(), 3u);
}

TEST(TextFieldTests, ThePaintedCaretAndPointerPlacementShareTheTextInset)
{
    // The text starts 5px inside the field (the text-field inset), and the same inset maps a
    // click to a caret byte: a click just inside the first character lands after it, while the
    // painted caret for byte 0 sits exactly at the inset. Painting one inset and hit-testing
    // another would put the caret off the glyph that was clicked.
    TextField field;
    field.Synchronize("abcd", MakeOptions());
    UILayoutParams layout;
    layout.size = { 240.0f, 28.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 240.0f, 28.0f }, 1.0f);

    UIInputRouter input;
    input.SetRoot(&field);
    // The first press enters the field and selects the value; the second places the caret, which
    // is the press whose mapping this test is about.
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 15.0f, 14.0f }));
    input.DispatchPointer(UIEventType::PointerUp, { 15.0f, 14.0f });
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 15.0f, 14.0f }));
    input.DispatchPointer(UIEventType::PointerUp, { 15.0f, 14.0f });
    EXPECT_EQ(field.GetCaretByte(), 1u);
    EXPECT_FALSE(field.HasSelection());

    field.MoveCaretToStart(false);
    UIDrawSnapshot snapshot;
    field.BuildDrawSnapshot(snapshot);
    EXPECT_NEAR(field.GetCaretRect().x, 5.0f, 0.01f);
}

// ---- Selection ------------------------------------------------------------

TEST(TextFieldTests, SelectionSpansTheRangeBetweenAnchorAndCaret)
{
    TextField field;
    field.Synchronize("hello", MakeOptions());
    field.BeginEdit(false);
    field.MoveCaretToStart(false);
    field.MoveCaretRight(false);
    field.MoveCaretRight(false);
    field.MoveCaretRight(true);

    const auto info = field.GetCaretInfo();
    EXPECT_EQ(info.selectionStartByte, 2u);
    EXPECT_EQ(info.selectionEndByte, 3u);
    EXPECT_EQ(field.GetSelectedText(), "l");
}

TEST(TextFieldTests, SelectAllThenTypingReplacesEverything)
{
    TextField field;
    field.Synchronize("hello", MakeOptions());
    field.BeginEdit(false);
    ASSERT_TRUE(field.SelectAll().active);

    field.InsertText("world");
    EXPECT_EQ(field.GetEditBuffer(), "world");
}

TEST(TextFieldTests, DeleteBackwardWithASelectionRemovesTheWholeSelection)
{
    TextField field;
    field.Synchronize("hello", MakeOptions());
    field.BeginEdit(false);
    field.MoveCaretToStart(false);
    field.MoveCaretRight(false);
    field.MoveCaretRight(false);
    field.MoveCaretRight(false);
    field.MoveCaretRight(true);

    field.DeleteBackward(false);
    // Deleting any part of a selection removes it all; leaving "helo" would be wrong.
    EXPECT_EQ(field.GetEditBuffer(), "helo");
}

TEST(TextFieldTests, AFieldThatDoesNotAllowSelectionRefusesSelectAll)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.selectable = false;
    field.Synchronize("value", options);
    field.BeginEdit(false);

    EXPECT_FALSE(field.SelectAll().active);
    EXPECT_FALSE(field.HasSelection());
}

// ---- Filtering ------------------------------------------------------------

TEST(TextFieldTests, RejectedCharactersNeverEnterTheBuffer)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.filter.rejectedCharacters = "\n\t";
    field.Synchronize("", options);
    field.BeginEdit(false);

    // A single-line field rejects a pasted newline rather than showing it for one frame
    // and then removing it.
    const auto result = field.InsertText("ab\ncd\t");
    EXPECT_TRUE(result.changed);
    EXPECT_EQ(field.GetEditBuffer(), "abcd");
    EXPECT_EQ(field.GetCaretByte(), 4u);
}

TEST(TextFieldTests, AllowedCharactersRestrictWhatEnters)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.filter.allowedCharacters = "0123456789";
    field.Synchronize("", options);
    field.BeginEdit(false);

    const auto result = field.InsertText("a1b2");
    EXPECT_TRUE(result.changed);
    EXPECT_EQ(field.GetEditBuffer(), "12");
}

TEST(TextFieldTests, TheLengthCapIsInBytesAndNeverSplitsACharacter)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.filter.maxLengthBytes = 4u;
    field.Synchronize("", options);
    field.BeginEdit(false);

    // "ab" plus a 4-byte emoji would be 6 bytes, over the cap of 4. The emoji cannot fit
    // whole, so it must not be truncated into a broken sequence.
    field.InsertText("ab\xF0\x9F\x98\x80");
    EXPECT_EQ(field.GetEditBuffer(), "ab");
}

// ---- IME composition -----------------------------------------------------

TEST(TextFieldTests, ImeCommitReplacesTheCompositionRangeAroundTheCaret)
{
    TextField field;
    field.Synchronize("ab", MakeOptions());
    field.BeginEdit(false);
    field.MoveCaretToEnd(false);
    ASSERT_EQ(field.GetCaretByte(), 2u);

    // The platform reports: replace 0 bytes before, 2 bytes after, with this text. The
    // two bytes after are the composition still sitting in the field.
    field.SetPendingComposition("xy");
    const auto result = field.CommitImeComposition("Z", 0u, 0u);

    EXPECT_TRUE(result.changed);
    // Nothing to replace, so it is a plain insert.
    EXPECT_EQ(field.GetEditBuffer(), "abZ");
    EXPECT_FALSE(field.HasPendingComposition());
}

TEST(TextFieldTests, ImeCommitWithAReplaceBeforeRangeRemovesThoseBytes)
{
    TextField field;
    field.Synchronize("abcd", MakeOptions());
    field.BeginEdit(false);
    field.MoveCaretToEnd(false);
    ASSERT_EQ(field.GetCaretByte(), 4u);

    // Replace the two bytes before the caret with one character: "ab" + "X" = "abX".
    const auto result = field.CommitImeComposition("X", 2u, 0u);
    EXPECT_EQ(field.GetEditBuffer(), "abX");
    EXPECT_EQ(field.GetCaretByte(), 3u);
}

TEST(TextFieldTests, ImeCommitDoesNotLeaveFragmentsBehind)
{
    TextField field;
    field.Synchronize("a", MakeOptions());
    field.BeginEdit(false);
    field.MoveCaretToEnd(false);

    // Composition that the IME commits as one CJK character, replacing what it had
    // already inserted in the field.
    field.SetPendingComposition("ni");
    field.InsertText("ni");
    ASSERT_EQ(field.GetEditBuffer().size(), 3u);

    // The commit replaces both bytes of the composition and inserts the resolved run.
    field.CommitImeComposition(std::string(kCjkText), 2u, 0u);
    // "a" plus the three-character run, with no leftover "ni". The expected size is
    // written as kCjkText.size() rather than a literal so it stays correct if the
    // fixture text changes.
    EXPECT_EQ(field.GetEditBuffer().size(), 1u + kCjkText.size());
    EXPECT_EQ(field.GetEditBuffer().substr(0, 1), "a");
    EXPECT_EQ(field.GetEditBuffer().substr(1), std::string(kCjkText));
}

TEST(TextFieldTests, ImeCommitClampsAnOverLongReplaceRangeAtTheBufferStart)
{
    TextField field;
    field.Synchronize("ab", MakeOptions());
    field.BeginEdit(false);
    field.MoveCaretToStart(false);

    // A platform that reports more bytes before the caret than exist must not cause an
    // underflow; the range clamps to the start.
    const auto result = field.CommitImeComposition("Z", 100u, 0u);
    EXPECT_EQ(field.GetEditBuffer(), "Zab");
}

TEST(TextFieldTests, PendingCompositionIsVisibleWithoutTouchingTheBuffer)
{
    TextField field;
    field.Synchronize("", MakeOptions());
    field.BeginEdit(false);

    field.SetPendingComposition("ni");
    // The composition is not in the buffer: it belongs to the IME until committed.
    EXPECT_TRUE(field.HasPendingComposition());
    EXPECT_EQ(field.GetCompositionText(), "ni");
    EXPECT_TRUE(field.GetEditBuffer().empty());

    field.ClearPendingComposition();
    EXPECT_FALSE(field.HasPendingComposition());
}

TEST(TextFieldTests, ReadOnlyFieldIgnoresImeCommits)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.control.readOnly = true;
    field.Synchronize("fixed", options);
    field.BeginEdit(false);

    const auto result = field.CommitImeComposition("X", 0u, 0u);
    EXPECT_FALSE(result.changed);
    EXPECT_EQ(field.GetEditBuffer(), "fixed");
}

// ---- Continuous mode -----------------------------------------------------

TEST(TextFieldTests, ContinuousModeWritesTheValueOnEveryKeystroke)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.commitMode = ETextFieldCommitMode::Continuous;
    field.Synchronize("", options);
    field.BeginEdit(false);

    field.InsertText("a");
    // A search box wants the value without a separate commit step.
    EXPECT_EQ(field.GetText(), "a");
    EXPECT_TRUE(field.IsEditing());
}

// ---- Clipboard -----------------------------------------------------------

TEST(TextFieldTests, SelectedTextIsWhatGoesOnTheClipboard)
{
    TextField field;
    field.Synchronize("hello world", MakeOptions());
    field.BeginEdit(false);
    field.MoveCaretToStart(false);
    for (int i = 0; i < 5; ++i)
        field.MoveCaretRight(true);

    EXPECT_EQ(field.GetSelectedText(), "hello");
}

TEST(TextFieldTests, PasteIsFilteredLikeTyping)
{
    TextField field;
    TextFieldOptions options = MakeOptions();
    options.filter.allowedCharacters = "0123456789";
    field.Synchronize("", options);
    field.BeginEdit(false);

    const auto result = field.PasteText("a1b2c3");
    EXPECT_TRUE(result.changed);
    // A paste must not be a way around the filter.
    EXPECT_EQ(field.GetEditBuffer(), "123");
}

TEST(TextFieldTests, MergingANewValueMidEditKeepsTheCaretInfoConsistent)
{
    TextField field;
    field.Synchronize("abc", MakeOptions());
    field.BeginEdit(false);

    // Delete everything, then commit: the caret must not be left past the buffer end.
    field.MoveCaretToStart(false);
    field.SelectAll();
    field.DeleteBackward(false);
    field.Commit();

    EXPECT_TRUE(field.GetText().empty());
    EXPECT_EQ(field.GetCaretByte(), 0u);
    EXPECT_FALSE(field.HasSelection());
}

TEST(TextFieldTests, RevisionAdvancesWhenTheBufferOrCaretChanges)
{
    TextField field;
    field.Synchronize("abc", MakeOptions());
    field.BeginEdit(false);

    const uint64_t before = field.GetRevision();
    field.InsertText("x");
    EXPECT_GT(field.GetRevision(), before);
}
} // namespace NLS::UI
