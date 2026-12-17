#include "Undo/SceneUndoScopeResolver.h"

namespace NLS::Editor
{
    namespace
    {
        const void* scopeOwner = nullptr;
        SceneUndoScopeResolver scopeResolver;
    }

    void SetSceneUndoScopeResolver(const void* owner, SceneUndoScopeResolver resolver)
    {
        scopeOwner = owner;
        scopeResolver = std::move(resolver);
    }

    void ClearSceneUndoScopeResolver(const void* owner)
    {
        if (scopeOwner == owner)
        {
            scopeResolver = {};
            scopeOwner = nullptr;
        }
    }

    UndoScopeId ResolveSceneUndoScope(const Engine::Scene& scene)
    {
        return scopeResolver ? scopeResolver(scene) : UndoScopeId{};
    }
}
