#include "TextInputService.h"
#include <algorithm>

namespace NLS::Windowing
{
namespace
{
void AppendUtf8(std::string& text, uint32_t value)
{
    if (value < 0x80) text.push_back(static_cast<char>(value));
    else if (value < 0x800)
    { text.push_back(static_cast<char>(0xc0 | (value >> 6))); text.push_back(static_cast<char>(0x80 | (value & 63))); }
    else if (value < 0x10000)
    { text.push_back(static_cast<char>(0xe0 | (value >> 12))); text.push_back(static_cast<char>(0x80 | ((value >> 6) & 63))); text.push_back(static_cast<char>(0x80 | (value & 63))); }
    else
    { text.push_back(static_cast<char>(0xf0 | (value >> 18))); text.push_back(static_cast<char>(0x80 | ((value >> 12) & 63))); text.push_back(static_cast<char>(0x80 | ((value >> 6) & 63))); text.push_back(static_cast<char>(0x80 | (value & 63))); }
}
}
bool TextInputService::Commit(char32_t codepoint, Input::WindowId window, uint64_t sequence, double timestamp)
{
    const auto value = static_cast<uint32_t>(codepoint);
    if (value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
    m_events.push_back({sequence, timestamp, window, codepoint});
    std::string text;
    AppendUtf8(text, value);
    return CommitText(text, window, sequence, timestamp);
}
bool TextInputService::CommitText(std::string_view text, Input::WindowId window, uint64_t sequence, double timestamp)
{
    if (text.empty())
        return false;
    m_operations.push_back({sequence, timestamp, window, std::string(text)});
    m_text.append(m_operations.back().text);
    if (HasComposition(window))
        m_composition = {};
    return true;
}

void TextInputService::SetComposition(std::string text, const uint32_t cursor, Input::WindowId window, uint64_t sequence, double timestamp)
{
    if (m_composition.active && m_composition.window != window)
        ClearComposition(m_composition.window, sequence, timestamp);
    if (text != m_composition.text)
        m_operations.push_back({sequence, timestamp, window, text, StandardTextEvent::Kind::CompositionUpdate});
    m_composition.text = std::move(text);
    m_composition.cursor = (std::min)(cursor, static_cast<uint32_t>(m_composition.text.size()));
    m_composition.active = true;
    m_composition.window = window;
}

void TextInputService::ClearComposition(Input::WindowId window, uint64_t sequence, double timestamp)
{
    if (!HasComposition(window))
        return;
    if (!m_composition.text.empty())
        m_operations.push_back({sequence, timestamp, window, {}, StandardTextEvent::Kind::Cancel});
    m_composition = {};
}

void TextInputService::EndFrame(uint64_t through)
{
    std::erase_if(m_events, [through](const auto& event) { return event.sequence <= through; });
    std::erase_if(m_operations, [through](const auto& event) { return event.sequence <= through; });
    m_text.clear();
    for (const auto& operation : m_operations)
        if (operation.kind == StandardTextEvent::Kind::Commit)
            m_text.append(operation.text);
}
}
