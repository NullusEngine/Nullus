#include "UI/Controls/TextField.h"
#include "UI/Controls/ControlGeometry.h"
#include "UI/Text/UITextMeasure.h"
#include "UI/Text/UITextHandle.h"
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
// Parallel paint jobs publish hit rectangles for the host cursor.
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
    m_editor.SetInputFilter([this](std::string_view value)
                            { return CullString(value); });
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
}

NLS::Maths::Rect TextField::GetCaretRect() const
{
    return IsFocused() && m_editing && IsVisibleInHierarchy() && GetStyle().enabled && !m_options.control.readOnly && !m_options.control.disabled ? m_caretRect : NLS::Maths::Rect{};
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
    if (event.type == UIEventType::FocusLost)
    {
        ClearPendingComposition();
        return;
    }
    if (m_options.control.disabled || m_options.control.readOnly)
        return;

    const bool ctrlHeld = (event.modifiers & UIInputModifierControl) != 0u;
    const bool shiftHeld = (event.modifiers & UIInputModifierShift) != 0u;

    ControlResult result{};

    if (!m_editing && (event.type == UIEventType::KeyDown || event.type == UIEventType::ImeCompositionUpdate))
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
            m_editor.SelectAll();
            result.active = true;
            Touch();
        }
        m_selectAllOnPointerUp = false;
        break;

    case UIEventType::TextInput:
    case UIEventType::ImeCompositionCommit:
        result = CommitImeComposition(event.text, event.replaceBeforeBytes, event.replaceAfterBytes);
        break;

    case UIEventType::ImeCompositionUpdate:
        SetPendingComposition(event.text);
        result.active = true;
        break;

    case UIEventType::ImeCompositionCancel:
        ClearPendingComposition();
        break;

    case UIEventType::KeyDown:
        if (event.keyCode == 13u)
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
        else
        {
            const auto key = static_cast<UITextKey>(event.keyCode);
            if (ctrlHeld && ((!m_options.selectable && key == UITextKey::A) || (m_options.masked && (key == UITextKey::C || key == UITextKey::X))))
            {
                event.consumed = true;
                return;
            }
            const auto before = GetCaretInfo();
            const auto revision = m_editor.GetEditRevision();
            if (!m_keyboard.HandleKeyDown(key, event.modifiers, event.isRepeat))
                return;
            result = revision != m_editor.GetEditRevision() ? ApplyEdit(true) : ApplyMovement(before);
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
    m_caretRect = {};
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
    if (m_editing && !HasPendingComposition() && HasSelection())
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
    if (m_editing && HasPendingComposition())
    {
        // The visible composition sits at the selection range. The caret belongs after it, not at the
        // buffer offset before it; otherwise a two-character composition puts the caret between the glyphs.
        const auto info = GetCaretInfo();
        const uint32_t displayCaret = m_editor.GetCaret() >= m_editor.GetText().size() ? static_cast<uint32_t>(shown.size()) : info.selectionStartByte + static_cast<uint32_t>(GetCompositionText().size());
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

    // Keep the candidate anchor stable while the painted caret blinks.
    m_caretRect = {left, caretTop, kCaretWidth, lineHeight};

    // Dear ImGui and native text controls use roughly a one-second cycle: visible for the first half, hidden for
    // the second. Reading a frame counter instead made the rate depend on the host's frame rate, which is why this
    // uses wall-clock time.
    const auto elapsed = std::chrono::steady_clock::now() - m_caretBlinkEpoch;
    const auto cycle = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() % 1000;
    // Keep the composition caret visible for the whole pre-edit: the candidate
    // list sits beside it and a blinking caret makes the anchor look unstable.
    if (!HasPendingComposition() && cycle >= 500)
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
    const auto source = m_editing ? m_keyboard.PreDrawCursor(m_editor.GetText()) : m_text;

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
    info.selectionStartByte = m_editor.GetSelectionStart();
    info.selectionEndByte = m_editor.GetSelectionEnd();
    return info;
}

bool TextField::HasSelection() const
{
    return m_editor.HasSelection();
}

ControlResult TextField::BeginEdit(bool selectAll)
{
    ControlResult result{};
    if (m_options.control.disabled)
        return result;
    if (m_editing)
        return result;

    m_editing = true;
    m_caretRect = {};
    m_implicitEditing = false;
    m_valueAtEditStart = m_text;
    const bool preserveSelection = !selectAll && m_editor.GetText() == m_text;
    const auto previousAnchor = m_editor.GetSelectionAnchor();
    const auto previousCaret = m_editor.GetCaret();
    m_editor.SetText(m_text);

    // Selecting everything is what makes tabbing into a field and typing replace the
    // value, which is the expected behaviour of a numeric or name field.
    if (selectAll)
        m_editor.SelectAll();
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
    m_keyboard.CancelComposition();
    m_editor.ClearUndo();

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

    return result.Merge(ApplyEdit(m_editor.InsertText(text)));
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

    ClearPendingComposition();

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
    result.Merge(ApplyEdit(m_editor.InsertText(text)));
    return result;
}

void TextField::SetPendingComposition(std::string_view composition)
{
    if (composition.empty())
    {
        ClearPendingComposition();
        return;
    }
    if (GetCompositionText() == composition)
        return;
    m_keyboard.UpdateComposition(std::string(composition), static_cast<uint32_t>(composition.size()));
    Touch();
    MarkPaintDirtyForElement();
}

void TextField::ClearPendingComposition()
{
    if (!HasPendingComposition())
        return;
    m_keyboard.CancelComposition();
    Touch();
    MarkPaintDirtyForElement();
}

ControlResult TextField::ApplyEdit(const bool changed)
{
    if (!changed)
        return {};
    UpdateText(m_editor.GetText());
    return {.active = true, .changed = true};
}

ControlResult TextField::ApplyMovement(const TextFieldCaretInfo before)
{
    const auto after = GetCaretInfo();
    if (before.caretByte == after.caretByte && before.selectionStartByte == after.selectionStartByte && before.selectionEndByte == after.selectionEndByte)
        return {};
    Touch();
    return {.active = true};
}

ControlResult TextField::DeleteBackward(bool byWord)
{
    return ApplyEdit(!m_options.control.readOnly && !m_options.control.disabled && m_editor.Backspace(byWord));
}

ControlResult TextField::DeleteForward(bool byWord)
{
    return ApplyEdit(!m_options.control.readOnly && !m_options.control.disabled && m_editor.DeleteForward(byWord));
}

ControlResult TextField::MoveCaretLeft(bool extendSelection, bool byWord)
{
    const auto before = GetCaretInfo();
    m_editor.MoveCaretLeft(byWord, extendSelection);
    return ApplyMovement(before);
}

ControlResult TextField::MoveCaretRight(bool extendSelection, bool byWord)
{
    const auto before = GetCaretInfo();
    m_editor.MoveCaretRight(byWord, extendSelection);
    return ApplyMovement(before);
}

ControlResult TextField::MoveCaretToStart(bool extendSelection)
{
    const auto before = GetCaretInfo();
    m_editor.MoveCaretToStart(extendSelection);
    return ApplyMovement(before);
}

ControlResult TextField::MoveCaretToEnd(bool extendSelection)
{
    const auto before = GetCaretInfo();
    m_editor.MoveCaretToEnd(extendSelection);
    return ApplyMovement(before);
}

ControlResult TextField::SelectAll()
{
    ControlResult result{};
    if (!m_options.selectable)
        return result;
    if (m_editor.GetText().empty())
        return result;

    m_editor.SelectAll();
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
    const auto before = GetCaretInfo();
    m_editor.SetSelection(anchorByte, caretByte);
    auto result = ApplyMovement(before);
    result.changed = result.active;
    return result;
}

ControlResult TextField::SetCaretFromPointer(uint32_t byteOffset, bool extendSelection)
{
    return SetSelection(extendSelection ? m_editor.GetSelectionAnchor() : byteOffset, byteOffset);
}

std::string TextField::GetSelectedText() const
{
    return m_editor.GetSelectedText();
}

ControlResult TextField::PasteText(std::string_view text)
{
    // Paste is an insert: the filtering and the length cap apply to it exactly as they
    // apply to typing, which is why it goes through the same path.
    return InsertText(text);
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

ControlResult TextField::Undo()
{
    return ApplyEdit(!m_options.control.disabled && !m_options.control.readOnly && m_editor.Undo());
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

std::string TextField::CullString(const std::string_view text) const
{
    const auto info = GetCaretInfo();
    const size_t replacedBytes = info.selectionEndByte - info.selectionStartByte;
    const size_t retainedBytes = m_editor.GetText().size() - replacedBytes;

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
    return accepted;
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
