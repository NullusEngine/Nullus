#include "Engine/Assets/ModelPrefabBuilder.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Components/TransformComponent.h"
#include "Components/AnimatorComponent.h"
#include "Components/SkinnedMeshRenderer.h"
#include "GameObject.h"
#include "Profiling/PerformanceStageStats.h"
#include "Rendering/Assets/SceneImportPipeline.h"

namespace NLS::Engine
{
namespace
{
using NLS::Engine::ObjectGraphDocument;
using NLS::Engine::ObjectIdentifier;
using NLS::Engine::ObjectId;
using NLS::Engine::ObjectRecord;
using NLS::Engine::PropertyRecord;
using NLS::Engine::PropertyValue;
using NLS::Render::GeneratedSceneSubAsset;
using NLS::Render::ImportedScene;
using NLS::Render::ImportedSceneNamedRecord;
using NLS::Render::ImportedSceneNode;

const std::string& GameObjectTypeName()
{
    static const std::string name = NLS_TYPEOF(NLS::Engine::GameObject).GetName();
    return name;
}

const std::string& TransformTypeName()
{
    static const std::string name = NLS_TYPEOF(NLS::Engine::TransformComponent).GetName();
    return name;
}

const std::string& MeshRendererTypeName()
{
    static const std::string name = NLS_TYPEOF(NLS::Engine::MeshRenderer).GetName();
    return name;
}

const std::string& MeshFilterTypeName()
{
    static const std::string name = NLS_TYPEOF(NLS::Engine::MeshFilter).GetName();
    return name;
}

std::string MakeLabel(const ImportedScene& scene, const std::string& suffix)
{
    return "GeneratedModelPrefab:" + scene.sourceAssetId.ToString() + ":" + scene.sceneKey + ":" + suffix;
}

ObjectId MakeObjectId(const ImportedScene& scene, const std::string& suffix)
{
    return ObjectId(NLS::Guid::NewDeterministic(MakeLabel(scene, suffix)));
}

PropertyValue MakeVector3(double x, double y, double z)
{
    return PropertyValue::Object({
        {"x", PropertyValue::Number(x)},
        {"y", PropertyValue::Number(y)},
        {"z", PropertyValue::Number(z)}
    });
}

PropertyValue MakeQuaternion(double x, double y, double z, double w)
{
    return PropertyValue::Object({
        {"w", PropertyValue::Number(w)},
        {"x", PropertyValue::Number(x)},
        {"y", PropertyValue::Number(y)},
        {"z", PropertyValue::Number(z)}
    });
}

PropertyValue MakeAssetReference(
    NLS::Core::AssetId assetId,
    std::string filePath)
{
    const auto localIdentifierInFile = NLS::Engine::MakeLocalIdentifierInFile(
        assetId.GetGuid(),
        filePath);
    return PropertyValue::ObjectReference(ObjectIdentifier::Asset(
        NLS::Engine::AssetId(assetId.GetGuid()),
        localIdentifierInFile,
        std::move(filePath)));
}

void AddDiagnostic(
    NLS::Engine::SerializationDiagnosticList& diagnostics,
    std::string code,
    std::string message)
{
    diagnostics.Add({
        NLS::Engine::SerializationDiagnosticCode::UnsupportedFormat,
        NLS::Engine::SerializationDiagnosticSeverity::Warning,
        std::move(code) + ": " + std::move(message)
    });
}

const ImportedSceneNamedRecord* FindRecordBySourceKey(
    const std::vector<ImportedSceneNamedRecord>& records,
    const std::string& sourceKey)
{
    const auto found = std::find_if(records.begin(), records.end(), [&sourceKey](const ImportedSceneNamedRecord& record)
    {
        return record.sourceKey == sourceKey;
    });
    return found != records.end() ? &*found : nullptr;
}

struct GeneratedModelPrefabBuildContext
{
    std::unordered_map<std::string, const ImportedSceneNamedRecord*> meshesBySourceKey;
    std::unordered_set<std::string> skinSourceKeys;
    std::unordered_map<std::string, std::vector<std::string>> directMeshChildKeysByParent;
    // Clusters that already have a proxy artifact in the manifest. A cluster
    // without an artifact stays out of the prefab, so the runtime never expands
    // a metadata record that points at a missing mesh.
    std::unordered_map<std::string, std::vector<NLS::Render::HlodProxyClusterPlan>>
        hlodProxyClustersByNode;
};

GeneratedModelPrefabBuildContext BuildGeneratedModelPrefabBuildContext(
    const ImportedScene& scene,
    const std::vector<ImportedSceneNode>& nodes,
    const NLS::Core::ArtifactManifest& manifest,
    const std::vector<NLS::Render::HlodProxyClusterPlan>& plans)
{
    GeneratedModelPrefabBuildContext context;
    context.meshesBySourceKey.reserve(scene.meshes.size());
    for (const auto& mesh : scene.meshes)
    {
        if (!mesh.sourceKey.empty())
            context.meshesBySourceKey.emplace(mesh.sourceKey, &mesh);
    }

    context.skinSourceKeys.reserve(scene.skins.size());
    for (const auto& skin : scene.skins)
    {
        if (!skin.sourceKey.empty())
            context.skinSourceKeys.insert(skin.sourceKey);
    }

    for (const auto& node : nodes)
    {
        if (!node.parentKey.empty() && !node.meshKey.empty())
            context.directMeshChildKeysByParent[node.parentKey].push_back(node.sourceKey);
    }

    for (const auto& plan : plans)
    {
        const auto proxySubAssetKey = NLS::Render::BuildHlodProxySubAssetKey(plan.clusterKey);
        const auto* proxyArtifact = manifest.FindSubAsset(proxySubAssetKey);
        if (proxyArtifact == nullptr ||
            proxyArtifact->artifactType != NLS::Core::ArtifactType::Mesh ||
            proxyArtifact->artifactPath.empty())
        {
            continue;
        }
        context.hlodProxyClustersByNode[plan.ownerSourceKey].push_back(plan);
    }

    return context;
}

std::string SourceKeyOrName(const ImportedSceneNamedRecord& record)
{
    return record.sourceKey.empty() ? record.name : record.sourceKey;
}

void AddMaterialKeyToSlots(
    const ImportedScene& scene,
    const std::string& materialKey,
    std::vector<std::string>& materialKeys)
{
    if (materialKey.empty())
        return;

    const auto material = std::find_if(
        scene.materials.begin(),
        scene.materials.end(),
        [&materialKey](const ImportedSceneNamedRecord& candidate)
        {
            return candidate.sourceKey == materialKey;
        });
    if (material != scene.materials.end())
    {
        const auto materialSlot = static_cast<size_t>(std::distance(scene.materials.begin(), material));
        if (materialKeys.size() <= materialSlot)
            materialKeys.resize(materialSlot + 1u);
        materialKeys[materialSlot] = materialKey;
    }
    else if (std::find(materialKeys.begin(), materialKeys.end(), materialKey) == materialKeys.end())
    {
        materialKeys.push_back(materialKey);
    }
}

std::vector<std::string> CollectMaterialKeysForMesh(
    const ImportedScene& scene,
    const std::string& meshKey)
{
    std::vector<std::string> materialKeys;
    const auto* mesh = FindRecordBySourceKey(scene.meshes, meshKey);
    if (mesh && !mesh->primitives.empty())
    {
        for (const auto& primitive : mesh->primitives)
        {
            if (mesh->primitives.size() > 1u)
                materialKeys.push_back(primitive.materialKey);
            else
                AddMaterialKeyToSlots(scene, primitive.materialKey, materialKeys);
        }
        return materialKeys;
    }

    if (const auto parsed = NLS::Render::ParsePrimitiveMeshSourceKey(meshKey))
    {
        const auto* parentMesh = FindRecordBySourceKey(scene.meshes, parsed->first);
        if (parentMesh && parsed->second < parentMesh->primitives.size())
            AddMaterialKeyToSlots(scene, parentMesh->primitives[parsed->second].materialKey, materialKeys);
    }

    return materialKeys;
}

NLS::Core::AssetId ResolveSubAssetId(
    const NLS::Core::ArtifactManifest& manifest,
    NLS::Core::AssetId fallbackAssetId,
    const std::string& subAssetKey)
{
    const auto* artifact = manifest.FindSubAsset(subAssetKey);
    if (artifact && artifact->sourceAssetId.IsValid())
        return artifact->sourceAssetId;
    return fallbackAssetId;
}

void AddResolvedAsset(
    PrefabArtifact& artifact,
    NLS::Core::AssetId assetId,
    const std::string& expectedType,
    const std::string& subAssetKey,
    const std::string& artifactPath)
{
    const auto alreadyExists = std::any_of(
        artifact.resolvedAssets.begin(),
        artifact.resolvedAssets.end(),
        [&assetId, &expectedType, &subAssetKey](const PrefabResolvedAsset& existing)
        {
            return existing.assetId == assetId &&
                existing.expectedType == expectedType &&
                existing.subAssetKey == subAssetKey;
        });

    if (!alreadyExists)
        artifact.resolvedAssets.push_back({assetId, expectedType, subAssetKey, artifactPath});
}

std::string ResolveArtifactPath(
    const NLS::Core::ArtifactManifest& manifest,
    const std::string& subAssetKey)
{
    const auto* artifact = manifest.FindSubAsset(subAssetKey);
    return artifact ? artifact->artifactPath : std::string {};
}

std::string ReadableName(const ImportedSceneNode& node)
{
    if (!node.name.empty())
        return node.name;
    if (!node.sourceKey.empty())
        return node.sourceKey;
    return "Imported Node";
}

bool IsParserRootNode(const ImportedSceneNode& node)
{
    return node.name == "RootNode" &&
        node.sourceKey.rfind("parser/node/", 0u) == 0u;
}

ImportedSceneNode DisplayNodeForGeneratedRecord(
    const ImportedScene& scene,
    const ImportedSceneNode& node,
    const ImportedSceneNode* singleRoot)
{
    ImportedSceneNode displayNode = node;
    if (singleRoot == &node && IsParserRootNode(node) && !scene.sceneKey.empty())
        displayNode.name = scene.sceneKey;
    return displayNode;
}

std::vector<const ImportedSceneNode*> CollectRootNodes(const ImportedScene& scene)
{
    std::unordered_set<std::string> nodeKeys;
    for (const auto& node : scene.nodes)
        nodeKeys.insert(node.sourceKey);

    std::vector<const ImportedSceneNode*> roots;
    for (const auto& node : scene.nodes)
    {
        if (node.parentKey.empty() || nodeKeys.find(node.parentKey) == nodeKeys.end())
            roots.push_back(&node);
    }
    return roots;
}

PropertyValue MakeOwnedArray(const std::vector<ObjectId>& objectIds)
{
    PropertyValue::ArrayValue values;
    values.reserve(objectIds.size());
    for (const auto& objectId : objectIds)
        values.push_back(PropertyValue::OwnedReference(objectId));
    return PropertyValue::Array(std::move(values));
}

PropertyValue MakeStringArray(const std::vector<std::string>& strings)
{
    PropertyValue::ArrayValue values;
    values.reserve(strings.size());
    for (const auto& string : strings)
        values.push_back(PropertyValue::String(string));
    return PropertyValue::Array(std::move(values));
}

PropertyValue MakeImportedHierarchyHLODMetadata(
    const ImportedSceneNode& node,
    const std::vector<NLS::Render::HlodProxyClusterPlan>& clusters)
{
    const auto makeClusterObject = [](const NLS::Render::HlodProxyClusterPlan& cluster)
    {
        auto object = PropertyValue::Object({
            {GeneratedModelPrefabHLODSchema::ClusterKeyField, PropertyValue::String(cluster.clusterKey)},
            {GeneratedModelPrefabHLODSchema::ChildrenField, MakeStringArray(cluster.childSourceKeys)},
            {GeneratedModelPrefabHLODSchema::ProxySubAssetKeyField,
                PropertyValue::String(NLS::Render::BuildHlodProxySubAssetKey(cluster.clusterKey))}
        });
        // Emit the derived activation threshold when the builder supplied one.
        // Readers that predate these fields simply fall back to their default.
        if (cluster.activationScreenRelativeSize > 0.0f)
        {
            object.GetMutableObject().push_back({
                GeneratedModelPrefabHLODSchema::ActivationScreenRelativeSizeField,
                PropertyValue::Number(cluster.activationScreenRelativeSize)});
        }
        if (cluster.pixelError > 0.0f)
        {
            object.GetMutableObject().push_back({
                GeneratedModelPrefabHLODSchema::PixelErrorField,
                PropertyValue::Number(cluster.pixelError)});
        }
        return object;
    };

    PropertyValue::ArrayValue clusterValues;
    clusterValues.reserve(clusters.size());
    for (const auto& cluster : clusters)
        clusterValues.push_back(makeClusterObject(cluster));

    // The flat fields mirror the first cluster so readers that predate multi-
    // cluster metadata keep working. New readers use the `clusters` array.
    const auto* first = clusters.empty() ? nullptr : &clusters.front();
    PropertyValue metadata = PropertyValue::Object({
        {GeneratedModelPrefabHLODSchema::SourceField,
            PropertyValue::String(GeneratedModelPrefabHLODSchema::ImportedHierarchySource)},
        {GeneratedModelPrefabHLODSchema::ClusterKeyField,
            PropertyValue::String(first != nullptr ? first->clusterKey : node.sourceKey)},
        {GeneratedModelPrefabHLODSchema::ChildrenField,
            MakeStringArray(first != nullptr ? first->childSourceKeys : std::vector<std::string> {})},
        {GeneratedModelPrefabHLODSchema::ProxySubAssetKeyField,
            PropertyValue::String(first != nullptr
                ? NLS::Render::BuildHlodProxySubAssetKey(first->clusterKey)
                : std::string {})},
        {GeneratedModelPrefabHLODSchema::ClustersField, PropertyValue::Array(std::move(clusterValues))}
    });
    if (first != nullptr && first->activationScreenRelativeSize > 0.0f)
    {
        metadata.GetMutableObject().push_back({
            GeneratedModelPrefabHLODSchema::ActivationScreenRelativeSizeField,
            PropertyValue::Number(first->activationScreenRelativeSize)});
    }
    return metadata;
}

PropertyValue Vector3FromValues(const std::vector<double>& values, const double x, const double y, const double z)
{
    return MakeVector3(
        values.size() > 0u ? values[0] : x,
        values.size() > 1u ? values[1] : y,
        values.size() > 2u ? values[2] : z);
}

PropertyValue QuaternionFromValues(const std::vector<double>& values)
{
    return MakeQuaternion(
        values.size() > 0u ? values[0] : 0.0,
        values.size() > 1u ? values[1] : 0.0,
        values.size() > 2u ? values[2] : 0.0,
        values.size() > 3u ? values[3] : 1.0);
}

ObjectRecord MakeTransformRecord(
    const ImportedSceneNode& node,
    const ObjectId& id,
    const std::string& ownerName)
{
    ObjectRecord transform;
    transform.id = id;
    transform.localIdentifierInFile = NLS::Engine::MakeLocalIdentifierInFile(id);
    transform.typeName = TransformTypeName();
    transform.debugName = ownerName + " Transform";
    transform.properties.push_back({"localPosition", Vector3FromValues(node.translation, 0.0, 0.0, 0.0)});
    transform.properties.push_back({"localRotation", QuaternionFromValues(node.rotation)});
    transform.properties.push_back({"localScale", Vector3FromValues(node.scale, 1.0, 1.0, 1.0)});
    return transform;
}

ObjectRecord MakeMeshFilterRecord(
    const ImportedScene& scene,
    const NLS::Core::ArtifactManifest& manifest,
    const ObjectId& id,
    const std::string& ownerName,
    const std::string& meshKey,
    PrefabArtifact& artifact)
{
    const auto subAssetKey = std::string("mesh:") + meshKey;
    const auto assetId = ResolveSubAssetId(manifest, scene.sourceAssetId, subAssetKey);
    const auto artifactPath = ResolveArtifactPath(manifest, subAssetKey);
    AddResolvedAsset(artifact, assetId, "Mesh", subAssetKey, artifactPath);

    ObjectRecord meshFilter;
    meshFilter.id = id;
    meshFilter.localIdentifierInFile = NLS::Engine::MakeLocalIdentifierInFile(id);
    meshFilter.typeName = MeshFilterTypeName();
    meshFilter.debugName = ownerName + " MeshFilter";
    meshFilter.properties.push_back({"mesh", MakeAssetReference(
        assetId,
        subAssetKey)});
    return meshFilter;
}

ObjectRecord MakeMeshRendererRecord(
    const ImportedScene& scene,
    const NLS::Core::ArtifactManifest& manifest,
    const ObjectId& id,
    const std::string& ownerName,
    const std::string& meshKey,
    PrefabArtifact& artifact)
{
    const auto materialKeys = CollectMaterialKeysForMesh(scene, meshKey);
    PropertyValue::ArrayValue materialReferences;
    materialReferences.reserve(materialKeys.size());

    for (const auto& materialKey : materialKeys)
    {
        if (materialKey.empty())
        {
            materialReferences.push_back(PropertyValue::ObjectReference({}));
            continue;
        }

        const auto subAssetKey = std::string("material:") + materialKey;
        const auto assetId = ResolveSubAssetId(manifest, scene.sourceAssetId, subAssetKey);
        const auto artifactPath = ResolveArtifactPath(manifest, subAssetKey);
        AddResolvedAsset(artifact, assetId, "Material", subAssetKey, artifactPath);
        materialReferences.push_back(MakeAssetReference(
            assetId,
            subAssetKey));
    }

    ObjectRecord meshRenderer;
    meshRenderer.id = id;
    meshRenderer.localIdentifierInFile = NLS::Engine::MakeLocalIdentifierInFile(id);
    meshRenderer.typeName = MeshRendererTypeName();
    meshRenderer.debugName = ownerName + " MeshRenderer";
    meshRenderer.properties.push_back({"frustumBehaviour", PropertyValue::String("CULL_MODEL")});
    meshRenderer.properties.push_back({"materials", PropertyValue::Array(std::move(materialReferences))});
    return meshRenderer;
}

ObjectRecord MakeHLODProxyMeshFilterRecord(
    const ImportedScene& scene,
    const NLS::Core::ArtifactManifest& manifest,
    const ObjectId& id,
    const std::string& ownerName,
    const std::string& proxySubAssetKey,
    PrefabArtifact& artifact)
{
    const auto assetId = ResolveSubAssetId(manifest, scene.sourceAssetId, proxySubAssetKey);
    const auto artifactPath = ResolveArtifactPath(manifest, proxySubAssetKey);
    AddResolvedAsset(artifact, assetId, "Mesh", proxySubAssetKey, artifactPath);

    ObjectRecord meshFilter;
    meshFilter.id = id;
    meshFilter.localIdentifierInFile = NLS::Engine::MakeLocalIdentifierInFile(id);
    meshFilter.typeName = MeshFilterTypeName();
    meshFilter.debugName = ownerName + " MeshFilter";
    meshFilter.properties.push_back({"mesh", MakeAssetReference(assetId, proxySubAssetKey)});
    return meshFilter;
}

ObjectRecord MakeHLODProxyMeshRendererRecord(
    const ImportedScene& scene,
    const NLS::Core::ArtifactManifest& manifest,
    const ObjectId& id,
    const std::string& ownerName,
    const std::string& proxyMaterialKey,
    PrefabArtifact& artifact)
{
    PropertyValue::ArrayValue materialReferences;
    if (!proxyMaterialKey.empty())
    {
        const auto subAssetKey = std::string("material:") + proxyMaterialKey;
        const auto assetId = ResolveSubAssetId(manifest, scene.sourceAssetId, subAssetKey);
        const auto artifactPath = ResolveArtifactPath(manifest, subAssetKey);
        AddResolvedAsset(artifact, assetId, "Material", subAssetKey, artifactPath);
        materialReferences.push_back(MakeAssetReference(
            assetId,
            subAssetKey));
    }

    ObjectRecord meshRenderer;
    meshRenderer.id = id;
    meshRenderer.localIdentifierInFile = NLS::Engine::MakeLocalIdentifierInFile(id);
    meshRenderer.typeName = MeshRendererTypeName();
    meshRenderer.debugName = ownerName + " MeshRenderer";
    meshRenderer.properties.push_back({"frustumBehaviour", PropertyValue::String("CULL_MODEL")});
    // The proxy mesh has one material slot at index 0; the plan's material key
    // resolves to the same artifact the children use.
    meshRenderer.properties.push_back({"materials", PropertyValue::Array(std::move(materialReferences))});
    return meshRenderer;
}

void AddRecordMapping(PrefabArtifact& artifact, const ObjectId& sourceObject)
{
    artifact.sourceToRuntimeObject.emplace(
        sourceObject,
        ObjectId(NLS::Guid::NewDeterministic("GeneratedModelPrefab.Runtime:" + sourceObject.GetGuid().ToString())));
}

void AddGeneratedRecords(
    const ImportedScene& scene,
    const NLS::Core::ArtifactManifest& manifest,
    const GeneratedModelPrefabBuildContext& buildContext,
    const ImportedSceneNode& node,
    const ObjectId& gameObjectId,
    const ObjectId& parentId,
    const std::vector<ObjectId>& childIds,
    ObjectGraphDocument& graph,
    PrefabArtifact& artifact)
{
    const auto nodeName = ReadableName(node);
    const auto transformId = MakeObjectId(scene, "component:" + node.sourceKey + ":transform");

    std::vector<ObjectId> components {transformId};
    std::vector<ObjectId> ownedChildIds = childIds;

    const auto hasMesh = !node.meshKey.empty();
    const auto meshRecordIt = hasMesh
        ? buildContext.meshesBySourceKey.find(node.meshKey)
        : buildContext.meshesBySourceKey.end();
    const auto* meshRecord = meshRecordIt != buildContext.meshesBySourceKey.end()
        ? meshRecordIt->second
        : nullptr;
    const auto splitPrimitiveMesh = meshRecord != nullptr && NLS::Render::RequiresPrimitiveMeshAssets(scene, *meshRecord);
    const auto meshFilterId = MakeObjectId(scene, "component:" + node.sourceKey + ":mesh-filter");
    const auto meshRendererId = MakeObjectId(scene, "component:" + node.sourceKey + ":mesh-renderer");
    if (hasMesh && !splitPrimitiveMesh)
    {
        components.push_back(meshFilterId);
        components.push_back(meshRendererId);
    }
    if (splitPrimitiveMesh)
    {
        for (size_t primitiveIndex = 0u; primitiveIndex < meshRecord->primitives.size(); ++primitiveIndex)
        {
            ownedChildIds.push_back(MakeObjectId(
                scene,
                "node:" + node.sourceKey + ":primitive:" + std::to_string(primitiveIndex)));
        }
    }
    const std::vector<NLS::Render::HlodProxyClusterPlan>* hlodClusters = nullptr;
    if (!hasMesh)
    {
        const auto clustersIt = buildContext.hlodProxyClustersByNode.find(node.sourceKey);
        if (clustersIt != buildContext.hlodProxyClustersByNode.end() && !clustersIt->second.empty())
            hlodClusters = &clustersIt->second;
    }
    const bool hasHLODProxy = hlodClusters != nullptr;
    std::vector<ObjectId> hlodProxyObjectIds;
    if (hasHLODProxy)
    {
        hlodProxyObjectIds.reserve(hlodClusters->size());
        for (const auto& cluster : *hlodClusters)
        {
            const auto proxyObjectId = MakeObjectId(
                scene,
                "node:" + node.sourceKey + ":hlod-proxy:" + cluster.clusterKey);
            hlodProxyObjectIds.push_back(proxyObjectId);
        }
        ownedChildIds.insert(ownedChildIds.end(), hlodProxyObjectIds.begin(), hlodProxyObjectIds.end());
    }

    ObjectRecord gameObject;
    gameObject.id = gameObjectId;
    gameObject.localIdentifierInFile = NLS::Engine::MakeLocalIdentifierInFile(gameObjectId);
    gameObject.typeName = GameObjectTypeName();
    gameObject.debugName = nodeName;
    gameObject.debugPath = "/" + nodeName;
    gameObject.properties.push_back({"active", PropertyValue::Bool(true)});
    gameObject.properties.push_back({"children", MakeOwnedArray(ownedChildIds)});
    gameObject.properties.push_back({"components", MakeOwnedArray(components)});
    gameObject.properties.push_back({"name", PropertyValue::String(nodeName)});
    gameObject.properties.push_back({
        "parent",
        parentId.IsValid()
            ? PropertyValue::ObjectReference(ObjectIdentifier::LocalObject(
                NLS::Engine::MakeLocalIdentifierInFile(parentId)))
            : PropertyValue::Null()
    });
    gameObject.properties.push_back({"sourceObjectKey", PropertyValue::String(node.sourceKey)});
    gameObject.properties.push_back({"tag", PropertyValue::String({})});
    if (hasHLODProxy)
    {
        gameObject.properties.push_back({
            GeneratedModelPrefabHLODSchema::PropertyName,
            MakeImportedHierarchyHLODMetadata(node, *hlodClusters)
        });
    }

    graph.objects.push_back(std::move(gameObject));
    graph.objects.push_back(MakeTransformRecord(node, transformId, nodeName));
    AddRecordMapping(artifact, gameObjectId);
    AddRecordMapping(artifact, transformId);

    if (hasMesh && !splitPrimitiveMesh)
    {
        graph.objects.push_back(MakeMeshFilterRecord(
            scene,
            manifest,
            meshFilterId,
            nodeName,
            node.meshKey,
            artifact));
        graph.objects.push_back(MakeMeshRendererRecord(
            scene,
            manifest,
            meshRendererId,
            nodeName,
            node.meshKey,
            artifact));
        AddRecordMapping(artifact, meshFilterId);
        AddRecordMapping(artifact, meshRendererId);
    }

    if (splitPrimitiveMesh)
    {
        for (size_t primitiveIndex = 0u; primitiveIndex < meshRecord->primitives.size(); ++primitiveIndex)
        {
            ImportedSceneNode primitiveNode;
            primitiveNode.sourceKey = node.sourceKey + ":primitive:" + std::to_string(primitiveIndex);
            primitiveNode.name = nodeName + " Primitive " + std::to_string(primitiveIndex);
            primitiveNode.meshKey = NLS::Render::BuildPrimitiveMeshSourceKey(node.meshKey, primitiveIndex);
            primitiveNode.scale = {1.0, 1.0, 1.0};

            AddGeneratedRecords(
                scene,
                manifest,
                buildContext,
                primitiveNode,
                MakeObjectId(scene, "node:" + primitiveNode.sourceKey),
                gameObjectId,
                {},
                graph,
                artifact);
        }
    }

    if (hasHLODProxy)
    {
        for (size_t clusterIndex = 0u; clusterIndex < hlodClusters->size(); ++clusterIndex)
        {
            const auto& cluster = (*hlodClusters)[clusterIndex];
            const auto proxySubAssetKey =
                NLS::Render::BuildHlodProxySubAssetKey(cluster.clusterKey);
            // The proxy owns its own transform/filter/renderer, so its component
            // ids must never collide with the owner node's `component:<owner>:...`.
            // A single cluster still gets an explicit `:hlod-proxy` segment; extra
            // clusters append their cluster key.
            const auto proxySuffix = hlodClusters->size() == 1u
                ? std::string(":hlod-proxy")
                : ":hlod-proxy:" + cluster.clusterKey;
            // A single cluster keeps the legacy `__HLODProxy_<node>` display name
            // for scene readability; additional clusters get a stable suffix.
            const auto proxyName = "__HLODProxy_" + nodeName +
                (hlodClusters->size() == 1u ? std::string {} : "_" + cluster.clusterKey);
            const auto proxyTransformId = MakeObjectId(
                scene,
                "component:" + node.sourceKey + proxySuffix + ":transform");
            const auto proxyMeshFilterId = MakeObjectId(
                scene,
                "component:" + node.sourceKey + proxySuffix + ":mesh-filter");
            const auto proxyMeshRendererId = MakeObjectId(
                scene,
                "component:" + node.sourceKey + proxySuffix + ":mesh-renderer");

            ObjectRecord proxyObject;
            proxyObject.id = hlodProxyObjectIds[clusterIndex];
            proxyObject.localIdentifierInFile =
                NLS::Engine::MakeLocalIdentifierInFile(proxyObject.id);
            proxyObject.typeName = GameObjectTypeName();
            proxyObject.debugName = proxyName;
            proxyObject.debugPath = "/" + nodeName + "/" + proxyName;
            proxyObject.properties.push_back({"active", PropertyValue::Bool(false)});
            proxyObject.properties.push_back({"children", MakeOwnedArray({})});
            proxyObject.properties.push_back({"components", MakeOwnedArray({
                proxyTransformId,
                proxyMeshFilterId,
                proxyMeshRendererId
            })});
            proxyObject.properties.push_back({"name", PropertyValue::String(proxyName)});
            proxyObject.properties.push_back({
                "parent",
                PropertyValue::ObjectReference(ObjectIdentifier::LocalObject(
                    NLS::Engine::MakeLocalIdentifierInFile(gameObjectId)))
            });
            proxyObject.properties.push_back({"sourceObjectKey", PropertyValue::String(proxySubAssetKey)});
            proxyObject.properties.push_back({"tag", PropertyValue::String({})});

            ImportedSceneNode proxyNode;
            proxyNode.sourceKey = node.sourceKey + proxySuffix;
            proxyNode.name = proxyName;
            proxyNode.scale = {1.0, 1.0, 1.0};
            graph.objects.push_back(std::move(proxyObject));
            graph.objects.push_back(MakeTransformRecord(proxyNode, proxyTransformId, proxyName));
            graph.objects.push_back(MakeHLODProxyMeshFilterRecord(
                scene,
                manifest,
                proxyMeshFilterId,
                proxyName,
                proxySubAssetKey,
                artifact));
            graph.objects.push_back(MakeHLODProxyMeshRendererRecord(
                scene,
                manifest,
                proxyMeshRendererId,
                proxyName,
                cluster.materialKey,
                artifact));
            AddRecordMapping(artifact, hlodProxyObjectIds[clusterIndex]);
            AddRecordMapping(artifact, proxyTransformId);
            AddRecordMapping(artifact, proxyMeshFilterId);
            AddRecordMapping(artifact, proxyMeshRendererId);
        }
    }
}
}

PrefabImportResult BuildGeneratedModelPrefab(
    const ImportedScene& scene,
    const std::vector<GeneratedSceneSubAsset>&,
    const NLS::Core::ArtifactManifest& manifest)
{
    // Standalone callers (tests, scripted paths) have no precomputed plan, so
    // plan here respecting the import setting.
    std::vector<NLS::Render::HlodProxyClusterPlan> hlodProxyPlans;
    if (scene.importSettings.generateHlodProxies)
        hlodProxyPlans = NLS::Render::BuildImportedHlodProxyClusterPlans(scene);
    return BuildGeneratedModelPrefab(scene, {}, manifest, hlodProxyPlans);
}

PrefabImportResult BuildGeneratedModelPrefab(
    const ImportedScene& scene,
    const std::vector<GeneratedSceneSubAsset>&,
    const NLS::Core::ArtifactManifest& manifest,
    const std::vector<NLS::Render::HlodProxyClusterPlan>& hlodProxyPlans)
{
    NLS::Base::PerformanceStageScope buildStage(
        NLS::Base::PerformanceStageDomain::Prefab,
        "BuildGeneratedModelPrefab");
    PrefabImportResult result;
    result.artifact.assetId = scene.sourceAssetId;
    result.artifact.generatedModelPrefab = true;
    result.artifact.graph.format = "Nullus.ObjectGraph.Prefab";
    result.artifact.graph.version = 2;
    result.artifact.graph.documentId = NLS::Guid::NewDeterministic(MakeLabel(scene, "document"));

    if ((!scene.skins.empty() || !scene.animations.empty()) && !scene.animationData)
    {
        AddDiagnostic(
            result.diagnostics,
            "runtime-skinning-component-missing",
            "Imported skeleton, skin, or animation data is preserved as artifacts but static generated prefabs cannot play it until runtime skinning components exist.");
    }

    if (!scene.morphTargets.empty())
    {
        AddDiagnostic(
            result.diagnostics,
            "runtime-morph-component-missing",
            "Imported morph target data is preserved as artifacts but static generated prefabs cannot play it until runtime morph components exist.");
    }

    std::vector<ImportedSceneNode> nodes = scene.nodes;
    if (nodes.empty())
        nodes.push_back({"scene/root", scene.sceneKey.empty() ? std::string("Imported Model") : scene.sceneKey, "", "", ""});
    const auto buildContext = BuildGeneratedModelPrefabBuildContext(scene, nodes, manifest, hlodProxyPlans);
    buildStage.AddCounter("nodeCount", static_cast<uint64_t>(nodes.size()));
    buildStage.AddCounter("meshIndexCount", static_cast<uint64_t>(buildContext.meshesBySourceKey.size()));
    buildStage.AddCounter(
        "directMeshChildParentIndexCount",
        static_cast<uint64_t>(buildContext.directMeshChildKeysByParent.size()));
    buildStage.AddCounter(
        "hlodProxyIndexCount",
        static_cast<uint64_t>(buildContext.hlodProxyClustersByNode.size()));

    std::unordered_map<std::string, ObjectId> nodeObjectIds;
    for (const auto& node : nodes)
        nodeObjectIds.emplace(node.sourceKey, MakeObjectId(scene, "node:" + node.sourceKey));

    std::unordered_map<std::string, std::vector<ObjectId>> childObjectIds;
    for (const auto& node : nodes)
    {
        if (node.parentKey.empty())
            continue;

        const auto foundParent = nodeObjectIds.find(node.parentKey);
        const auto foundChild = nodeObjectIds.find(node.sourceKey);
        if (foundParent != nodeObjectIds.end() && foundChild != nodeObjectIds.end())
            childObjectIds[node.parentKey].push_back(foundChild->second);
    }

    std::vector<const ImportedSceneNode*> roots;
    std::unordered_set<std::string> nodeKeys;
    for (const auto& node : nodes)
        nodeKeys.insert(node.sourceKey);
    for (const auto& node : nodes)
    {
        if (node.parentKey.empty() || nodeKeys.find(node.parentKey) == nodeKeys.end())
            roots.push_back(&node);
    }

    if (roots.size() > 1u)
    {
        const auto syntheticRootId = MakeObjectId(scene, "node:__generated_root");
        result.artifact.graph.root = syntheticRootId;

        std::vector<ObjectId> rootChildren;
        rootChildren.reserve(roots.size());
        for (const auto* root : roots)
            rootChildren.push_back(nodeObjectIds[root->sourceKey]);

        ImportedSceneNode syntheticRoot;
        syntheticRoot.sourceKey = "__generated_root";
        syntheticRoot.name = scene.sceneKey.empty() ? "Imported Model" : scene.sceneKey;
        AddGeneratedRecords(
            scene,
            manifest,
            buildContext,
            syntheticRoot,
            syntheticRootId,
            ObjectId(),
            rootChildren,
            result.artifact.graph,
            result.artifact);
    }
    else
    {
        const auto* root = roots.empty() ? &nodes.front() : roots.front();
        result.artifact.graph.root = nodeObjectIds[root->sourceKey];
    }

    std::unordered_set<std::string> syntheticRootChildren;
    for (const auto* root : roots)
        syntheticRootChildren.insert(root->sourceKey);
    const ImportedSceneNode* singleRoot = roots.size() == 1u ? roots.front() : nullptr;

    for (const auto& node : nodes)
    {
        const auto gameObjectId = nodeObjectIds[node.sourceKey];
        ObjectId parentId;
        const auto foundParent = nodeObjectIds.find(node.parentKey);
        if (foundParent != nodeObjectIds.end())
        {
            parentId = foundParent->second;
        }
        else if (roots.size() > 1u && syntheticRootChildren.find(node.sourceKey) != syntheticRootChildren.end())
        {
            parentId = result.artifact.graph.root;
        }

        const auto displayNode = DisplayNodeForGeneratedRecord(scene, node, singleRoot);
        AddGeneratedRecords(
            scene,
            manifest,
            buildContext,
            displayNode,
            gameObjectId,
            parentId,
            childObjectIds[node.sourceKey],
            result.artifact.graph,
            result.artifact);

        if (!node.skinKey.empty() && buildContext.skinSourceKeys.find(node.skinKey) == buildContext.skinSourceKeys.end())
        {
            AddDiagnostic(
                result.diagnostics,
                "missing-skin-binding",
                "Imported node references a skin key that was not present in the converted scene.");
        }
    }

    if(scene.animationData)
    {
        auto& graph=result.artifact.graph;const auto animatorId=MakeObjectId(scene,"component:animation-controller");
        auto attach=[&](const ObjectId& owner,const ObjectId& component)
        {for(auto& record:graph.objects)if(record.id==owner)for(auto& property:record.properties)if(property.name=="components")property.value.GetMutableArray().push_back(PropertyValue::OwnedReference(component));};
        ObjectRecord animator;animator.id=animatorId;animator.localIdentifierInFile=MakeLocalIdentifierInFile(animatorId);
        animator.typeName=NLS_TYPEOF(AnimatorComponent).GetName();animator.debugName="Animator";
        const auto animationKey=!scene.animationData->clips.empty()?"animation:"+scene.animationData->clips.front().id:
            !scene.skeletons.empty()?"skeleton:"+scene.skeletons.front().sourceKey:std::string{};
        if(!animationKey.empty())
        {
            animator.properties.push_back({"animation",MakeAssetReference(scene.sourceAssetId,animationKey)});
            AddResolvedAsset(result.artifact,scene.sourceAssetId,"Animation",animationKey,ResolveArtifactPath(manifest,animationKey));
        }
        attach(graph.root,animatorId);graph.objects.push_back(std::move(animator));AddRecordMapping(result.artifact,animatorId);
        for(const auto& mesh:scene.animationData->meshes)
        {
            const auto binding=std::find_if(scene.animationData->skins.begin(),scene.animationData->skins.end(),[&](const auto& skin){return skin.id==mesh.skin;});
            if(binding==scene.animationData->skins.end())continue;
            std::string ownerKey=binding->meshNode;const auto node=std::find_if(scene.nodes.begin(),scene.nodes.end(),[&](const auto& n){return n.sourceKey==ownerKey;});
            if(node==scene.nodes.end())continue;
            const auto record=std::find_if(scene.meshes.begin(),scene.meshes.end(),[&](const auto& m){return m.sourceKey==node->meshKey;});
            if (record != scene.meshes.end() && NLS::Render::RequiresPrimitiveMeshAssets(scene, *record))
            {const auto end=mesh.id.rfind("/node/");const auto primitive=NLS::Render::ParsePrimitiveMeshSourceKey(mesh.id.substr(0,end));if(primitive)ownerKey+=":primitive:"+std::to_string(primitive->second);}
            const auto ownerId=MakeObjectId(scene,"node:"+ownerKey);const auto id=MakeObjectId(scene,"component:"+mesh.id+":skinned-renderer");
            const auto key="skinned-mesh:"+mesh.id;ObjectRecord renderer;renderer.id=id;renderer.localIdentifierInFile=MakeLocalIdentifierInFile(id);
            renderer.typeName=NLS_TYPEOF(SkinnedMeshRenderer).GetName();renderer.debugName=mesh.name+" Skinned Mesh";
            renderer.properties.push_back({"mesh",MakeAssetReference(scene.sourceAssetId,key)});
            renderer.properties.push_back({"animator",PropertyValue::ObjectReference(ObjectIdentifier::LocalObject(MakeLocalIdentifierInFile(animatorId)))});
            attach(ownerId,id);graph.objects.push_back(std::move(renderer));AddRecordMapping(result.artifact,id);
            AddResolvedAsset(result.artifact,scene.sourceAssetId,"Animation",key,ResolveArtifactPath(manifest,key));
        }
    }
    const auto graphDiagnostics = result.artifact.Validate();
    buildStage.AddCounter("objectCount", static_cast<uint64_t>(result.artifact.graph.objects.size()));
    for (const auto& diagnostic : graphDiagnostics.GetItems())
        result.diagnostics.Add(diagnostic);
    if (!graphDiagnostics.HasErrors() && result.artifact.validationDiagnostics)
        result.artifact.validationFingerprint = BuildPrefabArtifactValidationFingerprint(result.artifact);

    return result;
}
}
