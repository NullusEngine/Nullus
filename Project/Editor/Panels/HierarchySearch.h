#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace NLS::Editor
{
enum class HierarchySearchMode : std::uint8_t
{
    All,
    Name,
    Type
};

struct HierarchySearchTerms
{
    std::vector<std::string> names;
    std::vector<std::string> types;
    // Leading '-' terms exclude matches (-t:Type / -name filters).
    std::vector<std::string> excludeNames;
    std::vector<std::string> excludeTypes;
};

inline unsigned char FoldHierarchySearchCharacter(const unsigned char character)
{
    return static_cast<unsigned char>(std::tolower(character));
}

inline bool ContainsHierarchySearchText(const std::string_view text, const std::string_view query)
{
    if (query.empty())
        return true;
    return std::search(text.begin(), text.end(), query.begin(), query.end(),
        [](const char left, const char right) {
            return FoldHierarchySearchCharacter(static_cast<unsigned char>(left)) ==
                FoldHierarchySearchCharacter(static_cast<unsigned char>(right));
        }) != text.end();
}

// Mirrors the common hierarchy-search portion of SearchUtility: free text,
// quoted phrases, and t:/t= component-type filters.
inline HierarchySearchTerms ParseHierarchySearchTerms(
    const std::string_view query, const HierarchySearchMode mode = HierarchySearchMode::All)
{
    HierarchySearchTerms result;
    std::string token;
    bool quoted = false;
    bool tokenStartedQuoted = false;
    const auto flush = [&]() {
        if (token.empty())
            return;
        // Exclusion: -text or -t:Type. A lone '-' stays a name term.
        if (!tokenStartedQuoted && token.size() > 1u && token.front() == '-')
        {
            const auto rest = token.substr(1u);
            const auto separator = rest.find_first_of(":=");
            const bool hasTypePrefix = separator == 1u &&
                FoldHierarchySearchCharacter(static_cast<unsigned char>(rest.front())) == 't';
            if (hasTypePrefix)
                result.excludeTypes.emplace_back(rest.substr(separator + 1u));
            else
                result.excludeNames.emplace_back(rest);
            token.clear();
            tokenStartedQuoted = false;
            return;
        }
        const auto separator = token.find_first_of(":=");
        const bool hasTypePrefix = !tokenStartedQuoted && separator == 1u &&
            FoldHierarchySearchCharacter(static_cast<unsigned char>(token.front())) == 't';
        if (mode == HierarchySearchMode::Type)
            result.types.emplace_back(hasTypePrefix ? token.substr(separator + 1u) : token);
        else if (mode == HierarchySearchMode::All && hasTypePrefix)
            result.types.emplace_back(token.substr(separator + 1u));
        else
            result.names.emplace_back(std::move(token));
        token.clear();
        tokenStartedQuoted = false;
    };

    for (const char character : query)
    {
        if (character == '"')
        {
            if (!quoted && token.empty())
                tokenStartedQuoted = true;
            quoted = !quoted;
            continue;
        }
        const bool separator = character == ' ' || character == '\t' || character == '\n' ||
            character == ',' || character == '*' || character == '?';
        if (!quoted && separator)
        {
            flush();
            continue;
        }
        token.push_back(character);
    }
    flush();
    return result;
}

// Natural ordering for flat search results. Numeric runs compare by numeric
// magnitude, so "Object 2" sorts before "Object 10".
inline int CompareHierarchyNamesNaturally(const std::string_view left, const std::string_view right)
{
    std::size_t leftIndex = 0u;
    std::size_t rightIndex = 0u;
    while (leftIndex < left.size() && rightIndex < right.size())
    {
        const auto leftCharacter = static_cast<unsigned char>(left[leftIndex]);
        const auto rightCharacter = static_cast<unsigned char>(right[rightIndex]);
        if (std::isdigit(leftCharacter) && std::isdigit(rightCharacter))
        {
            const auto leftEnd = left.find_first_not_of("0123456789", leftIndex);
            const auto rightEnd = right.find_first_not_of("0123456789", rightIndex);
            const auto leftRunEnd = leftEnd == std::string_view::npos ? left.size() : leftEnd;
            const auto rightRunEnd = rightEnd == std::string_view::npos ? right.size() : rightEnd;
            auto leftSignificant = leftIndex;
            auto rightSignificant = rightIndex;
            while (leftSignificant < leftRunEnd && left[leftSignificant] == '0')
                ++leftSignificant;
            while (rightSignificant < rightRunEnd && right[rightSignificant] == '0')
                ++rightSignificant;
            const auto leftDigits = leftRunEnd - leftSignificant;
            const auto rightDigits = rightRunEnd - rightSignificant;
            if (leftDigits != rightDigits)
                return leftDigits < rightDigits ? -1 : 1;
            for (std::size_t digit = 0u; digit < leftDigits; ++digit)
            {
                if (left[leftSignificant + digit] != right[rightSignificant + digit])
                    return left[leftSignificant + digit] < right[rightSignificant + digit] ? -1 : 1;
            }
            leftIndex = leftRunEnd;
            rightIndex = rightRunEnd;
            continue;
        }
        const auto foldedLeft = FoldHierarchySearchCharacter(leftCharacter);
        const auto foldedRight = FoldHierarchySearchCharacter(rightCharacter);
        if (foldedLeft != foldedRight)
            return foldedLeft < foldedRight ? -1 : 1;
        ++leftIndex;
        ++rightIndex;
    }
    if (leftIndex == left.size() && rightIndex == right.size())
        return 0;
    return leftIndex == left.size() ? -1 : 1;
}
} // namespace NLS::Editor
