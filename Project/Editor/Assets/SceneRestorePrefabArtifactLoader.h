#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "Assets/AssetId.h"
#include "Assets/AssetImporterFacade.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/EditorAssetPathUtils.h"

namespace NLS::Engine
{
    class PrefabArtifact;
}

namespace NLS::Editor
{
    class EditorAssetDragDropBridge;

    inline std::shared_ptr<const NLS::Engine::PrefabArtifact> LoadSceneRestorePrefabArtifactReady(
        EditorAssetDragDropBridge& prefabArtifactLoader,
        const std::filesystem::path& projectRoot,
        const std::string& assetPath,
        const std::string& subAssetKey,
        NLS::Core::AssetId assetId,
        const std::filesystem::path& absoluteSourcePath,
        const std::string& sceneOwnerScope,
        const bool allowRepairReimport = true,
        const bool requireRendererArtifacts = true,
        std::string* diagnosticCode = nullptr,
        std::string* diagnosticMessage = nullptr,
        UnifiedPrefabLoadKey* loadedKey = nullptr)
    {
        auto loadRequest = MakeSceneRestoreUnifiedPrefabLoadRequest(
            NormalizePrefabSourceIdentity(
                projectRoot,
                assetPath,
                subAssetKey,
                assetId),
            sceneOwnerScope);
        if (!requireRendererArtifacts)
        {
            loadRequest.requiredReadiness = UnifiedPrefabReadiness::PrefabGraphOnly;
            loadRequest.allowPending = false;
        }
        // Prefer the baked prepared artifact (hot cache, then the persistent
        // prepared cache with its persisted source-to-runtime correspondence)
        // before the unified load falls back to the cold prefab resolver.
        const auto hotCacheKey = prefabArtifactLoader.TryFindImportedPrefabHotCacheKey(
            assetPath,
            subAssetKey,
            assetId,
            NLS::Core::InferAssetType(absoluteSourcePath),
            loadRequest.requiredReadiness);
        if (!hotCacheKey.has_value())
            (void)prefabArtifactLoader.TryPreloadExistingPreparedPrefabHotCache(loadRequest);
        auto unifiedLoad = prefabArtifactLoader.LoadUnifiedPrefabShared(loadRequest);
        auto artifact = std::move(unifiedLoad.prefab);
        if (loadedKey != nullptr)
        {
            if (unifiedLoad.key.has_value())
                *loadedKey = *unifiedLoad.key;
            else
                *loadedKey = {};
        }
        if (diagnosticCode != nullptr)
            *diagnosticCode = unifiedLoad.diagnosticCode;
        if (diagnosticMessage != nullptr)
            *diagnosticMessage = unifiedLoad.diagnosticMessage;

        const bool requiresRendererReadyRestore =
            NLS::Core::InferAssetType(absoluteSourcePath) == NLS::Core::AssetType::ModelScene;
        const bool shouldRepairGeneratedModelRestore =
            requiresRendererReadyRestore &&
            !artifact &&
            allowRepairReimport;
        if (!shouldRepairGeneratedModelRestore)
            return artifact;

        AssetImporterFacade importer(MakeProjectEditorAssetRoots(projectRoot));
        if (!importer.SaveAndReimport(assetPath))
            return artifact;

        unifiedLoad = prefabArtifactLoader.LoadUnifiedPrefabShared(loadRequest);
        if (loadedKey != nullptr)
        {
            if (unifiedLoad.key.has_value())
                *loadedKey = *unifiedLoad.key;
            else
                *loadedKey = {};
        }
        if (diagnosticCode != nullptr)
            *diagnosticCode = unifiedLoad.diagnosticCode;
        if (diagnosticMessage != nullptr)
            *diagnosticMessage = unifiedLoad.diagnosticMessage;
        return std::move(unifiedLoad.prefab);
    }
}
