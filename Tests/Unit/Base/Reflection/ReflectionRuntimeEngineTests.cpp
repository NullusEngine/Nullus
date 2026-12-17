#include "Tests/Support/ReflectionRuntimeTestFixture.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "Components/LightComponent.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Components/UICanvasComponent.h"
#include "GameObject.h"
#include "Reflection/Object.h"
#include "Reflection/ReflectionDiagnostics.h"

namespace
{
using NLS::meta::Type;
using NLS::Tests::ExpectEnumKeys;
using NLS::Tests::ExpectFieldTypeName;
using NLS::Tests::ExpectReflectedType;
using NLS::Tests::TypeExpectation;
}

TEST_F(ReflectionRuntimeTestFixture, RegistersEngineReflectionTypes)
{
    const std::vector<TypeExpectation> expectations = {
        {"NLS::Engine::Component", {"CreateBy"}, {}, {}, ""},
        {"NLS::Engine::TransformComponent", {"SetLocalPosition", "GetWorldMatrix"}, {}, {"localPosition", "localRotation", "localScale"}, "NLS::Engine::Component"},
        {"NLS::Engine::CameraComponent", {"SetFov", "GetCamera"}, {}, {"fov", "size", "near", "far", "clearColor", "frustumGeometryCulling", "frustumLightCulling", "projectionMode", "visibleLayers"}, "NLS::Engine::Component"},
        {"NLS::Engine::LightComponent", {"SetIntensity", "GetData"}, {}, {"lightType", "color", "intensity", "cutoff", "outerCutoff", "range", "size"}, "NLS::Engine::Component"},
        {"NLS::Engine::MeshFilter", {}, {}, {"mesh"}, "NLS::Engine::Component"},
        {"NLS::Engine::MeshRenderer", {"FillWithMaterial", "GetUserMatrix"}, {}, {"frustumBehaviour", "customBoundingSphere", "materials", "userMatrixValues"}, "NLS::Engine::Component"},
        {"NLS::Engine::SkyBoxComponent", {"SetCubeMap", "GetMesh"}, {}, {}, "NLS::Engine::Component"},
        {"NLS::Engine::GameObject", {"GetName", "SetTag"}, {}, {"active", "name", "tag"}, "NLS::Object"},
        {"NLS::Engine::Scene", {"Play", "GetGameObjects"}, {}, {}, "NLS::Object"},
    };

    for (const TypeExpectation& expectation : expectations)
        ExpectReflectedType(expectation);
}

TEST_F(ReflectionRuntimeTestFixture, UICanvasReflectionResolvesCompilerUnderlyingUint64Type)
{
    const Type canvasType = Type::GetFromName("NLS::Engine::UICanvasComponent");
    ASSERT_TRUE(canvasType.IsValid());

    ExpectFieldTypeName(canvasType, "cameraId", "uint64_t");

    for (const auto& diagnostic : NLS::meta::ReflectionDiagnostics::Snapshot())
    {
        if (diagnostic.typeName != "NLS::Engine::UICanvasComponent")
            continue;

        EXPECT_NE(diagnostic.subject, "missing referenced type")
            << NLS::meta::ReflectionDiagnostics::Format(diagnostic);
    }
}

TEST_F(ReflectionRuntimeTestFixture, RegistersSpecialCasePropertyBindingsWithExpectedTypes)
{
    const Type cameraType = Type::GetFromName("NLS::Engine::CameraComponent");
    const Type lightType = Type::GetFromName("NLS::Engine::LightComponent");
    const Type meshFilterType = Type::GetFromName("NLS::Engine::MeshFilter");
    const Type meshRendererType = Type::GetFromName("NLS::Engine::MeshRenderer");
    const Type projectionModeType = Type::GetFromName("NLS::Render::EProjectionMode");
    const Type meshFrustumEnumType = Type::GetFromName("NLS::Engine::MeshRenderer::EFrustumBehaviour");

    ASSERT_TRUE(cameraType.IsValid());
    ASSERT_TRUE(lightType.IsValid());
    ASSERT_TRUE(meshFilterType.IsValid());
    ASSERT_TRUE(meshRendererType.IsValid());
    ASSERT_TRUE(projectionModeType.IsValid());
    ASSERT_TRUE(meshFrustumEnumType.IsValid());
    EXPECT_FALSE(Type::GetFromName("NLS::Engine::MaterialRenderer").IsValid());

    ExpectFieldTypeName(cameraType, "projectionMode", "NLS::Render::EProjectionMode");
    ExpectFieldTypeName(cameraType, "visibleLayers", "NLS::Engine::LayerMask");
    ExpectFieldTypeName(cameraType, "frustumGeometryCulling", "bool");
    ExpectFieldTypeName(cameraType, "frustumLightCulling", "bool");
    ExpectFieldTypeName(lightType, "lightType", "NLS::Render::ELightType");
    ExpectFieldTypeName(meshFilterType, "mesh", "NLS::Engine::ObjectRef<NLS::Render::Mesh>");
    EXPECT_FALSE(meshRendererType.GetField("mesh").IsValid());
    ExpectFieldTypeName(meshRendererType, "frustumBehaviour", "NLS::Engine::MeshRenderer::EFrustumBehaviour");
    ExpectFieldTypeName(meshRendererType, "customBoundingSphere", "NLS::Render::BoundingSphere");
    ExpectFieldTypeName(meshRendererType, "materials", "NLS::Array<NLS::Engine::ObjectRef<NLS::Render::Material>>");
    ExpectFieldTypeName(meshRendererType, "userMatrixValues", "NLS::Array<float>");
    ExpectEnumKeys(projectionModeType, {"ORTHOGRAPHIC", "PERSPECTIVE"});
    ExpectEnumKeys(meshFrustumEnumType, {"CULL_CUSTOM"});
}

TEST_F(ReflectionRuntimeTestFixture, PointerTypesDecayToTheirReflectedObjectTypes)
{
    const Type lightPointerType = NLS_TYPEOF(NLS::Engine::LightComponent*);
    const Type constLightPointerType = NLS_TYPEOF(const NLS::Engine::LightComponent*);
    const Type lightType = Type::GetFromName("NLS::Engine::LightComponent");
    const Type componentPointerType = NLS_TYPEOF(NLS::Engine::Component*);
    const Type componentType = Type::GetFromName("NLS::Engine::Component");
    const Type lightTypeOf = NLS_TYPEOF(NLS::Engine::LightComponent);

    ASSERT_TRUE(lightPointerType.IsValid());
    ASSERT_TRUE(constLightPointerType.IsValid());
    ASSERT_TRUE(lightType.IsValid());
    EXPECT_EQ(lightTypeOf.GetName(), lightType.GetName());
    EXPECT_EQ(lightTypeOf.GetID(), lightType.GetID());
    ASSERT_TRUE(componentPointerType.IsValid());
    ASSERT_TRUE(componentType.IsValid());
    EXPECT_TRUE(lightPointerType.IsPointer());
    EXPECT_EQ(lightPointerType.GetDecayedType(), lightType);
    EXPECT_EQ(constLightPointerType.GetDecayedType(), lightType);
    EXPECT_EQ(componentPointerType.GetDecayedType(), componentType);
    EXPECT_EQ(lightType.GetDecayedType(), lightType);
}

TEST_F(ReflectionRuntimeTestFixture, ReflectedEngineObjectInstancesReportGeneratedRuntimeTypeNames)
{
    NLS::Engine::GameObject owner("Owner");
    auto* light = owner.AddComponent<NLS::Engine::LightComponent>();
    ASSERT_NE(light, nullptr);

    EXPECT_STREQ(owner.GetObjectTypeName(), "NLS::Engine::GameObject");
    ASSERT_NE(owner.GetTransform(), nullptr);
    EXPECT_STREQ(owner.GetTransform()->GetObjectTypeName(), "NLS::Engine::TransformComponent");
    EXPECT_STREQ(light->GetObjectTypeName(), "NLS::Engine::LightComponent");
    EXPECT_EQ(light->GetType(), Type::GetFromName("NLS::Engine::LightComponent"));
}

TEST_F(ReflectionRuntimeTestFixture, MeshRendererCopyKeepsSerializableRendererStateWithoutMeshFilterAssetState)
{
    using MeshRenderer = NLS::Engine::MeshRenderer;

    MeshRenderer source;
    NLS::Render::Material resolvedMaterial;
    source.SetMaterialAtIndex(0u, resolvedMaterial);
    source.SetFrustumBehaviour(MeshRenderer::EFrustumBehaviour::CULL_CUSTOM);
    NLS::Render::BoundingSphere customBounds;
    customBounds.position = { 1.0f, 2.0f, 3.0f };
    customBounds.radius = 4.0f;
    source.SetCustomBoundingSphere(customBounds);

    MeshRenderer clone(source);

    EXPECT_EQ(clone.GetFrustumBehaviour(), MeshRenderer::EFrustumBehaviour::CULL_CUSTOM);
    EXPECT_EQ(clone.GetCustomBoundingSphere().position.x, 1.0f);
    EXPECT_EQ(clone.GetCustomBoundingSphere().position.y, 2.0f);
    EXPECT_EQ(clone.GetCustomBoundingSphere().position.z, 3.0f);
    EXPECT_EQ(clone.GetCustomBoundingSphere().radius, 4.0f);
    EXPECT_EQ(clone.GetMaterialAtIndex(0u), nullptr);

    const auto sourcePath =
        std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Components/MeshRenderer.cpp";
    std::ifstream stream(sourcePath, std::ios::binary);
    const std::string sourceText{
        std::istreambuf_iterator<char>(stream),
        std::istreambuf_iterator<char>()};
    ASSERT_FALSE(sourceText.empty());
    const auto copyBegin = sourceText.find("MeshRenderer::MeshRenderer(const MeshRenderer& other)");
    ASSERT_NE(copyBegin, std::string::npos);
    const auto copyEnd = sourceText.find("MeshRenderer& MeshRenderer::operator=", copyBegin);
    ASSERT_NE(copyEnd, std::string::npos);
    const auto copyCode = sourceText.substr(copyBegin, copyEnd - copyBegin);
    EXPECT_EQ(copyCode.find("m_failedModelPath(other.m_failedModelPath)"), std::string::npos);
    EXPECT_EQ(copyCode.find("m_modelPath(other.m_modelPath)"), std::string::npos);
}

TEST_F(ReflectionRuntimeTestFixture, MeshRendererAssignmentPreservesExistingComponentOwnerAndLifecycleState)
{
    using MeshRenderer = NLS::Engine::MeshRenderer;

    NLS::Engine::GameObject owner("Owner");
    auto* destination = owner.AddComponent<MeshRenderer>();
    ASSERT_NE(destination, nullptr);
    ASSERT_EQ(destination->gameobject(), &owner);

    MeshRenderer source;
    NLS::Render::Material resolvedMaterial;
    source.SetMaterialAtIndex(0u, resolvedMaterial);
    source.SetFrustumBehaviour(MeshRenderer::EFrustumBehaviour::CULL_CUSTOM);
    source.DestroyFromOwner();

    *destination = source;

    EXPECT_EQ(destination->gameobject(), &owner);
    EXPECT_EQ(destination->GetFrustumBehaviour(), MeshRenderer::EFrustumBehaviour::CULL_CUSTOM);
    EXPECT_EQ(destination->GetMaterialAtIndex(0u), nullptr);
    destination->DestroyFromOwner();
    EXPECT_EQ(destination->gameobject(), nullptr);
}

TEST_F(ReflectionRuntimeTestFixture, MeshRendererMaterialSlotAccessIgnoresOutOfRangeIndices)
{
    using MeshRenderer = NLS::Engine::MeshRenderer;

    MeshRenderer renderer;
    NLS::Render::Material material;

    EXPECT_NO_THROW(renderer.SetMaterialAtIndex(MeshRenderer::kMaxMaterialCount, material));
    EXPECT_NO_THROW(renderer.RemoveMaterialAtIndex(MeshRenderer::kMaxMaterialCount));
    EXPECT_EQ(renderer.GetMaterialAtIndex(MeshRenderer::kMaxMaterialCount), nullptr);
}

TEST_F(ReflectionRuntimeTestFixture, RemoveComponentNotifiesRemovedComponentBeforeStorageIsReleased)
{
    NLS::Engine::GameObject owner("Owner");
    auto* light = owner.AddComponent<NLS::Engine::LightComponent>();
    ASSERT_NE(light, nullptr);

    NLS::Engine::Component* removedComponent = nullptr;
    bool removedTypeWasReadable = false;
    const auto listener = owner.ComponentRemovedEvent += [&](NLS::Engine::Component* component)
    {
        removedComponent = component;
        removedTypeWasReadable = component && component->GetType().IsValid();
    };

    EXPECT_TRUE(owner.RemoveComponent(light));
    owner.ComponentRemovedEvent -= listener;

    EXPECT_EQ(removedComponent, light);
    EXPECT_TRUE(removedTypeWasReadable);
    EXPECT_EQ(owner.GetComponent<NLS::Engine::LightComponent>(), nullptr);
}

TEST_F(ReflectionRuntimeTestFixture, GameObjectFindsConcreteComponentsByReflectedType)
{
    NLS::Engine::GameObject owner("Owner");
    auto* light = owner.AddComponent<NLS::Engine::LightComponent>();
    ASSERT_NE(light, nullptr);

    const auto lightType = Type::GetFromName("NLS::Engine::LightComponent");
    ASSERT_TRUE(lightType.IsValid());
    EXPECT_EQ(owner.GetComponent(lightType, true), light);
    EXPECT_NE(owner.GetComponent(NLS_TYPEOF(NLS::Engine::Component), true), nullptr);
    EXPECT_EQ(owner.GetComponent(NLS_TYPEOF(NLS::Engine::Component), false), nullptr);
    EXPECT_EQ(owner.GetComponent<NLS::Engine::Component>(false), nullptr);
}
