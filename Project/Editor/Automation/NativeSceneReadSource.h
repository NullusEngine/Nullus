#pragma once
#include "EditorSceneQueries.h"
#include <Object/Object.h>
#include <functional>
#include <unordered_map>

namespace NLS::Engine { class GameObject; class Scene; }
namespace NLS::Editor
{
struct EditorReadSelection
{
    std::vector<Engine::GameObject*> objects;
    Engine::GameObject* active=nullptr;
};
class NativeSceneReadSource final : public IEditorSceneReadSource
{
public:
    using SceneReader=std::function<Engine::Scene*()>;
    using SelectionReader=std::function<EditorReadSelection()>;
    NativeSceneReadSource(SceneReader scene,SelectionReader selection);
    std::string CurrentSceneKey() override;
    Json CaptureHierarchy(const SceneReadBudget& budget) override;
    Json CaptureSelection(const SceneReadBudget& budget) override;
    Json ReadObject(std::string_view objectId,const SceneReadBudget& budget) override;
private:
    Engine::Scene* Current() const;
    SceneReader m_sceneReader;
    SelectionReader m_selectionReader;
    NLS::Object::Handle m_scene;
    std::unordered_map<std::string,NLS::Object::Handle> m_objects;
};
}
