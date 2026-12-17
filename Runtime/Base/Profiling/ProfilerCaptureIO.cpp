#include "Profiling/ProfilerCaptureIO.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <utility>

namespace NLS::Base
{
namespace
{
struct RawEvent
{
    std::string name;
    std::string phase;
    std::string argsName;
    uint32_t tid = 0u;
    int64_t ts = 0;
    int64_t dur = 0;
    bool hasArgsIndex = false;
};

// Parses a JSON string starting at text[pos] == '"'. Returns the decoded value
// and advances pos past the closing quote. Nullopt-equivalent is empty+fail flag.
bool ParseJsonStringAt(const std::string_view text, size_t& pos, std::string& out)
{
    if (pos >= text.size() || text[pos] != '"')
        return false;
    ++pos;
    out.clear();
    while (pos < text.size())
    {
        const char c = text[pos++];
        if (c == '"')
            return true;
        if (c != '\\')
        {
            out += c;
            continue;
        }
        if (pos >= text.size())
            return false;
        const char escaped = text[pos++];
        switch (escaped)
        {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'u':
        {
            if (pos + 4u > text.size())
                return false;
            unsigned codePoint = 0u;
            for (int digit = 0; digit < 4; ++digit)
            {
                const char hex = text[pos++];
                codePoint <<= 4u;
                if (hex >= '0' && hex <= '9')
                    codePoint += static_cast<unsigned>(hex - '0');
                else if (hex >= 'a' && hex <= 'f')
                    codePoint += static_cast<unsigned>(hex - 'a' + 10);
                else if (hex >= 'A' && hex <= 'F')
                    codePoint += static_cast<unsigned>(hex - 'A' + 10);
                else
                    return false;
            }
            if (codePoint < 0x80u)
            {
                out += static_cast<char>(codePoint);
            }
            else if (codePoint < 0x800u)
            {
                out += static_cast<char>(0xC0u | (codePoint >> 6u));
                out += static_cast<char>(0x80u | (codePoint & 0x3Fu));
            }
            else
            {
                out += static_cast<char>(0xE0u | (codePoint >> 12u));
                out += static_cast<char>(0x80u | ((codePoint >> 6u) & 0x3Fu));
                out += static_cast<char>(0x80u | (codePoint & 0x3Fu));
            }
            break;
        }
        default:
            return false;
        }
    }
    return false;
}

void SkipWhitespace(const std::string_view text, size_t& pos)
{
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' || text[pos] == '\r'))
        ++pos;
}

// Finds the next '{' that begins a trace event object and parses its flat
// fields. Nested "args" objects are read recursively for name/index only.
bool ParseNextEvent(const std::string_view text, size_t& pos, RawEvent& event)
{
    while (pos < text.size() && text[pos] != '{')
        ++pos;
    if (pos >= text.size())
        return false;
    ++pos; // consume '{'
    event = {};

    while (pos < text.size())
    {
        SkipWhitespace(text, pos);
        if (pos < text.size() && text[pos] == '}')
        {
            ++pos;
            return true;
        }
        std::string key;
        if (!ParseJsonStringAt(text, pos, key))
            return false;
        SkipWhitespace(text, pos);
        if (pos >= text.size() || text[pos] != ':')
            return false;
        ++pos;
        SkipWhitespace(text, pos);
        if (pos >= text.size())
            return false;

        if (text[pos] == '[')
        {
            // Skip a nested array (balanced, string-aware) without interpreting it.
            int depth = 0;
            while (pos < text.size())
            {
                if (text[pos] == '"')
                {
                    std::string skipped;
                    if (!ParseJsonStringAt(text, pos, skipped))
                        return false;
                    continue;
                }
                if (text[pos] == '[')
                    ++depth;
                else if (text[pos] == ']')
                {
                    --depth;
                    ++pos;
                    if (depth == 0)
                        break;
                    continue;
                }
                ++pos;
            }
        }
        else if (text[pos] == '{')
        {
            // Nested args object: capture "name" (thread_name) and any numeric
            // fields we care about, then continue with the outer object.
            ++pos;
            while (pos < text.size())
            {
                SkipWhitespace(text, pos);
                if (pos < text.size() && text[pos] == '}')
                {
                    ++pos;
                    break;
                }
                std::string nestedKey;
                if (!ParseJsonStringAt(text, pos, nestedKey))
                    return false;
                SkipWhitespace(text, pos);
                if (pos >= text.size() || text[pos] != ':')
                    return false;
                ++pos;
                SkipWhitespace(text, pos);
                if (pos < text.size() && text[pos] == '"')
                {
                    std::string nestedValue;
                    if (!ParseJsonStringAt(text, pos, nestedValue))
                        return false;
                    if (nestedKey == "name")
                        event.argsName = std::move(nestedValue);
                }
                else
                {
                    while (pos < text.size() && text[pos] != ',' && text[pos] != '}')
                        ++pos;
                }
                SkipWhitespace(text, pos);
                if (pos < text.size() && text[pos] == ',')
                    ++pos;
            }
        }
        else if (text[pos] == '"')
        {
            std::string value;
            if (!ParseJsonStringAt(text, pos, value))
                return false;
            if (key == "name")
                event.name = std::move(value);
            else if (key == "ph")
                event.phase = std::move(value);
        }
        else
        {
            const size_t numberStart = pos;
            while (pos < text.size() &&
                   (std::isdigit(static_cast<unsigned char>(text[pos])) || text[pos] == '-' || text[pos] == '.' ||
                       text[pos] == 'e' || text[pos] == 'E' || text[pos] == '+'))
                ++pos;
            int64_t numeric = 0;
            try
            {
                numeric = std::stoll(std::string(text.substr(numberStart, pos - numberStart)));
            }
            catch (...)
            {
                numeric = 0;
            }
            if (key == "tid")
                event.tid = static_cast<uint32_t>(numeric);
            else if (key == "ts")
                event.ts = numeric;
            else if (key == "dur")
                event.dur = numeric;
            else if (key == "index")
                event.hasArgsIndex = true;
        }

        SkipWhitespace(text, pos);
        if (pos < text.size() && text[pos] == ',')
            ++pos;
    }
    return false;
}

void AssignDepths(std::vector<ProfilerSpanSample>& spans)
{
    std::vector<size_t> order(spans.size());
    for (size_t index = 0u; index < order.size(); ++index)
        order[index] = index;
    std::stable_sort(order.begin(), order.end(), [&spans](size_t left, size_t right) {
        if (spans[left].startUs != spans[right].startUs)
            return spans[left].startUs < spans[right].startUs;
        return spans[left].endUs > spans[right].endUs;
    });

    std::map<std::string, std::vector<size_t>> stacks;
    for (const size_t index : order)
    {
        auto& span = spans[index];
        auto& stack = stacks[span.threadName];
        while (!stack.empty())
        {
            const auto& candidate = spans[stack.back()];
            if (candidate.startUs <= span.startUs && span.endUs <= candidate.endUs)
                break;
            stack.pop_back();
        }
        span.depth = static_cast<uint32_t>(stack.size());
        stack.push_back(index);
    }
}
}

ProfilerCaptureLoadResult ParseChromeTraceCapture(const std::string_view json)
{
    ProfilerCaptureLoadResult result;
    std::map<uint32_t, std::string> threadNames;
    std::vector<RawEvent> scopeEvents;
    std::vector<std::pair<size_t, size_t>> frameRanges; // [begin, end) into scopeEvents

    // Locate the traceEvents array and parse objects inside it; the outer
    // wrapper object itself is not an event.
    size_t pos = 0u;
    const size_t wrapperPos = json.find("\"traceEvents\"");
    const size_t arrayPos = wrapperPos != std::string_view::npos ? json.find('[', wrapperPos) : json.find('[');
    if (arrayPos != std::string_view::npos)
        pos = arrayPos + 1u;

    size_t frameBegin = 0u;
    RawEvent event;
    bool sawFrameMarker = false;
    while (ParseNextEvent(json, pos, event))
    {
        if (event.phase == "M" && event.name == "thread_name" && !event.argsName.empty())
        {
            threadNames[event.tid] = event.argsName;
            continue;
        }
        if (event.phase == "M" && event.name == "ProfilerFrame")
        {
            sawFrameMarker = true;
            if (scopeEvents.size() > frameBegin)
            {
                frameRanges.emplace_back(frameBegin, scopeEvents.size());
                frameBegin = scopeEvents.size();
            }
            continue;
        }
        if (event.phase == "X")
            scopeEvents.push_back(event);
    }
    if (scopeEvents.size() > frameBegin)
        frameRanges.emplace_back(frameBegin, scopeEvents.size());

    if (scopeEvents.empty())
    {
        result.error = "No scope events found in capture.";
        return result;
    }
    if (!sawFrameMarker)
        frameRanges = {{0u, scopeEvents.size()}};

    result.frames.reserve(frameRanges.size());
    for (const auto& [begin, end] : frameRanges)
    {
        ProfilerFrameSample frame;
        frame.spans.reserve(end - begin);
        for (size_t index = begin; index < end; ++index)
        {
            const auto& raw = scopeEvents[index];
            ProfilerSpanSample span;
            span.name = raw.name;
            const auto thread = threadNames.find(raw.tid);
            span.threadName = thread != threadNames.end() ? thread->second : "Thread " + std::to_string(raw.tid);
            span.threadRole = ClassifyProfilerThreadRole(span.threadName);
            span.startUs = raw.ts;
            span.endUs = raw.ts + (raw.dur > 0 ? raw.dur : 0);
            frame.spans.push_back(std::move(span));
        }
        AssignDepths(frame.spans);
        result.frames.push_back(std::move(frame));
    }

    result.ok = true;
    return result;
}
}
