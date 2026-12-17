#include <gtest/gtest.h>

#include "Tests/Support/ReflectionRuntimeTestFixture.h"

#include "Reflection/ReflectionDatabase.h"
#include "Reflection/ReflectionDiagnostics.h"
#include "Reflection/ReflectionModule.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Reflection/TestObject.h"
#include "Reflection/Type.h"
#include "Reflection/Variant.h"
#include "Engine/Components/Component.h"
#include "Engine/Serialize/NativeSerializedStream.h"
#include "Engine/Serialize/SerializedSpecialTypes.h"
#include "Math/Color.h"
#include "Math/Rect.h"
#include "Math/Vector2Int.h"
#include "Math/Vector3.h"
#include "Math/Vector3Int.h"
#include "Math/BoundsInt.h"

#include <string>

TEST_F(ReflectionRuntimeTestFixture, TagIsRegisteredAsAMetaProperty)
{
    const auto type = NLS_TYPEOF(NLS::meta::Tag);
    ASSERT_TRUE(type.IsValid());
    EXPECT_TRUE(type.DerivesFrom(NLS_TYPEOF(NLS::meta::MetaProperty)));
    EXPECT_EQ(type.GetName(), "NLS::meta::Tag");
}

TEST_F(ReflectionRuntimeTestFixture, ValueTypeKindsComeFromOwningModules)
{
    // The base module no longer hardcodes upper-module type names; Maths and
    // Engine declare their own kinds during registration.
    EXPECT_EQ(NLS_TYPEOF(NLS::Maths::Vector3).GetKind(), NLS::meta::TypeKind::Vector3);
    EXPECT_EQ(NLS_TYPEOF(NLS::Maths::Color).GetKind(), NLS::meta::TypeKind::Color);
    EXPECT_EQ(NLS_TYPEOF(NLS::Maths::BoundsInt).GetKind(), NLS::meta::TypeKind::BoundsInt);
    EXPECT_EQ(NLS_TYPEOF(NLS::Engine::AnimationCurve).GetKind(), NLS::meta::TypeKind::AnimationCurve);
    EXPECT_EQ(NLS_TYPEOF(NLS::Engine::ExposedReference).GetKind(), NLS::meta::TypeKind::ExposedReference);
}

TEST_F(ReflectionRuntimeTestFixture, ScalarTextCodecUsesRegisteredWidth)
{
    using NLS::meta::Variant;

    const auto intType = NLS_TYPEOF(int32_t);
    Variant parsed;
    ASSERT_TRUE(intType.TryParseScalar("42", parsed));
    ASSERT_EQ(parsed.GetType(), intType);
    EXPECT_EQ(parsed.GetValue<int32_t>(), 42);
    EXPECT_EQ(intType.FormatScalar(parsed), "42");

    // A value outside the registered width must be rejected, not truncated.
    ASSERT_FALSE(NLS_TYPEOF(int8_t).TryParseScalar("200", parsed));

    const auto boolType = NLS_TYPEOF(bool);
    ASSERT_TRUE(boolType.TryParseScalar("true", parsed));
    EXPECT_TRUE(parsed.GetValue<bool>());
    EXPECT_EQ(boolType.FormatScalar(parsed), "true");

    const auto stringType = NLS_TYPEOF(std::string);
    ASSERT_TRUE(stringType.TryParseScalar("hello", parsed));
    EXPECT_EQ(stringType.FormatScalar(parsed), "hello");
}

TEST_F(ReflectionRuntimeTestFixture, MetaPropertyLookupStaysValidAcrossRepeatedCalls)
{
    // The old implementation cached NLS_TYPEOF in a function-local static. A
    // first call made before the database exists would freeze InvalidTypeID.
    const auto baseType = NLS_TYPEOF(NLS::meta::MetaProperty);
    ASSERT_TRUE(baseType.IsValid());

    for (int attempt = 0; attempt < 3; ++attempt)
    {
        const auto displayName = NLS_TYPEOF(NLS::meta::DisplayName);
        EXPECT_TRUE(displayName.IsValid());
        EXPECT_TRUE(displayName.DerivesFrom(baseType));
    }
}

TEST_F(ReflectionRuntimeTestFixture, GetTypesOnlyReturnsLiveTypes)
{
    using NLS::meta::Type;

    for (const auto& type : Type::GetTypes())
    {
        ASSERT_TRUE(type.IsValid());
        EXPECT_FALSE(type.GetName().empty());
    }
}

TEST_F(ReflectionRuntimeTestFixture, UnloadedModuleLosesIdentityAndReleasesItsSlot)
{
    using namespace NLS::meta;

    constexpr auto moduleKey = HashTypeKey("ReflectionObjectRefAudit.UnloadedModule");
    constexpr auto typeKey = HashTypeKey("NLS::meta::Tests::UnloadedAuditType");

    auto& database = ReflectionDatabase::Instance();
    // The production database freezes itself after RegisterAll, so the unload
    // state machine is only reachable from tests. Re-open it for this fixture.
    database.UnfreezeForTesting();
    struct Refreeze
    {
        ReflectionDatabase& database;
        ~Refreeze() { database.Freeze(); }
    } refreeze{database};

    // Clearing a previous run also mutates the table, so it must happen after
    // re-opening it.
    ReflectionModuleRegistry::Unload(moduleKey);

    const auto allocated = database.AllocateType(
        typeKey, "NLS::meta::Tests::UnloadedAuditType", moduleKey);
    ASSERT_NE(allocated, InvalidTypeID);

    const Type probe(allocated);
    ASSERT_TRUE(probe.IsValid());
    EXPECT_FALSE(probe.GetName().empty());

    ASSERT_TRUE(database.TryUnloadModule(moduleKey));

    // After unload the identity is gone; a fresh Type(id) must not resurrect
    // the slot as "alive" the way it did when the key survived the reset.
    EXPECT_EQ(database.FindType(typeKey), InvalidTypeID);
    EXPECT_FALSE(Type(allocated).IsValid());

    // The slot is reclaimable, so TypeIDs stop growing across reload cycles.
    const auto reallocated = database.AllocateType(
        typeKey, "NLS::meta::Tests::UnloadedAuditType", moduleKey);
    EXPECT_NE(reallocated, InvalidTypeID);
    EXPECT_TRUE(Type(reallocated).IsValid());

    ReflectionModuleRegistry::Unload(moduleKey);
}

TEST_F(ReflectionRuntimeTestFixture, UnknownMethodLookupDoesNotPolluteTheDatabase)
{
    using namespace NLS::meta;

    const auto componentType = NLS_TYPEOF(NLS::Engine::Component);
    ASSERT_TRUE(componentType.IsValid());

    const auto methodCountBefore = componentType.GetMethods().size();

    // A miss must not insert an empty overload map; the old operator[] did,
    // so the method table grew on every typo lookup.
    for (int attempt = 0; attempt < 5; ++attempt)
        EXPECT_FALSE(componentType.GetMethod("ThisMethodDoesNotExist").IsValid());

    EXPECT_EQ(componentType.GetMethods().size(), methodCountBefore);
}

TEST_F(ReflectionRuntimeTestFixture, GlobalFunctionMissDoesNotInsertAnEntry)
{
    using NLS::meta::Type;

    const auto before = Type::GetGlobalFunctions().size();
    for (int attempt = 0; attempt < 5; ++attempt)
        EXPECT_FALSE(Type::GetGlobalFunction("ThisGlobalFunctionDoesNotExist").IsValid());

    EXPECT_EQ(Type::GetGlobalFunctions().size(), before);
}

TEST_F(ReflectionRuntimeTestFixture, VariantSwapCarriesConstnessWithThePayload)
{
    using namespace NLS::meta;

    int mutableValue = 7;
    const int constValue = 9;

    Variant mutableView(mutableValue, variant_policy::NoCopy{});
    Variant constView(constValue, variant_policy::NoCopy{});

    ASSERT_FALSE(mutableView.IsConst());
    ASSERT_TRUE(constView.IsConst());
    ASSERT_EQ(mutableView.ToInt(), 7);
    ASSERT_EQ(constView.ToInt(), 9);

    mutableView.Swap(constView);

    // The flag has to travel with the payload, otherwise IsConst() describes
    // the wrong object and a write can slip through a const view.
    EXPECT_TRUE(mutableView.IsConst());
    EXPECT_FALSE(constView.IsConst());
    EXPECT_EQ(mutableView.ToInt(), 9);
    EXPECT_EQ(constView.ToInt(), 7);
}

TEST_F(ReflectionRuntimeTestFixture, VariantAssignmentTracksSourceConstness)
{
    using namespace NLS::meta;

    Variant target;
    ASSERT_FALSE(target.IsValid());

    int mutableValue = 5;
    target = Variant(mutableValue, variant_policy::NoCopy{});
    EXPECT_FALSE(target.IsConst());
    EXPECT_EQ(target.ToInt(), 5);

    const int constValue = 6;
    target = Variant(constValue, variant_policy::NoCopy{});
    EXPECT_TRUE(target.IsConst());
    EXPECT_EQ(target.ToInt(), 6);
}

TEST_F(ReflectionRuntimeTestFixture, ObjectPointerVariantDoesNotAliasAcrossWrappers)
{
    using namespace NLS::meta;

    // Two independent ObjectWrapper results used to share one thread-local
    // scratch slot, so the second lookup silently overwrote the first.
    NLS::meta::TestObject first;
    NLS::meta::TestObject second;

    Variant firstView(ObjectVariant(&first));
    Variant secondView(ObjectVariant(&second));

    ASSERT_TRUE(firstView.IsValid());
    ASSERT_TRUE(secondView.IsValid());

    auto* firstPointer = firstView.GetValue<NLS::meta::TestObject*>();
    auto* secondPointer = secondView.GetValue<NLS::meta::TestObject*>();

    ASSERT_NE(firstPointer, nullptr);
    ASSERT_NE(secondPointer, nullptr);
    EXPECT_EQ(firstPointer, &first);
    EXPECT_EQ(secondPointer, &second);
    EXPECT_NE(firstPointer, secondPointer);

    // A repeated read of the same wrapper stays stable.
    EXPECT_EQ(firstView.GetValue<NLS::meta::TestObject*>(), &first);
}

TEST_F(ReflectionRuntimeTestFixture, ValidateReflectionDatabaseReportsNoErrors)
{
    using namespace NLS::meta;

    ReflectionDiagnostics::Clear();
    EXPECT_EQ(ReflectionDatabase::Instance().ValidateReflectionDatabase(), 0u);
    EXPECT_FALSE(ReflectionDiagnostics::HasErrors());
}

// NodeKindFor used to classify purely by type-name substring, so any user type
// whose name merely contained "color", "rect" or "bounds" was encoded as that
// builtin node kind. Exact type identity now runs first.
TEST_F(ReflectionRuntimeTestFixture, BuiltinValueTypesKeepTheirNodeKinds)
{
    using namespace NLS::meta;
    using NLS::Engine::NativeSerializedStreamCodec;

    const auto colorSchema = NativeSerializedStreamCodec::BuildTypeTree(
        NLS_TYPEOF(NLS::Maths::Color), {"value", false});
    ASSERT_NE(colorSchema, nullptr);
    const auto* colorNode = colorSchema->FindPath("value");
    ASSERT_NE(colorNode, nullptr);
    EXPECT_EQ(colorNode->kind, NLS::Engine::SerializedNodeKind::Color);

    const auto rectSchema = NativeSerializedStreamCodec::BuildTypeTree(
        NLS_TYPEOF(NLS::Maths::Rect), {"value", false});
    ASSERT_NE(rectSchema, nullptr);
    const auto* rectNode = rectSchema->FindPath("value");
    ASSERT_NE(rectNode, nullptr);
    EXPECT_EQ(rectNode->kind, NLS::Engine::SerializedNodeKind::Rect);

    const auto vectorSchema = NativeSerializedStreamCodec::BuildTypeTree(
        NLS_TYPEOF(NLS::Maths::Vector3), {"value", false});
    ASSERT_NE(vectorSchema, nullptr);
    const auto* vectorNode = vectorSchema->FindPath("value");
    ASSERT_NE(vectorNode, nullptr);
    EXPECT_EQ(vectorNode->kind, NLS::Engine::SerializedNodeKind::Vector3);
}

// The substring pass ran before any identity check, and it tested vector2int
// only because that line happened to precede vector2. Exact identity now
// decides first, so ordering can no longer change the answer.
TEST_F(ReflectionRuntimeTestFixture, IntegerVectorTypesAreNotShadowedByFloatOnes)
{
    using NLS::Engine::NativeSerializedStreamCodec;
    using NLS::Engine::SerializedNodeKind;

    const auto vector2IntSchema = NativeSerializedStreamCodec::BuildTypeTree(
        NLS_TYPEOF(NLS::Maths::Vector2Int), {"value", false});
    ASSERT_NE(vector2IntSchema, nullptr);
    const auto* vector2IntNode = vector2IntSchema->FindPath("value");
    ASSERT_NE(vector2IntNode, nullptr);
    EXPECT_EQ(vector2IntNode->kind, SerializedNodeKind::Vector2Int);

    const auto vector3IntSchema = NativeSerializedStreamCodec::BuildTypeTree(
        NLS_TYPEOF(NLS::Maths::Vector3Int), {"value", false});
    ASSERT_NE(vector3IntSchema, nullptr);
    const auto* vector3IntNode = vector3IntSchema->FindPath("value");
    ASSERT_NE(vector3IntNode, nullptr);
    EXPECT_EQ(vector3IntNode->kind, SerializedNodeKind::Vector3Int);
}

TEST_F(ReflectionRuntimeTestFixture, DatabaseFreezesAfterRegistrationAndStaysReadable)
{
    using namespace NLS::meta;

    auto& database = ReflectionDatabase::Instance();
    EXPECT_TRUE(database.IsFrozen());

    // Reads still work on the frozen table and need no lock.
    const auto objectType = NLS_TYPEOF(NLS::Object);
    ASSERT_TRUE(objectType.IsValid());
    EXPECT_EQ(database.FindType(objectType.GetKey()), objectType.GetID());
    EXPECT_TRUE(database.IsAlive(objectType.GetID(), database.GetGeneration(objectType.GetID())));

    // Lookups keep resolving after the freeze.
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        const auto again = Type::GetFromName("NLS::Object");
        ASSERT_TRUE(again.IsValid());
        EXPECT_EQ(again.GetID(), objectType.GetID());
    }
}
