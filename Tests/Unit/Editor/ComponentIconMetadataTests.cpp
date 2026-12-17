#include <gtest/gtest.h>

#include <Components/CameraComponent.h>
#include <Components/Component.h>
#include <Components/RigidbodyComponent.h>
#include <Components/TransformComponent.h>
#include <GameObject.h>
#include <Reflection/MetaManager.h>
#include <Reflection/RuntimeMetaProperties.h>
#include <Scripting/ScriptComponent.h>
#include <SceneSystem/Scene.h>
#include <Serialize/ObjectGraphInstantiator.h>
#include <Serialize/ObjectGraphReader.h>
#include <Serialize/ObjectGraphSerializer.h>
#include <Serialize/ObjectGraphWriter.h>

#include "Icons/ComponentIcons.h"
#include "Icons/Generated/IconIds.generated.h"

// ResolveComponentIcon and the generated icon constants are declared in NLS::Editor.
using namespace NLS::Editor;

namespace NLS::Tests
{
TEST(ComponentIconMetadataTests, GameObjectSkipsTransformAndPicksCamera)
{
    Engine::GameObject object{"Camera"};
    EXPECT_EQ(ResolveGameObjectIcon(object), AssetDefault);
    ASSERT_NE(object.AddComponent<Engine::CameraComponent>(), nullptr);
    EXPECT_EQ(ResolveGameObjectIcon(object), ToolbarCamera);
    const auto revision = GetGameObjectIconRevision();
    SetGameObjectIcon(object, std::string(AssetPrefab.value));
    EXPECT_NE(GetGameObjectIconRevision(), revision);
    EXPECT_EQ(ResolveGameObjectIcon(object), AssetPrefab);
    SetGameObjectIcon(object, {});
    EXPECT_EQ(ResolveGameObjectIcon(object), ToolbarCamera);
}

TEST(ComponentIconMetadataTests, SceneAndPrefabPreserveExplicitIconsAndLoadLegacyObjects)
{
    Engine::Scene source;
    auto& object = source.CreateGameObject("Marker");
    object.SetIconId(std::string(AssetShader.value));
    const auto graph = Engine::ObjectGraphSerializer::SerializeScene(source);
    const auto loaded = Engine::ObjectGraphReader::Read(Engine::ObjectGraphWriter::Write(graph));
    ASSERT_TRUE(loaded.has_value());
    auto scene = Engine::ObjectGraphInstantiator::InstantiateScene(*loaded);
    ASSERT_NE(scene, nullptr);
    auto* marker = scene->FindGameObjectByName("Marker");
    ASSERT_NE(marker, nullptr);
    EXPECT_EQ(marker->GetIconId(), AssetShader.value);

    auto prefab = Engine::ObjectGraphSerializer::SerializePrefab(object);
    Engine::Scene destination;
    const auto instance = Engine::ObjectGraphInstantiator::InstantiatePrefab(prefab, destination);
    ASSERT_NE(instance.root, nullptr);
    EXPECT_EQ(instance.root->GetIconId(), AssetShader.value);

    size_t removed = 0;
    for (auto& record : prefab.graph.objects)
        removed += std::erase_if(record.properties, [](const auto& property)
                                 { return property.name == "iconId"; });
    ASSERT_EQ(removed, 1u);
    const auto legacy = Engine::ObjectGraphInstantiator::InstantiatePrefab(prefab, destination);
    ASSERT_NE(legacy.root, nullptr);
    EXPECT_TRUE(legacy.root->GetIconId().empty());
    EXPECT_EQ(ResolveGameObjectIcon(*legacy.root), AssetDefault);
}

TEST(ComponentIconMetadataTests, NativeDeclarationsReachGeneratedReflection)
{
    const auto camera = NLS_TYPEOF(Engine::CameraComponent);
    const auto* icon = camera.GetMeta().GetProperty<meta::Icon>();
    ASSERT_NE(icon, nullptr);
    EXPECT_EQ(icon->value, ToolbarCamera.value);
    EXPECT_EQ(ResolveComponentIcon(camera), ToolbarCamera);
    EXPECT_EQ(ResolveComponentIcon(NLS_TYPEOF(Engine::TransformComponent)), ToolbarMove);
    EXPECT_EQ(ResolveComponentIcon(meta::Type{}), AssetDefault);
}

TEST(ComponentIconMetadataTests, InheritsBaseMetadataAndKeepsTheConcreteOverride)
{
    auto& metadata = const_cast<meta::MetaManager&>(NLS_TYPEOF(Engine::Component).GetMeta());
    struct RestoreMetadata
    {
        meta::MetaManager& target;
        meta::MetaManager original;
        ~RestoreMetadata() { target = original; }
    } restore {metadata, metadata};
    metadata.SetProperty(NLS_TYPEOF(meta::Icon), new meta::Icon("editor.icon.asset.shader"));
    EXPECT_EQ(ResolveComponentIcon(NLS_TYPEOF(Engine::RigidbodyComponent)), AssetShader);
    EXPECT_EQ(ResolveComponentIcon(NLS_TYPEOF(Engine::CameraComponent)), ToolbarCamera);
}

TEST(ComponentIconMetadataTests, ConcreteScriptMetadataOverridesItsNativeWrapper)
{
    NLS::Scripting::ScriptTypeDescriptor script;
    script.iconId = "editor.icon.asset.prefab";
    const auto wrapper = NLS_TYPEOF(NLS::Scripting::ScriptComponent);
    EXPECT_EQ(ResolveComponentIcon(wrapper, &script), AssetPrefab);
    script.iconId.clear();
    EXPECT_EQ(ResolveComponentIcon(wrapper, &script), AssetScript);
    script.iconId = "not-an-icon-id";
    EXPECT_EQ(ResolveComponentIcon(wrapper, &script), AssetScript);
}
} // namespace NLS::Tests
