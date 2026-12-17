#pragma once

#include "EngineDef.h"
#include "Assets/Asset.h"
#include <Reflection/Object.h>
#include <Reflection/Macros.h>
#include <Serialize/ObjectRef.h>
#include <Physics/PhysicsWorld.h>
#include <Core/ResourceManagement/ResourceHandle.h>
#include <filesystem>
#include "Assets/PhysicsMaterial.generated.h"
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace NLS::Engine
{
struct LoadedArtifact;
struct AssetLoadError;

// Authoring data for a physics material.  This is deliberately separate from
// PhysicsMaterial, which remains the runtime Object bound through
// PersistentManager and the existing resource lifetime path.
STRUCT(PhysicsMaterialDefinition) : Core::BuiltinAsset<Core::AssetType::PhysicsMaterial>
{
    GENERATED_BODY()

    PROPERTY() uint32_t version = 1u;
    PROPERTY() float staticFriction = 0.5f;
    PROPERTY() float dynamicFriction = 0.5f;
    PROPERTY() float restitution = 0.5f;
    PROPERTY() float friction2D = 0.5f;
    PROPERTY() float restitution2D = 0.0f;
    PROPERTY() std::string frictionCombine = "average";
    PROPERTY() std::string restitutionCombine = "average";

    NLS_ENGINE_API void Transfer(Core::ObjectArchive& archive) override;
};

struct PhysicsMaterialData
{
    using AssetDefinition = PhysicsMaterialDefinition;
    static NLS_ENGINE_API std::shared_ptr<PhysicsMaterialData> DecodeArtifact(
        const LoadedArtifact& artifact, AssetLoadError& error);
    float staticFriction=0.5f, dynamicFriction=0.5f, restitution=0.5f;
    float friction2D=0.5f, restitution2D=0;
    Physics::MaterialCombineMode frictionCombine=Physics::MaterialCombineMode::Average;
    Physics::MaterialCombineMode restitutionCombine=Physics::MaterialCombineMode::Average;
};

CLASS(NLS_ENGINE_API PhysicsMaterial) : public NLS::Object
{
public:
    GENERATED_BODY()
    std::shared_ptr<const PhysicsMaterialData> Capture() const;
    bool SetVersion(Core::ResourceHandle<PhysicsMaterialData> version);
private:
    std::shared_ptr<const PhysicsMaterialData> m_data;
    Core::ResourceHandle<PhysicsMaterialData> m_version;
    mutable std::mutex m_mutex;
};
NLS_ENGINE_API std::shared_ptr<PhysicsMaterial> LoadPhysicsMaterial(const ObjectIdentifier& identifier,std::string& error);
}
