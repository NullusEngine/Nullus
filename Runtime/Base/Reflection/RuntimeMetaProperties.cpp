#include "Precompiled.h"

#include "Reflection/RuntimeMetaProperties.h"

namespace NLS::meta
{
namespace
{
constexpr std::string_view whitespace = " \t\r\n";

std::string_view Trim(std::string_view value)
{
    const auto first = value.find_first_not_of(whitespace);
    if (first == std::string_view::npos)
        return {};
    return value.substr(first, value.find_last_not_of(whitespace) - first + 1u);
}
}

Tag::Tag(const char* input)
{
    if (input)
        Parse(input);
}

ElementType::ElementType(const char* name)
{
    if (name != nullptr && name[0] != '\0')
        m_names.emplace_back(name);
}

ElementType::ElementType(const char* first, const char* second) : ElementType(first)
{
    if (second != nullptr && second[0] != '\0')
        m_names.emplace_back(second);
}

bool Tag::HasTag(const std::string_view name) const
{
    return m_tags.contains(name);
}

std::string_view Tag::GetTag(const std::string_view name) const
{
    const auto found = m_tags.find(name);
    return found == m_tags.end() ? std::string_view{} : std::string_view(found->second);
}

void Tag::ParseSingle(const std::string_view input)
{
    const auto token = Trim(input);
    const auto separator = token.find('=');
    const auto name = Trim(token.substr(0, separator));
    if (name.empty())
        return;
    const auto value = separator == std::string_view::npos ? std::string_view{} : Trim(token.substr(separator + 1u));
    m_tags[std::string(name)] = std::string(value);
}

void Tag::Parse(std::string_view input)
{
    input = Trim(input);
    if (input.empty())
        return;
    if (input.front() != '-')
    {
        ParseSingle(input);
        return;
    }

    input.remove_prefix(1u);
    while (true)
    {
        auto scan = input.find_first_of(whitespace);
        auto next = std::string_view::npos;
        while (scan != std::string_view::npos)
        {
            const auto candidate = input.find_first_not_of(whitespace, scan);
            const auto previous = Trim(input.substr(0, scan));
            if (candidate != std::string_view::npos && input[candidate] == '-' &&
                (previous.empty() || previous.back() != '='))
            {
                next = candidate;
                break;
            }
            scan = input.find_first_of(whitespace, candidate);
        }
        ParseSingle(input.substr(0, next));
        if (next == std::string_view::npos)
            break;
        input.remove_prefix(next + 1u);
    }
}

OverlayAttribute::OverlayAttribute(const char* windowType, const char* id, const char* displayName,
                                   const char* ussName, const int defaultDockZone, const int defaultDockPosition,
                                   const int defaultDockIndex, const int defaultLayout, const bool defaultDisplay,
                                   const float defaultWidth, const float defaultHeight,
                                   const float minWidth, const float minHeight, const float maxWidth, const float maxHeight,
                                   const int priority, const char* group)
    : m_windowType(windowType ? windowType : ""), m_id(id ? id : ""), m_displayName(displayName ? displayName : ""), m_ussName(ussName && ussName[0] != '\0' ? ussName : (id ? id : "")), m_defaultDisplay(defaultDisplay), m_defaultDockZone(defaultDockZone), m_defaultDockPosition(defaultDockPosition), m_defaultDockIndex(defaultDockIndex), m_defaultLayout(defaultLayout), m_defaultWidth(defaultWidth), m_defaultHeight(defaultHeight), m_minWidth(minWidth), m_minHeight(minHeight), m_maxWidth(maxWidth), m_maxHeight(maxHeight), m_priority(priority), m_group(group ? group : "")
{
}

OverlayAttribute::OverlayAttribute(const char* windowType, const char* id, const int dock,
                                   const int order, const float width, const float height, const int priority)
    : OverlayAttribute(windowType, id, id, id,
                       // Legacy encoding was Top=0, Left=1, Right=2, Bottom=3, Floating=4,
                       // LeftColumn=5, RightColumn=6. DockZone is LeftToolbar=0,
                       // RightToolbar=1, TopToolbar=2, BottomToolbar=3, LeftColumn=4,
                       // RightColumn=5, Floating=6, LeftDynamicPanel=7, RightDynamicPanel=8.
                       dock == 0 ? 2 : dock == 1 ? 0 :
                                   dock == 2     ? 1 :
                                   dock == 3     ? 3 :
                                   dock == 4     ? 6 :
                                   dock == 5     ? 4 :
                                   dock == 6     ? 5 :
                                                   6,
                       /*defaultDockPosition=*/0, order, /*defaultLayout=*/4,
                       /*defaultDisplay=*/true,
                       width, height,
                       UnsetSize, UnsetSize, UnsetSize, UnsetSize,
                       priority, "")
{
}
}