#include "Assets/TexturePreviewBlit.h"

#include "Core/EditorResourceCatalog.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Context/RhiCommandListExecutor.h"
#include "Rendering/RHI/BindingPointMap.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Utils/UploadContext/UploadContext.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <utility>

namespace NLS::Editor
{
namespace
{
namespace R = NLS::Render;
constexpr auto kPreviewSet = R::BindingPointMap::kMaterialDescriptorSet;

std::shared_ptr<R::RHIShaderModule> CompileStage(
    R::RHIDevice& device, const std::filesystem::path& path, const std::filesystem::path& cache,
    R::ShaderCompilationStage stage, std::string& diagnostic, const char* pixelEntry = "PSMain")
{
    const bool vertex = stage == R::ShaderCompilationStage::Vertex;
    R::ShaderCompilationInput input;
    input.assetPath = path.string();
    input.stage = stage;
    input.options.targetPlatform = R::ShaderTargetPlatform::DXIL;
    input.options.entryPoint = vertex ? "VSMain" : pixelEntry;
    input.options.targetProfile = vertex ? "vs_6_0" : "ps_6_0";
    input.options.artifactDirectory = cache.string();
    auto result = R::ShaderCompiler{}.Compile(input);
    if (result.status != R::ShaderCompilationStatus::Succeeded)
    {
        diagnostic = "thumbnail-blit-shader: " + result.diagnostics;
        return {};
    }

    R::RHIShaderModuleDesc desc;
    desc.stage = vertex ? R::ShaderStage::Vertex : R::ShaderStage::Fragment;
    desc.targetBackend = device.GetAdapter()->GetBackendType();
    desc.entryPoint = input.options.entryPoint;
    desc.bytecode = std::move(result.bytecode);
    return device.CreateShaderModule(desc);
}
} // namespace

struct TexturePreviewBlitter::Pipeline
{
    std::shared_ptr<R::RHIDevice> device;
    std::shared_ptr<R::RHIBindingLayout> layout;
    std::shared_ptr<R::RHIGraphicsPipeline> graphics;
    std::shared_ptr<R::RHIGraphicsPipeline> resolve;
    std::shared_ptr<R::RHISampler> sampler;
    std::shared_ptr<R::RHISampler> clampedSampler;
    std::shared_ptr<R::RHISampler> resolveSampler;
    std::shared_ptr<R::RHIGraphicsPipeline> waveform;
    std::mutex mutex;

    bool EnsureWaveform(const std::filesystem::path& cache, std::string& diagnostic)
    {
        std::lock_guard lock(mutex);
        if (waveform)
            return true;
        const auto path = EditorResourceCatalog{}.GetRoots().editorAssetsRoot / "Shaders" / "AudioWaveformPreview.hlsl";
        R::RHIGraphicsPipelineDesc desc;
        desc.vertexShader = CompileStage(*device, path, cache, R::ShaderCompilationStage::Vertex, diagnostic);
        if (!desc.vertexShader)
            return false;
        desc.fragmentShader = CompileStage(*device, path, cache, R::ShaderCompilationStage::Pixel, diagnostic);
        if (!desc.fragmentShader)
            return false;
        desc.pipelineLayout = device->CreatePipelineLayout({});
        if (!desc.pipelineLayout)
            return false;
        desc.primitiveTopology = R::PrimitiveTopology::LineList;
        desc.rasterState.multisampleEnable = true;
        desc.vertexBuffers.push_back({0u, sizeof(WaveformVertex), false});
        desc.vertexAttributes = {
            {0u, 0u, 0u, sizeof(float) * 2u, R::RHIVertexSemantic::Position, 0u},
            {1u, 0u, offsetof(WaveformVertex, opacity), sizeof(float), R::RHIVertexSemantic::TexCoord, 0u}};
        desc.rasterState.cullEnabled = false;
        desc.depthStencilState.depthTest = false;
        desc.depthStencilState.depthWrite = false;
        desc.blendState.enabled = true;
        desc.blendState.renderTargets.emplace_back().blendEnable = true;
        desc.renderTargetLayout.colorFormats = {R::TextureFormat::RGBA16F};
        waveform = device->CreateGraphicsPipeline(desc);
        return waveform != nullptr;
    }

    bool Ensure(const std::filesystem::path& cache, std::string& diagnostic)
    {
        std::lock_guard lock(mutex);
        if (graphics)
            return true;

        const auto path = EditorResourceCatalog{}.GetRoots().editorAssetsRoot / "Shaders" / "TexturePreviewBlit.hlsl";
        R::RHIGraphicsPipelineDesc desc;
        desc.vertexShader = CompileStage(*device, path, cache, R::ShaderCompilationStage::Vertex, diagnostic);
        if (!desc.vertexShader)
            return false;
        desc.fragmentShader = CompileStage(*device, path, cache, R::ShaderCompilationStage::Pixel, diagnostic);
        if (!desc.fragmentShader)
            return false;

        R::RHIBindingLayoutDesc bindings;
        bindings.entries = {
            {"Source", R::BindingType::Texture, kPreviewSet, 0, 1, R::ShaderStageMask::Fragment, 2, 0},
            {"SampleSource", R::BindingType::Sampler, kPreviewSet, 0, 1, R::ShaderStageMask::Fragment, 2, 0}};
        layout = device->CreateBindingLayout(bindings);
        R::SamplerDesc filter;
        filter.maxAnisotropy = 2;
        sampler = device->CreateSampler(filter, "TexturePreview.Sample");
        filter.wrapU = R::TextureWrap::ClampToEdge;
        filter.wrapV = R::TextureWrap::ClampToEdge;
        clampedSampler = device->CreateSampler(filter, "TexturePreview.Clamp");
        filter.maxAnisotropy = 1;
        resolveSampler = device->CreateSampler(filter, "TexturePreview.Resolve");
        if (!layout || !sampler || !clampedSampler || !resolveSampler)
            return false;
        R::RHIPipelineLayoutDesc pipelineLayout;
        pipelineLayout.bindingLayouts.resize(kPreviewSet + 1);
        pipelineLayout.bindingLayouts[kPreviewSet] = layout;
        desc.pipelineLayout = device->CreatePipelineLayout(pipelineLayout);
        if (!desc.pipelineLayout)
            return false;
        desc.renderTargetLayout.colorFormats = {R::TextureFormat::RGBA8};
        desc.rasterState.cullEnabled = false;
        desc.depthStencilState.depthTest = false;
        desc.depthStencilState.depthWrite = false;
        desc.blendState.enabled = false;
        desc.blendState.renderTargets = {R::RHIRenderTargetBlendStateDesc{}};
        auto texturePipeline = device->CreateGraphicsPipeline(desc);
        if (!texturePipeline)
            return false;
        desc.fragmentShader = CompileStage(*device, path, cache, R::ShaderCompilationStage::Pixel, diagnostic, "PSResolve");
        if (!desc.fragmentShader)
            return false;
        resolve = device->CreateGraphicsPipeline(desc);
        if (!resolve)
            return false;
        graphics = std::move(texturePipeline);
        return true;
    }
};

struct TexturePreviewReadback::State
{
    std::shared_ptr<R::RHIDevice> device;
    std::shared_ptr<R::RHITexture> target;
    std::shared_ptr<R::RHITextureView> targetView;
    std::shared_ptr<R::RHIBindingSet> bindings;
    std::shared_ptr<R::RHIGraphicsPipeline> pipeline;
    std::shared_ptr<R::RHICommandPool> pool;
    std::shared_ptr<R::RHIBuffer> waveformVertices;
    std::shared_ptr<R::RHIGraphicsPipeline> waveformPipeline;
    std::shared_ptr<R::RHITextureView> waveformTarget;
    std::shared_ptr<R::RHICommandBuffer> commands;
    std::shared_ptr<R::UploadContext> upload;
    std::vector<uint8_t> pixels;
    R::RHIReadbackResult read;
    R::RhiSubmitLaneOperation submission;
    std::chrono::steady_clock::time_point retryDeadline{};
    std::chrono::steady_clock::time_point nextRetry{};

    bool DrawWaveform(const std::shared_ptr<R::RHITexture>& source, std::span<const WaveformVertex> lines)
    {
        const auto& extent = source->GetDesc().extent;
        R::RHIBufferDesc buffer;
        buffer.size = lines.size_bytes();
        buffer.usage = R::BufferUsageFlags::Vertex;
        buffer.memoryUsage = R::MemoryUsage::CPUToGPU;
        buffer.debugName = "AudioPreview.Lines";
        waveformVertices = device->CreateBuffer(buffer, {lines.data(), lines.size_bytes()});
        waveformTarget = device->CreateTextureView(source, {});
        if (!waveformVertices || !waveformTarget)
            return false;

        R::RHIBarrierDesc barrier;
        barrier.textureBarriers.push_back({source, R::ResourceState::Unknown, R::ResourceState::RenderTarget, waveformTarget->GetDesc().subresourceRange, R::PipelineStageMask::None, R::PipelineStageMask::RenderTarget, R::AccessMask::None, R::AccessMask::ColorAttachmentWrite});
        if (!commands->BarrierChecked(barrier).Succeeded())
            return false;
        R::RHIRenderPassDesc pass;
        pass.renderArea = {0, 0, extent.width, extent.height};
        auto& color = pass.colorAttachments.emplace_back();
        color.view = waveformTarget;
        color.clearValue = {0.0f, 0.0f, 0.0f, 0.0f};
        commands->BeginRenderPass(pass);
        commands->SetViewport({0, 0, float(extent.width), float(extent.height), 0, 1});
        commands->SetScissor(pass.renderArea);
        commands->BindGraphicsPipeline(waveformPipeline);
        commands->BindVertexBuffer(0u, {waveformVertices, 0u, sizeof(WaveformVertex)});
        commands->Draw(static_cast<uint32_t>(lines.size()));
        commands->EndRenderPass();

        barrier.textureBarriers.front() = {
            source, R::ResourceState::RenderTarget, R::ResourceState::ShaderRead, waveformTarget->GetDesc().subresourceRange, R::PipelineStageMask::RenderTarget, R::PipelineStageMask::FragmentShader, R::AccessMask::ColorAttachmentWrite, R::AccessMask::ShaderRead};
        return commands->BarrierChecked(barrier).Succeeded();
    }

    void BeginReadback()
    {
        const auto& extent = target->GetDesc().extent;
        read = device->BeginReadPixels(
            target, 0, 0, extent.width, extent.height, R::EPixelDataFormat::RGBA, R::EPixelDataType::UNSIGNED_BYTE, pixels.data());
    }
};

TexturePreviewReadback::TexturePreviewReadback(std::shared_ptr<State> state)
    : m_state(std::move(state))
{
}

TexturePreviewReadback::~TexturePreviewReadback()
{
    if (!m_completed && m_state)
        R::RhiCommandListExecutor::Get().DeferRelease({std::move(m_state)});
}

bool TexturePreviewReadback::Poll(std::string& diagnostic)
{
    diagnostic.clear();
    if (m_completed)
        return true;
    const auto& submission = m_state->submission;
    if (!submission.completion.IsComplete())
        return false;
    if (!submission.completion.Succeeded() || !submission.result->Succeeded())
    {
        diagnostic = "thumbnail-blit-submit: " + submission.completion.GetDiagnostic();
        return true;
    }
    if (!m_state->read.Succeeded())
    {
        diagnostic = "thumbnail-gpu-preview-readback-failed:" + m_state->read.message;
        return true;
    }
    if (m_state->read.completion)
    {
        const auto status = m_state->read.completion->Poll();
        if (!status.IsComplete())
            return false;
        if (!status.Succeeded())
        {
            diagnostic = "thumbnail-blit-completion: " + status.message;
            return true;
        }
    }
    m_completed = true;
    return true;
}

bool TexturePreviewReadback::RetryReadback()
{
    const auto now = std::chrono::steady_clock::now();
    if (m_state->retryDeadline == std::chrono::steady_clock::time_point{})
        m_state->retryDeadline = now + std::chrono::seconds(5);
    if (now >= m_state->retryDeadline || !m_state->device->IsBackendReady())
        return false;
    if (now < m_state->nextRetry)
        return true;

    m_state->nextRetry = now + std::chrono::milliseconds(1);
    m_state->submission = R::RhiCommandListExecutor::Get().EnqueueOnSubmitLane(
        "TexturePreview.Readback",
        [state = m_state]
        {
            state->BeginReadback();
            return R::RHIQueueOperationResult{};
        });
    return true;
}

std::vector<uint8_t> TexturePreviewReadback::TakePixels()
{
    return m_completed ? std::move(m_state->pixels) : std::vector<uint8_t>{};
}

TexturePreviewBlitter::TexturePreviewBlitter(std::shared_ptr<R::RHIDevice> device)
    : m_pipeline(std::make_shared<Pipeline>())
{
    m_pipeline->device = std::move(device);
}

std::shared_ptr<R::RHIDevice> TexturePreviewBlitter::ActiveDevice()
{
    auto* driver = R::TryGetLocatedDriver();
    if (!driver || !R::RhiCommandListExecutor::Get().IsInitialized())
        return {};
    auto device = R::DriverRendererAccess::GetExplicitDevice(*driver);
    if (!device || !device->IsBackendReady() || !device->GetAdapter() || device->GetAdapter()->GetBackendType() != R::NativeBackendType::DX12)
        return {};
    return device;
}

bool TexturePreviewBlitter::Prepare(const std::filesystem::path& shaderCache, std::string& diagnostic)
{
    diagnostic = "thumbnail-blit-pipeline-unavailable";
    if (!m_pipeline->device || !m_pipeline->Ensure(shaderCache, diagnostic))
        return false;
    diagnostic.clear();
    return true;
}

bool TexturePreviewBlitter::UsesDevice(const std::shared_ptr<R::RHIDevice>& device) const
{
    return m_pipeline->device == device;
}

std::unique_ptr<TexturePreviewReadback> TexturePreviewBlitter::Submit(
    std::vector<uint8_t> pixels,
    uint32_t width,
    uint32_t height,
    uint32_t targetWidth,
    uint32_t targetHeight,
    const std::filesystem::path& shaderCache,
    std::string& diagnostic,
    std::span<const WaveformVertex> lines)
{
    auto state = Record(std::move(pixels), width, height, targetWidth, targetHeight, shaderCache, diagnostic, lines, {});
    if (!state)
        return {};
    state->pixels.resize(size_t(targetWidth) * targetHeight * 4u);
    auto ticket = std::unique_ptr<TexturePreviewReadback>(new TexturePreviewReadback(state));
    state->submission = R::RhiCommandListExecutor::Get().EnqueueOnSubmitLane(
        "TexturePreview.Blit",
        [state]
        {
            R::RHISubmitDesc submission;
            submission.commandBuffers = {state->commands};
            auto result = R::RhiCommandListExecutor::Get().SubmitNative(state->device->GetQueue(R::QueueType::Graphics), submission);
            if (result.Succeeded())
                state->BeginReadback();
            return result;
        });
    diagnostic.clear();
    return ticket;
}

TexturePreviewResolve TexturePreviewBlitter::RecordSceneResolve(
    const std::shared_ptr<Render::RHITexture>& source,
    uint32_t targetWidth,
    uint32_t targetHeight,
    const std::filesystem::path& shaderCache,
    std::string& diagnostic)
{
    if (!source)
        return {};
    const auto extent = source->GetDesc().extent;
    auto state = Record({}, extent.width, extent.height, targetWidth, targetHeight, shaderCache, diagnostic, {}, source);
    if (!state)
        return {};
    return {std::shared_ptr<R::RHICommandBuffer>(state, state->commands.get()), state->target, state->targetView};
}

std::shared_ptr<TexturePreviewReadback::State> TexturePreviewBlitter::Record(
    std::vector<uint8_t> pixels,
    uint32_t width,
    uint32_t height,
    uint32_t targetWidth,
    uint32_t targetHeight,
    const std::filesystem::path& shaderCache,
    std::string& diagnostic,
    std::span<const WaveformVertex> lines,
    const std::shared_ptr<Render::RHITexture>& scene)
{
    using State = TexturePreviewReadback::State;
    const auto& device = m_pipeline->device;
    diagnostic = "thumbnail-blit-invalid-source";
    if (!device || !width || !height || !targetWidth || !targetHeight)
        return {};
    if (uint64_t(width) * height > UINT32_MAX / 4u || uint64_t(targetWidth) * targetHeight > UINT32_MAX / 4u)
        return {};
    const bool drawWaveform = !lines.empty();
    const bool imageUpload = !scene && !drawWaveform;
    if (imageUpload && pixels.size() != size_t(width) * height * 4u)
        return {};
    if (drawWaveform && (!pixels.empty() || lines.size() % 2u || lines.size() > UINT32_MAX))
        return {};

    if (!Prepare(shaderCache, diagnostic) || (drawWaveform && !m_pipeline->EnsureWaveform(shaderCache, diagnostic)))
        return {};

    diagnostic = "thumbnail-blit-resources-unavailable";
    auto state = std::make_shared<State>();
    state->device = device;
    state->pipeline = imageUpload ? m_pipeline->graphics : m_pipeline->resolve;
    state->pool = device->CreateCommandPool(R::QueueType::Graphics, "TexturePreview");
    if (!state->pool)
        return {};
    state->commands = state->pool->CreateCommandBuffer("TexturePreview.Blit");
    if (!state->commands)
        return {};

    R::RHITextureDesc desc;
    desc.extent = {width, height, 1};
    desc.usage = R::TextureUsageFlags::Sampled | (drawWaveform ? R::TextureUsageFlags::ColorAttachment : R::TextureUsageFlags::CopyDst);
    desc.debugName = "TexturePreview.Source";
    desc.format = drawWaveform ? R::TextureFormat::RGBA16F : R::TextureFormat::RGBA8;
    auto source = scene ? scene : device->CreateTexture(desc);
    desc.format = R::TextureFormat::RGBA8;
    desc.extent = {targetWidth, targetHeight, 1};
    desc.usage = R::TextureUsageFlags::ColorAttachment | R::TextureUsageFlags::CopySrc;
    if (scene)
        desc.usage = desc.usage | R::TextureUsageFlags::Sampled;
    desc.debugName = "TexturePreview.Target";
    state->target = device->CreateTexture(desc);
    if (!source || !state->target)
        return {};
    state->targetView = device->CreateTextureView(state->target, {});
    R::RHIBindingSetEntry image;
    image.binding = 0;
    image.type = R::BindingType::Texture;
    image.textureView = device->CreateTextureView(source, {});
    if (!state->targetView || !image.textureView)
        return {};
    R::RHIBindingSetEntry sampler;
    sampler.binding = 0;
    sampler.type = R::BindingType::Sampler;
    sampler.sampler = !imageUpload ? m_pipeline->resolveSampler : (targetWidth > width || targetHeight > height ? m_pipeline->clampedSampler : m_pipeline->sampler);
    R::RHIBindingSetDesc bindings;
    bindings.layout = m_pipeline->layout;
    bindings.entries = {image, sampler};
    state->bindings = device->CreateBindingSet(bindings);
    if (!state->bindings)
        return {};

    auto& commands = *state->commands;
    commands.Begin();
    if (!commands.IsRecording())
        return {};
    if (drawWaveform)
    {
        state->waveformPipeline = m_pipeline->waveform;
        if (!state->DrawWaveform(source, lines))
            return {};
    }
    else if (imageUpload)
    {
        auto backend = device->CreateUploadBackend();
        if (!backend)
            return {};
        state->upload = R::CreateBackendUploadContext(std::move(backend), 0u);
        if (!state->upload)
            return {};
        // Sample in bottom-origin image coordinates. Flipping UVs changes interpolation rounding.
        const auto pitch = width * 4u;
        for (uint32_t y = 0; y < height / 2; ++y)
            std::swap_ranges(pixels.data() + y * pitch, pixels.data() + (y + 1u) * pitch, pixels.data() + (height - 1u - y) * pitch);

        R::UploadTextureRequest upload;
        upload.destination = source;
        upload.data = pixels.data();
        upload.dataSize = pixels.size();
        upload.rowPitch = pitch;
        upload.slicePitch = pitch * height;
        upload.extent = {width, height, 1};
        upload.debugName = "TexturePreview.Upload";
        auto recorded = state->upload->SubmitUploadTexture(commands, upload);
        if (!recorded.accepted)
        {
            diagnostic = "thumbnail-blit-upload: " + recorded.diagnostic;
            return {};
        }
    }
    R::RHIBarrierDesc barrier;
    auto& transition = barrier.textureBarriers.emplace_back();
    transition.texture = state->target;
    transition.after = R::ResourceState::RenderTarget;
    transition.subresourceRange = state->targetView->GetDesc().subresourceRange;
    transition.destinationStageMask = R::PipelineStageMask::RenderTarget;
    transition.destinationAccessMask = R::AccessMask::ColorAttachmentWrite;
    if (!commands.BarrierChecked(barrier).Succeeded())
        return {};
    R::RHIRenderPassDesc pass;
    pass.renderArea = {0, 0, targetWidth, targetHeight};
    R::RHIRenderPassColorAttachmentDesc color;
    color.view = state->targetView;
    pass.colorAttachments = {color};
    commands.BeginRenderPass(pass);
    commands.SetViewport({0, 0, float(targetWidth), float(targetHeight), 0, 1});
    commands.SetScissor(pass.renderArea);
    commands.BindGraphicsPipeline(state->pipeline);
    commands.BindBindingSet(kPreviewSet, state->bindings);
    commands.Draw(3);
    commands.EndRenderPass();
    if (scene)
    {
        // UI registration requires a sampleable image after the readback restores its input state.
        transition.before = R::ResourceState::RenderTarget;
        transition.after = R::ResourceState::ShaderRead;
        transition.sourceStageMask = R::PipelineStageMask::RenderTarget;
        transition.destinationStageMask = R::PipelineStageMask::FragmentShader;
        transition.sourceAccessMask = R::AccessMask::ColorAttachmentWrite;
        transition.destinationAccessMask = R::AccessMask::ShaderRead;
        if (!commands.BarrierChecked(barrier).Succeeded())
            return {};
    }
    commands.End();

    diagnostic.clear();
    return state;
}
} // namespace NLS::Editor
