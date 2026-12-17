#pragma once

#include "UI/UIDef.h"
#include "Math/Rect.h"
#include <Math/Vector2.h>
#include "UI/Text/UIClipboard.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace NLS::UI
{
    // Shared UTF-8 editing state. Caret and selection are byte offsets on codepoint boundaries; line movement and word
    // movement are decisions of this engine, not of the controls that host it.
    class NLS_UI_API UITextEditor
    {
    public:
        void SetText(std::string text);
        [[nodiscard]] const std::string& GetText() const { return m_text; }

        void SetCaret(uint32_t byteOffset, bool extendSelection = false);
        void SetSelection(uint32_t anchorByte, uint32_t caretByte);
        [[nodiscard]] uint32_t GetCaret() const { return m_caret; }
        [[nodiscard]] bool HasSelection() const { return m_caret != m_selectionAnchor; }
        [[nodiscard]] uint32_t GetSelectionAnchor() const { return m_selectionAnchor; }
        [[nodiscard]] uint32_t GetSelectionStart() const;
        [[nodiscard]] uint32_t GetSelectionEnd() const;
        [[nodiscard]] std::string GetSelectedText() const;

        void SelectAll();
        void ClearSelection();
        void MoveCaretLeft(bool byWord = false, bool extendSelection = false);
        void MoveCaretRight(bool byWord = false, bool extendSelection = false);
        void MoveCaretUp(bool extendSelection = false, uint32_t column = 0u);
        void MoveCaretDown(bool extendSelection = false, uint32_t column = 0u);
        void MoveCaretToStart(bool extendSelection = false);
        void MoveCaretToEnd(bool extendSelection = false);

        bool InsertText(std::string_view text);
        bool Backspace();
        bool DeleteForward();
        bool DeleteSelection();

        bool ProcessText(std::string_view text) { return InsertText(text); }
        bool ProcessBackspace() { return Backspace(); }
        bool ProcessDelete() { return DeleteForward(); }
        bool ProcessSelectAll();

        // Engine-facing operations. These are the names the shared handler and fields use, so the buffer is not
        // edited through ad-hoc string manipulation in each control.
        void SetClipboard(UIClipboard* clipboard) { m_clipboard = clipboard; }
        [[nodiscard]] UIClipboard* GetClipboard() const { return m_clipboard; }
        bool ReplaceSelection(std::string_view text);
        bool Insert(char character);
        bool Delete();
        bool Cut();
        bool Copy();
        bool Paste();
        [[nodiscard]] bool CanPaste() const;
        bool SelectCurrentWord();
        bool SelectCurrentParagraph();

        void SetPositionMapping(std::function<uint32_t(NLS::Maths::Vector2)> positionToIndex,
            std::function<NLS::Maths::Vector2(uint32_t)> indexToPosition);
        void MoveCursorToPosition(NLS::Maths::Vector2 localPosition, bool shift);
        [[nodiscard]] NLS::Maths::Vector2 GetGraphicalCursorPosition() const;

        void SetLocalRect(const NLS::Maths::Rect& rect) { m_localRect = rect; }
        [[nodiscard]] const NLS::Maths::Rect& GetLocalRect() const { return m_localRect; }
        void UpdateScrollOffset();
        [[nodiscard]] NLS::Maths::Vector2 GetScrollOffset() const { return m_scrollOffset; }

    protected:
        virtual void OnCursorIndexChange() {}
        virtual void OnSelectIndexChange() {}

    public:

    private:
        [[nodiscard]] uint32_t PreviousCodepoint(uint32_t offset) const;
        [[nodiscard]] uint32_t NextCodepoint(uint32_t offset) const;
        [[nodiscard]] uint32_t PreviousWord(uint32_t offset) const;
        [[nodiscard]] uint32_t NextWord(uint32_t offset) const;
        [[nodiscard]] uint32_t LineStart(uint32_t offset) const;
        [[nodiscard]] uint32_t LineEnd(uint32_t offset) const;
        [[nodiscard]] uint32_t MoveVertical(uint32_t offset, int32_t lines, uint32_t column) const;

        std::string m_text;
        uint32_t m_caret = 0u;
        uint32_t m_selectionAnchor = 0u;
        UIClipboard* m_clipboard = nullptr;
        std::function<uint32_t(NLS::Maths::Vector2)> m_positionToIndex;
        std::function<NLS::Maths::Vector2(uint32_t)> m_indexToPosition;
        NLS::Maths::Rect m_localRect{};
        NLS::Maths::Vector2 m_scrollOffset{};
    };
}
