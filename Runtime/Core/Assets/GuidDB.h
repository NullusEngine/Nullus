#pragma once

#include "Assets/HashDB.h"
#include "Assets/SourceAssetDB.h"

namespace NLS::Core
{
/// @brief Encodes source identities and assigns each GUID to one mounted source.
class GuidDB
{
public:
    /// @brief PathToGuid record, including the hashes used by the importer matcher.
    struct Row
    {
        AssetId guid;
        std::string metaHash;
        std::string assetHash;
        std::string importerId;
        uint32_t importerVersion = 1;
        int assetType = 0;
        std::string assetTypeId;
        bool readOnly = false;
        std::string relativePath;
        friend bool operator==(const Row&, const Row&) = default;
    };

    using Rows = std::unordered_map<std::string, Row>;

    /// @brief Encodes a source row in the persisted nine-field format.
    /// @param row Source metadata and hashes.
    /// @return Escaped row.
    static std::string Encode(const Row& row);

    /// @brief Decodes a source row without modifying the catalog.
    /// @param value Encoded row.
    /// @return Valid source data, or no value for an invalid row.
    static std::optional<Row> Parse(const std::string& value);

    /// @brief Reconstructs a mounted source from a persisted forward mapping.
    /// @param pathKey Normalized source path.
    /// @param row Decoded identity and importer settings.
    /// @return Source record used by catalog readers.
    static SourceAssetRecord ToRecord(const std::string& pathKey, const Row& row);

    /// @brief Orders existing owners before copied sidecars during conflict resolution.
    /// @param entries Enumerated entries for this refresh.
    /// @param previous Committed identities by physical path.
    static void OrderClaims(std::span<HashDB::DirEntry> entries, const Rows& previous);

    /// @brief Assigns a unique GUID, retaining previous or deleted identities where available.
    /// @param item Mounted source under consideration.
    /// @param meta Metadata updated with the selected identity.
    /// @param existing Previous source at this path, when available.
    /// @param recovered Sidecar recovered after an unambiguous move.
    /// @param deleted Last identity retired at the path.
    /// @param diagnostics Destination for duplicate identity diagnostics.
    /// @return False when a read-only duplicate cannot be repaired.
    bool Claim(const HashDB::DirEntry& item, AssetMeta& meta, const Row* existing,
               const AssetMeta* recovered, std::string_view deleted, AssetDiagnostics& diagnostics);

    /// @brief Previously committed owners outside the scan and successful claims inside it.
    std::unordered_map<std::string, std::string> claimedPaths;
};
} // namespace NLS::Core
