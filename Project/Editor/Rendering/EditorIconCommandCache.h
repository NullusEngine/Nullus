#pragma once

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <vector>

#include "SceneSystem/Scene.h"
#include "Rendering/Core/FrameObjectBindingProvider.h"
#include "Rendering/Data/PipelineState.h"
#include "Rendering/EditorHelperLifecycle.h"
#include "Rendering/FrameGraph/ExternalResourceBridge.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Resources/Shader.h"
#include "Rendering/Resources/Texture2D.h"

namespace NLS::Editor
{
    struct EditorIconCommandCacheKey
    {
        NLS::InstanceID sceneId{};
        uint64_t renderContentRevision = 0u;
        uint64_t fastAccessRevision = 0u;
        uint64_t meshInstanceId = 0u;
        uint64_t meshRevision = 0u;
        uint64_t shaderInstanceId = 0u;
        uint64_t shaderGeneration = 0u;
        uint64_t materialInstanceId = 0u;
        uint64_t parameterRevision = 0u;
        uint64_t renderStateRevision = 0u;
        uint64_t bindingRevision = 0u;
        uint64_t deviceIdentity = 0u;
        uint64_t pipelineBits = 0u;
        uint16_t width = 0u;
        uint16_t height = 0u;
        Render::TextureFormat colorFormat{};
        Render::TextureColorSpace colorSpace{};
        Render::TextureFormat depthFormat{};
        uint32_t colorSamples = 0u;
        uint32_t depthSamples = 0u;
        float scale = 0.0f;
        std::vector<int32_t> hiddenIds;
        std::array<uintptr_t, 5u> textureHandles{};

        bool operator==(const EditorIconCommandCacheKey&) const = default;
    };

    inline constexpr size_t kMaxCachedEditorIconCommands = 256u;

    inline std::optional<EditorIconCommandCacheKey> BuildEditorIconCommandCacheKey(
        const Engine::Scene& scene,
        const Render::Mesh& mesh,
        const Render::Material& material,
        const Render::PipelineState& pipeline,
        const Render::FrameDescriptor& frame,
        uint64_t deviceIdentity,
        size_t iconCount,
        float scale,
        bool icons3D,
        bool fadeGizmos,
        std::span<const int32_t> hiddenIds,
        std::span<Render::Texture2D* const> iconTextures = {})
    {
        // Only the fixed world-size mode is independent of the observing camera.
        // Screen-size icons and fading keep the ordinary per-frame capture path.
        if (!icons3D || fadeGizmos || iconCount > kMaxCachedEditorIconCommands ||
            deviceIdentity == 0u || iconTextures.size() > 5u || Render::FrameTargetsSwapchain(frame))
            return std::nullopt;
        auto* framebuffer = Render::ResolveExternalSceneOutputFramebuffer(frame);
        const auto color = frame.outputColorView ? frame.outputColorView->GetTexture() :
            frame.outputColorTexture ? frame.outputColorTexture :
            framebuffer ? framebuffer->GetExplicitTextureHandle() : nullptr;
        const auto depth = frame.outputDepthStencilView ? frame.outputDepthStencilView->GetTexture() :
            frame.outputDepthStencilTexture ? frame.outputDepthStencilTexture :
            framebuffer ? framebuffer->GetExplicitDepthStencilTextureHandle() : nullptr;
        const auto* shader = material.ResolveShaderForLightMode("Forward");
        if (!color || !depth || !shader)
            return std::nullopt;

        EditorIconCommandCacheKey key;
        key.sceneId = scene.GetInstanceID();
        key.renderContentRevision = scene.GetRenderContentRevision();
        key.fastAccessRevision = scene.GetFastAccessComponentsRevision();
        key.meshInstanceId = mesh.GetInstanceId();
        key.meshRevision = mesh.GetContentRevision();
        key.shaderInstanceId = shader->GetInstanceId();
        key.shaderGeneration = shader->GetGeneration();
        key.materialInstanceId = material.GetInstanceId();
        key.parameterRevision = material.GetParameterRevision();
        key.renderStateRevision = material.GetRenderStateRevision();
        key.bindingRevision = material.GetBindingRevision();
        key.deviceIdentity = deviceIdentity;
        key.pipelineBits = pipeline.bits.to_ullong();
        key.width = frame.renderWidth;
        key.height = frame.renderHeight;
        key.colorFormat = frame.outputColorView ? frame.outputColorView->GetDesc().format : color->GetDesc().format;
        key.colorSpace = frame.outputColorView ? frame.outputColorView->GetDesc().colorSpace : color->GetDesc().colorSpace;
        key.depthFormat = frame.outputDepthStencilView ? frame.outputDepthStencilView->GetDesc().format : depth->GetDesc().format;
        key.colorSamples = std::max(1u, color->GetDesc().sampleCount);
        key.depthSamples = std::max(1u, depth->GetDesc().sampleCount);
        key.scale = scale;
        key.hiddenIds.assign(hiddenIds.begin(), hiddenIds.end());
        for (size_t i = 0u; i < iconTextures.size(); ++i)
            key.textureHandles[i] = reinterpret_cast<uintptr_t>(
                iconTextures[i] ? iconTextures[i]->GetTextureHandle().get() : nullptr);
        return key;
    }

    class EditorIconCommandCache
    {
    public:
        bool Replay(
            const std::optional<EditorIconCommandCacheKey>& key,
            Render::FrameObjectBindingProvider* bindingProvider,
            std::vector<Render::RecordedDrawCommandInput>& output) const
        {
            if (!key || !m_key || *key != *m_key || bindingProvider == nullptr)
                return false;
            std::shared_ptr<Render::RHIBindingSet> frameBinding;
            if (!bindingProvider->CaptureFrameBindingSet(frameBinding))
                return false;
            output = m_commands;
            for (auto& command : output)
                command.frameBindingSet = frameBinding;
            return true;
        }

        void Store(
            const std::optional<EditorIconCommandCacheKey>& key,
            const std::vector<Render::RecordedDrawCommandInput>& commands)
        {
            Clear();
            if (!key || commands.size() > kMaxCachedEditorIconCommands || !CanCacheEditorDrawCommands(commands))
                return;
            m_commands = commands;
            for (auto& command : m_commands)
                command.frameBindingSet.reset();
            m_key = key;
        }

        void Clear()
        {
            m_key.reset();
            m_commands.clear();
        }

    private:
        std::optional<EditorIconCommandCacheKey> m_key;
        std::vector<Render::RecordedDrawCommandInput> m_commands;
    };
}
