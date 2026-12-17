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
    m_text = std::move(text);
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
    m_selectionAnchor = 0u;
    m_caret = static_cast<uint32_t>(m_text.size());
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
    SetCaret(byWord ? PreviousWord(m_caret) : PreviousCodepoint(m_caret), extendSelection);
}

void UITextEditor::MoveCaretRight(const bool byWord, const bool extendSelection)
{
    SetCaret(byWord ? NextWord(m_caret) : NextCodepoint(m_caret), extendSelection);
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

bool UITextEditor::DeleteSelection()
{
    if (!HasSelection())
        return false;
    const uint32_t begin = GetSelectionStart();
    const uint32_t end = GetSelectionEnd();
    m_text.erase(begin, end - begin);
    m_caret = begin;
    m_selectionAnchor = begin;
    return true;
}

bool UITextEditor::InsertText(const std::string_view text)
{
    if (text.empty() && !HasSelection())
        return false;
    DeleteSelection();
    m_text.insert(m_caret, text);
    m_caret += static_cast<uint32_t>(text.size());
    m_selectionAnchor = m_caret;
    return true;
}

bool UITextEditor::Backspace()
{
    if (DeleteSelection())
        return true;
    if (m_caret == 0u)
        return false;
    const uint32_t previous = PreviousCodepoint(m_caret);
    m_text.erase(previous, m_caret - previous);
    m_caret = previous;
    m_selectionAnchor = previous;
    return true;
}

bool UITextEditor::DeleteForward()
{
    if (DeleteSelection())
        return true;
    if (m_caret >= m_text.size())
        return false;
    const uint32_t next = NextCodepoint(m_caret);
    m_text.erase(m_caret, next - m_caret);
    return true;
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
    if (m_clipboard == nullptr || !HasSelection())
        return false;
    m_clipboard->SetText(GetSelectedText());
    return true;
}

bool UITextEditor::Cut()
{
    if (!Copy())
        return false;
    return DeleteSelection();
}

bool UITextEditor::Paste()
{
    if (m_clipboard == nullptr)
        return false;
    const std::string text = m_clipboard->GetText();
    if (text.empty())
        return false;
    return InsertText(text);
}

bool UITextEditor::CanPaste() const
{
    return m_clipboard != nullptr && !m_clipboard->GetText().empty();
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
