#pragma once

#include "EngineDef.h"
#include "CollisionMeshAsset.h"
#include "PhysicsMaterial.h"
#include "PhysicsShapeAsset.h"
#include <Assets/AssetMeta.h>
#include <Assets/ArtifactWriter.h>
#include <string_view>
#include <span>

namespace NLS::Engine
{
// Pure immutable inputs. The caller owns publication and revision/cancellation checks.
NLS_ENGINE_API bool ParsePhysicsMaterial(std::string_view source,PhysicsMaterialData& data,std::string& error);
NLS_ENGINE_API bool BuildPhysicsMaterialData(
    const PhysicsMaterialDefinition& definition,
    PhysicsMaterialData& data,
    std::string& error);
NLS_ENGINE_API bool CompilePhysicsMaterialDefinition(
    std::string_view source,
    const Core::AssetId& assetId,
    const Core::AssetTypeId& assetTypeId,
    std::string_view schemaId,
    uint32_t schemaVersion,
    std::string_view targetPlatform,
    Core::ArtifactPayload& artifact,
    std::string& error);
NLS_ENGINE_API bool CompilePhysicsShapeDefinition(
    std::string_view source,
    const Core::AssetId& assetId,
    const Core::AssetTypeId& assetTypeId,
    std::string_view schemaId,
    uint32_t schemaVersion,
    std::string_view targetPlatform,
    Core::ArtifactPayload& artifact,
    std::string& error);
NLS_ENGINE_API bool CompileCollisionMeshDefinition(
    std::string_view source,
    const Core::AssetId& assetId,
    const Core::AssetTypeId& assetTypeId,
    std::string_view schemaId,
    uint32_t schemaVersion,
    std::string_view targetPlatform,
    Core::ArtifactPayload& artifact,
    std::string& error);
/**
 * @brief Validates geometry and resolves references against the owning publication.
 * @param definition Deserialized shape fields.
 * @param owner Artifact with the runtime snapshot, or null for an authored definition.
 * @param error Validation failure, cleared on success.
 * @return Immutable shape parts in stable ID order, or null on failure.
 */
std::shared_ptr<const PhysicsShapeData> BuildPhysicsShapeData(
    const PhysicsShapeDefinition& definition, const LoadedArtifact* owner, std::string& error);

NLS_ENGINE_API std::shared_ptr<const PhysicsShapeData> ParsePhysicsShape(std::string_view source,std::string& error);
NLS_ENGINE_API std::string PhysicsCookingFingerprint();
NLS_ENGINE_API bool IsPhysicsCookingTargetSupported(std::string_view target,std::string_view architecture={});
}
