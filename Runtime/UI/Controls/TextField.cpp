#include "UI/Controls/TextField.h"
#include "UI/Controls/ControlGeometry.h"
#include "UI/Text/UITextMeasure.h"
#include "UI/Text/UITextHandle.h"
#include "UI/Text/UIImeBridge.h"
#include "UI/Text/UIFontAtlas.h"
#include "UI/Text/UITextUnicode.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <unordered_map>

namespace NLS::UI
{
namespace
{
// A byte starts a UTF-8 sequence when it is not a continuation byte (10xxxxxx). This
// is what makes boundary detection work without decoding: a continuation byte is never
// a legal caret position, so moving one byte at a time lands on a boundary.
bool IsLeadByte(const uint8_t value)
{
    return (value & 0xC0u) != 0x80u;
}

bool IsSpace(const uint8_t value)
{
    return value == ' ' || value == '\t' || value == '\n' || value == '\r';
}

size_t Utf8CodepointCount(const std::string_view text)
{
    size_t count = 0u;
    for (size_t index = 0u; index < text.size(); ++index)
    {
        if (IsLeadByte(static_cast<uint8_t>(text[index])))
            ++count;
    }
    return count;
}
} // namespace

namespace
{
// Parallel paint jobs publish geometry for the host cursor and IME.
// Function-local statics: a TextField that outlives this translation unit's
// statics still erases itself in its destructor, and a namespace-scope mutex may
// already be gone by then.
std::mutex& FieldGeometryMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::unordered_map<const TextField*, NLS::Maths::Rect>& TextFieldRects()
{
    static std::unordered_map<const TextField*, NLS::Maths::Rect> rects;
    return rects;
}

const TextField* g_focusedCaretField = nullptr;
NLS::Maths::Rect g_focusedCaretRect{};
uint64_t g_textFieldRectFrame = 0u;
} // namespace

TextField::TextField(std::string name, const NLS::Guid nodeGuid)
    : TextField(UIElementType::TextField, std::move(name), nodeGuid)
{
}

TextField::TextField(const UIElementType type, std::string name, const NLS::Guid nodeGuid)
    : UIElement(type, std::move(name), nodeGuid)
    , m_keyboard(m_editor, *this)
{
    // A text field receives routed key and text events, so it has to be hit-testable and focusable. Stated here
    // rather than inferred from the type tag by the base constructor.
    SetAccessibilityRole(UIAccessibilityRole::TextField);
    SetInteractive(true);
    AddClass("ui-text-field");
    auto cursorStyle = GetStyle();
    cursorStyle.cursor = UICursor::Text;
    SetStyle(cursorStyle);
}

TextField::~TextField()
{
    const std::lock_guard lock(FieldGeometryMutex());
    TextFieldRects().erase(this);
    if (g_focusedCaretField == this)
        g_focusedCaretField = nullptr;
}

NLS::Maths::Rect TextField::GetFocusedCaretClientRect()
{
    const std::lock_guard lock(FieldGeometryMutex());
    return g_focusedCaretField != nullptr ? g_focusedCaretRect : NLS::Maths::Rect{};
}

bool TextField::IsClientPointOverField(const NLS::Maths::Vector2 point)
{
    const std::lock_guard lock(FieldGeometryMutex());
    for (const auto& [field, rect] : TextFieldRects())
    {
        if (point.x >= rect.x && point.x <= rect.x + rect.width &&
            point.y >= rect.y && point.y <= rect.y + rect.height)
            return true;
    }
    return false;
}

void TextField::SetHoverBorderColor(const NLS::Maths::Color color)
{
    m_hoverBorderColor = color;
    MarkPaintDirtyForElement();
}

void TextField::SetFocusBorderColor(const NLS::Maths::Color color)
{
    m_focusBorderColor = color;
    MarkPaintDirtyForElement();
}

void TextField::SetSelectionColor(const NLS::Maths::Color color)
{
    m_selectionColor = color;
    Touch();
}

uint32_t TextField::CaretByteAtClientX(const float clientX, const bool nearest) const
{
    const float localX = clientX - GetSurfaceOrigin(*this).x - EffectiveTextPadding();
    if (localX <= 0.0f)
        return 0u;
    const auto& text = m_editor.GetText();
    uint32_t previous = 0u;
    float previousWidth = 0.0f;
    for (const auto& cluster : SegmentTextClusters(text))
    {
        UITextHandle prefix{ text.substr(0u, cluster.endByte) };
        prefix.SetFont(GetFontAssetId(), GetFontPixelSize());
        UITextGenerator::Generate(prefix, GetSharedUIFontAtlas(), 0u);
        const float width = prefix.GetLayout().width;
        const float boundary = nearest ? (previousWidth + width) * 0.5f : width;
        if (localX < boundary)
            return previous;
        previous = cluster.endByte;
        previousWidth = width;
    }
    return static_cast<uint32_t>(text.size());
}

void TextField::OnDefaultAction(UIEvent& event)
{
    // A disabled or read-only field consumed nothing, which leaves the event unhandled so the base's own type
    // branches could still act -- except they no longer exist for a text field, so this reports honestly that
    // nothing happened rather than claiming the keystroke.
    if (m_options.control.disabled || m_options.control.readOnly)
        return;

    const bool ctrlHeld = (event.modifiers & UIInputModifierControl) != 0u;
    const bool shiftHeld = (event.modifiers & UIInputModifierShift) != 0u;

    ControlResult result{};

    if (event.type == UIEventType::KeyDown && !m_editing)
    {
        result = BeginEdit(false);
        m_implicitEditing = true;
    }

    switch (event.type)
    {
    case UIEventType::PointerDown:
        // Clicking a field starts the edit immediately: the placeholder hides and the caret appears before the
        // first keystroke, which is what makes the control look focused rather than inert.
        {
            // Unity selects the whole value when a click enters the field, and only then: a press on a
            // field that is already editing places the caret where it was clicked. The pending flag is
            // what carries that decision to the release, because a press that turns into a drag must not
            // end up selecting everything.
            const bool wasEditing = m_editing;
            if (!m_editing)
                result = BeginEdit(false);
            m_selectAllOnPointerUp = !wasEditing && m_options.selectable;

            const uint32_t clicks = std::clamp(event.clickCount, 1u, 3u);
            const uint32_t caret = CaretByteAtClientX(event.position.x, clicks == 1u);
            m_editor.SetCaret(caret, clicks == 1u && shiftHeld);
            switch (clicks)
            {
            case 2u:
                if (m_options.selectable && DoubleClickSelectsWord())
                {
                    m_editor.SelectCurrentWord();
                    m_selectAllOnPointerUp = false;
                }
                break;
            case 3u:
                if (m_options.selectable && TripleClickSelectsLine())
                {
                    m_editor.SelectCurrentParagraph();
                    m_selectAllOnPointerUp = false;
                }
                break;
            default:
                break;
            }
            // A jitter move between down/up must not collapse a word/line range.
            m_pointerSelecting = clicks == 1u;
            event.requestPointerCapture = true;
            Touch();
        }
        break;

    case UIEventType::PointerMove:


        if (m_pointerSelecting && m_editing)
        {
            const uint32_t caret = CaretByteAtClientX(event.position.x);
            // SetSelection moves the caret too; calling SetCaret afterwards would
            // collapse the selection this drag is creating.
            m_editor.SetSelection(m_editor.GetSelectionAnchor(), caret);
            // A press that has grown into a selection gesture has already said what the user wants;
            // selecting everything on release would discard the range the drag just made.
            if (m_editor.GetSelectionAnchor() != caret)
                m_selectAllOnPointerUp = false;
            Touch();
        }
        break;

    case UIEventType::PointerUp:
        m_pointerSelecting = false;
        if (m_selectAllOnPointerUp && m_editing && m_options.selectable && !m_editor.GetText().empty())
        {
            // Selection is presentation, not a value change: reporting one here would make a numeric
            // field commit the number on the click that only meant to select it for typing.
            m_editor.SetSelection(static_cast<uint32_t>(m_editor.GetText().size()), 0u);
            result.active = true;
            Touch();
        }
        m_selectAllOnPointerUp = false;
        break;

    case UIEventType::TextInput:
        // Committed text from the platform, with the replace range the platform itself reported. Passing that range
        // through rather than recomputing it from the caret is what makes a dead key or a replacement handle correctly:
        // the platform knows which bytes it is replacing, and the field's own guess from the caret differs for
        // composition.
        result = CommitImeComposition(event.text, event.replaceBeforeBytes, event.replaceAfterBytes);
        break;

    case UIEventType::ImeCompositionUpdate:
        SetPendingComposition(event.text);
        result.active = true;
        break;

    case UIEventType::ImeCompositionCancel:
        ClearPendingComposition();
        break;

    case UIEventType::ImeCompositionCommit:
        // A completed composition: it replaces the range around the caret, which is the range the selection covers.
        {
            const auto info = GetCaretInfo();
            const uint32_t begin = info.HasSelection() ? info.selectionStartByte : m_editor.GetCaret();
            const uint32_t end = info.HasSelection() ? info.selectionEndByte : m_editor.GetCaret();
            result = CommitImeComposition(event.text, m_editor.GetCaret() - begin, end - m_editor.GetCaret());
        }
        break;

    case UIEventType::KeyDown:
        if (ctrlHeld && event.keyCode == 90u)
            result = Undo();
        else if (event.keyCode == 8u)
            result = DeleteBackward(ctrlHeld);
        else if (event.keyCode == 127u)
            result = DeleteForward(ctrlHeld);
        else if (event.keyCode == 37u)
            result = MoveCaretLeft(shiftHeld, ctrlHeld);
        else if (event.keyCode == 39u)
            result = MoveCaretRight(shiftHeld, ctrlHeld);
        else if (event.keyCode == 36u)
            result = MoveCaretToStart(shiftHeld);
        else if (event.keyCode == 35u)
            result = MoveCaretToEnd(shiftHeld);
        else if (event.keyCode == 13u)
        {
            // Enter means different things by mode, which is why it is the field's decision rather than the host's:
            // a text area inserts a newline, a single-line field commits, and a search box has already been writing
            // on every keystroke so there is nothing left to commit.
            if (m_options.commitMode == ETextFieldCommitMode::MultiLine)
                result = InsertText("\n");
            else
            {
                result = Commit();
                // A committed field reports the submission, which is what a host's "the user pressed Enter" handler
                // listens for.
                UIEvent submit = event;
                submit.type = UIEventType::Submit;
                submit.target = this;
                submit.currentTarget = this;
                submit.phase = UIEventPhase::Target;
                submit.consumed = false;
                submit.defaultPrevented = false;
                submit.propagationStopped = false;
                InvokeEventListeners(submit, true);
                InvokeEventListeners(submit, false);
            }
        }
        else if (event.keyCode == 27u)
        {
            // Escape reverts to the value the field held when editing began. In a text area it is the only way to
            // abandon an edit, because Enter inserts instead of committing.
            result = Cancel();
        }
        else if (event.keyCode == 65u && ctrlHeld)
            result = SelectAll();
        else
        {
            // Keys the shared handler owns -- arrows, word movement, backspace/delete and clipboard commands --
            // go through the same engine path as the immediate-mode field.
            KeyboardEventBase keyEvent(UIEventClass::KeyDown);
            keyEvent.keyCode = event.keyCode;
            keyEvent.modifiers = event.modifiers;
            keyEvent.isRepeat = event.isRepeat;
            m_keyboard.ExecuteDefaultActionAtTarget(keyEvent);
            if (keyEvent.IsDefaultPrevented())
            {
                event.defaultPrevented = true;
                Touch();
            }
            return;
        }
        break;

    default:
        return;
    }

    // Consumed when anything was done, so the base's own branches and any ancestor do not act on the same keystroke.
    // A keystroke that did nothing -- an arrow at the end of the buffer -- is still consumed: the field was asked
    // and it answered, including "I handled this and nothing moved".
    event.consumed = true;

    if (result.changed)
    {
        // The value is what a host binds to, so a change reports it rather than a click. Masked text reports the
        // buffer position that moved, not the masked characters, because a listener echoing the value back would
        // otherwise unmask it.
        UIEvent changed = event;
        changed.type = UIEventType::ValueChanged;
        changed.target = this;
        changed.currentTarget = this;
        changed.phase = UIEventPhase::Target;
        changed.consumed = false;
        changed.defaultPrevented = false;
        changed.propagationStopped = false;
        InvokeEventListeners(changed, true);
        InvokeEventListeners(changed, false);

        // The geometry may have changed with the content, so a longer value is a relayout and not only a repaint.
        MarkLayoutDirty();
        MarkPaintDirtyForElement();
    }
}


NLS::Maths::Vector2 TextField::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
{
    // The line height of the font the field draws with, and the width the text needs. An empty field still has a
    // line's height -- a field that collapsed to zero would be invisible until it had content.
    const float fontSize = static_cast<float>(GetFontPixelSize());
    const float lineHeight = fontSize > 0.0f ? fontSize * 1.25f : 20.0f;

    if (m_editor.GetText().empty())
        return { 0.0f, lineHeight };

    // A rough advance per character, as the button uses: exact advances need the font atlas, and a field whose width
    // matters is given one explicitly by its host.
    const float advance = fontSize > 0.0f ? fontSize * 0.6f : 10.0f;
    float width = static_cast<float>(m_editor.GetText().size()) * advance;

    // Capped at what is available, because a field wider than its host would push its siblings aside. The height
    // never grows: this is a single-line field, and wrapping is a decision for a multi-line control rather than
    // something to guess at here.
    if (availableContentSize.x > 0.0f)
        width = (std::min)(width, availableContentSize.x);

    return { width, lineHeight };
}

void TextField::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;

    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    const auto clipIndex = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());
    const auto& colour = GetStyle().color;
    const float opacity = (std::clamp)(GetStyle().opacity, 0.0f, 1.0f);
    const float textPadding = EffectiveTextPadding();
    const float fontSize = static_cast<float>(GetFontPixelSize());
    const float lineHeight = fontSize > 0.0f ? fontSize * 1.25f : 20.0f;

    {
        const std::lock_guard lock(FieldGeometryMutex());
        if (g_textFieldRectFrame != context.Snapshot().frameId)
        {
            g_textFieldRectFrame = context.Snapshot().frameId;
            TextFieldRects().clear();
        }
        TextFieldRects().insert_or_assign(this, rect);
        if (g_focusedCaretField == this && (!m_editing || !IsFocused()))
            g_focusedCaretField = nullptr;
    }

    const NLS::Maths::Color border = IsFocused() ? m_focusBorderColor : m_hoverBorderColor;
    if ((IsFocused() || IsHovered()) && border.a > 0.0f)
    {
        const auto alpha = border.a * opacity;
        context.Snapshot().AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + 1.0f,
            { border.r, border.g, border.b, alpha }, clipIndex, 0u, depth + 1u);
        context.Snapshot().AddQuad(rect.x, rect.y + rect.height - 1.0f, rect.x + rect.width, rect.y + rect.height,
            { border.r, border.g, border.b, alpha }, clipIndex, 0u, depth + 1u);
        context.Snapshot().AddQuad(rect.x, rect.y, rect.x + 1.0f, rect.y + rect.height,
            { border.r, border.g, border.b, alpha }, clipIndex, 0u, depth + 1u);
        context.Snapshot().AddQuad(rect.x + rect.width - 1.0f, rect.y, rect.x + rect.width, rect.y + rect.height,
            { border.r, border.g, border.b, alpha }, clipIndex, 0u, depth + 1u);
    }

    // A new revision means the caret moved or the edit began, which restarts the visible half of the blink instead
    // of leaving the caret hidden for the remainder of whatever cycle was already running.
    if (m_paintedRevision != m_revision)
    {
        m_paintedRevision = m_revision;
        m_caretBlinkEpoch = std::chrono::steady_clock::now();
    }

    // What is shown is the buffer, or the mask, or the placeholder when empty. GetDisplayText owns that decision --
    // a host that re-derived masking itself would get the password rule subtly different from the field's.
    const std::string shown = GetDisplayText();
    if (m_editing && m_composition.empty() && HasSelection())
    {
        const auto info = GetCaretInfo();
        const float fontPixels = static_cast<float>(GetFontPixelSize());
        const auto prefixWidth = [&](const uint32_t byteOffset)
        {
            const std::string prefix = shown.substr(0u, (std::min)(byteOffset,
                static_cast<uint32_t>(shown.size())));
            UITextHandle handle{ prefix };
            handle.SetFont(GetFontAssetId(), GetFontPixelSize());
            UITextGenerator::Generate(handle, GetSharedUIFontAtlas(), context.Snapshot().frameId);
            float width = handle.GetLayout().width;
            if (width <= 0.0f)
                width = MeasureTextWidth(prefix, GetFontPixelSize());
            if (width <= 0.0f)
                width = static_cast<float>(Utf8CodepointCount(prefix)) * fontPixels * 0.6f;
            return width;
        };
        const float selectionLeft = rect.x + textPadding + prefixWidth(info.selectionStartByte);
        const float selectionRight = rect.x + textPadding + prefixWidth(info.selectionEndByte);
        if (selectionRight > selectionLeft)
        {
            const std::array<float, 4> color { m_selectionColor.r, m_selectionColor.g,
                m_selectionColor.b, m_selectionColor.a * opacity };
            const float selectionTop = rect.y + (rect.height - lineHeight) * 0.5f;
            context.Snapshot().AddQuad(selectionLeft, selectionTop,
                selectionRight, selectionTop + lineHeight, color, clipIndex, 0u, depth);
        }
    }
    if (!shown.empty())
    {
        NLS::UI::UIDrawTextRun run;
        run.text = shown;
        run.x = rect.x + textPadding;
        run.y = rect.y + (rect.height - lineHeight) * 0.5f;
        run.width = rect.width - textPadding * 2.0f;
        run.height = lineHeight;
        run.fontSize = fontSize;
        run.fontStyle = GetStyle().fontStyle;
        run.color = { colour.r, colour.g, colour.b, colour.a * opacity };
        run.clipIndex = clipIndex;
        run.fontPixelSize = GetFontPixelSize();
        run.sortKey = depth;
        run.batchAnchor = static_cast<uint32_t>(context.Snapshot().batches.size());
        context.Snapshot().AddTextRun(std::move(run));
    }

    if (!m_editing || !IsFocused())
        return;

    const float advance = fontSize > 0.0f ? fontSize * kCaretAdvanceRatio : 8.0f;
    // Measure the actual prefix: m_editor.GetCaret() is a UTF-8 byte offset, so multiplying it by an advance put the caret past
    // 中文 (two glyphs, six bytes) by almost two character widths.
    std::string prefix;
    if (m_editing && !m_composition.empty())
    {
        // The visible composition sits at the selection range. The caret belongs after it, not at the
        // buffer offset before it; otherwise a two-character composition puts the caret between the glyphs.
        const auto info = GetCaretInfo();
        const uint32_t displayCaret = m_editor.GetCaret() >= m_editor.GetText().size()
            ? static_cast<uint32_t>(shown.size())
            : info.selectionStartByte + static_cast<uint32_t>(m_composition.size());
        prefix = shown.substr(0u, (std::min)(displayCaret, static_cast<uint32_t>(shown.size())));
    }
    else
    {
        prefix = m_editor.GetText().substr(0u,
            (std::min)(m_editor.GetCaret(), static_cast<uint32_t>(m_editor.GetText().size())));
    }
    UITextHandle prefixHandle{prefix};
    prefixHandle.SetFont(GetFontAssetId(), GetFontPixelSize());
    UITextGenerator::Generate(prefixHandle, GetSharedUIFontAtlas(), context.Snapshot().frameId);
    const float measuredCaretX = prefixHandle.GetLayout().width > 0.0f
        ? prefixHandle.GetLayout().width
        : MeasureTextWidth(prefix, GetFontPixelSize());
    const float caretX = rect.x + textPadding +
        (measuredCaretX > 0.0f ? measuredCaretX
            : advance * static_cast<float>(Utf8CodepointCount(prefix)));
    const float left = (std::min)((std::max)(caretX, rect.x + textPadding),
        rect.x + rect.width - textPadding - kCaretWidth);
    const float caretTop = rect.y + (rect.height - lineHeight) * 0.5f;

    // Report the caret for the IME candidate window even while the caret is in its invisible half; a candidate
    // window that jumped only when the caret happened to be drawn would flicker.
    {
        const std::lock_guard lock(FieldGeometryMutex());
        g_focusedCaretField = this;
        g_focusedCaretRect = {left, caretTop, kCaretWidth, lineHeight};
    }

    // Dear ImGui and native text controls use roughly a one-second cycle: visible for the first half, hidden for
    // the second. Reading a frame counter instead made the rate depend on the host's frame rate, which is why this
    // uses wall-clock time.
    const auto elapsed = std::chrono::steady_clock::now() - m_caretBlinkEpoch;
    const auto cycle = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() % 1000;
    // Keep the composition caret visible for the whole pre-edit: the candidate
    // list sits beside it and a blinking caret makes the anchor look unstable.
    if (m_composition.empty() && cycle >= 500)
        return;

    context.Snapshot().AddQuad(
        left, caretTop,
        left + kCaretWidth, caretTop + lineHeight,
        { colour.r, colour.g, colour.b, opacity },
        clipIndex, 0u, depth + 1u);
}


void TextField::Synchronize(std::string text, const TextFieldOptions& options)
{
    m_options = options;

    // An edit in progress owns the buffer, so a value arriving from the model must not
    // overwrite what the user is typing. This is the same rule the button follows: a
    // background change must not drop the gesture the user is making.
    if (!m_editing)
    {
        m_text = std::move(text);
        m_editor.SetText(m_text);
        m_editor.SetCaret(static_cast<uint32_t>(m_editor.GetText().size()));
        m_editor.ClearSelection();
        Touch();
    }
}

void TextField::SetTextProperty(std::string text)
{
    // Through Synchronize with the options already held, so the "an edit in progress owns the buffer" rule applies
    // unchanged: a document write during typing is held back rather than dropping the user's keystrokes.
    Synchronize(std::move(text), m_options);
}

std::string TextField::GetDisplayText() const
{
    std::string composed;
    if (m_editing && !m_composition.empty())
    {
        const auto& buffer = m_editor.GetText();
        const uint32_t start = (std::min)(m_editor.GetSelectionStart(), static_cast<uint32_t>(buffer.size()));
        const uint32_t end = (std::min)(m_editor.GetSelectionEnd(), static_cast<uint32_t>(buffer.size()));
        composed = buffer.substr(0u, start) + m_composition + buffer.substr(end);
    }
    const std::string& source = m_editing ? (m_composition.empty() ? m_editor.GetText() : composed) : m_text;

    // The placeholder stands in for an empty field, so it is only shown when there is
    // nothing else to show. Once the field is editing, hiding it is what leaves room for the caret.
    if (source.empty() && !m_options.placeholder.empty() && !m_editing)
        return m_options.placeholder;

    if (!m_options.masked)
        return source;

    // One mask character per visible character, not per byte: a masked field of a
    // Cyrillic name must not be eight characters long because it has sixteen bytes.
    std::string masked;
    // Count characters by walking lead bytes. Doing this once is cheap and keeps the
    // mask correct for any script.
    for (size_t index = 0; index < source.size(); ++index)
    {
        if (IsLeadByte(static_cast<uint8_t>(source[index])))
            masked.push_back('*');
    }
    return masked;
}

TextFieldCaretInfo TextField::GetCaretInfo() const
{
    TextFieldCaretInfo info{};
    info.caretByte = m_editor.GetCaret();
    info.selectionStartByte = (std::min)(m_editor.GetCaret(), m_editor.GetSelectionAnchor());
    info.selectionEndByte = (std::max)(m_editor.GetCaret(), m_editor.GetSelectionAnchor());
    return info;
}

bool TextField::HasSelection() const
{
    return m_editor.GetCaret() != m_editor.GetSelectionAnchor();
}

ControlResult TextField::BeginEdit(bool selectAll)
{
    ControlResult result{};
    if (m_options.control.disabled)
        return result;
    if (m_editing)
        return result;

    m_editing = true;
    m_implicitEditing = false;
    m_valueAtEditStart = m_text;
    const bool preserveSelection = !selectAll && m_editor.GetText() == m_text;
    const auto previousAnchor = m_editor.GetSelectionAnchor();
    const auto previousCaret = m_editor.GetCaret();
    m_editor.SetText(m_text);

    // Selecting everything is what makes tabbing into a field and typing replace the
    // value, which is the expected behaviour of a numeric or name field.
    if (selectAll)
        m_editor.SetSelection(static_cast<uint32_t>(m_editor.GetText().size()), 0u);
    else if (preserveSelection)
    {
        const auto size = static_cast<uint32_t>(m_editor.GetText().size());
        m_editor.SetSelection((std::min)(previousAnchor, size), (std::min)(previousCaret, size));
    }
    else
        m_editor.SetCaret(static_cast<uint32_t>(m_editor.GetText().size()));

    result.started = true;
    result.active = true;
    Touch();
    return result;
}

ControlResult TextField::Commit()
{
    return FinishEdit(true);
}

ControlResult TextField::Cancel()
{
    return FinishEdit(false);
}

ControlResult TextField::FinishEdit(bool commit)
{
    ControlResult result{};
    if (!m_editing)
        return result;

    m_editing = false;
    m_implicitEditing = false;
    m_composition.clear();

    if (commit || m_options.commitMode == ETextFieldCommitMode::Continuous)
    {
        const bool changed = m_text != m_editor.GetText();
        m_text = m_editor.GetText();
        result.completed = true;
        result.changed = changed;
        result.active = false;
        Touch();
        return result;
    }

    // Cancel restores the value the field held when editing began, not the last
    // committed one: a caller may have synchronized a new value mid-edit in Continuous
    // mode, and reverting to text the user never saw would be a surprise.
    m_editor.SetText(m_valueAtEditStart);
    m_editor.SetCaret(static_cast<uint32_t>(m_editor.GetText().size()));
    m_editor.ClearSelection();
    result.canceled = true;
    result.active = false;
    Touch();
    return result;
}

ControlResult TextField::InsertText(std::string_view text)
{
    ControlResult result{};
    if (m_options.control.readOnly || m_options.control.disabled)
        return result;
    if (text.empty())
        return result;

    // A field that is not editing still accepts text when it has focus, because a host
    // that forwards keystrokes to a focused field should not have to call BeginEdit
    // first. It starts an edit implicitly.
    if (!m_editing)
    {
        const auto begun = BeginEdit(false);
        if (m_options.control.disabled)
            return result;
        m_implicitEditing = true;
        result.Merge(begun);
    }

    return ReplaceSelectionWith(text).Merge(result);
}

ControlResult TextField::CommitImeComposition(std::string_view text,
    const uint32_t replaceBeforeBytes, const uint32_t replaceAfterBytes)
{
    ControlResult result{};
    if (m_options.control.readOnly || m_options.control.disabled)
        return result;

    if (!m_editing)
    {
        const auto begun = BeginEdit(false);
        if (m_options.control.disabled)
            return result;
        m_implicitEditing = true;
        result.Merge(begun);
    }

    m_composition.clear();

    // Explicit platform ranges are relative to the caret. With no explicit range,
    // normal text input replaces the current selection, including a selected name.
    if (replaceBeforeBytes != 0u || replaceAfterBytes != 0u)
    {
        const auto size = static_cast<uint32_t>(m_editor.GetText().size());
        uint32_t begin = m_editor.GetCaret() - std::min(m_editor.GetCaret(), replaceBeforeBytes);
        uint32_t end = m_editor.GetCaret() + std::min(size - m_editor.GetCaret(), replaceAfterBytes);
        while (begin > 0u && begin < size && !IsLeadByte(static_cast<uint8_t>(m_editor.GetText()[begin])))
            --begin;
        while (end < size && !IsLeadByte(static_cast<uint8_t>(m_editor.GetText()[end])))
            ++end;
        m_editor.SetSelection(begin, end);
        
    }
    result.Merge(ReplaceSelectionWith(text));
    return result;
}

void TextField::SetPendingComposition(std::string_view composition)
{
    if (m_composition == composition)
        return;
    m_composition.assign(composition);
    Touch();
    if (UIImeBridge* bridge = UIImeBridgeSystem::Get())
        bridge->SetCandidateRect(GetFocusedCaretClientRect());
}

void TextField::ClearPendingComposition()
{
    if (m_composition.empty())
        return;
    m_composition.clear();
    Touch();
    if (UIImeBridge* bridge = UIImeBridgeSystem::Get())
        bridge->Hide();
}

ControlResult TextField::ReplaceSelectionWith(std::string_view text)
{
    ControlResult result{};

    const auto info = GetCaretInfo();
    const size_t replacedBytes = info.selectionEndByte - info.selectionStartByte;
    const size_t retainedBytes = m_editor.GetText().size() - replacedBytes;

    // Filtering happens before insertion, character by character, so a rejected
    // character never reaches the buffer even for one frame. The walk is per codepoint
    // because a filter naming a multi-byte character must match it as a unit.
    std::string accepted;
    accepted.reserve(text.size());
    for (size_t index = 0; index < text.size(); )
    {
        size_t length = 1u;
        const uint8_t lead = static_cast<uint8_t>(text[index]);
        if ((lead & 0xE0u) == 0xC0u)
            length = 2u;
        else if ((lead & 0xF0u) == 0xE0u)
            length = 3u;
        else if ((lead & 0xF8u) == 0xF0u)
            length = 4u;
        if (index + length > text.size())
            length = 1u;

        const std::string_view character = text.substr(index, length);
        if (AcceptsCharacter(character))
            accepted.append(character.data(), character.size());
        index += length;
    }

    if (accepted.empty() && !info.HasSelection())
        return result;

    // Length cap in bytes: the only limit that actually bounds a buffer, since one
    // emoji is four bytes.
    if (m_options.filter.maxLengthBytes > 0u)
    {
        const uint64_t projected = static_cast<uint64_t>(retainedBytes) + accepted.size();
        if (projected > m_options.filter.maxLengthBytes)
        {
            const uint64_t room = m_options.filter.maxLengthBytes > retainedBytes
                ? m_options.filter.maxLengthBytes - retainedBytes
                : 0u;
            uint64_t keep = (std::min)(room, static_cast<uint64_t>(accepted.size()));
            // Truncate on a character boundary so a capped buffer never ends mid-sequence.
            while (keep > 0u && keep < accepted.size() &&
                !IsLeadByte(static_cast<uint8_t>(accepted[keep])))
            {
                --keep;
            }
            accepted.resize(static_cast<size_t>(keep));
        }
    }

    RecordUndoState();
    { m_editor.SetSelection(info.selectionStartByte, info.selectionStartByte + replacedBytes); m_editor.InsertText(accepted); }
    
    m_editor.ClearSelection();

    if (m_options.commitMode == ETextFieldCommitMode::Continuous)
        m_text = m_editor.GetText();

    result.changed = true;
    result.active = true;
    Touch();
    return result;
}

ControlResult TextField::DeleteRange(uint32_t beginByte, uint32_t endByte)
{
    ControlResult result{};
    if (m_options.control.readOnly || m_options.control.disabled)
        return result;

    const uint32_t size = static_cast<uint32_t>(m_editor.GetText().size());
    beginByte = (std::min)(beginByte, size);
    endByte = (std::min)(endByte, size);
    if (beginByte >= endByte)
        return result;

    RecordUndoState();
    { m_editor.SetSelection(beginByte, endByte); m_editor.DeleteSelection(); }
    

    if (m_options.commitMode == ETextFieldCommitMode::Continuous)
        m_text = m_editor.GetText();

    result.changed = true;
    result.active = true;
    Touch();
    return result;
}

ControlResult TextField::DeleteBackward(bool byWord)
{
    const auto info = GetCaretInfo();
    if (info.HasSelection())
        return DeleteRange(info.selectionStartByte, info.selectionEndByte);

    const uint32_t target = PreviousBoundary(m_editor.GetCaret(), byWord);
    return DeleteRange(target, m_editor.GetCaret());
}

ControlResult TextField::DeleteForward(bool byWord)
{
    const auto info = GetCaretInfo();
    if (info.HasSelection())
        return DeleteRange(info.selectionStartByte, info.selectionEndByte);

    const uint32_t target = NextBoundary(m_editor.GetCaret(), byWord);
    return DeleteRange(m_editor.GetCaret(), target);
}

ControlResult TextField::MoveCaretLeft(bool extendSelection, bool byWord)
{
    ControlResult result{};
    const uint32_t target = !extendSelection && HasSelection()
        ? m_editor.GetSelectionStart() : PreviousBoundary(m_editor.GetCaret(), byWord);
    if (target == m_editor.GetCaret() && (extendSelection || !HasSelection()))
        return result;
    m_editor.SetCaret(target, extendSelection);
    result.active = true;
    Touch();
    return result;
}

ControlResult TextField::MoveCaretRight(bool extendSelection, bool byWord)
{
    ControlResult result{};
    const uint32_t target = !extendSelection && HasSelection()
        ? m_editor.GetSelectionEnd() : NextBoundary(m_editor.GetCaret(), byWord);
    if (target == m_editor.GetCaret() && (extendSelection || !HasSelection()))
        return result;
    m_editor.SetCaret(target, extendSelection);
    result.active = true;
    Touch();
    return result;
}

ControlResult TextField::MoveCaretToStart(bool extendSelection)
{
    ControlResult result{};
    if (m_editor.GetCaret() == 0u && (extendSelection || !HasSelection()))
        return result;
    m_editor.SetCaret(0u, extendSelection);
    result.active = true;
    Touch();
    return result;
}

ControlResult TextField::MoveCaretToEnd(bool extendSelection)
{
    ControlResult result{};
    const uint32_t end = static_cast<uint32_t>(m_editor.GetText().size());
    if (m_editor.GetCaret() == end && (extendSelection || !HasSelection()))
        return result;
    m_editor.SetCaret(end, extendSelection);
    result.active = true;
    Touch();
    return result;
}

ControlResult TextField::SelectAll()
{
    ControlResult result{};
    if (!m_options.selectable)
        return result;
    if (m_editor.GetText().empty())
        return result;

    m_editor.SetSelection(static_cast<uint32_t>(m_editor.GetText().size()), 0u);
    result.active = true;
    Touch();
    return result;
}

ControlResult TextField::ClearSelection()
{
    ControlResult result{};
    if (!HasSelection())
        return result;

    m_editor.ClearSelection();
    result.active = true;
    Touch();
    return result;
}

ControlResult TextField::SetSelection(uint32_t anchorByte, uint32_t caretByte)
{
    ControlResult result{};
    const uint32_t size = static_cast<uint32_t>(m_editor.GetText().size());

    // Snapped to character boundaries the same way a pointer sample is, because a restored or assembled range can
    // arrive from anywhere -- a document, a host's own tracking -- and an offset inside a multi-byte sequence would
    // put the caret where no character starts.
    const auto snap = [this, size](uint32_t offset)
    {
        uint32_t clamped = (std::min)(offset, size);
        while (clamped > 0u && clamped < size && !IsLeadByte(static_cast<uint8_t>(m_editor.GetText()[clamped])))
            --clamped;
        return clamped;
    };

    const uint32_t anchor = snap(anchorByte);
    const uint32_t caret = snap(caretByte);

    if (anchor == m_editor.GetSelectionAnchor() && caret == m_editor.GetCaret())
        return result;

    m_editor.SetSelection(anchor, caret);
    
    result.active = true;
    result.changed = true;
    Touch();
    return result;
}

ControlResult TextField::SetCaretFromPointer(uint32_t byteOffset, bool extendSelection)
{
    ControlResult result{};
    const uint32_t size = static_cast<uint32_t>(m_editor.GetText().size());
    uint32_t clamped = (std::min)(byteOffset, size);

    // A pointer resolves to a pixel, which turns into an approximate byte offset that
    // can land inside a multi-byte sequence. Snapping back to the preceding boundary
    // keeps the caret from splitting a character.
    while (clamped > 0u && clamped < size &&
        !IsLeadByte(static_cast<uint8_t>(m_editor.GetText()[clamped])))
    {
        --clamped;
    }

    if (clamped == m_editor.GetCaret())
        return result;

    m_editor.SetCaret(clamped, extendSelection);
    // `changed` rather than only `active`: the caret moved, so a caller that paints a caret has to repaint. The old
    // fields reported only `active`, which meant a host that checked `changed` -- the field a caller reads to
    // decide whether to invalidate -- was told nothing had happened while the caret had visibly moved.
    result.active = true;
    result.changed = true;
    Touch();
    return result;
}

std::string TextField::GetSelectedText() const
{
    const auto info = GetCaretInfo();
    if (!info.HasSelection())
        return {};
    return m_editor.GetText().substr(info.selectionStartByte, info.selectionEndByte - info.selectionStartByte);
}

ControlResult TextField::PasteText(std::string_view text)
{
    // Paste is an insert: the filtering and the length cap apply to it exactly as they
    // apply to typing, which is why it goes through the same path.
    return InsertText(text);
}

uint32_t TextField::PreviousBoundary(uint32_t offset, bool byWord) const
{
    if (offset == 0u)
        return 0u;

    uint32_t index = offset;
    // Skip back over one character at least, then -- for a word move -- over any run of
    // spaces and then the run of non-spaces before them. Skipping the character first
    // is what makes ctrl-left at the end of a word move to the start of that word
    // rather than to the end of the previous one.
    index = index > 0u ? index - 1u : 0u;
    while (index > 0u && !IsLeadByte(static_cast<uint8_t>(m_editor.GetText()[index])))
        --index;

    if (byWord)
    {
        while (index > 0u && IsSpace(static_cast<uint8_t>(m_editor.GetText()[index - 1u])))
            --index;
        while (index > 0u && !IsSpace(static_cast<uint8_t>(m_editor.GetText()[index - 1u])))
            --index;
        // Re-anchor onto a boundary in case the word walk landed inside a sequence.
        while (index > 0u && !IsLeadByte(static_cast<uint8_t>(m_editor.GetText()[index])))
            --index;
    }
    return index;
}

uint32_t TextField::NextBoundary(uint32_t offset, bool byWord) const
{
    const uint32_t size = static_cast<uint32_t>(m_editor.GetText().size());
    if (offset >= size)
        return size;

    uint32_t index = offset + 1u;
    while (index < size && !IsLeadByte(static_cast<uint8_t>(m_editor.GetText()[index])))
        ++index;

    if (byWord)
    {
        while (index < size && IsSpace(static_cast<uint8_t>(m_editor.GetText()[index])))
            ++index;
        while (index < size && !IsSpace(static_cast<uint8_t>(m_editor.GetText()[index])))
        {
            ++index;
            while (index < size && !IsLeadByte(static_cast<uint8_t>(m_editor.GetText()[index])))
                ++index;
        }
        while (index < size && IsSpace(static_cast<uint8_t>(m_editor.GetText()[index])))
            ++index;
    }
    return (std::min)(index, size);
}

bool TextField::AcceptsCharacter(std::string_view character) const
{
    if (character.empty())
        return false;

    const auto& filter = m_options.filter;
    if (!filter.rejectedCharacters.empty() && filter.rejectedCharacters.find(character) != std::string::npos)
        return false;
    if (!filter.allowedCharacters.empty() && filter.allowedCharacters.find(character) == std::string::npos)
        return false;
    return true;
}

void TextField::ClampCaret()
{
    const uint32_t size = static_cast<uint32_t>(m_editor.GetText().size());
    m_editor.SetSelection((std::min)(m_editor.GetSelectionAnchor(), size), (std::min)(m_editor.GetCaret(), size));
    
}

void TextField::ResetSelection()
{
    m_editor.ClearSelection();
}

namespace
{
    // How many buffer states a field keeps. A text field offers an undo, not a document history: eight steps covers
    // the "I typed a few characters and want them back" case that is the whole use of Ctrl+Z in a field, and the cap
    // keeps a long session from accumulating every keystroke.
    constexpr size_t kUndoHistoryLimit = 8u;
}

void TextField::RecordUndoState()
{
    // An identical state is not pushed. Two operations that left the buffer the same -- a rejected character, a
    // delete at the start -- would otherwise make Ctrl+Z appear to do nothing while consuming a step.
    if (!m_undoHistory.empty() && m_undoHistory.back() == m_editor.GetText())
        return;

    m_undoHistory.push_back(m_editor.GetText());
    if (m_undoHistory.size() > kUndoHistoryLimit)
        m_undoHistory.erase(m_undoHistory.begin());
}

ControlResult TextField::Undo()
{
    ControlResult result{};

    if (m_undoHistory.empty())
        return result;

    // The caret goes to the end of the restored text rather than back to where it was: the position it had belongs to
    // a buffer that no longer exists, and clamping it would put the caret somewhere the user did not leave it.
    m_editor.SetText(m_undoHistory.back());
    m_undoHistory.pop_back();
    m_editor.SetCaret(static_cast<uint32_t>(m_editor.GetText().size()));
    m_editor.ClearSelection();

    if (m_options.commitMode == ETextFieldCommitMode::Continuous)
        m_text = m_editor.GetText();

    result.changed = true;
    result.active = true;
    Touch();
    return result;
}

void TextField::UpdateText(const std::string_view value)
{
    // The shared keyboard handler edits this same engine. Feeding its unchanged
    // buffer through SetText would reset both caret and anchor to the text end.
    if (value != m_editor.GetText())
        m_editor.SetText(std::string(value));
    if (m_options.commitMode == ETextFieldCommitMode::Continuous)
        m_text = m_editor.GetText();
    Touch();
}

std::string TextField::CullString(const std::string_view value) const
{
    std::string culled(value);
    if (m_options.filter.maxLengthBytes > 0u && culled.size() > m_options.filter.maxLengthBytes)
        culled.resize(m_options.filter.maxLengthBytes);
    return culled;
}

bool TextField::AcceptCharacter(const uint32_t codepoint) const
{
    if (codepoint < 0x80u)
    {
        const std::string character(1u, static_cast<char>(codepoint));
        return AcceptsCharacter(character);
    }
    // Non-ASCII filters are applied as UTF-8 bytes; the field's filter string is itself UTF-8.
    std::string encoded;
    if (codepoint < 0x800u)
    {
        encoded.push_back(static_cast<char>(0xc0u | (codepoint >> 6u)));
        encoded.push_back(static_cast<char>(0x80u | (codepoint & 0x3fu)));
    }
    else
    {
        encoded.push_back(static_cast<char>(0xe0u | (codepoint >> 12u)));
        encoded.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3fu)));
        encoded.push_back(static_cast<char>(0x80u | (codepoint & 0x3fu)));
    }
    return AcceptsCharacter(encoded);

}
}
