#pragma once

#include "Inspector/InspectorTypes.h"

#include "Serialize/ObjectRef.h"

#include <cstdint>

namespace NLS::Editor
{
/**
 * The single place that turns an InspectorTargetHandle into a live object.
 *
 * Six call sites had grown their own copy of this logic, and two of them
 * disagreed about priority: most resolved objectIdentifier first and fell back
 * to the draw-frame instanceId, while ObjectUndoTarget deliberately refused the
 * fallback and Hierarchy used instanceId only. The last of those never
 * re-selected anything after an Undo restore, because the rebuilt object gets a
 * fresh InstanceID.
 *
 * ObjectUndoTarget's strictness is real and stays: an Undo command must fail
 * rather than silently target a different object that happens to hold a reused
 * slot. It is expressed as an explicit mode instead of a divergent copy.
 */
enum class ObjectResolutionMode
{
    /**
     * Resolve through objectIdentifier, then fall back to instanceId.
     * Correct for selection and Inspector display, where a transient object
     * has no persistent identifier yet.
     */
    IdentifierThenCache,

    /**
     * Require objectIdentifier and never consult instanceId. Correct for Undo:
     * a stale cache must not redirect the command.
     */
    IdentifierOnly,
};

class EditorObjectResolver
{
public:
    /**
     * Resolves handle to a live object, or nullptr when it cannot.
     * Never reserves an InstanceID: lookups here must not mutate the registry.
     */
    [[nodiscard]] static NLS::Object* Resolve(
        const InspectorTargetHandle& handle,
        ObjectResolutionMode mode = ObjectResolutionMode::IdentifierThenCache);

    /**
     * Typed variant. Returns nullptr when the resolved object is not a T.
     */
    template <typename T>
    [[nodiscard]] static T* ResolveAs(
        const InspectorTargetHandle& handle,
        ObjectResolutionMode mode = ObjectResolutionMode::IdentifierThenCache)
    {
        return dynamic_cast<T*>(Resolve(handle, mode));
    }
};
} // namespace NLS::Editor
