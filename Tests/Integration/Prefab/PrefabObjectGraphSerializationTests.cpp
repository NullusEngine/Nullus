#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <vector>

#include "Components/LightComponent.h"
#include "Components/MeshRenderer.h"
#include "Components/MeshFilter.h"
#include "Components/TransformComponent.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/MeshManager.h"
#include "Core/ServiceLocator.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Engine/Assets/PrefabSceneExpansion.h"
#include "GameObject.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "SceneSystem/Scene.h"
#include "Serialize/ObjectGraphInstantiator.h"
#include "Serialize/ObjectGraphArtifact.h"
#include "Serialize/ObjectGraphBinaryCache.h"
#include "Serialize/ObjectGraphReader.h"
#include "Serialize/ObjectGraphSerializer.h"
#include "Serialize/ObjectGraphWriter.h"
#include "Serialize/PrefabDocument.h"

namespace
{
struct ComponentAddedOwnerState
{
    bool observed = false;
    bool observedActive = true;
    std::string observedName;
    std::string observedTag;
    std::string observedSourceObjectKey;
};

std::string ReadTextFile(const std::filesystem::path& path)
{
    std::ifstream file(path);
    std::ostringstream stream;
    stream << file.rdbuf();
    auto text = stream.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

const NLS::Engine::PropertyRecord* FindProperty(
    const NLS::Engine::ObjectRecord& record,
    const char* name)
{
    for (const auto& property : record.properties)
    {
        if (property.name == name)
            return &property;
    }
    return nullptr;
}

NLS::Engine::ObjectRecord* FindRecord(
    NLS::Engine::ObjectGraphDocument& document,
    NLS::Engine::ObjectId id)
{
    for (auto& record : document.objects)
    {
        if (record.id == id)
            return &record;
    }
    return nullptr;
}

bool ContainsDiagnostic(
    const NLS::Engine::SerializationDiagnosticList& diagnostics,
    NLS::Engine::SerializationDiagnosticCode code)
{
    for (const auto& diagnostic : diagnostics.GetItems())
    {
        if (diagnostic.GetCode() == code)
            return true;
    }
    return false;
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
}

TEST(PrefabObjectGraphSerializationTests, PrefabDocumentSavesAndLoadsGameObjectRoot)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    GameObject prefabRoot("Lamp", "Prop");
    prefabRoot.AddComponent<LightComponent>()->SetIntensity(2.0f);

    const auto prefab = ObjectGraphSerializer::SerializePrefab(prefabRoot);
    const auto text = ObjectGraphWriter::Write(prefab.graph);
    const auto loaded = ObjectGraphReader::Read(text);

    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->format, "Nullus.ObjectGraph.Prefab");
    ASSERT_FALSE(loaded->Validate().HasErrors());

    const auto* root = FindRecord(const_cast<ObjectGraphDocument&>(*loaded), loaded->root);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->typeName, "NLS::Engine::GameObject");
    ASSERT_NE(FindProperty(*root, "components"), nullptr);
}

TEST(PrefabObjectGraphSerializationTests, NestedPrefabExpansionUsesAddedCorrespondenceAfterSceneObjectRename)
{
    using namespace NLS::Engine;

    const auto sceneRootId = ObjectId(NLS::Guid::NewDeterministic("NestedExpansion.Scene"));
    const auto instanceRootId = ObjectId(NLS::Guid::NewDeterministic("NestedExpansion.InstanceRoot"));
    const auto sceneAddedId = ObjectId(NLS::Guid::NewDeterministic("NestedExpansion.SceneAdded"));
    const auto sourceRootId = ObjectId(NLS::Guid::NewDeterministic("NestedExpansion.SourceRoot"));
    const auto sourceAddedId = ObjectId(NLS::Guid::NewDeterministic("NestedExpansion.SourceAdded"));
    const auto prefabAssetId = AssetId(NLS::Guid::Parse("c1010101-0101-4101-8101-010101010101"));
    const auto prefabReference = ObjectIdentifier::Asset(
        prefabAssetId,
        MakeLocalIdentifierInFile(prefabAssetId.GetGuid(), "prefab:Nested"),
        "prefab:Nested");

    ObjectGraphDocument scene;
    scene.format = "Nullus.ObjectGraph.Scene";
    scene.documentId = NLS::Guid::NewDeterministic("NestedExpansion.SceneDocument");
    scene.root = sceneRootId;
    scene.objects.push_back({
        sceneRootId,
        "NLS::Engine::Scene",
        "Scene",
        {},
        ObjectRecordState::Alive,
        {{"gameObjects", PropertyValue::Array({PropertyValue::OwnedReference(instanceRootId)})}},
        MakeLocalIdentifierInFile(sceneRootId)});
    scene.objects.push_back({
        instanceRootId,
        "NLS::Engine::GameObject",
        "InstanceRoot",
        {},
        ObjectRecordState::Stripped,
        {
            {"name", PropertyValue::String("InstanceRoot")},
            {"children", PropertyValue::Array({PropertyValue::OwnedReference(sceneAddedId)})},
            {"components", PropertyValue::Array({})},
            {"parent", PropertyValue::Null()}
        },
        MakeLocalIdentifierInFile(instanceRootId)});
    scene.objects.push_back({
        sceneAddedId,
        "NLS::Engine::GameObject",
        "RenamedSceneObject",
        {},
        ObjectRecordState::Stripped,
        {
            {"name", PropertyValue::String("RenamedSceneObject")},
            {"children", PropertyValue::Array({})},
            {"components", PropertyValue::Array({})},
            {"parent", PropertyValue::ObjectReference(ObjectIdentifier::LocalObject(
                MakeLocalIdentifierInFile(instanceRootId)))}
        },
        MakeLocalIdentifierInFile(sceneAddedId)});

    ObjectGraphDocument source;
    source.format = "Nullus.ObjectGraph.Prefab";
    source.documentId = NLS::Guid::NewDeterministic("NestedExpansion.PrefabDocument");
    source.root = sourceRootId;
    source.objects.push_back({
        sourceRootId,
        "NLS::Engine::GameObject",
        "SourceRoot",
        {},
        ObjectRecordState::Alive,
        {
            {"name", PropertyValue::String("SourceRoot")},
            {"children", PropertyValue::Array({})},
            {"components", PropertyValue::Array({})},
            {"parent", PropertyValue::Null()}
        },
        MakeLocalIdentifierInFile(sourceRootId)});

    PrefabInstanceRecord instance;
    instance.instanceRoot = instanceRootId;
    instance.sourcePrefab = prefabReference;
    instance.correspondence.push_back({sourceRootId, instanceRootId});
    instance.addedObjects.push_back({
        sourceAddedId,
        "NLS::Engine::GameObject",
        "OriginalAddedName",
        {},
        ObjectRecordState::Alive,
        {
            {"name", PropertyValue::String("OriginalAddedName")},
            {"children", PropertyValue::Array({})},
            {"components", PropertyValue::Array({})},
            {"parent", PropertyValue::ObjectReference(ObjectIdentifier::LocalObject(
                MakeLocalIdentifierInFile(sourceRootId)))}
        },
        MakeLocalIdentifierInFile(sourceAddedId)});
    instance.addedCorrespondence.push_back({sourceAddedId, sceneAddedId});
    instance.modifications.push_back(PatchOperation::InsertOwned(
        sourceRootId,
        "children",
        sourceAddedId,
        0u));
    scene.prefabInstances.push_back(std::move(instance));

    std::string error;
    for (const auto& diagnostic : scene.Validate().GetItems())
        error += diagnostic.GetMessage() + " ";
    ASSERT_TRUE(ExpandPrefabInstances(
        scene,
        [&](const ObjectIdentifier& reference, std::string&) -> std::optional<ObjectGraphDocument>
        {
            if (reference == prefabReference)
                return source;
            return std::nullopt;
        },
        error)) << error;

    const auto* expandedRoot = FindRecord(scene, instanceRootId);
    const auto* expandedAdded = FindRecord(scene, sceneAddedId);
    ASSERT_NE(expandedRoot, nullptr);
    ASSERT_NE(expandedAdded, nullptr);
    EXPECT_EQ(expandedAdded->state, ObjectRecordState::Alive);
    ASSERT_NE(FindProperty(*expandedAdded, "name"), nullptr);
    EXPECT_EQ(FindProperty(*expandedAdded, "name")->value.GetString(), "OriginalAddedName");
    const auto* children = FindProperty(*expandedRoot, "children");
    ASSERT_NE(children, nullptr);
    ASSERT_EQ(children->value.GetArray().size(), 1u);
    EXPECT_EQ(children->value.GetArray()[0].GetObjectId(), sceneAddedId);
    EXPECT_TRUE(scene.prefabInstances.empty());
}

TEST(PrefabObjectGraphSerializationTests, NestedPrefabExpansionRemapsExplicitLocalObjectReferences)
{
    using namespace NLS::Engine;

    const auto sceneRootId = ObjectId(NLS::Guid::NewDeterministic("ExplicitFileIds.Scene"));
    const auto instanceRootId = ObjectId(NLS::Guid::NewDeterministic("ExplicitFileIds.InstanceRoot"));
    const auto instanceChildId = ObjectId(NLS::Guid::NewDeterministic("ExplicitFileIds.InstanceChild"));
    const auto sourceRootId = ObjectId(NLS::Guid::NewDeterministic("ExplicitFileIds.SourceRoot"));
    const auto sourceChildId = ObjectId(NLS::Guid::NewDeterministic("ExplicitFileIds.SourceChild"));
    const auto prefabAssetId = AssetId(NLS::Guid::Parse("c3030303-0303-4303-8303-030303030303"));
    const auto prefabReference = ObjectIdentifier::Asset(
        prefabAssetId,
        MakeLocalIdentifierInFile(prefabAssetId.GetGuid(), "prefab:ExplicitFileIds"),
        "prefab:ExplicitFileIds");

    ObjectGraphDocument scene;
    scene.format = "Nullus.ObjectGraph.Scene";
    scene.documentId = NLS::Guid::NewDeterministic("ExplicitFileIds.SceneDocument");
    scene.root = sceneRootId;
    scene.objects.push_back({
        sceneRootId,
        "NLS::Engine::Scene",
        "Scene",
        {},
        ObjectRecordState::Alive,
        { {"gameObjects", PropertyValue::Array({PropertyValue::OwnedReference(instanceRootId)})} },
        2000});
    scene.objects.push_back({
        instanceRootId,
        "NLS::Engine::GameObject",
        "InstanceRoot",
        {},
        ObjectRecordState::Stripped,
        {
            {"name", PropertyValue::String("InstanceRoot")},
            {"children", PropertyValue::Array({PropertyValue::OwnedReference(instanceChildId)})},
            {"components", PropertyValue::Array({})},
            {"parent", PropertyValue::Null()}
        },
        2001});
    scene.objects.push_back({
        instanceChildId,
        "NLS::Engine::GameObject",
        "InstanceChild",
        {},
        ObjectRecordState::Stripped,
        {
            {"name", PropertyValue::String("InstanceChild")},
            {"children", PropertyValue::Array({})},
            {"components", PropertyValue::Array({})},
            {"parent", PropertyValue::ObjectReference(ObjectIdentifier::LocalObject(2001))}
        },
        2002});

    ObjectGraphDocument source;
    source.format = "Nullus.ObjectGraph.Prefab";
    source.documentId = NLS::Guid::NewDeterministic("ExplicitFileIds.PrefabDocument");
    source.root = sourceRootId;
    source.objects.push_back({
        sourceRootId,
        "NLS::Engine::GameObject",
        "SourceRoot",
        {},
        ObjectRecordState::Alive,
        {
            {"name", PropertyValue::String("SourceRoot")},
            {"children", PropertyValue::Array({PropertyValue::OwnedReference(sourceChildId)})},
            {"components", PropertyValue::Array({})},
            {"parent", PropertyValue::Null()}
        },
        1001});
    source.objects.push_back({
        sourceChildId,
        "NLS::Engine::GameObject",
        "SourceChild",
        {},
        ObjectRecordState::Alive,
        {
            {"name", PropertyValue::String("SourceChild")},
            {"children", PropertyValue::Array({})},
            {"components", PropertyValue::Array({})},
            {"parent", PropertyValue::ObjectReference(ObjectIdentifier::LocalObject(1001))}
        },
        1002});

    PrefabInstanceRecord instance;
    instance.instanceRoot = instanceRootId;
    instance.sourcePrefab = prefabReference;
    instance.correspondence = {
        {sourceRootId, instanceRootId},
        {sourceChildId, instanceChildId}
    };
    scene.prefabInstances.push_back(std::move(instance));

    std::string error;
    ASSERT_TRUE(ExpandPrefabInstances(
        scene,
        [&](const ObjectIdentifier& reference, std::string&) -> std::optional<ObjectGraphDocument>
        {
            if (reference == prefabReference)
                return source;
            return std::nullopt;
        },
        error)) << error;

    const auto* expandedChild = FindRecord(scene, instanceChildId);
    ASSERT_NE(expandedChild, nullptr);
    const auto* parent = FindProperty(*expandedChild, "parent");
    ASSERT_NE(parent, nullptr);
    ASSERT_EQ(parent->value.GetKind(), PropertyValue::Kind::ObjectReference);
    EXPECT_EQ(parent->value.GetObjectReference().localIdentifierInFile, 2001);
    EXPECT_TRUE(scene.prefabInstances.empty());
    ASSERT_FALSE(scene.Validate().HasErrors());
}

TEST(PrefabObjectGraphSerializationTests, RemovedPrefabCorrespondenceReportsHistoricalReference)
{
    using namespace NLS::Engine;

    const auto sceneRootId = ObjectId(NLS::Guid::NewDeterministic("HistoricalPrefab.SceneRoot"));
    const auto removedObjectId = ObjectId(NLS::Guid::NewDeterministic("HistoricalPrefab.RemovedObject"));
    const auto sourceObjectId = ObjectId(NLS::Guid::NewDeterministic("HistoricalPrefab.SourceObject"));
    const auto prefabAssetId = AssetId(NLS::Guid::Parse("c2020202-0202-4202-8202-020202020202"));

    ObjectGraphDocument document;
    document.format = "Nullus.ObjectGraph.Scene";
    document.documentId = NLS::Guid::NewDeterministic("HistoricalPrefab.SceneDocument");
    document.root = sceneRootId;
    document.objects.push_back({
        sceneRootId,
        "NLS::Engine::Scene",
        "Scene",
        {},
        ObjectRecordState::Alive,
        {{"gameObjects", PropertyValue::Array({})}},
        MakeLocalIdentifierInFile(sceneRootId)});
    auto removed = ObjectRecord{
        removedObjectId,
        "NLS::Engine::GameObject",
        "RemovedObject",
        {},
        ObjectRecordState::Removed,
        {},
        MakeLocalIdentifierInFile(removedObjectId)};
    document.objects.push_back(std::move(removed));

    PrefabInstanceRecord instance;
    instance.instanceRoot = sceneRootId;
    instance.sourcePrefab = ObjectIdentifier::Asset(
        prefabAssetId,
        MakeLocalIdentifierInFile(prefabAssetId.GetGuid(), "prefab:Historical"),
        "prefab:Historical");
    instance.correspondence.push_back({sourceObjectId, removedObjectId});
    document.prefabInstances.push_back(std::move(instance));
    document.overrides.push_back(PatchOperation::ReplaceProperty(
        removedObjectId,
        "name",
        PropertyValue::String("HistoricalOverride")));

    const auto diagnostics = document.Validate();

    EXPECT_TRUE(diagnostics.HasErrors());
    EXPECT_TRUE(ContainsDiagnostic(diagnostics, SerializationDiagnosticCode::HistoricalReference));
}

TEST(PrefabObjectGraphSerializationTests, PrefabObjectGraphMatchesGoldenOutput)
{
    NLS::Engine::GameObject prefabRoot("Lamp", "Prop");
    prefabRoot.AddComponent<NLS::Engine::LightComponent>()->SetIntensity(2.0f);

    const auto prefab = NLS::Engine::ObjectGraphSerializer::SerializePrefab(prefabRoot);
    const auto output = NLS::Engine::ObjectGraphWriter::Write(prefab.graph);
    const auto goldenPath = std::filesystem::path(NLS_ROOT_DIR) / "Tests/Fixtures/ObjectGraph/simple_prefab.objectgraph.json";

    EXPECT_EQ(output, ReadTextFile(goldenPath));
}

TEST(PrefabObjectGraphSerializationTests, ConstrainProportionsScaleSurvivesPrefabRoundTrip)
{
    using namespace NLS::Engine;

    GameObject prefabRoot("Proportional", "Prop");
    prefabRoot.GetTransform()->SetLocalScale({2.0f, 4.0f, 6.0f});
    prefabRoot.GetTransform()->SetConstrainProportionsScale(true);

    const auto prefab = ObjectGraphSerializer::SerializePrefab(prefabRoot);
    Scene scene;
    const auto result = ObjectGraphInstantiator::InstantiatePrefab(prefab, scene);

    ASSERT_NE(result.root, nullptr);
    ASSERT_NE(result.root->GetTransform(), nullptr);
    EXPECT_TRUE(result.root->GetTransform()->GetConstrainProportionsScale());
    EXPECT_EQ(result.root->GetTransform()->GetLocalScale(), (NLS::Maths::Vector3{2.0f, 4.0f, 6.0f}));
}

TEST(PrefabObjectGraphSerializationTests, OldGraphsWithoutTheScaleConstraintDefaultToUnconstrained)
{
    using namespace NLS::Engine;

    // A v2 graph written before the constraint existed simply has no such property; loading it
    // must leave the transform at the constructor's unconstrained default.
    GameObject prefabRoot("Legacy", "Prop");
    auto prefab = ObjectGraphSerializer::SerializePrefab(prefabRoot);
    for (auto& object : prefab.graph.objects)
    {
        if (object.typeName != NLS::Engine::TransformComponent::StaticMetaTypeName())
            continue;
        std::erase_if(object.properties, [](const PropertyRecord& property)
        {
            return property.name == "constrainProportionsScale";
        });
    }
    Scene scene;
    const auto result = ObjectGraphInstantiator::InstantiatePrefab(prefab, scene);
    ASSERT_NE(result.root, nullptr);
    ASSERT_NE(result.root->GetTransform(), nullptr);
    EXPECT_FALSE(result.root->GetTransform()->GetConstrainProportionsScale());
}

TEST(PrefabObjectGraphSerializationTests, CompactPrefabObjectGraphRoundTripsWithoutPrettyWhitespace)
{
    NLS::Engine::GameObject prefabRoot("Lamp", "Prop");
    prefabRoot.AddComponent<NLS::Engine::LightComponent>()->SetIntensity(2.0f);

    const auto prefab = NLS::Engine::ObjectGraphSerializer::SerializePrefab(prefabRoot);
    const auto pretty = NLS::Engine::ObjectGraphWriter::Write(prefab.graph);
    const auto compact = NLS::Engine::ObjectGraphWriter::WriteCompact(prefab.graph);

    EXPECT_LT(compact.size(), pretty.size());
    EXPECT_EQ(compact.find("\n    "), std::string::npos);

    const auto loaded = NLS::Engine::ObjectGraphReader::Read(compact);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->root, prefab.graph.root);
    EXPECT_EQ(loaded->objects.size(), prefab.graph.objects.size());
}

TEST(PrefabObjectGraphSerializationTests, BinaryCachePrefabObjectGraphRoundTrips)
{
    NLS::Engine::GameObject prefabRoot("BinaryLamp", "Prop");
    prefabRoot.AddComponent<NLS::Engine::LightComponent>()->SetIntensity(3.0f);

    auto prefab = NLS::Engine::ObjectGraphSerializer::SerializePrefab(prefabRoot);
    for (size_t index = 0u; index < prefab.graph.objects.size(); ++index)
        prefab.graph.objects[index].localIdentifierInFile = 4000 + static_cast<int64_t>(index);
    prefab.graph.objects.front().properties.push_back({
        "self",
        NLS::Engine::PropertyValue::ObjectReference(
            NLS::Engine::ObjectIdentifier::LocalObject(4000))});
    prefab.graph.basePrefab = NLS::Engine::ObjectIdentifier::Asset(
        NLS::Engine::AssetId(NLS::Guid::Parse("34343434-3434-4434-8434-343434343434")),
        NLS::Engine::MakeLocalIdentifierInFile(
            NLS::Guid::Parse("34343434-3434-4434-8434-343434343434"),
            "Assets/Prefabs/BinaryBase.prefab"),
        "Assets/Prefabs/BinaryBase.prefab");
    prefab.graph.overrides.push_back(NLS::Engine::PatchOperation::ReplaceProperty(
        prefab.graph.root,
        "name",
        NLS::Engine::PropertyValue::String("BinaryVariant")));
    const auto addedObjectId = NLS::Engine::ObjectId(
        NLS::Guid::NewDeterministic("BinaryCache.AddedObject"));
    NLS::Engine::ObjectRecord addedObject;
    addedObject.id = addedObjectId;
    addedObject.localIdentifierInFile = 4999;
    addedObject.typeName = "NLS::Engine::GameObject";
    addedObject.debugName = "BinaryAddedObject";
    NLS::Engine::PrefabInstanceRecord instance;
    instance.instanceRoot = prefab.graph.root;
    instance.sourcePrefab = NLS::Engine::ObjectIdentifier::Asset(
        NLS::Engine::AssetId(NLS::Guid::Parse("35353535-3535-4535-8535-353535353535")),
        NLS::Engine::MakeLocalIdentifierInFile(
            NLS::Guid::Parse("35353535-3535-4535-8535-353535353535"),
            "prefab:BinarySource"),
        "prefab:BinarySource");
    instance.addedObjects.push_back(addedObject);
    instance.addedCorrespondence.push_back({addedObjectId, prefab.graph.root});
    prefab.graph.prefabInstances.push_back(std::move(instance));

    const auto bytes = NLS::Engine::ObjectGraphBinaryCache::Write(prefab.graph);
    ASSERT_FALSE(bytes.empty());

    const auto decoded = NLS::Engine::ObjectGraphBinaryCache::Read(bytes.data(), bytes.size());
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(
        NLS::Engine::ObjectGraphWriter::WriteCompact(*decoded),
        NLS::Engine::ObjectGraphWriter::WriteCompact(prefab.graph));
}

TEST(PrefabObjectGraphSerializationTests, BinaryCacheRejectsMalformedData)
{
    const std::vector<uint8_t> invalidMagic = {'N', 'O', 'P', 'E'};
    EXPECT_FALSE(NLS::Engine::ObjectGraphBinaryCache::Read(
        invalidMagic.data(),
        invalidMagic.size()).has_value());

    NLS::Engine::GameObject prefabRoot("BinaryLamp", "Prop");
    const auto prefab = NLS::Engine::ObjectGraphSerializer::SerializePrefab(prefabRoot);
    auto bytes = NLS::Engine::ObjectGraphBinaryCache::Write(prefab.graph);
    ASSERT_GT(bytes.size(), 8u);
    bytes.resize(bytes.size() - 3u);

    EXPECT_FALSE(NLS::Engine::ObjectGraphBinaryCache::Read(
        bytes.data(),
        bytes.size()).has_value());
}

TEST(PrefabObjectGraphSerializationTests, SerializedFileIndexReadsPrefabRecordsWithoutAnInlineIndex)
{
    using namespace NLS;
    Engine::GameObject root("IndexedLamp", "Prop");
    root.AddComponent<Engine::LightComponent>()->SetIntensity(2.0f);
    const auto prefab = Engine::ObjectGraphSerializer::SerializePrefab(root);
    const auto& graph = prefab.graph;
    ASSERT_GE(graph.objects.size(), 2u);
    ASSERT_FALSE(graph.basePrefab);

    Core::ArtifactPayload artifact;
    artifact.artifactType = Core::ArtifactType::Prefab;
    std::string error;
    ASSERT_TRUE(Engine::WriteObjectGraphArtifact(graph, artifact, error)) << error;
    ASSERT_EQ(artifact.objects.size(), graph.objects.size());
    EXPECT_EQ(artifact.payload, Engine::ObjectGraphBinaryCache::Write(graph));
    constexpr size_t fixedHeaderBytes = 4u + 4u + 4u + 4u + 16u + 16u + 1u;
    EXPECT_EQ(artifact.objects.front().byteStart, fixedHeaderBytes + graph.format.size() + sizeof(uint32_t));

    Core::SerializedFileMetadata metadata;
    metadata.artifactType = artifact.artifactType;
    metadata.schemaName = "prefab";
    metadata.types.push_back({artifact.artifactType, metadata.schemaName, 1u, {}, {}});
    metadata.types.insert(metadata.types.end(), artifact.objectTypes.begin(), artifact.objectTypes.end());
    metadata.objects = artifact.objects;
    const auto bytes = Core::WriteSerializedFile(metadata, artifact.payload);
    ASSERT_FALSE(bytes.empty());
    const auto path = std::filesystem::temp_directory_path() / ("indexed-prefab-" + Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path file;
        ~Cleanup()
        {
            std::error_code ignored;
            std::filesystem::remove(file, ignored);
        }
    } cleanup{path};
    {
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(output.good());
    }
    Core::SerializedFileFileStream stream(path);
    ASSERT_TRUE(stream.IsOpen());
    for (const auto& expected : graph.objects)
    {
        const auto range = stream.ReadObject(artifact.artifactType, 1u, expected.localIdentifierInFile);
        ASSERT_TRUE(range);
        const auto record = Engine::ObjectGraphBinaryCache::ReadRecord(*range);
        ASSERT_TRUE(record);
        EXPECT_EQ(record->id, expected.id);
        EXPECT_EQ(record->localIdentifierInFile, expected.localIdentifierInFile);
        EXPECT_EQ(record->typeName, expected.typeName);
        EXPECT_EQ(record->debugName, expected.debugName);
        EXPECT_EQ(record->properties.size(), expected.properties.size());
    }
    EXPECT_FALSE(stream.ReadObject(artifact.artifactType, 1u, 0));
}

TEST(PrefabObjectGraphSerializationTests, LegacyV3IndexIsValidatedAndRemovedOnRewrite)
{
    using namespace NLS;
    Engine::GameObject root("LegacyLamp", "Prop");
    root.AddComponent<Engine::LightComponent>()->SetIntensity(3.0f);
    const auto prefab = Engine::ObjectGraphSerializer::SerializePrefab(root);
    std::vector<Core::SerializedObjectInfo> objects;
    const auto current = Engine::ObjectGraphBinaryCache::Write(prefab.graph, &objects);
    ASSERT_EQ(objects.size(), prefab.graph.objects.size());
    ASSERT_FALSE(objects.empty());
    ASSERT_GT(current.size(), 8u);
    ASSERT_EQ(current[4], 2u);

    const auto indexStart = objects.front().byteStart - sizeof(uint32_t);
    ASSERT_LT(indexStart, current.size());
    const auto indexSize = sizeof(uint32_t) + 28u * objects.size();
    Core::BinaryBufferWriter legacy;
    legacy.WriteBytes(current.data(), indexStart);
    legacy.bytes[4] = 3u;
    legacy.WriteU32(static_cast<uint32_t>(objects.size()));
    for (size_t i = 0; i < objects.size(); ++i)
    {
        const auto id = prefab.graph.objects[i].id.GetGuid().GetBytes();
        legacy.WriteBytes(id.data(), id.size());
        legacy.WriteU64(objects[i].byteStart + indexSize);
        legacy.WriteU32(static_cast<uint32_t>(objects[i].byteSize));
    }
    ASSERT_EQ(legacy.bytes.size(), indexStart + indexSize);
    legacy.WriteBytes(current.data() + indexStart, current.size() - indexStart);

    const auto decoded = Engine::ReadObjectGraphArtifact(legacy.bytes);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(Engine::ObjectGraphWriter::WriteCompact(*decoded), Engine::ObjectGraphWriter::WriteCompact(prefab.graph));
    EXPECT_EQ(Engine::ObjectGraphBinaryCache::Write(*decoded), current);
    for (const auto field : {0u, 4u, 20u, 28u})
    {
        auto malformed = legacy.bytes;
        malformed[indexStart + field] ^= 1u;
        EXPECT_FALSE(Engine::ObjectGraphBinaryCache::Read(malformed)) << field;
    }
    EXPECT_FALSE(Engine::ObjectGraphBinaryCache::Read(legacy.bytes.data(), indexStart + indexSize - 1u));
}

TEST(PrefabObjectGraphSerializationTests, BinaryCacheRejectsImpossibleVectorCountWithoutThrowing)
{
    NLS::Engine::GameObject prefabRoot("BinaryLamp", "Prop");
    const auto prefab = NLS::Engine::ObjectGraphSerializer::SerializePrefab(prefabRoot);
    auto bytes = NLS::Engine::ObjectGraphBinaryCache::Write(prefab.graph);
    ASSERT_GT(bytes.size(), 64u);

    auto readU32 = [&bytes](const size_t offset)
    {
        return static_cast<uint32_t>(bytes[offset]) |
            (static_cast<uint32_t>(bytes[offset + 1u]) << 8u) |
            (static_cast<uint32_t>(bytes[offset + 2u]) << 16u) |
            (static_cast<uint32_t>(bytes[offset + 3u]) << 24u);
    };

    constexpr size_t magicSize = 4u;
    constexpr size_t cacheVersionSize = 4u;
    constexpr size_t stringLengthSize = 4u;
    constexpr size_t documentVersionSize = 4u;
    constexpr size_t guidSize = 16u;
    constexpr size_t boolSize = 1u;
    const auto formatLengthOffset = magicSize + cacheVersionSize;
    const auto formatLength = readU32(formatLengthOffset);
    const auto objectCountOffset =
        formatLengthOffset +
        stringLengthSize +
        formatLength +
        documentVersionSize +
        guidSize +
        guidSize +
        boolSize;
    ASSERT_LE(objectCountOffset + 4u, bytes.size());

    bytes[objectCountOffset] = 0xffu;
    bytes[objectCountOffset + 1u] = 0xffu;
    bytes[objectCountOffset + 2u] = 0xffu;
    bytes[objectCountOffset + 3u] = 0xffu;

    std::optional<NLS::Engine::ObjectGraphDocument> decoded;
    EXPECT_NO_THROW(decoded = NLS::Engine::ObjectGraphBinaryCache::Read(bytes));
    EXPECT_FALSE(decoded.has_value());
}

TEST(PrefabObjectGraphSerializationTests, PrefabInstantiatesWithNewObjectIdsAndSourceToInstanceMapping)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    GameObject prefabRoot("Lamp", "Prop");
    prefabRoot.AddComponent<LightComponent>()->SetIntensity(4.0f);

    const auto prefab = ObjectGraphSerializer::SerializePrefab(prefabRoot);
    Scene scene;
    const auto result = ObjectGraphInstantiator::InstantiatePrefab(prefab, scene);

    ASSERT_NE(result.root, nullptr);
    EXPECT_EQ(result.root->GetName(), "Lamp");
    EXPECT_EQ(result.root->GetTag(), "Prop");
    ASSERT_EQ(scene.GetGameObjects().size(), 1u);
    EXPECT_EQ(scene.GetGameObjects()[0], result.root);

    ASSERT_GE(result.sourceToInstance.size(), 2u);
    for (const auto& mapping : result.sourceToInstance)
    {
        EXPECT_TRUE(mapping.first.IsValid());
        EXPECT_TRUE(mapping.second.IsValid());
        EXPECT_NE(mapping.first, mapping.second);
    }

    auto* light = result.root->GetComponent<LightComponent>();
    ASSERT_NE(light, nullptr);
    EXPECT_EQ(light->gameobject(), result.root);
    EXPECT_FLOAT_EQ(light->GetIntensity(), 4.0f);
}

TEST(PrefabObjectGraphSerializationTests, PrefabOverridesReplaceInsertRemoveAndMoveOwnedObjects)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    GameObject prefabRoot("Base", "Prop");
    prefabRoot.AddComponent<LightComponent>()->SetIntensity(1.0f);

    auto prefab = ObjectGraphSerializer::SerializePrefab(prefabRoot);
    auto* rootRecord = FindRecord(prefab.graph, prefab.graph.root);
    ASSERT_NE(rootRecord, nullptr);
    const auto* componentsProperty = FindProperty(*rootRecord, "components");
    ASSERT_NE(componentsProperty, nullptr);
    ASSERT_EQ(componentsProperty->value.GetKind(), PropertyValue::Kind::Array);
    ASSERT_EQ(componentsProperty->value.GetArray().size(), 2u);

    const auto transformSourceId = componentsProperty->value.GetArray()[0].GetObjectId();
    const auto lightSourceId = componentsProperty->value.GetArray()[1].GetObjectId();
    const auto insertedLightId = ObjectId(NLS::Guid::NewDeterministic("Prefab.Inserted.Light"));

    ObjectRecord insertedLight;
    insertedLight.id = insertedLightId;
    insertedLight.localIdentifierInFile = MakeLocalIdentifierInFile(insertedLightId);
    insertedLight.typeName = "NLS::Engine::LightComponent";
    insertedLight.properties.push_back({"intensity", PropertyValue::Number(8.0)});
    prefab.graph.objects.push_back(std::move(insertedLight));

    prefab.graph.overrides.push_back(PatchOperation::ReplaceProperty(prefab.graph.root, "name", PropertyValue::String("Variant")));
    prefab.graph.overrides.push_back(PatchOperation::InsertOwned(prefab.graph.root, "components", insertedLightId, 1));
    prefab.graph.overrides.push_back(PatchOperation::RemoveOwned(prefab.graph.root, "components", lightSourceId));
    prefab.graph.overrides.push_back(PatchOperation::MoveOwned(prefab.graph.root, "components", transformSourceId, 1));

    Scene scene;
    const auto result = ObjectGraphInstantiator::InstantiatePrefab(prefab, scene);

    ASSERT_NE(result.root, nullptr);
    EXPECT_EQ(result.root->GetName(), "Variant");

    const auto& components = result.root->GetComponents();
    ASSERT_EQ(components.size(), 2u);
    auto* loadedInsertedLight = dynamic_cast<LightComponent*>(components[0].get());
    ASSERT_NE(loadedInsertedLight, nullptr);
    EXPECT_FLOAT_EQ(loadedInsertedLight->GetIntensity(), 8.0f);
    EXPECT_NE(dynamic_cast<TransformComponent*>(components[1].get()), nullptr);
    EXPECT_EQ(result.root->GetComponent<LightComponent>(), loadedInsertedLight);
}

TEST(PrefabObjectGraphSerializationTests, PrefabVariantPreservesBasePrefabReferenceAndDiagnosesInvalidOverrides)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    GameObject prefabRoot("Variant", "Prop");
    auto prefab = ObjectGraphSerializer::SerializePrefab(prefabRoot);
    prefab.graph.basePrefab = ObjectIdentifier::Asset(
        AssetId(NLS::Guid::Parse("33333333-3333-4333-8333-333333333333")),
        MakeLocalIdentifierInFile(
            NLS::Guid::Parse("33333333-3333-4333-8333-333333333333"),
            "Assets/Prefabs/Base.prefab"),
        "Assets/Prefabs/Base.prefab");
    prefab.graph.overrides.push_back(PatchOperation::ReplaceProperty(
        ObjectId(NLS::Guid::NewDeterministic("MissingOverrideTarget")),
        "name",
        PropertyValue::String("Broken")));

    const auto diagnostics = ObjectGraphInstantiator::ValidatePrefab(prefab);
    ASSERT_TRUE(diagnostics.HasErrors());
    ASSERT_FALSE(diagnostics.GetItems().empty());
    EXPECT_EQ(diagnostics.GetItems()[0].GetCode(), SerializationDiagnosticCode::InvalidPrefabOverride);

    const auto text = ObjectGraphWriter::Write(prefab.graph);
    const auto loaded = ObjectGraphReader::Read(text);
    ASSERT_TRUE(loaded.has_value());
    ASSERT_TRUE(loaded->basePrefab.has_value());
    EXPECT_EQ(loaded->basePrefab->guid.ToString(), "33333333-3333-4333-8333-333333333333");
    EXPECT_EQ(loaded->basePrefab->filePath, "Assets/Prefabs/Base.prefab");
    EXPECT_EQ(loaded->basePrefab->fileType, FileType::SerializedAssetType);
}

TEST(PrefabObjectGraphSerializationTests, PrefabValidationRejectsSceneOnlyStrippedRecords)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    GameObject prefabRoot("StrippedInPrefab", "Prop");
    auto prefab = ObjectGraphSerializer::SerializePrefab(prefabRoot);
    auto* rootRecord = FindRecord(prefab.graph, prefab.graph.root);
    ASSERT_NE(rootRecord, nullptr);
    rootRecord->state = ObjectRecordState::Stripped;

    const auto diagnostics = ObjectGraphInstantiator::ValidatePrefab(prefab);

    EXPECT_TRUE(diagnostics.HasErrors());
    EXPECT_TRUE(ContainsDiagnostic(diagnostics, SerializationDiagnosticCode::InvalidPrefabOverride));
}

TEST(PrefabObjectGraphSerializationTests, AssetReferencesInstantiateThroughPathHintsForPathBasedComponents)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    auto* mesh = new NLS::Render::Mesh({}, {}, 0u);
    meshManager.RegisterResource("Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb", mesh);

    auto* material = new NLS::Render::Material();
    const_cast<std::string&>(material->path) = "Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b";
    materialManager.RegisterResource("Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b", material);

    const auto rootId = ObjectId(NLS::Guid::Parse("10101010-1010-4010-8010-101010101010"));
    const auto meshFilterId = ObjectId(NLS::Guid::Parse("20202020-2020-4020-8020-202020202020"));
    const auto meshRendererId = ObjectId(NLS::Guid::Parse("21212121-2121-4121-8121-212121212121"));
    const auto assetId = AssetId(NLS::Guid::Parse("40404040-4040-4040-8040-404040404040"));

    PrefabDocument prefab;
    prefab.graph.documentId = NLS::Guid::Parse("50505050-5050-4050-8050-505050505050");
    prefab.graph.root = rootId;

    ObjectRecord root;
    root.id = rootId;
    root.localIdentifierInFile = MakeLocalIdentifierInFile(rootId);
    root.typeName = "NLS::Engine::GameObject";
    root.debugName = "Imported Root";
    root.properties.push_back({"name", PropertyValue::String("Imported Root")});
    root.properties.push_back({"components", PropertyValue::Array({
        PropertyValue::OwnedReference(meshFilterId),
        PropertyValue::OwnedReference(meshRendererId)
    })});

    ObjectRecord meshFilter;
    meshFilter.id = meshFilterId;
    meshFilter.localIdentifierInFile = MakeLocalIdentifierInFile(meshFilterId);
    meshFilter.typeName = "NLS::Engine::MeshFilter";
    meshFilter.properties.push_back({"mesh", PropertyValue::ObjectReference(ObjectIdentifier::Asset(
        assetId,
        MakeLocalIdentifierInFile(assetId.GetGuid(), "mesh:body"),
        "Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb"))});

    ObjectRecord meshRenderer;
    meshRenderer.id = meshRendererId;
    meshRenderer.localIdentifierInFile = MakeLocalIdentifierInFile(meshRendererId);
    meshRenderer.typeName = "NLS::Engine::MeshRenderer";
    meshRenderer.properties.push_back({"materials", PropertyValue::Array({
        PropertyValue::ObjectReference(ObjectIdentifier::Asset(
            assetId,
            MakeLocalIdentifierInFile(assetId.GetGuid(), "Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b"),
            "Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b"))
    })});

    prefab.graph.objects.push_back(std::move(root));
    prefab.graph.objects.push_back(std::move(meshFilter));
    prefab.graph.objects.push_back(std::move(meshRenderer));

    Scene scene;
    const auto result = ObjectGraphInstantiator::InstantiatePrefab(prefab, scene);

    ASSERT_NE(result.root, nullptr);
    auto* loadedMeshFilter = result.root->GetComponent<MeshFilter>();
    ASSERT_NE(loadedMeshFilter, nullptr);
    EXPECT_EQ(loadedMeshFilter->ResolveMesh(), mesh);
    EXPECT_EQ(loadedMeshFilter->GetMeshReference().Get(), mesh);
    EXPECT_EQ(loadedMeshFilter->GetModelPath(), "Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    auto* loadedMeshRenderer = result.root->GetComponent<MeshRenderer>();
    ASSERT_NE(loadedMeshRenderer, nullptr);
    EXPECT_EQ(
        loadedMeshRenderer->GetFrustumBehaviour(),
        MeshRenderer::EFrustumBehaviour::CULL_MODEL);

    ASSERT_EQ(loadedMeshRenderer->GetMaterialPaths().size(), 1u);
    EXPECT_EQ(loadedMeshRenderer->GetMaterialPaths()[0], "Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");

    meshManager.UnloadResources();
    materialManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
}

TEST(PrefabObjectGraphSerializationTests, ComponentOnCreateObservesRestoredGameObjectStateDuringPrefabInstantiation)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    const auto rootId = ObjectId(NLS::Guid::Parse("13131313-1313-4313-8313-131313131313"));
    const auto captureId = ObjectId(NLS::Guid::Parse("24242424-2424-4424-8424-242424242424"));
    ComponentAddedOwnerState observed;
    NLS::ListenerID componentAddedListener = NLS::InvalidListenerID;
    const auto createdListener = GameObject::CreatedEvent +=
        [&observed, &componentAddedListener](GameObject& gameObject)
        {
            if (gameObject.GetName() != "Restored Root")
                return;

            componentAddedListener = gameObject.ComponentAddedEvent +=
                [&observed](Component* component)
                {
                    if (component == nullptr || component->GetType() != NLS_TYPEOF(LightComponent))
                        return;

                    auto* owner = component->gameobject();
                    ASSERT_NE(owner, nullptr);
                    observed.observed = true;
                    observed.observedName = owner->GetName();
                    observed.observedTag = owner->GetTag();
                    observed.observedSourceObjectKey = owner->GetSourceObjectKey();
                    observed.observedActive = owner->IsSelfActive();
                };
        };

    PrefabDocument prefab;
    prefab.graph.documentId = NLS::Guid::Parse("53535353-5353-4353-8353-535353535353");
    prefab.graph.root = rootId;

    ObjectRecord root;
    root.id = rootId;
    root.localIdentifierInFile = MakeLocalIdentifierInFile(rootId);
    root.typeName = "NLS::Engine::GameObject";
    root.debugName = "Default Root";
    root.properties.push_back({"name", PropertyValue::String("Restored Root")});
    root.properties.push_back({"tag", PropertyValue::String("RestoredTag")});
    root.properties.push_back({"active", PropertyValue::Bool(false)});
    root.properties.push_back({"sourceObjectKey", PropertyValue::String("source:restored")});
    root.properties.push_back({"components", PropertyValue::Array({PropertyValue::OwnedReference(captureId)})});

    ObjectRecord capture;
    capture.id = captureId;
    capture.localIdentifierInFile = MakeLocalIdentifierInFile(captureId);
    capture.typeName = NLS_TYPEOF(LightComponent).GetName();

    prefab.graph.objects.push_back(std::move(root));
    prefab.graph.objects.push_back(std::move(capture));

    Scene scene;
    const auto result = ObjectGraphInstantiator::InstantiatePrefab(prefab, scene);
    if (componentAddedListener != NLS::InvalidListenerID && result.root != nullptr)
        result.root->ComponentAddedEvent -= componentAddedListener;
    GameObject::CreatedEvent -= createdListener;

    ASSERT_NE(result.root, nullptr);
    ASSERT_NE(result.root->GetComponent<LightComponent>(), nullptr);
    EXPECT_TRUE(observed.observed);
    EXPECT_EQ(observed.observedName, "Restored Root");
    EXPECT_EQ(observed.observedTag, "RestoredTag");
    EXPECT_EQ(observed.observedSourceObjectKey, "source:restored");
    EXPECT_FALSE(observed.observedActive);
}

TEST(PrefabObjectGraphSerializationTests, BatchExternalAssetBindingPreservesImmediateAndDeferredResourceReferences)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    auto* mesh = new NLS::Render::Mesh({}, {}, 0u);
    meshManager.RegisterResource("Artifacts/Batch/body.nmesh", mesh);

    auto* material = new NLS::Render::Material();
    const_cast<std::string&>(material->path) = "Artifacts/Batch/body.nmat";
    materialManager.RegisterResource("Artifacts/Batch/body.nmat", material);

    auto makePrefab = []()
    {
        const auto rootId = ObjectId(NLS::Guid::Parse("12121212-1212-4212-8212-121212121212"));
        const auto meshFilterId = ObjectId(NLS::Guid::Parse("22222222-2222-4222-8222-222222222222"));
        const auto meshRendererId = ObjectId(NLS::Guid::Parse("23232323-2323-4232-8232-232323232323"));
        const auto assetId = AssetId(NLS::Guid::Parse("42424242-4242-4242-8242-424242424242"));

        PrefabDocument prefab;
        prefab.graph.documentId = NLS::Guid::Parse("52525252-5252-4252-8252-525252525252");
        prefab.graph.root = rootId;

        ObjectRecord root;
        root.id = rootId;
        root.localIdentifierInFile = MakeLocalIdentifierInFile(rootId);
        root.typeName = "NLS::Engine::GameObject";
        root.debugName = "Batch Root";
        root.properties.push_back({"name", PropertyValue::String("Batch Root")});
        root.properties.push_back({"components", PropertyValue::Array({
            PropertyValue::OwnedReference(meshFilterId),
            PropertyValue::OwnedReference(meshRendererId)
        })});

        ObjectRecord meshFilter;
        meshFilter.id = meshFilterId;
        meshFilter.localIdentifierInFile = MakeLocalIdentifierInFile(meshFilterId);
        meshFilter.typeName = "NLS::Engine::MeshFilter";
        meshFilter.properties.push_back({"mesh", PropertyValue::ObjectReference(ObjectIdentifier::Asset(
            assetId,
            MakeLocalIdentifierInFile(assetId.GetGuid(), "mesh:batch/body"),
            "Artifacts/Batch/body.nmesh"))});

        ObjectRecord meshRenderer;
        meshRenderer.id = meshRendererId;
        meshRenderer.localIdentifierInFile = MakeLocalIdentifierInFile(meshRendererId);
        meshRenderer.typeName = "NLS::Engine::MeshRenderer";
        meshRenderer.properties.push_back({"materials", PropertyValue::Array({
            PropertyValue::ObjectReference(ObjectIdentifier::Asset(
                assetId,
                MakeLocalIdentifierInFile(assetId.GetGuid(), "material:batch/body"),
                "Artifacts/Batch/body.nmat"))
        })});

        prefab.graph.objects.push_back(std::move(root));
        prefab.graph.objects.push_back(std::move(meshFilter));
        prefab.graph.objects.push_back(std::move(meshRenderer));
        return prefab;
    };

    auto verifyInstance = [mesh, material](GameObject* root)
    {
        ASSERT_NE(root, nullptr);
        auto* loadedMeshFilter = root->GetComponent<MeshFilter>();
        ASSERT_NE(loadedMeshFilter, nullptr);
        EXPECT_EQ(loadedMeshFilter->ResolveMesh(), mesh);
        EXPECT_EQ(loadedMeshFilter->GetMeshReference().Get(), mesh);
        EXPECT_EQ(loadedMeshFilter->GetModelPath(), "Artifacts/Batch/body.nmesh");
        EXPECT_EQ(ResolveObjectIdentifier(loadedMeshFilter->GetMeshReference()).filePath, "Artifacts/Batch/body.nmesh");

        auto* loadedMeshRenderer = root->GetComponent<MeshRenderer>();
        ASSERT_NE(loadedMeshRenderer, nullptr);
        ASSERT_EQ(loadedMeshRenderer->GetMaterialPaths().size(), 1u);
        EXPECT_EQ(loadedMeshRenderer->GetMaterialPaths()[0], "Artifacts/Batch/body.nmat");
        EXPECT_EQ(loadedMeshRenderer->ResolveMaterialAtIndex(0u), material);
        ASSERT_EQ(loadedMeshRenderer->GetMaterialReferences().size(), 1u);
        EXPECT_EQ(loadedMeshRenderer->GetMaterialReferences()[0].Get(), material);
        EXPECT_EQ(
            ResolveObjectIdentifier(loadedMeshRenderer->GetMaterialReferences()[0]).filePath,
            "Artifacts/Batch/body.nmat");
    };

    {
        Scene scene;
        const auto result = ObjectGraphInstantiator::InstantiatePrefab(makePrefab(), scene);
        verifyInstance(result.root);
    }

    PersistentManager::Instance().Clear();

    {
        Scene scene;
        LoadPolicy policy;
        policy.deferAssetReferenceResolution = true;
        const auto result = ObjectGraphInstantiator::InstantiatePrefab(makePrefab(), scene, policy);
        verifyInstance(result.root);
    }

    meshManager.UnloadResources();
    materialManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
}

TEST(PrefabObjectGraphSerializationTests, DeferredAssetReferenceHintsCanSkipSynchronousResourceCacheLookup)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();

    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    auto* mesh = new NLS::Render::Mesh({}, {}, 0u);
    meshManager.RegisterResource("Artifacts/Deferred/body.nmesh", mesh);

    auto* material = new NLS::Render::Material();
    const_cast<std::string&>(material->path) = "Artifacts/Deferred/body.nmat";
    materialManager.RegisterResource("Artifacts/Deferred/body.nmat", material);

    const auto rootId = ObjectId(NLS::Guid::Parse("61616161-6161-4161-8161-616161616161"));
    const auto meshFilterId = ObjectId(NLS::Guid::Parse("62626262-6262-4262-8262-626262626262"));
    const auto meshRendererId = ObjectId(NLS::Guid::Parse("63636363-6363-4363-8363-636363636363"));
    const auto assetId = AssetId(NLS::Guid::Parse("64646464-6464-4464-8464-646464646464"));

    PrefabDocument prefab;
    prefab.graph.documentId = NLS::Guid::Parse("65656565-6565-4565-8565-656565656565");
    prefab.graph.root = rootId;

    ObjectRecord root;
    root.id = rootId;
    root.localIdentifierInFile = MakeLocalIdentifierInFile(rootId);
    root.typeName = "NLS::Engine::GameObject";
    root.debugName = "Deferred Root";
    root.properties.push_back({"name", PropertyValue::String("Deferred Root")});
    root.properties.push_back({"components", PropertyValue::Array({
        PropertyValue::OwnedReference(meshFilterId),
        PropertyValue::OwnedReference(meshRendererId)
    })});

    ObjectRecord meshFilter;
    meshFilter.id = meshFilterId;
    meshFilter.localIdentifierInFile = MakeLocalIdentifierInFile(meshFilterId);
    meshFilter.typeName = "NLS::Engine::MeshFilter";
    meshFilter.properties.push_back({"mesh", PropertyValue::ObjectReference(ObjectIdentifier::Asset(
        assetId,
        MakeLocalIdentifierInFile(assetId.GetGuid(), "mesh:deferred/body"),
        "Artifacts/Deferred/body.nmesh"))});

    ObjectRecord meshRenderer;
    meshRenderer.id = meshRendererId;
    meshRenderer.localIdentifierInFile = MakeLocalIdentifierInFile(meshRendererId);
    meshRenderer.typeName = "NLS::Engine::MeshRenderer";
    meshRenderer.properties.push_back({"materials", PropertyValue::Array({
        PropertyValue::ObjectReference(ObjectIdentifier::Asset(
            assetId,
            MakeLocalIdentifierInFile(assetId.GetGuid(), "material:deferred/body"),
            "Artifacts/Deferred/body.nmat"))
    })});

    prefab.graph.objects.push_back(std::move(root));
    prefab.graph.objects.push_back(std::move(meshFilter));
    prefab.graph.objects.push_back(std::move(meshRenderer));

    LoadPolicy policy;
    policy.deferAssetReferenceResolution = true;
    policy.skipDeferredAssetReferenceCacheLookup = true;

    NLS::Base::PerformanceStageStats stats;
    Scene scene;
    PrefabInstantiationResult result;
    {
        NLS::Base::PerformanceStageStatsCapture capture(stats);
        result = ObjectGraphInstantiator::InstantiatePrefab(prefab, scene, policy);
    }

    ASSERT_NE(result.root, nullptr);
    auto* loadedMeshFilter = result.root->GetComponent<MeshFilter>();
    ASSERT_NE(loadedMeshFilter, nullptr);
    EXPECT_EQ(loadedMeshFilter->GetModelPath(), "Artifacts/Deferred/body.nmesh");
    EXPECT_EQ(ResolveObjectIdentifier(loadedMeshFilter->GetMeshReference()).filePath, "Artifacts/Deferred/body.nmesh");

    auto* loadedMeshRenderer = result.root->GetComponent<MeshRenderer>();
    ASSERT_NE(loadedMeshRenderer, nullptr);
    ASSERT_EQ(loadedMeshRenderer->GetMaterialPaths().size(), 1u);
    EXPECT_EQ(loadedMeshRenderer->GetMaterialPaths()[0], "Artifacts/Deferred/body.nmat");
    ASSERT_EQ(loadedMeshRenderer->GetMaterialReferences().size(), 1u);
    EXPECT_EQ(
        ResolveObjectIdentifier(loadedMeshRenderer->GetMaterialReferences()[0]).filePath,
        "Artifacts/Deferred/body.nmat");

    const auto snapshot = stats.Snapshot();
    auto hasPrefabStage = [&snapshot](const std::string& stageName)
    {
        return std::any_of(
            snapshot.stages.begin(),
            snapshot.stages.end(),
            [&stageName](const NLS::Base::PerformanceStageEntry& entry)
            {
                return entry.domain == NLS::Base::PerformanceStageDomain::Prefab &&
                    entry.stageName == stageName &&
                    entry.callCount > 0u;
            });
    };
    EXPECT_FALSE(hasPrefabStage("ApplyDeferredAssetReferenceHints"));
    EXPECT_FALSE(hasPrefabStage("ApplyDeferredMeshReferenceHint"));
    EXPECT_FALSE(hasPrefabStage("ApplyDeferredMaterialReferenceHints"));
    EXPECT_FALSE(hasPrefabStage("FindCachedMeshResource"));
    EXPECT_FALSE(hasPrefabStage("FindCachedMaterialResource"));

    meshManager.UnloadResources();
    materialManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
}

TEST(PrefabObjectGraphSerializationTests, RuntimeAssetDatabaseIdentityOverridesStaleObjectReferencePathHint)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();
    NLS::Core::MeshManager meshManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);

    auto* mesh = new NLS::Render::Mesh({}, {}, 0u);
    meshManager.RegisterResource("Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb", mesh);

    const auto sourceAssetId = NLS::Core::AssetId(NLS::Guid::Parse("51515151-5151-4151-8151-515151515151"));
    constexpr const char* subAssetKey = "mesh:body";
    RuntimeAssetManifest manifest;
    manifest.entries.push_back({
        sourceAssetId,
        subAssetKey,
        ArtifactType::Mesh,
        "Nullus.Mesh",
        "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb",
        "sha256:model",
        {}
    });
    RuntimeAssetDatabase runtimeAssets(manifest);
    NLS::Core::ServiceLocator::Provide<RuntimeAssetDatabase>(runtimeAssets);

    const auto rootId = ObjectId(NLS::Guid::Parse("11111111-1111-4111-8111-111111111111"));
    const auto meshFilterId = ObjectId(NLS::Guid::Parse("22222222-2222-4222-8222-222222222222"));
    const auto meshRendererId = ObjectId(NLS::Guid::Parse("23232323-2323-4232-8232-232323232323"));

    PrefabDocument prefab;
    prefab.graph.documentId = NLS::Guid::Parse("44444444-4444-4444-8444-444444444444");
    prefab.graph.root = rootId;

    ObjectRecord root;
    root.id = rootId;
    root.localIdentifierInFile = MakeLocalIdentifierInFile(rootId);
    root.typeName = "NLS::Engine::GameObject";
    root.debugName = "Root";
    root.properties.push_back({"name", PropertyValue::String("Root")});
    root.properties.push_back({"tag", PropertyValue::String({})});
    root.properties.push_back({"components", PropertyValue::Array({
        PropertyValue::OwnedReference(meshFilterId),
        PropertyValue::OwnedReference(meshRendererId)
    })});

    ObjectRecord meshFilter;
    meshFilter.id = meshFilterId;
    meshFilter.localIdentifierInFile = MakeLocalIdentifierInFile(meshFilterId);
    meshFilter.typeName = "NLS::Engine::MeshFilter";
    meshFilter.debugName = "MeshFilter";
    meshFilter.properties.push_back({"mesh", PropertyValue::ObjectReference(ObjectIdentifier::Asset(
        NLS::Engine::AssetId(sourceAssetId.GetGuid()),
        MakeLocalIdentifierInFile(sourceAssetId.GetGuid(), subAssetKey),
        "Library/Artifacts/Stale/810e1589298eb04e0ac7e97825f72bbc40830ac4e68fee7ac9e101bcbf91226a"))});

    ObjectRecord meshRenderer;
    meshRenderer.id = meshRendererId;
    meshRenderer.localIdentifierInFile = MakeLocalIdentifierInFile(meshRendererId);
    meshRenderer.typeName = "NLS::Engine::MeshRenderer";
    meshRenderer.debugName = "MeshRenderer";

    prefab.graph.objects.push_back(std::move(root));
    prefab.graph.objects.push_back(std::move(meshFilter));
    prefab.graph.objects.push_back(std::move(meshRenderer));

    Scene scene;
    const auto result = ObjectGraphInstantiator::InstantiatePrefab(prefab, scene);

    ASSERT_NE(result.root, nullptr);
    auto* loadedMeshFilter = result.root->GetComponent<MeshFilter>();
    ASSERT_NE(loadedMeshFilter, nullptr);
    EXPECT_EQ(loadedMeshFilter->ResolveMesh(), mesh);
    EXPECT_EQ(loadedMeshFilter->GetModelPath(), "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    EXPECT_EQ(ResolveObjectIdentifier(loadedMeshFilter->GetMeshReference()).filePath, "Library/Artifacts/Hero/meshes/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    EXPECT_EQ(loadedMeshFilter->GetMeshReference().Get(), mesh);
    auto* loadedMeshRenderer = result.root->GetComponent<MeshRenderer>();
    ASSERT_NE(loadedMeshRenderer, nullptr);
    EXPECT_EQ(
        loadedMeshRenderer->GetFrustumBehaviour(),
        MeshRenderer::EFrustumBehaviour::CULL_MODEL);

    meshManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<RuntimeAssetDatabase>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
}

TEST(PrefabObjectGraphSerializationTests, NonArrayObjectReferenceIsRejectedForObjectRefMaterialArray)
{
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    PersistentManager::Instance().Clear();
    const auto rootId = ObjectId(NLS::Guid::Parse("11111111-1111-4111-8111-111111111111"));
    const auto MeshRendererId = ObjectId(NLS::Guid::Parse("22222222-2222-4222-8222-222222222222"));
    const auto materialAssetId = AssetId(NLS::Guid::Parse("33333333-3333-4333-8333-333333333333"));

    PrefabDocument prefab;
    prefab.graph.documentId = NLS::Guid::Parse("44444444-4444-4444-8444-444444444444");
    prefab.graph.root = rootId;

    ObjectRecord root;
    root.id = rootId;
    root.localIdentifierInFile = MakeLocalIdentifierInFile(rootId);
    root.typeName = "NLS::Engine::GameObject";
    root.debugName = "Root";
    root.properties.push_back({"name", PropertyValue::String("Root")});
    root.properties.push_back({"tag", PropertyValue::String({})});
    root.properties.push_back({"components", PropertyValue::Array({PropertyValue::OwnedReference(MeshRendererId)})});

    ObjectRecord MeshRenderer;
    MeshRenderer.id = MeshRendererId;
    MeshRenderer.localIdentifierInFile = MakeLocalIdentifierInFile(MeshRendererId);
    MeshRenderer.typeName = "NLS::Engine::MeshRenderer";
    MeshRenderer.debugName = "MeshRenderer";
    const auto preservedReference = ObjectIdentifier::Asset(
        materialAssetId,
        MakeLocalIdentifierInFile(materialAssetId.GetGuid(), "Assets/Materials/Preserved.mat"),
        "Assets/Materials/Preserved.mat");
    MeshRenderer.properties.push_back({"materials", PropertyValue::Array({
        PropertyValue::ObjectReference(preservedReference)
    })});
    MeshRenderer.properties.push_back({"materials", PropertyValue::ObjectReference(ObjectIdentifier::Asset(
        materialAssetId,
        MakeLocalIdentifierInFile(materialAssetId.GetGuid(), "Assets/Materials/WrongShape.mat"),
        "Assets/Materials/WrongShape.mat"))});

    prefab.graph.objects.push_back(std::move(root));
    prefab.graph.objects.push_back(std::move(MeshRenderer));

    Scene scene;
    const auto result = ObjectGraphInstantiator::InstantiatePrefab(prefab, scene);

    EXPECT_EQ(result.root, nullptr);
    EXPECT_TRUE(result.diagnostics.HasErrors());
    EXPECT_TRUE(ContainsDiagnostic(
        result.diagnostics,
        SerializationDiagnosticCode::InvalidPropertyType));
}
