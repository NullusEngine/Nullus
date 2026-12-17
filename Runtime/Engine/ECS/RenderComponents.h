#pragma once
#include "EngineDef.h"
#include <ECS/Core/World.h>
#include <array>
#include <functional>
#include <optional>

namespace NLS::Engine { struct ObjectIdentifier; }
namespace NLS::Engine
{
class BakingPipeline;
// Portable references name a native asset and its exact sub-asset, never an
// InstanceID, resource pointer or host filesystem path.
struct RenderAssetReference
{
    std::string guid, subAssetKey;
    bool IsNull() const { return guid.empty(); }
    bool operator==(const RenderAssetReference&) const = default;
};
struct MeshRender
{
    RenderAssetReference mesh, material;
    std::array<float, 16> userMatrix{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    std::array<float, 4> customSphere{};
    uint32_t layer = 0;
    uint8_t frustumBehaviour = 1;
    bool visible = true, affectDistanceField = false, distanceFieldMostlyStatic = true;
    // Authoring sourceObjectKey, used to match HLOD cluster child keys. Omitted
    // when empty so existing baked archives stay byte-compatible.
    std::string sourceObjectKey;
    bool operator==(const MeshRender&) const = default;
};
struct SpriteRender
{
    RenderAssetReference sprite, material;
    std::array<float, 4> color{1,1,1,1};
    std::array<float, 2> size{1,1};
    std::string sortingLayer = "Default";
    int32_t orderInLayer = 0;
    uint32_t layer = 0;
    uint8_t drawMode = 0;
    bool visible = true, flipX = false, flipY = false;
    bool operator==(const SpriteRender&) const = default;
};
// HLOD cluster scope carried by the owning node (or any ancestor). The runtime
// resolves a primitive to its nearest scope-bearing ancestor, mirroring the
// GameObject path. Empty metadata means the entity is not a scope root.
struct HlodScope
{
    std::string metadata;
    bool operator==(const HlodScope&) const = default;
};
NLS_ENGINE_API void RegisterRenderComponents(ECS::World& world);
using AuthoringRenderReferenceResolver = std::function<std::optional<RenderAssetReference>(const ObjectIdentifier&)>;
NLS_ENGINE_API std::optional<RenderAssetReference> ResolveAuthoringRenderReference(const ObjectIdentifier& identifier);
NLS_ENGINE_API void RegisterRenderBakers(BakingPipeline& pipeline, AuthoringRenderReferenceResolver resolver = {});
}
