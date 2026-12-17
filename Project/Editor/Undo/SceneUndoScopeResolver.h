#pragma once

#include "Undo/EditorUndoService.h"
#include <functional>

namespace NLS::Engine { class Scene; }

namespace NLS::Editor
{
    // Editor session policy is supplied by its owner. Serialization can resolve
    // scene/Prefab/Play scopes without including EditorActions or the UI host.
    using SceneUndoScopeResolver = std::function<UndoScopeId(const Engine::Scene&)>;
    void SetSceneUndoScopeResolver(const void* owner, SceneUndoScopeResolver resolver);
    void ClearSceneUndoScopeResolver(const void* owner);
    UndoScopeId ResolveSceneUndoScope(const Engine::Scene& scene);
}
