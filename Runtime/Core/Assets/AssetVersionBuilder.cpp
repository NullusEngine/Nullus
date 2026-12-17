#include "Assets/AssetVersionBuilder.h"

#include <algorithm>
#include <array>
#include <set>
#include <tuple>

namespace NLS::Core
{

std::vector<AssetDependencyRecord> AssetVersionBuilder::CollectDependencies(const ArtifactManifest& manifest)
{
    std::vector<AssetDependencyRecord> dependencies;
    std::set<std::tuple<AssetDependencyKind, std::string_view, std::string_view>> seen;
    const auto append = [&](const auto& records) {
        for (const auto& dependency : records)
        {
            if (seen.emplace(dependency.kind, dependency.value, dependency.hashOrVersion).second)
                dependencies.push_back(dependency);
        }
    };
    append(manifest.dependencies);
    for (const auto& artifact : manifest.subAssets)
    {
        if (artifact.dependencies)
            append(*artifact.dependencies);
    }
    return dependencies;
}

AssetVersionInputs AssetVersionBuilder::InputsFromManifest(
    const ArtifactManifest& manifest, const std::string& assetHash, const std::string& metaHash,
    bool dependsOnBuildTarget)
{
    AssetVersionInputs inputs;
    inputs.assetHash = assetHash;
    inputs.metaHash = metaHash;
    inputs.importerId = manifest.importerId;
    inputs.importerVersion = manifest.importerVersion;
    inputs.buildTarget = manifest.targetPlatform;
    inputs.dependsOnBuildTarget = dependsOnBuildTarget;
    inputs.assetName = manifest.sourcePath;
    inputs.dependencies = CollectDependencies(manifest);
    return inputs;
}

std::string AssetVersionBuilder::BuildTargetHash(const AssetVersionInputs& inputs)
{
    Sha256Hasher hasher;
    const auto feed = [&hasher](const std::string& line) {
        hasher.Update(reinterpret_cast<const uint8_t*>(line.data()), line.size());
    };
    feed("Nullus.AssetVersion.v1\n");
    feed("assetHash=" + inputs.assetHash + "\n");
    feed("metaHash=" + inputs.metaHash + "\n");
    feed("importer=" + inputs.importerId + ":" + std::to_string(inputs.importerVersion) + "\n");
    feed("buildTarget=" + std::string(inputs.dependsOnBuildTarget ? inputs.buildTarget : "-") + "\n");
    feed("name=" + inputs.assetName + "\n");

    auto dependencies = inputs.dependencies;
    std::sort(dependencies.begin(), dependencies.end(), [](const AssetDependencyRecord& a, const AssetDependencyRecord& b) {
        if (a.kind != b.kind)
            return a.kind < b.kind;
        if (a.value != b.value)
            return a.value < b.value;
        return a.hashOrVersion < b.hashOrVersion;
    });
    for (const auto& dependency : dependencies)
    {
        if (dependency.kind == AssetDependencyKind::BuildTarget || dependency.kind == AssetDependencyKind::ImporterVersion)
            continue;
        feed("dep:" + std::to_string(static_cast<int>(dependency.kind)) + "|" + dependency.value + "|" +
            dependency.hashOrVersion + "\n");
    }
    return ToHexString(hasher.Finalize());
}

const std::string& AssetVersionBuilder::CircularDependencyHash()
{
    static const std::string hash = [] {
        AssetVersionInputs inputs;
        inputs.assetName = "Nullus.CircularDependency";
        return BuildTargetHash(inputs);
    }();
    return hash;
}

}
