#include "Tests/Support/ReflectionTestUtils.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace
{
using NLS::Tests::ExpectContains;
using NLS::Tests::ExpectNotContains;
using NLS::Tests::ReadAllText;
}

TEST(MetaParserGenerationEngineTests, GeneratesExpectedEngineReflectionBindings)
{
    const std::filesystem::path componentSource = std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Gen/Components/Component.generated.cpp";
    const std::filesystem::path transformSource = std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Gen/Components/TransformComponent.generated.cpp";
    const std::filesystem::path cameraSource = std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Gen/Components/CameraComponent.generated.cpp";
    const std::filesystem::path lightSource = std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Gen/Components/LightComponent.generated.cpp";
    const std::filesystem::path meshFilterSource = std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Gen/Components/MeshFilter.generated.cpp";
    const std::filesystem::path meshSource = std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Gen/Components/MeshRenderer.generated.cpp";
    const std::filesystem::path uiCanvasSource = std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Gen/Components/UICanvasComponent.generated.cpp";
    const std::filesystem::path gameObjectSource = std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Gen/GameObject.generated.cpp";
    const std::filesystem::path sceneSource = std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Gen/SceneSystem/Scene.generated.cpp";
    const std::filesystem::path engineMetaSource = std::filesystem::path(NLS_ROOT_DIR) / "Runtime/Engine/Gen/MetaGenerated.cpp";
    const std::string componentText = ReadAllText(componentSource);
    const std::string transformText = ReadAllText(transformSource);
    const std::string cameraText = ReadAllText(cameraSource);
    const std::string lightText = ReadAllText(lightSource);
    const std::string meshFilterText = ReadAllText(meshFilterSource);
    const std::string meshText = ReadAllText(meshSource);
    const std::string uiCanvasText = ReadAllText(uiCanvasSource);
    const std::string gameObjectText = ReadAllText(gameObjectSource);
    const std::string sceneText = ReadAllText(sceneSource);
    const std::string metaText = ReadAllText(engineMetaSource);

    ExpectContains(componentText, "AllocateType(typeKey, \"NLS::Engine::Component\", moduleKey)");
    ExpectContains(componentText, "AddMethod(\"CreateBy\", static_cast<void (NLS::Engine::Component::*)(NLS::Engine::GameObject*)>(&NLS::Engine::Component::CreateBy), {})");
    ExpectContains(transformText, "AddField<NLS::Engine::TransformComponent, NLS::Maths::Vector3>(\"localPosition\"");
    ExpectContains(cameraText, "AddField<NLS::Engine::CameraComponent, float>(\"fov\"");
    ExpectContains(cameraText, "AddField<NLS::Engine::CameraComponent, bool>(\"frustumGeometryCulling\", static_cast<bool (NLS::Engine::CameraComponent::*)() const>(&NLS::Engine::CameraComponent::HasFrustumGeometryCulling), static_cast<void (NLS::Engine::CameraComponent::*)(bool)>(&NLS::Engine::CameraComponent::SetFrustumGeometryCulling), { { db.ResolveRegisteredType(moduleKey, \"NLS::meta::DisplayName\", reportMissingType), NLS::meta::MetaPropertyInitializer<NLS::meta::DisplayName>(\"Frustum Geometry Culling\") } })");
    ExpectContains(cameraText, "AddField<NLS::Engine::CameraComponent, NLS::Render::EProjectionMode>(\"projectionMode\"");
    ExpectContains(cameraText, "AddField<NLS::Engine::CameraComponent, NLS::Engine::LayerMask>(\"visibleLayers\"");
    ExpectContains(lightText, "AddField<NLS::Engine::LightComponent, float>(\"intensity\"");
    ExpectContains(lightText, "AddField<NLS::Engine::LightComponent, NLS::Render::ELightType>(\"lightType\"");
    ExpectContains(lightText, "AddField<NLS::Engine::LightComponent, float>(\"range\"");
    ExpectNotContains(lightText, "\"constant\"");
    ExpectNotContains(lightText, "\"linear\"");
    ExpectNotContains(lightText, "\"quadratic\"");
    ExpectNotContains(lightText, "\"radius\"");
    ExpectContains(meshFilterText, "AllocateType(typeKey, \"NLS::Engine::MeshFilter\", moduleKey)");
    ExpectContains(meshFilterText, "AddField<NLS::Engine::MeshFilter, NLS::Engine::ObjectRef<NLS::Render::Mesh>>(\"mesh\", static_cast<NLS::Engine::ObjectRef<NLS::Render::Mesh> (NLS::Engine::MeshFilter::*)() const>(&NLS::Engine::MeshFilter::GetMeshReference), static_cast<void (NLS::Engine::MeshFilter::*)(NLS::Engine::ObjectRef<NLS::Render::Mesh>)>(&NLS::Engine::MeshFilter::SetMeshReference), { { db.ResolveRegisteredType(moduleKey, \"NLS::meta::DisplayName\", reportMissingType), NLS::meta::MetaPropertyInitializer<NLS::meta::DisplayName>(\"Mesh\") } })");
    ExpectNotContains(meshText, "AddField<NLS::Engine::MeshRenderer, NLS::Engine::ObjectRef<NLS::Render::Mesh>>(\"mesh\"");
    ExpectNotContains(meshText, "ObjectReferenceValue");
    ExpectNotContains(meshText, "GetModelReference");
    ExpectNotContains(meshText, "SetModelReference");
    ExpectContains(meshText, "AddField<NLS::Engine::MeshRenderer, NLS::Engine::MeshRenderer::EFrustumBehaviour>(\"frustumBehaviour\"");
    ExpectContains(meshText, "AddField<NLS::Engine::MeshRenderer, NLS::Render::BoundingSphere>(\"customBoundingSphere\"");
    ExpectContains(meshText, "AddField<NLS::Engine::MeshRenderer, NLS::Array<NLS::Engine::ObjectRef<NLS::Render::Material>>>(\"materials\"");
    ExpectContains(meshText, "AddField<NLS::Engine::MeshRenderer, NLS::Array<float>>(\"userMatrixValues\"");
    ExpectContains(uiCanvasText, "AddField<NLS::Engine::UICanvasComponent, uint64_t>(\"cameraId\"");
    ExpectContains(uiCanvasText, "db.ResolveRegisteredType(moduleKey, \"uint64_t\", reportMissingType)");
    ExpectNotContains(uiCanvasText, "unsigned long long");
    ExpectContains(gameObjectText, "AllocateType(typeKey, \"NLS::Engine::GameObject\", moduleKey)");
    ExpectContains(gameObjectText, "type.AddField<NLS::Engine::GameObject, bool>(\"active\"");
    ExpectContains(gameObjectText, "type.AddField<NLS::Engine::GameObject, std::string>(\"name\"");
    ExpectContains(sceneText, "AllocateType(typeKey, \"NLS::Engine::Scene\", moduleKey)");
    ExpectContains(sceneText, "AddMethod(\"Play\", static_cast<void (NLS::Engine::Scene::*)()>(&NLS::Engine::Scene::Play), {})");
    ExpectContains(sceneText, "AddMethod(\"GetGameObjects\", static_cast<const std::vector<NLS::Engine::GameObject*>& (NLS::Engine::Scene::*)() const>(&NLS::Engine::Scene::GetGameObjects), {})");
    ExpectContains(metaText, "LinkReflectionTypes_NLS_Engine");
    ExpectNotContains(metaText, "ExternalReflection.generated.cpp");
    ExpectNotContains(metaText, "MaterialRenderer.generated.cpp");
    ExpectContains(metaText, "#include \"Components/Component.generated.cpp\"");
}
