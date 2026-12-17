#include <gtest/gtest.h>

#include <memory>
#include <string_view>
#include <vector>

#include "Rendering/RHI/Utils/PipelineCache/PipelineCache.h"
#include "Rendering/Resources/Shader.h"

namespace
{
    class TestBindingLayout final : public NLS::Render::RHIBindingLayout
    {
    public:
        explicit TestBindingLayout(NLS::Render::RHIBindingLayoutDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIBindingLayoutDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIBindingLayoutDesc m_desc;
    };

    class TestPipelineLayout final : public NLS::Render::RHIPipelineLayout
    {
    public:
        explicit TestPipelineLayout(NLS::Render::RHIPipelineLayoutDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIPipelineLayoutDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIPipelineLayoutDesc m_desc;
    };

    class TestShaderModule final : public NLS::Render::RHIShaderModule
    {
    public:
        explicit TestShaderModule(NLS::Render::RHIShaderModuleDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIShaderModuleDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIShaderModuleDesc m_desc;
    };

    std::shared_ptr<NLS::Render::RHIShaderModule> MakeShader(
        NLS::Render::ShaderStage stage,
        std::vector<uint8_t> bytecode,
        std::string toolchainFingerprint)
    {
        NLS::Render::RHIShaderModuleDesc desc;
        desc.stage = stage;
        desc.targetBackend = NLS::Render::NativeBackendType::DX12;
        desc.entryPoint = "main";
        desc.bytecode = std::move(bytecode);
        desc.shaderToolchainFingerprint = std::move(toolchainFingerprint);
        desc.debugName = stage == NLS::Render::ShaderStage::Vertex
            ? "TestVS"
            : "TestFS";
        return std::make_shared<TestShaderModule>(std::move(desc));
    }

    std::shared_ptr<NLS::Render::RHIPipelineLayout> MakePipelineLayout(uint32_t binding)
    {
        NLS::Render::RHIBindingLayoutEntry entry;
        entry.name = "FrameData";
        entry.type = NLS::Render::BindingType::UniformBuffer;
        entry.set = 0u;
        entry.binding = binding;
        entry.count = 1u;
        entry.stageMask = NLS::Render::ShaderStageMask::AllGraphics;

        NLS::Render::RHIBindingLayoutDesc bindingLayoutDesc;
        bindingLayoutDesc.entries.push_back(entry);
        bindingLayoutDesc.debugName = "FrameLayout";

        NLS::Render::RHIPipelineLayoutDesc pipelineLayoutDesc;
        pipelineLayoutDesc.bindingLayouts.push_back(std::make_shared<TestBindingLayout>(std::move(bindingLayoutDesc)));
        pipelineLayoutDesc.debugName = "PipelineLayout";
        return std::make_shared<TestPipelineLayout>(std::move(pipelineLayoutDesc));
    }

    NLS::Render::RHIGraphicsPipelineDesc MakeGraphicsDesc()
    {
        NLS::Render::RHIGraphicsPipelineDesc desc;
        desc.pipelineLayout = MakePipelineLayout(0u);
        desc.vertexShader = MakeShader(
            NLS::Render::ShaderStage::Vertex,
            { 0x01u, 0x02u, 0x03u, 0x04u },
            "dxc-1.8|vs_6_6|-O3");
        desc.fragmentShader = MakeShader(
            NLS::Render::ShaderStage::Fragment,
            { 0x10u, 0x20u, 0x30u, 0x40u },
            "dxc-1.8|ps_6_6|-O3");
        desc.renderTargetLayout.colorFormats = { NLS::Render::TextureFormat::RGBA8 };
        desc.renderTargetLayout.depthFormat = NLS::Render::TextureFormat::Depth24Stencil8;
        desc.renderTargetLayout.hasDepth = true;
        desc.debugName = "PipelineKeyTest";
        return desc;
    }

    NLS::Render::RHIComputePipelineDesc MakeComputeDesc()
    {
        NLS::Render::RHIComputePipelineDesc desc;
        desc.pipelineLayout = MakePipelineLayout(0u);
        desc.computeShader = MakeShader(
            NLS::Render::ShaderStage::Compute,
            { 0xA0u, 0xB1u, 0xC2u, 0xD3u },
            "dxc-1.8|cs_6_6|-O3");
        desc.debugName = "LightGridInjectionPipeline";
        return desc;
    }
}

TEST(PipelineCacheKeyTests, GraphicsKeyChangesWhenShaderBytecodeChanges)
{
    auto baseDesc = MakeGraphicsDesc();
    auto changedDesc = MakeGraphicsDesc();
    changedDesc.fragmentShader = MakeShader(
        NLS::Render::ShaderStage::Fragment,
        { 0x10u, 0x20u, 0x30u, 0x41u },
        "dxc-1.8|ps_6_6|-O3");

    const auto baseKey = NLS::Render::BuildGraphicsPipelineCacheKey(baseDesc);
    const auto changedKey = NLS::Render::BuildGraphicsPipelineCacheKey(changedDesc);

    EXPECT_TRUE(baseKey.IsValid());
    EXPECT_NE(baseKey.hash, changedKey.hash);
}

TEST(PipelineCacheKeyTests, GraphicsKeyChangesWhenShaderToolchainFingerprintChanges)
{
    auto baseDesc = MakeGraphicsDesc();
    auto changedDesc = MakeGraphicsDesc();
    changedDesc.vertexShader = MakeShader(
        NLS::Render::ShaderStage::Vertex,
        { 0x01u, 0x02u, 0x03u, 0x04u },
        "dxc-1.9|vs_6_8|-O3");

    const auto baseKey = NLS::Render::BuildGraphicsPipelineCacheKey(baseDesc);
    const auto changedKey = NLS::Render::BuildGraphicsPipelineCacheKey(changedDesc);

    EXPECT_NE(baseKey.hash, changedKey.hash);
}

TEST(PipelineCacheKeyTests, GraphicsKeyChangesWhenBindingLayoutChanges)
{
    auto baseDesc = MakeGraphicsDesc();
    auto changedDesc = MakeGraphicsDesc();
    changedDesc.pipelineLayout = MakePipelineLayout(1u);

    const auto baseKey = NLS::Render::BuildGraphicsPipelineCacheKey(baseDesc);
    const auto changedKey = NLS::Render::BuildGraphicsPipelineCacheKey(changedDesc);

    EXPECT_NE(baseKey.hash, changedKey.hash);
}

TEST(PipelineCacheKeyTests, GraphicsKeyChangesWhenRenderTargetLayoutChanges)
{
    auto baseDesc = MakeGraphicsDesc();
    auto changedDesc = MakeGraphicsDesc();
    changedDesc.renderTargetLayout.colorFormats = { NLS::Render::TextureFormat::RGBA16F };

    const auto baseKey = NLS::Render::BuildGraphicsPipelineCacheKey(baseDesc);
    const auto changedKey = NLS::Render::BuildGraphicsPipelineCacheKey(changedDesc);

    EXPECT_NE(baseKey.hash, changedKey.hash);
}

TEST(PipelineCacheKeyTests, GraphicsKeyChangesWhenColorAttachmentColorSpaceChanges)
{
    auto baseDesc = MakeGraphicsDesc();
    baseDesc.renderTargetLayout.colorSpaces = { NLS::Render::TextureColorSpace::Linear };
    auto changedDesc = baseDesc;
    changedDesc.renderTargetLayout.colorSpaces = { NLS::Render::TextureColorSpace::SRGB };

    const auto baseKey = NLS::Render::BuildGraphicsPipelineCacheKey(baseDesc);
    const auto changedKey = NLS::Render::BuildGraphicsPipelineCacheKey(changedDesc);

    EXPECT_NE(baseKey.hash, changedKey.hash);
}

TEST(PipelineCacheKeyTests, ShaderArtifactToolchainFingerprintIncludesProfileCacheKeyAndArtifactPath)
{
    NLS::Render::ShaderCompilationOutput output;
    output.cacheKey = "shader-cache-key";
    output.artifactPath = "Cache/Shaders/Test.vs.dxil";

    const auto fingerprint = NLS::Render::BuildShaderArtifactToolchainFingerprint(
        NLS::Render::ShaderTargetPlatform::DXIL,
        "vs_6_6",
        "VSMain",
        output);

    EXPECT_EQ(fingerprint, "DXIL|vs_6_6|VSMain|shader-cache-key|Cache/Shaders/Test.vs.dxil");
}

TEST(PipelineCacheKeyTests, GraphicsKeyChangesWhenExpandedBlendStateChanges)
{
    auto baseDesc = MakeGraphicsDesc();
    auto changedDesc = MakeGraphicsDesc();
    changedDesc.blendState.independentBlendEnable = true;
    changedDesc.blendState.renderTargets.resize(2u);
    changedDesc.blendState.renderTargets[0].blendEnable = true;
    changedDesc.blendState.renderTargets[0].colorWriteMask = NLS::Render::RHIColorWriteMask::All;
    changedDesc.blendState.renderTargets[1].blendEnable = false;
    changedDesc.blendState.renderTargets[1].colorWriteMask = NLS::Render::RHIColorWriteMask::Red;

    const auto baseKey = NLS::Render::BuildGraphicsPipelineCacheKey(baseDesc);
    const auto changedKey = NLS::Render::BuildGraphicsPipelineCacheKey(changedDesc);

    EXPECT_NE(baseKey.hash, changedKey.hash);
}

TEST(PipelineCacheKeyTests, GraphicsKeyChangesWhenRasterMsaaFlagChanges)
{
    auto baseDesc = MakeGraphicsDesc();
    auto changedDesc = MakeGraphicsDesc();
    changedDesc.rasterState.multisampleEnable = true;
    changedDesc.renderTargetLayout.sampleCount = 4u;

    const auto baseKey = NLS::Render::BuildGraphicsPipelineCacheKey(baseDesc);
    const auto changedKey = NLS::Render::BuildGraphicsPipelineCacheKey(changedDesc);

    EXPECT_NE(baseKey.hash, changedKey.hash);
}

TEST(PipelineCacheKeyTests, ComputeKeyChangesWhenShaderBytecodeAndToolchainChange)
{
    auto baseDesc = MakeComputeDesc();
    auto changedBytecodeDesc = MakeComputeDesc();
    changedBytecodeDesc.computeShader = MakeShader(
        NLS::Render::ShaderStage::Compute,
        { 0xA0u, 0xB1u, 0xC2u, 0xD4u },
        "dxc-1.8|cs_6_6|-O3");

    auto changedToolchainDesc = MakeComputeDesc();
    changedToolchainDesc.computeShader = MakeShader(
        NLS::Render::ShaderStage::Compute,
        { 0xA0u, 0xB1u, 0xC2u, 0xD3u },
        "dxc-1.9|cs_6_8|-O3");

    const auto baseKey = NLS::Render::BuildComputePipelineCacheKey(baseDesc);
    const auto changedBytecodeKey = NLS::Render::BuildComputePipelineCacheKey(changedBytecodeDesc);
    const auto changedToolchainKey = NLS::Render::BuildComputePipelineCacheKey(changedToolchainDesc);

    EXPECT_TRUE(baseKey.IsValid());
    EXPECT_NE(baseKey.hash, changedBytecodeKey.hash);
    EXPECT_NE(baseKey.hash, changedToolchainKey.hash);
}
