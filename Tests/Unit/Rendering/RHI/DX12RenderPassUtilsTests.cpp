#include <gtest/gtest.h>

#if defined(_WIN32)
#include <memory>
#include <string_view>
#include <utility>

#include "Rendering/RHI/Backends/DX12/DX12RenderPassUtils.h"
#include "Rendering/RHI/Core/RHICommand.h"
#include "Rendering/RHI/Core/RHIResource.h"

namespace
{
    class TestTexture final : public NLS::Render::RHITexture
    {
    public:
        TestTexture(
            NLS::Render::RHITextureDesc desc,
            const bool requiresExternalClearValueMessageFilter = false)
            : m_desc(std::move(desc))
            , m_requiresExternalClearValueMessageFilter(requiresExternalClearValueMessageFilter)
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHITextureDesc& GetDesc() const override { return m_desc; }
        NLS::Render::ResourceState GetState() const override { return NLS::Render::ResourceState::Unknown; }
        bool RequiresExternalClearValueMessageFilter() const override
        {
            return m_requiresExternalClearValueMessageFilter;
        }

    private:
        NLS::Render::RHITextureDesc m_desc;
        bool m_requiresExternalClearValueMessageFilter = false;
    };

    class TestTextureView final : public NLS::Render::RHITextureView
    {
    public:
        explicit TestTextureView(std::shared_ptr<NLS::Render::RHITexture> texture)
            : m_texture(std::move(texture))
        {
        }

        std::string_view GetDebugName() const override { return "TestTextureView"; }
        const NLS::Render::RHITextureViewDesc& GetDesc() const override { return m_desc; }
        const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override { return m_texture; }

    private:
        std::shared_ptr<NLS::Render::RHITexture> m_texture;
        NLS::Render::RHITextureViewDesc m_desc;
    };

    std::shared_ptr<NLS::Render::RHITextureView> MakeTextureView(
        const NLS::Render::TextureUsageFlags usage,
        const bool requiresExternalClearValueMessageFilter = false)
    {
        NLS::Render::RHITextureDesc textureDesc;
        textureDesc.usage = usage;
        auto texture = std::make_shared<TestTexture>(
            textureDesc,
            requiresExternalClearValueMessageFilter);
        return std::make_shared<TestTextureView>(texture);
    }
}

TEST(DX12RenderPassUtilsTests, CollectsColorAndDepthStencilClearRequests)
{
    NLS::Render::RHIRenderPassDesc renderPassDesc;
    renderPassDesc.colorAttachments = {
        { nullptr, NLS::Render::LoadOp::Load, NLS::Render::StoreOp::Store, {} },
        { nullptr, NLS::Render::LoadOp::Clear, NLS::Render::StoreOp::Store, {} },
        { nullptr, NLS::Render::LoadOp::DontCare, NLS::Render::StoreOp::Store, {} }
    };

    NLS::Render::RHIRenderPassDepthStencilAttachmentDesc depthStencilAttachment;
    depthStencilAttachment.depthLoadOp = NLS::Render::LoadOp::Clear;
    depthStencilAttachment.stencilLoadOp = NLS::Render::LoadOp::Clear;
    renderPassDesc.depthStencilAttachment = depthStencilAttachment;

    const auto clearPlan = NLS::Render::BuildDX12RenderPassClearPlan(renderPassDesc);

    ASSERT_EQ(clearPlan.colorClearRequests.size(), 1u);
    EXPECT_EQ(clearPlan.colorClearRequests[0].attachmentIndex, 1u);
    EXPECT_FALSE(clearPlan.colorClearRequests[0].suppressClearValueMismatchWarning);
    EXPECT_TRUE(clearPlan.clearDepth);
    EXPECT_TRUE(clearPlan.clearStencil);
}

TEST(DX12RenderPassUtilsTests, SkipsAttachmentsThatDoNotRequestClear)
{
    NLS::Render::RHIRenderPassDesc renderPassDesc;
    renderPassDesc.colorAttachments = {
        { nullptr, NLS::Render::LoadOp::Load, NLS::Render::StoreOp::Store, {} },
        { nullptr, NLS::Render::LoadOp::DontCare, NLS::Render::StoreOp::Store, {} }
    };

    NLS::Render::RHIRenderPassDepthStencilAttachmentDesc depthStencilAttachment;
    depthStencilAttachment.depthLoadOp = NLS::Render::LoadOp::Load;
    depthStencilAttachment.stencilLoadOp = NLS::Render::LoadOp::DontCare;
    renderPassDesc.depthStencilAttachment = depthStencilAttachment;

    const auto clearPlan = NLS::Render::BuildDX12RenderPassClearPlan(renderPassDesc);

    EXPECT_TRUE(clearPlan.colorClearRequests.empty());
    EXPECT_FALSE(clearPlan.clearDepth);
    EXPECT_FALSE(clearPlan.clearStencil);
}

TEST(DX12RenderPassUtilsTests, SkipsReadOnlyDepthStencilClearRequests)
{
    NLS::Render::RHIRenderPassDesc renderPassDesc;
    NLS::Render::RHIRenderPassDepthStencilAttachmentDesc depthStencilAttachment;
    depthStencilAttachment.depthLoadOp = NLS::Render::LoadOp::Clear;
    depthStencilAttachment.stencilLoadOp = NLS::Render::LoadOp::Clear;
    depthStencilAttachment.readOnlyDepthStencil = true;
    renderPassDesc.depthStencilAttachment = depthStencilAttachment;

    const auto clearPlan = NLS::Render::BuildDX12RenderPassClearPlan(renderPassDesc);

    EXPECT_FALSE(clearPlan.clearDepth);
    EXPECT_FALSE(clearPlan.clearStencil);
}

TEST(DX12RenderPassUtilsTests, TracksExternalBackbufferClearRequestsSeparatelyFromOwnedRenderTargets)
{
    NLS::Render::RHIRenderPassDesc renderPassDesc;
    renderPassDesc.colorAttachments = {
        {
            MakeTextureView(NLS::Render::TextureUsageFlags::ColorAttachment),
            NLS::Render::LoadOp::Clear,
            NLS::Render::StoreOp::Store,
            {}
        },
        {
            MakeTextureView(
                NLS::Render::TextureUsageFlags::ColorAttachment |
                NLS::Render::TextureUsageFlags::Present,
                true),
            NLS::Render::LoadOp::Clear,
            NLS::Render::StoreOp::Store,
            {}
        }
    };

    const auto clearPlan = NLS::Render::BuildDX12RenderPassClearPlan(renderPassDesc);

    ASSERT_EQ(clearPlan.colorClearRequests.size(), 2u);
    EXPECT_EQ(clearPlan.colorClearRequests[0].attachmentIndex, 0u);
    EXPECT_FALSE(clearPlan.colorClearRequests[0].suppressClearValueMismatchWarning);
    EXPECT_EQ(clearPlan.colorClearRequests[1].attachmentIndex, 1u);
    EXPECT_TRUE(clearPlan.colorClearRequests[1].suppressClearValueMismatchWarning);
}

TEST(DX12RenderPassUtilsTests, PresentUsageAloneDoesNotSuppressOwnedRenderTargetClearWarnings)
{
    NLS::Render::RHIRenderPassDesc renderPassDesc;
    renderPassDesc.colorAttachments = {
        {
            MakeTextureView(
                NLS::Render::TextureUsageFlags::ColorAttachment |
                NLS::Render::TextureUsageFlags::Present),
            NLS::Render::LoadOp::Clear,
            NLS::Render::StoreOp::Store,
            {}
        }
    };

    const auto clearPlan = NLS::Render::BuildDX12RenderPassClearPlan(renderPassDesc);

    ASSERT_EQ(clearPlan.colorClearRequests.size(), 1u);
    EXPECT_EQ(clearPlan.colorClearRequests[0].attachmentIndex, 0u);
    EXPECT_FALSE(clearPlan.colorClearRequests[0].suppressClearValueMismatchWarning);
}

#endif
