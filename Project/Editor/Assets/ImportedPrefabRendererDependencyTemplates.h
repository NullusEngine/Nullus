#pragma once

#include "Engine/Assets/PrefabAsset.h"
#include "Serialize/ObjectId.h"

#include <optional>
#include <string>
#include <vector>

namespace NLS::Editor
{
struct ImportedPrefabRendererDependencyTemplate
{
    NLS::Engine::ObjectId sourceObject;
    std::string meshPath;
    std::vector<std::string> materialPaths;
};

std::vector<ImportedPrefabRendererDependencyTemplate> BuildImportedPrefabRendererDependencyTemplates(
    const NLS::Engine::PrefabArtifact& prefab);
}
