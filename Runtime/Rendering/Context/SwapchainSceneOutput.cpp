#include "Rendering/Context/SwapchainSceneOutput.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ServiceLocator.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIBinding.h"
#include "Rendering/RHI/Core/RHIPipeline.h"
#include "Rendering/Resources/Shader.h"
#include "Rendering/Resources/Loaders/ShaderLoader.h"

namespace NLS::Render
{
    void SwapchainSceneOutput::EnsurePipeline(
        const std::shared_ptr<RHIDevice>& device, const TextureFormat format)
    {
        if (m_pipeline != nullptr && m_deviceIdentity == device->GetCacheIdentity() && m_outputFormat == format)
            return;

        Shader* shader = nullptr;
        if (::NLS::Core::ServiceLocator::Contains<::NLS::Core::ShaderManager>())
            shader = ::NLS::Core::ServiceLocator::Get<::NLS::Core::ShaderManager>().GetResource(
                ":Shaders/SwapchainOutput.hlsl", true);
        else
        {
            if (m_ownedShader == nullptr)
                m_ownedShader = std::shared_ptr<Shader>(NLS::Render::ShaderLoader::CreateBuiltInHlsl(
                    "App/Assets/Engine/Shaders/SwapchainOutput.hlsl"), [](Shader* owned)
                    { if (owned != nullptr) (void)NLS::Render::ShaderLoader::Destroy(owned); });
            shader = m_ownedShader.get();
        }
        if (shader == nullptr)
            throw std::runtime_error("Failed to load SwapchainOutput.hlsl");

        RHIBindingLayoutDesc bindingLayoutDesc;
        bindingLayoutDesc.debugName = "SwapchainOutputLayout";
        bindingLayoutDesc.entries = {
            { "SceneColorTexture", BindingType::Texture, 0u, 0u, 1u, ShaderStageMask::Fragment, 0u, 0u },
            { "SceneColorSampler", BindingType::Sampler, 0u, 1u, 1u, ShaderStageMask::Fragment, 0u, 0u }
        };
        auto bindingLayout = device->CreateBindingLayout(bindingLayoutDesc);
        RHIPipelineLayoutDesc pipelineLayoutDesc;
        pipelineLayoutDesc.debugName = "SwapchainOutputPipelineLayout";
        pipelineLayoutDesc.bindingLayouts.push_back(bindingLayout);
        auto layout = bindingLayout != nullptr ? device->CreatePipelineLayout(pipelineLayoutDesc) : nullptr;

        RHIGraphicsPipelineDesc pipelineDesc;
        pipelineDesc.debugName = "SwapchainOutputPipeline";
        pipelineDesc.pipelineLayout = layout;
        pipelineDesc.vertexShader = shader->GetOrCreateExplicitShaderModule(device, ShaderCompilationStage::Vertex);
        pipelineDesc.fragmentShader = shader->GetOrCreateExplicitShaderModule(device, ShaderCompilationStage::Pixel);
        pipelineDesc.rasterState.cullEnabled = false;
        pipelineDesc.depthStencilState.depthTest = false;
        pipelineDesc.depthStencilState.depthWrite = false;
        pipelineDesc.renderTargetLayout.colorFormats = { format };
        auto pipeline = layout != nullptr && pipelineDesc.vertexShader != nullptr && pipelineDesc.fragmentShader != nullptr
            ? device->CreateGraphicsPipeline(pipelineDesc) : nullptr;

        SamplerDesc samplerDesc;
        samplerDesc.wrapU = samplerDesc.wrapV = samplerDesc.wrapW = TextureWrap::ClampToEdge;
        samplerDesc.minFilter = samplerDesc.magFilter = TextureFilter::Nearest;
        samplerDesc.maxLod = 0.0f;
        auto sampler = device->CreateSampler(samplerDesc, "SwapchainOutputSampler");
        if (pipeline == nullptr || sampler == nullptr)
            throw std::runtime_error("Failed to prepare swapchain output pipeline");

        m_bindingLayout = std::move(bindingLayout);
        m_sampler = std::move(sampler);
        m_pipeline = std::move(pipeline);
        m_deviceIdentity = device->GetCacheIdentity();
        m_outputFormat = format;
    }

    void SwapchainSceneOutput::Prepare(Driver& driver, RHIFrameContext& frame, RenderScenePackage& package,
        const TextureFormat outputFormat)
    {
        const auto device = DriverRendererAccess::GetExplicitDevice(driver);
        EnsurePipeline(device, outputFormat);

        const auto matches = [&](const std::shared_ptr<RHITexture>& texture)
        {
            return texture != nullptr && texture->GetDesc().extent.width == package.renderWidth &&
                texture->GetDesc().extent.height == package.renderHeight;
        };
        if (!matches(frame.sceneColorTexture) || !matches(frame.sceneDepthStencilTexture) ||
            frame.sceneOutputBindingSet == nullptr || frame.sceneOutputBindingSet->GetDesc().layout != m_bindingLayout)
        {
            RHITextureDesc colorDesc;
            colorDesc.extent = { package.renderWidth, package.renderHeight, 1u };
            colorDesc.format = TextureFormat::RGBA8;
            colorDesc.usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled |
                TextureUsageFlags::CopySrc;
            colorDesc.debugName = "FrameSceneColor";
            auto color = device->CreateTexture(colorDesc);
            auto depthDesc = colorDesc;
            depthDesc.format = TextureFormat::Depth24Stencil8;
            depthDesc.usage = TextureUsageFlags::DepthStencilAttachment;
            depthDesc.debugName = "FrameSceneDepth";
            auto depth = device->CreateTexture(depthDesc);
            RHITextureViewDesc viewDesc;
            viewDesc.viewType = TextureViewType::Texture2D;
            viewDesc.format = colorDesc.format;
            viewDesc.debugName = "FrameSceneColorView";
            auto colorView = color != nullptr ? device->CreateTextureView(color, viewDesc) : nullptr;
            viewDesc.format = depthDesc.format;
            viewDesc.debugName = "FrameSceneDepthView";
            auto depthView = depth != nullptr ? device->CreateTextureView(depth, viewDesc) : nullptr;
            if (colorView == nullptr || depthView == nullptr)
                throw std::runtime_error("Failed to create frame scene output attachments");

            RHIBindingSetDesc bindingDesc;
            bindingDesc.layout = m_bindingLayout;
            bindingDesc.debugName = "FrameSceneOutputBinding";
            RHIBindingSetEntry textureBinding;
            textureBinding.type = BindingType::Texture;
            textureBinding.textureView = colorView;
            RHIBindingSetEntry samplerBinding;
            samplerBinding.type = BindingType::Sampler;
            samplerBinding.binding = 1u;
            samplerBinding.sampler = m_sampler;
            bindingDesc.entries = { textureBinding, samplerBinding };
            auto binding = DriverRendererAccess::CreateExplicitBindingSet(
                driver, bindingDesc, DescriptorAllocationLifetime::Persistent);
            if (binding == nullptr)
                throw std::runtime_error("Failed to create frame scene output binding");
            frame.sceneOutputBindingSet = std::move(binding);
            frame.sceneColorTexture = std::move(color);
            frame.sceneColorView = std::move(colorView);
            frame.sceneDepthStencilTexture = std::move(depth);
            frame.sceneDepthStencilView = std::move(depthView);
        }

        // Only scene passes lose their backbuffer dependency. The frame still owns
        // acquisition/Present, and the appended output pass consumes its image.
        const auto useSceneAttachments = [&frame](RenderPassCommandInput& pass)
        {
            if (!pass.targetsSwapchain)
                return;
            pass.targetsSwapchain = false;
            if (pass.usesColorAttachment)
                pass.colorAttachmentViews = { frame.sceneColorView };
            if (pass.usesDepthStencilAttachment && pass.depthStencilAttachmentView == nullptr)
                pass.depthStencilAttachmentView = frame.sceneDepthStencilView;
        };
        for (auto& pass : package.passCommandInputs)
            useSceneAttachments(pass);
        for (auto& unit : package.parallelCommandWorkUnits)
            useSceneAttachments(unit.commandInput);

        if (std::none_of(package.passCommandInputs.begin(), package.passCommandInputs.end(),
            [](const auto& pass) { return pass.usesColorAttachment; }))
        {
            RenderPassCommandInput clear;
            clear.debugName = "ForwardSceneClear";
            clear.renderWidth = package.renderWidth;
            clear.renderHeight = package.renderHeight;
            clear.usesColorAttachment = clear.clearColor = true;
            clear.clearColorValue = package.clearColorValue;
            clear.colorAttachmentViews = { frame.sceneColorView };
            auto units = BuildRecordedDrawCommandWorkUnitsForPass(clear,
                package.passCommandInputs.size(), package.parallelCommandWorkUnits.size());
            package.passCommandInputs.push_back(std::move(clear));
            package.parallelCommandWorkUnits.insert(package.parallelCommandWorkUnits.end(),
                std::make_move_iterator(units.begin()), std::make_move_iterator(units.end()));
        }

        RenderPassCommandInput output;
        output.kind = RenderPassCommandKind::SwapchainOutput;
        output.debugName = kSwapchainOutputRenderPassDebugName;
        output.drawCount = 1u;
        output.targetsSwapchain = true;
        output.renderWidth = package.renderWidth;
        output.renderHeight = package.renderHeight;
        output.usesColorAttachment = true;
        output.outputPipeline = m_pipeline;
        output.outputBindingSet = frame.sceneOutputBindingSet;
        TextureResourceAccess backbuffer;
        backbuffer.mode = ResourceAccessMode::Write;
        backbuffer.state = ResourceState::RenderTarget;
        backbuffer.stages = PipelineStageMask::RenderTarget;
        backbuffer.access = AccessMask::ColorAttachmentWrite;
        output.textureResourceAccesses.push_back(backbuffer);
        TextureResourceAccess sampledColor;
        sampledColor.texture = frame.sceneColorTexture;
        sampledColor.subresourceRange = frame.sceneColorView->GetDesc().subresourceRange;
        sampledColor.state = ResourceState::ShaderRead;
        sampledColor.stages = PipelineStageMask::FragmentShader;
        sampledColor.access = AccessMask::ShaderRead;
        output.textureResourceAccesses.push_back(sampledColor);

        const auto passIndex = static_cast<uint64_t>(package.passCommandInputs.size());
        const auto unitIndex = static_cast<uint64_t>(package.parallelCommandWorkUnits.size());
        auto units = BuildRecordedDrawCommandWorkUnitsForPass(output, passIndex, unitIndex);
        if (unitIndex != 0u)
        {
            WorkUnitDependencyEdge edge;
            edge.sourceWorkUnitIndex = package.parallelCommandWorkUnits.back().workUnitIndex;
            edge.targetWorkUnitIndex = unitIndex;
            edge.kind = ThreadedDependencyKind::ResourceVisibility;
            edge.resourceKind = ThreadedDependencyResourceKind::Texture;
            auto sourceColor = sampledColor;
            sourceColor.mode = ResourceAccessMode::Write;
            sourceColor.state = ResourceState::ShaderRead;
            sourceColor.stages = PipelineStageMask::RenderTarget;
            sourceColor.access = AccessMask::ColorAttachmentWrite;
            edge.sourceTextureAccess = sourceColor;
            edge.targetTextureAccess = sampledColor;
            package.workUnitDependencyEdges.push_back(edge);
            units.front().incomingDependencyEdges.push_back(std::move(edge));
        }
        package.passCommandInputs.push_back(std::move(output));
        package.parallelCommandWorkUnits.insert(package.parallelCommandWorkUnits.end(),
            std::make_move_iterator(units.begin()), std::make_move_iterator(units.end()));
        package.passPlanCount = package.passCommandInputs.size();
        package.swapchainOutputDrawCount = 1u;
        package.drawCommandCount += package.swapchainOutputDrawCount;
        package.materialBatchCount = package.drawCommandCount;
        package.renderTargetUseCount = 3u;
        package.parallelCommandWorkUnitCount = package.parallelCommandWorkUnits.size();
        package.containsCommandInputs = package.containsParallelCommandWorkUnits = true;
        package.parallelDrawCommandBatches = BuildParallelDrawCommandBatchMetadata(package.parallelCommandWorkUnits);
    }
}
