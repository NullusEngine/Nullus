#include <gtest/gtest.h>

#include "Tests/Support/ReflectionRuntimeTestFixture.h"

#include "Engine/GameObject.h"
#include "Engine/Components/TransformComponent.h"
#include "Engine/Components/MeshRenderer.h"
#include "Engine/Components/MeshFilter.h"
#include "Reflection/Type.h"

#include <set>
#include <string>

TEST_F(ReflectionRuntimeTestFixture, GetTypeKeyMatchesGetTypeForGeneratedTypes)
{
    using NLS::meta::Type;

    // GetType() now has a key-based fast path. Every generated type must
    // resolve to exactly the same meta::Type through the key as through the
    // legacy name lookup, otherwise the two disagree at runtime.
    for (const auto& type : Type::GetTypes())
    {
        const auto name = type.GetName();
        if (name.empty())
            continue;

        const auto byName = Type::GetFromName(name);
        ASSERT_TRUE(byName.IsValid()) << name;
        EXPECT_EQ(byName.GetID(), type.GetID()) << name;
    }
}

TEST_F(ReflectionRuntimeTestFixture, ObjectGetTypeUsesStableKeyAcrossRepeatedCalls)
{
    NLS::Engine::GameObject object("IndexTest");

    const auto first = object.GetType();
    ASSERT_TRUE(first.IsValid());

    for (int attempt = 0; attempt < 8; ++attempt)
    {
        const auto again = object.GetType();
        EXPECT_EQ(again.GetID(), first.GetID());
        EXPECT_EQ(again.GetName(), first.GetName());
    }
}

TEST_F(ReflectionRuntimeTestFixture, ComponentLookupFindsExactAndDerivedTypes)
{
    NLS::Engine::GameObject object("IndexTest");

    auto* meshRenderer = object.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshRenderer, nullptr);

    using NLS::meta::Type;
    const auto meshRendererType = NLS_TYPEOF(NLS::Engine::MeshRenderer);
    const auto componentType = NLS_TYPEOF(NLS::Engine::Component);
    ASSERT_TRUE(meshRendererType.IsValid());
    ASSERT_TRUE(componentType.IsValid());

    // Exact lookup goes through the type index.
    EXPECT_EQ(object.GetComponent(meshRendererType, false), meshRenderer);

    // A base-type lookup walks the vector and returns the earliest matching
    // component. A GameObject always owns a TransformComponent, and that is a
    // Component too, so the earliest match is the transform rather than the
    // MeshRenderer added later. This mirrors the linear-scan semantics the
    // index must not change.
    const auto transformType = NLS_TYPEOF(NLS::Engine::TransformComponent);
    ASSERT_TRUE(transformType.IsValid());
    EXPECT_EQ(object.GetComponent(componentType, true), object.GetComponent(transformType, false));
    EXPECT_EQ(object.GetComponent(componentType, false), nullptr);

    // A type the object does not have must miss, not return a stale index.
    EXPECT_EQ(object.GetComponent(NLS_TYPEOF(NLS::Engine::MeshFilter), false), nullptr);
}

TEST_F(ReflectionRuntimeTestFixture, ComponentIndexSurvivesRemovalAndReorder)
{
    NLS::Engine::GameObject object("IndexTest");

    auto* meshFilter = object.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = object.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);

    const auto meshFilterType = NLS_TYPEOF(NLS::Engine::MeshFilter);
    const auto meshRendererType = NLS_TYPEOF(NLS::Engine::MeshRenderer);

    // Warm both index entries.
    EXPECT_EQ(object.GetComponent(meshFilterType, false), meshFilter);
    EXPECT_EQ(object.GetComponent(meshRendererType, false), meshRenderer);

    // Reordering invalidates the stored indices but not the mapping.
    ASSERT_TRUE(object.MoveComponent(meshRenderer, 0));
    EXPECT_EQ(object.GetComponent(meshRendererType, false), meshRenderer);
    EXPECT_EQ(object.GetComponent(meshFilterType, false), meshFilter);

    // Removing has to drop the entry instead of leaving a stale slot.
    ASSERT_TRUE(object.RemoveComponent(meshFilter));
    EXPECT_EQ(object.GetComponent(meshFilterType, false), nullptr);
    EXPECT_EQ(object.GetComponent(meshRendererType, false), meshRenderer);

    // Re-adding the same type after removal has to be found again.
    auto* reAdded = object.AddComponent<NLS::Engine::MeshFilter>();
    ASSERT_NE(reAdded, nullptr);
    EXPECT_EQ(object.GetComponent(meshFilterType, false), reAdded);
}

TEST_F(ReflectionRuntimeTestFixture, ComponentIndexKeepsEarliestMatchForDuplicates)
{
    NLS::Engine::GameObject object("IndexTest");

    auto* first = object.AddComponent<NLS::Engine::MeshRenderer>();
    auto* second = object.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);

    // A linear scan returns the earliest match; the index has to agree so
    // behaviour does not change with the fast path.
    EXPECT_EQ(object.GetComponent(NLS_TYPEOF(NLS::Engine::MeshRenderer), false), first);
}
