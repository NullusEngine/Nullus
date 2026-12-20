#pragma once

#include <chrono>
#include "Reflection/Macros.h"

#include "UI/Controls/ControlResult.h"
#include "UI/Core/UIElement.h"
#include "UI/Text/UITextEditorEngine.h"
#include "UI/Text/ITextInputField.h"
#include "UI/Text/UIKeyboardTextEditor.h"

// After UIElement.h, deliberately: that header includes its own generated header, which defines CURRENT_FILE_ID and
// leaves it defined. A GENERATED_BODY() reached before this include expands to UIElement's body instead of
// this class's, and the compiler reports it as an unknown override specifier at the constructor.
#include "Controls/TextField.generated.h"
#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::UI
{
// How a field's caret is drawn. Named rather than inlined because the paint and the demo that checks it both read
// them: a caret that is a character's width off still marks the position, but one wider than the check expects is
// indistinguishable from a selection highlight.
inline constexpr float kCaretAdvanceRatio = 0.6f;
inline constexpr float kCaretWidth = 1.5f;
// The inset between the field's edge and its text, painted and hit-tested alike: the text
// fields start their text a few pixels inside the border, and a caret painted at one inset but
// placed by clicks at another would sit off the glyph the user clicked.
inline constexpr float kTextPadding = 5.0f;

// What a text field does when the user presses Enter or the field loses focus.
enum class ETextFieldCommitMode : uint8_t
{
    // Enter commits, Escape reverts to the value the field held when it gained focus.
    // The ordinary single-line field.
    SingleLine,
    // Enter inserts a newline rather than committing; only Escape and focus loss end
    // the edit. A text area.
    MultiLine,
    // The value is written on every keystroke and there is no separate commit step.
    // Used where an undo entry per keystroke would be noise -- a search box.
    Continuous
};

// Which characters the field accepts. Filtering is part of the field rather than the
// host because a host that filtered after the fact would have already shown the user
// an invalid character for one frame.
struct TextFieldFilter
{
    // Rejected characters never enter the buffer. Empty means "accept everything".
    std::string rejectedCharacters{};
    // Only these characters enter, when non-empty. Applied after rejectedCharacters.
    std::string allowedCharacters{};
    // Maximum length in *bytes*, not characters. A caller that means "characters"
    // should compute the byte budget from its own font metrics, because one emoji is
    // four bytes and limiting by bytes is the only limit that bounds a buffer.
    uint32_t maxLengthBytes = 0u;
};

// Everything about how one field behaves. Presentation stays with the host.
struct TextFieldOptions
{
    ETextFieldCommitMode commitMode = ETextFieldCommitMode::SingleLine;
    ControlOptions control{};
    TextFieldFilter filter{};

    // The text shown when the buffer is empty. Not part of the value: committing an
    // untouched placeholder field commits the empty string.
    std::string placeholder{};

    // A password-style field shows a mask instead of its text. The buffer keeps the
    // real value; only the display is masked, which is why the field reports both.
    bool masked = false;

    // Whether a selection is allowed. A numeric-ish field often is, a password field
    // usually is not; both are host decisions expressed here.
    bool selectable = true;

    // Tab moves focus to the next control instead of inserting a tab character.
    // Multi-line fields invert this by default at the host's discretion.
    bool tabMovesFocus = true;

    // Extra inset between the field's edge and its text, in logical points. A field that
    // reserves leading space for a caption drawn inside its box (a vector component's axis
    // letter) raises this so the text starts after the caption, and clicks map to the same
    // offset the text is painted at.
    float textPadding = 0.0f;
};

// What the field reports about a pointer sample, so a host can draw a caret and a
// selection without re-measuring the text.
struct TextFieldCaretInfo
{
    // Caret position in bytes from the start of the buffer.
    uint32_t caretByte = 0u;
    // Selection in bytes; the two are equal when there is no selection.
    uint32_t selectionStartByte = 0u;
    uint32_t selectionEndByte = 0u;
    [[nodiscard]] bool HasSelection() const { return selectionStartByte != selectionEndByte; }
};

// A text field's editing state machine.
//
// What it owns: the buffer, the caret, the selection, the undo history of the edit in
// progress, the IME composition being built, and the filtering rules. What it does not
// own: measuring glyphs, drawing, the clipboard, or the platform IME window. A host
// provides those, which is what lets the same field run in an editor panel and in a
// runtime canvas.
//
// Offsets are byte offsets everywhere, deliberately. The platform IME reports its
// committed-string replacement in bytes, and a field that converted to character
// indices at the boundary would have to convert back for every edit -- and would be
// wrong for combining marks, which have no single character index. The helpers here
// do the UTF-8 walking so a caller never has to.
// A text field: an element that owns an edit session.
//
// ---- What this used to be ---------------------------------------------------
//
// A controller class with no element. A host held the TextField, a separate UIElement carried
// UIElementType::TextField, and the element carried its OWN text, cursor, selection anchor and undo stack in the
// shared ElementData payload while the field carried its own. Two copies of one edit session, kept in step by a
// bridge -- TextEditService -- whose own comment says it plainly: "nothing keeps the two in step", and it had zero
// production callers, only tests.
//
// The element's copy also did its UTF-8 arithmetic by hand in three branches of UIElement::PerformDefaultAction,
// while the field had already done it correctly and tested it.
//
// ---- What it is now ---------------------------------------------------------
//
// A UIElement subclass. One buffer, one caret, one selection, one undo history, and its own OnDefaultAction decides
// what a keystroke means. TextEditService is deleted rather than adapted: it existed to reconcile the duplicate that
// no longer exists.
//
// ---- What is still the host's ---------------------------------------
//
// Resolving a pointer position to a byte offset. The field does not measure glyphs; it takes a byte offset and the
// host converts. That division is deliberate and survives this refactor: text measurement needs the font atlas and
// editing needs the buffer, and a field that measured its own glyphs would have to own a text shaper.
CLASS(NLS_UI_API TextField, ElementType("TextField")) : public UIElement, public ITextInputField
{
public:
    // Metaparser registration; expands to nothing in a normal build.
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new TextField(std::move(name), nodeGuid);
    }

    TextField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
    ~TextField();

    TextField(const TextField&) = delete;
    TextField& operator=(const TextField&) = delete;

    // Takes the host's current values. As with the button, this does not disturb an
    // edit in progress: an undo or a model reload arriving while the user types must
    // not discard what they have typed.
    void Synchronize(std::string text, const TextFieldOptions& options);

    [[nodiscard]] const TextFieldOptions& GetOptions() const { return m_options; }

    // The committed value, which is what the host should read. It changes only on
    // commit, not while the user types, unless the mode is Continuous.
    [[nodiscard]] const std::string& GetText() const override
    {
        return m_implicitEditing && m_editing ? m_editor.GetText() : m_text;
    }
    void SetText(std::string text) override { SetTextProperty(std::move(text)); }
    // The committed value, written by a document. Goes through Synchronize with the options already held, so the rule
    // that an in-progress edit owns the buffer still applies: a model value arriving while the user is typing must not
    // overwrite what they are typing. GetText is the getter the property binds.
    void SetTextProperty(std::string text);

    // What is currently in the buffer, including an in-progress edit.
    [[nodiscard]] const std::string& GetEditBuffer() const { return m_editor.GetText(); }
    // What should be drawn: the buffer, or a mask, or the placeholder when empty. The
    // host draws exactly this and does not re-derive masking.
    [[nodiscard]] std::string GetDisplayText() const;

    /**
     * @brief Reads the caret after painting, including the invisible half of the blink.
     * @return Panel-local logical rectangle, empty if the field is not editing with focus.
     */
    [[nodiscard]] NLS::Maths::Rect GetCaretRect() const;

    // True while the pointer is over any painted text field. The host uses it to switch to an I-beam cursor without
    // owning a parallel list of control rectangles.
    [[nodiscard]] static bool IsClientPointOverField(NLS::Maths::Vector2 point);

    // Optional feedback borders. The defaults are transparent, so editor fields that do not opt in keep the plain
    // background treatment.
    void SetHoverBorderColor(NLS::Maths::Color color);
    void SetFocusBorderColor(NLS::Maths::Color color);
    void SetSelectionColor(NLS::Maths::Color color);

    [[nodiscard]] TextFieldCaretInfo GetCaretInfo() const;

    // ITextInputField
    [[nodiscard]] bool HasFocus() const override { return IsFocused(); }
    [[nodiscard]] bool HasMouseCapture() const override { return m_mouseCapture; }
    void CaptureMouse() override { m_mouseCapture = true; }
    void ReleaseMouse() override { m_mouseCapture = false; }
    void SyncTextEngine() override {}
    void UpdateText(std::string_view value) override;
    [[nodiscard]] std::string CullString(std::string_view value) const override;
    [[nodiscard]] bool AcceptCharacter(uint32_t codepoint) const override;
    [[nodiscard]] bool DoubleClickSelectsWord() const override { return true; }
    [[nodiscard]] bool TripleClickSelectsLine() const override { return true; }
    [[nodiscard]] bool IsEditing() const { return m_editing; }
    [[nodiscard]] bool HasSelection() const;
    [[nodiscard]] bool HasPendingComposition() const { return !m_composition.empty(); }
    [[nodiscard]] const std::string& GetCompositionText() const { return m_composition; }
    // A focused, editing field paints a caret whose visibility comes from wall-clock time. A host that caches whole
    // frames must keep rebuilding while that is true, or the caret freezes in whichever half of the blink it had.
    [[nodiscard]] bool HasTimeBasedPaint() const override
    {
        return IsFocused() && m_editing && m_composition.empty();
    }
    // A text field can blink at any time after focus, so the automatic subtree-cache policy keeps it out of a cached
    // subtree even while it is currently idle.
    [[nodiscard]] bool CanPaintFromTime() const override { return true; }

    // Starts editing. `selectAll` is what a host passes when the user tabs into a field
    // and the whole value should be replaced by the first keystroke.
    [[nodiscard]] ControlResult BeginEdit(bool selectAll = true);
    // Ends editing, keeping the buffer as the value. Returns the commit result.
    [[nodiscard]] ControlResult Commit();
    // Ends editing, restoring the value the field held when editing began.
    [[nodiscard]] ControlResult Cancel();

    // Committed text from the platform: a plain keystroke or a completed IME commit.
    // The two entry points are separate because composed text replaces a range around
    // the caret while a keystroke inserts at it.
    [[nodiscard]] ControlResult InsertText(std::string_view text);
    [[nodiscard]] ControlResult CommitImeComposition(std::string_view text,
        uint32_t replaceBeforeBytes, uint32_t replaceAfterBytes);

    // The composition currently being built, before the platform commits it. A field
    // shows it underlined so the user sees what the IME is about to produce.
    void SetPendingComposition(std::string_view composition);
    void ClearPendingComposition();

    // Named editing operations. Each reports `changed` when it did something, so a host
    // can tell an arrow key that moved the caret from one that hit the edge.
    [[nodiscard]] ControlResult MoveCaretLeft(bool extendSelection = false, bool byWord = false);
    [[nodiscard]] ControlResult MoveCaretRight(bool extendSelection = false, bool byWord = false);
    [[nodiscard]] ControlResult MoveCaretToStart(bool extendSelection = false);
    [[nodiscard]] ControlResult MoveCaretToEnd(bool extendSelection = false);
    [[nodiscard]] ControlResult SelectAll();
    [[nodiscard]] ControlResult ClearSelection();

    // Deletes the selection, or the character before the caret when there is none. A
    // word-level variant exists because deleting "hello" one character at a time is
    // what makes a text field feel hostile.
    [[nodiscard]] ControlResult DeleteBackward(bool byWord = false);
    [[nodiscard]] ControlResult DeleteForward(bool byWord = false);

    // The caret placed by a pointer sample, given as a byte offset into the buffer.
    // The host resolves the pixel position to a byte offset using its own glyph
    // metrics; the field does not measure text.
    [[nodiscard]] ControlResult SetCaretFromPointer(uint32_t byteOffset, bool extendSelection = false);

    // Both ends of a selection at once, for a caller that already knows them.
    //
    // SetCaretFromPointer with an extension moves the caret and leaves the anchor where the field last put it,
    // which is right for a pointer still being dragged: the anchor is where the drag started. It is wrong for a
    // caller that has finished and is handing over a resolved range -- a selection restored from a document, or
    // one assembled by a host that tracked both ends itself. Without this entry point such a caller had to fake
    // a drag to reach the state, which left the anchor wherever the field happened to be.
    //
    // Both offsets are clamped against the buffer and never past each other, so the pair is always a valid range.
    [[nodiscard]] ControlResult SetSelection(uint32_t anchorByte, uint32_t caretByte);

    // Text the host should put on the clipboard, and the paste entry point. The field
    // does not touch the clipboard itself: that is a platform service and reaching for
    // it here would make the field untestable.
    [[nodiscard]] std::string GetSelectedText() const;
    [[nodiscard]] ControlResult PasteText(std::string_view text);

    // Steps the edit buffer back to the state before the last buffer-changing operation.
    //
    // The history is of the BUFFER, not of the committed value. A cancelled field gets its value back from
    // m_valueAtEditStart, so an undo entry kept across a cancel would restore text the user already reverted; Commit
    // and Cancel both clear it for that reason.
    //
    // Returns `changed` when it stepped back, so a host can tell a Ctrl+Z that undid something from one that found an
    // empty history.
    [[nodiscard]] ControlResult Undo();
    [[nodiscard]] bool CanUndo() const { return !m_undoHistory.empty(); }
    // How many steps remain. Exposed for a test and for a host that wants to disable a menu entry.
    [[nodiscard]] size_t GetUndoDepth() const { return m_undoHistory.size(); }

    // The caret as a byte offset, for a host that needs to position an IME candidate
    // window. Valid whether or not the field is editing.
    [[nodiscard]] uint32_t GetCaretByte() const { return m_editor.GetCaret(); }

    // The selection's other end, as a byte offset. Valid whether or not the field is
    // editing: a field that is not editing has both ends equal, which reports "no
    // selection" without a separate query.
    //
    // Exposed beside the caret rather than inferred from a HasSelection boolean because a
    // painter needs the pair: a host that knew only "there is a selection" would have to
    // guess which direction it runs from the caret.
    [[nodiscard]] uint32_t GetSelectionAnchorByte() const { return m_editor.GetSelectionAnchor(); }

    // Bumped whenever the buffer, caret or selection changes, so a host can skip
    // re-measuring the text on frames where nothing moved.
    [[nodiscard]] uint64_t GetRevision() const { return m_revision; }

protected:
    // For subclasses that carry their own element type (TextArea): the type tag is the only
    // difference, everything else -- caret, IME, painting -- is the text field's own.
    TextField(UIElementType type, std::string name, NLS::Guid nodeGuid);

    // The inset the painted text and the click-to-caret mapping share. A search field, whose
    // icon occupies the left of the box, overrides it so its text starts after the icon.
    [[nodiscard]] virtual float InnerTextPadding() const { return kTextPadding; }

    // The inset in effect: the control's own plus the options' leading-space reservation.
    // Painted text, caret and hit testing all read this one value, so a field with a caption
    // inside its box cannot place its caret at a different offset from its glyphs.
    [[nodiscard]] float EffectiveTextPadding() const
    {
        return InnerTextPadding() + (m_options.textPadding > 0.0f ? m_options.textPadding : 0.0f);
    }

    // A text field's intrinsic size is its line of text, so a field with no explicit width still shows what it holds.
    [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;

    // What a keystroke, a committed composition or a text input means to this control.
    //
    // The three branches UIElement::PerformDefaultAction used to own, now the field's own -- and delegating to the
    // operations above rather than re-walking UTF-8 by hand, which the element's copy did wrong in places the field
    // had already got right.
    void OnDefaultAction(UIEvent& event) override;

    // The text the field holds, and the caret when it has focus.
    //
    // The field draws itself now rather than relying on UIElement's text branch, which had to be reached by a type
    // tag and could not know a field's caret. Without a caret a focused field gives no sign that typing is going
    // anywhere -- the characters arrive and the box says nothing, which reads as input being ignored.
    void OnPaint(UiPaintContext& context) const override;

    // This field is the element that wants raw text. Asked by the keyboard router of the focused element, so the
    // answer has to be the element's own rather than a tag somewhere above it.
    [[nodiscard]] bool AcceptsTextInput() const override { return true; }

    // The element's GetEditableText asks this. What the user has typed so far, which is this field's buffer and
    // not the text any element draws.
    [[nodiscard]] bool TryGetEditableTextHook(std::string& outValue) const override
    {
        outValue = m_editor.GetText();
        return true;
    }

private:
    void ResetSelection();
    void ClampCaret();

    // Pushes the current buffer onto the undo history, dropping the oldest entry past the cap.
    //
    // Called immediately BEFORE a buffer mutation, so what is pushed is the state to return to rather than the state
    // the mutation produced.
    void RecordUndoState();

    // Returns the byte offset of the character boundary before/after `offset`, or
    // `offset` itself at an edge. UTF-8 walking lives here so callers never index into
    // the middle of a multi-byte sequence.
    [[nodiscard]] uint32_t PreviousBoundary(uint32_t offset, bool byWord) const;
    [[nodiscard]] uint32_t NextBoundary(uint32_t offset, bool byWord) const;

    [[nodiscard]] bool AcceptsCharacter(std::string_view character) const;
    [[nodiscard]] ControlResult ReplaceSelectionWith(std::string_view text);
    [[nodiscard]] ControlResult DeleteRange(uint32_t beginByte, uint32_t endByte);
    [[nodiscard]] ControlResult FinishEdit(bool commit);
    void Touch() { ++m_revision; }
    [[nodiscard]] uint32_t CaretByteAtClientX(float clientX, bool nearest = true) const;

    // The committed value is what a document owns. The buffer beside it is the user's in-progress typing -- an edit
    // session, not saved state -- so it is deliberately not a property: a document that restored a half-typed value
    // would come back mid-keystroke. Getter reads m_text, not the buffer.
    PROPERTY(DisplayName("Text"), Getter(GetText), Setter(SetTextProperty))
    std::string m_text{};

    UITextEditorEngine m_editor{};
    UIKeyboardTextEditor m_keyboard;
    UIClipboard* m_clipboard = nullptr;
    bool m_mouseCapture = false;
    TextFieldOptions m_options{};


    // Selection anchor. The caret is the moving end, so the selection is the range
    // between the two rather than a stored pair -- extending a selection is then just
    // moving the caret.


    std::string m_composition{};
    std::string m_valueAtEditStart{};

    bool m_editing = false;
    bool m_implicitEditing = false;
    bool m_pointerSelecting = false;
    // Set by a press that enters the field and cleared by anything that means the press was a
    // placement gesture instead: a drag, a double or triple click, or the release itself.
    bool m_selectAllOnPointerUp = false;
    NLS::Maths::Color m_selectionColor { 0.28f, 0.55f, 0.85f, 0.58f };
    uint64_t m_revision = 0u;
    // Paint-local blink state. The revision detects an edit or caret move and restarts the visible half-second.
    mutable NLS::Maths::Rect m_caretRect{};
    mutable uint64_t m_paintedRevision = 0u;
    mutable std::chrono::steady_clock::time_point m_caretBlinkEpoch{};
    NLS::Maths::Color m_hoverBorderColor{0, 0, 0, 0};
    NLS::Maths::Color m_focusBorderColor{0, 0, 0, 0};

    // The buffer states Undo() can step back to, oldest first. Bounded, because a text field is not a document
    // editor: a history that grew without limit would hold every keystroke of a long session in memory for a control
    // that offers a single step back.
    std::vector<std::string> m_undoHistory{};
};
} // namespace NLS::UI
