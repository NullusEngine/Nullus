#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Engine/Assets/PrefabAsset.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "EngineDef.h"

namespace NLS::Engine
{
struct SceneRendererMaterialArtifactBinding
{
    std::string rendererDebugName;
    uint32_t slotIndex = 0u;
    NLS::Engine::RuntimeAssetRef reference;
    NLS::Core::ArtifactType artifactType = NLS::Core::ArtifactType::Unknown;
    std::string loaderId;
    std::string artifactPath;
    bool resolved = false;
};

NLS_ENGINE_API std::vector<SceneRendererMaterialArtifactBinding> ResolveSceneRendererMaterialBindings(
    const NLS::Engine::PrefabArtifact& prefab,
    const NLS::Engine::RuntimeAssetDatabase& runtimeAssets);
}
