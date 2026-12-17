#pragma once

#include "Assets/ArtifactManifest.h"
#include "Assets/AssetId.h"
#include "EngineDef.h"
#include "Serialize/ObjectGraphDocument.h"
#include "Serialize/ObjectGraphInstantiator.h"
#include "Serialize/SerializationDiagnostic.h"
#include "SceneSystem/Scene.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace NLS::Engine
{
struct PrefabResolvedAsset
{
    NLS::Core::AssetId assetId;
    std::string expectedType;
    std::string subAssetKey;
    std::string artifactPath;
};

struct NLS_ENGINE_API PrefabArtifact
{
    NLS::Core::AssetId assetId;
    ObjectGraphDocument graph;
    bool generatedModelPrefab = false;
    std::vector<NLS::Core::AssetId> baseChain;
    std::vector<PrefabResolvedAsset> resolvedAssets;
    std::unordered_map<ObjectId, ObjectId> sourceToRuntimeObject;
    mutable std::shared_ptr<const ObjectGraphDocument> runtimeResolvedGraph;
    mutable uint64_t runtimeResolvedGraphFingerprint = 0u;
    mutable std::shared_ptr<const ObjectGraphInstantiator::PrefabInstantiatePlan> instantiatePlan;
    mutable uint64_t instantiatePlanFingerprint = 0u;
    mutable std::shared_ptr<const SerializationDiagnosticList> validationDiagnostics;
    mutable uint64_t validationFingerprint = 0u;

    const ObjectId* FindRuntimeObject(const ObjectId& sourceObject) const;
    SerializationDiagnosticList Validate() const;
    SerializationDiagnosticList Validate(uint64_t fingerprint) const;
};

struct PrefabImportResult
{
    PrefabArtifact artifact;
    SerializationDiagnosticList diagnostics;
};

struct PrefabImportOptions
{
    bool trustResolvedAssets = false;
    bool trustGraphValidation = false;
    std::string trustedGraphValidationFingerprint;
    std::vector<PrefabResolvedAsset> trustedGraphValidationResolvedAssets;
};

NLS_ENGINE_API std::vector<ObjectIdentifier> CollectPrefabAssetReferences(
    const ObjectGraphDocument& graph);

NLS_ENGINE_API std::string ExtractPrefabAssetReferenceSubAssetKeyHint(
    const std::string& referencePath);

NLS_ENGINE_API std::vector<PrefabResolvedAsset> BuildPrefabResolvedAssetsFromReferences(
    const ObjectGraphDocument& graph);

NLS_ENGINE_API std::vector<PrefabResolvedAsset> BuildPrefabResolvedAssetsFromReferences(
    const ObjectGraphDocument& graph,
    const std::vector<PrefabResolvedAsset>& existingResolvedAssets);

NLS_ENGINE_API void RefreshPrefabResolvedAssetsFromReferences(PrefabArtifact& artifact);

NLS_ENGINE_API std::string PrefabResolvedAssetTypeForArtifactType(
    NLS::Core::ArtifactType type);

NLS_ENGINE_API std::vector<PrefabResolvedAsset> BuildPrefabValidationResolvedAssetsFromManifest(
    const NLS::Core::ArtifactManifest& manifest);

NLS_ENGINE_API uint64_t BuildPrefabRuntimeResolvedGraphFingerprint(const PrefabArtifact& artifact);

NLS_ENGINE_API uint64_t BuildPrefabArtifactValidationFingerprint(const PrefabArtifact& artifact);

NLS_ENGINE_API std::string FindPrefabValidationProofFingerprint(
    const std::vector<NLS::Core::AssetDependencyRecord>& dependencies,
    std::string_view prefabSubAssetKey);

struct PrefabArtifactInstantiationResult
{
    NLS::Engine::GameObject* root = nullptr;
    std::unordered_map<ObjectId, ObjectId> sourceToInstance;
    std::unordered_map<NLS::Engine::GameObject*, ObjectId> sourceByInstanceObject;
    SerializationDiagnosticList diagnostics;
};

enum class PrefabOverridePatchKind
{
    Property,
    DefaultOverride,
    AddedComponent,
    RemovedComponent,
    ReorderedComponent,
    AddedGameObject,
    RemovedGameObject,
    ReorderedGameObject,
    NestedPrefab,
    RemovedObject,
    Unknown
};

struct PrefabPropertyModification
{
    ObjectId sourceObject;
    ObjectId instanceObject;
    std::string propertyPath;
    PatchOperation patch;
    std::optional<PropertyValue> baseValue;
    std::optional<PropertyValue> localValue;
    std::string owningPrefabLayer;
    bool defaultOverride = false;
};

NLS_ENGINE_API PrefabImportResult ImportPrefabArtifact(
    const std::string& sourceText,
    NLS::Core::AssetId assetId);

NLS_ENGINE_API PrefabImportResult ImportPrefabArtifact(
    const std::string& sourceText,
    NLS::Core::AssetId assetId,
    std::vector<PrefabResolvedAsset> resolvedAssets);

NLS_ENGINE_API PrefabImportResult ImportPrefabArtifact(
    const std::string& sourceText,
    NLS::Core::AssetId assetId,
    std::vector<PrefabResolvedAsset> resolvedAssets,
    PrefabImportOptions options);

NLS_ENGINE_API PrefabArtifactInstantiationResult InstantiatePrefabArtifact(
    PrefabArtifact& artifact,
    Scene& scene);

NLS_ENGINE_API PrefabArtifactInstantiationResult InstantiatePrefabArtifact(
    const PrefabArtifact& artifact,
    Scene& scene);

NLS_ENGINE_API PrefabArtifactInstantiationResult InstantiatePrefabArtifact(
    PrefabArtifact& artifact,
    Scene& scene,
    const LoadPolicy& policy);

NLS_ENGINE_API PrefabArtifactInstantiationResult InstantiatePrefabArtifact(
    const PrefabArtifact& artifact,
    Scene& scene,
    const LoadPolicy& policy);

NLS_ENGINE_API SerializationDiagnosticList ValidatePrefabBaseChains(
    const std::vector<PrefabArtifact>& artifacts);

NLS_ENGINE_API std::vector<PatchOperation> NormalizePrefabOverridePatches(
    const std::vector<PatchOperation>& patches);

NLS_ENGINE_API PrefabOverridePatchKind ClassifyPrefabOverridePatch(
    const PatchOperation& patch,
    bool includeDefaultOverrides);

NLS_ENGINE_API std::optional<PropertyValue> ReadPrefabPropertyValue(
    const PrefabArtifact& artifact,
    const ObjectId& object,
    const std::string& propertyPath);

NLS_ENGINE_API PrefabPropertyModification BuildPrefabPropertyModification(
    const PrefabArtifact& artifact,
    const ObjectId& sourceObject,
    const ObjectId& instanceObject,
    std::string propertyPath,
    PatchOperation patch,
    std::string owningPrefabLayer,
    bool includeDefaultOverrides);

NLS_ENGINE_API std::vector<NLS::Core::AssetId> ExtractNestedPrefabDependencies(
    const PrefabArtifact& artifact);

NLS_ENGINE_API SerializationDiagnosticList ValidateNestedPrefabDependencies(
    const std::vector<PrefabArtifact>& artifacts);
}
