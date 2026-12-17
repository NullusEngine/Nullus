#pragma once

#include <cstddef>

#include "Assets/ArtifactManifest.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Resources/Shader.h"
#include "Rendering/Resources/Texture.h"
#include "Rendering/Resources/Texture2D.h"
#include "Rendering/Resources/TextureCube.h"
#include "Assets/ParticleSystemAsset.h"
#include "Assets/AnimationAsset.h"
#include "Assets/AudioClip.h"
#include "Assets/InputActionsAsset.h"
#include "Assets/InputProfileAsset.h"
#include "Assets/SpriteAsset.h"
#include "Assets/PhysicsMaterial.h"
#include "Assets/CollisionMeshAsset.h"
#include "Assets/PhysicsShapeAsset.h"

// Asset targets that can be referenced through ObjectRef<T>. Extend this
// single table and every consumer (reflection registration, object graph
// serialization, inspector reference UI, packaging) picks the new type up.
#define NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(APPLY) \
    APPLY(NLS::Render::Texture, "Texture", NLS::Core::ArtifactType::Texture, "texture")     \
    APPLY(NLS::Render::Texture2D, "Texture2D", NLS::Core::ArtifactType::Texture, "texture") \
    APPLY(NLS::Render::TextureCube, "TextureCube", NLS::Core::ArtifactType::Texture, "texture") \
    APPLY(NLS::Render::Mesh, "Mesh", NLS::Core::ArtifactType::Mesh, "mesh")           \
    APPLY(NLS::Render::Shader, "Shader", NLS::Core::ArtifactType::Shader, "shader")       \
    APPLY(NLS::Render::Material, "Material", NLS::Core::ArtifactType::Material, "material") \
    APPLY(NLS::Engine::ParticleSystemAsset, "ParticleSystem", NLS::Core::ArtifactType::VfxSystem, "vfx-system") \
    APPLY(NLS::Engine::AnimationAsset, "Animation", NLS::Core::ArtifactType::AnimationClip, "animation") \
    APPLY(NLS::Engine::AudioClip, "AudioClip", NLS::Core::ArtifactType::Audio, "audio") \
    APPLY(NLS::Engine::InputActionsAsset, "InputActions", NLS::Core::ArtifactType::InputActions, "input-actions") \
    APPLY(NLS::Engine::InputProfileAsset, "InputProfile", NLS::Core::ArtifactType::InputProfile, "input-profile") \
    APPLY(NLS::Engine::SpriteAsset, "Sprite", NLS::Core::ArtifactType::Sprite, "sprite") \
    APPLY(NLS::Engine::PhysicsMaterial, "PhysicsMaterial", NLS::Core::ArtifactType::PhysicsMaterial, "physics-material") \
    APPLY(NLS::Engine::CollisionMeshAsset, "CollisionMesh", NLS::Core::ArtifactType::CollisionMesh, "collision-mesh") \
    APPLY(NLS::Engine::PhysicsShapeAsset, "PhysicsShape", NLS::Core::ArtifactType::PhysicsShape, "physics-shape")

namespace NLS::Engine
{
#define NLS_ENGINE_SERIALIZE_COUNT_OBJECT_REF_RESOURCE_TARGET(type, label, artifactType, subAssetPrefix) + 1u
    inline constexpr std::size_t kObjectRefResourceTargetCount =
        0u NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_ENGINE_SERIALIZE_COUNT_OBJECT_REF_RESOURCE_TARGET);
#undef NLS_ENGINE_SERIALIZE_COUNT_OBJECT_REF_RESOURCE_TARGET
}
