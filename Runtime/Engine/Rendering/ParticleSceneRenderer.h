#pragma once

#include "EngineDef.h"
#include <Math/Matrix4.h>
#include <Rendering/Context/RenderScenePackage.h>
#include <Rendering/FrameGraph/ExternalResourceBridge.h>
#include <VFX/SystemRenderProxy.h>
#include <VFX/SpriteRenderer.h>
#include "SceneRenderOptions.h"
#include <Rendering/Sprites/SpriteSorting.h>

namespace NLS::Engine
{
struct ParticleViewInput
{
    std::shared_ptr<VFX::SystemRenderProxy> proxy;
    std::shared_ptr<const VFX::SystemFrame> frame;
    Maths::Matrix4 localToWorld = Maths::Matrix4::Identity;
    // Per emitter, per mesh slot; the sprite path stores one entry per emitter.
    std::vector<std::vector<VFX::SpriteMaterial>> materials;
    std::vector<std::vector<std::shared_ptr<const VFX::MeshRenderGeometry>>> meshes;
    std::string materialError;
    uint64_t ownerId = 0;
    int32_t sortingLayerRank = 0;
    Render::SpriteSortingScopesPtr sortingGroups;
};

class NLS_ENGINE_API ParticleSceneRenderer final
{
public:
    ParticleSceneRenderer();
    ~ParticleSceneRenderer();
    ParticleSceneRenderer(const ParticleSceneRenderer&) = delete;
    ParticleSceneRenderer& operator=(const ParticleSceneRenderer&) = delete;
    bool AppendPass(std::shared_ptr<Render::RHIDevice> device, Render::RenderScenePackage& package,
        const Render::FrozenFrameDescriptor& view, const std::vector<ParticleViewInput>& particles, std::string& error,
        const SceneRenderOptions& options = {});
private:
    struct State;
    std::unique_ptr<State> m_state;
};
}
