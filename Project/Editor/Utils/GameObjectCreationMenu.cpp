#include <Debug/Logger.h>
#include <Object/Object.h>
#include <Reflection/Type.h>
#include <SceneSystem/Scene.h>
#include <SceneSystem/SceneManager.h>
#include <ServiceLocator.h>

#include <utility>

#include "Core/EditorActions.h"
#include "Core/Context.h"
#include "Panels/HierarchyUndo.h"
#include "Undo/EditorUndoService.h"
#include "Utils/GameObjectCreationMenu.h"
#include "GameObject.h"
#include "Components/LightComponent.h"
#include "Components/CameraComponent.h"
#include "Components/SpriteRendererComponent.h"
#include "Components/MeshFilter.h"
#include "Engine/PrimitiveType.h"
using namespace NLS;
using namespace NLS::Editor;

namespace
{
NLS::Editor::UndoScopeId BuildCreationUndoScope(const NLS::Engine::Scene& scene)
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
        return {};
    return NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>().GetUndoScopeForScene(scene);
}

NLS::Engine::GameObject* ResolveCreationParent(const InstanceID parentId)
{
    return parentId == NLS::InstanceID_None
        ? nullptr
        : NLS::Object::IDToPointer<NLS::Engine::GameObject>(parentId);
}

NLS::Engine::Scene* ResolveCreationScene(NLS::Engine::GameObject* parent)
{
    if (parent != nullptr)
        return parent->GetScene();

    const auto& context = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>().GetContext();
    if (context.activePrefabStage.has_value() && context.activePrefabStage->stageScene)
        return context.activePrefabStage->stageScene.get();
    return context.sceneManager.GetCurrentScene();
}

template<typename TFactory>
void ExecuteCreationThroughUndo(const InstanceID parentId, TFactory&& factory)
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>() ||
        !NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
    {
        NLS_LOG_WARNING("GameObject creation was rejected because the global Undo service is unavailable.");
        return;
    }

    auto* parent = ResolveCreationParent(parentId);
    if (parentId != NLS::InstanceID_None && parent == nullptr)
    {
        NLS_LOG_WARNING("GameObject creation was rejected because its parent no longer exists.");
        return;
    }

    auto* scene = ResolveCreationScene(parent);
    if (scene == nullptr)
    {
        NLS_LOG_WARNING("GameObject creation was rejected because there is no editable Scene.");
        return;
    }

    auto& undoService = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>();
    const auto result = factory(undoService, *scene, parent, BuildCreationUndoScope(*scene));
    if (!result.Succeeded())
    {
        NLS_LOG_WARNING(
            "GameObject creation was not applied through Undo: " +
            (result.message.empty() ? std::string("Undo service rejected the command.") : result.message));
    }
}

template<class T>
void CreateGameObjectWithComponentThroughUndo(const InstanceID parentId)
{
    ExecuteCreationThroughUndo(parentId, [](
        NLS::Editor::EditorUndoService& undoService,
        NLS::Engine::Scene& scene,
        NLS::Engine::GameObject* parent,
        NLS::Editor::UndoScopeId scope)
    {
        return NLS::Editor::CreateGameObjectWithComponent(
            undoService,
            scene,
            parent,
            NLS_TYPEOF(T).GetName(),
            std::move(scope));
    });
}

void CreatePrimitiveThroughUndo(
    const InstanceID parentId,
    const NLS::Engine::PrimitiveType primitiveType)
{
    ExecuteCreationThroughUndo(parentId, [primitiveType](
        NLS::Editor::EditorUndoService& undoService,
        NLS::Engine::Scene& scene,
        NLS::Engine::GameObject* parent,
        NLS::Editor::UndoScopeId scope)
    {
        return NLS::Editor::CreatePrimitiveGameObject(
            undoService,
            scene,
            parent,
            primitiveType,
            std::move(scope));
    });
}

void CreateEmptyThroughUndo(const InstanceID parentId)
{
    ExecuteCreationThroughUndo(parentId, [](
        NLS::Editor::EditorUndoService& undoService,
        NLS::Engine::Scene& scene,
        NLS::Engine::GameObject* parent,
        NLS::Editor::UndoScopeId scope)
    {
        return NLS::Editor::CreateEmptyGameObject(
            undoService,
            scene,
            parent,
            std::move(scope));
    });
}
} // namespace

std::function<void()> Combine(std::function<void()> p_a, std::optional<std::function<void()>> p_b)
{
    if (p_b.has_value())
    {
        return [=]()
        {
            p_a();
            p_b.value()();
        };
    }

    return p_a;
}

template<class T>
std::function<void()> GameObjectWithComponentCreationHandler(Engine::GameObject* p_parent, std::optional<std::function<void()>> p_onItemClicked)
{
    const auto parentId = p_parent != nullptr ? p_parent->GetInstanceID() : NLS::InstanceID_None;
    return Combine([parentId] { CreateGameObjectWithComponentThroughUndo<T>(parentId); }, p_onItemClicked);
}

std::function<void()> PrimitiveCreationHandler(Engine::GameObject* p_parent, Engine::PrimitiveType p_type, std::optional<std::function<void()>> p_onItemClicked)
{
    const auto parentId = p_parent != nullptr ? p_parent->GetInstanceID() : NLS::InstanceID_None;
    return Combine([parentId, p_type] { CreatePrimitiveThroughUndo(parentId, p_type); }, p_onItemClicked);
}

std::vector<GameObjectCreationMenu::Entry> GameObjectCreationMenu::Build(Engine::GameObject* parent, std::optional<std::function<void()>> afterCreate)
{
    using namespace NLS::Engine;
    const auto parentId = parent ? parent->GetInstanceID() : NLS::InstanceID_None;
    return {
        {"Create Empty", Combine([parentId] { CreateEmptyThroughUndo(parentId); }, afterCreate)},
        {"Sprite", GameObjectWithComponentCreationHandler<SpriteRendererComponent>(parent, afterCreate)},
        {"Cube", PrimitiveCreationHandler(parent, PrimitiveType::Cube, afterCreate)},
        {"Sphere", PrimitiveCreationHandler(parent, PrimitiveType::Sphere, afterCreate)},
        {"Cone", PrimitiveCreationHandler(parent, PrimitiveType::Cone, afterCreate)},
        {"Cylinder", PrimitiveCreationHandler(parent, PrimitiveType::Cylinder, afterCreate)},
        {"Plane", PrimitiveCreationHandler(parent, PrimitiveType::Plane, afterCreate)},
        {"Gear", PrimitiveCreationHandler(parent, PrimitiveType::Gear, afterCreate)},
        {"Helix", PrimitiveCreationHandler(parent, PrimitiveType::Helix, afterCreate)},
        {"Pipe", PrimitiveCreationHandler(parent, PrimitiveType::Pipe, afterCreate)},
        {"Pyramid", PrimitiveCreationHandler(parent, PrimitiveType::Pyramid, afterCreate)},
        {"Torus", PrimitiveCreationHandler(parent, PrimitiveType::Torus, afterCreate)},
        {"Light", GameObjectWithComponentCreationHandler<LightComponent>(parent, afterCreate)},
        {"Camera", GameObjectWithComponentCreationHandler<CameraComponent>(parent, afterCreate)},
    };
}
