#pragma once

#include "UI/UIDef.h"
#include "UI/Text/UIClipboard.h"
#include "UI/Text/UITextEditor.h"
#include "UI/Text/UITextEditorEngine.h"
#include "UI/Text/ITextInputField.h"
#include "UI/Events/EventBase.h"

#include <Math/Vector2.h>
#include <Math/Rect.h>
#include <cstdint>
#include <string>
#include <string_view>

namespace NLS::UI
{
    // Platform-neutral key codes: the control-facing subset of the host's virtual key space.
    enum class UITextKey : uint32_t
    {
        Left = 37u,
        Up = 38u,
        Right = 39u,
        Down = 40u,
        Home = 36u,
        End = 35u,
        Backspace = 8u,
        Delete = 46u,
        A = 65u,
        C = 67u,
        V = 86u,
        X = 88u
    };

    // Bridges keyboard, text, IME composition and clipboard to UITextEditor. It is the shared editing behaviour behind
    // both the retained field and the immediate-mode field; those controls only decide drawing and hit testing.
    class NLS_UI_API UIKeyboardTextEditor final
    {
    public:
        explicit UIKeyboardTextEditor(UITextEditor& editor, UIClipboard* clipboard = nullptr);
        UIKeyboardTextEditor(UITextEditorEngine& engine, ITextInputField& field, UIClipboard* clipboard = nullptr);

        // EventBase entry point used by a visual-element field. Pointer presses move the cursor and take capture;
        // key/text events drive the same engine as the direct helpers below.
        void ExecuteDefaultActionAtTarget(EventBase& event);

        [[nodiscard]] bool CanExecuteCommand(UICommand command) const;
        bool ExecuteCommand(UICommand command);

        void SetClipboard(UIClipboard* clipboard) { m_clipboard = clipboard; }
        [[nodiscard]] UIClipboard* GetClipboard() const { return m_clipboard; }

        // Returns true when the key was consumed. `modifiers` uses UIInputModifier flags.
        bool HandleKeyDown(UITextKey key, uint32_t modifiers, bool repeat = false);
        bool HandleKeyDown(uint32_t keyCode, uint32_t modifiers, bool repeat = false);
        bool HandleTextInput(std::string_view text);

        void BeginComposition(uint32_t caret);
        void UpdateComposition(std::string text, uint32_t caret);
        void CommitComposition(std::string_view text = {});
        void CancelComposition();
        [[nodiscard]] bool IsComposing() const { return m_composing; }
        [[nodiscard]] const std::string& GetCompositionText() const { return m_composition; }
        [[nodiscard]] uint32_t GetCompositionCaret() const { return m_compositionCaret; }

        // Text to draw while an IME composition is active. The engine buffer is not modified; the composition is
        // inserted between the selection start and end for display only.
        [[nodiscard]] std::string PreDrawCursor(std::string_view text) const;
        void PostDrawCursor() {}

        // Candidate window anchor in the field's local space. A host adds the field origin before calling its native
        // IME window.
        [[nodiscard]] NLS::Maths::Rect GetCandidateRect(NLS::Maths::Vector2 caretPosition, float lineHeight) const;

    private:
        void OnMouseDown(PointerEventBase& event);
        void OnMouseUp(PointerEventBase& event);
        void OnMouseMove(PointerEventBase& event);
        void OnKeyDown(KeyboardEventBase& event);

        UITextEditor& m_editor;
        UITextEditorEngine* m_engine = nullptr;
        ITextInputField* m_field = nullptr;
        UIClipboard* m_clipboard = nullptr;
        bool m_composing = false;
        std::string m_composition;
        uint32_t m_compositionCaret = 0u;
    };
}
