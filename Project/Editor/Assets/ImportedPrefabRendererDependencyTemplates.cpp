#include "Assets/ImportedPrefabRendererDependencyTemplates.h"

#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "GameObject.h"
#include "Profiling/PerformanceStageStats.h"

#include <algorithm>
#include <filesystem>
#include <unordered_map>

namespace NLS::Editor
{
namespace
{
std::unordered_map<NLS::Engine::ObjectId, const NLS::Engine::ObjectRecord*>
BuildPrefabObjectRecordIndex(const NLS::Engine::ObjectGraphDocument& graph)
{
    std::unordered_map<NLS::Engine::ObjectId, const NLS::Engine::ObjectRecord*> recordsById;
    recordsById.reserve(graph.objects.size());
    for (const auto& object : graph.objects)
        recordsById.emplace(object.id, &object);
    return recordsById;
}

const NLS::Engine::PropertyRecord* FindPrefabProperty(
    const NLS::Engine::ObjectRecord& record,
    const std::string& name)
{
    for (const auto& property : record.properties)
    {
        if (property.name == name)
            return &property;
    }
    return nullptr;
}

std::vector<NLS::Engine::ObjectId> ReadOwnedPrefabArray(
    const NLS::Engine::ObjectRecord& record,
    const std::string& propertyName)
{
    std::vector<NLS::Engine::ObjectId> ids;
    const auto* property = FindPrefabProperty(record, propertyName);
    if (!property || property->value.GetKind() != NLS::Engine::PropertyValue::Kind::Array)
        return ids;

    for (const auto& value : property->value.GetArray())
    {
        if (value.GetKind() == NLS::Engine::PropertyValue::Kind::OwnedReference)
            ids.push_back(value.GetObjectId());
    }
    return ids;
}

template<typename ComponentType>
bool PrefabComponentRecordMatches(const NLS::Engine::ObjectRecord& record)
{
    static const std::string typeName = NLS_TYPEOF(ComponentType).GetName();
    return record.typeName == typeName;
}

bool PrefabRecordIsGameObject(const NLS::Engine::ObjectRecord& record)
{
    static const std::string typeName = NLS_TYPEOF(NLS::Engine::GameObject).GetName();
    return record.typeName == typeName;
}

struct PrefabResolvedAssetIndex
{
    struct ReferenceHintMatch
    {
        const NLS::Engine::PrefabResolvedAsset* resolved = nullptr;
        bool ambiguous = false;
    };

    std::unordered_map<std::string, const NLS::Engine::PrefabResolvedAsset*> byLogicalKey;
    std::unordered_map<NLS::Core::AssetId, std::vector<const NLS::Engine::PrefabResolvedAsset*>> byAssetId;
    std::unordered_map<std::string, ReferenceHintMatch> byReferenceHint;
};

std::string MakeResolvedAssetLogicalKey(
    const NLS::Core::AssetId assetId,
    const std::string_view expectedType,
    const std::string_view subAssetKey)
{
    std::string key = assetId.ToString();
    key.push_back('|');
    key.append(expectedType);
    key.push_back('|');
    key.append(subAssetKey);
    return key;
}

std::string MakeResolvedAssetReferenceHintKey(
    const std::string_view expectedType,
    const std::string_view referenceHint)
{
    std::string key;
    key.reserve(expectedType.size() + referenceHint.size() + 1u);
    key.append(expectedType);
    key.push_back('|');
    key.append(referenceHint);
    return key;
}

std::string NormalizePrefabReferencePath(const std::string& path);

void AddResolvedAssetReferenceHint(
    PrefabResolvedAssetIndex& index,
    const NLS::Engine::PrefabResolvedAsset& resolved,
    const std::string_view referenceHint)
{
    if (referenceHint.empty())
        return;

    auto& match = index.byReferenceHint[MakeResolvedAssetReferenceHintKey(resolved.expectedType, referenceHint)];
    if (match.resolved != nullptr && match.resolved != &resolved)
    {
        match.ambiguous = true;
        return;
    }

    match.resolved = &resolved;
}

PrefabResolvedAssetIndex BuildPrefabResolvedAssetIndex(
    const NLS::Engine::PrefabArtifact& prefab)
{
    PrefabResolvedAssetIndex index;
    index.byLogicalKey.reserve(prefab.resolvedAssets.size());
    index.byAssetId.reserve(prefab.resolvedAssets.size());
    index.byReferenceHint.reserve(prefab.resolvedAssets.size() * 3u);
    for (const auto& resolved : prefab.resolvedAssets)
    {
        index.byLogicalKey.emplace(
            MakeResolvedAssetLogicalKey(resolved.assetId, resolved.expectedType, resolved.subAssetKey),
            &resolved);
        index.byAssetId[resolved.assetId].push_back(&resolved);
        AddResolvedAssetReferenceHint(index, resolved, resolved.subAssetKey);
        AddResolvedAssetReferenceHint(index, resolved, resolved.artifactPath);
        AddResolvedAssetReferenceHint(index, resolved, NormalizePrefabReferencePath(resolved.artifactPath));
    }
    return index;
}

std::string NormalizePrefabReferencePath(const std::string& path)
{
    return path.empty()
        ? std::string {}
        : std::filesystem::path(path).lexically_normal().generic_string();
}

bool PrefabResolvedAssetMatchesReferenceHint(
    const NLS::Engine::PrefabResolvedAsset& resolved,
    const std::string& referencePath,
    const std::string& normalizedReferencePath,
    const std::string_view expectedType)
{
    if (!expectedType.empty() && resolved.expectedType != expectedType)
        return false;

    if (referencePath.empty())
        return true;

    if (resolved.subAssetKey == referencePath)
        return true;

    if (resolved.artifactPath == referencePath)
        return true;

    const auto referenceSubAssetKeyHint =
        NLS::Engine::ExtractPrefabAssetReferenceSubAssetKeyHint(referencePath);
    if (!referenceSubAssetKeyHint.empty() && resolved.subAssetKey == referenceSubAssetKeyHint)
        return true;

    return !resolved.artifactPath.empty() &&
        NormalizePrefabReferencePath(resolved.artifactPath) == normalizedReferencePath;
}

bool IsBuiltinPrimitiveMeshReferencePath(const std::string& path)
{
    return path.rfind("builtin:Primitive/", 0) == 0;
}

std::optional<std::string> ResolvePrefabAssetPath(
    const PrefabResolvedAssetIndex& resolvedAssets,
    const NLS::Engine::PropertyValue& value,
    const std::string_view expectedType)
{
    if (value.GetKind() == NLS::Engine::PropertyValue::Kind::String)
    {
        const auto referencePath = NormalizePrefabReferencePath(value.GetString());
        if (referencePath.empty())
            return std::nullopt;

        const auto found = resolvedAssets.byReferenceHint.find(
            MakeResolvedAssetReferenceHintKey(expectedType, referencePath));
        if (found != resolvedAssets.byReferenceHint.end())
        {
            if (found->second.ambiguous)
                return std::nullopt;
            if (found->second.resolved)
                return found->second.resolved->artifactPath;
        }

        return referencePath;
    }

    if (value.GetKind() != NLS::Engine::PropertyValue::Kind::ObjectReference ||
        !value.GetObjectReference().guid.IsValid())
    {
        return std::nullopt;
    }

    const auto& reference = value.GetObjectReference();
    const auto assetId = NLS::Core::AssetId(reference.guid);
    const auto referencePath = NormalizePrefabReferencePath(reference.filePath);
    if (expectedType == "Mesh" && IsBuiltinPrimitiveMeshReferencePath(referencePath))
        return referencePath;

    if (!referencePath.empty() && !expectedType.empty())
    {
        if (const auto found = resolvedAssets.byLogicalKey.find(
                MakeResolvedAssetLogicalKey(assetId, expectedType, reference.filePath));
            found != resolvedAssets.byLogicalKey.end() && found->second)
        {
            return found->second->artifactPath;
        }

        if (referencePath != reference.filePath)
        {
            if (const auto found = resolvedAssets.byLogicalKey.find(
                    MakeResolvedAssetLogicalKey(assetId, expectedType, referencePath));
                found != resolvedAssets.byLogicalKey.end() && found->second)
            {
                return found->second->artifactPath;
            }
        }

        const auto subAssetKeyHint =
            NLS::Engine::ExtractPrefabAssetReferenceSubAssetKeyHint(reference.filePath);
        if (!subAssetKeyHint.empty())
        {
            const auto found = resolvedAssets.byLogicalKey.find(
                MakeResolvedAssetLogicalKey(assetId, expectedType, subAssetKeyHint));
            if (found != resolvedAssets.byLogicalKey.end() && found->second)
                return found->second->artifactPath;
        }
    }

    const NLS::Engine::PrefabResolvedAsset* candidate = nullptr;

    if (const auto foundByAssetId = resolvedAssets.byAssetId.find(assetId);
        foundByAssetId != resolvedAssets.byAssetId.end())
    {
        for (const auto* resolved : foundByAssetId->second)
        {
            if (!resolved ||
                !PrefabResolvedAssetMatchesReferenceHint(*resolved, reference.filePath, referencePath, expectedType))
            {
                continue;
            }

            if (candidate)
                return std::nullopt;

            candidate = resolved;
        }
    }

    if (candidate)
        return candidate->artifactPath;
    return std::nullopt;
}
}

std::vector<ImportedPrefabRendererDependencyTemplate> BuildImportedPrefabRendererDependencyTemplates(
    const NLS::Engine::PrefabArtifact& prefab)
{
    NLS::Base::PerformanceStageScope scope(
        NLS::Base::PerformanceStageDomain::Prefab,
        "BuildImportedPrefabRendererDependencyTemplates",
        NLS::Base::PerformanceStageThread::Main);
    std::vector<ImportedPrefabRendererDependencyTemplate> templates;
    const auto objectRecordsById = BuildPrefabObjectRecordIndex(prefab.graph);
    const auto resolvedAssetIndex = BuildPrefabResolvedAssetIndex(prefab);

    for (const auto& sourceObject : prefab.graph.objects)
    {
        if (sourceObject.state != NLS::Engine::ObjectRecordState::Alive ||
            !PrefabRecordIsGameObject(sourceObject))
        {
            continue;
        }

        ImportedPrefabRendererDependencyTemplate item;
        item.sourceObject = sourceObject.id;
        const auto sourceComponents = ReadOwnedPrefabArray(sourceObject, "components");
        for (const auto& componentId : sourceComponents)
        {
            const auto foundComponentRecord = objectRecordsById.find(componentId);
            if (foundComponentRecord == objectRecordsById.end())
                continue;

            const auto* componentRecord = foundComponentRecord->second;
            if (PrefabComponentRecordMatches<NLS::Engine::MeshFilter>(*componentRecord))
            {
                if (const auto* model = FindPrefabProperty(*componentRecord, "mesh"))
                {
                    if (auto modelPath = ResolvePrefabAssetPath(resolvedAssetIndex, model->value, "Mesh");
                        modelPath.has_value())
                    {
                        item.meshPath = std::move(*modelPath);
                    }
                }
            }
            else if (PrefabComponentRecordMatches<NLS::Engine::MeshRenderer>(*componentRecord))
            {
                if (const auto* materials = FindPrefabProperty(*componentRecord, "materials");
                    materials && materials->value.GetKind() == NLS::Engine::PropertyValue::Kind::Array)
                {
                    item.materialPaths.clear();
                    for (const auto& value : materials->value.GetArray())
                    {
                        auto materialPath = ResolvePrefabAssetPath(resolvedAssetIndex, value, "Material");
                        item.materialPaths.push_back(materialPath.value_or(std::string {}));
                    }
                }
            }
        }

        const bool hasMaterial = std::any_of(
            item.materialPaths.begin(),
            item.materialPaths.end(),
            [](const std::string& path)
            {
                return !path.empty();
            });
        if (!item.meshPath.empty() || hasMaterial)
            templates.push_back(std::move(item));
    }

    scope.AddCounter("objectCount", prefab.graph.objects.size());
    scope.AddCounter("resolvedAssetCount", prefab.resolvedAssets.size());
    scope.AddCounter("rendererDependencyTemplateCount", templates.size());
    return templates;
}
}
