#pragma once

#include "Assets/ArtifactManifest.h"
#include "Engine/Assets/PrefabAsset.h"
#include "EngineDef.h"
#include "Rendering/Assets/HlodProxySchema.h"
#include "Rendering/Assets/ImportedScene.h"

#include <vector>

namespace NLS::Engine
{
struct NLS_ENGINE_API GeneratedModelPrefabHLODSchema
{
    static constexpr const char* PropertyName = NLS::Render::HlodProxySchema::PropertyName;
    static constexpr const char* SourceField = NLS::Render::HlodProxySchema::SourceField;
    static constexpr const char* ImportedHierarchySource = NLS::Render::HlodProxySchema::ImportedHierarchySource;
    static constexpr const char* ClusterKeyField = NLS::Render::HlodProxySchema::ClusterKeyField;
    static constexpr const char* ChildrenField = NLS::Render::HlodProxySchema::ChildrenField;
    static constexpr const char* ProxySubAssetKeyField = NLS::Render::HlodProxySchema::ProxySubAssetKeyField;
    static constexpr const char* ClustersField = NLS::Render::HlodProxySchema::ClustersField;
    static constexpr const char* ActivationScreenRelativeSizeField =
        NLS::Render::HlodProxySchema::ActivationScreenRelativeSizeField;
    static constexpr const char* PixelErrorField = NLS::Render::HlodProxySchema::PixelErrorField;
    static constexpr const char* ProxySubAssetKeyPrefix = NLS::Render::kHlodProxySubAssetKeyPrefix;
};

NLS_ENGINE_API PrefabImportResult BuildGeneratedModelPrefab(
    const NLS::Render::ImportedScene& scene,
    const std::vector<NLS::Render::GeneratedSceneSubAsset>& subAssets,
    const NLS::Core::ArtifactManifest& manifest);
// Overload for callers that already planned HLOD clusters (the importer computed
// them to emit the proxy sub-assets). Passing the plans skips a second hierarchy
// walk during prefab construction.
NLS_ENGINE_API PrefabImportResult BuildGeneratedModelPrefab(
    const NLS::Render::ImportedScene& scene,
    const std::vector<NLS::Render::GeneratedSceneSubAsset>& subAssets,
    const NLS::Core::ArtifactManifest& manifest,
    const std::vector<NLS::Render::HlodProxyClusterPlan>& hlodProxyPlans);
}
