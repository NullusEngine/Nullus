#pragma once

#include "CoreDef.h"
#include "Assets/ArtifactManifest.h"

#include <string>
#include <vector>

namespace NLS::Core
{

/**
 * @brief Inputs that identify one version of a cooked asset.
 */
struct AssetVersionInputs
{
    std::string assetHash;
    std::string metaHash;
    std::string importerId;
    uint32_t importerVersion = 0;
    std::string buildTarget;
    bool dependsOnBuildTarget = true;
    std::string assetName;
    std::vector<AssetDependencyRecord> dependencies;
};

/**
 * @brief Computes identity hashes for asset versions.
 */
class NLS_CORE_API AssetVersionBuilder
{
public:
    /**
     * @brief Collects deduplicated dependencies from a manifest and its sub-assets.
     * @param manifest Manifest to collect from.
     * @return Deduplicated dependency records in first-seen order.
     */
    static std::vector<AssetDependencyRecord> CollectDependencies(const ArtifactManifest& manifest);

    /**
     * @brief Builds version inputs from a stored manifest and current source hashes.
     * @param manifest Stored manifest.
     * @param assetHash Current source file hash.
     * @param metaHash Current meta file hash.
     * @param dependsOnBuildTarget Whether the build target participates in the hash.
     * @return Canonical version inputs.
     */
    static AssetVersionInputs InputsFromManifest(
        const ArtifactManifest& manifest, const std::string& assetHash, const std::string& metaHash,
        bool dependsOnBuildTarget);

    /**
     * @brief Hashes canonical version inputs into a target hash.
     * @param inputs Version inputs.
     * @return Lowercase hex SHA-256 digest.
     */
    static std::string BuildTargetHash(const AssetVersionInputs& inputs);

    /**
     * @brief Sentinel hash returned for circular dependency states.
     * @return Stable circular-dependency hash.
     */
    static const std::string& CircularDependencyHash();
};

}
