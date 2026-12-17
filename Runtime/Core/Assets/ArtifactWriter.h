#pragma once

#include "Assets/ArtifactManifest.h"
#include "Assets/SerializedFile.h"
#include "Assets/AssetDiagnostics.h"
#include "CoreDef.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>
#include "Containers/Vector.h"

namespace NLS::Core
{
class IArtifactWriteCancellation
{
public:
    virtual ~IArtifactWriteCancellation() = default;
    virtual bool IsCancellationRequested() const = 0;
};

struct ArtifactPayload
{
    ArtifactPayload() = default;

    ArtifactPayload(
        std::string subAssetKeyValue,
        ArtifactType artifactTypeValue,
        std::string loaderIdValue,
        std::filesystem::path relativePathValue,
        std::vector<uint8_t> payloadValue)
        : subAssetKey(std::move(subAssetKeyValue))
        , artifactType(artifactTypeValue)
        , loaderId(std::move(loaderIdValue))
        , relativePath(std::move(relativePathValue))
        , payload(std::move(payloadValue))
    {
    }

    ArtifactPayload(
        std::string subAssetKeyValue,
        ArtifactType artifactTypeValue,
        std::string loaderIdValue,
        std::string displayNameValue,
        std::filesystem::path relativePathValue,
        std::vector<uint8_t> payloadValue)
        : subAssetKey(std::move(subAssetKeyValue))
        , artifactType(artifactTypeValue)
        , loaderId(std::move(loaderIdValue))
        , displayName(std::move(displayNameValue))
        , relativePath(std::move(relativePathValue))
        , payload(std::move(payloadValue))
    {
    }

    std::string subAssetKey;
    ArtifactType artifactType = ArtifactType::Unknown;
    std::string loaderId;
    std::string displayName;
    std::filesystem::path relativePath;
    NLS::Vector<uint8_t, NLS::Base::AllocationCategory::Engine> payload;
    NLS::Vector<AssetDependencyRecord, NLS::Base::AllocationCategory::Engine> dependencies;
    std::string codecId;
    std::vector<SerializedType> objectTypes;
    std::vector<SerializedObjectInfo> objects;
};

struct ArtifactWriteRequest
{
    AssetId sourceAssetId;
    std::string importerId;
    uint32_t importerVersion = 1u;
    std::string targetPlatform;
    std::string primarySubAssetKey;
    NLS::Vector<ArtifactPayload, NLS::Base::AllocationCategory::Engine> artifacts;
    NLS::Vector<AssetDependencyRecord, NLS::Base::AllocationCategory::Engine> dependencies;
    NLS::Vector<ImportedObjectIdentity, NLS::Base::AllocationCategory::Engine> objectIdentities;
};

struct ArtifactWriteResult
{
    bool committed = false;
    ArtifactManifest manifest;
    AssetDiagnostics diagnostics;
};

NLS_CORE_API std::filesystem::path BuildContentAddressedArtifactRelativePath(
    const ArtifactWriteRequest& request,
    const ArtifactPayload& artifact);

#if defined(NLS_ENABLE_TEST_HOOKS)
NLS_CORE_API void SetArtifactCacheDirectoryForTesting(std::filesystem::path directory);
#endif

class NLS_CORE_API ArtifactWriter
{
public:
    ArtifactWriter(std::filesystem::path stagingRoot, std::filesystem::path committedRoot);

    ArtifactWriteResult WriteAndCommit(
        const ArtifactWriteRequest& request,
        const ArtifactManifest* previousSuccessfulManifest,
        const IArtifactWriteCancellation* cancellation = nullptr) const;

    // Writes only supplied blobs and preserves all unrelated published entries.
    // The owner commits the returned manifest under its publication lock.
    ArtifactWriteResult WriteIncrementalAndCommit(
        const ArtifactWriteRequest& request,
        const ArtifactManifest& previousSuccessfulManifest,
        const std::vector<std::string>& removedSubAssets = {},
        const IArtifactWriteCancellation* cancellation = nullptr) const;

private:
    std::filesystem::path m_stagingRoot;
    std::filesystem::path m_committedRoot;
};
}
