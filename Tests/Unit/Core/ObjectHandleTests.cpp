#include <gtest/gtest.h>

#include "Object/Object.h"
#include "Reflection/TestObject.h"
#include "Serialize/ObjectRef.h"

#include <memory>

namespace
{
// Uses the runtime reflection sample object as a concrete NLS::Object so the
// registry behaviour is exercised through the normal construction path.
using ProbeObject = NLS::meta::TestObject;
} // namespace

TEST(ObjectHandleTests, HandleIsValidOnlyForTheGeneratingObject)
{
    ProbeObject object;
    const auto handle = object.GetHandle();

    ASSERT_TRUE(handle.IsValid());
    EXPECT_EQ(handle.instanceID, object.GetInstanceID());
    EXPECT_EQ(handle.generation, object.GetGeneration());
    EXPECT_TRUE(NLS::Object::IsHandleAlive(handle));
    EXPECT_EQ(NLS::Object::HandleToPointer(handle), &object);
}

TEST(ObjectHandleTests, DestroyedObjectHandleStopsResolving)
{
    NLS::Object::Handle handle;
    {
        ProbeObject object;
        handle = object.GetHandle();
        ASSERT_TRUE(NLS::Object::IsHandleAlive(handle));
    }

    // The slot is free again; the captured handle must not resolve to anything.
    EXPECT_FALSE(NLS::Object::IsHandleAlive(handle));
    EXPECT_EQ(NLS::Object::HandleToPointer(handle), nullptr);
}

// The core guarantee: a recycled InstanceID must not make a stale handle point
// at the new occupant of that slot. This is what the bare InstanceID could not
// guarantee before generations existed.
TEST(ObjectHandleTests, RecycledInstanceIDDoesNotReviveAStaleHandle)
{
    NLS::Object::Handle staleHandle;
    NLS::InstanceID reusedID = NLS::InstanceID_None;
    {
        ProbeObject first;
        staleHandle = first.GetHandle();
        reusedID = first.GetInstanceID();
    }

    EXPECT_FALSE(NLS::Object::IsHandleAlive(staleHandle));

    // Force the next object onto the same InstanceID to prove the generation
    // check rejects the stale handle rather than matching by ID alone.
    auto second = std::make_unique<ProbeObject>();
    NLS::Object::AssignInstanceID(second.get(), reusedID);

    ASSERT_EQ(second->GetInstanceID(), reusedID);
    EXPECT_NE(second->GetGeneration(), staleHandle.generation);

    // An ID-only lookup still finds the new object; that is existing behaviour.
    EXPECT_EQ(NLS::Object::IDToPointer(reusedID), second.get());

    // A generation-aware lookup must refuse the stale handle.
    EXPECT_FALSE(NLS::Object::IsHandleAlive(staleHandle));
    EXPECT_EQ(NLS::Object::HandleToPointer(staleHandle), nullptr);

    // The live object's own handle resolves correctly.
    const auto liveHandle = second->GetHandle();
    EXPECT_TRUE(NLS::Object::IsHandleAlive(liveHandle));
    EXPECT_EQ(NLS::Object::HandleToPointer(liveHandle), second.get());
}

TEST(ObjectHandleTests, TypedHandleLookupRespectsType)
{
    ProbeObject object;
    const auto handle = object.GetHandle();

    EXPECT_EQ(NLS::Object::HandleToPointer<ProbeObject>(handle), &object);
    // A base-typed lookup also succeeds because the handle is generation valid.
    EXPECT_EQ(NLS::Object::HandleToPointer<NLS::Object>(handle), &object);
}

TEST(ObjectHandleTests, EmptyHandleNeverResolves)
{
    const NLS::Object::Handle empty;
    EXPECT_FALSE(empty.IsValid());
    EXPECT_FALSE(NLS::Object::IsHandleAlive(empty));
    EXPECT_EQ(NLS::Object::HandleToPointer(empty), nullptr);
}

TEST(ObjectHandleTests, GenerationIsStableWhileTheObjectLives)
{
    ProbeObject object;
    const auto firstGeneration = object.GetGeneration();
    EXPECT_NE(firstGeneration, 0u);

    for (int attempt = 0; attempt < 4; ++attempt)
        EXPECT_EQ(object.GetGeneration(), firstGeneration);
}

// A reference that only carries a serialized InstanceID has no generation yet,
// so it must still resolve by ID alone. Once it is bound to a live object the
// generation is stamped and the guard applies from then on.
TEST(ObjectHandleTests, ReferenceWithoutGenerationResolvesByIdForLoading)
{
    ProbeObject object;
    NLS::Engine::ObjectRef<ProbeObject> reference(object.GetInstanceID());

    // Constructing from a raw InstanceID leaves the generation unbound.
    EXPECT_EQ(reference.GetGeneration(), 0u);
    EXPECT_EQ(reference.Get(), &object);
    EXPECT_TRUE(reference.IsValid());
}

TEST(ObjectHandleTests, BoundReferenceCarriesTheLiveGeneration)
{
    ProbeObject object;
    NLS::Engine::ObjectRef<ProbeObject> reference;
    reference.AssignObject(&object);

    EXPECT_EQ(reference.GetGeneration(), object.GetGeneration());
    EXPECT_NE(reference.GetGeneration(), 0u);
    EXPECT_EQ(reference.Get(), &object);
}

// After the target is destroyed and its slot is reused, a reference that
// recorded the generation must stop resolving even though the InstanceID now
// belongs to a live object again.
TEST(ObjectHandleTests, GenerationStampedReferenceRejectsRecycledSlot)
{
    NLS::Engine::ObjectRef<ProbeObject> reference;
    NLS::InstanceID reusedID = NLS::InstanceID_None;
    {
        ProbeObject first;
        reference.AssignObject(&first);
        reusedID = first.GetInstanceID();
        EXPECT_EQ(reference.Get(), &first);
    }

    EXPECT_EQ(reference.Get(), nullptr);

    auto second = std::make_unique<ProbeObject>();
    NLS::Object::AssignInstanceID(second.get(), reusedID);
    ASSERT_EQ(second->GetInstanceID(), reusedID);

    // The slot holds a live, same-typed object again, but the reference was
    // issued in an earlier generation and must not silently point at it.
    EXPECT_EQ(reference.Get(), nullptr);
    EXPECT_FALSE(reference.IsValid());

    // Re-binding the reference to the new object makes it valid again.
    reference.AssignObject(second.get());
    EXPECT_EQ(reference.Get(), second.get());
}

TEST(ObjectHandleTests, ReferenceWithUnboundGenerationStillSeesRecycledSlot)
{
    // This documents the deliberate load-time behaviour: when a reference has
    // no generation yet it can only resolve by InstanceID, so it does follow
    // the slot. Callers that need the stronger guarantee must AssignObject.
    NLS::InstanceID reusedID = NLS::InstanceID_None;
    NLS::Engine::ObjectRef<ProbeObject> reference;
    {
        ProbeObject first;
        reusedID = first.GetInstanceID();
        reference.SetInstanceID(reusedID);
    }
    ASSERT_EQ(reference.GetGeneration(), 0u);
    ASSERT_EQ(reference.Get(), nullptr);

    auto second = std::make_unique<ProbeObject>();
    NLS::Object::AssignInstanceID(second.get(), reusedID);
    ASSERT_EQ(second->GetInstanceID(), reusedID);

    // Without a recorded generation the reference can only match by ID, so it
    // now follows the slot. This is why load-time references are weaker.
    EXPECT_EQ(reference.Get(), second.get());
}
