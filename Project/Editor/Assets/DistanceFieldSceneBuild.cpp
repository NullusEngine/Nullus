#include "Assets/DistanceFieldSceneBuild.h"

#include <set>
#include "Assets/AssetDatabase.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Components/SkinnedMeshRenderer.h"
#include "GameObject.h"
#include "SceneSystem/Scene.h"
#include "Serialize/ObjectRef.h"

namespace NLS::Editor
{
std::vector<std::string> CollectSceneDistanceFieldModelAssets(
    const Engine::Scene& scene, std::span<const NLS::Editor::EditorAssetRoot> databaseRoots)
{
    std::set<std::string> paths;
    for (auto* object : scene.GetGameObjects())
    {
        if (!object || !object->IsActive() || object->IsEditorTransient()) continue;
        const auto* renderer = object->GetComponent<Engine::MeshRenderer>();
        const auto* filter = object->GetComponent<Engine::MeshFilter>();
        if (!renderer || !renderer->IsSelfEnabled() || !renderer->GetAffectDistanceField() || !filter ||
            object->GetComponent<Engine::SkinnedMeshRenderer>()) continue;
        Engine::ObjectIdentifier identifier;
        if (!Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
                filter->GetMeshReference().GetInstanceID(), identifier) || !identifier.IsAsset()) continue;
        auto path = NLS::Editor::AssetDatabase::GUIDToAssetPath(identifier.guid.ToString(), databaseRoots);
        if (path.starts_with("Assets/")) paths.insert(std::move(path));
    }
    return {paths.begin(), paths.end()};
}
}
