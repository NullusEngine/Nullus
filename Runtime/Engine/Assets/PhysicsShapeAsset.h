#pragma once

#include "EngineDef.h"
#include "Assets/Asset.h"
#include "Assets/AssetReference.h"
#include <Reflection/Object.h>
#include <Reflection/Macros.h>
#include <Serialize/ObjectRef.h>
#include <Physics/PhysicsCommandBuffer.h>
#include <Core/ResourceManagement/ResourceHandle.h>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#if !defined(__REFLECTION_PARSER__)
#include "Assets/PhysicsShapeAsset.generated.h"
#endif

namespace NLS::Engine
{
struct LoadedArtifact;
struct AssetLoadError;

STRUCT(PhysicsShapeReference)
{
    GENERATED_BODY()
    PROPERTY() Core::AssetReference asset;
    PROPERTY() int32_t fileType = static_cast<int32_t>(FileType::SerializedAssetType);
};

STRUCT(PhysicsShapePartDefinition)
{
    GENERATED_BODY()
    PROPERTY() uint32_t id = 1u;
    PROPERTY() std::string type = "box";
    PROPERTY() Maths::Vector3 position;
    PROPERTY() Maths::Vector3 scale {1, 1, 1};
    PROPERTY() Maths::Quaternion rotation = Maths::Quaternion::Identity;
    PROPERTY() Maths::Vector3 halfExtents {0.5f, 0.5f, 0.5f};
    PROPERTY() float radius = 0.5f;
    PROPERTY() float halfHeight = 0.5f;
    PROPERTY() PhysicsShapeReference material;
    PROPERTY() PhysicsShapeReference mesh;
};

STRUCT(PhysicsShapeDefinition) : Core::BuiltinAsset<Core::AssetType::PhysicsShape>
{
    GENERATED_BODY()
    PROPERTY() uint32_t version = 1u;
    PROPERTY() std::vector<PhysicsShapePartDefinition> shapes {PhysicsShapePartDefinition{}};

    FUNCTION(Inherit, Tag("AssetTypeDescriptor"))
    static Core::AssetTypeDescriptor DescribeAssetType()
    {
        auto descriptor = Core::BuiltinAsset<Core::AssetType::PhysicsShape>::DescribeAssetType();
        descriptor.capabilities = descriptor.capabilities | Core::AssetTypeCapability::EditableDefinition;
        return descriptor;
    }
    NLS_ENGINE_API void Transfer(Core::ObjectArchive& archive) override;
};

struct PhysicsShapePart
{
    uint32_t id=1;
    Physics::CollisionGeometry3D geometry;
    Maths::Vector3 position,scale{1,1,1};
    Maths::Quaternion rotation=Maths::Quaternion::Identity;
    ObjectIdentifier collisionMesh,material;
};
struct PhysicsShapeData
{
    std::vector<PhysicsShapePart> parts;
};
struct PhysicsShapeVersion
{
    using AssetDefinition = PhysicsShapeDefinition;
    static NLS_ENGINE_API std::shared_ptr<PhysicsShapeVersion> DecodeArtifact(
        const LoadedArtifact& artifact, AssetLoadError& error);
    std::shared_ptr<const PhysicsShapeData> data;
};
CLASS(NLS_ENGINE_API PhysicsShapeAsset) : public NLS::Object
{
public:
    GENERATED_BODY()
    std::shared_ptr<const PhysicsShapeData> Capture() const;
    bool SetVersion(Core::ResourceHandle<PhysicsShapeVersion> version);
private:
    std::shared_ptr<const PhysicsShapeData> m_data;
    Core::ResourceHandle<PhysicsShapeVersion> m_version;
    mutable std::mutex m_mutex;
};
NLS_ENGINE_API std::shared_ptr<PhysicsShapeAsset> LoadPhysicsShapeAsset(const ObjectIdentifier& identifier,std::string& error);
}
