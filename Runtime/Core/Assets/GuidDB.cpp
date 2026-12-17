#include "Assets/GuidDB.h"

#include <algorithm>
#include <charconv>

namespace NLS::Core
{
namespace
{
std::string EscapeField(const std::string& value)
{
    std::string out;
    out.reserve(value.size());
    for (const char c : value)
    {
        if (c == '\\')
            out += "\\\\";
        else if (c == '\t')
            out += "\\t";
        else if (c == '\n')
            out += "\\n";
        else
            out += c;
    }
    return out;
}

std::string UnescapeField(const std::string& value)
{
    std::string out;
    out.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i)
    {
        if (value[i] == '\\' && i + 1 < value.size())
        {
            const char next = value[++i];
            out += next == 't' ? '\t' : next == 'n' ? '\n' :
                                                      next;
        }
        else
        {
            out += value[i];
        }
    }
    return out;
}

std::string JoinFields(const std::vector<std::string>& fields)
{
    std::string out;
    for (size_t i = 0; i < fields.size(); ++i)
    {
        if (i != 0)
            out += '\t';
        out += EscapeField(fields[i]);
    }
    return out;
}

std::vector<std::string> SplitFields(const std::string& value)
{
    std::vector<std::string> out;
    size_t begin = 0;
    while (true)
    {
        const auto pos = value.find('\t', begin);
        if (pos == std::string::npos)
        {
            out.push_back(UnescapeField(value.substr(begin)));
            break;
        }
        out.push_back(UnescapeField(value.substr(begin, pos - begin)));
        begin = pos + 1;
    }
    return out;
}

template<class T>
bool ParseNumber(const std::string& text, T& value)
{
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end;
}
} // namespace

std::string GuidDB::Encode(const Row& row)
{
    return JoinFields({
        row.guid.ToString(),
        row.metaHash,
        row.assetHash,
        row.importerId,
        std::to_string(row.importerVersion),
        std::to_string(row.assetType),
        row.assetTypeId,
        row.readOnly ? "1" : "0",
        row.relativePath,
    });
}

std::optional<GuidDB::Row> GuidDB::Parse(const std::string& value)
{
    const auto fields = SplitFields(value);
    if (fields.size() != 9)
        return std::nullopt;
    Row row;
    const auto guid = Guid::TryParse(fields[0]);
    if (!guid || !guid->IsValid() || !ParseNumber(fields[4], row.importerVersion) || !ParseNumber(fields[5], row.assetType))
        return std::nullopt;
    row.guid = AssetId(*guid);
    row.metaHash = fields[1];
    row.assetHash = fields[2];
    row.importerId = fields[3];
    row.assetTypeId = fields[6];
    row.readOnly = fields[7] == "1";
    row.relativePath = fields[8];
    return row;
}

SourceAssetRecord GuidDB::ToRecord(const std::string& pathKey, const Row& row)
{
    SourceAssetRecord record;
    record.id = row.guid;
    record.absolutePath = std::filesystem::path(pathKey);
    record.relativePath = std::filesystem::path(row.relativePath);
    record.metaPath = GetAssetMetaPath(record.absolutePath);
    record.importerId = row.importerId;
    record.importerVersion = row.importerVersion;
    record.assetType = static_cast<AssetType>(row.assetType);
    record.assetTypeId = AssetTypeId(row.assetTypeId);
    record.readOnly = row.readOnly;
    return record;
}

void GuidDB::OrderClaims(std::span<HashDB::DirEntry> entries, const Rows& previousRows)
{
    // A copied sidecar must not steal its owner's GUID just because it sorts first.
    const auto priority = [&](const HashDB::DirEntry& item)
    {
        if (item.readOnly)
            return 0;
        const auto previous = previousRows.find(item.key);
        if (previous != previousRows.end() && (!item.loadedMeta || item.loadedMeta->id == previous->second.guid))
            return 1;
        return item.loadedMeta ? 2 : 3;
    };
    const auto compareClaims = [&](const HashDB::DirEntry& a, const HashDB::DirEntry& b)
    {
        const auto left = priority(a);
        const auto right = priority(b);
        return left == right ? a.key < b.key : left < right;
    };
    std::sort(entries.begin(), entries.end(), compareClaims);
}

bool GuidDB::Claim(const HashDB::DirEntry& item, AssetMeta& meta, const Row* existing, const AssetMeta* recovered,
                   std::string_view deleted, AssetDiagnostics& diagnostics)
{
    AssetId candidate = meta.id;
    if (!item.readOnly && (!item.loadedMeta || !candidate.IsValid()))
    {
        if (recovered)
        {
            meta = *recovered;
            candidate = meta.id;
        }
        else if (existing)
            candidate = existing->guid;
        else if (const auto restored = Guid::TryParse(deleted))
            candidate = AssetId(*restored);
    }
    if (!candidate.IsValid())
        candidate = AssetId::New();

    const auto claimed = claimedPaths.find(candidate.ToString());
    if (claimed != claimedPaths.end() && claimed->second != item.key)
    {
        if (item.readOnly)
        {
            diagnostics.push_back({AssetDiagnosticSeverity::Error, "duplicate-asset-guid", candidate, item.absolutePath, "Duplicate asset GUID found while scanning read-only source assets."});
            return false;
        }
        candidate = AssetId::New();
        diagnostics.push_back({AssetDiagnosticSeverity::Warning, "duplicate-asset-guid-repaired", candidate, item.absolutePath, "Duplicate asset GUID found while scanning source assets. Generated a new editable metadata identity."});
    }
    claimedPaths[candidate.ToString()] = item.key;
    meta.id = candidate;
    return true;
}
} // namespace NLS::Core
