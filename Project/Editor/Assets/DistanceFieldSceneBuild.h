#pragma once
#include "Assets/EditorAssetPath.h"
#include <span>

#include <string>
#include <vector>

namespace NLS::Engine { class Scene; }
namespace NLS::Editor
{
// Resolve authoring identities, including meshes that have not finished loading.
// A source model is imported once even when its sections have many instances.
std::vector<std::string> CollectSceneDistanceFieldModelAssets(
    const Engine::Scene& scene, std::span<const NLS::Editor::EditorAssetRoot> databaseRoots);
}
