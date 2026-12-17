#pragma once

#include "UI/UIDef.h"
#include "IMGUI/Event.h"
#include "UI/Text/UITextEditor.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace NLS::IMGUI
{
    // Adapts the shared UITextEditor to the immediate-mode event enum. The buffer, caret, selection and UTF-8 walking
    // live in the shared engine; this type only translates Event into engine operations.
    class NLS_UI_API TextEditor final
    {
    public:
        void SetText(std::string text) { m_editor.SetText(std::move(text)); }
        [[nodiscard]] const std::string& GetText() const { return m_editor.GetText(); }

        void SetCaret(uint32_t byteOffset) { m_editor.SetCaret(byteOffset); }
        [[nodiscard]] uint32_t GetCaret() const { return m_editor.GetCaret(); }
        [[nodiscard]] bool HasSelection() const { return m_editor.HasSelection(); }
        [[nodiscard]] uint32_t GetSelectionStart() const { return m_editor.GetSelectionStart(); }
        [[nodiscard]] uint32_t GetSelectionEnd() const { return m_editor.GetSelectionEnd(); }

        void SelectAll() { m_editor.SelectAll(); }
        void ClearSelection() { m_editor.ClearSelection(); }
        void MoveCaretLeft() { m_editor.MoveCaretLeft(); }
        void MoveCaretRight(bool byWord = false) { m_editor.MoveCaretRight(byWord); }
        void MoveCaretToStart() { m_editor.MoveCaretToStart(); }
        void MoveCaretToEnd() { m_editor.MoveCaretToEnd(); }

        bool InsertText(std::string_view text) { return m_editor.InsertText(text); }
        bool Backspace() { return m_editor.Backspace(); }
        bool DeleteForward() { return m_editor.DeleteForward(); }
        bool DeleteSelection() { return m_editor.DeleteSelection(); }

        bool ProcessEvent(const Event& event);

        [[nodiscard]] NLS::UI::UITextEditor& GetEngine() { return m_editor; }
        [[nodiscard]] const NLS::UI::UITextEditor& GetEngine() const { return m_editor; }

    private:
        NLS::UI::UITextEditor m_editor;
    };
}
