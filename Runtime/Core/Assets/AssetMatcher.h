#pragma once

#include "CoreDef.h"
#include "Assets/AssetId.h"
#include "Assets/SourceAssetDB.h"

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace NLS::Core
{

class ImportedAssetDB;
struct ArtifactManifest;

/**
 * @brief Freshness classification of one asset version.
 */
enum class AssetStateKind
{
    UpToDate,
    NoMatch,
    Circular,
    Invalid,
};

/**
 * @brief Result of an asset state calculation.
 */
struct AssetState
{
    AssetStateKind kind = AssetStateKind::Invalid;
    std::string targetHash;
    std::string matchedPlatform;
};

/**
 * @brief Inputs for one asset-state calculation.
 */
struct AssetStateContext
{
    const SourceAssetDB* sourceDatabase = nullptr;
    // Preloaded source records; when set, the matcher never opens the
    // source database itself (callers that hold a snapshot use this).
    const std::vector<SourceAssetDBRecord>* sourceRecords = nullptr;
    const ImportedAssetDB* artifactDatabase = nullptr;
    std::string buildTarget;
    bool dependsOnBuildTarget = true;
    // These expectations describe the requested asset, not its recursive dependencies.
    std::string expectedImporterId;
    std::optional<uint32_t> expectedImporterVersion;
    std::string assetName;
    std::unordered_map<std::string, std::string> expectedPostprocessorVersions;
    std::function<bool(const AssetId&)> importIfNeeded;
    // Each dependency selects its own importer, path and platform inputs.
    std::function<void(const SourceAssetRecord&, AssetStateContext&)> configureSource;
    std::function<const SourceAssetRecord*(std::string_view)> resolvePath;
    std::function<const ArtifactManifest*(const AssetId&)> publishedManifest;
};

/**
 * @brief Matches stored manifests against current source state.
 */
class NLS_CORE_API AssetMatcher
{
public:
    /**
     * @brief Binds the matcher to one calculation context.
     * @param context Calculation context (must outlive the matcher).
     */
    explicit AssetMatcher(const AssetStateContext& context);

    /**
     * @brief Calculates the state of one asset, recursing into imported dependencies.
     * @param guid Asset to classify.
     * @param dependencyStack Assets currently being classified (cycle detection).
     * @return Classification with target hash.
     */
    [[nodiscard]] AssetState MatchAsset(const AssetId& guid, std::vector<AssetId>& dependencyStack) const;

private:
    const AssetStateContext& m_context;
    mutable const std::vector<SourceAssetDBRecord>* m_recordsView = nullptr;
    mutable std::optional<std::vector<SourceAssetDBRecord>> m_ownedRecords;
};

}
