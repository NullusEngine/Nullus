#include "Tests/Support/ReflectionRuntimeTestFixture.h"

#include "Reflection/Object.h"
#include "Reflection/ArrayWrapper.h"
#include "Reflection/ReflectionDiagnostics.h"
#include "Reflection/ReflectionModule.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Reflection/TestObject.h"

#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Resources/Shader.h"
#include "Rendering/Resources/Texture.h"
#include "Rendering/Resources/Texture2D.h"
#include "Rendering/Resources/TextureCube.h"

#include "Math/RectInt.h"
#include "Math/BoundsInt.h"
#include "Math/Rect.h"
#include "Math/Bounds.h"
#include "Math/Vector3.h"
#include "Math/Vector2Int.h"
#include "Math/Vector3Int.h"

#include <array>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
using NLS::Tests::ExpectReflectedType;
using NLS::Tests::TypeExpectation;

class UnreflectedRuntimeObject : public NLS::Object
{
};

struct ReflectedArrayElementFixture
{
    int value = 0;
};

struct NonDefaultArrayElementFixture
{
    explicit NonDefaultArrayElementFixture(int p_value)
        : value(p_value)
    {
    }

    int value = 0;
};
}

TEST_F(ReflectionRuntimeTestFixture, RegistersBaseReflectionTypes)
{
    const std::vector<TypeExpectation> expectations = {
        {"NLS::NamedObject", {}, {}, {}, "NLS::Object"},
        {"NLS::meta::MetaParserFieldMethodSample", {"GetValue", "SetValue"}, {"GetStaticValue"}, {
            "value",
            "inspectorMetadataValue",
            "inspectorNotes",
            "inspectorHiddenValue",
            "inspectorFlagValue",
            "inspectorColorValue",
            "inspectorReferenceValue"}, ""},
        {"NLS::meta::MetaProperty", {}, {}, {}, ""},
        {"NLS::meta::ReflectionObjectSample", {}, {}, {}, "NLS::Object"},
        {"NLS::meta::TestObject", {}, {}, {}, "NLS::Object"},
    };

    for (const TypeExpectation& expectation : expectations)
        ExpectReflectedType(expectation);
}

TEST_F(ReflectionRuntimeTestFixture, GeneratedFunctionMetadataIsAvailableForStaticAndInstanceMethods)
{
    const auto sampleType = NLS::meta::Type::GetFromName("NLS::meta::MetaParserFieldMethodSample");
    ASSERT_TRUE(sampleType.IsValid());

    const auto& staticFunction = sampleType.GetStaticMethod("GetStaticValue");
    ASSERT_TRUE(staticFunction.IsValid());
    EXPECT_EQ(staticFunction.GetReturnType(), NLS_TYPEOF(int));
    const auto* staticTooltip = staticFunction.GetMeta().GetProperty<NLS::meta::Tooltip>();
    ASSERT_NE(staticTooltip, nullptr);
    EXPECT_EQ(staticTooltip->value, "Returns a static reflected value.");
    EXPECT_EQ(staticFunction.Invoke().GetValue<int>(), 42);

    const auto& instanceFunction = sampleType.GetMethod("GetValue");
    ASSERT_TRUE(instanceFunction.IsValid());
    const auto* instanceTooltip = instanceFunction.GetMeta().GetProperty<NLS::meta::Tooltip>();
    ASSERT_NE(instanceTooltip, nullptr);
    EXPECT_EQ(instanceTooltip->value, "Reads the reflected value.");
    EXPECT_TRUE(sampleType.GetMethod("SetValue").GetMeta().GetProperties().empty());
}

TEST_F(ReflectionRuntimeTestFixture, GeneratedNativeInspectorMetadataIsAvailableOnFields)
{
    const auto sampleType = NLS::meta::Type::GetFromName("NLS::meta::MetaParserFieldMethodSample");
    const auto value = sampleType.GetField("inspectorMetadataValue");
    const auto notes = sampleType.GetField("inspectorNotes");
    const auto hidden = sampleType.GetField("inspectorHiddenValue");
    const auto flags = sampleType.GetField("inspectorFlagValue");
    const auto color = sampleType.GetField("inspectorColorValue");
    const auto reference = sampleType.GetField("inspectorReferenceValue");

    ASSERT_TRUE(value.IsValid());
    const auto* displayName = value.GetMeta().GetProperty<NLS::meta::DisplayName>();
    const auto* tooltip = value.GetMeta().GetProperty<NLS::meta::Tooltip>();
    const auto* header = value.GetMeta().GetProperty<NLS::meta::Header>();
    const auto* space = value.GetMeta().GetProperty<NLS::meta::Space>();
    const auto* range = value.GetMeta().GetProperty<NLS::meta::Range>();
    const auto* minimum = value.GetMeta().GetProperty<NLS::meta::Min>();
    const auto* maximum = value.GetMeta().GetProperty<NLS::meta::Max>();
    ASSERT_NE(displayName, nullptr);
    ASSERT_NE(tooltip, nullptr);
    ASSERT_NE(header, nullptr);
    ASSERT_NE(space, nullptr);
    ASSERT_NE(range, nullptr);
    ASSERT_NE(minimum, nullptr);
    ASSERT_NE(maximum, nullptr);
    EXPECT_EQ(displayName->value, "Inspector Value");
    EXPECT_EQ(tooltip->value, "Exercises generated native Inspector metadata.");
    EXPECT_EQ(header->value, "Inspector Metadata");
    EXPECT_FLOAT_EQ(space->value, 4.0f);
    EXPECT_FLOAT_EQ(range->min, -2.5f);
    EXPECT_FLOAT_EQ(range->max, 3.25f);
    EXPECT_FLOAT_EQ(minimum->value, -5.0f);
    EXPECT_FLOAT_EQ(maximum->value, 5.0f);
    EXPECT_TRUE(value.GetMeta().HasTag("ReadOnly"));
    EXPECT_TRUE(value.GetMeta().HasTag("Advanced"));

    ASSERT_TRUE(notes.IsValid());
    EXPECT_TRUE(notes.GetMeta().HasTag("Multiline"));
    ASSERT_TRUE(hidden.IsValid());
    EXPECT_TRUE(hidden.GetMeta().HasTag("HideInInspector"));
    ASSERT_TRUE(flags.IsValid());
    EXPECT_TRUE(flags.GetMeta().HasTag("Flags"));
    ASSERT_TRUE(color.IsValid());
    EXPECT_TRUE(color.GetMeta().HasTag("ColorUsage"));
    ASSERT_TRUE(reference.IsValid());
    const auto* constraint = reference.GetMeta().GetProperty<NLS::meta::ReferenceTypeConstraint>();
    ASSERT_NE(constraint, nullptr);
    EXPECT_EQ(constraint->value, "NLS::Object");
}

TEST_F(ReflectionRuntimeTestFixture, FixedWidthIntegerAliasesResolveToCanonicalReflectionTypes)
{
    const auto int64Type = NLS::meta::Type::GetFromName("int64_t");
    const auto uint64Type = NLS::meta::Type::GetFromName("uint64_t");

    ASSERT_TRUE(int64Type.IsValid());
    ASSERT_TRUE(uint64Type.IsValid());

    EXPECT_EQ(NLS::meta::Type::GetFromName("long long"), int64Type);
    EXPECT_EQ(NLS::meta::Type::GetFromName("signed long long"), int64Type);
    EXPECT_EQ(NLS::meta::Type::GetFromName("__int64"), int64Type);
    EXPECT_EQ(NLS::meta::Type::GetFromName("unsigned long long"), uint64Type);
    EXPECT_EQ(NLS::meta::Type::GetFromName("unsigned __int64"), uint64Type);
}

TEST_F(ReflectionRuntimeTestFixture, ArrayWrapperOwnsWrapperContainerWithMoveOnlySemantics)
{
    static_assert(!std::is_copy_constructible_v<NLS::meta::ArrayWrapper>);
    static_assert(!std::is_copy_assignable_v<NLS::meta::ArrayWrapper>);
    static_assert(std::is_move_constructible_v<NLS::meta::ArrayWrapper>);
    static_assert(std::is_move_assignable_v<NLS::meta::ArrayWrapper>);

    NLS::Array<int> values = {1, 2};
    auto source = NLS::meta::ArrayWrapper(values);
    auto moved = std::move(source);

    ASSERT_FALSE(source.IsValid());
    ASSERT_TRUE(moved.IsValid());
    EXPECT_EQ(moved.Size(), 2u);
    moved.SetValue(1, 7);
    EXPECT_EQ(values[1], 7);
}

TEST_F(ReflectionRuntimeTestFixture, VectorTypesExposeSequentialArrayTraitsAndWrapperMutation)
{
    static_assert(NLS::meta_traits::IsArray<std::vector<int>>::value);
    static_assert(std::is_same_v<NLS::meta_traits::RemoveArray<std::vector<int>>::type, int>);

    std::vector<ReflectedArrayElementFixture> values {{1}, {2}};
    auto wrapper = NLS::meta::ArrayWrapper(values);

    ASSERT_TRUE(wrapper.IsValid());
    EXPECT_FALSE(wrapper.IsConst());
    EXPECT_TRUE(wrapper.CanSetValue());
    EXPECT_TRUE(wrapper.CanInsert());
    EXPECT_TRUE(wrapper.CanInsertDefault());
    EXPECT_TRUE(wrapper.CanRemove());
    EXPECT_TRUE(wrapper.CanResize());
    EXPECT_EQ(wrapper.Size(), 2u);

    EXPECT_EQ(wrapper.GetValue(0).GetValue<ReflectedArrayElementFixture>().value, 1);

    wrapper.SetValue(1, ReflectedArrayElementFixture {7});
    ASSERT_EQ(values.size(), 2u);
    EXPECT_EQ(values[1].value, 7);

    wrapper.InsertDefault(1);
    ASSERT_EQ(values.size(), 3u);
    EXPECT_EQ(values[1].value, 0);

    wrapper.Insert(2, ReflectedArrayElementFixture {9});
    ASSERT_EQ(values.size(), 4u);
    EXPECT_EQ(values[2].value, 9);

    wrapper.Remove(0);
    ASSERT_EQ(values.size(), 3u);
    EXPECT_EQ(values[0].value, 0);

    wrapper.Resize(5);
    ASSERT_EQ(values.size(), 5u);
    EXPECT_EQ(values[4].value, 0);
}

TEST_F(ReflectionRuntimeTestFixture, VectorVariantNoCopyPreservesArrayViewAndOriginalContainer)
{
    std::vector<int> values {1, 2};
    NLS::meta::Variant variant(values, NLS::meta::variant_policy::NoCopy {});

    ASSERT_TRUE(variant.IsArray());
    EXPECT_TRUE(variant.GetType().IsArray());
    EXPECT_EQ(variant.GetType().GetArrayType(), NLS_TYPEOF(int));

    auto wrapper = variant.GetArray();
    ASSERT_TRUE(wrapper.IsValid());
    ASSERT_EQ(wrapper.Size(), 2u);
    wrapper.SetValue(0, 42);

    EXPECT_EQ(values[0], 42);
}

TEST_F(ReflectionRuntimeTestFixture, ConstVectorVariantExposesReadOnlyArrayWrapper)
{
    const std::vector<int> values {1, 2};
    NLS::meta::Variant variant(values);

    ASSERT_TRUE(variant.IsArray());
    auto wrapper = variant.GetArray();

    ASSERT_TRUE(wrapper.IsValid());
    EXPECT_TRUE(wrapper.IsConst());
    EXPECT_FALSE(wrapper.CanSetValue());
    EXPECT_FALSE(wrapper.CanInsert());
    EXPECT_FALSE(wrapper.CanInsertDefault());
    EXPECT_FALSE(wrapper.CanRemove());
    EXPECT_FALSE(wrapper.CanResize());
    EXPECT_EQ(wrapper.Size(), 2u);
    EXPECT_EQ(wrapper.GetValue(0).GetValue<int>(), 1);
}

TEST_F(ReflectionRuntimeTestFixture, ConstNlsArrayVariantExposesReadOnlyArrayWrapper)
{
    const NLS::Array<int> values {1, 2};
    NLS::meta::Variant variant(values);

    ASSERT_TRUE(variant.IsArray());
    auto wrapper = variant.GetArray();

    ASSERT_TRUE(wrapper.IsValid());
    EXPECT_TRUE(wrapper.IsConst());
    EXPECT_FALSE(wrapper.CanSetValue());
    EXPECT_FALSE(wrapper.CanInsert());
    EXPECT_FALSE(wrapper.CanInsertDefault());
    EXPECT_FALSE(wrapper.CanRemove());
    EXPECT_FALSE(wrapper.CanResize());
    EXPECT_EQ(wrapper.Size(), 2u);
    EXPECT_EQ(wrapper.GetValue(0).GetValue<int>(), 1);
}

TEST_F(ReflectionRuntimeTestFixture, ArrayWrapperReportsUnsupportedDefaultConstructionWithoutInstantiatingInvalidOperations)
{
    std::vector<NonDefaultArrayElementFixture> values;
    values.emplace_back(3);

    auto wrapper = NLS::meta::ArrayWrapper(values);

    ASSERT_TRUE(wrapper.IsValid());
    EXPECT_TRUE(wrapper.CanSetValue());
    EXPECT_TRUE(wrapper.CanInsert());
    EXPECT_FALSE(wrapper.CanInsertDefault());
    EXPECT_TRUE(wrapper.CanRemove());
    EXPECT_FALSE(wrapper.CanResize());

    wrapper.InsertDefault(1);
    wrapper.Resize(3);

    ASSERT_EQ(values.size(), 1u);
    EXPECT_EQ(values[0].value, 3);
}

TEST_F(ReflectionRuntimeTestFixture, ObjectGetTypeResolvesReflectedRuntimeType)
{
    NLS::meta::TestObject object;

    const auto type = object.GetType();

    ASSERT_TRUE(type.IsValid());
    EXPECT_EQ(type.GetName(), "NLS::meta::TestObject");
}

TEST_F(ReflectionRuntimeTestFixture, ObjectVariantUsesRuntimeObjectType)
{
    NLS::meta::TestObject object;
    NLS::Object* basePointer = &object;

    const auto variant = ObjectVariant(basePointer);
    const auto type = variant.GetType();

    ASSERT_TRUE(type.IsValid());
    EXPECT_EQ(type.GetName(), "NLS::meta::TestObject");
}

TEST_F(ReflectionRuntimeTestFixture, ObjectVariantRejectsWrongDerivedPointerRequest)
{
    NLS::meta::TestObject object;
    const auto variant = ObjectVariant(&object);

    auto* wrongType = variant.GetValue<UnreflectedRuntimeObject*>();
    auto* baseType = variant.GetValue<NLS::Object*>();
    const auto* constType = variant.GetValue<const NLS::meta::TestObject*>();

    EXPECT_EQ(wrongType, nullptr);
    EXPECT_EQ(baseType, &object);
    EXPECT_EQ(constType, &object);
}

TEST_F(ReflectionRuntimeTestFixture, ObjectPointerVariantCastsDerivedPointerToBasePointer)
{
    NLS::meta::TestObject object;
    NLS::meta::TestObject* typedPointer = &object;
    const auto variant = NLS::meta::Variant(typedPointer, NLS::meta::variant_policy::NoCopy {});

    auto* baseType = variant.GetValue<NLS::Object*>();
    const auto* constBaseType = variant.GetValue<const NLS::Object*>();

    EXPECT_EQ(baseType, &object);
    EXPECT_EQ(constBaseType, &object);
}

TEST_F(ReflectionRuntimeTestFixture, ObjectVariantKeepsNullObjectPointersNull)
{
    NLS::meta::TestObject* object = nullptr;

    const auto variant = ObjectVariant(object);

    ASSERT_TRUE(variant.GetType().IsValid());
    EXPECT_EQ(variant.GetType().GetName(), "NLS::meta::TestObject");
    EXPECT_EQ(variant.GetValue<NLS::meta::TestObject*>(), nullptr);
}

TEST_F(ReflectionRuntimeTestFixture, ObjectVariantClonePreservesRuntimeType)
{
    NLS::meta::TestObject object;
    NLS::Object* basePointer = &object;

    const auto variant = ObjectVariant(basePointer);
    const NLS::meta::Variant clone = variant;

    ASSERT_TRUE(clone.GetType().IsValid());
    EXPECT_EQ(clone.GetType().GetName(), "NLS::meta::TestObject");
    EXPECT_EQ(clone.GetValue<NLS::Object*>(), &object);
}

TEST_F(ReflectionRuntimeTestFixture, ObjectGetTypeFallsBackToObjectForUnreflectedDerivedTypes)
{
    UnreflectedRuntimeObject object;

    const auto type = object.GetType();

    ASSERT_TRUE(type.IsValid());
    EXPECT_EQ(type.GetName(), "NLS::Object");
}

TEST_F(ReflectionRuntimeTestFixture, MetaManagerAssignmentReplacesExistingProperties)
{
    NLS::meta::MetaManager manager({
        {NLS_TYPEOF(NLS::meta::Range), NLS::meta::MetaPropertyInitializer<NLS::meta::Range>(0.0f, 1.0f)}
    });

    ASSERT_NE(manager.GetProperty<NLS::meta::Range>(), nullptr);

    const NLS::meta::MetaManager empty;
    manager = empty;

    EXPECT_EQ(manager.GetProperty<NLS::meta::Range>(), nullptr);
    EXPECT_TRUE(manager.GetProperties().empty());

    const NLS::meta::MetaManager menu({
        {NLS_TYPEOF(NLS::meta::ComponentMenu), NLS::meta::MetaPropertyInitializer<NLS::meta::ComponentMenu>("Rendering/Test")}
    });
    manager = menu;

    EXPECT_EQ(manager.GetProperty<NLS::meta::Range>(), nullptr);
    const auto* componentMenu = manager.GetProperty<NLS::meta::ComponentMenu>();
    ASSERT_NE(componentMenu, nullptr);
    EXPECT_EQ(componentMenu->path, "Rendering/Test");
    EXPECT_EQ(manager.GetProperties().size(), 1u);
}

TEST_F(ReflectionRuntimeTestFixture, RegistersExternalReflectionAndSerializationTypes)
{
    const std::vector<TypeExpectation> expectations = {
        {"NLS::Guid", {}, {}, {}, ""},
        {"NLS::Maths::Vector3", {"Length", "Normalised"}, {"Dot", "Cross"}, {"x", "y", "z"}, ""},
        {"NLS::Maths::Quaternion", {}, {}, {"x", "y", "z", "w"}, ""},
        {"NLS::Render::Bounds", {}, {}, {"center", "size"}, ""},
        {"NLS::Engine::FileType", {}, {}, {}, ""},
        {"NLS::Engine::ObjectIdentifier", {}, {}, {"guid", "localIdentifierInFile", "fileType", "filePath"}, ""},
        {"NLS::meta::PrivateReflectionExternalSample", {"GetHiddenValue"}, {}, {"m_hiddenValue"}, ""},
    };

    for (const TypeExpectation& expectation : expectations)
        ExpectReflectedType(expectation);
}

TEST_F(ReflectionRuntimeTestFixture, RegistersRenderingResourceTypesThroughGeneratedReflection)
{
    struct ResourceTypeExpectation
    {
        const char* typeName;
        const char* directBaseTypeName;
    };

    const std::array<ResourceTypeExpectation, 6> resourceTypeNames = {
        ResourceTypeExpectation{"NLS::Render::Mesh", "NLS::NamedObject"},
        ResourceTypeExpectation{"NLS::Render::Material", "NLS::NamedObject"},
        ResourceTypeExpectation{"NLS::Render::Shader", "NLS::NamedObject"},
        ResourceTypeExpectation{"NLS::Render::Texture", "NLS::NamedObject"},
        ResourceTypeExpectation{"NLS::Render::Texture2D", "NLS::Render::Texture"},
        ResourceTypeExpectation{"NLS::Render::TextureCube", "NLS::Render::Texture"},
    };

    for (const ResourceTypeExpectation& expectation : resourceTypeNames)
    {
        const char* resourceTypeName = expectation.typeName;
        const auto resourceType = NLS::meta::Type::GetFromName(resourceTypeName);
        ASSERT_TRUE(resourceType.IsValid()) << resourceTypeName;
        EXPECT_TRUE(resourceType.IsClass()) << resourceTypeName;
        EXPECT_EQ(resourceType.GetName(), resourceTypeName);

        const auto directBaseType = NLS::meta::Type::GetFromName(expectation.directBaseTypeName);
        ASSERT_TRUE(directBaseType.IsValid()) << expectation.directBaseTypeName;
        const auto& directBaseTypes = resourceType.GetBaseClasses();
        EXPECT_EQ(directBaseTypes.size(), 1u) << resourceTypeName;
        EXPECT_NE(directBaseTypes.find(directBaseType), directBaseTypes.end()) << resourceTypeName;

        const auto pointerType = NLS::meta::Type::GetFromName(std::string(resourceTypeName) + "*");
        ASSERT_TRUE(pointerType.IsValid()) << resourceTypeName;
        EXPECT_TRUE(pointerType.IsPointer()) << resourceTypeName;
        EXPECT_EQ(pointerType.GetDecayedType(), resourceType) << resourceTypeName;

        const auto constPointerType = NLS::meta::Type::GetFromName(std::string("const ") + resourceTypeName + "*");
        ASSERT_TRUE(constPointerType.IsValid()) << resourceTypeName;
        EXPECT_TRUE(constPointerType.IsPointer()) << resourceTypeName;
        EXPECT_EQ(constPointerType.GetDecayedType(), resourceType) << resourceTypeName;
    }

    EXPECT_STREQ(NLS::Render::Mesh::StaticMetaTypeName(), "NLS::Render::Mesh");
    EXPECT_STREQ(NLS::Render::Material::StaticMetaTypeName(), "NLS::Render::Material");
    EXPECT_STREQ(NLS::Render::Shader::StaticMetaTypeName(), "NLS::Render::Shader");
    EXPECT_STREQ(NLS::Render::Texture::StaticMetaTypeName(), "NLS::Render::Texture");
    EXPECT_STREQ(NLS::Render::Texture2D::StaticMetaTypeName(), "NLS::Render::Texture2D");
    EXPECT_STREQ(NLS::Render::TextureCube::StaticMetaTypeName(), "NLS::Render::TextureCube");
}

TEST_F(ReflectionRuntimeTestFixture, RenderingResourceReflectionDoesNotReportMissingBaseTypes)
{
    for (const auto& diagnostic : NLS::meta::ReflectionDiagnostics::Snapshot())
    {
        if (diagnostic.typeName.rfind("NLS::Render::", 0) != 0)
            continue;

        EXPECT_NE(diagnostic.subject, "missing referenced type")
            << NLS::meta::ReflectionDiagnostics::Format(diagnostic);
    }
}

TEST_F(ReflectionRuntimeTestFixture, RegistersComponentMenuMetadataOnEngineComponents)
{
    const auto meshRendererType = NLS::meta::Type::GetFromName("NLS::Engine::MeshRenderer");
    const auto meshRendererMenu = meshRendererType.GetMeta().GetProperty<NLS::meta::ComponentMenu>();

    ASSERT_NE(meshRendererMenu, nullptr);
    EXPECT_EQ(meshRendererMenu->path, "Rendering/Mesh Renderer");

    const auto cameraType = NLS::meta::Type::GetFromName("NLS::Engine::CameraComponent");
    const auto cameraMenu = cameraType.GetMeta().GetProperty<NLS::meta::ComponentMenu>();

    ASSERT_NE(cameraMenu, nullptr);
    EXPECT_EQ(cameraMenu->path, "Rendering/Camera");
}

TEST_F(ReflectionRuntimeTestFixture, RegistersRenderEnumAndStructReflectionTypes)
{
    const std::vector<TypeExpectation> expectations = {
        {"NLS::Render::EProjectionMode", {}, {}, {}, ""},
        {"NLS::Render::ELightType", {}, {}, {}, ""},
        {"NLS::Render::BoundingSphere", {}, {}, {"position", "radius"}, ""},
        {"NLS::Engine::MeshRenderer::EFrustumBehaviour", {}, {}, {}, ""}
    };

    for (const TypeExpectation& expectation : expectations)
        ExpectReflectedType(expectation);
}

namespace
{
std::array<int, 2> firstModuleRegistration {};
std::array<int, 2> duplicateModuleRegistration {};
std::array<int, 2> otherModuleRegistration {};
}

TEST_F(ReflectionRuntimeTestFixture, MathVectorFieldsHaveOneDeclarationPerCoordinate)
{
    const auto verify = [](const char* name, const std::string& coordinates)
    {
        const auto type = NLS::meta::Type::GetFromName(name);
        ASSERT_TRUE(type.IsValid()) << name;
        const auto& fields = type.GetFields();
        ASSERT_EQ(fields.size(), coordinates.size()) << name;
        for (size_t i = 0; i < coordinates.size(); ++i)
            EXPECT_EQ(fields[i].GetName(), std::string(1, coordinates[i])) << name;
    };
    verify("NLS::Maths::Vector2", "xy");
    verify("NLS::Maths::Vector3", "xyz");
    verify("NLS::Maths::Vector4", "xyzw");
}

TEST_F(ReflectionRuntimeTestFixture, ExternalModuleRegistrationUsesStableCallbackIdentity)
{
    using namespace NLS::meta;
    constexpr auto moduleKey = HashTypeKey("ReflectionRuntimeCoreTests.ModuleIdentity");
    constexpr auto firstKey = HashTypeKey("FirstCallback");
    constexpr auto otherKey = HashTypeKey("OtherCallback");

    // Registering and unloading mutate the type table, which the production
    // database freezes after RegisterAll. Re-open it for this fixture and
    // restore the freeze on scope exit.
    auto& database = ReflectionDatabase::Instance();
    database.UnfreezeForTesting();
    struct Refreeze
    {
        ReflectionDatabase& database;
        ~Refreeze() { database.Freeze(); }
    } refreeze{database};

    ReflectionModuleRegistry::Unload(moduleKey);
    firstModuleRegistration = {};
    duplicateModuleRegistration = {};
    otherModuleRegistration = {};

    ReflectionModuleRegistry::Add(moduleKey, "ModuleIdentity",
        [](ReflectionDatabase&, ReflectionRegistrationPhase phase)
        { ++firstModuleRegistration[phase == ReflectionRegistrationPhase::Declare ? 0u : 1u]; }, firstKey);
    ReflectionModuleRegistry::Add(moduleKey, "ModuleIdentity",
        [](ReflectionDatabase&, ReflectionRegistrationPhase phase)
        { ++duplicateModuleRegistration[phase == ReflectionRegistrationPhase::Declare ? 0u : 1u]; }, firstKey);
    ReflectionModuleRegistry::Add(moduleKey, "ModuleIdentity",
        [](ReflectionDatabase&, ReflectionRegistrationPhase phase)
        { ++otherModuleRegistration[phase == ReflectionRegistrationPhase::Declare ? 0u : 1u]; }, otherKey);

    EXPECT_EQ(firstModuleRegistration, (std::array<int, 2> {1, 1}));
    EXPECT_EQ(duplicateModuleRegistration, (std::array<int, 2> {0, 0}));
    EXPECT_EQ(otherModuleRegistration, (std::array<int, 2> {1, 1}));
    ReflectionModuleRegistry::Unload(moduleKey);
}

// The Inspector derives a row's "Restore default" value by constructing an
// instance of the declaring type and reading the field off it. That requires
// two things to hold: the type has a usable constructor, and the field is
// readable on a fresh instance. Both are asserted here because the Inspector
// silently hides the menu entry when either fails.
TEST_F(ReflectionRuntimeTestFixture, DefaultConstructedInstanceYieldsFieldDefaults)
{
    const auto cameraType = NLS::meta::Type::GetFromName("NLS::Engine::CameraComponent");
    ASSERT_TRUE(cameraType.IsValid());
    ASSERT_FALSE(cameraType.GetDynamicConstructors().empty());

    const auto instance = cameraType.GetDynamicConstructors().front().Invoke();
    ASSERT_TRUE(instance.IsValid());

    // fov is declared as 45.0f in the component header, so a default value read
    // back from a fresh instance is distinguishable from a zero-initialised one.
    const NLS::meta::Field* fovField = nullptr;
    for (const auto& field : cameraType.GetFields())
        if (field.GetName() == "fov")
            fovField = &field;
    ASSERT_NE(fovField, nullptr);
    ASSERT_TRUE(fovField->GetType() == NLS_TYPEOF(float));

    const auto value = fovField->GetValue(instance);
    ASSERT_TRUE(value.IsValid());
    ASSERT_TRUE(value.GetType() == NLS_TYPEOF(float));
    EXPECT_FLOAT_EQ(value.GetValue<float>(), 45.0f);
}

// GetFields() only reports what a type declares itself, which is why walking a
// reflected class to build a schema used to lose inherited members. GetAllFields
// walks the base chain as well, base classes first, and never lists the same
// field twice even if the base graph holds a cycle.
TEST_F(ReflectionRuntimeTestFixture, GetAllFieldsAggregatesBaseClassesWithoutDuplicates)
{
    const auto sampleType = NLS::meta::Type::GetFromName("NLS::meta::MetaParserFieldMethodSample");
    ASSERT_TRUE(sampleType.IsValid());

    const auto own = sampleType.GetFields();
    ASSERT_FALSE(own.empty());

    const auto all = sampleType.GetAllFields();
    EXPECT_EQ(all.size(), own.size())
        << "the base class declares no fields, so the union must equal the type's own";

    // The base class is visited first, so any inherited fields would lead. With
    // none declared on Object the order has to match declaration order exactly.
    for (size_t index = 0u; index < own.size(); ++index)
        EXPECT_EQ(all[index].GetName(), own[index].GetName());

    // An invalid type yields no fields rather than reaching into the table.
    EXPECT_TRUE(NLS::meta::Type().GetAllFields().empty());
}

// The serializer and the Inspector used to classify a type independently, from
// different inputs, and could disagree about the same type. Both now project a
// single TypeKind that is filled once when registration completes. This pins
// the answers they have to agree on, plus the two places the classifier could
// plausibly go wrong: the longest-match ordering of value types, and a class
// with no fields being Opaque rather than a Struct to walk.
TEST_F(ReflectionRuntimeTestFixture, TypeKindIsSharedAcrossConsumers)
{
    using NLS::meta::Type;
    using NLS::meta::TypeKind;

    EXPECT_EQ(Type(NLS_TYPEOF(bool)).GetKind(), TypeKind::Bool);
    EXPECT_EQ(Type(NLS_TYPEOF(float)).GetKind(), TypeKind::Float);
    EXPECT_EQ(Type(NLS_TYPEOF(int32_t)).GetKind(), TypeKind::SignedInteger);
    EXPECT_EQ(Type(NLS_TYPEOF(uint16_t)).GetKind(), TypeKind::UnsignedInteger);
    EXPECT_EQ(Type(NLS_TYPEOF(std::string)).GetKind(), TypeKind::String);

    // RectInt and BoundsInt must not be claimed by the shorter Rect and Bounds.
    EXPECT_EQ(Type(NLS_TYPEOF(NLS::Maths::RectInt)).GetKind(), TypeKind::RectInt);
    EXPECT_EQ(Type(NLS_TYPEOF(NLS::Maths::BoundsInt)).GetKind(), TypeKind::BoundsInt);
    EXPECT_EQ(Type(NLS_TYPEOF(NLS::Maths::Rect)).GetKind(), TypeKind::Rect);
    EXPECT_EQ(Type(NLS_TYPEOF(NLS::Maths::Bounds)).GetKind(), TypeKind::Bounds);
    EXPECT_EQ(Type(NLS_TYPEOF(NLS::Maths::Vector3)).GetKind(), TypeKind::Vector3);
    // Integer vectors are their own kinds, not collapsed onto the float ones.
    EXPECT_EQ(Type(NLS_TYPEOF(NLS::Maths::Vector2Int)).GetKind(), TypeKind::Vector2Int);
    EXPECT_EQ(Type(NLS_TYPEOF(NLS::Maths::Vector3Int)).GetKind(), TypeKind::Vector3Int);

    // A reflected class with fields nests, so consumers may walk it.
    const auto sampleType = Type::GetFromName("NLS::meta::MetaParserFieldMethodSample");
    ASSERT_TRUE(sampleType.IsValid());
    EXPECT_EQ(sampleType.GetKind(), TypeKind::Struct);

    // GameObject declares active/name/tag/layer, so it is a Struct and the
    // stream is expected to walk it. Component declares none, so it is an
    // opaque handle that consumers must not try to expand.
    const auto gameObjectType = Type::GetFromName("NLS::Engine::GameObject");
    ASSERT_TRUE(gameObjectType.IsValid());
    EXPECT_EQ(gameObjectType.GetKind(), TypeKind::Struct);

    const auto componentType = Type::GetFromName("NLS::Engine::Component");
    ASSERT_TRUE(componentType.IsValid());
    EXPECT_EQ(componentType.GetKind(), TypeKind::Opaque);

    // Unknown for anything the table cannot classify.
    EXPECT_EQ(Type().GetKind(), TypeKind::Unknown);
}
