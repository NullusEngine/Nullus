#include "RenderComponents.h"
#include "Baking.h"
#include <Engine/GameObject.h>
#include <Engine/Components/MeshFilter.h>
#include <Engine/Components/MeshRenderer.h>
#include <Engine/Components/SpriteRendererComponent.h>
#include <Engine/Assets/RuntimeAssetDatabase.h>
#include <Engine/Serialize/PathNamePersistentManager.h>
#include <Core/ServiceLocator.h>
#include <cmath>
#include <algorithm>

namespace NLS::Engine
{
namespace
{
using ECS::ComponentJson;
void Reference(const RenderAssetReference& value, bool optional)
{
    if (value.IsNull())
    {
        if (!optional || !value.subAssetKey.empty()) throw std::invalid_argument("Missing native ECS render asset GUID");
        return;
    }
    if (const auto* player = PathNamePersistentManager::Active())
    {
        const auto* entry = player->ResolvePrimary({{}, FileType::SerializedAssetType, value.guid});
        if (!entry || (!value.subAssetKey.empty() && value.subAssetKey != entry->subAssetKey))
            throw std::invalid_argument("Invalid packaged ECS render reference");
        return;
    }
    const auto guid = Guid::TryParse(value.guid);
    if (!guid || !guid->IsValid() || value.subAssetKey.size() > 4096)
        throw std::invalid_argument("Invalid native ECS render asset reference");
}
template<size_t N> void Finite(const std::array<float, N>& value)
{
    for (const auto item : value) if (!std::isfinite(item)) throw std::invalid_argument("Nonfinite ECS rendering value");
}
void Validate(const MeshRender& value)
{
    Reference(value.mesh, false); Reference(value.material, true);
    Finite(value.userMatrix); Finite(value.customSphere);
    if (value.layer > 31 || value.frustumBehaviour > 3 || value.customSphere[3] < 0)
        throw std::invalid_argument("Invalid ECS mesh visibility settings");
}
void Validate(const SpriteRender& value)
{
    Reference(value.sprite, false); Reference(value.material, true); Finite(value.color); Finite(value.size);
    if (value.layer > 31 || value.drawMode > 2 || value.size[0] <= 0 || value.size[1] <= 0 || value.sortingLayer.size() > 4096)
        throw std::invalid_argument("Invalid ECS Sprite settings");
}
template<class Context> ComponentJson WriteReference(const RenderAssetReference& value, const Context& context)
{
    return {{"guid", value.IsNull() ? "" : context.Resource(value.guid, {}, value.subAssetKey)}, {"sub_asset_key", value.subAssetKey}};
}
RenderAssetReference ReadReference(const ComponentJson& value, const ECS::EntityReadContext& context)
{
    RenderAssetReference result{value.at("guid").get<std::string>(), value.at("sub_asset_key").get<std::string>()};
    Reference(result, true);
    if (!result.IsNull()) context.Resource(result.guid, result.subAssetKey);
    return result;
}
uint32_t Layer(const ComponentJson& value)
{
    if (!value.is_number_integer() || value.get<int64_t>() < 0 || value.get<int64_t>() > 31)
        throw std::invalid_argument("ECS visibility layer must be in [0,31]");
    return value.get<uint32_t>();
}
uint8_t Mode(const ComponentJson& value, int maximum)
{
    if (!value.is_number_integer() || value.get<int64_t>() < 0 || value.get<int64_t>() > maximum)
        throw std::invalid_argument("Invalid ECS rendering mode");
    return value.get<uint8_t>();
}
ComponentJson MeshJson(const MeshRender& value)
{
    Validate(value);
    auto json = ComponentJson{{"mesh", {{"guid",value.mesh.guid},{"sub_asset_key",value.mesh.subAssetKey}}},
        {"material",{{"guid",value.material.guid},{"sub_asset_key",value.material.subAssetKey}}},
        {"user_matrix",value.userMatrix},{"custom_sphere",value.customSphere},{"layer",value.layer},
        {"frustum",value.frustumBehaviour},{"visible",value.visible},{"distance_field",value.affectDistanceField},
        {"mostly_static",value.distanceFieldMostlyStatic}};
    // Only write the authoring key when present, so archives without HLOD stay
    // identical to their pre-HLOD bytes.
    if (!value.sourceObjectKey.empty())
        json["source_object_key"] = value.sourceObjectKey;
    return json;
}
ComponentJson HlodScopeJson(const HlodScope& value)
{
    return ComponentJson{{"metadata", value.metadata}};
}
ComponentJson SpriteJson(const SpriteRender& value)
{
    Validate(value);
    return {{"sprite",{{"guid",value.sprite.guid},{"sub_asset_key",value.sprite.subAssetKey}}},
        {"material",{{"guid",value.material.guid},{"sub_asset_key",value.material.subAssetKey}}},
        {"color",value.color},{"size",value.size},{"sorting_layer",value.sortingLayer},{"order",value.orderInLayer},
        {"layer",value.layer},{"mode",value.drawMode},{"visible",value.visible},{"flip_x",value.flipX},{"flip_y",value.flipY}};
}
RenderAssetReference CaptureReference(const ObjectIdentifier& identifier, const BakingCaptureContext& context,
    const AuthoringRenderReferenceResolver& resolver, bool optional = false)
{
    if (!identifier.IsValid() && optional) return {};
    const auto reference = resolver(identifier);
    if (!reference) throw std::invalid_argument("Render Baking requires a persistent GUID and resolvable native sub-asset");
    Reference(*reference, false);
    context.DependsOnResource(Guid::Parse(reference->guid), reference->subAssetKey);
    return *reference;
}
template<class T> ObjectIdentifier Identifier(const ObjectRef<T>& value)
{
    ObjectIdentifier result;
    PersistentManager::Instance().InstanceIDToObjectIdentifier(value.GetInstanceID(), result);
    return result;
}
}
void RegisterRenderComponents(ECS::World& world)
{
    world.RegisterComponent<MeshRender>("Nullus.ECS.MeshRender", ECS::ComponentKind::Enableable);
    world.RegisterComponent<SpriteRender>("Nullus.ECS.SpriteRender", ECS::ComponentKind::Enableable);
    world.RegisterComponent<HlodScope>("Nullus.ECS.HlodScope", ECS::ComponentKind::Enableable);
    if (!world.GetRegistry().GetCodec(world.GetComponentType<HlodScope>().id))
        ECS::RegisterComponentCodec<HlodScope>(world.GetRegistry(),
            [](const HlodScope& value, const auto&) { return HlodScopeJson(value); },
            [](HlodScope& value, const ComponentJson& json, const auto&)
            {
                value.metadata = json.contains("metadata") ? json.at("metadata").get<std::string>() : std::string{};
            });
    if (!world.GetRegistry().GetCodec(world.GetComponentType<MeshRender>().id))
        ECS::RegisterComponentCodec<MeshRender>(world.GetRegistry(),
            [](const MeshRender& value, const auto& context)
            { auto json = MeshJson(value); json["mesh"] = WriteReference(value.mesh, context); json["material"] = WriteReference(value.material, context); return json; },
            [](MeshRender& value, const ComponentJson& json, const auto& context)
            {
                value.mesh = ReadReference(json.at("mesh"), context); value.material = ReadReference(json.at("material"), context);
                value.userMatrix = json.at("user_matrix").get<std::array<float,16>>();
                value.customSphere = json.at("custom_sphere").get<std::array<float,4>>(); value.layer = Layer(json.at("layer"));
                value.frustumBehaviour = Mode(json.at("frustum"), 3); value.visible = json.at("visible").get<bool>();
                value.affectDistanceField = json.at("distance_field").get<bool>(); value.distanceFieldMostlyStatic = json.at("mostly_static").get<bool>();
                value.sourceObjectKey = json.contains("source_object_key")
                    ? json.at("source_object_key").get<std::string>() : std::string{};
                Validate(value);
            });
    if (!world.GetRegistry().GetCodec(world.GetComponentType<SpriteRender>().id))
        ECS::RegisterComponentCodec<SpriteRender>(world.GetRegistry(),
            [](const SpriteRender& value, const auto& context)
            { auto json = SpriteJson(value); json["sprite"] = WriteReference(value.sprite, context); json["material"] = WriteReference(value.material, context); return json; },
            [](SpriteRender& value, const ComponentJson& json, const auto& context)
            {
                value.sprite = ReadReference(json.at("sprite"), context); value.material = ReadReference(json.at("material"), context);
                value.color = json.at("color").get<std::array<float,4>>(); value.size = json.at("size").get<std::array<float,2>>();
                value.sortingLayer = json.at("sorting_layer").get<std::string>(); value.orderInLayer = json.at("order").get<int32_t>();
                value.layer = Layer(json.at("layer")); value.drawMode = Mode(json.at("mode"), 2); value.visible = json.at("visible").get<bool>();
                value.flipX = json.at("flip_x").get<bool>(); value.flipY = json.at("flip_y").get<bool>(); Validate(value);
            });
}
std::optional<RenderAssetReference> ResolveAuthoringRenderReference(const ObjectIdentifier& identifier)
{
    if (!identifier.IsAsset() || !Core::ServiceLocator::Contains<RuntimeAssetDatabase>()) return std::nullopt;
    const auto* entry = Core::ServiceLocator::Get<RuntimeAssetDatabase>().ResolveByLocalIdentifierInFile(
        Core::AssetId(identifier.guid), identifier.localIdentifierInFile);
    if (!entry) return std::nullopt;
    return RenderAssetReference{identifier.guid.ToString(), entry->subAssetKey};
}
void RegisterRenderBakers(BakingPipeline& pipeline, AuthoringRenderReferenceResolver resolver)
{
    if (!resolver) resolver = ResolveAuthoringRenderReference;
    const auto meshId = pipeline.GetRegistry()->Get<MeshRender>().id, spriteId = pipeline.GetRegistry()->Get<SpriteRender>().id;
    const auto hlodScopeId = pipeline.GetRegistry()->Get<HlodScope>().id;
    pipeline.RegisterBaker({"Nullus.HlodScopeBaker", 1,
        [](const GameObject& object, const BakingCaptureContext&) -> std::optional<ComponentJson>
        {
            // Only the node that owns the cluster metadata needs the component.
            const auto& metadata = object.GetLargeSceneHLODMetadata();
            if (metadata.empty()) return std::nullopt;
            HlodScope value; value.metadata = metadata;
            return HlodScopeJson(value);
        }, [hlodScopeId](const ComponentJson& input, BakingOutput& output) { output.AddComponent(output.Primary(), hlodScopeId, input); }});
    pipeline.RegisterBaker({"Nullus.MeshRenderBaker", 1,
        [resolver](const GameObject& object, const BakingCaptureContext& context) -> std::optional<ComponentJson>
        {
            const auto* renderer = object.GetComponent<MeshRenderer>();
            const auto* filter = object.GetComponent<MeshFilter>();
            if (!renderer || !filter) return std::nullopt;
            MeshRender value; value.mesh = CaptureReference(Identifier(filter->GetMeshReference()), context, resolver);
            const auto references = renderer->GetMaterialReferences();
            // Mesh artifacts carry the imported slot index. Resolve only during
            // owner-thread capture; the Bake callback receives immutable data.
            const auto* mesh = const_cast<MeshFilter*>(filter)->ResolveMesh();
            const size_t index = mesh ? mesh->GetMaterialIndex() : 0;
            if (index < references.size()) value.material = CaptureReference(Identifier(references[index]), context, resolver, true);
            std::copy(std::begin(renderer->GetUserMatrix().data), std::end(renderer->GetUserMatrix().data), value.userMatrix.begin());
            const auto sphere = renderer->GetCustomBoundingSphere();
            value.customSphere = {sphere.position.x, sphere.position.y, sphere.position.z, sphere.radius};
            value.layer = std::clamp(object.GetLayer(), 0, 31); value.frustumBehaviour = uint8_t(renderer->GetFrustumBehaviour());
            value.visible = object.IsActive() && renderer->IsSelfEnabled() && filter->IsSelfEnabled() && !renderer->IsTransientRenderingSuppressed();
            value.affectDistanceField = renderer->GetAffectDistanceField(); value.distanceFieldMostlyStatic = renderer->GetDistanceFieldMostlyStatic();
            value.sourceObjectKey = object.GetSourceObjectKey();
            return MeshJson(value);
        }, [meshId](const ComponentJson& input, BakingOutput& output) { output.AddComponent(output.Primary(), meshId, input); }});
    pipeline.RegisterBaker({"Nullus.SpriteRenderBaker", 1,
        [resolver](const GameObject& object, const BakingCaptureContext& context) -> std::optional<ComponentJson>
        {
            const auto* renderer = object.GetComponent<SpriteRendererComponent>(); if (!renderer) return std::nullopt;
            SpriteRender value; value.sprite = CaptureReference(Identifier(renderer->GetSpriteReference()), context, resolver);
            const auto color = renderer->GetColor(); const auto size = renderer->GetSize();
            value.color = {color.x,color.y,color.z,color.w}; value.size = {size.x,size.y};
            value.sortingLayer = renderer->GetSortingLayer(); value.orderInLayer = renderer->GetOrderInLayer();
            value.layer = std::clamp(object.GetLayer(), 0, 31); value.drawMode = uint8_t(renderer->GetDrawMode());
            value.flipX = renderer->GetFlipX(); value.flipY = renderer->GetFlipY(); value.visible = object.IsActive() && renderer->IsSelfEnabled();
            return SpriteJson(value);
        }, [spriteId](const ComponentJson& input, BakingOutput& output) { output.AddComponent(output.Primary(), spriteId, input); }});
}
}
