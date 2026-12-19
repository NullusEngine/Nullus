#include "PhysicsMaterial.h"
#include "CollisionMeshAsset.h"
#include "PhysicsShapeAsset.h"
#include "PhysicsAssetCompiler.h"
#include "PhysicsAssetReadScope.h"
#include "AssetLoadService.h"
#include "Serialize/ObjectReferenceResolver.h"
#include <Core/ServiceLocator.h>

namespace NLS::Engine
{
namespace
{
thread_local uint32_t physicsReadDepth = 0;
thread_local AssetLoadService* physicsReadService = nullptr;
thread_local std::shared_ptr<const RuntimeAssetDatabase> physicsReadSnapshot;

bool ValidatePhysicsPayload(const LoadedArtifact& artifact, AssetLoadError& error)
{
    const auto schema = std::string(Core::ArtifactSchemaName(artifact.entry.artifactType));
    const auto& key = artifact.snapshot && artifact.snapshot->PlayerFiles() ? artifact.entry.subAssetKey : artifact.container.metadata.subAssetKey;
    if (schema.empty() || key != schema + ":main" || artifact.container.payload.size() > 65u * 1024u * 1024u)
    {
        error = {AssetLoadErrorCode::IdentityMismatch, "Physics artifact identity or size is invalid."};
        return false;
    }
    return true;
}

template<class Definition>
bool DecodePhysicsDefinition(const LoadedArtifact& artifact, Definition& definition, AssetLoadError& error)
{
    if (!ValidatePhysicsPayload(artifact, error))
        return false;
    const auto* descriptor = Core::AssetTypeRegistry::Get().FindDefinition(meta::GetStaticTypeKey<Definition>());
    if (!descriptor || !descriptor->definition)
    {
        error = {AssetLoadErrorCode::CodecUnavailable, "Physics asset definition is not registered."};
        return false;
    }
    const auto& binding = *descriptor->definition;
    meta::Variant target(definition, meta::variant_policy::NoCopy{});
    return AssetLoadService::DecodeStructuredValue(target, artifact, {descriptor->Id(), artifact.entry.assetId, binding.schemaId, binding.schemaVersion}, error);
}

template<class Data, class Version, class Extract>
bool PublishVersion(std::mutex& mutex, Core::ResourceHandle<Version>& current,
    std::shared_ptr<const Data>& destination, Core::ResourceHandle<Version> version, Extract extract)
{
    const auto pin = version.Pin();
    if (!pin)
        return false;
    std::shared_ptr<const Data> value = extract(pin);
    if (!value)
        return false;
    std::lock_guard lock(mutex);
    if (current.Get() != pin.Get())
    {
        destination = std::move(value);
        current = std::move(version);
    }
    return true;
}

template<class Object, class Version>
std::shared_ptr<Object> LoadPhysicsObject(const ObjectIdentifier& identifier, std::string& error)
{
    auto snapshot = physicsReadDepth ? physicsReadSnapshot : nullptr;
    return LoadPublishedObject<Object, Version>(identifier, error, std::move(snapshot));
}
}

PhysicsAssetReadScope::PhysicsAssetReadScope()
{
    if (physicsReadDepth++ == 0 && Core::ServiceLocator::Contains<AssetLoadService>())
    {
        physicsReadService = &Core::ServiceLocator::Get<AssetLoadService>();
        physicsReadSnapshot = physicsReadService->BeginManifestRead();
    }
}

PhysicsAssetReadScope::~PhysicsAssetReadScope()
{
    if (--physicsReadDepth == 0)
    {
        if (physicsReadService && physicsReadSnapshot)
            physicsReadService->EndManifestRead();
        physicsReadSnapshot.reset();
        physicsReadService = nullptr;
    }
}

std::shared_ptr<PhysicsMaterialData> PhysicsMaterialData::DecodeArtifact(
    const LoadedArtifact& artifact, AssetLoadError& error)
{
    PhysicsMaterialDefinition definition;
    if (!DecodePhysicsDefinition(artifact, definition, error))
        return {};
    auto result = std::make_shared<PhysicsMaterialData>();
    std::string message;
    if (!BuildPhysicsMaterialData(definition, *result, message))
    {
        error = {AssetLoadErrorCode::DecodeFailed, std::move(message)};
        return {};
    }
    return result;
}

std::shared_ptr<CollisionMeshVersion> CollisionMeshVersion::DecodeArtifact(
    const LoadedArtifact& artifact, AssetLoadError& error)
{
    if (!ValidatePhysicsPayload(artifact, error))
        return {};
    std::string message;
    auto mesh = Physics::CookedCollisionMesh::Deserialize(artifact.container.payload, message);
    if (!mesh)
    {
        error = {AssetLoadErrorCode::DecodeFailed, std::move(message)};
        return {};
    }
    auto result = std::make_shared<CollisionMeshVersion>();
    result->mesh = std::move(mesh);
    return result;
}

std::shared_ptr<PhysicsShapeVersion> PhysicsShapeVersion::DecodeArtifact(
    const LoadedArtifact& artifact, AssetLoadError& error)
{
    PhysicsShapeDefinition definition;
    if (!DecodePhysicsDefinition(artifact, definition, error))
        return {};
    std::string message;
    auto data = BuildPhysicsShapeData(definition, &artifact, message);
    if (!data)
    {
        error = {AssetLoadErrorCode::DecodeFailed, std::move(message)};
        return {};
    }
    auto result = std::make_shared<PhysicsShapeVersion>();
    result->data = std::move(data);
    return result;
}

bool PhysicsMaterial::SetVersion(Core::ResourceHandle<PhysicsMaterialData> version)
{
    return PublishVersion(m_mutex, m_version, m_data, std::move(version),
        [](const auto& pin) { return pin.Share(); });
}

std::shared_ptr<const PhysicsMaterialData> PhysicsMaterial::Capture() const
{
    std::lock_guard lock(m_mutex);
    return m_data;
}

bool CollisionMeshAsset::SetVersion(Core::ResourceHandle<CollisionMeshVersion> version)
{
    return PublishVersion(m_mutex, m_version, m_mesh, std::move(version),
        [](const auto& pin) { return pin->mesh; });
}

std::shared_ptr<const Physics::CookedCollisionMesh> CollisionMeshAsset::Capture() const
{
    std::lock_guard lock(m_mutex);
    return m_mesh;
}

bool PhysicsShapeAsset::SetVersion(Core::ResourceHandle<PhysicsShapeVersion> version)
{
    return PublishVersion(m_mutex, m_version, m_data, std::move(version),
        [](const auto& pin) { return pin->data; });
}

std::shared_ptr<const PhysicsShapeData> PhysicsShapeAsset::Capture() const
{
    std::lock_guard lock(m_mutex);
    return m_data;
}

std::shared_ptr<PhysicsMaterial> LoadPhysicsMaterial(const ObjectIdentifier& identifier, std::string& error)
{
    return LoadPhysicsObject<PhysicsMaterial, PhysicsMaterialData>(identifier, error);
}

std::shared_ptr<CollisionMeshAsset> LoadCollisionMeshAsset(const ObjectIdentifier& identifier, std::string& error)
{
    return LoadPhysicsObject<CollisionMeshAsset, CollisionMeshVersion>(identifier, error);
}

std::shared_ptr<PhysicsShapeAsset> LoadPhysicsShapeAsset(const ObjectIdentifier& identifier, std::string& error)
{
    return LoadPhysicsObject<PhysicsShapeAsset, PhysicsShapeVersion>(identifier, error);
}
}
