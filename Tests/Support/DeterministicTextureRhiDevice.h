#pragma once

#include "Rendering/RHI/Core/RHIDevice.h"

#include <memory>
#include <functional>
#include <string_view>
#include <utility>

namespace NLS::Tests
{
class DeterministicTextureRhiAdapter final : public NLS::Render::RHIAdapter
{
public:
    std::string_view GetDebugName() const override { return "DeterministicTextureRhiAdapter"; }
    NLS::Render::NativeBackendType GetBackendType() const override
    {
        return NLS::Render::NativeBackendType::None;
    }
    std::string_view GetVendor() const override { return "NullusTests"; }
    std::string_view GetHardware() const override { return "InMemoryTextureDevice"; }
};

class DeterministicRhiTexture final : public NLS::Render::RHITexture
{
public:
    explicit DeterministicRhiTexture(NLS::Render::RHITextureDesc desc,
        NLS::Render::ResourceState state = NLS::Render::ResourceState::Unknown)
        : m_desc(std::move(desc))
        , m_state(state)
    {
    }

    std::string_view GetDebugName() const override { return m_desc.debugName; }
    const NLS::Render::RHITextureDesc& GetDesc() const override { return m_desc; }
    NLS::Render::ResourceState GetState() const override
    {
        return m_state;
    }

private:
    NLS::Render::RHITextureDesc m_desc {};
    NLS::Render::ResourceState m_state = NLS::Render::ResourceState::Unknown;
};

class DeterministicRhiTextureView final : public NLS::Render::RHITextureView
{
public:
    DeterministicRhiTextureView(
        std::shared_ptr<NLS::Render::RHITexture> texture,
        NLS::Render::RHITextureViewDesc desc)
        : m_texture(std::move(texture))
        , m_desc(std::move(desc))
    {
    }

    std::string_view GetDebugName() const override { return m_desc.debugName; }
    const NLS::Render::RHITextureViewDesc& GetDesc() const override { return m_desc; }
    const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override
    {
        return m_texture;
    }

private:
    std::shared_ptr<NLS::Render::RHITexture> m_texture;
    NLS::Render::RHITextureViewDesc m_desc {};
};

class DeterministicTextureRhiDevice final : public NLS::Render::RHIDevice
{
public:
    using NLS::Render::RHIDevice::CreateBuffer;
    using NLS::Render::RHIDevice::CreateTexture;

    DeterministicTextureRhiDevice()
        : m_adapter(std::make_shared<DeterministicTextureRhiAdapter>())
    {
        m_nativeDeviceInfo.backend = NLS::Render::NativeBackendType::None;
        m_capabilities.backendReady = true;
        m_capabilities.supportsGraphics = true;
        m_capabilities.supportsCurrentSceneRenderer = true;
    }

    void EnableThreadedUploadFixture()
    {
        m_nativeDeviceInfo.backend = NLS::Render::NativeBackendType::DX12;
        m_capabilities.supportsCompute = true;
        m_capabilities.supportsSwapchain = true;
        m_capabilities.supportsOffscreenFramebuffers = true;
        m_capabilities.supportsMultiRenderTargets = true;
        m_capabilities.supportsExplicitBarriers = true;
        m_capabilities.supportsCentralizedDescriptorManagement = true;
        m_capabilities.supportsPipelineStateCache = true;
    }

    std::string_view GetDebugName() const override { return "DeterministicTextureRhiDevice"; }
    const std::shared_ptr<NLS::Render::RHIAdapter>& GetAdapter() const override { return m_adapter; }
    const NLS::Render::RHIDeviceCapabilities& GetCapabilities() const override { return m_capabilities; }
    NLS::Render::NativeRenderDeviceInfo GetNativeDeviceInfo() const override { return m_nativeDeviceInfo; }
    bool IsBackendReady() const override { return true; }
    std::shared_ptr<NLS::Render::RHIQueue> GetQueue(NLS::Render::QueueType) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHISwapchain> CreateSwapchain(
        const NLS::Render::SwapchainDesc&) override
    {
        return nullptr;
    }
    std::shared_ptr<NLS::Render::RHIBuffer> CreateBuffer(
        const NLS::Render::RHIBufferDesc&,
        const NLS::Render::RHIBufferUploadDesc&) override
    {
        return nullptr;
    }
    bool BeginInitialTextureUploadBatch() override
    {
        ++textureBatchBegins;
        return enableTextureBatch;
    }
    bool EndInitialTextureUploadBatch() override
    {
        ++textureBatchEnds;
        if (onEndTextureBatch)
            onEndTextureBatch();
        return !failTextureBatch;
    }
    std::shared_ptr<NLS::Render::RHITexture> CreateTexture(
        const NLS::Render::RHITextureDesc& desc,
        const NLS::Render::RHITextureUploadDesc& uploadDesc) override
    {
        ++textureCreateCalls;
        lastUploadHadData = uploadDesc.HasData();
        return std::make_shared<DeterministicRhiTexture>(desc, createdTextureState);
    }
    std::shared_ptr<NLS::Render::RHITextureView> CreateTextureView(
        const std::shared_ptr<NLS::Render::RHITexture>& texture,
        const NLS::Render::RHITextureViewDesc& desc) override
    {
        return std::make_shared<DeterministicRhiTextureView>(texture, desc);
    }
    std::shared_ptr<NLS::Render::RHISampler> CreateSampler(
        const NLS::Render::SamplerDesc&,
        std::string = {}) override
    {
        return nullptr;
    }
    std::shared_ptr<NLS::Render::RHIBindingLayout> CreateBindingLayout(
        const NLS::Render::RHIBindingLayoutDesc&) override
    {
        return nullptr;
    }
    std::shared_ptr<NLS::Render::RHIBindingSet> CreateBindingSet(
        const NLS::Render::RHIBindingSetDesc&) override
    {
        return nullptr;
    }
    std::shared_ptr<NLS::Render::RHIPipelineLayout> CreatePipelineLayout(
        const NLS::Render::RHIPipelineLayoutDesc&) override
    {
        return nullptr;
    }
    std::shared_ptr<NLS::Render::RHIShaderModule> CreateShaderModule(
        const NLS::Render::RHIShaderModuleDesc&) override
    {
        return nullptr;
    }
    std::shared_ptr<NLS::Render::RHIGraphicsPipeline> CreateGraphicsPipeline(
        const NLS::Render::RHIGraphicsPipelineDesc&) override
    {
        return nullptr;
    }
    std::shared_ptr<NLS::Render::RHIComputePipeline> CreateComputePipeline(
        const NLS::Render::RHIComputePipelineDesc&) override
    {
        return nullptr;
    }
    std::shared_ptr<NLS::Render::RHICommandPool> CreateCommandPool(
        NLS::Render::QueueType,
        std::string = {}) override
    {
        return nullptr;
    }
    std::shared_ptr<NLS::Render::RHIFence> CreateFence(std::string = {}) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHISemaphore> CreateSemaphore(std::string = {}) override
    {
        return nullptr;
    }
    void ReadPixels(
        const std::shared_ptr<NLS::Render::RHITexture>&,
        uint32_t,
        uint32_t,
        uint32_t,
        uint32_t,
        NLS::Render::EPixelDataFormat,
        NLS::Render::EPixelDataType,
        void*) override
    {
    }

    size_t textureCreateCalls = 0u;
    NLS::Render::ResourceState createdTextureState = NLS::Render::ResourceState::Unknown;
    bool lastUploadHadData = false;
    bool enableTextureBatch = false;
    bool failTextureBatch = false;
    size_t textureBatchBegins = 0u;
    size_t textureBatchEnds = 0u;
    std::function<void()> onEndTextureBatch;

private:
    std::shared_ptr<NLS::Render::RHIAdapter> m_adapter;
    NLS::Render::NativeRenderDeviceInfo m_nativeDeviceInfo {};
    NLS::Render::RHIDeviceCapabilities m_capabilities {};
};
} // namespace NLS::Tests
