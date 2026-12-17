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
    TextInputOperation operation; operation.sequence = sequence; operation.timestamp = timestamp; operation.window = window;
    AppendUtf8(operation.text, value); m_operations.push_back(std::move(operation));
    AppendUtf8(m_text, value);
    return true;
}
bool TextInputService::CommitText(std::string_view text, Input::WindowId window, uint64_t sequence, double timestamp)
{
    if (text.empty())
        return false;
    m_operations.push_back({sequence, timestamp, window, std::string(text)});
    m_text.append(text);
    return true;
}

bool TextInputService::SetComposition(std::string text, const uint32_t cursor)
{
    m_composition.text = std::move(text);
    m_composition.cursor = (std::min)(cursor, static_cast<uint32_t>(m_composition.text.size()));
    m_composition.active = true;
    return true;
}

void TextInputService::ClearComposition()
{
    m_composition = {};
}

void TextInputService::EndFrame(uint64_t through)
{
    std::erase_if(m_events, [through](const auto& event) { return event.sequence <= through; });
    std::erase_if(m_operations, [through](const auto& event) { return event.sequence <= through; });
    m_text.clear();
    for (const auto& event : m_events) AppendUtf8(m_text, static_cast<uint32_t>(event.codepoint));
}
}
