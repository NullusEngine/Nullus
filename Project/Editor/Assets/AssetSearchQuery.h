#pragma once

#include "Assets/AssetBrowserPresentation.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Editor
{
/// @brief Structured form of an Asset Browser search text.
///
/// Free text is kept verbatim (whitespace collapsed); recognized `key:value`
/// and `key=value` tokens become structured conditions. Unknown keys stay in
/// the free text so queries round-trip without loss.
struct AssetSearchQuery
{
    std::string name;
    std::vector<AssetBrowserItemType> types;
    std::string pathGlob;
    std::vector<std::string> packNames;
    std::vector<std::string> referencedBy;
    std::vector<std::string> labels;
    std::optional<AssetBrowserSearchScope> scope;
    // Same encoding as AssetBrowserBuildOptions::importLogFilter.
    int importLogFilter = 0;
    bool hasImportLogFilter = false;
};

/// @brief Parses Asset Browser search text into structured conditions.
/// @param text Raw search text; double-quoted spans stay together as one token.
/// @return Parsed query; unrecognized tokens are accumulated into `name`.
AssetSearchQuery ParseAssetSearchQuery(std::string_view text);

/// @brief Serializes a parsed query back to editable search text.
/// @param query Parsed query to serialize.
/// @return Search text that re-parses to the same conditions.
std::string BuildAssetSearchQueryText(const AssetSearchQuery& query);
} // namespace NLS::Editor
