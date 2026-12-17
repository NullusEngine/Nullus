#include <gtest/gtest.h>

#include <filesystem>

#include "Rendering/Tooling/RenderDocCaptureController.h"
#include "Rendering/Tooling/RenderDocEnvironment.h"

TEST(RenderDocCaptureTests, ResolvesRenderDocCaptureDeviceByNativeBackend)
{
    NLS::Render::NativeRenderDeviceInfo info;
    void* vulkanDispatchPointer = reinterpret_cast<void*>(0x33);
    info.device = reinterpret_cast<void*>(0x11);
    info.graphicsQueue = reinterpret_cast<void*>(0x22);
    info.instance = &vulkanDispatchPointer;

    info.backend = NLS::Render::NativeBackendType::DX12;
    EXPECT_EQ(NLS::Render::ResolveRenderDocCaptureDevice(info), info.device);

    info.backend = NLS::Render::NativeBackendType::Vulkan;
#if defined(_WIN32)
    EXPECT_EQ(NLS::Render::ResolveRenderDocCaptureDevice(info), vulkanDispatchPointer);
#else
    EXPECT_EQ(NLS::Render::ResolveRenderDocCaptureDevice(info), info.device);
#endif

    info.backend = NLS::Render::NativeBackendType::DX11;
    EXPECT_EQ(NLS::Render::ResolveRenderDocCaptureDevice(info), info.device);

    info.backend = NLS::Render::NativeBackendType::OpenGL;
    EXPECT_EQ(NLS::Render::ResolveRenderDocCaptureDevice(info), info.device);
}

#if !defined(_WIN32)
TEST(RenderDocCaptureTests, RenderDocControllerRejectsCaptureWhenNativeApiIsUnavailable)
{
    NLS::Render::RenderDocSettings settings;
    settings.enabled = true;

    NLS::Render::RenderDocCaptureController controller(std::move(settings));

    EXPECT_FALSE(controller.IsAvailable());
    EXPECT_FALSE(controller.QueueCapture("unsupported-platform"));

    NLS::Render::RenderDocSettings queuedSettings;
    queuedSettings.enabled = true;
    queuedSettings.startupCaptureAfterFrames = 1u;
    NLS::Render::RenderDocCaptureController queuedController(std::move(queuedSettings));

    EXPECT_FALSE(queuedController.IsAvailable());
    EXPECT_FALSE(queuedController.ShouldForceCaptureFrameRender());
}
#endif

TEST(RenderDocCaptureTests, NativeRenderDeviceInfoExposesTaggedHandlesForToolingBoundaries)
{
    NLS::Render::NativeRenderDeviceInfo info;
    info.backend = NLS::Render::NativeBackendType::DX12;
    info.device = reinterpret_cast<void*>(0x11);
    info.graphicsQueue = reinterpret_cast<void*>(0x22);
    info.currentCommandBuffer = reinterpret_cast<void*>(0x33);

    const auto deviceHandle = info.GetDeviceHandle();
    const auto graphicsQueueHandle = info.GetGraphicsQueueHandle();
    const auto commandBufferHandle = info.GetCurrentCommandBufferHandle();

    EXPECT_EQ(deviceHandle.backend, NLS::Render::NativeRenderDeviceHandleKind::DX12);
    EXPECT_EQ(deviceHandle.handle, info.device);
    EXPECT_EQ(graphicsQueueHandle.backend, NLS::Render::NativeRenderDeviceHandleKind::DX12);
    EXPECT_EQ(graphicsQueueHandle.handle, info.graphicsQueue);
    EXPECT_EQ(commandBufferHandle.backend, NLS::Render::NativeRenderDeviceHandleKind::DX12);
    EXPECT_EQ(commandBufferHandle.handle, info.currentCommandBuffer);

    EXPECT_EQ(NLS::Render::ResolveRenderDocCaptureDeviceHandle(info).backend, NLS::Render::NativeRenderDeviceHandleKind::DX12);
    EXPECT_EQ(NLS::Render::ResolveRenderDocCaptureDeviceHandle(info).handle, info.device);
}

TEST(RenderDocCaptureTests, QueuedRenderDocStartupCaptureUsesExplicitFrameBoundary)
{
    using NLS::Render::CanQueueRenderDocCapture;
    using NLS::Render::RenderDocQueuedCaptureAction;
    using NLS::Render::ResolveRenderDocQueuedCaptureInitialCountdown;
    using NLS::Render::ResolveRenderDocQueuedCapturePreFrameAction;

    EXPECT_EQ(ResolveRenderDocQueuedCaptureInitialCountdown(), 2u);
    EXPECT_EQ(ResolveRenderDocQueuedCaptureInitialCountdown(true), 1u);
    EXPECT_TRUE(CanQueueRenderDocCapture(true, false, false, false, false));
    EXPECT_FALSE(CanQueueRenderDocCapture(false, false, false, false, false));
    EXPECT_FALSE(CanQueueRenderDocCapture(true, true, false, false, false));
    EXPECT_FALSE(CanQueueRenderDocCapture(true, false, true, false, false));
    EXPECT_FALSE(CanQueueRenderDocCapture(true, false, false, true, false));
    EXPECT_FALSE(CanQueueRenderDocCapture(true, false, false, false, true));

    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(false, true, true, false, false, false, 1u),
        RenderDocQueuedCaptureAction::None);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, false, true, false, false, false, 1u),
        RenderDocQueuedCaptureAction::None);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, false, false, false, false, 2u),
        RenderDocQueuedCaptureAction::None);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, true, false, false, false, 2u),
        RenderDocQueuedCaptureAction::WaitForFutureFrame);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, false, false, false, false, 1u),
        RenderDocQueuedCaptureAction::StartExplicitFrameCapture);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, true, false, false, false, 1u),
        RenderDocQueuedCaptureAction::StartExplicitFrameCapture);
}

TEST(RenderDocCaptureTests, QueuedRenderDocCaptureForcesStaticViewRenderUntilCaptureStarts)
{
    using NLS::Render::ShouldForceRenderDocCaptureFrameRender;

    EXPECT_FALSE(ShouldForceRenderDocCaptureFrameRender(true, true, false, false, false, false, false, 300u));
    EXPECT_FALSE(ShouldForceRenderDocCaptureFrameRender(true, true, false, false, false, false, false, 2u));
    EXPECT_TRUE(ShouldForceRenderDocCaptureFrameRender(true, true, false, false, false, false, false, 1u));
    EXPECT_FALSE(ShouldForceRenderDocCaptureFrameRender(false, true, false, false, false, false, false, 1u));
    EXPECT_FALSE(ShouldForceRenderDocCaptureFrameRender(true, false, false, false, false, false, false, 1u));
    EXPECT_FALSE(ShouldForceRenderDocCaptureFrameRender(true, true, true, false, false, false, false, 1u));
    EXPECT_FALSE(ShouldForceRenderDocCaptureFrameRender(true, true, false, true, false, false, false, 1u));
    EXPECT_FALSE(ShouldForceRenderDocCaptureFrameRender(true, true, false, false, true, false, false, 1u));
    EXPECT_FALSE(ShouldForceRenderDocCaptureFrameRender(true, true, false, false, false, true, false, 1u));
    EXPECT_TRUE(ShouldForceRenderDocCaptureFrameRender(true, true, false, false, false, true, true, 1u));
}

TEST(RenderDocCaptureTests, QueuedRenderDocCaptureStartsOnExternalSceneOutputBeforeUiOverlay)
{
    using NLS::Render::RenderDocQueuedCaptureAction;
    using NLS::Render::ResolveRenderDocQueuedCapturePreFrameAction;

    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, false, true, false, false, 2u),
        RenderDocQueuedCaptureAction::WaitForFutureFrame);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, true, false, true, false, 1u),
        RenderDocQueuedCaptureAction::None);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, false, false, true, false, 1u),
        RenderDocQueuedCaptureAction::None);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, false, true, true, false, 1u),
        RenderDocQueuedCaptureAction::None);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, false, true, false, false, 1u),
        RenderDocQueuedCaptureAction::StartExplicitFrameCapture);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, true, false, true, true, 1u),
        RenderDocQueuedCaptureAction::None);
    EXPECT_EQ(
        ResolveRenderDocQueuedCapturePreFrameAction(true, true, false, true, true, true, 1u),
        RenderDocQueuedCaptureAction::StartExplicitFrameCapture);
}

TEST(RenderDocCaptureTests, RenderDocDefaultCaptureDirectoryUsesProjectLogs)
{
    const std::filesystem::path projectRoot = std::filesystem::path(NLS_ROOT_DIR) / "TestProject";
    const std::filesystem::path projectFile = projectRoot / "TestProject.nullus";

    EXPECT_EQ(
        std::filesystem::path(NLS::Render::ResolveRenderDocDefaultCaptureDirectory(projectRoot, "Editor")),
        projectRoot / "Logs" / "RenderDoc" / "Editor");
    EXPECT_EQ(
        std::filesystem::path(NLS::Render::ResolveRenderDocDefaultCaptureDirectory(projectFile, "Game")),
        projectRoot / "Logs" / "RenderDoc" / "Game");
}
