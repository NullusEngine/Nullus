#pragma once

#include "Assets/PrefabEditorWorkflow.h"
#include "Core/ResourceManagement/ResourceLifetimeRegistry.h"
#include "GameObject.h"

#include <cstddef>
#include <string>
#include <vector>

namespace NLS::Editor
{
    struct PrefabInstanceMarkedDestroyCleanupResult
    {
        bool removedRootInstance = false;
        bool removedObjectMapping = false;
        std::string releasedOwnerToken;
    };

    struct PrefabInstanceResourceOwnerRefreshResult
    {
        size_t rebuiltOwnerCount = 0u;
        bool hasDeferredGeneratedInstances = false;
    };

    std::string BuildPrefabInstanceResourceOwnerToken(
        const NLS::Editor::PrefabInstanceRecord& instance);

    bool ReleasePrefabInstanceResourceOwners(
        NLS::Core::ResourceLifetimeRegistry& registry,
        const std::string& ownerToken);

    bool AcquirePrefabResolvedAssetResourceOwners(
        NLS::Core::ResourceLifetimeRegistry& registry,
        const std::string& ownerToken,
        const std::vector<NLS::Engine::PrefabResolvedAsset>& resolvedAssets);

    bool HasPrefabResolvedArtifactResourceOwners(
        const std::vector<NLS::Engine::PrefabResolvedAsset>& resolvedAssets);

    bool RebuildPrefabInstancePreservedResourceOwnersForTrim(
        NLS::Core::ResourceLifetimeRegistry& registry,
        const std::string& ownerToken,
        const NLS::Editor::PrefabInstanceRecord& instance);

    PrefabInstanceResourceOwnerRefreshResult RefreshPrefabInstanceResourceOwnersForTrim(
        NLS::Core::ResourceLifetimeRegistry& lifetimeRegistry,
        const NLS::Editor::PrefabInstanceRegistry& registry);

    bool ShouldDeferImportedResourceTrimForPrefabInstances(
        const NLS::Editor::PrefabInstanceRegistry& registry);

    PrefabInstanceMarkedDestroyCleanupResult CleanupPrefabInstanceMarkedDestroy(
        NLS::Editor::PrefabInstanceRegistry& registry,
        NLS::Core::ResourceLifetimeRegistry& lifetimeRegistry,
        NLS::Engine::GameObject& object);
}
