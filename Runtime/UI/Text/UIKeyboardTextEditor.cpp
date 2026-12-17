#include "UI/Text/UIKeyboardTextEditor.h"

#include "UI/Core/UIEvent.h"
#include <algorithm>

namespace NLS::UI
{
UIKeyboardTextEditor::UIKeyboardTextEditor(UITextEditor& editor, UIClipboard* clipboard)
    : m_editor(editor)
    , m_clipboard(clipboard)
{
}

UIKeyboardTextEditor::UIKeyboardTextEditor(UITextEditorEngine& engine, ITextInputField& field,
    UIClipboard* clipboard)
    : m_editor(engine)
    , m_engine(&engine)
    , m_field(&field)
    , m_clipboard(clipboard)
{
    engine.SetClipboard(clipboard);
}

bool UIKeyboardTextEditor::HandleKeyDown(const uint32_t keyCode, const uint32_t modifiers, const bool)
{
    return HandleKeyDown(static_cast<UITextKey>(keyCode), modifiers);
}

bool UIKeyboardTextEditor::HandleKeyDown(const UITextKey key, const uint32_t modifiers, const bool)
{
    const bool shift = (modifiers & UIInputModifierShift) != 0u;
    const bool control = (modifiers & UIInputModifierControl) != 0u;

    switch (key)
    {
    case UITextKey::Left:
        m_editor.MoveCaretLeft(control, shift);
        return true;
    case UITextKey::Right:
        m_editor.MoveCaretRight(control, shift);
        return true;
    case UITextKey::Up:
        m_editor.MoveCaretUp(shift);
        return true;
    case UITextKey::Down:
        m_editor.MoveCaretDown(shift);
        return true;
    case UITextKey::Home:
        m_editor.MoveCaretToStart(shift);
        return true;
    case UITextKey::End:
        m_editor.MoveCaretToEnd(shift);
        return true;
    case UITextKey::Backspace:
        m_editor.Backspace();
        return true;
    case UITextKey::Delete:
        m_editor.DeleteForward();
        return true;
    case UITextKey::A:
        if (control)
        {
            m_editor.SelectAll();
            return true;
        }
        return false;
    case UITextKey::C:
        if (control)
        {
            if (m_clipboard != nullptr && m_editor.HasSelection())
                m_clipboard->SetText(m_editor.GetSelectedText());
            return true;
        }
        return false;
    case UITextKey::X:
        if (control)
        {
            if (m_clipboard != nullptr && m_editor.HasSelection())
            {
                m_clipboard->SetText(m_editor.GetSelectedText());
                m_editor.DeleteSelection();
            }
            return true;
        }
        return false;
    case UITextKey::V:
        if (control)
        {
            if (m_clipboard != nullptr)
                m_editor.InsertText(m_clipboard->GetText());
            return true;
        }
        return false;
    default:
        return false;
    }
}

bool UIKeyboardTextEditor::HandleTextInput(const std::string_view text)
{
    if (m_composing)
    {
        m_composition = std::string(text);
        m_compositionCaret = static_cast<uint32_t>(m_composition.size());
        return true;
    }
    return m_editor.InsertText(text);
}

void UIKeyboardTextEditor::BeginComposition(const uint32_t caret)
{
    m_composing = true;
    m_composition.clear();
    m_compositionCaret = caret;
}

void UIKeyboardTextEditor::UpdateComposition(std::string text, const uint32_t caret)
{
    m_composing = true;
    m_composition = std::move(text);
    m_compositionCaret = (std::min)(caret, static_cast<uint32_t>(m_composition.size()));
}

void UIKeyboardTextEditor::CommitComposition(const std::string_view text)
{
    const std::string committed = !text.empty() ? std::string(text) : m_composition;
    m_composing = false;
    m_composition.clear();
    m_compositionCaret = 0u;
    if (!committed.empty())
        m_editor.InsertText(committed);
}

void UIKeyboardTextEditor::CancelComposition()
{
    m_composing = false;
    m_composition.clear();
    m_compositionCaret = 0u;
}

std::string UIKeyboardTextEditor::PreDrawCursor(const std::string_view text) const
{
    if (!m_composing || m_composition.empty())
        return std::string(text);
    const uint32_t start = (std::min)(m_editor.GetSelectionStart(), static_cast<uint32_t>(text.size()));
    const uint32_t end = (std::min)(m_editor.GetSelectionEnd(), static_cast<uint32_t>(text.size()));
    return std::string(text.substr(0u, start)) + m_composition + std::string(text.substr(end));
}

NLS::Maths::Rect UIKeyboardTextEditor::GetCandidateRect(const NLS::Maths::Vector2 caretPosition,
    const float lineHeight) const
{
    return { caretPosition.x, caretPosition.y, 1.0f, lineHeight };
}
void UIKeyboardTextEditor::ExecuteDefaultActionAtTarget(EventBase& event)
{
    if (auto* command = dynamic_cast<UICommandEvent*>(&event))
    {
        if (event.GetEventClass() == UIEventClass::ValidateCommand)
        {
            if (CanExecuteCommand(command->GetCommand()))
                event.PreventDefault();
            return;
        }
        if (event.GetEventClass() == UIEventClass::ExecuteCommand)
        {
            ExecuteCommand(command->GetCommand());
            event.PreventDefault();
            return;
        }
    }

    if (auto* pointer = dynamic_cast<PointerEventBase*>(&event))
    {
        switch (event.GetEventClass())
        {
        case UIEventClass::PointerDown: OnMouseDown(*pointer); break;
        case UIEventClass::PointerUp: OnMouseUp(*pointer); break;
        case UIEventClass::PointerMove: OnMouseMove(*pointer); break;
        default: break;
        }
        return;
    }
    if (auto* keyboard = dynamic_cast<KeyboardEventBase*>(&event))
    {
        if (event.GetEventClass() == UIEventClass::KeyDown)
            OnKeyDown(*keyboard);
    }
}

bool UIKeyboardTextEditor::CanExecuteCommand(const UICommand command) const
{
    switch (command)
    {
    case UICommand::Cut:
    case UICommand::Copy:
        return m_editor.HasSelection();
    case UICommand::Paste:
        return m_editor.CanPaste();
    case UICommand::SelectAll:
        return !m_editor.GetText().empty();
    case UICommand::Delete:
        return m_editor.HasSelection() || m_editor.GetCaret() != 0u;
    case UICommand::UndoRedo:
    default:
        return false;
    }
}

bool UIKeyboardTextEditor::ExecuteCommand(const UICommand command)
{
    bool changed = false;
    switch (command)
    {
    case UICommand::Cut: changed = m_editor.Cut(); break;
    case UICommand::Copy: changed = m_editor.Copy(); break;
    case UICommand::Paste: changed = m_editor.Paste(); break;
    case UICommand::SelectAll: m_editor.SelectAll(); break;
    case UICommand::Delete: changed = m_editor.Delete(); break;
    case UICommand::UndoRedo:
    default:
        return false;
    }
    if (m_field != nullptr && changed)
        m_field->UpdateText(m_editor.GetText());
    return changed;
}
void UIKeyboardTextEditor::OnMouseDown(PointerEventBase& event)
{
    if (m_engine == nullptr)
        return;
    m_engine->MoveCursorToPosition(event.position, (event.modifiers & UIInputModifierShift) != 0u);
    if (m_field != nullptr)
        m_field->CaptureMouse();
    m_engine->SetHasFocus(true);
    event.PreventDefault();
}

void UIKeyboardTextEditor::OnMouseUp(PointerEventBase& event)
{
    if (m_field != nullptr)
        m_field->ReleaseMouse();
    if (m_engine != nullptr)
        m_engine->UpdateScrollOffset();
    event.PreventDefault();
}

void UIKeyboardTextEditor::OnMouseMove(PointerEventBase& event)
{
    if (m_engine == nullptr || m_field == nullptr || !m_field->HasMouseCapture())
        return;
    if (event.button != 0u)
        return;
    m_engine->MoveCursorToPosition(event.position, (event.modifiers & UIInputModifierShift) != 0u);
    event.PreventDefault();
}

void UIKeyboardTextEditor::OnKeyDown(KeyboardEventBase& event)
{
    if (m_field != nullptr && !m_field->HasFocus())
        return;
    bool handled = HandleKeyDown(event.keyCode, event.modifiers, event.isRepeat);
    if (!handled && event.character != 0u && (event.modifiers & UIInputModifierControl) == 0u)
    {
        if (m_field == nullptr || m_field->AcceptCharacter(event.character))
            handled = HandleTextInput(event.text);
    }
    if (!handled)
        return;
    if (m_field != nullptr)
        m_field->UpdateText(m_editor.GetText());
    if (m_engine != nullptr)
        m_engine->UpdateScrollOffset();
    event.PreventDefault();
}
}
