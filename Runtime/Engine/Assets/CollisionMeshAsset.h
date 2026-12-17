#pragma once

#include "EngineDef.h"
#include "Assets/Asset.h"
#include <Reflection/Object.h>
#include <Reflection/Macros.h>
#include <Serialize/ObjectRef.h>
#include <Physics/CollisionMesh.h>
#include <Core/ResourceManagement/ResourceHandle.h>
#include <filesystem>
#include "Assets/CollisionMeshAsset.generated.h"
#include <memory>
#include <mutex>

namespace NLS::Engine
{
struct LoadedArtifact;
struct AssetLoadError;

// Reflected authoring settings with bulk geometry kept in the physics codec.
STRUCT(CollisionMeshDefinition) : Core::BuiltinAsset<Core::AssetType::CollisionMesh>
{
    GENERATED_BODY()

    PROPERTY() uint32_t version = 1u;
    PROPERTY() std::string kind = "convex";
    PROPERTY() uint32_t rows = 0u;
    PROPERTY() uint32_t columns = 0u;
    PROPERTY() float rowSpacing = 1.0f;
    PROPERTY() float columnSpacing = 1.0f;
    PROPERTY() Maths::Vector3 bakeScale {1, 1, 1};
    PROPERTY() bool weldVertices = false;
    PROPERTY() float weldTolerance = 0.001f;
    PROPERTY() uint32_t convexVertexLimit = 255u;

    std::vector<Maths::Vector3> vertices;
    std::vector<uint32_t> indices;
    std::vector<float> heights;

    NLS_ENGINE_API void Transfer(Core::ObjectArchive& archive) override;
};

struct CollisionMeshVersion
{
    using AssetDefinition = CollisionMeshDefinition;
    static NLS_ENGINE_API std::shared_ptr<CollisionMeshVersion> DecodeArtifact(
        const LoadedArtifact& artifact, AssetLoadError& error);
    std::shared_ptr<const Physics::CookedCollisionMesh> mesh;
};

CLASS(NLS_ENGINE_API CollisionMeshAsset) : public NLS::Object
{
public:
    GENERATED_BODY()
    std::shared_ptr<const Physics::CookedCollisionMesh> Capture() const;
    bool SetVersion(Core::ResourceHandle<CollisionMeshVersion> version);
private:
    std::shared_ptr<const Physics::CookedCollisionMesh> m_mesh;
    Core::ResourceHandle<CollisionMeshVersion> m_version;
    mutable std::mutex m_mutex;
};
NLS_ENGINE_API std::shared_ptr<CollisionMeshAsset> LoadCollisionMeshAsset(const ObjectIdentifier& identifier,std::string& error);
}
