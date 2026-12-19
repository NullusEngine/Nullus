#pragma once

#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Render
{
/**
 * @brief Reconstructs the compiler cache input for the current source and its transitive includes.
 * @param path Source file used by the compilation stages.
 * @param includeDirectories Search paths in compiler order.
 * @return Source fingerprint input, or no value when an include cannot be tracked.
 */
std::optional<std::string> ReadShaderSourceDependencyFingerprint(
    const std::string& path,
    std::vector<std::string> includeDirectories);

// No value means this is not an include. An empty value means an include
// directive has no literal path; otherwise the view refers to the input line.
inline std::optional<std::string_view> ParseShaderIncludeDirective(std::string_view line)
{
    size_t offset = 0u;
    const auto skipWhitespace = [&]()
    {
        while (offset < line.size() && std::isspace(static_cast<unsigned char>(line[offset])))
            ++offset;
    };
    skipWhitespace();
    if (offset == line.size() || line[offset++] != '#')
        return std::nullopt;
    skipWhitespace();
    constexpr std::string_view include = "include";
    if (line.substr(offset, include.size()) != include)
        return std::nullopt;
    offset += include.size();
    if (offset < line.size() &&
        (std::isalnum(static_cast<unsigned char>(line[offset])) || line[offset] == '_'))
        return std::nullopt;
    skipWhitespace();
    if (offset == line.size() || (line[offset] != '<' && line[offset] != '"'))
        return std::string_view{};
    const auto begin = ++offset;
    const auto end = line.find_first_of(">\"", begin);
    if (end == std::string_view::npos || end == begin)
        return std::string_view{};
    return line.substr(begin, end - begin);
}
}
