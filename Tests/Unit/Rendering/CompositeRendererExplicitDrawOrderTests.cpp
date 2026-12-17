#include <gtest/gtest.h>

#include <Rendering/Context/RenderScenePackageBuilder.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Core/ServiceLocator.h"
#include "Rendering/Core/CompositeRenderer.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Core/FrameObjectBindingProvider.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/RHI/Core/RHIBinding.h"
#include "Rendering/RHI/Core/RHICommand.h"
#include "Rendering/RHI/Core/RHIMesh.h"
#include "Rendering/RHI/Core/RHIPipeline.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/Entities/Camera.h"

namespace
{
    class TestCommandBuffer final : public NLS::Render::RHICommandBuffer
    {
    public:
        std::string_view GetDebugName() const override { return "TestCommandBuffer"; }
        void Begin() override {}
        void End() override {}
        void Reset() override {}
        bool IsRecording() const override { return true; }
        NLS::Render::NativeHandle GetNativeCommandBuffer() const override { return {}; }
        void BeginRenderPass(const NLS::Render::RHIRenderPassDesc&) override {}
        void EndRenderPass() override {}
        void SetViewport(const NLS::Render::RHIViewport&) override {}
        void SetScissor(const NLS::Render::RHIRect2D&) override {}
        void BindGraphicsPipeline(const std::shared_ptr<NLS::Render::RHIGraphicsPipeline>&) override {}
        void BindComputePipeline(const std::shared_ptr<NLS::Render::RHIComputePipeline>&) override {}
        void BindBindingSet(uint32_t, const std::shared_ptr<NLS::Render::RHIBindingSet>&) override {}
        void PushConstants(NLS::Render::ShaderStageMask, uint32_t, uint32_t, const void*) override {}
        void BindVertexBuffer(uint32_t, const NLS::Render::RHIVertexBufferView&) override {}
        void BindIndexBuffer(const NLS::Render::RHIIndexBufferView&) override {}
        void Draw(uint32_t, uint32_t, uint32_t, uint32_t) override {}
        void DrawIndexed(uint32_t, uint32_t, uint32_t, int32_t, uint32_t) override {}
        void Dispatch(uint32_t, uint32_t, uint32_t) override {}
        void CopyBuffer(
            const std::shared_ptr<NLS::Render::RHIBuffer>&,
            const std::shared_ptr<NLS::Render::RHIBuffer>&,
            const NLS::Render::RHIBufferCopyRegion&) override {}
        void CopyBufferToTexture(const NLS::Render::RHIBufferToTextureCopyDesc&) override {}
        void CopyTexture(const NLS::Render::RHITextureCopyDesc&) override {}
        void Barrier(const NLS::Render::RHIBarrierDesc&) override {}
    };

    class OrderRecordingBindingProvider final : public NLS::Render::FrameObjectBindingProvider
    {
    public:
        OrderRecordingBindingProvider(
            NLS::Render::CompositeRenderer& renderer,
            std::vector<std::string>& events)
            : FrameObjectBindingProvider(renderer)
            , m_events(events)
        {
        }

    protected:
        bool OnPrepareDraw(PipelineState&, const NLS::Render::Drawable&) override
        {
            m_events.push_back("provider-before");
            return true;
        }

        void OnPrepareExplicitDraw(
            NLS::Render::RHICommandBuffer&,
            PipelineState&,
            const NLS::Render::Drawable&) override
        {
            m_events.push_back("provider-prepare");
        }

    private:
        std::vector<std::string>& m_events;
    };

    class OrderRecordingRenderer final : public NLS::Render::CompositeRenderer
    {
    public:
        OrderRecordingRenderer(NLS::Render::Driver& driver, std::vector<std::string>& events)
            : CompositeRenderer(driver)
            , m_events(events)
            , m_commandBuffer(std::make_shared<TestCommandBuffer>())
        {
        }

    protected:
        bool PrepareRecordedDraw(
            PipelineState,
            const NLS::Render::Drawable&,
            PreparedRecordedDraw& outDraw) const override
        {
            outDraw.commandBuffer = m_commandBuffer;
            outDraw.instanceCount = 1u;
            return true;
        }

        bool PrepareRecordedDraw(
            PipelineState pipelineState,
            const NLS::Render::Drawable& drawable,
            std::string_view lightMode,
            PreparedRecordedDraw& outDraw) const override
        {
            (void) lightMode;
            return PrepareRecordedDraw(pipelineState, drawable, outDraw);
        }

        void BindPreparedGraphicsPipeline(const PreparedRecordedDraw&) const override
        {
            m_events.push_back("pipeline");
        }

        void BindPreparedMaterialBindingSet(const PreparedRecordedDraw&) const override
        {
            m_events.push_back("material");
        }

        void SubmitPreparedDraw(const PreparedRecordedDraw&) const override
        {
            m_events.push_back("draw");
        }

    private:
        std::vector<std::string>& m_events;
        std::shared_ptr<NLS::Render::RHICommandBuffer> m_commandBuffer;
    };

    class TestGraphicsPipeline final : public NLS::Render::RHIGraphicsPipeline
    {
    public:
        explicit TestGraphicsPipeline(std::string debugName)
        {
            m_desc.debugName = std::move(debugName);
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIGraphicsPipelineDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIGraphicsPipelineDesc m_desc {};
    };

    class TestBindingSet final : public NLS::Render::RHIBindingSet
    {
    public:
        explicit TestBindingSet(std::string debugName)
        {
            m_desc.debugName = std::move(debugName);
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIBindingSetDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIBindingSetDesc m_desc {};
    };

    class TestMesh final : public NLS::Render::RHIMesh
    {
    public:
        std::shared_ptr<NLS::Render::RHIBuffer> GetVertexBuffer() const override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIBuffer> GetIndexBuffer() const override { return nullptr; }
        uint32_t GetVertexCount() const override { return 3u; }
        uint32_t GetIndexCount() const override { return 0u; }
        NLS::Render::EPrimitiveMode GetPrimitiveMode() const override { return NLS::Render::EPrimitiveMode::TRIANGLES; }
        uint32_t GetVertexStride() const override { return 0u; }
        NLS::Render::IndexType GetIndexType() const override { return NLS::Render::IndexType::UInt32; }
    };

    class ThreadedRecordingRenderer final : public NLS::Render::CompositeRenderer
    {
    public:
        explicit ThreadedRecordingRenderer(NLS::Render::Driver& driver)
            : CompositeRenderer(driver)
            , m_pipeline(std::make_shared<TestGraphicsPipeline>("ThreadedPipeline"))
            , m_materialBindingSet(std::make_shared<TestBindingSet>("ThreadedMaterialBindingSet"))
            , m_mesh(std::make_shared<TestMesh>())
        {
        }

    protected:
        NLS::Render::RenderSceneBuildCommand BuildRenderSceneCommand(
            const NLS::Render::RenderFramePacket& packet) override
        {
            return [packet, commands = std::move(m_threadedRecordedDrawCommands)](const size_t) mutable
            {
                NLS::Render::RenderSceneBuildData scene;
                scene.visibleOpaqueDrawCount = static_cast<uint64_t>(commands.size());
                scene.recordedDrawCommands = std::move(commands);
                return NLS::Render::BuildRenderScenePackage(packet, std::move(scene));
            };
        }

        bool PrepareRecordedDraw(
            PipelineState,
            const NLS::Render::Drawable&,
            PreparedRecordedDraw& outDraw) const override
        {
            outDraw.commandBuffer.reset();
            outDraw.pipeline = m_pipeline;
            outDraw.materialBindingSet = m_materialBindingSet;
            outDraw.mesh = m_mesh;
            outDraw.instanceCount = 1u;
            return true;
        }

        bool PrepareRecordedDraw(
            PipelineState pipelineState,
            const NLS::Render::Drawable& drawable,
            std::string_view lightMode,
            PreparedRecordedDraw& outDraw) const override
        {
            (void) lightMode;
            return PrepareRecordedDraw(pipelineState, drawable, outDraw);
        }

    private:
        std::shared_ptr<NLS::Render::RHIGraphicsPipeline> m_pipeline;
        std::shared_ptr<NLS::Render::RHIBindingSet> m_materialBindingSet;
        std::shared_ptr<NLS::Render::RHIMesh> m_mesh;
    };

    class CountingRenderPass final : public NLS::Render::ARenderPass
    {
    public:
        explicit CountingRenderPass(NLS::Render::CompositeRenderer& renderer)
            : ARenderPass(renderer)
        {
        }

        uint32_t drawCalls = 0u;

    protected:
        void Draw(PipelineState) override
        {
            ++drawCalls;
        }
    };

    NLS::Render::FrameDescriptor MakeFrameDescriptor(NLS::Render::Camera& camera)
    {
        NLS::Render::FrameDescriptor frameDescriptor;
        frameDescriptor.renderWidth = 64u;
        frameDescriptor.renderHeight = 64u;
        frameDescriptor.camera = &camera;
        return frameDescriptor;
    }

    NLS::Render::DriverSettings MakeThreadedDrawOrderSettings()
    {
        NLS::Render::DriverSettings settings;
        settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
        settings.enableExplicitRHI = false;
        settings.framesInFlight = 1u;
        return settings;
    }
}

TEST(CompositeRendererExplicitDrawOrderTests, SubmitsDrawWithoutOptionalFeatureRegistry)
{
    NLS::Render::Driver driver(MakeThreadedDrawOrderSettings());
    NLS::Core::ServiceLocator::Provide(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    std::vector<std::string> events;
    OrderRecordingRenderer renderer(driver, events);

    NLS::Render::PipelineState pipelineState;
    NLS::Render::Drawable drawable;
    NLS::Render::Camera camera;
    const auto frameDescriptor = MakeFrameDescriptor(camera);

    renderer.BeginFrame(frameDescriptor);
    renderer.DrawEntity(pipelineState, drawable);
    renderer.EndFrame();

    const std::vector<std::string> expected = { "pipeline", "material", "draw" };
    EXPECT_EQ(events, expected);
}

TEST(CompositeRendererExplicitDrawOrderTests, RunsRendererOwnedBindingPreparationBeforeMaterialSubmission)
{
    NLS::Render::Driver driver(MakeThreadedDrawOrderSettings());
    NLS::Core::ServiceLocator::Provide(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    std::vector<std::string> events;
    OrderRecordingRenderer renderer(driver, events);
    renderer.SetFrameObjectBindingProvider(std::make_unique<OrderRecordingBindingProvider>(renderer, events));

    NLS::Render::PipelineState pipelineState;
    NLS::Render::Drawable drawable;
    NLS::Render::Camera camera;
    const auto frameDescriptor = MakeFrameDescriptor(camera);

    renderer.BeginFrame(frameDescriptor);
    renderer.DrawEntity(pipelineState, drawable);
    renderer.EndFrame();

    const std::vector<std::string> expected = {
        "provider-before",
        "pipeline",
        "provider-prepare",
        "material",
        "draw"
    };
    EXPECT_EQ(events, expected);
}

TEST(CompositeRendererExplicitDrawOrderTests, CompositeRendererFinalizesThreadedPublishDiagnosticsAfterFrameEnd)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    static auto driver = std::make_unique<NLS::Render::Driver>(settings);
    NLS::Core::ServiceLocator::Provide(*driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(*driver);
    std::vector<std::string> events;
    OrderRecordingRenderer renderer(*driver, events);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    renderer.BeginFrame(frameDescriptor);
    renderer.EndFrame();

    ASSERT_TRUE(renderer.IsFrameInfoValid());
    const auto& frameInfo = renderer.GetFrameInfo();
    EXPECT_EQ(frameInfo.inFlightFrameCount, 1u);
    EXPECT_EQ(frameInfo.blockedFrameCount, 0u);
    EXPECT_EQ(frameInfo.publishState, NLS::Render::FramePublishState::Open);
}

TEST(CompositeRendererExplicitDrawOrderTests, RenderCommandBuildsCompositePassesAfterPublication)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    ThreadedRecordingRenderer renderer(driver);
    const auto capturedPackage = std::make_shared<std::optional<NLS::Render::RenderScenePackage>>();
    NLS::Render::DriverTestAccess::SetRenderSceneObserver(driver,
        [capturedPackage](const auto&, const auto& package) { *capturedPackage = package; });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    NLS::Render::PipelineState pipelineState;
    NLS::Render::Drawable drawable;

    renderer.BeginFrame(frameDescriptor);
    renderer.DrawEntity(pipelineState, drawable);
    renderer.EndFrame();

    EXPECT_FALSE(capturedPackage->has_value());
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
    NLS::Render::DriverTestAccess::SetRenderSceneObserver(driver, {});
    ASSERT_TRUE(capturedPackage->has_value());
    EXPECT_EQ(capturedPackage->value().recordedDrawCommands.size(), 1u);
    EXPECT_EQ(capturedPackage->value().opaqueDrawCount, 1u);
}

TEST(CompositeRendererExplicitDrawOrderTests, ExplicitSwapchainPassDoesNotDrawWhenBackbufferViewIsMissing)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    NLS::Render::CompositeRenderer renderer(driver);
    CountingRenderPass pass(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    renderer.BeginFrame(frameDescriptor);
    renderer.ExecutePass(pass);
    renderer.EndFrame();

    explicitFrameResources.reset();
    EXPECT_EQ(pass.drawCalls, 0u);
}
