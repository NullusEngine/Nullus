#include <gtest/gtest.h>

#include "Tests/Support/ReflectionRuntimeTestFixture.h"

#include "Inspector/EditorObjectResolver.h"
#include "Inspector/InspectorTypes.h"
#include "Engine/GameObject.h"
#include "Engine/Serialize/ObjectRef.h"
#include "Object/Object.h"

namespace
{
using NLS::Editor::EditorObjectResolver;
using NLS::Editor::InspectorTargetHandle;
using NLS::Editor::InspectorTargetKind;
using NLS::Editor::ObjectResolutionMode;

// Builds a handle whose persistent identifier points at one object while the
// cached instanceId points at another. This is the exact situation that
// separates the two resolution modes.
InspectorTargetHandle MakeDivergingHandle(NLS::Object& identified, NLS::Object& cached)
{
    InspectorTargetHandle handle = InspectorTargetHandle::FromObject(
        identified, InspectorTargetKind::GameObject);
    handle.instanceId = cached.GetInstanceID();
    return handle;
}
} // namespace

TEST_F(ReflectionRuntimeTestFixture, ResolverPrefersPersistentIdentifierOverCache)
{
    NLS::Engine::GameObject identified("Identified");
    NLS::Engine::GameObject cached("Cached");

    const auto handle = MakeDivergingHandle(identified, cached);
    ASSERT_TRUE(handle.objectIdentifier.IsValid());

    auto* resolved = EditorObjectResolver::Resolve(handle, ObjectResolutionMode::IdentifierThenCache);
    EXPECT_EQ(resolved, &identified);

    // IdentifierOnly agrees while the identifier still resolves.
    auto* strict = EditorObjectResolver::Resolve(handle, ObjectResolutionMode::IdentifierOnly);
    EXPECT_EQ(strict, &identified);
}

TEST_F(ReflectionRuntimeTestFixture, ResolverFallsBackToCacheOnlyInLenientMode)
{
    NLS::Engine::GameObject cached("Cached");

    // A handle with no persistent identity represents a transient selection.
    InspectorTargetHandle transient = InspectorTargetHandle::FromObject(
        cached, InspectorTargetKind::GameObject);
    transient.objectIdentifier = {};
    transient.instanceId = cached.GetInstanceID();

    EXPECT_EQ(EditorObjectResolver::Resolve(transient, ObjectResolutionMode::IdentifierThenCache),
        &cached);

    // Undo must not accept a handle it cannot resolve through identity.
    EXPECT_EQ(EditorObjectResolver::Resolve(transient, ObjectResolutionMode::IdentifierOnly),
        nullptr);
}

TEST_F(ReflectionRuntimeTestFixture, ResolverRejectsStaleIdentifierWithoutTouchingCache)
{
    NLS::Engine::GameObject cached("Cached");

    InspectorTargetHandle handle;
    handle.kind = InspectorTargetKind::GameObject;
    handle.objectIdentifier = NLS::Engine::ObjectIdentifier::LocalObject(9000001);
    handle.instanceId = cached.GetInstanceID();

    // The identifier does not map to any live object. Lenient mode may still
    // fall back; strict mode must refuse rather than target the cache.
    EXPECT_EQ(EditorObjectResolver::Resolve(handle, ObjectResolutionMode::IdentifierOnly),
        nullptr);
    EXPECT_EQ(EditorObjectResolver::Resolve(handle, ObjectResolutionMode::IdentifierThenCache),
        &cached);
}

TEST_F(ReflectionRuntimeTestFixture, ResolverDoesNotReserveInstanceIDs)
{
    NLS::Engine::GameObject cached("Cached");

    InspectorTargetHandle handle;
    handle.kind = InspectorTargetKind::GameObject;
    handle.objectIdentifier = NLS::Engine::ObjectIdentifier::LocalObject(9000002);
    handle.instanceId = cached.GetInstanceID();

    // Sample only around the resolver calls. Building the handle above may
    // legitimately reserve an identity; resolving must not.
    const auto before = NLS::Object::GetLoadedObjectCount();

    for (int attempt = 0; attempt < 5; ++attempt)
        EXPECT_EQ(EditorObjectResolver::Resolve(handle, ObjectResolutionMode::IdentifierOnly), nullptr);

    EXPECT_EQ(NLS::Object::GetLoadedObjectCount(), before);

    // The identifier must still be unresolvable: a failed lookup must not
    // have bound it to the cached object as a side effect.
    NLS::InstanceID mapped = NLS::InstanceID_None;
    EXPECT_FALSE(NLS::Engine::PersistentManager::Instance().TryGetInstanceID(
        handle.objectIdentifier, mapped));
}

TEST_F(ReflectionRuntimeTestFixture, ResolverTypedVariantRejectsMismatchedType)
{
    NLS::Engine::GameObject object("Typed");
    auto handle = InspectorTargetHandle::FromObject(object, InspectorTargetKind::GameObject);

    EXPECT_EQ(EditorObjectResolver::ResolveAs<NLS::Engine::GameObject>(handle), &object);
    // A non-GameObject type must not resolve through the same handle.
    EXPECT_EQ(EditorObjectResolver::ResolveAs<NLS::Engine::Component>(handle), nullptr);
}
