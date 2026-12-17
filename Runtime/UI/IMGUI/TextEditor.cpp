#include "IMGUI/TextEditor.h"

namespace NLS::IMGUI
{
bool TextEditor::ProcessEvent(const Event& event)
{
    switch (event.type)
    {
    case EventType::TextInput:
        return m_editor.InsertText(event.text.empty()
            ? std::string(1u, static_cast<char>(event.character))
            : event.text);

    case EventType::KeyDown:
    {
        if (!event.text.empty())
            return m_editor.InsertText(event.text);

        switch (event.keyCode)
        {
        case 8u: return m_editor.Backspace();
        case 127u: return m_editor.DeleteForward();
        case 37u: m_editor.MoveCaretLeft(false, event.shift()); return false;
        case 39u: m_editor.MoveCaretRight(false, event.shift()); return false;
        case 36u: m_editor.MoveCaretToStart(event.shift()); return false;
        case 35u: m_editor.MoveCaretToEnd(event.shift()); return false;
        case 65u:
            if (event.control())
            {
                m_editor.SelectAll();
                return false;
            }
            return false;
        default:
            return false;
        }
    }
    default:
        return false;
    }
}
}
