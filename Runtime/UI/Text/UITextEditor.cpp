#include "UI/Text/UITextEditor.h"

#include <algorithm>
#include <cctype>

namespace NLS::UI
{
namespace
{
    bool IsContinuation(const uint8_t value)
    {
        return (value & 0xc0u) == 0x80u;
    }
}

void UITextEditor::SetText(std::string text)
{
    if (m_text != text)
    {
        ClearUndo();
        ++m_editRevision;
        m_text = std::move(text);
    }
    m_caret = static_cast<uint32_t>(m_text.size());
    m_selectionAnchor = m_caret;
}

void UITextEditor::SetCaret(const uint32_t byteOffset, const bool extendSelection)
{
    m_caret = (std::min)(byteOffset, static_cast<uint32_t>(m_text.size()));
    while (m_caret > 0u && m_caret < m_text.size() && IsContinuation(static_cast<uint8_t>(m_text[m_caret])))
        --m_caret;
    if (extendSelection)
        OnSelectIndexChange();
    else
        m_selectionAnchor = m_caret;
    OnCursorIndexChange();
}

void UITextEditor::SetSelection(const uint32_t anchorByte, const uint32_t caretByte)
{
    m_selectionAnchor = (std::min)(anchorByte, static_cast<uint32_t>(m_text.size()));
    m_caret = (std::min)(caretByte, static_cast<uint32_t>(m_text.size()));

    while (m_selectionAnchor > 0u && m_selectionAnchor < m_text.size() &&
        IsContinuation(static_cast<uint8_t>(m_text[m_selectionAnchor])))
        --m_selectionAnchor;
    while (m_caret > 0u && m_caret < m_text.size() && IsContinuation(static_cast<uint8_t>(m_text[m_caret])))
        --m_caret;
    OnCursorIndexChange();
    OnSelectIndexChange();
}

uint32_t UITextEditor::GetSelectionStart() const
{
    return (std::min)(m_caret, m_selectionAnchor);
}

uint32_t UITextEditor::GetSelectionEnd() const
{
    return (std::max)(m_caret, m_selectionAnchor);
}

std::string UITextEditor::GetSelectedText() const
{
    return m_text.substr(GetSelectionStart(), GetSelectionEnd() - GetSelectionStart());
}

void UITextEditor::SelectAll()
{
    SetSelection(static_cast<uint32_t>(m_text.size()), 0u);
}

void UITextEditor::ClearSelection()
{
    m_selectionAnchor = m_caret;
}

uint32_t UITextEditor::PreviousCodepoint(const uint32_t offset) const
{
    if (offset == 0u)
        return 0u;
    uint32_t index = offset - 1u;
    while (index > 0u && IsContinuation(static_cast<uint8_t>(m_text[index])))
        --index;
    return index;
}

uint32_t UITextEditor::NextCodepoint(const uint32_t offset) const
{
    if (offset >= m_text.size())
        return static_cast<uint32_t>(m_text.size());
    uint32_t index = offset + 1u;
    while (index < m_text.size() && IsContinuation(static_cast<uint8_t>(m_text[index])))
        ++index;
    return index;
}

uint32_t UITextEditor::PreviousWord(const uint32_t offset) const
{
    uint32_t index = offset;
    while (index > 0u && std::isspace(static_cast<unsigned char>(m_text[index - 1u])))
        --index;
    while (index > 0u && !std::isspace(static_cast<unsigned char>(m_text[index - 1u])))
        --index;
    return index;
}

uint32_t UITextEditor::NextWord(const uint32_t offset) const
{
    uint32_t index = offset;
    while (index < m_text.size() && !std::isspace(static_cast<unsigned char>(m_text[index])))
        ++index;
    while (index < m_text.size() && std::isspace(static_cast<unsigned char>(m_text[index])))
        ++index;
    return index;
}

uint32_t UITextEditor::LineStart(const uint32_t offset) const
{
    uint32_t index = offset;
    while (index > 0u && m_text[index - 1u] != '\n')
        --index;
    return index;
}

uint32_t UITextEditor::LineEnd(const uint32_t offset) const
{
    const size_t found = m_text.find('\n', offset);
    return found == std::string::npos ? static_cast<uint32_t>(m_text.size()) : static_cast<uint32_t>(found);
}

uint32_t UITextEditor::MoveVertical(const uint32_t offset, const int32_t lines, const uint32_t column) const
{
    uint32_t lineStart = LineStart(offset);
    int32_t remaining = lines;
    while (remaining > 0)
    {
        const uint32_t lineEnd = LineEnd(lineStart);
        if (lineEnd >= m_text.size())
            return offset;
        lineStart = lineEnd + 1u;
        --remaining;
    }
    while (remaining < 0)
    {
        if (lineStart == 0u)
            return offset;
        lineStart = LineStart(lineStart - 1u);
        ++remaining;
    }
    return (std::min)(lineStart + column, LineEnd(lineStart));
}

void UITextEditor::MoveCaretLeft(const bool byWord, const bool extendSelection)
{
    const auto target = !extendSelection && HasSelection() ? GetSelectionStart() :
                                                             (byWord ? PreviousWord(m_caret) : PreviousCodepoint(m_caret));
    SetCaret(target, extendSelection);
}

void UITextEditor::MoveCaretRight(const bool byWord, const bool extendSelection)
{
    const auto target = !extendSelection && HasSelection() ? GetSelectionEnd() :
                                                             (byWord ? NextWord(m_caret) : NextCodepoint(m_caret));
    SetCaret(target, extendSelection);
}

void UITextEditor::MoveCaretUp(const bool extendSelection, const uint32_t column)
{
    SetCaret(MoveVertical(m_caret, -1, column), extendSelection);
}

void UITextEditor::MoveCaretDown(const bool extendSelection, const uint32_t column)
{
    SetCaret(MoveVertical(m_caret, 1, column), extendSelection);
}

void UITextEditor::MoveCaretToStart(const bool extendSelection)
{
    SetCaret(0u, extendSelection);
}

void UITextEditor::MoveCaretToEnd(const bool extendSelection)
{
    SetCaret(static_cast<uint32_t>(m_text.size()), extendSelection);
}

bool UITextEditor::ReplaceRange(const uint32_t begin, const uint32_t end, const std::string_view text)
{
    const bool changed = std::string_view(m_text).substr(begin, end - begin) != text;
    if (changed)
    {
        constexpr size_t historyLimit = 8u;
        if (m_undoHistory.size() == historyLimit)
            m_undoHistory.erase(m_undoHistory.begin());
        m_undoHistory.push_back(m_text);
        m_text.replace(begin, end - begin, text);
        ++m_editRevision;
    }
    SetCaret(begin + static_cast<uint32_t>(text.size()));
    return changed;
}

bool UITextEditor::Undo()
{
    if (m_undoHistory.empty())
        return false;
    m_text = std::move(m_undoHistory.back());
    m_undoHistory.pop_back();
    ++m_editRevision;
    SetCaret(static_cast<uint32_t>(m_text.size()));
    return true;
}

bool UITextEditor::DeleteSelection()
{
    return HasSelection() && ReplaceRange(GetSelectionStart(), GetSelectionEnd(), {});
}

bool UITextEditor::InsertText(const std::string_view text)
{
    if (!m_filter || text.empty())
        return ReplaceRange(GetSelectionStart(), GetSelectionEnd(), text);
    const std::string accepted = m_filter(text);
    return !accepted.empty() && ReplaceRange(GetSelectionStart(), GetSelectionEnd(), accepted);
}

bool UITextEditor::Backspace(const bool byWord)
{
    if (HasSelection())
        return DeleteSelection();
    const auto previous = byWord ? PreviousWord(m_caret) : PreviousCodepoint(m_caret);
    return previous < m_caret && ReplaceRange(previous, m_caret, {});
}

bool UITextEditor::DeleteForward(const bool byWord)
{
    if (HasSelection())
        return DeleteSelection();
    const auto next = byWord ? NextWord(m_caret) : NextCodepoint(m_caret);
    return next > m_caret && ReplaceRange(m_caret, next, {});
}

bool UITextEditor::ProcessSelectAll()
{
    SelectAll();
    return true;
}
bool UITextEditor::ReplaceSelection(const std::string_view text)
{
    return InsertText(text);
}

bool UITextEditor::Insert(const char character)
{
    const std::string value(1u, character);
    return InsertText(value);
}

bool UITextEditor::Delete()
{
    return DeleteForward();
}

bool UITextEditor::Copy()
{
    auto* clipboard = GetClipboard();
    return clipboard && HasSelection() && clipboard->TrySetText(GetSelectedText());
}

bool UITextEditor::Cut()
{
    if (!Copy())
        return false;
    return DeleteSelection();
}

bool UITextEditor::Paste()
{
    auto* clipboard = GetClipboard();
    if (!clipboard)
        return false;
    const std::string text = clipboard->GetText();
    if (text.empty())
        return false;
    return InsertText(text);
}

bool UITextEditor::CanPaste() const
{
    const auto* clipboard = GetClipboard();
    return clipboard && !clipboard->GetText().empty();
}

bool UITextEditor::SelectCurrentWord()
{
    if (m_text.empty())
        return false;
    const uint32_t position = m_caret == m_text.size() ? PreviousCodepoint(m_caret) : m_caret;
    // There is no dictionary-based CJK word segmentation here. Treating every
    // contiguous non-space scalar as one word made double-clicking a Chinese
    // sentence select the whole line, so a wide character selects as one unit.
    const auto lead = [this](uint32_t offset)
    {
        return (static_cast<unsigned char>(m_text[offset]) & 0xc0u) != 0x80u;
    };
    uint32_t scaled = position;
    while (scaled > 0u && !lead(scaled))
        --scaled;
    if (static_cast<unsigned char>(m_text[scaled]) >= 0x80u)
    {
        SetSelection(scaled, NextCodepoint(scaled));
        return true;
    }
    const auto category = [this](uint32_t offset)
    {
        const auto value = static_cast<unsigned char>(m_text[offset]);
        if (std::isspace(value))
            return 0;
        return std::isalnum(value) || value == '_' ? 1 : 2;
    };
    const int selectedCategory = category(scaled);
    uint32_t begin = scaled;
    while (begin > 0u && category(PreviousCodepoint(begin)) == selectedCategory)
        begin = PreviousCodepoint(begin);
    uint32_t end = NextCodepoint(scaled);
    while (end < m_text.size() && category(end) == selectedCategory)
        end = NextCodepoint(end);
    SetSelection(begin, end);
    return true;
}

bool UITextEditor::SelectCurrentParagraph()
{
    if (m_text.empty())
        return false;
    m_selectionAnchor = LineStart(m_caret);
    m_caret = LineEnd(m_caret);
    OnCursorIndexChange();
    OnSelectIndexChange();
    return true;
}

void UITextEditor::SetPositionMapping(
    std::function<uint32_t(NLS::Maths::Vector2)> positionToIndex,
    std::function<NLS::Maths::Vector2(uint32_t)> indexToPosition)
{
    m_positionToIndex = std::move(positionToIndex);
    m_indexToPosition = std::move(indexToPosition);
}

void UITextEditor::MoveCursorToPosition(const NLS::Maths::Vector2 localPosition, const bool shift)
{
    if (!m_positionToIndex)
        return;
    SetCaret(m_positionToIndex(localPosition), shift);
}

NLS::Maths::Vector2 UITextEditor::GetGraphicalCursorPosition() const
{
    if (!m_indexToPosition)
        return {};
    return m_indexToPosition(m_caret);
}

void UITextEditor::UpdateScrollOffset()
{
    if (m_localRect.width <= 0.0f || m_localRect.height <= 0.0f)
        return;
    const auto position = GetGraphicalCursorPosition();
    if (position.x < m_scrollOffset.x)
        m_scrollOffset.x = position.x;
    else if (position.x > m_scrollOffset.x + m_localRect.width)
        m_scrollOffset.x = position.x - m_localRect.width;
    if (position.y < m_scrollOffset.y)
        m_scrollOffset.y = position.y;
    else if (position.y > m_scrollOffset.y + m_localRect.height)
        m_scrollOffset.y = position.y - m_localRect.height;
}

}
