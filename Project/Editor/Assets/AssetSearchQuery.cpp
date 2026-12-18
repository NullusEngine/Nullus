#include "Assets/AssetSearchQuery.h"

#include <algorithm>
#include <cctype>

namespace NLS::Editor
{
namespace
{
std::string LowerAscii(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c)
                   { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string TrimAscii(std::string_view value)
{
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
        return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return std::string(value.substr(first, last - first + 1));
}

void AppendNameToken(AssetSearchQuery& query, const std::string& token)
{
    if (token.empty())
        return;
    if (!query.name.empty())
        query.name += ' ';
    query.name += token;
}

bool AddTypeToken(AssetSearchQuery& query, const std::string& value)
{
    const auto lowered = LowerAscii(value);
    for (const auto type : AssetBrowserItemTypeFilterOptions())
    {
        if (LowerAscii(AssetBrowserItemTypeDisplayLabel(type)) == lowered)
        {
            if (std::find(query.types.begin(), query.types.end(), type) == query.types.end())
                query.types.push_back(type);
            return true;
        }
    }
    const auto alias = lowered == "texture2d" || lowered == "sprite" ? std::optional<AssetBrowserItemType>(AssetBrowserItemType::Texture) : std::nullopt;
    if (alias.has_value() && std::find(query.types.begin(), query.types.end(), *alias) == query.types.end())
    {
        query.types.push_back(*alias);
    }
    return alias.has_value();
}

void AddUniqueToken(std::vector<std::string>& values, const std::string& value)
{
    const auto trimmed = TrimAscii(value);
    if (trimmed.empty())
        return;
    const auto lowered = LowerAscii(trimmed);
    for (const auto& existing : values)
        if (LowerAscii(existing) == lowered)
            return;
    values.push_back(trimmed);
}

bool AddScopeToken(AssetSearchQuery& query, const std::string& value)
{
    const auto lowered = LowerAscii(value);
    if (lowered == "packages" || lowered == "package")
    {
        query.scope = AssetBrowserSearchScope::Packages;
        return true;
    }
    if (lowered == "all" || lowered == "project")
    {
        query.scope = AssetBrowserSearchScope::All;
        return true;
    }
    if (lowered == "assets")
    {
        query.scope = AssetBrowserSearchScope::AllAssets;
        return true;
    }
    if (lowered == "selected" || lowered == "current" || lowered == "folder")
    {
        query.scope = AssetBrowserSearchScope::CurrentFolder;
        return true;
    }
    return false;
}

bool AddImportLogToken(AssetSearchQuery& query, const std::string& value)
{
    const auto lowered = LowerAscii(value);
    if (lowered == "warnings" || lowered == "warning")
        query.importLogFilter = 1;
    else if (lowered == "errors" || lowered == "error")
        query.importLogFilter = 2;
    else if (lowered == "all")
        query.importLogFilter = 3;
    else if (lowered == "none")
        query.importLogFilter = 0;
    else
        return false;
    query.hasImportLogFilter = true;
    return true;
}

std::vector<std::string> SplitQueryTokens(std::string_view text)
{
    std::vector<std::string> tokens;
    std::string current;
    bool quoted = false;
    const auto flush = [&]
    {
        if (!current.empty())
        {
            tokens.push_back(std::move(current));
            current.clear();
        }
    };
    for (const char c : text)
    {
        if (c == '"')
        {
            quoted = !quoted;
            continue;
        }
        if (!quoted && (c == ' ' || c == '\t'))
        {
            flush();
            continue;
        }
        current += c;
    }
    flush();
    return tokens;
}
} // namespace

AssetSearchQuery ParseAssetSearchQuery(std::string_view text)
{
    AssetSearchQuery query;
    for (const auto& token : SplitQueryTokens(text))
    {
        const auto separator = token.find_first_of(":=");
        bool consumed = false;
        if (separator != std::string::npos && separator > 0)
        {
            const auto key = LowerAscii(token.substr(0, separator));
            const auto value = token.substr(separator + 1);
            if (!value.empty())
            {
                if (key == "t" || key == "type")
                    consumed = AddTypeToken(query, value);
                else if (key == "l" || key == "label")
                {
                    AddUniqueToken(query.labels, value);
                    consumed = true;
                }
                else if (key == "a" || key == "scope")
                    consumed = AddScopeToken(query, value);
                else if (key == "i" || key == "log")
                    consumed = AddImportLogToken(query, value);
                else if (key == "ref")
                {
                    query.referencedBy.push_back(value);
                    consumed = true;
                }
                else if (key == "glob")
                {
                    query.pathGlob = value;
                    consumed = true;
                }
                else if (key == "b" || key == "pack")
                {
                    AddUniqueToken(query.packNames, value);
                    consumed = true;
                }
            }
        }
        if (!consumed)
            AppendNameToken(query, token);
    }
    return query;
}

std::string BuildAssetSearchQueryText(const AssetSearchQuery& query)
{
    std::string text = query.name;
    const auto append = [&text](const std::string& token)
    {
        if (!token.empty())
        {
            if (!text.empty())
                text += ' ';
            text += token;
        }
    };
    const auto quote = [](const std::string& value)
    {
        return value.find_first_of(" \t") == std::string::npos ? value : "\"" + value + "\"";
    };
    for (const auto type : query.types)
        append(std::string("t:") + AssetBrowserItemTypeDisplayLabel(type));
    for (const auto& label : query.labels)
        append("l:" + quote(label));
    for (const auto& target : query.referencedBy)
        append("ref:\"" + target + "\"");
    for (const auto& pack : query.packNames)
        append("b:" + quote(pack));
    if (!query.pathGlob.empty())
        append(query.pathGlob.find(' ') != std::string::npos
            ? "glob:\"" + query.pathGlob + "\""
            : "glob:" + query.pathGlob);
    if (query.scope.has_value())
    {
        switch (*query.scope)
        {
            case AssetBrowserSearchScope::AllAssets:
                append("a:assets");
                break;
            case AssetBrowserSearchScope::All:
                append("a:all");
                break;
            case AssetBrowserSearchScope::Packages:
                append("a:packages");
                break;
            case AssetBrowserSearchScope::CurrentFolder:
                append("a:selected");
                break;
        }
    }
    if (query.hasImportLogFilter)
    {
        switch (query.importLogFilter)
        {
            case 1:
                append("i:warnings");
                break;
            case 2:
                append("i:errors");
                break;
            case 3:
                append("i:all");
                break;
            default:
                append("i:none");
                break;
        }
    }
    return text;
}
} // namespace NLS::Editor
