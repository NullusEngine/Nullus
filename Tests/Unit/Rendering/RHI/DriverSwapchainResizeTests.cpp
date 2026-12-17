#include <gtest/gtest.h>

#include <memory>
#include <future>
#include <atomic>
#include <stdexcept>
#include <string_view>

#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Context/DriverInternal.h"
#include "Rendering/Context/RenderCommandPipe.h"
#include "Rendering/Context/RenderingThreadSystem.h"
#include "Rendering/Context/RenderScenePackage.h"
#include "Rendering/Context/RenderScenePackageBuilder.h"
#include "Rendering/Context/RenderThreadCoordinator.h"
#include "Rendering/Context/RhiCommandListExecutor.h"
#include "Rendering/Context/SwapchainResizePolicy.h"
#include "Rendering/RHI/Core/RHICommand.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Core/RHISwapchain.h"
#include "Rendering/RHI/Utils/ResourceStateTracker/ResourceStateTracker.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Tests/Support/RenderingThreadTestHelpers.h"

#if defined(_WIN32)
    #include "Windowing/Context/Device.h"
    #include "Windowing/Settings/WindowSettings.h"
    #include "Windowing/Window.h"
#endif

namespace
{
    class TestTexture final : public NLS::Render::RHITexture
    {
    public:
        std::string_view GetDebugName() const override { return "TestTexture"; }
        const NLS::Render::RHITextureDesc& GetDesc() const override { return m_desc; }
        NLS::Render::ResourceState GetState() const override { return NLS::Render::ResourceState::Present; }

    private:
        NLS::Render::RHITextureDesc m_desc{};
    };

    class TestTextureView final : public NLS::Render::RHITextureView
    {
    public:
        TestTextureView() = default;
        explicit TestTextureView(std::shared_ptr<NLS::Render::RHITexture> texture)
            : m_texture(std::move(texture))
        {
        }

        std::string_view GetDebugName() const override { return "TestTextureView"; }
        const NLS::Render::RHITextureViewDesc& GetDesc() const override { return m_desc; }
        const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override { return m_texture; }

    private:
        NLS::Render::RHITextureViewDesc m_desc{};
        std::shared_ptr<NLS::Render::RHITexture> m_texture;
    };

    class TestSwapchain final : public NLS::Render::RHISwapchain
    {
    public:
        explicit TestSwapchain(std::weak_ptr<NLS::Render::RHITextureView> trackedView)
            : m_trackedView(std::move(trackedView))
        {
        }

        std::string_view GetDebugName() const override { return "TestSwapchain"; }
        const NLS::Render::SwapchainDesc& GetDesc() const override { return m_desc; }
        uint32_t GetImageCount() const override { return 2u; }

        std::optional<NLS::Render::RHIAcquiredImage> AcquireNextImage(
            const std::shared_ptr<NLS::Render::RHISemaphore>&,
            const std::shared_ptr<NLS::Render::RHIFence>&) override
        {
            return std::nullopt;
        }

        std::shared_ptr<NLS::Render::RHITextureView> GetBackbufferView(uint32_t index) override
        {
            return index == 1u ? m_trackedView.lock() : nullptr;
        }

        bool Resize(uint32_t width, uint32_t height) override
        {
            resizeCalled = true;
            ++resizeCalls;
            resizeWidth = width;
            resizeHeight = height;
            backbufferReleasedBeforeResize = m_trackedView.expired();
            backbufferTextureReleasedBeforeResize = m_trackedTexture.expired();
            if (!resizeResult)
                return false;
            m_desc.width = width;
            m_desc.height = height;
            return true;
        }

        bool SetExclusiveFullscreen(bool enabled, uint32_t refreshRateHz) override
        {
            exclusiveFullscreenCalls.push_back({ enabled, refreshRateHz });
            if (!exclusiveFullscreenResult)
                return false;
            m_desc.exclusiveFullscreen = enabled;
            m_desc.refreshRateHz = refreshRateHz;
            return true;
        }

        void SetTrackedTexture(std::weak_ptr<NLS::Render::RHITexture> trackedTexture)
        {
            m_trackedTexture = std::move(trackedTexture);
        }

        std::atomic_bool resizeCalled{ false };
        uint32_t resizeCalls = 0u;
        bool resizeResult = true;
        bool backbufferReleasedBeforeResize = false;
        bool backbufferTextureReleasedBeforeResize = false;
        uint32_t resizeWidth = 0;
        uint32_t resizeHeight = 0;
        struct ExclusiveFullscreenCall
        {
            bool enabled;
            uint32_t refreshRateHz;
        };
        std::vector<ExclusiveFullscreenCall> exclusiveFullscreenCalls;
        bool exclusiveFullscreenResult = true;

    private:
        NLS::Render::SwapchainDesc m_desc{};
        std::weak_ptr<NLS::Render::RHITextureView> m_trackedView;
        std::weak_ptr<NLS::Render::RHITexture> m_trackedTexture;
    };

    class TestCommandBuffer final : public NLS::Render::RHICommandBuffer
    {
    public:
        std::string_view GetDebugName() const override { return "TestCommandBuffer"; }
        void Begin() override { recording = true; }
        void End() override { recording = false; }
        void Reset() override
        {
            ++resetCalls;
            recording = false;
        }
        bool IsRecording() const override { return recording; }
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

        bool recording = false;
        uint32_t resetCalls = 0u;
    };

    class TestCommandPool final : public NLS::Render::RHICommandPool
    {
    public:
        std::string_view GetDebugName() const override { return "TestCommandPool"; }
        NLS::Render::QueueType GetQueueType() const override { return NLS::Render::QueueType::Graphics; }
        std::shared_ptr<NLS::Render::RHICommandBuffer> CreateCommandBuffer(std::string) override { return commandBuffer; }
        void Reset() override { ++resetCalls; }

        std::shared_ptr<TestCommandBuffer> commandBuffer;
        uint32_t resetCalls = 0u;
    };

    class BlockingGpuFence final : public NLS::Render::RHIFence
    {
    public:
        std::string_view GetDebugName() const override { return "ResizeGpuFence"; }
        bool IsSignaled() const override { return signaled.load(); }
        void Reset() override { signaled = false; }
        bool Wait(uint64_t timeoutNanoseconds) override
        {
            waitStarted.Signal();
            if (!release.WaitFor(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::nanoseconds(timeoutNanoseconds))))
                return false;
            signaled = true;
            return true;
        }
        NLS::Render::RenderCommandEvent waitStarted;
        NLS::Render::RenderCommandEvent release;
        std::atomic_bool signaled{ false };
    };
    } // namespace

    TEST(DriverSwapchainResizeTests, PendingOverlayIsConsumedOnlyByItsOwnWindowAndCanBeRetried)
    {
        using namespace NLS::Render;
        DriverSettings settings;
        settings.graphicsBackend = EGraphicsBackend::NONE;
        settings.enableExplicitRHI = false;
        Driver driver(settings);
        const auto main = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView>{});
        const auto child = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView>{});
        DriverTestAccess::SetExplicitSwapchain(driver, main);
        auto* impl = DriverTestAccess::GetImplForTesting(driver);
        ASSERT_NE(impl, nullptr);
        auto snapshot = std::make_shared<NLS::UI::UiDrawDataSnapshot>();
        snapshot->hasVisibleDraws = true;
        snapshot->contentSignature = 42u;
        impl->activeSwapchain = child;
        DriverUIAccess::PublishUiDrawDataSnapshot(driver, snapshot);
        impl->activeSwapchain.reset();

        RenderScenePackage package;
        package.targetSwapchain = main;
        uint64_t consumed = 0u;
        uint64_t revision = 0u;
        EXPECT_EQ(DriverUIAccess::ConsumePendingUiDrawDataSnapshot(driver, &consumed, &revision, &package), nullptr);
        EXPECT_EQ(consumed, 0u);
        EXPECT_EQ(revision, 0u);
        package.targetSwapchain = child;
        ASSERT_EQ(DriverUIAccess::ConsumePendingUiDrawDataSnapshot(driver, &consumed, &revision, &package), snapshot);
        ASSERT_NE(revision, 0u);
        const auto childRevision = revision;
        ASSERT_TRUE(DriverUIAccess::RestoreConsumedUiDrawDataSnapshotIfUnchanged(driver, snapshot, consumed));
        ASSERT_EQ(DriverUIAccess::ConsumePendingUiDrawDataSnapshot(driver, &consumed, &revision, &package), snapshot);
        EXPECT_EQ(revision, childRevision);
        ASSERT_NE(impl->uiHistory.Find(childRevision), nullptr);
        EXPECT_FALSE(impl->uiHistory.Find(childRevision)->presented);

        DriverUIAccess::PublishUiDrawDataSnapshot(driver, snapshot);
        package.targetSwapchain = main;
        ASSERT_EQ(DriverUIAccess::ConsumePendingUiDrawDataSnapshot(driver, &consumed, &revision, &package), snapshot);
        EXPECT_NE(revision, childRevision);
        DriverUIAccess::RecordUiOverlayPresentationSucceeded(driver, snapshot, childRevision);
        ASSERT_NE(impl->uiHistory.Find(revision), nullptr);
        ASSERT_NE(impl->uiHistory.Find(childRevision), nullptr);
        EXPECT_FALSE(impl->uiHistory.Find(revision)->presented);
        EXPECT_TRUE(impl->uiHistory.Find(childRevision)->presented);
    }

    TEST(DriverSwapchainResizeTests, TextureUpdatesInvalidateOnlyWindowsSamplingThatTexture)
    {
        using namespace NLS::Render;
        SwapchainUiHistory history;
        const auto scene = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView>{});
        const auto inspector = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView>{});
        const auto first = history.Observe(scene, 42u, {8u, 9u}).generation;
        const auto second = history.Observe(inspector, 42u, {10u}).generation;
        history.InvalidateTextures({7u, 9u});
        EXPECT_EQ(history.Find(first), nullptr);
        EXPECT_NE(history.Observe(scene, 42u, {8u, 9u}).generation, first);
        EXPECT_EQ(history.Observe(inspector, 42u, {10u}).generation, second);
        EXPECT_NE(history.Observe(inspector, 42u, {11u}).generation, second);
        EXPECT_EQ(history.Find(second), nullptr);
    }

    TEST(DriverSwapchainResizeTests, RejectsLateCompletionsAfterContentChangeResizeOrWindowDestruction)
    {
        using namespace NLS::Render;
        SwapchainUiHistory history;
        auto window = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView>{});
        const auto other = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView>{});
        const auto unchanged = history.Observe(other, 1u, {}).generation;
        const auto first = history.Observe(window, 1u, {}).generation;
        const auto next = history.Observe(window, 2u, {}).generation;
        EXPECT_EQ(history.Find(first), nullptr);
        history.Invalidate(window);
        EXPECT_EQ(history.Find(next), nullptr);
        EXPECT_EQ(history.Observe(other, 1u, {}).generation, unchanged);
        const auto resized = history.Observe(window, 2u, {}).generation;
        EXPECT_NE(resized, next);
        std::weak_ptr<RHISwapchain> weakWindow = window;
        window.reset();
        EXPECT_TRUE(weakWindow.expired());
        EXPECT_EQ(history.Observe(other, 1u, {}).generation, unchanged);
        EXPECT_EQ(history.Find(resized), nullptr);
        history.Invalidate();
        EXPECT_EQ(history.Find(unchanged), nullptr);
    }

TEST(DriverSwapchainResizeTests, ReleasesFrameContextBackbufferViewsBeforeResizingSwapchain)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);

    auto view = std::make_shared<TestTextureView>();
    std::weak_ptr<NLS::Render::RHITextureView> weakView = view;
    auto swapchain = std::make_shared<TestSwapchain>(weakView);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0);
    auto commandBuffer = std::make_shared<TestCommandBuffer>();
    auto commandPool = std::make_shared<TestCommandPool>();
    commandPool->commandBuffer = commandBuffer;
    frameContext.swapchainBackbufferView = view;
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    view.reset();

    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    driver.ResizePlatformSwapchain(1664u, 941u);
    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::DriverUIAccess::PresentSwapchain(driver);

    EXPECT_TRUE(swapchain->resizeCalled);
    EXPECT_EQ(swapchain->resizeWidth, 1664u);
    EXPECT_EQ(swapchain->resizeHeight, 941u);
    EXPECT_TRUE(swapchain->backbufferReleasedBeforeResize);
    EXPECT_EQ(frameContext.swapchainBackbufferView, nullptr);
    EXPECT_EQ(commandBuffer->resetCalls, 1u);
    EXPECT_EQ(commandPool->resetCalls, 1u);
}

TEST(DriverSwapchainResizeTests, ClearsTrackedBackbufferTextureStatesBeforeResizingSwapchain)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);

    auto texture = std::make_shared<TestTexture>();
    auto view = std::make_shared<TestTextureView>(texture);
    std::weak_ptr<NLS::Render::RHITextureView> weakView = view;
    std::weak_ptr<NLS::Render::RHITexture> weakTexture = texture;
    auto swapchain = std::make_shared<TestSwapchain>(weakView);
    swapchain->SetTrackedTexture(weakTexture);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0);
    frameContext.swapchainBackbufferView = view;
    frameContext.explicitReadbackTexture = texture;
    frameContext.resourceStateTracker = NLS::Render::CreateDefaultResourceStateTracker();

    NLS::Render::RHIBarrierDesc trackedBackbufferState;
    NLS::Render::RHITextureBarrier barrier;
    barrier.texture = texture;
    barrier.after = NLS::Render::ResourceState::Present;
    trackedBackbufferState.textureBarriers.push_back(barrier);
    frameContext.resourceStateTracker->Commit(trackedBackbufferState);

    barrier.texture.reset();
    trackedBackbufferState.textureBarriers.clear();
    texture.reset();
    view.reset();

    NLS::Render::DriverTestAccess::SetCompletedReadbackTexture(driver, weakTexture.lock());
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    driver.ResizePlatformSwapchain(1920u, 1080u);
    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::DriverUIAccess::PresentSwapchain(driver);

    EXPECT_TRUE(swapchain->resizeCalled);
    EXPECT_TRUE(swapchain->backbufferReleasedBeforeResize);
    EXPECT_TRUE(swapchain->backbufferTextureReleasedBeforeResize);
    EXPECT_EQ(frameContext.swapchainBackbufferView, nullptr);
    EXPECT_EQ(frameContext.explicitReadbackTexture, nullptr);
}

#if defined(_WIN32)
TEST(DriverSwapchainResizeTests, SecondaryResizeReleasesOnlyTheTargetWindowsBackbuffers)
{
    using namespace NLS::Render;
    NLS::Context::Device device(NLS::Windowing::DeviceSettings{});
    NLS::Windowing::WindowSettings windowSettings;
    windowSettings.width = 320u;
    windowSettings.height = 200u;
    windowSettings.visible = false;
    windowSettings.focused = false;
    windowSettings.clientAPI = NLS::Windowing::WindowClientAPI::NoAPI;
    NLS::Windowing::Window window(device, windowSettings);
    ASSERT_NE(window.GetNativeWindowHandle(), nullptr);

    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 2;
    Driver driver(settings);

    auto& other = DriverTestAccess::EnsureFrameContext(driver, 0u);
    other.explicitReadbackTexture = std::make_shared<TestTexture>();
    other.swapchainBackbufferView = std::make_shared<TestTextureView>(other.explicitReadbackTexture);
    const auto otherView = other.swapchainBackbufferView;
    DriverTestAccess::SetCompletedReadbackTexture(driver, other.explicitReadbackTexture);

    auto& frame = DriverTestAccess::EnsureFrameContext(driver, 1u);
    frame.swapchainImageIndex = 1u;
    frame.hasAcquiredSwapchainImage = true;
    frame.explicitReadbackTexture = std::make_shared<TestTexture>();
    frame.explicitReadbackTextureGeneration = 7u;
    frame.swapchainBackbufferView = std::make_shared<TestTextureView>(frame.explicitReadbackTexture);
    DriverTestAccess::SetCompletedReadbackTexture(driver, frame.explicitReadbackTexture, frame.explicitReadbackTextureGeneration);
    frame.resourceStateTracker = CreateDefaultResourceStateTracker();
    {
        RHIBarrierDesc barriers;
        auto& barrier = barriers.textureBarriers.emplace_back();
        barrier.texture = frame.explicitReadbackTexture;
        barrier.after = ResourceState::Present;
        frame.resourceStateTracker->Commit(barriers);
    }
    ASSERT_EQ(frame.resourceStateTracker->GetStats().trackedTextureCount, 1u);
    const auto auxiliary = std::make_shared<TestCommandBuffer>();
    frame.auxiliaryCommandResources.push_back({nullptr, auxiliary});

    auto swapchain = std::make_shared<TestSwapchain>(frame.swapchainBackbufferView);
    swapchain->SetTrackedTexture(frame.explicitReadbackTexture);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    const auto key = reinterpret_cast<uintptr_t>(window.GetNativeWindowHandle());
    impl->secondarySwapchains[key].swapchain = swapchain;

    RenderCommandEvent earlierStarted;
    RenderCommandEvent releaseEarlier;
    EnqueueRenderCommand<struct EarlierSecondaryFrame>(
        [earlierStarted, releaseEarlier, backbuffer = frame.swapchainBackbufferView]() mutable
        {
            earlierStarted.Signal();
            (void)releaseEarlier.WaitFor(std::chrono::seconds(5));
            backbuffer.reset();
        });
    const bool started = earlierStarted.WaitFor(std::chrono::seconds(5));
    if (!started)
        releaseEarlier.Signal();
    ASSERT_TRUE(started);

    auto resize = std::async(std::launch::async, [&]
                             { return driver.ResizeSecondaryPlatformSwapchain(window, 640u, 480u); });
    const auto beforeEarlierFinished = resize.wait_for(std::chrono::milliseconds(50));
    releaseEarlier.Signal();
    EXPECT_EQ(beforeEarlierFinished, std::future_status::timeout);
    ASSERT_TRUE(resize.get());
    EXPECT_TRUE(swapchain->backbufferReleasedBeforeResize);
    EXPECT_TRUE(swapchain->backbufferTextureReleasedBeforeResize);
    EXPECT_EQ(auxiliary->resetCalls, 1u);
    EXPECT_FALSE(frame.hasAcquiredSwapchainImage);
    EXPECT_EQ(frame.swapchainImageIndex, 0u);
    EXPECT_EQ(frame.explicitReadbackTextureGeneration, 0u);
    EXPECT_EQ(other.swapchainBackbufferView, otherView);
    EXPECT_EQ(other.explicitReadbackTexture, otherView->GetTexture());
    EXPECT_TRUE(DriverRendererAccess::HasCompletedReadbackTexture(driver, other.explicitReadbackTexture));
    driver.DestroySecondaryPlatformSwapchain(window);
}
#endif

TEST(DriverSwapchainResizeTests, CanInvalidateSpecificCompletedReadbackTexture)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);
    auto firstTexture = std::make_shared<TestTexture>();
    auto secondTexture = std::make_shared<TestTexture>();

    NLS::Render::DriverTestAccess::SetCompletedReadbackTexture(driver, firstTexture);
    NLS::Render::DriverTestAccess::SetCompletedReadbackTexture(driver, secondTexture);
    ASSERT_TRUE(NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(driver, firstTexture));
    ASSERT_TRUE(NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(driver, secondTexture));

    NLS::Render::DriverRendererAccess::InvalidateCompletedReadbackTexture(driver, firstTexture);

    EXPECT_FALSE(NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(driver, firstTexture));
    EXPECT_TRUE(NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(driver, secondTexture));
}

TEST(DriverSwapchainResizeTests, CompletedReadbackGenerationDoesNotPromoteLateOldSubmission)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);
    auto texture = std::make_shared<TestTexture>();

    const uint64_t oldGeneration =
        NLS::Render::DriverRendererAccess::BeginReadbackTextureSubmission(driver, texture);
    const uint64_t newGeneration =
        NLS::Render::DriverRendererAccess::BeginReadbackTextureSubmission(driver, texture);
    ASSERT_NE(oldGeneration, 0u);
    ASSERT_NE(newGeneration, 0u);
    ASSERT_NE(oldGeneration, newGeneration);

    NLS::Render::DriverTestAccess::SetCompletedReadbackTexture(driver, texture);

    EXPECT_TRUE(NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(
        driver,
        texture,
        oldGeneration));
    EXPECT_FALSE(NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(
        driver,
        texture,
        newGeneration));

    NLS::Render::DriverTestAccess::SetCompletedReadbackTexture(driver, texture);

    EXPECT_TRUE(NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(
        driver,
        texture,
        newGeneration));
}

TEST(DriverSwapchainResizeTests, CompletedReadbackGenerationUsesExplicitFrameTokenWhenProvided)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);
    auto texture = std::make_shared<TestTexture>();

    const uint64_t oldGeneration =
        NLS::Render::DriverRendererAccess::BeginReadbackTextureSubmission(driver, texture);
    const uint64_t newGeneration =
        NLS::Render::DriverRendererAccess::BeginReadbackTextureSubmission(driver, texture);
    ASSERT_NE(oldGeneration, newGeneration);

    NLS::Render::DriverTestAccess::SetCompletedReadbackTexture(
        driver,
        texture,
        newGeneration);

    EXPECT_FALSE(NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(
        driver,
        texture,
        oldGeneration));
    EXPECT_TRUE(NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(
        driver,
        texture,
        newGeneration));
}

TEST(DriverSwapchainResizeTests, NotifiesWillResizeOnlyWhenResizeActuallyApplies)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);

    auto heldBackbufferView = std::make_shared<TestTextureView>();
    auto swapchain = std::make_shared<TestSwapchain>(std::weak_ptr<NLS::Render::RHITextureView>(heldBackbufferView));
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    uint32_t willResizeNotifications = 0u;
    driver.SetSwapchainWillResizeCallback([&]()
    {
        ++willResizeNotifications;
        heldBackbufferView.reset();
    });

    NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    NLS::Tests::RunOnRenderThread([&]
    {
        const NLS::Render::ScopedFrameResourceContext frameResources(driver, 0u);
        driver.ResizePlatformSwapchain(1600u, 900u);
        EXPECT_FALSE(swapchain->resizeCalled);
        EXPECT_EQ(willResizeNotifications, 0u);
    });
    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::DriverUIAccess::PresentSwapchain(driver);

    EXPECT_TRUE(swapchain->resizeCalled);
    EXPECT_EQ(willResizeNotifications, 1u);
    EXPECT_TRUE(swapchain->backbufferReleasedBeforeResize);
}

TEST(DriverSwapchainResizeTests, IgnoresResizeRequestsMatchingCurrentSwapchainSize)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);

    auto swapchain = std::make_shared<TestSwapchain>(
        std::weak_ptr<NLS::Render::RHITextureView>{});
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    driver.ResizePlatformSwapchain(1600u, 900u);

    EXPECT_TRUE(swapchain->resizeCalled);
    EXPECT_EQ(swapchain->resizeCalls, 1u);

    driver.ResizePlatformSwapchain(1600u, 900u);

    EXPECT_EQ(swapchain->resizeCalls, 1u);
    EXPECT_EQ(swapchain->resizeWidth, 1600u);
    EXPECT_EQ(swapchain->resizeHeight, 900u);
}

TEST(DriverSwapchainResizeTests, ThreadedResizeWaitsForInFlightFrameRetirementBeforeResizingSwapchain)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    NLS::Render::RenderFramePacket snapshot;
    snapshot.frameId = 17u;
    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(driver, snapshot,
        [snapshot](size_t) { return NLS::Render::BuildRenderFramePackage(snapshot); }));

    auto view = std::make_shared<TestTextureView>();
    std::weak_ptr<NLS::Render::RHITextureView> weakView = view;
    auto swapchain = std::make_shared<TestSwapchain>(weakView);
    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0);
    frameContext.swapchainBackbufferView = view;
    view.reset();

    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    driver.ResizePlatformSwapchain(1280u, 720u);

    EXPECT_FALSE(swapchain->resizeCalled);
    EXPECT_NE(frameContext.swapchainBackbufferView, nullptr);

    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryDrainThreadedRendering(driver, false));

    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    driver.ResizePlatformSwapchain(1280u, 720u);

    EXPECT_TRUE(swapchain->resizeCalled);
    EXPECT_EQ(swapchain->resizeWidth, 1280u);
    EXPECT_EQ(swapchain->resizeHeight, 720u);
}

TEST(DriverSwapchainResizeTests, ThreadedResizeAppliesPendingResizeBeforeRecoveredSwapchainPublish)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    NLS::Render::RenderFramePacket firstSnapshot;
    firstSnapshot.frameId = 23u;
    firstSnapshot.targetsSwapchain = true;
    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(driver, firstSnapshot,
        [firstSnapshot](size_t) { return NLS::Render::BuildRenderFramePackage(firstSnapshot); }));

    auto view = std::make_shared<TestTextureView>();
    std::weak_ptr<NLS::Render::RHITextureView> weakView = view;
    auto swapchain = std::make_shared<TestSwapchain>(weakView);
    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.swapchainBackbufferView = view;
    view.reset();

    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    driver.ResizePlatformSwapchain(1440u, 810u);

    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryDrainThreadedRendering(driver, false));

    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::RenderFramePacket secondSnapshot;
    secondSnapshot.frameId = 24u;
    secondSnapshot.targetsSwapchain = true;
    EXPECT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(driver, secondSnapshot,
        [secondSnapshot](size_t) { return NLS::Render::BuildRenderFramePackage(secondSnapshot); }));

    EXPECT_TRUE(swapchain->resizeCalled);
    EXPECT_EQ(swapchain->resizeWidth, 1440u);
    EXPECT_EQ(swapchain->resizeHeight, 810u);
    EXPECT_TRUE(swapchain->backbufferReleasedBeforeResize);
    EXPECT_EQ(frameContext.swapchainBackbufferView, nullptr);
}

TEST(DriverSwapchainResizeTests, PendingResizePausesOffscreenProducersAndRecoversAtLatestSize)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 2u;
    Driver driver(settings);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto swapchain = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView> {});
    DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    RenderFramePacket packet;
    packet.frameId = 100u;
    ASSERT_TRUE(DriverRendererAccess::TryEnqueueRenderFrame(driver, packet,
        [packet](size_t) { return BuildRenderFramePackage(packet); }));

    driver.ResizePlatformSwapchain(1280u, 720u);
    driver.ResizePlatformSwapchain(1600u, 900u);
    EXPECT_FALSE(swapchain->resizeCalled);
    uint64_t frameId = 1u;
    EXPECT_FALSE(DriverRendererAccess::TryEnqueueRenderFrame(driver, packet,
        [packet](size_t) { return BuildRenderFramePackage(packet); }, nullptr, &frameId));
    EXPECT_EQ(frameId, 0u);
    EXPECT_FALSE(RenderThreadCoordinator::BeginRendererFrame(driver, false, false));
    EXPECT_EQ(DriverRendererAccess::GetThreadedFrameTelemetry(driver).publishedFrameCount, 1u);

    ASSERT_TRUE(DriverRendererAccess::TryDrainThreadedRendering(driver, false));
    packet.frameId = 101u;
    ASSERT_TRUE(DriverRendererAccess::TryEnqueueRenderFrame(driver, packet,
        [packet](size_t) { return BuildRenderFramePackage(packet); }));
    EXPECT_EQ(swapchain->resizeCalls, 1u);
    EXPECT_EQ(swapchain->GetDesc().width, 1600u);
    EXPECT_EQ(swapchain->GetDesc().height, 900u);
}

TEST(DriverSwapchainResizeTests, ThreadedDrainJoinsQueuedResizeBeforeReturning)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;
    bool resizedOnRenderThread = false;
    NLS::Render::Driver driver(settings);
    auto swapchain = std::make_shared<TestSwapchain>(std::weak_ptr<NLS::Render::RHITextureView> {});
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    driver.SetSwapchainWillResizeCallback([&resizedOnRenderThread]
    {
        resizedOnRenderThread = NLS::Render::RenderingThreadSystem::IsInRenderingThread();
    });
    NLS::Render::RenderCommandEvent resizeStarted;
    NLS::Render::RenderCommandEvent allowResize;
    NLS::Render::RenderCommandDispatcher::Enqueue([&driver, resizeStarted, allowResize]
    {
        resizeStarted.Signal();
        allowResize.Wait();
        driver.ResizePlatformSwapchain(1600u, 900u);
    });
    const bool started = resizeStarted.WaitFor(std::chrono::seconds(5));
    if (!started)
        allowResize.Signal();
    ASSERT_TRUE(started);
    auto drain = std::async(std::launch::async, [&driver]
    {
        return NLS::Render::DriverRendererAccess::TryDrainThreadedRendering(driver);
    });
    const auto beforeResize = drain.wait_for(std::chrono::milliseconds(50));
    allowResize.Signal();
    EXPECT_EQ(beforeResize, std::future_status::timeout)
        << "Drain must not return while the queued resize is still blocked.";
    ASSERT_TRUE(drain.get());
    EXPECT_TRUE(resizedOnRenderThread);
    EXPECT_EQ(swapchain->resizeCalls, 1u);
    EXPECT_EQ(swapchain->GetDesc().width, 1600u);
    EXPECT_EQ(swapchain->GetDesc().height, 900u);
}

TEST(DriverSwapchainResizeTests, WindowResizeExecutesAfterEarlierMainPipeCommands)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    auto swapchain = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView> {});
    DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    std::atomic_bool resizedOnRenderThread = false;
    driver.SetSwapchainWillResizeCallback([&]
    {
        resizedOnRenderThread = RenderingThreadSystem::IsInRenderingThread();
    });

    RenderCommandEvent earlierStarted;
    RenderCommandEvent releaseEarlier;
    EnqueueRenderCommand<struct EarlierResizeCommand>([=]
    {
        earlierStarted.Signal();
        releaseEarlier.Wait();
    });
    const bool started = earlierStarted.WaitFor(std::chrono::seconds(5));
    if (!started)
        releaseEarlier.Signal();
    ASSERT_TRUE(started);
    auto resize = std::async(std::launch::async, [&] { driver.ResizePlatformSwapchain(1420u, 840u); });
    const auto beforeEarlierFinished = resize.wait_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(swapchain->resizeCalled);
    releaseEarlier.Signal();
    EXPECT_EQ(beforeEarlierFinished, std::future_status::timeout);
    resize.get();
    EXPECT_TRUE(resizedOnRenderThread);
    EXPECT_EQ(swapchain->resizeCalls, 1u);
    EXPECT_EQ(swapchain->GetDesc().width, 1420u);
    EXPECT_EQ(swapchain->GetDesc().height, 840u);
}

TEST(DriverSwapchainResizeTests, ResizeFlushesEarlierPresentBeforeRebuildingSwapchain)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    auto swapchain = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView> {});
    DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    std::atomic_bool presentFinished = false;
    std::atomic_bool callbackCalled = false;
    driver.SetSwapchainWillResizeCallback([&]
    {
        EXPECT_TRUE(presentFinished.load());
        EXPECT_TRUE(RenderingThreadSystem::IsInRenderingThread());
        callbackCalled = true;
    });
    RenderCommandEvent presentStarted;
    RenderCommandEvent releasePresent;
    auto& executor = RhiCommandListExecutor::Get();
    auto present = std::async(std::launch::async, [&]
    {
        return executor.RunOnSubmitLane("BlockedPresentBeforeResize", [&, presentStarted, releasePresent]
        {
            presentStarted.Signal();
            releasePresent.Wait();
            presentFinished = true;
            return RHIQueueOperationResult {};
        }, true);
    });
    const bool started = presentStarted.WaitFor(std::chrono::seconds(5));
    if (!started)
        releasePresent.Signal();
    ASSERT_TRUE(started);
    auto resize = std::async(std::launch::async, [&] { driver.ResizePlatformSwapchain(1720u, 960u); });
    const auto beforePresentFinished = resize.wait_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(callbackCalled.load());
    releasePresent.Signal();
    EXPECT_EQ(beforePresentFinished, std::future_status::timeout);
    ASSERT_TRUE(present.get().Succeeded());
    resize.get();
    EXPECT_TRUE(callbackCalled.load());
    EXPECT_EQ(swapchain->resizeCalls, 1u);
    EXPECT_EQ(executor.GetPresentSequence(), executor.GetPresentRequestSequence());
}

TEST(DriverSwapchainResizeTests, ClearingResizeCallbackJoinsItsActiveInvocation)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    auto swapchain = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView> {});
    DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    RenderCommandEvent callbackStarted;
    RenderCommandEvent releaseCallback;
    std::atomic_uint32_t calls = 0u;
    driver.SetSwapchainWillResizeCallback([&]
    {
        ++calls;
        callbackStarted.Signal();
        releaseCallback.Wait();
    });
    auto resize = std::async(std::launch::async, [&] { driver.ResizePlatformSwapchain(1440u, 810u); });
    const bool started = callbackStarted.WaitFor(std::chrono::seconds(5));
    if (!started)
        releaseCallback.Signal();
    ASSERT_TRUE(started);
    auto clear = std::async(std::launch::async, [&] { driver.SetSwapchainWillResizeCallback(nullptr); });
    const auto beforeCallbackFinished = clear.wait_for(std::chrono::milliseconds(50));
    releaseCallback.Signal();
    EXPECT_EQ(beforeCallbackFinished, std::future_status::timeout);
    resize.get();
    clear.get();
    driver.ResizePlatformSwapchain(1500u, 850u);
    EXPECT_EQ(calls.load(), 1u);
    EXPECT_EQ(swapchain->resizeCalls, 2u);
}

TEST(DriverSwapchainResizeTests, ResizeCallbackCanClearItself)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    auto swapchain = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView> {});
    DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    uint32_t calls = 0u;
    driver.SetSwapchainWillResizeCallback([&]
    {
        ++calls;
        driver.SetSwapchainWillResizeCallback(nullptr);
    });
    driver.ResizePlatformSwapchain(1440u, 810u);
    driver.ResizePlatformSwapchain(1500u, 850u);
    EXPECT_EQ(calls, 1u);
    EXPECT_EQ(swapchain->resizeCalls, 2u);
}

TEST(DriverSwapchainResizeTests, FailedPresentPreventsResizeAndAllocatorReset)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    {
        Driver driver(settings);
        auto swapchain = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView> {});
        DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
        auto commandBuffer = std::make_shared<TestCommandBuffer>();
        auto& frame = DriverTestAccess::EnsureFrameContext(driver, 0u);
        frame.commandBuffer = commandBuffer;
        auto& executor = RhiCommandListExecutor::Get();
        const auto failed = executor.RunOnSubmitLane("FailedPresentBeforeResize", []
        {
            RHIQueueOperationResult result;
            result.code = RHIQueueOperationStatusCode::BackendFailure;
            result.message = "Present rejected during resize test";
            return result;
        }, true);
        ASSERT_FALSE(failed.Succeeded());
        EXPECT_THROW(driver.ResizePlatformSwapchain(1440u, 810u), std::runtime_error);
        EXPECT_FALSE(swapchain->resizeCalled);
        EXPECT_EQ(commandBuffer->resetCalls, 0u);
        EXPECT_TRUE(DriverRendererAccess::GetThreadedFrameTelemetry(driver).unsafeGpuWorkQuarantined);
    }
    ResetRenderFatalErrorForTesting();
    RhiCommandListExecutor::Get().ResetForTesting();
}

TEST(DriverSwapchainResizeTests, RhiSubmitCallbackDefersResizeUntilItsOwnSubmissionCompletes)
{
    using namespace NLS::Render;
    for (const auto mode : {RhiThreadModePreference::ForceNone,
        RhiThreadModePreference::ForceDedicatedThread})
    {
        DriverSettings settings;
        settings.graphicsBackend = EGraphicsBackend::NONE;
        settings.enableExplicitRHI = false;
        settings.rhiThreadMode = mode;
        Driver driver(settings);
        auto swapchain = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView> {});
        DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
        driver.SetSwapchainWillResizeCallback([]
        {
            EXPECT_TRUE(RenderingThreadSystem::IsInRenderingThread());
            EXPECT_FALSE(RenderingThreadSystem::IsInRhiThread());
        });
        const auto submit = EnqueueRenderCommand<struct ResizeFromSubmitCommand>([&]
        {
            const auto result = RhiCommandListExecutor::Get().RunOnSubmitLane("ResizeDuringSubmit", [&]
            {
                EXPECT_TRUE(RenderingThreadSystem::IsInRhiThread());
                driver.ResizePlatformSwapchain(1440u, 810u);
                EXPECT_FALSE(swapchain->resizeCalled.load());
                return RHIQueueOperationResult {};
            }, true);
            EXPECT_TRUE(result.Succeeded()) << result.message;
        });
        ASSERT_TRUE(submit.WaitFor(std::chrono::seconds(5)));
        ASSERT_TRUE(DriverRendererAccess::TryDrainThreadedRendering(driver));
        EXPECT_EQ(swapchain->resizeCalls, 1u);
        EXPECT_EQ(swapchain->GetDesc().width, 1440u);
    }
}

TEST(DriverSwapchainResizeTests, GpuFenceCompletesBeforeAllocatorResetAndResize)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    auto swapchain = std::make_shared<TestSwapchain>(std::weak_ptr<RHITextureView> {});
    DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    auto fence = std::make_shared<BlockingGpuFence>();
    auto buffer = std::make_shared<TestCommandBuffer>();
    auto pool = std::make_shared<TestCommandPool>();
    auto& frame = DriverTestAccess::EnsureFrameContext(driver, 0u);
    frame.frameFence = fence;
    frame.commandBuffer = buffer;
    frame.commandPool = pool;
    DriverTestAccess::GetImplForTesting(driver)->frameResourceSlots->RetireSlot(0u, fence);
    auto resize = std::async(std::launch::async, [&] { driver.ResizePlatformSwapchain(1440u, 810u); });
    const bool waiting = fence->waitStarted.WaitFor(std::chrono::seconds(5));
    EXPECT_FALSE(swapchain->resizeCalled.load());
    EXPECT_EQ(buffer->resetCalls, 0u);
    EXPECT_EQ(pool->resetCalls, 0u);
    fence->release.Signal();
    ASSERT_TRUE(waiting);
    resize.get();
    EXPECT_TRUE(fence->IsSignaled());
    EXPECT_EQ(buffer->resetCalls, 1u);
    EXPECT_EQ(pool->resetCalls, 1u);
    EXPECT_EQ(swapchain->resizeCalls, 1u);
}

TEST(DriverSwapchainResizeTests, RetriesPendingSwapchainResizeAfterBackendResizeFailure)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);

    auto swapchain = std::make_shared<TestSwapchain>(
        std::weak_ptr<NLS::Render::RHITextureView>{});
    swapchain->resizeResult = false;

    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    driver.ResizePlatformSwapchain(1483u, 9003u);
    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::DriverUIAccess::PresentSwapchain(driver);

    EXPECT_TRUE(swapchain->resizeCalled);
    EXPECT_EQ(swapchain->resizeCalls, 2u);
    EXPECT_EQ(swapchain->GetDesc().width, 0u);
    EXPECT_EQ(swapchain->GetDesc().height, 0u);

    swapchain->resizeResult = true;
    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::DriverUIAccess::PresentSwapchain(driver);

    EXPECT_EQ(swapchain->resizeCalls, 3u);
    EXPECT_EQ(swapchain->resizeWidth, 1483u);
    EXPECT_EQ(swapchain->resizeHeight, 9003u);
    EXPECT_EQ(swapchain->GetDesc().width, 1483u);
    EXPECT_EQ(swapchain->GetDesc().height, 9003u);
}

TEST(DriverSwapchainExclusiveFullscreenTests, ASwitchIsAppliedAtTheCallOnTheCallersThread)
{
    NLS::Render::DriverSettings settings;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);

    auto view = std::make_shared<TestTextureView>();
    std::weak_ptr<NLS::Render::RHITextureView> weakView = view;
    auto swapchain = std::make_shared<TestSwapchain>(weakView);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0);
    auto commandBuffer = std::make_shared<TestCommandBuffer>();
    auto commandPool = std::make_shared<TestCommandPool>();
    commandPool->commandBuffer = commandBuffer;
    frameContext.swapchainBackbufferView = view;
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    view.reset();

    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    // The switch happens at the call, on the caller's thread.
    //
    // It used to be deferred to ApplyPendingSwapchainResize, i.e. the render thread, and that
    // deadlocked on real hardware: SetFullscreenState delivers the mode change as window messages
    // that only the window's own thread can pump, so the render thread waited for messages the
    // game thread could not dispatch while the game thread waited for the render thread.
    //
    // So this asserts the opposite of what it used to: one call, immediately, with the rate the
    // request carried.
    EXPECT_TRUE(driver.SetPlatformSwapchainExclusiveFullscreen(true, 60u));
    ASSERT_EQ(swapchain->exclusiveFullscreenCalls.size(), 1u);
    EXPECT_TRUE(swapchain->exclusiveFullscreenCalls[0].enabled);
    EXPECT_EQ(swapchain->exclusiveFullscreenCalls[0].refreshRateHz, 60u);
    EXPECT_TRUE(swapchain->GetDesc().exclusiveFullscreen);
    EXPECT_EQ(swapchain->GetDesc().refreshRateHz, 60u);

    // The mode change alters the client area, so the buffers still have to be rebuilt for it, and
    // that rebuild stays on the render thread. A second call at the same mode must not add one.
    const std::size_t callsAfterSwitch = swapchain->exclusiveFullscreenCalls.size();
    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::DriverUIAccess::PresentSwapchain(driver);
    EXPECT_EQ(swapchain->exclusiveFullscreenCalls.size(), callsAfterSwitch)
        << "the rebuild pass must not switch the mode a second time";
}

TEST(DriverSwapchainExclusiveFullscreenTests, ARefusedSwitchIsReportedAtTheCallAndNotRetried)
{
    NLS::Render::DriverSettings settings;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);

    auto view = std::make_shared<TestTextureView>();
    std::weak_ptr<NLS::Render::RHITextureView> weakView = view;
    auto swapchain = std::make_shared<TestSwapchain>(weakView);
    swapchain->exclusiveFullscreenResult = false;

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0);
    auto commandBuffer = std::make_shared<TestCommandBuffer>();
    auto commandPool = std::make_shared<TestCommandPool>();
    commandPool->commandBuffer = commandBuffer;
    frameContext.swapchainBackbufferView = view;
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    view.reset();

    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    // A refusal is now synchronous: the call itself reports it, which is what lets the caller fall
    // back immediately instead of waiting for a later frame to find out.
    EXPECT_FALSE(driver.SetPlatformSwapchainExclusiveFullscreen(true, 0u))
        << "a backend refusal must come back as this call's result";
    EXPECT_FALSE(swapchain->GetDesc().exclusiveFullscreen)
        << "the mode must not be reported as entered";
    EXPECT_EQ(swapchain->exclusiveFullscreenCalls.size(), 1u);

    // And it must not be retried on later frames: a refused switch that kept being re-forwarded
    // would flash the display every frame it was attempted.
    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::DriverUIAccess::PresentSwapchain(driver);
    EXPECT_EQ(swapchain->exclusiveFullscreenCalls.size(), 1u)
        << "a refused request must not be retried by later passes";
}

TEST(DriverSwapchainExclusiveFullscreenTests, AskingForTheModeAlreadyInEffectDoesNotToggleAgain)
{
    NLS::Render::DriverSettings settings;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);

    auto view = std::make_shared<TestTextureView>();
    std::weak_ptr<NLS::Render::RHITextureView> weakView = view;
    auto swapchain = std::make_shared<TestSwapchain>(weakView);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0);
    auto commandBuffer = std::make_shared<TestCommandBuffer>();
    auto commandPool = std::make_shared<TestCommandPool>();
    commandPool->commandBuffer = commandBuffer;
    frameContext.swapchainBackbufferView = view;
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    view.reset();

    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    // The fake starts windowed, so this one really toggles.
    EXPECT_TRUE(driver.SetPlatformSwapchainExclusiveFullscreen(true, 0u));
    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::DriverUIAccess::PresentSwapchain(driver);
    ASSERT_EQ(swapchain->exclusiveFullscreenCalls.size(), 1u);

    // Asking again for the mode already in effect must be a no-op: a settings screen re-applying
    // the same mode would otherwise flash the display on every confirmation.
    EXPECT_TRUE(driver.SetPlatformSwapchainExclusiveFullscreen(true, 0u));
    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::DriverUIAccess::PresentSwapchain(driver);
    EXPECT_EQ(swapchain->exclusiveFullscreenCalls.size(), 1u);
}

TEST(DriverSwapchainExclusiveFullscreenTests, NoExplicitSwapchainReportsFailureImmediately)
{
    NLS::Render::DriverSettings settings;
    settings.framesInFlight = 1;

    NLS::Render::Driver driver(settings);

    // No swapchain was created for this driver, so there is no surface that could own the display.
    // Reporting false now lets the caller fall back to the borderless form instead of recording a
    // request that can never be applied.
    EXPECT_FALSE(driver.SetPlatformSwapchainExclusiveFullscreen(true, 0u));
}
