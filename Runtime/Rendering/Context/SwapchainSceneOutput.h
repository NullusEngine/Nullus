#pragma once

#include <cstdint>
#include <memory>

#include "Rendering/Context/RenderScenePackage.h"
#include "Rendering/RHI/Core/RHISwapchain.h"

namespace NLS::Render { class Shader; }

namespace NLS::Render
{
    class Driver;

    class SwapchainSceneOutput final
    {
    public:
        void Prepare(Driver& driver, RHIFrameContext& frame, RenderScenePackage& package,
            TextureFormat outputFormat);

    private:
        void EnsurePipeline(const std::shared_ptr<RHIDevice>& device, TextureFormat format);

        uint64_t m_deviceIdentity = 0u;
        TextureFormat m_outputFormat = TextureFormat::RGBA8;
        std::shared_ptr<RHIBindingLayout> m_bindingLayout;
        std::shared_ptr<RHISampler> m_sampler;
        std::shared_ptr<RHIGraphicsPipeline> m_pipeline;
        std::shared_ptr<Shader> m_ownedShader;
    };
}
