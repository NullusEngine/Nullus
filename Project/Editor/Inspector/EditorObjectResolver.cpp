#include "Inspector/EditorObjectResolver.h"

#include "Object/Object.h"
#include "Serialize/ObjectRef.h"

namespace NLS::Editor
{
NLS::Object* EditorObjectResolver::Resolve(
    const InspectorTargetHandle& handle,
    const ObjectResolutionMode mode)
{
    // Persistent identity first. A handle that carries an ObjectIdentifier is
    // the only one that survives a scene reload or an Undo restore, where the
    // rebuilt object is assigned a different InstanceID.
    if (handle.objectIdentifier.IsValid())
    {
        NLS::InstanceID instanceId = NLS::InstanceID_None;
        if (NLS::Engine::PersistentManager::Instance().TryGetInstanceID(
                handle.objectIdentifier, instanceId))
        {
            if (auto* object = NLS::Object::IDToPointer(instanceId))
                return object;
        }
    }

    // Undo must not fall through: a stale draw-frame cache could point at a
    // reused slot holding an unrelated object.
    if (mode == ObjectResolutionMode::IdentifierOnly)
        return nullptr;

    // Transient selections (newly created objects, or anything that has not
    // been given a persistent identifier yet) only exist in the cache.
    if (handle.instanceId == NLS::InstanceID_None)
        return nullptr;

    return NLS::Object::IDToPointer(handle.instanceId);
}
} // namespace NLS::Editor
