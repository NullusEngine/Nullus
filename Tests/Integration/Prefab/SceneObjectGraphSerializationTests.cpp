#include <gtest/gtest.h>

#include <any>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <type_traits>
#include <utility>

#include "GameObject.h"
#include "Components/LightComponent.h"
#include "Components/CameraComponent.h"
#include "Components/MeshRenderer.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Components/TransformComponent.h"
#include "Debug/Logger.h"
#include "Components/UICanvasComponent.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Core/Assets/ArtifactManifest.h"
#include "Core/ServiceLocator.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/MeshManager.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Assets/PrefabEditorWorkflow.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/Settings/EGraphicsBackend.h"
#include "Profiling/PerformanceStageStats.h"
#include "Serialize/ObjectGraphDocument.h"
#include "Reflection/Field.h"
#include "Reflection/MetaParserFieldMethodSample.h"
#include "Reflection/Method.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Reflection/Type.h"
#include "SceneSystem/Scene.h"
#include "SceneSystem/SceneManager.h"
#include "Serialize/ObjectGraphInstantiator.h"
#include "Serialize/ObjectGraphDocument.h"
#include "Serialize/ObjectGraphReader.h"
#include "Serialize/ObjectGraphSerializer.h"
#include "Serialize/ObjectGraphWriter.h"

namespace
{
std::string ReadTextFile(const std::filesystem::path& path)
{
    std::ifstream file(path);
    std::ostringstream stream;
    stream << file.rdbuf();
    auto text = stream.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

NLS::Engine::ObjectGraphDocument MakeSimpleSceneDocument()
{
    using namespace NLS::Engine;

    const auto sceneId = ObjectId(NLS::Guid::Parse("bbbbbbbb-bbbb-4bbb-bbbb-bbbbbbbbbbbb"));
    const auto playerId = ObjectId(NLS::Guid::Parse("cccccccc-cccc-4ccc-cccc-cccccccccccc"));
    const auto transformId = ObjectId(NLS::Guid::Parse("dddddddd-dddd-4ddd-9ddd-dddddddddddd"));

    ObjectGraphDocument document;
    document.documentId = NLS::Guid::Parse("aaaaaaaa-aaaa-4aaa-aaaa-aaaaaaaaaaaa");
    document.root = sceneId;

    ObjectRecord scene;
    scene.id = sceneId;
    scene.localIdentifierInFile = MakeLocalIdentifierInFile(sceneId);
    scene.typeName = "NLS::Engine::Scene";
    scene.debugName = "Main Scene";
    scene.properties.push_back({"gameObjects", PropertyValue::Array({PropertyValue::OwnedReference(playerId)})});

    ObjectRecord player;
    player.id = playerId;
    player.localIdentifierInFile = MakeLocalIdentifierInFile(playerId);
    player.typeName = "NLS::Engine::GameObject";
    player.debugName = "Player";
    player.debugPath = "/Player";
    player.properties.push_back({"name", PropertyValue::String("Player")});
    player.properties.push_back({"tag", PropertyValue::String("Player")});
    player.properties.push_back({
        "parent",
        PropertyValue::ObjectReference(ObjectIdentifier::LocalObject(MakeLocalIdentifierInFile(sceneId)))
    });
    player.properties.push_back({"components", PropertyValue::Array({PropertyValue::OwnedReference(transformId)})});

    ObjectRecord transform;
    transform.id = transformId;
    transform.localIdentifierInFile = MakeLocalIdentifierInFile(transformId);
    transform.typeName = "NLS::Engine::TransformComponent";
    transform.debugName = "Transform";

    document.objects.push_back(std::move(player));
    document.objects.push_back(std::move(transform));
    document.objects.push_back(std::move(scene));
    return document;
}

const NLS::Engine::PropertyRecord* FindProperty(
    const NLS::Engine::ObjectRecord& record,
    const char* name)
{
    const auto found = std::find_if(
        record.properties.begin(),
        record.properties.end(),
        [name](const NLS::Engine::PropertyRecord& property)
        {
            return property.name == name;
        });
    return found != record.properties.end() ? &*found : nullptr;
}

NLS::Engine::PropertyRecord* FindMutableProperty(
    NLS::Engine::ObjectRecord& record,
    const char* name)
{
    const auto found = std::find_if(
        record.properties.begin(),
        record.properties.end(),
        [name](const NLS::Engine::PropertyRecord& property)
        {
            return property.name == name;
        });
    return found != record.properties.end() ? &*found : nullptr;
}

const NLS::Engine::ObjectRecord* FindObjectRecord(
    const NLS::Engine::ObjectGraphDocument& document,
    const NLS::Engine::ObjectId& id)
{
    const auto found = std::find_if(
        document.objects.begin(),
        document.objects.end(),
        [&id](const NLS::Engine::ObjectRecord& record)
        {
            return record.id == id;
        });
    return found != document.objects.end() ? &*found : nullptr;
}

template <typename T>
NLS::Engine::ObjectRef<T> MakeObjectRef(const NLS::Engine::ObjectIdentifier& identifier)
{
    return NLS::Engine::ObjectRef<T>(
        NLS::Engine::PersistentManager::Instance().ObjectIdentifierToInstanceID(identifier));
}

template <typename T>
NLS::Engine::ObjectIdentifier ResolveObjectIdentifier(
    const NLS::Engine::ObjectRef<T>& reference)
{
    NLS::Engine::ObjectIdentifier identifier;
    EXPECT_TRUE(NLS::Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
        reference.GetInstanceID(),
        identifier));
    return identifier;
}

class ScopedTempDirectory final
{
public:
    explicit ScopedTempDirectory(std::filesystem::path path)
        : m_path(std::move(path))
    {
    }

    ~ScopedTempDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }

    const std::filesystem::path& Path() const
    {
        return m_path;
    }

private:
    std::filesystem::path m_path;
};

class ScopedMeshManagerContext final
{
public:
    ScopedMeshManagerContext(
        NLS::Core::MeshManager& meshManager,
        const std::string& projectAssetsRoot,
        const std::string& engineAssetsRoot)
        : m_meshManager(meshManager)
    {
        NLS::Core::MeshManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);
        NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(m_meshManager);
    }

    ~ScopedMeshManagerContext()
    {
        m_meshManager.UnloadResources();
        NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
        NLS::Core::MeshManager::ProvideAssetPaths({}, {});
    }

    ScopedMeshManagerContext(const ScopedMeshManagerContext&) = delete;
    ScopedMeshManagerContext& operator=(const ScopedMeshManagerContext&) = delete;

private:
    NLS::Core::MeshManager& m_meshManager;
};

class ScopedLogListener final
{
public:
    explicit ScopedLogListener(std::function<void(const NLS::Debug::LogData&)> callback)
        : m_listener(NLS::Debug::Logger::LogEvent += std::move(callback))
    {
    }

    ~ScopedLogListener()
    {
        NLS::Debug::Logger::LogEvent -= m_listener;
    }

    ScopedLogListener(const ScopedLogListener&) = delete;
    ScopedLogListener& operator=(const ScopedLogListener&) = delete;

private:
    NLS::ListenerID m_listener = NLS::InvalidListenerID;
};

template<typename T>
class ScopedServiceOverride
{
public:
    explicit ScopedServiceOverride(T& service)
    {
        m_hadPrevious = NLS::Core::ServiceLocator::Contains<T>();
        if (m_hadPrevious)
        {
            try
            {
                m_previous = &NLS::Core::ServiceLocator::Get<T>();
            }
            catch (const std::bad_any_cast&)
            {
                m_hadPrevious = false;
                NLS::Core::ServiceLocator::Remove<T>();
            }
        }

        NLS::Core::ServiceLocator::Provide<T>(service);
    }

    ~ScopedServiceOverride()
    {
        if (m_hadPrevious && m_previous)
            NLS::Core::ServiceLocator::Provide<T>(*m_previous);
        else
            NLS::Core::ServiceLocator::Remove<T>();
    }

    ScopedServiceOverride(const ScopedServiceOverride&) = delete;
    ScopedServiceOverride& operator=(const ScopedServiceOverride&) = delete;

private:
    bool m_hadPrevious = false;
    T* m_previous = nullptr;
};

class ScopedSceneObjectGraphTestDriver final
{
public:
    ScopedSceneObjectGraphTestDriver()
        : m_driver([]()
        {
            NLS::Render::DriverSettings settings;
            settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
            settings.enableExplicitRHI = false;
            return settings;
        }())
    {
        if (NLS::Core::ServiceLocator::Contains<NLS::Render::Driver>())
        {
            try
            {
                m_previousDriver = &NLS_SERVICE(NLS::Render::Driver);
            }
            catch (const std::bad_any_cast&)
            {
                NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();
            }
        }

        NLS::Core::ServiceLocator::Provide(m_driver);
    }

    ~ScopedSceneObjectGraphTestDriver()
    {
        if (m_previousDriver != nullptr)
            NLS::Core::ServiceLocator::Provide(*m_previousDriver);
        else
            NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();
    }

    ScopedSceneObjectGraphTestDriver(const ScopedSceneObjectGraphTestDriver&) = delete;
    ScopedSceneObjectGraphTestDriver& operator=(const ScopedSceneObjectGraphTestDriver&) = delete;

private:
    NLS::Render::Driver* m_previousDriver = nullptr;
    NLS::Render::Driver m_driver;
};
}

TEST(SceneObjectGraphSerializationTests, SerializationMetadataTagsExposeIntent)
{
    EXPECT_EQ(NLS::meta::SerializationIntent(NLS::meta::SerializationFieldIntent::Transient).GetIntent(),
        NLS::meta::SerializationFieldIntent::Transient);
    EXPECT_EQ(NLS::meta::AssetReference().GetIntent(), NLS::meta::SerializationFieldIntent::AssetReference);
    EXPECT_EQ(NLS::meta::FormerlySerializedAs("oldName").name, "oldName");
    EXPECT_EQ(NLS::meta::StableTypeName("Engine.MeshRenderer").name, "Engine.MeshRenderer");
    EXPECT_EQ(NLS::meta::FormerlyTypeName("Engine.ModelRenderer").name, "Engine.ModelRenderer");
}

TEST(SceneObjectGraphSerializationTests, StaticFlagsRoundTripAndMigrateLegacyBooleans)
{
    using namespace NLS::Engine;
    Scene source;
    auto& object = source.CreateGameObject("Static Marker");
    EXPECT_FALSE(object.GetIsStatic());
    object.SetIsStatic(true);
    EXPECT_EQ(object.GetStaticEditorFlags(), StaticEditorFlags::All);
    object.SetIsStatic(false);
    EXPECT_EQ(object.GetStaticEditorFlags(), 0);

    constexpr int32_t legacyBits = 0x3a;
    EXPECT_EQ(StaticEditorFlags::All, 0x45);
    object.SetStaticEditorFlags(legacyBits);
    EXPECT_FALSE(object.GetIsStatic());
    object.SetIsStatic(true);
    EXPECT_EQ(object.GetStaticEditorFlags(), legacyBits | StaticEditorFlags::All);
    object.SetIsStatic(false);
    EXPECT_EQ(object.GetStaticEditorFlags(), legacyBits);

    constexpr auto flags = StaticEditorFlags::ContributeGI | StaticEditorFlags::ReflectionProbeStatic | legacyBits;
    object.SetStaticEditorFlags(flags);
    EXPECT_TRUE(object.GetIsStatic());
    const auto document = ObjectGraphReader::Read(ObjectGraphWriter::Write(ObjectGraphSerializer::SerializeScene(source)));
    ASSERT_TRUE(document.has_value());
    auto scene = ObjectGraphInstantiator::InstantiateScene(*document);
    ASSERT_NE(scene, nullptr);
    auto* marker = scene->FindGameObjectByName("Static Marker");
    ASSERT_NE(marker, nullptr);
    EXPECT_EQ(marker->GetStaticEditorFlags(), flags);

    Scene destination;
    auto prefab = ObjectGraphSerializer::SerializePrefab(object);
    const auto load = [&](int32_t expected)
    {
        const auto instance = ObjectGraphInstantiator::InstantiatePrefab(prefab, destination);
        ASSERT_NE(instance.root, nullptr);
        EXPECT_EQ(instance.root->GetStaticEditorFlags(), expected);
    };
    load(flags);
    auto& records = prefab.graph.objects;
    const auto record = std::find_if(records.begin(), records.end(), [](const auto& item)
                                     { return std::any_of(item.properties.begin(), item.properties.end(), [](const auto& property)
                                                          { return property.name == "staticEditorFlags"; }); });
    ASSERT_NE(record, records.end());
    auto& properties = record->properties;
    properties.push_back({"isStatic", PropertyValue::Bool(true)});
    load(flags);
    std::erase_if(properties, [](const auto& property)
                  { return property.name == "staticEditorFlags"; });
    load(StaticEditorFlags::All);
    properties.back().value = PropertyValue::Bool(false);
    load(0);
    properties.pop_back();
    load(0);
}

TEST(SceneObjectGraphSerializationTests, SceneIsReflectedObjectRoot)
{
    const auto sceneType = NLS::meta::Type::GetFromName("NLS::Engine::Scene");
    const auto objectType = NLS_TYPEOF(NLS::Object);

    ASSERT_TRUE(sceneType.IsValid());
    ASSERT_TRUE(objectType.IsValid());
    EXPECT_TRUE(sceneType.DerivesFrom(objectType));
    EXPECT_TRUE((std::is_base_of_v<NLS::Object, NLS::Engine::Scene>));
}

TEST(SceneObjectGraphSerializationTests, MissingPluginComponentBlocksDefaultInstantiationAndAllRecoveryWrites)
{
    using namespace NLS::Engine;
    auto document = MakeSimpleSceneDocument();
    ObjectRecord missing; missing.id = ObjectId(NLS::Guid::New()); missing.localIdentifierInFile = MakeLocalIdentifierInFile(missing.id);
    missing.typeName = "Vendor::MissingPlugin::Component"; missing.debugPath = "/Player/MissingComponent";
    missing.properties.push_back({"originalPluginData",PropertyValue::String("must survive every save path")});
    auto* components = FindMutableProperty(document.objects.front(),"components"); ASSERT_NE(components,nullptr);
    auto references = components->value.GetArray(); references.push_back(PropertyValue::OwnedReference(missing.id));
    components->value = PropertyValue::Array(std::move(references)); document.objects.push_back(std::move(missing));
    const auto original = ObjectGraphWriter::Write(document);
    EXPECT_EQ(ObjectGraphInstantiator::InstantiateScene(document),nullptr);
    LoadPolicy recovery; recovery.unknownTypePolicy = UnknownTypePolicy::Preserve;
    auto partial = ObjectGraphInstantiator::InstantiateScene(document,recovery);
    ASSERT_NE(partial.scene,nullptr); ASSERT_TRUE(partial.scene->IsSerializationReadOnly());
    EXPECT_EQ(partial.scene->GetSerializationRecoveryDocument(),original);
    EXPECT_THROW(ObjectGraphSerializer::SerializeScene(*partial.scene),std::exception);
    auto* player = partial.scene->FindGameObjectByName("Player"); ASSERT_NE(player,nullptr);
    EXPECT_THROW(ObjectGraphSerializer::SerializePrefab(*player),std::exception);
    const auto directory = std::filesystem::temp_directory_path() / ("NullusMissingPlugin-" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(directory);
    const auto originalPath = directory / "Original.scene"; { std::ofstream output(originalPath); output << original; }
    for (const auto& name : {"Original.scene","SaveAs.scene","Autosave.scene","Prefab.prefab"})
        EXPECT_FALSE(NLS::Engine::SceneManager::SaveSceneToPath(*partial.scene,(directory / name).generic_string()));
    EXPECT_EQ(ReadTextFile(originalPath),original); EXPECT_FALSE(std::filesystem::exists(directory / "SaveAs.scene"));
    std::filesystem::remove_all(directory);
}

TEST(SceneObjectGraphSerializationTests, GameObjectReflectionDoesNotExposeWorldId)
{
    const auto gameObjectType = NLS::meta::Type::GetFromName("NLS::Engine::GameObject");

    ASSERT_TRUE(gameObjectType.IsValid());
    EXPECT_FALSE(gameObjectType.GetField("worldID").IsValid());
    EXPECT_FALSE(gameObjectType.GetMethod("GetWorldID").IsValid());
    EXPECT_FALSE(gameObjectType.GetMethod("SetWorldID").IsValid());
}

TEST(SceneObjectGraphSerializationTests, GameObjectConstructionUsesNameAndTagOnly)
{
    NLS::Engine::GameObject actor("Serializable Actor", "Gameplay");

    EXPECT_EQ(actor.GetName(), "Serializable Actor");
    EXPECT_EQ(actor.GetTag(), "Gameplay");
    EXPECT_NE(actor.GetTransform(), nullptr);
}

TEST(SceneObjectGraphSerializationTests, GameObjectLayerSerializesAndLoadsThroughClampingSetter)
{
    using namespace NLS::Engine;

    auto document = MakeSimpleSceneDocument();
    auto& player = document.objects.front();
    ASSERT_EQ(player.typeName, "NLS::Engine::GameObject");
    player.properties.push_back({"layer", PropertyValue::Integer(99)});

    auto scene = ObjectGraphInstantiator::InstantiateScene(document);
    ASSERT_NE(scene, nullptr);
    const auto& gameObjects = scene->GetGameObjects();
    ASSERT_EQ(gameObjects.size(), 1u);
    ASSERT_NE(gameObjects.front(), nullptr);
    EXPECT_EQ(gameObjects.front()->GetLayer(), 31);

    gameObjects.front()->SetLayer(5);
    const auto serialized = ObjectGraphSerializer::SerializeScene(*scene);
    const auto gameObjectRecord = std::find_if(
        serialized.objects.begin(),
        serialized.objects.end(),
        [](const ObjectRecord& record)
        {
            return record.typeName == "NLS::Engine::GameObject";
        });
    ASSERT_NE(gameObjectRecord, serialized.objects.end());

    const auto* layerProperty = FindProperty(*gameObjectRecord, "layer");
    ASSERT_NE(layerProperty, nullptr);
    ASSERT_EQ(layerProperty->value.GetKind(), PropertyValue::Kind::Integer);
    EXPECT_EQ(layerProperty->value.GetInteger(), 5);
}

TEST(SceneObjectGraphSerializationTests, NewSceneObjectGraphOutputContainsNoLegacySceneShape)
{
    const auto output = NLS::Engine::ObjectGraphWriter::Write(MakeSimpleSceneDocument());

    EXPECT_NE(output.find("\"format\": \"Nullus.ObjectGraph.Scene\""), std::string::npos);
    EXPECT_NE(output.find("\"type\": \"NLS::Engine::Scene\""), std::string::npos);
    EXPECT_NE(output.find("\"type\": \"NLS::Engine::GameObject\""), std::string::npos);
    EXPECT_NE(output.find("\"$owned\""), std::string::npos);
    EXPECT_NE(output.find("\"fileID\""), std::string::npos);
    EXPECT_EQ(output.find("\"$ref\""), std::string::npos);
    EXPECT_EQ(output.find("worldID"), std::string::npos);
    EXPECT_EQ(output.find("SerializedSceneData"), std::string::npos);
    EXPECT_EQ(output.find("SerializedActorData"), std::string::npos);
    EXPECT_EQ(output.find("SerializedComponentData"), std::string::npos);
}

TEST(SceneObjectGraphSerializationTests, SimpleSceneObjectGraphMatchesGoldenOutput)
{
    const auto output = NLS::Engine::ObjectGraphWriter::Write(MakeSimpleSceneDocument());
    const auto goldenPath = std::filesystem::path(NLS_ROOT_DIR) / "Tests/Fixtures/ObjectGraph/simple_scene.objectgraph.json";

    EXPECT_EQ(output, ReadTextFile(goldenPath));
}

TEST(SceneObjectGraphSerializationTests, PrefabInstanceRecordsRoundTripAuthoritativeCorrespondenceAndMissingSourceRecoveryPayload)
{
    using namespace NLS::Engine;

    const auto sceneId = ObjectId(NLS::Guid::Parse("3a1c0000-0000-4000-8000-000000000001"));
    const auto rootId = ObjectId(NLS::Guid::Parse("3a1c0000-0000-4000-8000-000000000002"));
    const auto childId = ObjectId(NLS::Guid::Parse("3a1c0000-0000-4000-8000-000000000003"));
    const auto sourceRootId = ObjectId(NLS::Guid::Parse("3a1c0000-0000-4000-8000-000000000004"));
    const auto sourceChildId = ObjectId(NLS::Guid::Parse("3a1c0000-0000-4000-8000-000000000005"));
    const auto addedChildId = ObjectId(NLS::Guid::Parse("3a1c0000-0000-4000-8000-000000000006"));
    const auto prefabAssetId = AssetId(NLS::Guid::Parse("3a1c0000-0000-4000-8000-000000000010"));

    ObjectGraphDocument document;
    document.documentId = NLS::Guid::Parse("3a1c0000-0000-4000-8000-000000000020");
    document.root = sceneId;

    ObjectRecord scene;
    scene.id = sceneId;
    scene.localIdentifierInFile = MakeLocalIdentifierInFile(sceneId);
    scene.typeName = "NLS::Engine::Scene";
    scene.debugName = "Prefab Scene";
    scene.properties.push_back({"gameObjects", PropertyValue::Array({PropertyValue::OwnedReference(rootId)})});

    ObjectRecord root;
    root.id = rootId;
    root.localIdentifierInFile = MakeLocalIdentifierInFile(rootId);
    root.typeName = "NLS::Engine::GameObject";
    root.debugName = "PrefabInstanceRoot";
    root.debugPath = "/PrefabInstanceRoot";
    root.state = ObjectRecordState::Stripped;

    ObjectRecord child;
    child.id = childId;
    child.localIdentifierInFile = MakeLocalIdentifierInFile(childId);
    child.typeName = "NLS::Engine::GameObject";
    child.debugName = "PrefabInstanceChild";
    child.debugPath = "/PrefabInstanceRoot/PrefabInstanceChild";
    child.state = ObjectRecordState::Stripped;

    ObjectRecord addedChild;
    addedChild.id = addedChildId;
    addedChild.localIdentifierInFile = MakeLocalIdentifierInFile(addedChildId);
    addedChild.typeName = "NLS::Engine::GameObject";
    addedChild.debugName = "SceneOnlyRecoveredChild";
    addedChild.debugPath = "/PrefabInstanceRoot/SceneOnlyRecoveredChild";
    addedChild.properties.push_back({"name", PropertyValue::String("SceneOnlyRecoveredChild")});
    addedChild.properties.push_back({
        "parent",
        PropertyValue::ObjectReference(ObjectIdentifier::LocalObject(MakeLocalIdentifierInFile(rootId)))
    });

    PrefabInstanceRecord instance;
    instance.instanceRoot = rootId;
    instance.sourcePrefab = ObjectIdentifier::Asset(
        prefabAssetId,
        MakeLocalIdentifierInFile(prefabAssetId.GetGuid(), "prefab:RoundTripAuthoritativePrefab"),
        "prefab:RoundTripAuthoritativePrefab");
    instance.generatedReadOnly = true;
    instance.correspondence.push_back({sourceRootId, rootId});
    instance.correspondence.push_back({sourceChildId, childId});
    instance.addedCorrespondence.push_back({addedChildId, childId});
    instance.modifications.push_back(
        PatchOperation::ReplaceProperty(rootId, "name", PropertyValue::String("SceneOverrideName")));
    instance.modifications.push_back(PatchOperation::InsertOwned(rootId, "children", addedChildId, 1u));
    instance.addedObjects.push_back(std::move(addedChild));

    document.objects.push_back(std::move(root));
    document.objects.push_back(std::move(child));
    document.objects.push_back(std::move(scene));
    document.prefabInstances.push_back(std::move(instance));

    ASSERT_FALSE(document.Validate().HasErrors());

    const auto output = ObjectGraphWriter::Write(document);
    EXPECT_NE(output.find("\"prefabInstances\""), std::string::npos);
    EXPECT_NE(output.find("\"sourcePrefab\""), std::string::npos);
    EXPECT_NE(output.find("\"generatedReadOnly\": true"), std::string::npos);
    EXPECT_NE(output.find("\"addedObjects\""), std::string::npos);
    EXPECT_NE(output.find("\"correspondence\""), std::string::npos);
    EXPECT_NE(output.find("\"addedCorrespondence\""), std::string::npos);

    const auto parsed = ObjectGraphReader::Read(output);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_FALSE(parsed->Validate().HasErrors());
    ASSERT_EQ(parsed->prefabInstances.size(), 1u);

    const auto& parsedInstance = parsed->prefabInstances.front();
    EXPECT_EQ(parsedInstance.instanceRoot, rootId);
    EXPECT_EQ(parsedInstance.sourcePrefab.guid, prefabAssetId.GetGuid());
    EXPECT_EQ(parsedInstance.sourcePrefab.filePath, "prefab:RoundTripAuthoritativePrefab");
    EXPECT_TRUE(parsedInstance.generatedReadOnly);
    ASSERT_EQ(parsedInstance.correspondence.size(), 2u);
    EXPECT_EQ(parsedInstance.correspondence[0].sourceObject, sourceRootId);
    EXPECT_EQ(parsedInstance.correspondence[0].instanceObject, rootId);
    ASSERT_EQ(parsedInstance.addedCorrespondence.size(), 1u);
    EXPECT_EQ(parsedInstance.addedCorrespondence[0].sourceObject, addedChildId);
    EXPECT_EQ(parsedInstance.addedCorrespondence[0].instanceObject, childId);
    ASSERT_EQ(parsedInstance.modifications.size(), 2u);
    EXPECT_EQ(parsedInstance.modifications[0].type, PatchOperationType::ReplaceProperty);
    EXPECT_EQ(parsedInstance.modifications[0].target, rootId);
    EXPECT_EQ(parsedInstance.modifications[0].property, "name");
    EXPECT_EQ(parsedInstance.modifications[0].value.GetString(), "SceneOverrideName");
    EXPECT_EQ(parsedInstance.modifications[1].type, PatchOperationType::InsertOwned);
    EXPECT_EQ(parsedInstance.modifications[1].object, addedChildId);
    EXPECT_EQ(parsedInstance.modifications[1].index, 1u);
    ASSERT_EQ(parsedInstance.addedObjects.size(), 1u);
    EXPECT_EQ(parsedInstance.addedObjects[0].id, addedChildId);
    EXPECT_EQ(parsedInstance.addedObjects[0].debugName, "SceneOnlyRecoveredChild");
}

TEST(SceneObjectGraphSerializationTests, SceneRoundTripsGameObjectsComponentsParentsAndCaches)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    NLS::Engine::Scene source;
    auto& parent = source.CreateGameObject("Parent", "Root");
    auto& child = source.CreateGameObject("Child", "Gameplay");
    child.SetParent(parent);
    child.SetActive(false);
    auto* light = child.AddComponent<LightComponent>();
    ASSERT_NE(light, nullptr);
    light->SetIntensity(3.5f);

    const auto document = ObjectGraphSerializer::SerializeScene(source);
    ASSERT_FALSE(document.Validate().HasErrors());

    auto loaded = ObjectGraphInstantiator::InstantiateScene(document);
    ASSERT_NE(loaded, nullptr);

    const auto& actors = loaded->GetGameObjects();
    ASSERT_EQ(actors.size(), 2u);

    auto* loadedParent = loaded->FindGameObjectByName("Parent");
    auto* loadedChild = loaded->FindGameObjectByName("Child");
    ASSERT_NE(loadedParent, nullptr);
    ASSERT_NE(loadedChild, nullptr);

    EXPECT_EQ(loadedParent->GetTag(), "Root");
    EXPECT_EQ(loadedChild->GetTag(), "Gameplay");
    EXPECT_FALSE(loadedChild->IsSelfActive());
    EXPECT_EQ(loadedChild->GetParent(), loadedParent);
    ASSERT_EQ(loadedParent->GetChildren().size(), 1u);
    EXPECT_EQ(loadedParent->GetChildren()[0], loadedChild);

    const auto& components = loadedChild->GetComponents();
    ASSERT_EQ(components.size(), 2u);
    EXPECT_NE(dynamic_cast<TransformComponent*>(components[0].get()), nullptr);
    auto* loadedLight = dynamic_cast<LightComponent*>(components[1].get());
    ASSERT_NE(loadedLight, nullptr);
    EXPECT_EQ(loadedLight->gameobject(), loadedChild);
    EXPECT_FLOAT_EQ(loadedLight->GetIntensity(), 3.5f);

    const auto& fastAccess = loaded->GetFastAccessComponents();
    ASSERT_EQ(fastAccess.lights.size(), 1u);
    EXPECT_EQ(fastAccess.lights[0], loadedLight);
}

TEST(SceneObjectGraphSerializationTests, LegacySceneRetainsFileIdsAndLocalReferencesAfterEditing)
{
    using namespace NLS::Engine;

    Scene source;
    auto& parent = source.CreateGameObject("Legacy Parent");
    auto& child = source.CreateGameObject("Legacy Child");
    child.SetParent(parent);
    ASSERT_NE(child.AddComponent<LightComponent>(), nullptr);

    auto legacy = ObjectGraphSerializer::SerializeScene(source);
    legacy.version = 1;
    ObjectGraphReferenceRemap remap;
    int64_t nextFileId = 1001;
    for (auto& record : legacy.objects)
    {
        remap.localIdentifiers.emplace(record.localIdentifierInFile, nextFileId++);
        if (record.typeName == "NLS::Engine::Scene")
            record.typeName = "NLS::Engine::SceneSystem::Scene";
        else if (record.typeName == "NLS::Engine::TransformComponent")
            record.typeName = "NLS::Engine::Components::TransformComponent";
        else if (record.typeName == "NLS::Engine::LightComponent")
            record.typeName = "NLS::Engine::Components::LightComponent";
    }
    ObjectGraphReferenceRemapper::Apply(legacy, remap);

    const auto parsed = ObjectGraphReader::Read(ObjectGraphWriter::Write(legacy));
    ASSERT_TRUE(parsed.has_value());
    ASSERT_FALSE(parsed->Validate().HasErrors());
    auto loaded = ObjectGraphInstantiator::InstantiateScene(*parsed);
    ASSERT_NE(loaded, nullptr);
    auto* loadedParent = loaded->FindGameObjectByName("Legacy Parent");
    auto* loadedChild = loaded->FindGameObjectByName("Legacy Child");
    ASSERT_NE(loadedParent, nullptr);
    ASSERT_NE(loadedChild, nullptr);
    ASSERT_EQ(loadedChild->GetParent(), loadedParent);
    const auto loadedParentId = PersistentManager::Instance().FindObjectGraphId(*loaded, *loadedParent);
    ASSERT_TRUE(loadedParentId.has_value());
    ASSERT_EQ(PersistentManager::Instance().FindObjectGraphLocalIdentifier(*loaded, *loadedParentId),
        std::optional<int64_t>(1002));
    loadedParent->SetName("Renamed Parent");

    const auto saved = ObjectGraphSerializer::SerializeScene(*loaded);
    const auto savedDiagnostics = saved.Validate();
    std::string savedDiagnosticText;
    for (const auto& diagnostic : savedDiagnostics.GetItems())
        savedDiagnosticText += diagnostic.GetMessage() + " ";
    ASSERT_FALSE(savedDiagnostics.HasErrors()) << savedDiagnosticText;
    for (const auto& original : parsed->objects)
    {
        const auto* actual = FindObjectRecord(saved, original.id);
        ASSERT_NE(actual, nullptr);
        EXPECT_EQ(actual->localIdentifierInFile, original.localIdentifierInFile);
    }

    const auto reloadedDocument = ObjectGraphReader::Read(ObjectGraphWriter::Write(saved));
    ASSERT_TRUE(reloadedDocument.has_value());
    auto reloaded = ObjectGraphInstantiator::InstantiateScene(*reloadedDocument);
    ASSERT_NE(reloaded, nullptr);
    auto* reloadedChild = reloaded->FindGameObjectByName("Legacy Child");
    ASSERT_NE(reloadedChild, nullptr);
    ASSERT_NE(reloadedChild->GetParent(), nullptr);
    EXPECT_EQ(reloadedChild->GetParent()->GetName(), "Renamed Parent");
}

TEST(SceneObjectGraphSerializationTests, ComponentEnabledStateRoundTripsInObjectGraphV2AndV1DefaultsToEnabled)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    Scene source;
    auto& actor = source.CreateGameObject("Disabled Light");
    auto* light = actor.AddComponent<LightComponent>();
    ASSERT_NE(light, nullptr);
    light->SetEnabled(false);

    const auto v2 = ObjectGraphSerializer::SerializeScene(source);
    EXPECT_EQ(v2.version, 2);

    const auto lightRecord = std::find_if(v2.objects.begin(), v2.objects.end(), [](const ObjectRecord& record)
    {
        return record.typeName == NLS_TYPEOF(LightComponent).GetName();
    });
    ASSERT_NE(lightRecord, v2.objects.end());
    const auto* enabled = FindProperty(*lightRecord, "enabled");
    ASSERT_NE(enabled, nullptr);
    ASSERT_EQ(enabled->value.GetKind(), PropertyValue::Kind::Bool);
    EXPECT_FALSE(enabled->value.GetBool());

    auto loadedV2 = ObjectGraphInstantiator::InstantiateScene(v2);
    ASSERT_NE(loadedV2, nullptr);
    auto* loadedV2Actor = loadedV2->FindGameObjectByName("Disabled Light");
    ASSERT_NE(loadedV2Actor, nullptr);
    auto* loadedV2Light = loadedV2Actor->GetComponent<LightComponent>();
    ASSERT_NE(loadedV2Light, nullptr);
    EXPECT_FALSE(loadedV2Light->IsSelfEnabled());

    auto v1 = v2;
    v1.version = 1;
    for (auto& record : v1.objects)
    {
        if (record.typeName != NLS_TYPEOF(LightComponent).GetName())
            continue;
        record.properties.erase(std::remove_if(record.properties.begin(), record.properties.end(), [](const PropertyRecord& property)
        {
            return property.name == "enabled";
        }), record.properties.end());
    }

    auto loadedV1 = ObjectGraphInstantiator::InstantiateScene(v1);
    ASSERT_NE(loadedV1, nullptr);
    auto* loadedV1Actor = loadedV1->FindGameObjectByName("Disabled Light");
    ASSERT_NE(loadedV1Actor, nullptr);
    auto* loadedV1Light = loadedV1Actor->GetComponent<LightComponent>();
    ASSERT_NE(loadedV1Light, nullptr);
    EXPECT_TRUE(loadedV1Light->IsSelfEnabled());
}

TEST(SceneObjectGraphSerializationTests, SceneSerializationAssignsUniqueComponentIdsForDuplicateNamedGameObjects)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    NLS::Engine::Scene source;
    source.CreateGameObject("Duplicate", "Gameplay").AddComponent<LightComponent>();
    source.CreateGameObject("Duplicate", "Gameplay").AddComponent<LightComponent>();

    const auto document = ObjectGraphSerializer::SerializeScene(source);

    EXPECT_FALSE(document.Validate().HasErrors());
}

TEST(SceneObjectGraphSerializationTests, ObjectGraphSerializerWritesOrdinaryFieldsThroughReflection)
{
    NLS::meta::MetaParserFieldMethodSample object;
    object.SetValue(42);

    const auto record = NLS::Engine::ObjectGraphSerializer::SerializeObjectRecord(
        object,
        NLS::Engine::ObjectId(NLS::Guid::NewDeterministic("Reflected.Serializable.Object")));

    const auto* valueProperty = FindProperty(record, "value");
    ASSERT_NE(valueProperty, nullptr);
    ASSERT_EQ(valueProperty->value.GetKind(), NLS::Engine::PropertyValue::Kind::Integer);
    EXPECT_EQ(valueProperty->value.GetInteger(), 42);
}

TEST(SceneObjectGraphSerializationTests, FormerlySerializedAsAliasResolvesToTheRenamedReflectedField)
{
    const auto cameraType = NLS::meta::Type::GetFromName("NLS::Engine::CameraComponent");
    ASSERT_TRUE(cameraType.IsValid());

    const auto canonicalNear = cameraType.GetField("nearClip");
    const auto legacyNear = cameraType.GetField("near");
    ASSERT_TRUE(canonicalNear.IsValid());
    ASSERT_TRUE(legacyNear.IsValid());
    EXPECT_EQ(legacyNear.GetName(), "nearClip");
    EXPECT_EQ(legacyNear.GetType().GetName(), canonicalNear.GetType().GetName());

    const auto legacyFar = cameraType.GetField("far");
    ASSERT_TRUE(legacyFar.IsValid());
    EXPECT_EQ(legacyFar.GetName(), "farClip");

    NLS::Engine::CameraComponent camera;
    auto instance = NLS::meta::Variant(&camera, NLS::meta::variant_policy::WrapObject {});
    ASSERT_TRUE(canonicalNear.SetValue(instance, NLS::meta::Variant(3.5f)));
    EXPECT_FLOAT_EQ(camera.GetNear(), 3.5f);
    EXPECT_FLOAT_EQ(legacyNear.GetValue(instance).GetValue<float>(), 3.5f);
}

TEST(SceneObjectGraphSerializationTests, ObjectGraphSerializerWritesRenamedFieldNamesForRenamedMembers)
{
    NLS::Engine::CameraComponent camera;

    const auto record = NLS::Engine::ObjectGraphSerializer::SerializeObjectRecord(
        camera,
        NLS::Engine::ObjectId(NLS::Guid::NewDeterministic("Reflected.Renamed.Field.Object")));

    ASSERT_NE(FindProperty(record, "nearClip"), nullptr);
    ASSERT_NE(FindProperty(record, "farClip"), nullptr);
    EXPECT_EQ(FindProperty(record, "near"), nullptr);
    EXPECT_EQ(FindProperty(record, "far"), nullptr);
}

TEST(SceneObjectGraphSerializationTests, ResourceRendererReferencesSerializeAsEngineObjectReferences)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();
    MeshFilter meshFilter;
    meshFilter.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa"),
            "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb"),
        "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb")));

    const auto meshRecord = ObjectGraphSerializer::SerializeObjectRecord(
        meshFilter,
        ObjectId(NLS::Guid::Parse("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb")));
    const auto* mesh = FindProperty(meshRecord, "mesh");

    ASSERT_NE(mesh, nullptr);
    ASSERT_EQ(mesh->value.GetKind(), PropertyValue::Kind::ObjectReference);
    EXPECT_EQ(mesh->value.GetObjectReference().filePath, "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    EXPECT_NE(mesh->value.GetObjectReference().localIdentifierInFile, 0);

    MeshRenderer MeshRenderer;
    MeshRenderer.SetMaterialReferences({
        MakeObjectRef<MeshRenderer::Material>(ObjectIdentifier::Asset(
            AssetId(NLS::Guid::Parse("cccccccc-cccc-4ccc-8ccc-cccccccccccc")),
            MakeLocalIdentifierInFile(
                NLS::Guid::Parse("cccccccc-cccc-4ccc-8ccc-cccccccccccc"),
                "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b"),
            "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b"))
    });

    const auto materialRecord = ObjectGraphSerializer::SerializeObjectRecord(
        MeshRenderer,
        ObjectId(NLS::Guid::Parse("dddddddd-dddd-4ddd-8ddd-dddddddddddd")));
    const auto* materials = FindProperty(materialRecord, "materials");

    ASSERT_NE(materials, nullptr);
    ASSERT_EQ(materials->value.GetKind(), PropertyValue::Kind::Array);
    ASSERT_EQ(materials->value.GetArray().size(), 1u);
    ASSERT_EQ(materials->value.GetArray()[0].GetKind(), PropertyValue::Kind::ObjectReference);
    EXPECT_EQ(materials->value.GetArray()[0].GetObjectReference().filePath, "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    EXPECT_NE(materials->value.GetArray()[0].GetObjectReference().localIdentifierInFile, 0);
}

TEST(SceneObjectGraphSerializationTests, SceneGraphActivationDoesNotWaitForGeneratedPrefabRendererResources)
{
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    auto document = MakeSimpleSceneDocument();
    auto& gameObject = document.objects.front();
    const auto meshFilterId = ObjectId(NLS::Guid::Parse("e1010101-0101-4101-8101-010101010101"));
    const auto meshRendererId = ObjectId(NLS::Guid::Parse("e2020202-0202-4202-8202-020202020202"));
    auto* components = FindMutableProperty(gameObject, "components");
    ASSERT_NE(components, nullptr);
    components->value = PropertyValue::Array({
        PropertyValue::OwnedReference(meshFilterId),
        PropertyValue::OwnedReference(meshRendererId),
        components->value.GetArray().front()
    });

    const auto meshAssetId = AssetId(NLS::Guid::Parse("e3030303-0303-4303-8303-030303030303"));
    ObjectRecord meshFilter;
    meshFilter.id = meshFilterId;
    meshFilter.localIdentifierInFile = MakeLocalIdentifierInFile(meshFilterId);
    meshFilter.typeName = "NLS::Engine::MeshFilter";
    meshFilter.debugName = "MeshFilter";
    meshFilter.properties.push_back({
        "mesh",
        PropertyValue::ObjectReference(ObjectIdentifier::Asset(
            meshAssetId,
            MakeLocalIdentifierInFile(meshAssetId.GetGuid(), "Library/Artifacts/StreamingHero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb"),
            "Library/Artifacts/StreamingHero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb"))
    });

    const auto materialAssetId = AssetId(NLS::Guid::Parse("e4040404-0404-4404-8404-040404040404"));
    ObjectRecord meshRenderer;
    meshRenderer.id = meshRendererId;
    meshRenderer.localIdentifierInFile = MakeLocalIdentifierInFile(meshRendererId);
    meshRenderer.typeName = "NLS::Engine::MeshRenderer";
    meshRenderer.debugName = "MeshRenderer";
    meshRenderer.properties.push_back({
        "materials",
        PropertyValue::Array({
            PropertyValue::ObjectReference(ObjectIdentifier::Asset(
                materialAssetId,
                MakeLocalIdentifierInFile(materialAssetId.GetGuid(), "Library/Artifacts/StreamingHero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b"),
                "Library/Artifacts/StreamingHero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b"))
        })
    });

    document.objects.insert(document.objects.begin() + 1, std::move(meshFilter));
    document.objects.insert(document.objects.begin() + 2, std::move(meshRenderer));

    LoadPolicy policy;
    policy.deferAssetReferenceResolution = true;
    auto result = ObjectGraphInstantiator::InstantiateScene(document, policy);

    ASSERT_NE(result.scene, nullptr);
    auto* loadedObject = result.scene->FindGameObjectByName("Player");
    ASSERT_NE(loadedObject, nullptr)
        << "Scene graph activation should create the GameObject before generated/model prefab renderer resources finish loading.";

    auto* loadedMeshFilter = loadedObject->GetComponent<NLS::Engine::MeshFilter>();
    ASSERT_NE(loadedMeshFilter, nullptr);
    EXPECT_EQ(loadedMeshFilter->GetModelPath(), "Library/Artifacts/StreamingHero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    EXPECT_EQ(loadedMeshFilter->GetRenderRevision(), 1u)
        << "Deferred mesh reference hints should not synchronously dirty or resolve mesh render state during scene restore.";
    EXPECT_EQ(loadedMeshFilter->ResolveMesh(), nullptr);

    auto* loadedRenderer = loadedObject->GetComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(loadedRenderer, nullptr);
    const auto materialPaths = loadedRenderer->GetMaterialPaths();
    ASSERT_EQ(materialPaths.size(), 1u);
    EXPECT_EQ(materialPaths[0], "Library/Artifacts/StreamingHero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    EXPECT_EQ(loadedRenderer->GetMaterialAtIndex(0), nullptr);
}

#if 0
TEST(SceneObjectGraphSerializationTests, PolicyAwareSceneInstantiationPreservesMalformedDeferredMeshReference)
{
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    auto document = MakeSimpleSceneDocument();
    auto& gameObject = document.objects.front();
    const auto meshFilterId = ObjectId(NLS::Guid::Parse("eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"));
    auto* components = FindMutableProperty(gameObject, "components");
    ASSERT_NE(components, nullptr);
    components->value = PropertyValue::Array({
        PropertyValue::OwnedReference(meshFilterId),
        components->value.GetArray().front()
    });

    ObjectRecord meshFilter;
    meshFilter.id = meshFilterId;
    meshFilter.localIdentifierInFile = MakeLocalIdentifierInFile(meshFilterId);
    meshFilter.typeName = "NLS::Engine::MeshFilter";
    meshFilter.debugName = "MeshFilter";
    meshFilter.properties.push_back({"mesh", PropertyValue::String("legacy malformed mesh reference")});
    document.objects.insert(document.objects.begin() + 1, std::move(meshFilter));

    LoadPolicy policy;
    policy.deferAssetReferenceResolution = true;
    policy.invalidReferencePolicy = InvalidReferencePolicy::Preserve;

    SceneInstantiationResult result;
    EXPECT_NO_THROW(result = ObjectGraphInstantiator::InstantiateScene(document, policy));

    ASSERT_NE(result.scene, nullptr);
    auto* loadedObject = result.scene->FindGameObjectByName("Player");
    ASSERT_NE(loadedObject, nullptr);
    auto* loadedMeshFilter = loadedObject->GetComponent<NLS::Engine::MeshFilter>();
    ASSERT_NE(loadedMeshFilter, nullptr);
    EXPECT_TRUE(loadedMeshFilter->GetMeshReference().IsNull());
}

TEST(SceneObjectGraphSerializationTests, ReflectedMeshReferenceWriteClearsMeshFilterRuntimeMeshReference)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Render::Mesh meshResource({}, {}, 0u);

    MeshFilter renderer;
    renderer.SetMesh(&meshResource);
    ASSERT_EQ(renderer.ResolveMesh(), &meshResource);

    const auto type = NLS_TYPEOF(MeshFilter);
    const auto& mesh = type.GetField("mesh");
    ASSERT_TRUE(mesh.IsValid());

    auto instance = NLS::meta::Variant(renderer, NLS::meta::variant_policy::NoCopy {});
    auto empty = NLS::Engine::ObjectRef<MeshFilter::Mesh> {};
    ASSERT_TRUE(mesh.SetValue(instance, empty));

    EXPECT_EQ(renderer.ResolveMesh(), nullptr);
    EXPECT_TRUE(renderer.GetMeshReference().IsNull());
}

TEST(SceneObjectGraphSerializationTests, DeferredMeshRendererInstantiationKeepsResolvedMaterialArtifactPathHint)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    const auto assetId = NLS::Core::AssetId(NLS::Guid::Parse("72727272-7272-4272-8272-727272727272"));
    RuntimeAssetManifest manifest;
    manifest.entries.push_back({
        assetId,
        "material:body",
        ArtifactType::Material,
        "Nullus.Material",
        "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b",
        "sha256:material",
        {}
    });
    RuntimeAssetDatabase runtimeAssets(manifest);
    NLS::Core::ServiceLocator::Provide<RuntimeAssetDatabase>(runtimeAssets);

    auto document = MakeSimpleSceneDocument();
    auto& gameObject = document.objects.front();
    const auto meshRendererId = ObjectId(NLS::Guid::Parse("83838383-8383-4383-8383-838383838383"));
    auto* components = FindMutableProperty(gameObject, "components");
    ASSERT_NE(components, nullptr);
    components->value = PropertyValue::Array({
        PropertyValue::OwnedReference(meshRendererId),
        components->value.GetArray().front()
    });

    ObjectRecord meshRenderer;
    meshRenderer.id = meshRendererId;
    meshRenderer.localIdentifierInFile = MakeLocalIdentifierInFile(meshRendererId);
    meshRenderer.typeName = "NLS::Engine::MeshRenderer";
    meshRenderer.debugName = "MeshRenderer";
    meshRenderer.properties.push_back({
        "materials",
        PropertyValue::Array({
            PropertyValue::ObjectReference(ObjectIdentifier::Asset(
                NLS::Engine::AssetId(assetId.GetGuid()),
                MakeLocalIdentifierInFile(assetId.GetGuid(), "material:body"),
                "material:body"))
        })
    });
    document.objects.insert(document.objects.begin() + 1, std::move(meshRenderer));

    LoadPolicy policy;
    policy.deferAssetReferenceResolution = true;

    auto result = ObjectGraphInstantiator::InstantiateScene(document, policy);
    ASSERT_NE(result.scene, nullptr);
    auto* loadedObject = result.scene->FindGameObjectByName("Player");
    ASSERT_NE(loadedObject, nullptr);
    auto* loadedRenderer = loadedObject->GetComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(loadedRenderer, nullptr);

    const auto paths = loadedRenderer->GetMaterialPaths();
    ASSERT_EQ(paths.size(), 1u);
    EXPECT_EQ(paths[0], "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b")
        << "Deferred prefab/model preview must expose artifact material paths so RenderScene suppresses unresolved slots instead of drawing the default material.";
    EXPECT_EQ(loadedRenderer->GetMaterialAtIndex(0), nullptr);

    NLS::Core::ServiceLocator::Remove<RuntimeAssetDatabase>();
}

TEST(SceneObjectGraphSerializationTests, SetMeshPathSynchronizesMeshObjectRefForInspectorAndPrefabSerialization)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Core::MeshManager meshManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);
    auto* meshResource = new NLS::Render::Mesh({}, {}, 0u);
    meshManager.RegisterResource("Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb", meshResource);

    MeshFilter renderer;
    renderer.SetMeshPath("Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");

    ASSERT_EQ(renderer.ResolveMesh(), meshResource);
    ASSERT_FALSE(renderer.GetMeshReference().IsNull());
    ASSERT_EQ(renderer.GetMeshReference().Get(), meshResource);

    ObjectIdentifier identifier;
    ASSERT_TRUE(PersistentManager::Instance().InstanceIDToObjectIdentifier(
        renderer.GetMeshReference().GetInstanceID(),
        identifier));
    EXPECT_TRUE(identifier.IsAsset());
    EXPECT_EQ(identifier.filePath, "Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");

    const auto meshRecord = ObjectGraphSerializer::SerializeObjectRecord(
        renderer,
        ObjectId(NLS::Guid::Parse("11111111-2222-4333-8444-555555555555")));
    const auto* mesh = FindProperty(meshRecord, "mesh");
    ASSERT_NE(mesh, nullptr);
    ASSERT_EQ(mesh->value.GetKind(), PropertyValue::Kind::ObjectReference);
    EXPECT_EQ(mesh->value.GetObjectReference().filePath, "Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    EXPECT_NE(mesh->value.GetObjectReference().localIdentifierInFile, 0);

    meshManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
}

TEST(SceneObjectGraphSerializationTests, SetMeshPathBindsMeshObjectRefWhenDeferredPathResolvesLater)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Core::MeshManager meshManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);

    MeshFilter renderer;
    renderer.SetMeshPath("Library/Artifacts/Hero/586ca1358a347773c4bf2bd97e0089c55dca4efb6d9e852e0c97109171e5e577");

    EXPECT_EQ(renderer.ResolveMesh(), nullptr);
    EXPECT_TRUE(renderer.GetMeshReference().IsNull());

    auto* meshResource = new NLS::Render::Mesh({}, {}, 0u);
    meshManager.RegisterResource("Library/Artifacts/Hero/586ca1358a347773c4bf2bd97e0089c55dca4efb6d9e852e0c97109171e5e577", meshResource);

    ASSERT_EQ(renderer.ResolveMesh(), meshResource);
    ASSERT_FALSE(renderer.GetMeshReference().IsNull());
    ASSERT_EQ(renderer.GetMeshReference().Get(), meshResource);

    ObjectIdentifier identifier;
    ASSERT_TRUE(PersistentManager::Instance().InstanceIDToObjectIdentifier(
        renderer.GetMeshReference().GetInstanceID(),
        identifier));
    EXPECT_TRUE(identifier.IsAsset());
    EXPECT_EQ(identifier.filePath, "Library/Artifacts/Hero/586ca1358a347773c4bf2bd97e0089c55dca4efb6d9e852e0c97109171e5e577");

    meshManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
}

TEST(SceneObjectGraphSerializationTests, DeferredMeshPathResolvePreservesExistingMeshAssetIdentity)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Core::MeshManager meshManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);

    auto* meshResource = new NLS::Render::Mesh({}, {}, 0u);
    const auto realIdentifier = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("31313131-3131-4131-8131-313131313131")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("31313131-3131-4131-8131-313131313131"),
            "mesh:Hero/body"),
        "Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    ASSERT_NE(
        PersistentManager::Instance().BindObjectIdentifier(*meshResource, realIdentifier),
        InstanceID_None);
    meshManager.RegisterResource("Library/Artifacts/Hero/0a445a998bf0fee2f158b3284b001349a7e22e16b5c81ec3e9487fe8e0687857", meshResource);

    MeshFilter renderer;
    renderer.SetMeshPath("Library/Artifacts/Hero/0a445a998bf0fee2f158b3284b001349a7e22e16b5c81ec3e9487fe8e0687857");

    ASSERT_EQ(renderer.ResolveMesh(), meshResource);
    ASSERT_FALSE(renderer.GetMeshReference().IsNull());
    EXPECT_EQ(renderer.GetMeshReference().Get(), meshResource);

    ObjectIdentifier roundTripped;
    ASSERT_TRUE(PersistentManager::Instance().InstanceIDToObjectIdentifier(
        renderer.GetMeshReference().GetInstanceID(),
        roundTripped));
    EXPECT_EQ(roundTripped, realIdentifier);

    meshManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
}

TEST(SceneObjectGraphSerializationTests, SetMeshSynchronizesTransientMeshObjectRefForInspectorDisplay)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Render::Mesh meshResource({}, {}, 0u);

    MeshFilter meshFilter;
    meshFilter.SetMesh(&meshResource);

    EXPECT_EQ(meshFilter.ResolveMesh(), &meshResource);
    ASSERT_FALSE(meshFilter.GetMeshReference().IsNull());
    EXPECT_EQ(meshFilter.GetMeshReference().Get(), &meshResource);

    ObjectIdentifier identifier;
    EXPECT_FALSE(PersistentManager::Instance().InstanceIDToObjectIdentifier(
        meshFilter.GetMeshReference().GetInstanceID(),
        identifier));

    const auto meshRecord = ObjectGraphSerializer::SerializeObjectRecord(
        meshFilter,
        ObjectId(NLS::Guid::Parse("22222222-3333-4444-8555-666666666666")));
    const auto* mesh = FindProperty(meshRecord, "mesh");
    ASSERT_NE(mesh, nullptr);
    ASSERT_EQ(mesh->value.GetKind(), PropertyValue::Kind::ObjectReference);
    EXPECT_FALSE(mesh->value.GetObjectReference().IsValid());
    EXPECT_EQ(meshFilter.GetMeshReference().Get(), &meshResource);
}

TEST(SceneObjectGraphSerializationTests, SetResolvedMeshPreservesExistingMeshObjectRefIdentityWhenResolvingPrefabReference)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Render::Mesh meshResource({}, {}, 0u);

    const auto assetGuid = NLS::Guid::Parse("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa");
    const auto reference = ObjectIdentifier::Asset(
        AssetId(assetGuid),
        MakeLocalIdentifierInFile(assetGuid, "mesh:body"),
        "Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");

    MeshFilter renderer;
    renderer.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));
    renderer.SetResolvedMeshFromReference(&meshResource);

    ASSERT_EQ(renderer.ResolveMesh(), &meshResource);
    ASSERT_EQ(renderer.GetMeshReference().Get(), &meshResource);

    ObjectIdentifier identifier;
    ASSERT_TRUE(PersistentManager::Instance().InstanceIDToObjectIdentifier(
        renderer.GetMeshReference().GetInstanceID(),
        identifier));
    EXPECT_EQ(identifier.guid, reference.guid);
    EXPECT_EQ(identifier.localIdentifierInFile, reference.localIdentifierInFile);
    EXPECT_EQ(identifier.filePath, reference.filePath);
}

TEST(SceneObjectGraphSerializationTests, BuiltInPrimitiveObjectRefFallbackPathSurvivesRuntimeAssetDatabaseMiss)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    RuntimeAssetManifest manifest;
    RuntimeAssetDatabase runtimeAssets(manifest);
    NLS::Core::ServiceLocator::Provide<RuntimeAssetDatabase>(runtimeAssets);

    const auto assetGuid = NLS::Guid::Parse("abababab-abab-4aba-8bab-abababababab");
    const auto reference = ObjectIdentifier::Asset(
        NLS::Engine::AssetId(assetGuid),
        MakeLocalIdentifierInFile(assetGuid, "mesh:Cube"),
        "builtin:Primitive/Cube");

    MeshFilter renderer;
    renderer.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));

    ObjectIdentifier identifier;
    ASSERT_TRUE(PersistentManager::Instance().InstanceIDToObjectIdentifier(
        renderer.GetMeshReference().GetInstanceID(),
        identifier));
    EXPECT_EQ(ResolveAssetReferencePath(identifier), "builtin:Primitive/Cube");

    NLS::Core::ServiceLocator::Remove<RuntimeAssetDatabase>();
}

TEST(SceneObjectGraphSerializationTests, ReflectedMaterialReferencesWriteClearsRendererRuntimeMaterialCache)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Render::Material material;
    MeshRenderer renderer;
    renderer.SetMaterialAtIndex(0u, material);
    ASSERT_EQ(renderer.GetMaterialAtIndex(0u), &material);

    const auto type = NLS_TYPEOF(MeshRenderer);
    const auto& materials = type.GetField("materials");
    ASSERT_TRUE(materials.IsValid());

    auto instance = NLS::meta::Variant(renderer, NLS::meta::variant_policy::NoCopy {});
    auto empty = NLS::Array<NLS::Engine::ObjectRef<MeshRenderer::Material>> {};
    ASSERT_TRUE(materials.SetValue(instance, empty));

    EXPECT_EQ(renderer.GetMaterialAtIndex(0u), nullptr);
    EXPECT_TRUE(renderer.GetMaterialReferences().empty());
}

TEST(SceneObjectGraphSerializationTests, MeshFilterLazyResolutionPreservesEngineReferenceIdentity)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();
    MeshFilter meshFilter;
    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa"),
            "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb"),
        "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    meshFilter.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));

    EXPECT_EQ(meshFilter.ResolveMesh(), nullptr);

    const auto meshRecord = ObjectGraphSerializer::SerializeObjectRecord(
        meshFilter,
        ObjectId(NLS::Guid::Parse("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb")));
    const auto* mesh = FindProperty(meshRecord, "mesh");

    ASSERT_NE(mesh, nullptr);
    ASSERT_EQ(mesh->value.GetKind(), PropertyValue::Kind::ObjectReference);
    EXPECT_EQ(mesh->value.GetObjectReference().guid, reference.guid);
    EXPECT_EQ(mesh->value.GetObjectReference().localIdentifierInFile, reference.localIdentifierInFile);
    EXPECT_EQ(mesh->value.GetObjectReference().fileType, reference.fileType);
    EXPECT_EQ(mesh->value.GetObjectReference().filePath, reference.filePath);
}

TEST(SceneObjectGraphSerializationTests, MeshFilterLazyResolutionUsesRuntimeAssetIdentityBeforePathHint)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();
    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    auto* mesh = new NLS::Render::Mesh({}, {}, 0u);
    meshManager.RegisterResource("Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb", mesh);

    auto* material = new NLS::Render::Material();
    material->path = "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b";
    materialManager.RegisterResource("Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b", material);

    const auto assetId = NLS::Core::AssetId(NLS::Guid::Parse("51515151-5151-4151-8151-515151515151"));
    RuntimeAssetManifest manifest;
    manifest.entries.push_back({
        assetId,
        "mesh:body",
        ArtifactType::Mesh,
        "Nullus.Mesh",
        "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb",
        "sha256:model",
        {}
    });
    manifest.entries.push_back({
        assetId,
        "material:body",
        ArtifactType::Material,
        "Nullus.Material",
        "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b",
        "sha256:material",
        {}
    });
    RuntimeAssetDatabase runtimeAssets(manifest);
    NLS::Core::ServiceLocator::Provide<RuntimeAssetDatabase>(runtimeAssets);

    MeshFilter meshFilter;
    const auto staleModelReference = ObjectIdentifier::Asset(
        NLS::Engine::AssetId(assetId.GetGuid()),
        MakeLocalIdentifierInFile(assetId.GetGuid(), "mesh:body"),
        "Library/Artifacts/Stale/810e1589298eb04e0ac7e97825f72bbc40830ac4e68fee7ac9e101bcbf91226a");
    meshFilter.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(staleModelReference));
    EXPECT_EQ(meshFilter.ResolveMesh(), mesh);
    EXPECT_EQ(meshFilter.GetModelPath(), "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    EXPECT_EQ(ResolveObjectIdentifier(meshFilter.GetMeshReference()).filePath, "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    EXPECT_EQ(meshFilter.GetMeshReference().Get(), mesh);

    MeshRenderer MeshRenderer;
    const auto staleMaterialReference = ObjectIdentifier::Asset(
        NLS::Engine::AssetId(assetId.GetGuid()),
        MakeLocalIdentifierInFile(assetId.GetGuid(), "material:body"),
        "Library/Artifacts/Stale/0b2f5fe59d0dd6bed13662326e371c182d9632c2cd1c97b1cb7d851cba2a4dac");
    MeshRenderer.SetMaterialReferences({
        MakeObjectRef<MeshRenderer::Material>(staleMaterialReference)
    });
    ASSERT_EQ(MeshRenderer.ResolveMaterials()[0], material);
    EXPECT_EQ(MeshRenderer.GetMaterialPaths()[0], "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    EXPECT_EQ(ResolveObjectIdentifier(MeshRenderer.GetMaterialReferences()[0]).filePath, "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    EXPECT_EQ(MeshRenderer.GetMaterialReferences()[0].Get(), material);

    meshManager.UnloadResources();
    materialManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<RuntimeAssetDatabase>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
}

TEST(SceneObjectGraphSerializationTests, MeshFilterDoesNotWarnForColdExistingMeshArtifactPath)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_mesh_filter_lazy_load_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Assets").string() + "/";

    const auto meshPath = std::string("Library/Artifacts/Hero/meshes/5d807e905ece4ebb1584542dd92c8510b2eb98d0cf17f20b3f48da3ff3f61743");
    const auto fullMeshPath = root.Path() / meshPath;
    std::filesystem::create_directories(fullMeshPath.parent_path());

    NLS::Render::MeshArtifactData artifact;
    artifact.vertices.resize(3u);
    artifact.indices = {0u, 1u, 2u};
    const auto bytes = NLS::Render::SerializeMeshArtifact(artifact);
    {
        std::ofstream output(fullMeshPath, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    NLS::Core::MeshManager meshManager;
    const ScopedMeshManagerContext meshManagerContext(meshManager, projectAssetsRoot, "App/Assets/Engine/");

    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("89898989-8989-4989-8989-898989898989")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("89898989-8989-4989-8989-898989898989"),
            "mesh:parser/mesh/0"),
        meshPath);

    MeshFilter meshFilter;
    meshFilter.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));

    bool sawFailedResolveWarning = false;
    const ScopedLogListener listener(
        [&sawFailedResolveWarning](const NLS::Debug::LogData& log)
        {
            if (log.logLevel == NLS::Debug::ELogLevel::LOG_WARNING &&
                log.message.find("Failed to resolve mesh filter mesh path during reflection load") != std::string::npos)
            {
                sawFailedResolveWarning = true;
            }
        });

    EXPECT_FALSE(meshManager.IsResourceRegistered(meshPath));
    EXPECT_EQ(meshFilter.ResolveMesh(), nullptr);

    EXPECT_FALSE(sawFailedResolveWarning);
    EXPECT_EQ(meshFilter.GetMeshReference().Get(), nullptr);
    EXPECT_EQ(meshFilter.GetModelPath(), meshPath);
    EXPECT_FALSE(meshManager.IsResourceRegistered(meshPath));
}

TEST(SceneObjectGraphSerializationTests, MeshFilterDoesNotWarnForColdBuiltinPrimitiveAliasPath)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();
    const ScopedSceneObjectGraphTestDriver driverContext;

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_mesh_filter_builtin_lazy_load_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";
    const auto artifactPath = root.Path() / "EngineAssets" / "Library" / "BuiltinArtifacts" / "Models" / "361a62f4de9669d1780bd5e76e568f4790dc33f0a1ca7546aa5777871893f283";
    std::filesystem::create_directories(artifactPath.parent_path());

    NLS::Render::MeshArtifactData artifact;
    artifact.vertices.resize(3u);
    artifact.indices = {0u, 1u, 2u};
    const auto bytes = NLS::Render::SerializeMeshArtifact(artifact);
    {
        std::ofstream output(artifactPath, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    NLS::Core::MeshManager meshManager;
    const ScopedMeshManagerContext meshManagerContext(meshManager, projectAssetsRoot, engineAssetsRoot);

    const auto meshPath = std::string("builtin:Primitive/Cube");
    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("19191919-1919-4919-8919-191919191919")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("19191919-1919-4919-8919-191919191919"),
            "mesh:Cube"),
        meshPath);

    MeshFilter meshFilter;
    meshFilter.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));

    bool sawFailedResolveWarning = false;
    const ScopedLogListener listener(
        [&sawFailedResolveWarning](const NLS::Debug::LogData& log)
        {
            if (log.logLevel == NLS::Debug::ELogLevel::LOG_WARNING &&
                log.message.find("Failed to resolve mesh filter mesh path during reflection load") != std::string::npos)
            {
                sawFailedResolveWarning = true;
            }
        });

    EXPECT_FALSE(meshManager.IsResourceRegistered(meshPath));
    auto* resolvedMesh = meshFilter.ResolveMesh();

    ASSERT_NE(resolvedMesh, nullptr);
    EXPECT_FALSE(sawFailedResolveWarning);
    EXPECT_EQ(resolvedMesh->GetVertexCount(), 3u);
    EXPECT_EQ(meshFilter.GetMeshReference().Get(), resolvedMesh);
    EXPECT_EQ(meshFilter.GetModelPath(), meshPath);
    EXPECT_TRUE(meshManager.IsResourceRegistered(meshPath));
}

TEST(SceneObjectGraphSerializationTests, MeshFilterStillWarnsOnceForMissingColdMeshArtifactPath)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_mesh_filter_missing_lazy_load_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Assets").string() + "/";

    NLS::Core::MeshManager meshManager;
    const ScopedMeshManagerContext meshManagerContext(meshManager, projectAssetsRoot, "App/Assets/Engine/");

    const auto meshPath = std::string("Library/Artifacts/Hero/meshes/96058608f70f18ddaf7cb31c802ef7504e2ca0900e884e8eb61619ee174dfe5e");
    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("97979797-9797-4979-8979-979797979797")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("97979797-9797-4979-8979-979797979797"),
            "mesh:parser/mesh/missing"),
        meshPath);

    MeshFilter meshFilter;
    meshFilter.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));

    int failedResolveWarnings = 0;
    const ScopedLogListener listener(
        [&failedResolveWarnings](const NLS::Debug::LogData& log)
        {
            if (log.logLevel == NLS::Debug::ELogLevel::LOG_WARNING &&
                log.message.find("Failed to resolve mesh filter mesh path during reflection load") != std::string::npos)
            {
                ++failedResolveWarnings;
            }
        });

    EXPECT_EQ(meshFilter.ResolveMesh(), nullptr);
    EXPECT_EQ(meshFilter.ResolveMesh(), nullptr);
    EXPECT_EQ(failedResolveWarnings, 1);
    EXPECT_FALSE(meshManager.IsResourceRegistered(meshPath));
}

TEST(SceneObjectGraphSerializationTests, MeshRendererKeepsEngineReferenceIdentityWithoutPathHint)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();
    MeshRenderer renderer;
    renderer.SetMaterialReferences({
        MakeObjectRef<MeshRenderer::Material>(ObjectIdentifier::Asset(
            AssetId(NLS::Guid::Parse("eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee")),
            2100000))
    });

    const auto record = ObjectGraphSerializer::SerializeObjectRecord(
        renderer,
        ObjectId(NLS::Guid::Parse("ffffffff-ffff-4fff-8fff-ffffffffffff")));
    const auto* materials = FindProperty(record, "materials");

    ASSERT_NE(materials, nullptr);
    ASSERT_EQ(materials->value.GetKind(), PropertyValue::Kind::Array);
    ASSERT_EQ(materials->value.GetArray().size(), 1u);
    ASSERT_EQ(materials->value.GetArray()[0].GetKind(), PropertyValue::Kind::ObjectReference);
    const auto& reference = materials->value.GetArray()[0].GetObjectReference();
    EXPECT_EQ(reference.guid, NLS::Guid::Parse("eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"));
    EXPECT_EQ(reference.localIdentifierInFile, 2100000);
    EXPECT_EQ(reference.filePath, "");
}

TEST(SceneObjectGraphSerializationTests, MeshFilterRejectsResolvedMeshThatConflictsWithBoundObjectRefIdentity)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Render::Mesh firstMesh({}, {}, 0u);
    NLS::Render::Mesh secondMesh({}, {}, 0u);

    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("12121212-1212-4121-8121-121212121212")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("12121212-1212-4121-8121-121212121212"),
            "mesh:body"),
        "Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");

    MeshFilter renderer;
    renderer.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));
    renderer.SetResolvedMeshFromReference(&firstMesh);
    ASSERT_EQ(renderer.ResolveMesh(), &firstMesh);
    ASSERT_EQ(renderer.GetMeshReference().Get(), &firstMesh);

    renderer.SetResolvedMeshFromReference(&secondMesh);
    EXPECT_EQ(renderer.ResolveMesh(), &firstMesh);
    EXPECT_EQ(renderer.GetMeshReference().Get(), &firstMesh);
}

TEST(SceneObjectGraphSerializationTests, MeshFilterTransientResolvedMeshPreservesBoundObjectRefIdentity)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    auto mesh = std::make_shared<NLS::Render::Mesh>(
        std::vector<NLS::Render::Vertex> {},
        std::vector<uint32_t> {},
        0u);

    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("46464646-4646-4646-8646-464646464646")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("46464646-4646-4646-8646-464646464646"),
            "mesh:body"),
        "Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");

    MeshFilter renderer;
    renderer.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));
    renderer.SetResolvedTransientMeshFromReference(mesh);

    ASSERT_EQ(renderer.ResolveMesh(), mesh.get());
    EXPECT_EQ(renderer.GetMeshReference().Get(), mesh.get());

    ObjectIdentifier rebound;
    ASSERT_TRUE(PersistentManager::Instance().InstanceIDToObjectIdentifier(
        renderer.GetMeshReference().GetInstanceID(),
        rebound));
    EXPECT_EQ(rebound.guid, reference.guid);
    EXPECT_EQ(rebound.localIdentifierInFile, reference.localIdentifierInFile);
    EXPECT_EQ(rebound.filePath, reference.filePath);
}

TEST(SceneObjectGraphSerializationTests, MeshFilterTransientMeshRemainsRenderableWhenAssetObjectRefAlreadyBound)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Render::Mesh existingMesh({}, {}, 0u);
    auto previewMesh = std::make_shared<NLS::Render::Mesh>(
        std::vector<NLS::Render::Vertex> {},
        std::vector<uint32_t> {},
        0u);

    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("58585858-5858-4858-8858-585858585858")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("58585858-5858-4858-8858-585858585858"),
            "mesh:body"),
        "Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");

    MeshFilter existingInstance;
    existingInstance.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));
    existingInstance.SetResolvedMeshFromReference(&existingMesh);
    ASSERT_EQ(existingInstance.ResolveMesh(), &existingMesh);

    MeshFilter previewInstance;
    previewInstance.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));
    previewInstance.SetResolvedTransientMeshFromReference(previewMesh);

    EXPECT_TRUE(previewInstance.HasResolvedTransientMesh());
    EXPECT_EQ(previewInstance.ResolveMesh(), previewMesh.get())
        << "Scene View drag preview must stay renderable even when another prefab instance already owns the asset ObjectRef identity.";
    EXPECT_EQ(previewInstance.GetMeshReference().Get(), &existingMesh)
        << "Transient preview binding must not steal the persistent asset identity from an existing prefab instance.";
}

TEST(SceneObjectGraphSerializationTests, MeshFilterLazyBindConflictDoesNotPoisonRetryPath)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Core::MeshManager meshManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);

    auto* firstMesh = new NLS::Render::Mesh({}, {}, 0u);
    auto* secondMesh = new NLS::Render::Mesh({}, {}, 0u);

    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("67676767-6767-4676-8676-676767676767")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("67676767-6767-4676-8676-676767676767"),
            "mesh:body"),
        "Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");

    MeshFilter owner;
    owner.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));
    owner.SetResolvedMeshFromReference(firstMesh);

    MeshFilter retrying;
    retrying.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));
    meshManager.RegisterResource("Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb", secondMesh);
    EXPECT_EQ(retrying.ResolveMesh(), firstMesh);
    EXPECT_EQ(retrying.GetMeshReference().Get(), firstMesh);

    owner.SetMesh(nullptr);
    delete firstMesh;
    retrying.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));

    EXPECT_EQ(retrying.ResolveMesh(), secondMesh);
    EXPECT_EQ(retrying.GetMeshReference().Get(), secondMesh);

    meshManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
}

TEST(SceneObjectGraphSerializationTests, MeshFilterRetriesPreviouslyMissingMeshPathAfterResourceRegistration)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Core::MeshManager meshManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);

    const auto path = std::string("Library/Artifacts/Hero/9b11fdc1fe9862fad9a196779177c361537d5567f0f82fedca6ca70712bda5f0");
    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("78787878-7878-4878-8878-787878787878")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("78787878-7878-4878-8878-787878787878"),
            "mesh:body"),
        path);

    MeshFilter renderer;
    renderer.SetMeshReference(MakeObjectRef<MeshFilter::Mesh>(reference));
    EXPECT_EQ(renderer.ResolveMesh(), nullptr);

    auto* mesh = new NLS::Render::Mesh({}, {}, 0u);
    meshManager.RegisterResource(path, mesh);

    EXPECT_EQ(renderer.ResolveMesh(), mesh);
    EXPECT_EQ(renderer.GetMeshReference().Get(), mesh);

    meshManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
}

TEST(SceneObjectGraphSerializationTests, MeshRendererRejectsResolvedMaterialThatConflictsWithBoundObjectRefIdentity)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("23232323-2323-4323-8323-232323232323")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("23232323-2323-4323-8323-232323232323"),
            "material:body"),
        "Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");

    NLS::Render::Material first;
    first.path = "Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b";
    NLS::Render::Material second;
    second.path = "Library/Artifacts/Hero/a44061397e80837f1d6676014f8850d8f31bec218c8e346c335e5aa4e2345141";

    MeshRenderer renderer;
    renderer.SetMaterialReferences({
        MakeObjectRef<MeshRenderer::Material>(reference)
    });
    renderer.SetResolvedMaterialFromReference(0u, first);
    ASSERT_EQ(renderer.GetMaterialAtIndex(0), &first);
    ASSERT_EQ(renderer.GetMaterialReferences()[0].Get(), &first);

    renderer.SetResolvedMaterialFromReference(0u, second);
    EXPECT_EQ(renderer.GetMaterialAtIndex(0), &first);
    EXPECT_EQ(renderer.GetMaterialReferences()[0].Get(), &first);
    ASSERT_EQ(renderer.GetMaterialPaths().size(), 1u);
    EXPECT_EQ(renderer.GetMaterialPaths()[0], "Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
}

TEST(SceneObjectGraphSerializationTests, MeshRendererResolvedMaterialRemainsRenderableWhenAssetObjectRefAlreadyBound)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("67676767-6767-4767-8767-676767676767")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("67676767-6767-4767-8767-676767676767"),
            "material:body"),
        "Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");

    NLS::Render::Material existingMaterial;
    existingMaterial.path = "Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b";
    NLS::Render::Material previewMaterial;
    previewMaterial.path = "Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b";

    MeshRenderer existingInstance;
    existingInstance.SetMaterialReferences({
        MakeObjectRef<MeshRenderer::Material>(reference)
    });
    existingInstance.SetResolvedMaterialFromReference(0u, existingMaterial);
    ASSERT_EQ(existingInstance.GetMaterialAtIndex(0u), &existingMaterial);

    MeshRenderer previewInstance;
    previewInstance.SetMaterialReferences({
        MakeObjectRef<MeshRenderer::Material>(reference)
    });
    previewInstance.SetResolvedMaterialFromReference(0u, previewMaterial);

    EXPECT_EQ(previewInstance.GetMaterialAtIndex(0u), &previewMaterial)
        << "Scene View drag/drop must stay renderable even when another prefab instance already owns the material asset ObjectRef identity.";
    EXPECT_EQ(previewInstance.GetMaterialReferences()[0].Get(), &existingMaterial)
        << "Renderable material binding must not steal the persistent asset identity from an existing prefab instance.";
    ASSERT_EQ(previewInstance.GetMaterialPaths().size(), 1u);
    EXPECT_EQ(previewInstance.GetMaterialPaths()[0], "Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
}

TEST(SceneObjectGraphSerializationTests, MeshRendererLazyBindConflictDoesNotPoisonRetryPath)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    auto* first = new NLS::Render::Material();
    first->path = "Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b";
    auto* second = new NLS::Render::Material();
    second->path = "Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b";

    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("56565656-5656-4656-8656-565656565656")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("56565656-5656-4656-8656-565656565656"),
            "material:body"),
        "Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");

    MeshRenderer owner;
    owner.SetMaterialReferences({
        MakeObjectRef<MeshRenderer::Material>(reference)
    });
    owner.SetResolvedMaterialFromReference(0u, *first);

    MeshRenderer retrying;
    retrying.SetMaterialReferences({
        MakeObjectRef<MeshRenderer::Material>(reference)
    });
    materialManager.RegisterResource("Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b", second);
    EXPECT_EQ(retrying.ResolveMaterials()[0], nullptr);

    owner.RemoveAllMaterials();
    delete first;

    EXPECT_EQ(retrying.ResolveMaterials()[0], second);
    EXPECT_EQ(retrying.GetMaterialReferences()[0].Get(), second);

    materialManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
}

TEST(SceneObjectGraphSerializationTests, MeshRendererRetriesPreviouslyMissingMaterialPathAfterResourceRegistration)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    const auto path = std::string("Library/Artifacts/Hero/6570fe69ece210c11212f113f970325cfb1731a4c93c058e8f44f2d34f36d501");
    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("89898989-8989-4898-8898-898989898989")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("89898989-8989-4898-8898-898989898989"),
            "material:body"),
        path);

    MeshRenderer renderer;
    renderer.SetMaterialReferences({
        MakeObjectRef<MeshRenderer::Material>(reference)
    });
    EXPECT_EQ(renderer.ResolveMaterials()[0], nullptr);

    auto* material = new NLS::Render::Material();
    material->path = path;
    materialManager.RegisterResource(path, material);

    EXPECT_EQ(renderer.ResolveMaterials()[0], material);
    EXPECT_EQ(renderer.GetMaterialReferences()[0].Get(), material);

    materialManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
}

TEST(SceneObjectGraphSerializationTests, MeshRendererPathHintsPreservePrefabMaterialObjectRefs)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    const auto reference = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("91919191-9191-4919-8919-919191919191")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("91919191-9191-4919-8919-919191919191"),
            "material:body"),
        "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");

    MeshRenderer renderer;
    renderer.SetMaterialReferences({
        MakeObjectRef<MeshRenderer::Material>(reference)
    });
    const auto before = renderer.GetMaterialReferences();

    renderer.SetMaterialPathHints({"Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b"});

    ASSERT_EQ(renderer.GetMaterialReferences().size(), before.size());
    EXPECT_EQ(renderer.GetMaterialReferences()[0].GetInstanceID(), before[0].GetInstanceID());
    ASSERT_EQ(renderer.GetMaterialPaths().size(), 1u);
    EXPECT_EQ(renderer.GetMaterialPaths()[0], "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
}

#endif

TEST(SceneObjectGraphSerializationTests, MeshRendererPathHintsPreserveEquivalentResolvedMaterial)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_material_hint_alias_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";
    NLS::Core::MaterialManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);

    const auto libraryPath = std::string("Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    const auto absolutePath = NLS::Core::MaterialManager::ResolveResourcePath(libraryPath);

    NLS::Render::Material material;
    material.path = absolutePath;

    MeshRenderer renderer;
    renderer.SetMaterialAtIndex(0u, material);
    ASSERT_EQ(renderer.GetMaterialAtIndex(0u), &material);

    renderer.SetMaterialPathHints({ libraryPath });

    EXPECT_EQ(renderer.GetMaterialAtIndex(0u), &material)
        << "Renderer resolution must not clear an already bound material just because the same artifact is named by a Library/absolute path alias.";
    ASSERT_EQ(renderer.GetMaterialPaths().size(), 1u);
    EXPECT_EQ(renderer.GetMaterialPaths()[0], libraryPath);
}

TEST(SceneObjectGraphSerializationTests, MeshRendererPartialPathHintsPreserveExistingTrailingSlots)
{
    using namespace NLS::Engine;

    const auto firstPath = std::string("Library/Artifacts/Hero/materials/first");
    const auto secondPath = std::string("Library/Artifacts/Hero/materials/second");
    NLS::Render::Material firstMaterial;
    NLS::Render::Material secondMaterial;
    firstMaterial.path = firstPath;
    secondMaterial.path = secondPath;

    MeshRenderer renderer;
    renderer.SetMaterialAtIndex(0u, firstMaterial);
    renderer.SetMaterialAtIndex(1u, secondMaterial);

    renderer.SetMaterialPathHints({ firstPath });

    EXPECT_EQ(renderer.GetMaterialAtIndex(0u), &firstMaterial);
    EXPECT_EQ(renderer.GetMaterialAtIndex(1u), &secondMaterial)
        << "Renderer resource resolution may update a subset of material hints and must not clear already bound sibling slots.";
    const auto materialPaths = renderer.GetMaterialPaths();
    ASSERT_EQ(materialPaths.size(), 2u);
    EXPECT_EQ(materialPaths[0], firstPath);
    EXPECT_EQ(materialPaths[1], secondPath);
}

TEST(SceneObjectGraphSerializationTests, MeshRendererResolvesEquivalentCachedMaterialPathHint)
{
    using namespace NLS::Engine;

    NLS::Engine::PersistentManager::Instance().Clear();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_material_resolve_alias_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";
    NLS::Core::MaterialManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);

    NLS::Core::MaterialManager materialManager;
    const ScopedServiceOverride<NLS::Core::MaterialManager> materialManagerScope(materialManager);

    const auto libraryPath = std::string("Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    const auto absolutePath = NLS::Core::MaterialManager::ResolveResourcePath(libraryPath);

    auto* material = new NLS::Render::Material();
    material->path = absolutePath;
    materialManager.RegisterResource(absolutePath, material);

    MeshRenderer renderer;
    renderer.SetMaterialPathHints({ libraryPath });

    EXPECT_EQ(renderer.ResolveMaterialAtIndex(0u), material)
        << "A formal or preview prefab storing a Library material path must reuse the equivalent absolute-path cached material instead of staying invisible.";
    EXPECT_EQ(renderer.GetMaterialAtIndex(0u), material);

    materialManager.UnloadResources();
    NLS::Core::MaterialManager::ProvideAssetPaths({}, {});
}

TEST(SceneObjectGraphSerializationTests, MeshRendererFillWithMaterialSerializesSingleFallbackMaterialPath)
{
    NLS::Engine::MeshRenderer renderer;
    NLS::Render::Material material;
    material.path = ":Materials\\Default.mat";

    renderer.FillWithMaterial(material);

    const auto paths = renderer.GetMaterialPaths();
    ASSERT_EQ(paths.size(), 1u);
    EXPECT_EQ(paths[0], ":Materials\\Default.mat");
}

TEST(SceneObjectGraphSerializationTests, MeshRendererFallbackDoesNotOverwriteDeferredMaterialPathHints)
{
    NLS::Engine::MeshRenderer renderer;
    renderer.SetMaterialPathHints({"Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b"});

    NLS::Render::Material fallback;
    fallback.path = ":Materials\\Default.mat";
    renderer.FillEmptySlotsWithMaterial(fallback);

    const auto paths = renderer.GetMaterialPaths();
    ASSERT_EQ(paths.size(), 1u);
    EXPECT_EQ(paths[0], "Library/Artifacts/Hero/materials/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    EXPECT_EQ(renderer.GetMaterialAtIndex(0), &fallback);
}

TEST(SceneObjectGraphSerializationTests, SceneManagerTracksDirtyStateAroundSceneSaveAndLoad)
{
    NLS::Engine::SceneManager sceneManager;

    EXPECT_FALSE(sceneManager.HasUnsavedSceneChanges());

    sceneManager.MarkCurrentSceneDirty();
    EXPECT_TRUE(sceneManager.HasUnsavedSceneChanges());

    sceneManager.LoadEmptyScene();
    EXPECT_FALSE(sceneManager.HasUnsavedSceneChanges());
}

TEST(SceneObjectGraphSerializationTests, SceneManagerReportsOnlyCommittedSceneLoadsAsSuccessful)
{
    using namespace NLS::Engine;

    const auto scenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_successful_load_" + NLS::Guid::New().ToString() + ".scene");
    const auto missingPath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_missing_load_" + NLS::Guid::New().ToString() + ".scene");
    const auto failedInstantiationPath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_failed_instantiation_" + NLS::Guid::New().ToString() + ".scene");

    NLS::Engine::SceneManager sceneManager;
    size_t successfulLoadCount = 0u;
    size_t sceneLoadCount = 0u;
    const auto listener = sceneManager.SceneLoadSucceededEvent += [&successfulLoadCount]
    {
        ++successfulLoadCount;
    };
    const auto sceneLoadListener = sceneManager.SceneLoadEvent += [&sceneLoadCount]
    {
        ++sceneLoadCount;
    };

    sceneManager.LoadEmptyScene();
    EXPECT_EQ(successfulLoadCount, 1u);
    EXPECT_EQ(sceneLoadCount, 1u);

    EXPECT_FALSE(sceneManager.LoadScene(missingPath.string(), true));
    EXPECT_EQ(successfulLoadCount, 1u);
    EXPECT_EQ(sceneLoadCount, 1u);

    auto invalidDocument = MakeSimpleSceneDocument();
    const auto sceneRecord = std::find_if(
        invalidDocument.objects.begin(),
        invalidDocument.objects.end(),
        [](const ObjectRecord& record)
        {
            return record.typeName == "NLS::Engine::Scene";
        });
    ASSERT_NE(sceneRecord, invalidDocument.objects.end());
    sceneRecord->typeName = "NLS::Engine::UnknownScene";
    {
        std::ofstream output(failedInstantiationPath);
        output << ObjectGraphWriter::Write(invalidDocument);
    }
    EXPECT_FALSE(sceneManager.LoadScene(failedInstantiationPath.string(), true));
    EXPECT_EQ(successfulLoadCount, 1u);
    EXPECT_EQ(sceneLoadCount, 2u);

    {
        std::ofstream output(scenePath);
        output << ObjectGraphWriter::Write(MakeSimpleSceneDocument());
    }
    ASSERT_TRUE(sceneManager.LoadScene(scenePath.string(), true));
    EXPECT_EQ(successfulLoadCount, 2u);
    EXPECT_EQ(sceneLoadCount, 3u);

    sceneManager.SceneLoadSucceededEvent -= listener;
    sceneManager.SceneLoadEvent -= sceneLoadListener;
    std::filesystem::remove(scenePath);
    std::filesystem::remove(failedInstantiationPath);
    std::error_code cacheCleanupError;
    std::filesystem::remove_all(scenePath.parent_path() / ".nullus_scene_cache", cacheCleanupError);
}

TEST(SceneObjectGraphSerializationTests, SceneManagerDirtyMarksAdvanceRenderContentRevisionEveryTime)
{
    NLS::Engine::SceneManager sceneManager;
    auto* scene = sceneManager.GetCurrentScene();
    ASSERT_NE(scene, nullptr);

    const auto initialRevision = scene->GetRenderContentRevision();
    sceneManager.MarkCurrentSceneDirty();
    const auto firstDirtyRevision = scene->GetRenderContentRevision();
    sceneManager.MarkCurrentSceneDirty();
    const auto secondDirtyRevision = scene->GetRenderContentRevision();

    EXPECT_GT(firstDirtyRevision, initialRevision);
    EXPECT_GT(secondDirtyRevision, firstDirtyRevision);

    sceneManager.LoadEmptyScene();
    auto* reloadedScene = sceneManager.GetCurrentScene();
    ASSERT_NE(reloadedScene, nullptr);
    EXPECT_LE(reloadedScene->GetRenderContentRevision(), firstDirtyRevision);
}

TEST(SceneObjectGraphSerializationTests, SceneCollectGarbagesDoesNotAdvanceRenderRevisionWhenNothingWasCollected)
{
    NLS::Engine::Scene scene;
    scene.CreateGameObject("Stable Object");
    scene.GetFastAccessComponents();

    const auto revisionBeforeGarbageCollection = scene.GetRenderContentRevision();
    scene.CollectGarbages();

    EXPECT_EQ(scene.GetRenderContentRevision(), revisionBeforeGarbageCollection);
}

TEST(SceneObjectGraphSerializationTests, LoadEmptyLightedSceneDoesNotCreateValidationCube)
{
    const ScopedSceneObjectGraphTestDriver driverContext;

    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ShaderManager shaderManager;
    const ScopedServiceOverride<NLS::Core::MeshManager> meshManagerScope(meshManager);
    const ScopedServiceOverride<NLS::Core::MaterialManager> materialManagerScope(materialManager);
    const ScopedServiceOverride<NLS::Core::ShaderManager> shaderManagerScope(shaderManager);

    NLS::Engine::SceneManager sceneManager;
    size_t successfulLoadCount = 0u;
    const auto successfulLoadListener = sceneManager.SceneLoadSucceededEvent += [&successfulLoadCount]
    {
        ++successfulLoadCount;
    };
    sceneManager.LoadEmptyLightedScene();
    EXPECT_EQ(successfulLoadCount, 1u);
    sceneManager.SceneLoadSucceededEvent -= successfulLoadListener;

    auto* scene = sceneManager.GetCurrentScene();
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(scene->FindGameObjectByName("Validation Cube"), nullptr);

    auto* ambientActor = scene->FindGameObjectByName("Ambient Light");
    ASSERT_NE(ambientActor, nullptr);
    auto* ambientLight = ambientActor->GetComponent<NLS::Engine::LightComponent>();
    ASSERT_NE(ambientLight, nullptr);
    EXPECT_FLOAT_EQ(ambientLight->GetIntensity(), 0.1f);

    materialManager.UnloadResources();
    meshManager.UnloadResources();
}

TEST(SceneObjectGraphSerializationTests, SceneManagerSavesAndLoadsScenesThroughObjectGraphFiles)
{
    using namespace NLS::Engine;

    const auto scenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_object_graph_" + NLS::Guid::New().ToString() + ".scene");

    NLS::Engine::SceneManager sourceManager;
    auto& actor = sourceManager.GetCurrentScene()->CreateGameObject("Persisted Light", "Gameplay");
    auto* light = actor.AddComponent<LightComponent>();
    ASSERT_NE(light, nullptr);
    light->SetIntensity(6.25f);

    sourceManager.MarkCurrentSceneDirty();
    ASSERT_TRUE(sourceManager.SaveCurrentScene(scenePath.string()));
    EXPECT_FALSE(sourceManager.HasUnsavedSceneChanges());
    EXPECT_EQ(sourceManager.GetCurrentSceneSourcePath(), scenePath.string());

    const auto savedText = ReadTextFile(scenePath);
    EXPECT_NE(savedText.find("\"format\": \"Nullus.ObjectGraph.Scene\""), std::string::npos);
    EXPECT_EQ(savedText.find("SerializedSceneData"), std::string::npos);
    EXPECT_EQ(savedText.find("worldID"), std::string::npos);
    ASSERT_TRUE(NLS::Engine::ObjectGraphReader::Read(savedText).has_value());

    NLS::Engine::SceneManager loadedManager;
    ASSERT_TRUE(loadedManager.LoadScene(scenePath.string(), true));
    EXPECT_FALSE(loadedManager.HasUnsavedSceneChanges());
    EXPECT_EQ(loadedManager.GetCurrentSceneSourcePath(), scenePath.string());

    auto* loadedActor = loadedManager.GetCurrentScene()->FindGameObjectByName("Persisted Light");
    ASSERT_NE(loadedActor, nullptr);
    EXPECT_EQ(loadedActor->GetTag(), "Gameplay");

    auto* loadedLight = loadedActor->GetComponent<LightComponent>();
    ASSERT_NE(loadedLight, nullptr);
    EXPECT_FLOAT_EQ(loadedLight->GetIntensity(), 6.25f);

    std::filesystem::remove(scenePath);
}

TEST(SceneObjectGraphSerializationTests, SceneManagerRoundTripsGeneratedModelPrefabInstanceHierarchy)
{
    using namespace NLS::Engine;

    const auto scenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_generated_model_prefab_scene_" + NLS::Guid::New().ToString() + ".scene");

    NLS::Engine::PrefabArtifact artifact;
    artifact.assetId = NLS::Core::AssetId(NLS::Guid::Parse("f1010101-0101-4101-8101-010101010101"));
    artifact.generatedModelPrefab = true;
    artifact.graph.format = "Nullus.ObjectGraph.Prefab";
    artifact.graph.version = 1;
    artifact.graph.documentId = NLS::Guid::NewDeterministic("GeneratedModel.SceneRoundTrip.Document");

    const auto rootId = ObjectId(NLS::Guid::NewDeterministic("GeneratedModel.SceneRoundTrip.Root"));
    const auto childId = ObjectId(NLS::Guid::NewDeterministic("GeneratedModel.SceneRoundTrip.Child"));
    artifact.graph.root = rootId;

    ObjectRecord root;
    root.id = rootId;
    root.localIdentifierInFile = MakeLocalIdentifierInFile(rootId);
    root.typeName = "NLS::Engine::GameObject";
    root.debugName = "ImportedModelRoot";
    root.debugPath = "/ImportedModelRoot";
    root.properties.push_back({"name", PropertyValue::String("ImportedModelRoot")});
    root.properties.push_back({"tag", PropertyValue::String("Model")});
    root.properties.push_back({"components", PropertyValue::Array({})});
    root.properties.push_back({"children", PropertyValue::Array({PropertyValue::OwnedReference(childId)})});
    root.properties.push_back({"parent", PropertyValue::Null()});

    ObjectRecord child;
    child.id = childId;
    child.localIdentifierInFile = MakeLocalIdentifierInFile(childId);
    child.typeName = "NLS::Engine::GameObject";
    child.debugName = "ImportedModelMeshNode";
    child.debugPath = "/ImportedModelRoot/ImportedModelMeshNode";
    child.properties.push_back({"name", PropertyValue::String("ImportedModelMeshNode")});
    child.properties.push_back({"tag", PropertyValue::String("Model")});
    child.properties.push_back({"components", PropertyValue::Array({})});
    child.properties.push_back({"children", PropertyValue::Array({})});
    child.properties.push_back({
        "parent",
        PropertyValue::ObjectReference(
            ObjectIdentifier::LocalObject(MakeLocalIdentifierInFile(rootId)))
    });

    artifact.graph.objects.push_back(std::move(root));
    artifact.graph.objects.push_back(std::move(child));

    NLS::Engine::Scene sourceScene;
    auto instantiate = NLS::Editor::PrefabEditorWorkflow().InstantiatePrefab({
        &artifact,
        artifact.assetId,
        "prefab:ImportedModelRoot"
    }, sourceScene);
    ASSERT_EQ(instantiate.status, NLS::Editor::PrefabEditorOperationStatus::Committed);
    ASSERT_TRUE(instantiate.instance.has_value());
    ASSERT_NE(instantiate.instance->instanceRoot, nullptr);
    ASSERT_EQ(instantiate.instance->instanceRoot->GetChildren().size(), 1u);

    ASSERT_TRUE(NLS::Engine::SceneManager::SaveSceneToPath(sourceScene, scenePath.string()));

    NLS::Engine::SceneManager loadedManager;
    ASSERT_TRUE(loadedManager.LoadScene(scenePath.string(), true));

    auto* loadedRoot = loadedManager.GetCurrentScene()->FindGameObjectByName("ImportedModelRoot");
    ASSERT_NE(loadedRoot, nullptr);
    EXPECT_EQ(loadedRoot->GetChildren().size(), 1u);

    auto* loadedChild = loadedManager.GetCurrentScene()->FindGameObjectByName("ImportedModelMeshNode");
    ASSERT_NE(loadedChild, nullptr);
    EXPECT_EQ(loadedChild->GetParent(), loadedRoot);

    std::filesystem::remove(scenePath);
}

TEST(SceneObjectGraphSerializationTests, SceneDocumentCanPersistGeneratedModelPrefabRootReferenceMetadata)
{
    using namespace NLS::Engine;

    NLS::Engine::PrefabArtifact artifact;
    artifact.assetId = NLS::Core::AssetId(NLS::Guid::Parse("f5010101-0101-4101-8101-010101010101"));
    artifact.generatedModelPrefab = true;
    artifact.graph.format = "Nullus.ObjectGraph.Prefab";
    artifact.graph.version = 1;
    artifact.graph.documentId = NLS::Guid::NewDeterministic("GeneratedModel.ScenePrefabMetadata.Document");

    const auto rootId = ObjectId(NLS::Guid::NewDeterministic("GeneratedModel.ScenePrefabMetadata.Root"));
    const auto childId = ObjectId(NLS::Guid::NewDeterministic("GeneratedModel.ScenePrefabMetadata.Child"));
    artifact.graph.root = rootId;

    ObjectRecord root;
    root.id = rootId;
    root.localIdentifierInFile = MakeLocalIdentifierInFile(rootId);
    root.typeName = "NLS::Engine::GameObject";
    root.debugName = "GeneratedScenePrefabRoot";
    root.debugPath = "/GeneratedScenePrefabRoot";
    root.properties.push_back({"name", PropertyValue::String("GeneratedScenePrefabRoot")});
    root.properties.push_back({"tag", PropertyValue::String("Model")});
    root.properties.push_back({"components", PropertyValue::Array({})});
    root.properties.push_back({"children", PropertyValue::Array({PropertyValue::OwnedReference(childId)})});
    root.properties.push_back({"parent", PropertyValue::Null()});

    ObjectRecord child;
    child.id = childId;
    child.localIdentifierInFile = MakeLocalIdentifierInFile(childId);
    child.typeName = "NLS::Engine::GameObject";
    child.debugName = "GeneratedScenePrefabMeshNode";
    child.debugPath = "/GeneratedScenePrefabRoot/GeneratedScenePrefabMeshNode";
    child.properties.push_back({"name", PropertyValue::String("GeneratedScenePrefabMeshNode")});
    child.properties.push_back({"tag", PropertyValue::String("Model")});
    child.properties.push_back({"components", PropertyValue::Array({})});
    child.properties.push_back({"children", PropertyValue::Array({})});
    child.properties.push_back({
        "parent",
        PropertyValue::ObjectReference(
            ObjectIdentifier::LocalObject(MakeLocalIdentifierInFile(rootId)))
    });

    artifact.graph.objects.push_back(std::move(root));
    artifact.graph.objects.push_back(std::move(child));

    NLS::Engine::Scene sourceScene;
    auto instantiate = NLS::Editor::PrefabEditorWorkflow().InstantiatePrefab({
        &artifact,
        artifact.assetId,
        "prefab:GeneratedScenePrefabRoot"
    }, sourceScene);
    ASSERT_EQ(instantiate.status, NLS::Editor::PrefabEditorOperationStatus::Committed);
    ASSERT_TRUE(instantiate.instance.has_value());

    auto document = ObjectGraphSerializer::SerializeScene(sourceScene);
    const auto* sceneRecord = FindObjectRecord(document, document.root);
    ASSERT_NE(sceneRecord, nullptr);
    auto* rootRecord = const_cast<ObjectRecord*>(FindObjectRecord(document, sceneRecord->properties.front().value.GetArray().front().GetObjectId()));
    ASSERT_NE(rootRecord, nullptr);
    rootRecord->properties.push_back({
        "scenePrefab",
        PropertyValue::ObjectReference(
            ObjectIdentifier::Asset(
                AssetId(artifact.assetId.GetGuid()),
                MakeLocalIdentifierInFile(artifact.assetId.GetGuid(), "prefab:GeneratedScenePrefabRoot"),
                "prefab:GeneratedScenePrefabRoot"))
    });

    const auto output = ObjectGraphWriter::Write(document);
    EXPECT_NE(output.find("\"scenePrefab\""), std::string::npos);
    EXPECT_NE(output.find("\"filePath\": \"prefab:GeneratedScenePrefabRoot\""), std::string::npos);
}

TEST(SceneObjectGraphSerializationTests, SceneManagerLoadPreservesMalformedDeferredMeshReference)
{
    using namespace NLS::Engine;

    const auto scenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_deferred_mesh_" + NLS::Guid::New().ToString() + ".scene");

    PersistentManager::Instance().Clear();

    auto document = MakeSimpleSceneDocument();
    auto& gameObject = document.objects.front();
    const auto meshFilterId = ObjectId(NLS::Guid::Parse("eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"));
    auto* components = FindMutableProperty(gameObject, "components");
    ASSERT_NE(components, nullptr);
    components->value = PropertyValue::Array({
        PropertyValue::OwnedReference(meshFilterId),
        components->value.GetArray().front()
    });

    ObjectRecord meshFilter;
    meshFilter.id = meshFilterId;
    meshFilter.localIdentifierInFile = MakeLocalIdentifierInFile(meshFilterId);
    meshFilter.typeName = "NLS::Engine::MeshFilter";
    meshFilter.debugName = "MeshFilter";
    meshFilter.properties.push_back({"mesh", PropertyValue::String("legacy malformed mesh reference")});
    document.objects.insert(document.objects.begin() + 1, std::move(meshFilter));

    {
        std::ofstream output(scenePath);
        output << ObjectGraphWriter::Write(document);
    }

    NLS::Engine::SceneManager manager;
    ASSERT_TRUE(manager.LoadScene(scenePath.string(), true));

    auto* loadedObject = manager.GetCurrentScene()->FindGameObjectByName("Player");
    ASSERT_NE(loadedObject, nullptr);
    auto* loadedMeshFilter = loadedObject->GetComponent<NLS::Engine::MeshFilter>();
    ASSERT_NE(loadedMeshFilter, nullptr);
    EXPECT_TRUE(loadedMeshFilter->GetMeshReference().IsNull());

    std::filesystem::remove(scenePath);
}

TEST(SceneObjectGraphSerializationTests, SceneManagerLoadRecordsSceneLoadPerformanceStages)
{
    using namespace NLS::Base;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    const auto scenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_load_stages_" + NLS::Guid::New().ToString() + ".scene");

    {
        std::ofstream output(scenePath);
        output << ObjectGraphWriter::Write(MakeSimpleSceneDocument());
    }

    PerformanceStageStats stats;
    {
        PerformanceStageStatsCapture capture(stats);
        SceneManager manager;
        ASSERT_TRUE(manager.LoadScene(scenePath.string(), true));
    }

    const auto snapshot = stats.Snapshot();
    const auto findStage = [&snapshot](const std::string& stageName)
        -> const PerformanceStageEntry*
    {
        const auto found = std::find_if(
            snapshot.stages.begin(),
            snapshot.stages.end(),
            [&stageName](const PerformanceStageEntry& entry)
            {
                return entry.domain == PerformanceStageDomain::Unknown &&
                    entry.stageName == stageName;
            });
        return found != snapshot.stages.end() ? &*found : nullptr;
    };

    EXPECT_NE(findStage("SceneLoad.ReadSceneFile"), nullptr);
    const auto* parseStage = findStage("SceneLoad.ParseObjectGraph");
    ASSERT_NE(parseStage, nullptr);
    EXPECT_EQ(parseStage->mainThreadDuration.count(), 0u)
        << "Cache-miss object graph parsing must run on a background thread, not the main thread.";
    EXPECT_EQ(parseStage->counters.at("objectCount"), 3u);
    const auto* instantiateStage = findStage("SceneLoad.InstantiateScene");
    ASSERT_NE(instantiateStage, nullptr);
    EXPECT_EQ(instantiateStage->counters.at("objectCount"), 3u);
    EXPECT_EQ(instantiateStage->counters.at("progressCallbackEnabledCount"), 0u);
    EXPECT_EQ(instantiateStage->counters.at("documentValidationCount"), 1u);
    EXPECT_NE(findStage("SceneLoad.SceneLoadEvent"), nullptr);

    std::filesystem::remove(scenePath);
    std::filesystem::remove_all(scenePath.parent_path() / ".nullus_scene_cache");
}

TEST(SceneObjectGraphSerializationTests, SceneManagerLoadOnlyBridgesInstantiationProgressWhenRequested)
{
    using namespace NLS::Base;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    const auto scenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_load_progress_bridge_" + NLS::Guid::New().ToString() + ".scene");

    {
        std::ofstream output(scenePath);
        output << ObjectGraphWriter::Write(MakeSimpleSceneDocument());
    }

    size_t progressReportCount = 0u;
    float finalProgress = 0.0f;
    PerformanceStageStats stats;
    {
        PerformanceStageStatsCapture capture(stats);
        SceneManager manager;
        ASSERT_TRUE(manager.LoadScene(
            scenePath.string(),
            true,
            [&progressReportCount, &finalProgress](const SceneLoadProgress& progress)
            {
                ++progressReportCount;
                finalProgress = progress.normalizedProgress;
            }));
    }

    const auto snapshot = stats.Snapshot();
    const auto instantiateStage = std::find_if(
        snapshot.stages.begin(),
        snapshot.stages.end(),
        [](const PerformanceStageEntry& entry)
        {
            return entry.stageName == "SceneLoad.InstantiateScene";
        });
    ASSERT_NE(instantiateStage, snapshot.stages.end());
    EXPECT_EQ(instantiateStage->counters.at("progressCallbackEnabledCount"), 1u);
    EXPECT_GT(progressReportCount, 0u);
    EXPECT_FLOAT_EQ(finalProgress, 1.0f);

    std::filesystem::remove(scenePath);
    std::filesystem::remove_all(scenePath.parent_path() / ".nullus_scene_cache");
}

TEST(SceneObjectGraphSerializationTests, SceneBatchRegistrationRebuildsFastAccessOnce)
{
    using namespace NLS::Base;
    using namespace NLS::Engine;

    PerformanceStageStats stats;
    {
        PerformanceStageStatsCapture capture(stats);
        Scene scene;
        auto* first = new NLS::Engine::GameObject("First");
        auto* second = new NLS::Engine::GameObject("Second");
        ASSERT_TRUE(scene.AddGameObjects({first, second}));
        ASSERT_EQ(scene.GetGameObjects().size(), 2u);
    }

    const auto snapshot = stats.Snapshot();
    const auto rebuildStage = std::find_if(
        snapshot.stages.begin(),
        snapshot.stages.end(),
        [](const PerformanceStageEntry& entry)
        {
            return entry.domain == PerformanceStageDomain::Prefab &&
                entry.stageName == "SceneRebuildFastAccess";
        });
    ASSERT_NE(rebuildStage, snapshot.stages.end());
    EXPECT_EQ(rebuildStage->counters.at("rebuildCount"), 1u);
    EXPECT_EQ(rebuildStage->counters.at("trackedObjectCount"), 2u);
}

TEST(SceneObjectGraphSerializationTests, SceneManagerLoadUsesObjectGraphBinaryCacheOnWarmLoad)
{
    using namespace NLS::Base;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    const auto scenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_binary_cache_warm_" + NLS::Guid::New().ToString() + ".scene");

    {
        std::ofstream output(scenePath);
        output << ObjectGraphWriter::Write(MakeSimpleSceneDocument());
    }

    SceneManager coldManager;
    ASSERT_TRUE(coldManager.LoadScene(scenePath.string(), true));

    PerformanceStageStats warmStats;
    {
        PerformanceStageStatsCapture capture(warmStats);
        SceneManager warmManager;
        ASSERT_TRUE(warmManager.LoadScene(scenePath.string(), true));
    }

    const auto snapshot = warmStats.Snapshot();
    const auto hasStage = [&snapshot](const std::string& stageName)
    {
        return std::any_of(
            snapshot.stages.begin(),
            snapshot.stages.end(),
            [&stageName](const PerformanceStageEntry& entry)
            {
                return entry.stageName == stageName;
            });
    };

    EXPECT_TRUE(hasStage("SceneLoad.ReadObjectGraphCache"));
    EXPECT_FALSE(hasStage("SceneLoad.ParseObjectGraph"))
        << "Warm scene loads should use the binary object graph cache instead of reparsing JSON.";

    std::filesystem::remove(scenePath);
    std::filesystem::remove_all(scenePath.parent_path() / ".nullus_scene_cache");
}

TEST(SceneObjectGraphSerializationTests, SceneManagerLoadInvalidatesObjectGraphBinaryCacheWhenSceneChanges)
{
    using namespace NLS::Base;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    const auto scenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_binary_cache_stale_" + NLS::Guid::New().ToString() + ".scene");

    {
        std::ofstream output(scenePath);
        output << ObjectGraphWriter::Write(MakeSimpleSceneDocument());
    }

    SceneManager coldManager;
    ASSERT_TRUE(coldManager.LoadScene(scenePath.string(), true));

    auto updatedDocument = MakeSimpleSceneDocument();
    auto& playerRecord = updatedDocument.objects.front();
    ASSERT_EQ(playerRecord.debugName, "Player");
    auto* nameProperty = FindMutableProperty(playerRecord, "name");
    ASSERT_NE(nameProperty, nullptr);
    nameProperty->value = PropertyValue::String("Updated Player From Source");
    playerRecord.debugName = "Updated Player From Source";
    {
        std::ofstream output(scenePath, std::ios::trunc);
        output << ObjectGraphWriter::Write(updatedDocument);
    }
    std::error_code writeTimeError;
    const auto currentWriteTime = std::filesystem::last_write_time(scenePath, writeTimeError);
    ASSERT_FALSE(writeTimeError);
    std::filesystem::last_write_time(scenePath, currentWriteTime + std::chrono::seconds(2), writeTimeError);
    ASSERT_FALSE(writeTimeError);

    PerformanceStageStats staleStats;
    SceneManager staleManager;
    {
        PerformanceStageStatsCapture capture(staleStats);
        ASSERT_TRUE(staleManager.LoadScene(scenePath.string(), true));
    }

    auto* loadedObject = staleManager.GetCurrentScene()->FindGameObjectByName("Updated Player From Source");
    ASSERT_NE(loadedObject, nullptr);

    const auto snapshot = staleStats.Snapshot();
    const auto hasStage = [&snapshot](const std::string& stageName)
    {
        return std::any_of(
            snapshot.stages.begin(),
            snapshot.stages.end(),
            [&stageName](const PerformanceStageEntry& entry)
            {
                return entry.stageName == stageName;
            });
    };

    EXPECT_TRUE(hasStage("SceneLoad.ParseObjectGraph"));

    std::filesystem::remove(scenePath);
    std::filesystem::remove_all(scenePath.parent_path() / ".nullus_scene_cache");
}

TEST(SceneObjectGraphSerializationTests, SceneManagerSharedSavePathWritesStandaloneScenesWithoutMutatingCurrentScene)
{
    using namespace NLS::Engine;

    const auto scenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_shared_save_" + NLS::Guid::New().ToString() + ".scene");

    NLS::Engine::SceneManager sceneManager;
    sceneManager.GetCurrentScene()->CreateGameObject("Current Scene Object", "Editor");
    sceneManager.MarkCurrentSceneDirty();

    NLS::Engine::Scene newScene;
    newScene.CreateGameObject("Standalone Scene Object", "Asset").AddComponent<LightComponent>();

    ASSERT_TRUE(NLS::Engine::SceneManager::SaveSceneToPath(newScene, scenePath.string()));
    EXPECT_TRUE(sceneManager.HasUnsavedSceneChanges());
    EXPECT_EQ(sceneManager.GetCurrentSceneSourcePath(), "");

    const auto savedText = ReadTextFile(scenePath);
    EXPECT_NE(savedText.find("\"format\": \"Nullus.ObjectGraph.Scene\""), std::string::npos);
    EXPECT_NE(savedText.find("Standalone Scene Object"), std::string::npos);
    EXPECT_EQ(savedText.find("Current Scene Object"), std::string::npos);

    NLS::Engine::SceneManager loadedManager;
    ASSERT_TRUE(loadedManager.LoadScene(scenePath.string(), true));
    EXPECT_NE(loadedManager.GetCurrentScene()->FindGameObjectByName("Standalone Scene Object"), nullptr);
    EXPECT_EQ(loadedManager.GetCurrentScene()->FindGameObjectByName("Current Scene Object"), nullptr);

    std::filesystem::remove(scenePath);
}

TEST(SceneObjectGraphSerializationTests, SceneManagerUnloadsCurrentSceneBeforeLoadedActorsAreCreated)
{
    using namespace NLS::Engine;

    const auto scenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_scene_manager_event_order_" + NLS::Guid::New().ToString() + ".scene");

    Scene sourceScene;
    sourceScene.CreateGameObject("Loaded Actor", "Gameplay");
    const auto document = ObjectGraphSerializer::SerializeScene(sourceScene);
    std::ofstream output(scenePath);
    output << ObjectGraphWriter::Write(document);
    output.close();

    SceneManager manager;
    std::vector<std::string> events;
    auto unloadListener = manager.SceneUnloadEvent += [&events]
    {
        events.push_back("unload");
    };
    auto createdListener = GameObject::CreatedEvent += [&events](GameObject& actor)
    {
        if (actor.GetName() == "Loaded Actor")
            events.push_back("created");
    };

    ASSERT_TRUE(manager.LoadScene(scenePath.string(), true));

    GameObject::CreatedEvent -= createdListener;
    manager.SceneUnloadEvent -= unloadListener;
    std::filesystem::remove(scenePath);

    ASSERT_GE(events.size(), 2u);
    EXPECT_EQ(events[0], "unload");
    EXPECT_EQ(events[1], "created");
}

TEST(SceneObjectGraphSerializationTests, SceneManagerPlaySandboxClonesAndRestoresTheEditScene)
{
    using namespace NLS::Engine;

    SceneManager manager;
    auto* editScene = manager.GetCurrentScene();
    ASSERT_NE(editScene, nullptr);
    auto& editActor = editScene->CreateGameObject("Edit Actor", "Editor");

    manager.StoreCurrentSceneSourcePath("Assets/Scenes/PlaySandbox.scene");
    manager.MarkCurrentSceneClean();
    ASSERT_FALSE(manager.HasUnsavedSceneChanges());

    size_t activationCount = 0u;
    size_t successfulLoadCount = 0u;
    size_t unloadCount = 0u;
    const auto activationListener = manager.SceneLoadEvent += [&activationCount]
    {
        ++activationCount;
    };
    const auto successfulLoadListener = manager.SceneLoadSucceededEvent += [&successfulLoadCount]
    {
        ++successfulLoadCount;
    };
    const auto unloadListener = manager.SceneUnloadEvent += [&unloadCount]
    {
        ++unloadCount;
    };

    std::string error;
    ASSERT_TRUE(manager.BeginPlaySandbox(&error)) << error;
    ASSERT_TRUE(manager.IsPlaySandboxActive());
    auto* playScene = manager.GetCurrentScene();
    ASSERT_NE(playScene, nullptr);
    EXPECT_NE(playScene, editScene);
    EXPECT_EQ(manager.GetCurrentSceneSourcePath(), "Assets/Scenes/PlaySandbox.scene");
    EXPECT_FALSE(manager.HasUnsavedSceneChanges());

    auto* playActor = playScene->FindGameObjectByName("Edit Actor");
    ASSERT_NE(playActor, nullptr);
    EXPECT_NE(playActor, &editActor);
    playActor->SetName("Play Mutation");
    manager.MarkCurrentSceneDirty();
    EXPECT_FALSE(manager.HasUnsavedSceneChanges());

    ASSERT_TRUE(manager.DiscardPlaySandbox(&error)) << error;
    EXPECT_FALSE(manager.IsPlaySandboxActive());
    EXPECT_EQ(manager.GetCurrentScene(), editScene);
    EXPECT_EQ(editActor.GetName(), "Edit Actor");
    EXPECT_EQ(editScene->FindGameObjectByName("Play Mutation"), nullptr);
    EXPECT_EQ(manager.GetCurrentSceneSourcePath(), "Assets/Scenes/PlaySandbox.scene");
    EXPECT_FALSE(manager.HasUnsavedSceneChanges());
    EXPECT_EQ(activationCount, 2u);
    EXPECT_EQ(successfulLoadCount, 0u);
    EXPECT_EQ(unloadCount, 0u);

    manager.SceneLoadEvent -= activationListener;
    manager.SceneLoadSucceededEvent -= successfulLoadListener;
    manager.SceneUnloadEvent -= unloadListener;
}

TEST(SceneObjectGraphSerializationTests, SceneManagerPlaySandboxLoadSceneRetainsTheSuspendedEditScene)
{
    using namespace NLS::Engine;

    const auto editScenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_play_sandbox_edit_" + NLS::Guid::New().ToString() + ".scene");
    const auto replacementScenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_play_sandbox_replacement_" + NLS::Guid::New().ToString() + ".scene");
    const auto invalidReplacementScenePath =
        std::filesystem::temp_directory_path() /
        ("nullus_play_sandbox_invalid_" + NLS::Guid::New().ToString() + ".scene");

    Scene editSource;
    editSource.CreateGameObject("Edit Actor", "Editor");
    {
        std::ofstream output(editScenePath);
        output << ObjectGraphWriter::Write(ObjectGraphSerializer::SerializeScene(editSource));
    }

    Scene replacementSource;
    replacementSource.CreateGameObject("Replacement Play Actor", "Gameplay");
    {
        std::ofstream output(replacementScenePath);
        output << ObjectGraphWriter::Write(ObjectGraphSerializer::SerializeScene(replacementSource));
    }
    auto invalidReplacement = ObjectGraphSerializer::SerializeScene(replacementSource);
    const auto invalidRoot = std::find_if(
        invalidReplacement.objects.begin(),
        invalidReplacement.objects.end(),
        [&invalidReplacement](const ObjectRecord& record)
        {
            return record.id == invalidReplacement.root;
        });
    ASSERT_NE(invalidRoot, invalidReplacement.objects.end());
    invalidRoot->typeName = "NLS::Engine::UnknownPlayScene";
    {
        std::ofstream output(invalidReplacementScenePath);
        output << ObjectGraphWriter::Write(invalidReplacement);
    }

    SceneManager manager;
    ASSERT_TRUE(manager.LoadScene(editScenePath.string(), true));
    auto* editScene = manager.GetCurrentScene();
    ASSERT_NE(editScene, nullptr);
    auto* editActor = editScene->FindGameObjectByName("Edit Actor");
    ASSERT_NE(editActor, nullptr);
    const auto* editDocument = manager.GetLastLoadedSceneDocument();
    ASSERT_NE(editDocument, nullptr);
    manager.MarkCurrentSceneDirty();
    ASSERT_TRUE(manager.HasUnsavedSceneChanges());

    size_t activationCount = 0u;
    size_t successfulLoadCount = 0u;
    size_t unloadCount = 0u;
    const auto activationListener = manager.SceneLoadEvent += [&activationCount]
    {
        ++activationCount;
    };
    const auto successfulLoadListener = manager.SceneLoadSucceededEvent += [&successfulLoadCount]
    {
        ++successfulLoadCount;
    };
    const auto unloadListener = manager.SceneUnloadEvent += [&unloadCount]
    {
        ++unloadCount;
    };

    std::string error;
    ASSERT_TRUE(manager.BeginPlaySandbox(&error)) << error;
    auto* initialPlayScene = manager.GetCurrentScene();
    ASSERT_NE(initialPlayScene, nullptr);
    ASSERT_NE(initialPlayScene, editScene);

    EXPECT_FALSE(manager.LoadScene(invalidReplacementScenePath.string(), true));
    EXPECT_TRUE(manager.IsPlaySandboxActive());
    EXPECT_EQ(manager.GetCurrentScene(), initialPlayScene);
    EXPECT_EQ(editScene->FindGameObjectByName("Edit Actor"), editActor);
    EXPECT_EQ(manager.GetCurrentSceneSourcePath(), editScenePath.string());
    EXPECT_TRUE(manager.HasUnsavedSceneChanges());
    EXPECT_EQ(manager.GetLastLoadedSceneDocument(), editDocument);

    ASSERT_TRUE(manager.LoadScene(replacementScenePath.string(), true));
    ASSERT_TRUE(manager.IsPlaySandboxActive());
    EXPECT_NE(manager.GetCurrentScene(), initialPlayScene);
    EXPECT_NE(manager.GetCurrentScene(), editScene);
    EXPECT_NE(manager.GetCurrentScene()->FindGameObjectByName("Replacement Play Actor"), nullptr);
    EXPECT_EQ(editScene->FindGameObjectByName("Replacement Play Actor"), nullptr);
    EXPECT_EQ(editScene->FindGameObjectByName("Edit Actor"), editActor);
    EXPECT_EQ(manager.GetCurrentSceneSourcePath(), editScenePath.string());
    EXPECT_TRUE(manager.IsCurrentSceneLoadedFromDisk());
    EXPECT_TRUE(manager.HasUnsavedSceneChanges());
    EXPECT_EQ(manager.GetLastLoadedSceneDocument(), editDocument);

    ASSERT_TRUE(manager.DiscardPlaySandbox(&error)) << error;
    EXPECT_FALSE(manager.IsPlaySandboxActive());
    EXPECT_EQ(manager.GetCurrentScene(), editScene);
    EXPECT_EQ(manager.GetCurrentScene()->FindGameObjectByName("Edit Actor"), editActor);
    EXPECT_EQ(manager.GetCurrentSceneSourcePath(), editScenePath.string());
    EXPECT_TRUE(manager.IsCurrentSceneLoadedFromDisk());
    EXPECT_TRUE(manager.HasUnsavedSceneChanges());
    EXPECT_EQ(manager.GetLastLoadedSceneDocument(), editDocument);
    EXPECT_EQ(activationCount, 3u);
    EXPECT_EQ(successfulLoadCount, 0u);
    EXPECT_EQ(unloadCount, 0u);

    manager.SceneLoadEvent -= activationListener;
    manager.SceneLoadSucceededEvent -= successfulLoadListener;
    manager.SceneUnloadEvent -= unloadListener;
    std::filesystem::remove(editScenePath);
    std::filesystem::remove(replacementScenePath);
    std::filesystem::remove(invalidReplacementScenePath);
}

TEST(SceneObjectGraphSerializationTests, CanvasDocumentReferenceWritesStructuredDataAndMigratesLegacyPath)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    const auto documentAssetId = NLS::Core::AssetId(
        NLS::Guid::Parse("42ae0b18-ca58-46f0-8b9f-a5e653efe7f6"));
    UICanvasComponent source;
    source.SetDocumentReference(NLS::UI::UIDocumentReference(documentAssetId, "Assets/UI/Hud.ui"));

    const auto record = ObjectGraphSerializer::SerializeObjectRecord(
        source,
        ObjectId(NLS::Guid::Parse("f2c1bc0b-d452-4b40-aaba-c895c914f59e")));
    const auto* document = FindProperty(record, "document");
    ASSERT_NE(document, nullptr);
    ASSERT_EQ(document->value.GetKind(), PropertyValue::Kind::Object);
    const auto findMember = [](const auto& members, const std::string_view name) -> const PropertyValue*
    {
        const auto found = std::find_if(members.begin(), members.end(), [name](const auto& member)
        {
            return member.first == name;
        });
        return found == members.end() ? nullptr : &found->second;
    };
    const auto* assetId = findMember(document->value.GetObject(), "assetId");
    ASSERT_NE(assetId, nullptr);
    EXPECT_EQ(assetId->GetString(), documentAssetId.ToString());
    const auto* resourcePath = findMember(document->value.GetObject(), "resourcePath");
    ASSERT_NE(resourcePath, nullptr);
    EXPECT_EQ(resourcePath->GetString(), "Assets/UI/Hud.ui");
    EXPECT_EQ(FindProperty(record, "documentPath"), nullptr);

    auto legacy = MakeSimpleSceneDocument();
    const auto canvasId = ObjectId(NLS::Guid::Parse("983a0591-dab0-4ab5-8518-3fa701178b9d"));
    const auto gameObject = std::find_if(legacy.objects.begin(), legacy.objects.end(), [](const ObjectRecord& item)
    {
        return item.typeName == "NLS::Engine::GameObject";
    });
    ASSERT_NE(gameObject, legacy.objects.end());
    auto* components = FindMutableProperty(*gameObject, "components");
    ASSERT_NE(components, nullptr);
    auto componentReferences = components->value.GetArray();
    componentReferences.push_back(PropertyValue::OwnedReference(canvasId));
    components->value = PropertyValue::Array(std::move(componentReferences));

    ObjectRecord legacyCanvas;
    legacyCanvas.id = canvasId;
    legacyCanvas.localIdentifierInFile = MakeLocalIdentifierInFile(canvasId);
    legacyCanvas.typeName = NLS_TYPEOF(UICanvasComponent).GetName();
    legacyCanvas.debugName = "Canvas";
    legacyCanvas.properties.push_back({"documentPath", PropertyValue::String("Assets/UI/LegacyHud.ui")});
    legacy.objects.push_back(std::move(legacyCanvas));

    auto loaded = ObjectGraphInstantiator::InstantiateScene(legacy);
    ASSERT_NE(loaded, nullptr);
    auto* loadedOwner = loaded->FindGameObjectByName("Player");
    ASSERT_NE(loadedOwner, nullptr);
    auto* loadedCanvas = loadedOwner->GetComponent<UICanvasComponent>();
    ASSERT_NE(loadedCanvas, nullptr);
    EXPECT_FALSE(loadedCanvas->GetDocumentReference().GetAssetId().IsValid());
    EXPECT_EQ(loadedCanvas->GetDocumentReference().GetResourcePath(), "Assets/UI/LegacyHud.ui");

    const auto rewritten = ObjectGraphSerializer::SerializeScene(*loaded);
    const auto rewrittenCanvas = std::find_if(rewritten.objects.begin(), rewritten.objects.end(), [](const ObjectRecord& item)
    {
        return item.typeName == NLS_TYPEOF(UICanvasComponent).GetName();
    });
    ASSERT_NE(rewrittenCanvas, rewritten.objects.end());
    EXPECT_NE(FindProperty(*rewrittenCanvas, "document"), nullptr);
    EXPECT_EQ(FindProperty(*rewrittenCanvas, "documentPath"), nullptr);
}
