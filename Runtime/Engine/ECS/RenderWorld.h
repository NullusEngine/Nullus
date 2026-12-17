#pragma once
#include "RenderComponents.h"
#include "TransformHierarchy.h"
#include <Engine/Rendering/SceneProxy.h>
#include <Engine/Rendering/SpriteSceneRenderer.h>

namespace NLS::Engine { class AssetLoadService; }
namespace NLS::Engine { class Scene; }
namespace NLS::Engine
{
struct MeshRenderRecord
{
    ECS::Entity entity;
    SceneProxyPayload payload;
    SceneProxyTransformState transform;
};
struct RenderSnapshot
{
    uint64_t world = 0, revision = 0;
    std::vector<MeshRenderRecord> meshes;
    std::vector<std::shared_ptr<const SpriteRenderProxy>> sprites;
};
class NLS_ENGINE_API IRenderResourceResolver
{
public:
    virtual ~IRenderResourceResolver() = default;
    virtual SceneProxyResourceBinding ResolveMesh(const RenderAssetReference& mesh,
        const RenderAssetReference& material, std::string& error) = 0;
    virtual std::shared_ptr<const SpriteRenderProxy> ResolveSprite(
        const RenderAssetReference& sprite, const RenderAssetReference& material, std::string& error) = 0;
};
NLS_ENGINE_API std::shared_ptr<IRenderResourceResolver> CreateRenderResourceResolver(
    AssetLoadService* service = nullptr);

// One owner-thread extraction per Presentation. Published frames contain only
// immutable values and retained resources, and survive World/Scene destruction.
class NLS_ENGINE_API RenderWorld final
{
public:
    RenderWorld(ECS::World& world, std::shared_ptr<IRenderResourceResolver> resources);
    ~RenderWorld();
    RenderWorld(const RenderWorld&) = delete;
    RenderWorld& operator=(const RenderWorld&) = delete;
    void AttachScene(Scene& scene);
    std::shared_ptr<const RenderSnapshot> Capture();
    void Stop();
    const std::vector<std::string>& Diagnostics() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
NLS_ENGINE_API std::vector<std::shared_ptr<const RenderSnapshot>> CaptureSceneRenderSnapshots(const Scene& scene);
NLS_ENGINE_API void ForgetSceneRenderSnapshots(uint64_t sceneId);
}
