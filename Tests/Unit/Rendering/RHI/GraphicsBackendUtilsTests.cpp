#include <gtest/gtest.h>

#include <string>

#include "Rendering/Settings/GraphicsBackendUtils.h"

namespace
{
using NLS::Render::EGraphicsBackend;

EGraphicsBackend RequiredBackend()
{
    return NLS::Render::GetPhase1RequiredRuntimeBackend();
}

EGraphicsBackend UnsupportedBackend()
{
    return RequiredBackend() == EGraphicsBackend::METAL
        ? EGraphicsBackend::DX12
        : EGraphicsBackend::METAL;
}
}

TEST(GraphicsBackendUtilsTests, ParsesAllBackendAliases)
{
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("opengl"), NLS::Render::EGraphicsBackend::OPENGL);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("OpenGL"), NLS::Render::EGraphicsBackend::OPENGL);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("OPENGL"), NLS::Render::EGraphicsBackend::OPENGL);

    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("vulkan"), NLS::Render::EGraphicsBackend::VULKAN);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("Vulkan"), NLS::Render::EGraphicsBackend::VULKAN);

    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("dx12"), NLS::Render::EGraphicsBackend::DX12);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("DX12"), NLS::Render::EGraphicsBackend::DX12);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("directx12"), NLS::Render::EGraphicsBackend::DX12);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("d3d12"), NLS::Render::EGraphicsBackend::DX12);

    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("dx11"), NLS::Render::EGraphicsBackend::DX11);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("Dx11"), NLS::Render::EGraphicsBackend::DX11);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("directx11"), NLS::Render::EGraphicsBackend::DX11);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("d3d11"), NLS::Render::EGraphicsBackend::DX11);

    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("metal"), NLS::Render::EGraphicsBackend::METAL);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("Metal"), NLS::Render::EGraphicsBackend::METAL);

    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("none"), NLS::Render::EGraphicsBackend::NONE);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("null"), NLS::Render::EGraphicsBackend::NONE);

    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("not-a-backend"), std::nullopt);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend("unknown"), std::nullopt);
    EXPECT_EQ(NLS::Render::TryParseGraphicsBackend(""), std::nullopt);
}

TEST(GraphicsBackendUtilsTests, StringifiesAllBackends)
{
    EXPECT_STREQ(NLS::Render::ToString(NLS::Render::EGraphicsBackend::OPENGL), "OpenGL");
    EXPECT_STREQ(NLS::Render::ToString(NLS::Render::EGraphicsBackend::VULKAN), "Vulkan");
    EXPECT_STREQ(NLS::Render::ToString(NLS::Render::EGraphicsBackend::DX12), "DX12");
    EXPECT_STREQ(NLS::Render::ToString(NLS::Render::EGraphicsBackend::DX11), "DX11");
    EXPECT_STREQ(NLS::Render::ToString(NLS::Render::EGraphicsBackend::METAL), "Metal");
    EXPECT_STREQ(NLS::Render::ToString(NLS::Render::EGraphicsBackend::NONE), "None");
}

TEST(GraphicsBackendUtilsTests, StringifiesDX11Backend)
{
    EXPECT_STREQ(NLS::Render::ToString(NLS::Render::EGraphicsBackend::DX11), "DX11");
}

TEST(GraphicsBackendUtilsTests, ParsesTruthyEnvironmentValuesCaseInsensitively)
{
    EXPECT_TRUE(NLS::Render::IsTruthyEnvironmentValue("1"));
    EXPECT_TRUE(NLS::Render::IsTruthyEnvironmentValue("true"));
    EXPECT_TRUE(NLS::Render::IsTruthyEnvironmentValue("TRUE"));
    EXPECT_TRUE(NLS::Render::IsTruthyEnvironmentValue("TrUe"));

    EXPECT_FALSE(NLS::Render::IsTruthyEnvironmentValue(nullptr));
    EXPECT_FALSE(NLS::Render::IsTruthyEnvironmentValue(""));
    EXPECT_FALSE(NLS::Render::IsTruthyEnvironmentValue("0"));
    EXPECT_FALSE(NLS::Render::IsTruthyEnvironmentValue("false"));
}

TEST(GraphicsBackendUtilsTests, SceneRendererSupportDescriptionsMatchCurrentSupportMatrix)
{
    const auto requiredBackend = RequiredBackend();
    const std::string requiredBackendName = NLS::Render::ToString(requiredBackend);
    const auto requiredDescription =
        NLS::Render::SceneRendererSupportDescription(requiredBackend);
    EXPECT_NE(
        requiredDescription.find(requiredBackend == EGraphicsBackend::VULKAN
                ? "active runtime backend"
                : "only active runtime backend"),
        std::string::npos);
    if (requiredBackend == EGraphicsBackend::VULKAN)
    {
        EXPECT_NE(requiredDescription.find("Vulkan"), std::string::npos);
    }
    else
    {
        const auto vulkanDescription =
            NLS::Render::SceneRendererSupportDescription(EGraphicsBackend::VULKAN);
        if (NLS::Render::IsBackendSelectableForPhase1(EGraphicsBackend::VULKAN))
            EXPECT_NE(vulkanDescription.find("explicitly selectable"), std::string::npos);
        else
            EXPECT_NE(vulkanDescription.find("disabled"), std::string::npos);
    }
    for (const auto backend : {EGraphicsBackend::DX12, EGraphicsBackend::DX11,
                               EGraphicsBackend::OPENGL, EGraphicsBackend::VULKAN,
                               EGraphicsBackend::METAL})
    {
        if (backend == requiredBackend)
            continue;
        const auto description = NLS::Render::SceneRendererSupportDescription(backend);
        if (NLS::Render::IsBackendSelectableForPhase1(backend))
            EXPECT_NE(description.find("runtime backend"), std::string::npos);
        else
            EXPECT_NE(description.find(requiredBackendName), std::string::npos);
    }
}

TEST(GraphicsBackendUtilsTests, Phase1BackendSelectionOnlyAcceptsPlatformRuntimeBackend)
{
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
    EXPECT_TRUE(NLS::Render::IsBackendSelectableForPhase1(
        RequiredBackend()));
#else
    EXPECT_FALSE(NLS::Render::IsBackendSelectableForPhase1(
        RequiredBackend()));
#endif
    for (const auto backend : {EGraphicsBackend::DX12, EGraphicsBackend::DX11,
                               EGraphicsBackend::VULKAN, EGraphicsBackend::OPENGL,
                               EGraphicsBackend::METAL})
    {
        if (backend == RequiredBackend() ||
            NLS::Render::IsBackendSelectableForPhase1(backend))
            continue;
        EXPECT_FALSE(NLS::Render::IsBackendSelectableForPhase1(backend));
    }
#if defined(_WIN32)
    EXPECT_EQ(
        NLS::Render::IsBackendSelectableForPhase1(EGraphicsBackend::VULKAN),
        NLS_HAS_VULKAN != 0);
#endif
}

TEST(GraphicsBackendUtilsTests, Phase1BackendRestrictionMessageExplainsExplicitDX12Requirement)
{
    const auto requiredRestriction = NLS::Render::GetPhase1BackendRestrictionMessage(
        RequiredBackend(),
        "Editor runtime");
    EXPECT_FALSE(requiredRestriction.has_value());

    const auto unsupportedRestriction = NLS::Render::GetPhase1BackendRestrictionMessage(
        UnsupportedBackend(),
        "Game runtime");
    ASSERT_TRUE(unsupportedRestriction.has_value());
    EXPECT_NE(unsupportedRestriction->find("Game runtime"), std::string::npos);
    EXPECT_NE(unsupportedRestriction->find(
        "only supports " + std::string(NLS::Render::ToString(RequiredBackend()))), std::string::npos);
    EXPECT_NE(unsupportedRestriction->find(NLS::Render::ToString(UnsupportedBackend())), std::string::npos);

    const auto noneRestriction = NLS::Render::GetPhase1BackendRestrictionMessage(
        NLS::Render::EGraphicsBackend::NONE,
        "Launcher");
    ASSERT_TRUE(noneRestriction.has_value());
    EXPECT_NE(noneRestriction->find("Launcher"), std::string::npos);
    EXPECT_NE(noneRestriction->find(
        "only supports " + std::string(NLS::Render::ToString(RequiredBackend()))), std::string::npos);
}

TEST(GraphicsBackendUtilsTests, EditorMainRuntimeDoesNotRequireFramebufferReadback)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = true;
    capabilities.supportsFramebufferReadback = false;
    capabilities.supportsUITextureHandles = true;
    capabilities.supportsDepthBlit = true;
    capabilities.supportsCubemaps = true;

    EXPECT_TRUE(NLS::Render::SupportsEditorMainRuntime(capabilities));
    EXPECT_FALSE(NLS::Render::SupportsEditorPickingReadback(capabilities));
}

TEST(GraphicsBackendUtilsTests, EditorMainRuntimeStillRequiresCoreOffscreenCapabilities)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = false;
    capabilities.supportsFramebufferReadback = true;
    capabilities.supportsEditorPickingReadback = true;
    capabilities.supportsUITextureHandles = true;
    capabilities.supportsDepthBlit = true;
    capabilities.supportsCubemaps = true;

    EXPECT_FALSE(NLS::Render::SupportsEditorMainRuntime(capabilities));
    EXPECT_TRUE(NLS::Render::SupportsEditorPickingReadback(capabilities));
}

TEST(GraphicsBackendUtilsTests, EditorPickingReadbackWarningIsEmptyWhenSupported)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.supportsFramebufferReadback = true;
    capabilities.supportsEditorPickingReadback = true;

    EXPECT_FALSE(NLS::Render::GetEditorPickingReadbackWarning(capabilities).has_value());
}

TEST(GraphicsBackendUtilsTests, EditorPickingReadbackWarningExplainsSceneViewDegradeWhenUnsupported)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.supportsFramebufferReadback = false;

    const auto warning = NLS::Render::GetEditorPickingReadbackWarning(capabilities);

    ASSERT_TRUE(warning.has_value());
    EXPECT_NE(warning->find("Scene view picking readback is unavailable"), std::string::npos);
    EXPECT_NE(warning->find("hover picking"), std::string::npos);
    EXPECT_NE(warning->find("click selection"), std::string::npos);
}

TEST(GraphicsBackendUtilsTests, EditorPickingReadbackRequiresDedicatedPickingSupport)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.supportsFramebufferReadback = true;

    EXPECT_FALSE(NLS::Render::SupportsEditorPickingReadback(capabilities));
    EXPECT_TRUE(NLS::Render::GetEditorPickingReadbackWarning(capabilities).has_value());
}

TEST(GraphicsBackendUtilsTests, DeviceCapabilitiesExposeFeatureReasonsAndStructuredLimits)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.SetFeature(
        NLS::Render::RHIDeviceFeature::EditorPickingReadback,
        false,
        "Readback queue is not wired for this backend");
    capabilities.limits.maxTextureDimension2D = 8192u;
    capabilities.limits.maxColorAttachments = 4u;

    const auto feature = capabilities.GetFeature(NLS::Render::RHIDeviceFeature::EditorPickingReadback);

    EXPECT_FALSE(feature.supported);
    EXPECT_EQ(feature.reason, "Readback queue is not wired for this backend");
    EXPECT_EQ(capabilities.limits.maxTextureDimension2D, 8192u);
    EXPECT_EQ(capabilities.limits.maxColorAttachments, 4u);
}

TEST(GraphicsBackendUtilsTests, GameMainRuntimeRequiresSwapchainAndSceneRenderer)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsSwapchain = false;

    EXPECT_FALSE(NLS::Render::SupportsGameMainRuntime(capabilities));

    capabilities.supportsSwapchain = true;
    EXPECT_TRUE(NLS::Render::SupportsGameMainRuntime(capabilities));
}

TEST(GraphicsBackendUtilsTests, GameMainRuntimeDoesNotRequireEditorOnlyReadbackOrUICapabilities)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsSwapchain = true;
    capabilities.supportsFramebufferReadback = false;
    capabilities.supportsOffscreenFramebuffers = false;
    capabilities.supportsUITextureHandles = false;
    capabilities.supportsDepthBlit = false;

    EXPECT_TRUE(NLS::Render::SupportsGameMainRuntime(capabilities));
}

TEST(GraphicsBackendUtilsTests, EditorRuntimeReadinessDecisionStaysClearWhenCapabilitiesAreSufficient)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = true;
    capabilities.supportsUITextureHandles = true;
    capabilities.supportsDepthBlit = true;
    capabilities.supportsCubemaps = true;

    const auto decision = NLS::Render::EvaluateEditorMainRuntimeReadiness(
        NLS::Render::GetPlatformDefaultGraphicsBackend(),
        capabilities);

    if (NLS::Render::IsBackendEnabledForCurrentBuild(
            NLS::Render::GetPlatformDefaultGraphicsBackend()))
    {
        EXPECT_FALSE(decision.primaryWarning.has_value());
        EXPECT_FALSE(decision.detailWarning.has_value());
    }
    else
    {
        ASSERT_TRUE(decision.primaryWarning.has_value());
        EXPECT_NE(decision.primaryWarning->find(
            "only supports " + std::string(NLS::Render::ToString(RequiredBackend()))), std::string::npos);
        ASSERT_TRUE(decision.detailWarning.has_value());
    }
}

TEST(GraphicsBackendUtilsTests, EditorRuntimeReadinessDecisionExplainsBackendNotReady)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = false;

    const auto decision = NLS::Render::EvaluateEditorMainRuntimeReadiness(
        RequiredBackend(),
        capabilities);

    ASSERT_TRUE(decision.primaryWarning.has_value());
    if (NLS::Render::IsBackendSelectableForPhase1(RequiredBackend()))
        EXPECT_NE(decision.primaryWarning->find("accepted phase-1 runtime startup path"), std::string::npos);
    else
        EXPECT_NE(decision.primaryWarning->find(
            "only supports " + std::string(NLS::Render::ToString(RequiredBackend()))), std::string::npos);
    ASSERT_TRUE(decision.detailWarning.has_value());
    EXPECT_NE(decision.detailWarning->find("only active runtime backend"), std::string::npos);
}

TEST(GraphicsBackendUtilsTests, EditorRuntimeReadinessDecisionExplainsCapabilityGapWhenBackendIsReady)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = false;
    capabilities.supportsUITextureHandles = true;
    capabilities.supportsDepthBlit = true;
    capabilities.supportsCubemaps = true;

    const auto decision = NLS::Render::EvaluateEditorMainRuntimeReadiness(
        RequiredBackend(),
        capabilities);

    ASSERT_TRUE(decision.primaryWarning.has_value());
    if (NLS::Render::IsBackendSelectableForPhase1(RequiredBackend()))
        EXPECT_NE(decision.primaryWarning->find(
            "before startup can continue on " + std::string(NLS::Render::ToString(RequiredBackend()))), std::string::npos);
    else
        EXPECT_NE(decision.primaryWarning->find(
            "only supports " + std::string(NLS::Render::ToString(RequiredBackend()))), std::string::npos);
    ASSERT_TRUE(decision.detailWarning.has_value());
    EXPECT_NE(decision.detailWarning->find("only active runtime backend"), std::string::npos);
}

TEST(GraphicsBackendUtilsTests, EditorRuntimeReadinessDecisionIncludesStructuredCapabilityReason)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::BackendReady, true);
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::CurrentSceneRenderer, true);
    capabilities.SetFeature(
        NLS::Render::RHIDeviceFeature::OffscreenFramebuffers,
        false,
        "Offscreen target allocator is disabled");
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::UITextureHandles, true);
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::DepthBlit, true);
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::Cubemaps, true);

    const auto decision = NLS::Render::EvaluateEditorMainRuntimeReadiness(
        RequiredBackend(),
        capabilities);

    ASSERT_TRUE(decision.primaryWarning.has_value());
    if (NLS::Render::IsBackendSelectableForPhase1(RequiredBackend()))
        EXPECT_NE(decision.primaryWarning->find("Offscreen target allocator is disabled"), std::string::npos);
    else
        EXPECT_NE(decision.primaryWarning->find(
            "only supports " + std::string(NLS::Render::ToString(RequiredBackend()))), std::string::npos);
}

TEST(GraphicsBackendUtilsTests, GameRuntimeReadinessDecisionExplainsBackendNotReady)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = false;

    const auto decision = NLS::Render::EvaluateGameMainRuntimeReadiness(
        RequiredBackend(),
        capabilities);

    ASSERT_TRUE(decision.primaryWarning.has_value());
    if (NLS::Render::IsBackendEnabledForCurrentBuild(RequiredBackend()))
        EXPECT_NE(decision.primaryWarning->find("accepted phase-1 runtime startup path"), std::string::npos);
    else
        EXPECT_NE(decision.primaryWarning->find(
            "only supports " + std::string(NLS::Render::ToString(RequiredBackend()))), std::string::npos);
    ASSERT_TRUE(decision.detailWarning.has_value());
    EXPECT_NE(decision.detailWarning->find("only active runtime backend"), std::string::npos);
}

TEST(GraphicsBackendUtilsTests, GameRuntimeReadinessDecisionReportsUnsupportedBackendsExplicitly)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsSwapchain = true;

    const auto decision = NLS::Render::EvaluateGameMainRuntimeReadiness(
        UnsupportedBackend(),
        capabilities);

    ASSERT_TRUE(decision.primaryWarning.has_value());
    EXPECT_NE(decision.primaryWarning->find(
        "only supports " + std::string(NLS::Render::ToString(RequiredBackend()))), std::string::npos);
    ASSERT_TRUE(decision.detailWarning.has_value());
    EXPECT_NE(decision.detailWarning->find(NLS::Render::ToString(RequiredBackend())), std::string::npos);
}

TEST(GraphicsBackendUtilsTests, TierARenderFoundationRequiresCentralizedDescriptorAndPipelineSupport)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsGraphics = true;
    capabilities.supportsCompute = true;
    capabilities.supportsSwapchain = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = true;
    capabilities.supportsMultiRenderTargets = true;
    capabilities.supportsExplicitBarriers = true;

    EXPECT_FALSE(NLS::Render::SupportsTierARenderFoundation(capabilities));

    capabilities.supportsCentralizedDescriptorManagement = true;
    capabilities.supportsPipelineStateCache = true;

    EXPECT_TRUE(NLS::Render::SupportsTierARenderFoundation(capabilities));
}

TEST(GraphicsBackendUtilsTests, TransientRenderGraphResourcesRequireFoundationAndTransientAllocator)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsGraphics = true;
    capabilities.supportsCompute = true;
    capabilities.supportsSwapchain = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = true;
    capabilities.supportsMultiRenderTargets = true;
    capabilities.supportsExplicitBarriers = true;
    capabilities.supportsCentralizedDescriptorManagement = true;
    capabilities.supportsPipelineStateCache = true;

    EXPECT_FALSE(NLS::Render::SupportsRenderGraphTransientResources(capabilities));

    capabilities.supportsTransientResourceAllocator = true;

    EXPECT_TRUE(NLS::Render::SupportsRenderGraphTransientResources(capabilities));
}

TEST(GraphicsBackendUtilsTests, AsyncComputeRequiresFoundationPlusDedicatedComputeReadiness)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsGraphics = true;
    capabilities.supportsCompute = true;
    capabilities.supportsSwapchain = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = true;
    capabilities.supportsMultiRenderTargets = true;
    capabilities.supportsExplicitBarriers = true;
    capabilities.supportsCentralizedDescriptorManagement = true;
    capabilities.supportsPipelineStateCache = true;

    EXPECT_FALSE(NLS::Render::SupportsAsyncComputeFoundation(capabilities));

    capabilities.supportsAsyncCompute = true;
    EXPECT_FALSE(NLS::Render::SupportsAsyncComputeFoundation(capabilities));

    capabilities.supportsDedicatedComputeQueue = true;
    EXPECT_TRUE(NLS::Render::SupportsAsyncComputeFoundation(capabilities));
}

TEST(GraphicsBackendUtilsTests, ParallelCommandFoundationRequiresRecordingAndTranslation)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsGraphics = true;
    capabilities.supportsCompute = true;
    capabilities.supportsSwapchain = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = true;
    capabilities.supportsMultiRenderTargets = true;
    capabilities.supportsExplicitBarriers = true;
    capabilities.supportsCentralizedDescriptorManagement = true;
    capabilities.supportsPipelineStateCache = true;

    EXPECT_FALSE(NLS::Render::SupportsParallelCommandFoundation(capabilities));

    capabilities.supportsParallelCommandRecording = true;
    EXPECT_FALSE(NLS::Render::SupportsParallelCommandFoundation(capabilities));

    capabilities.supportsParallelCommandTranslation = true;
    EXPECT_TRUE(NLS::Render::SupportsParallelCommandFoundation(capabilities));
}

TEST(GraphicsBackendUtilsTests, ThreadedRenderFoundationPathAcceptsTierABackendsWithRequiredCapabilities)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsGraphics = true;
    capabilities.supportsCompute = true;
    capabilities.supportsSwapchain = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = true;
    capabilities.supportsMultiRenderTargets = true;
    capabilities.supportsExplicitBarriers = true;
    capabilities.supportsCentralizedDescriptorManagement = true;
    capabilities.supportsPipelineStateCache = true;

    EXPECT_TRUE(NLS::Render::SupportsThreadedRenderFoundationPath(
        NLS::Render::NativeBackendType::DX12,
        capabilities));
    EXPECT_TRUE(NLS::Render::SupportsThreadedRenderFoundationPath(
        NLS::Render::NativeBackendType::Metal,
        capabilities));
    EXPECT_TRUE(NLS::Render::SupportsThreadedRenderFoundationPath(
        NLS::Render::NativeBackendType::Vulkan,
        capabilities));
    EXPECT_FALSE(NLS::Render::SupportsThreadedRenderFoundationPath(
        NLS::Render::NativeBackendType::OpenGL,
        capabilities));
    EXPECT_FALSE(NLS::Render::SupportsThreadedRenderFoundationPath(
        NLS::Render::NativeBackendType::DX11,
        capabilities));
}

TEST(GraphicsBackendUtilsTests, ThreadedRenderFoundationPathRejectsNonFoundationCapabilitiesEvenOnTierABackends)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsGraphics = true;
    capabilities.supportsCompute = true;
    capabilities.supportsSwapchain = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = true;
    capabilities.supportsMultiRenderTargets = true;
    capabilities.supportsExplicitBarriers = true;
    capabilities.supportsCentralizedDescriptorManagement = true;

    EXPECT_FALSE(NLS::Render::SupportsThreadedRenderFoundationPath(
        NLS::Render::NativeBackendType::DX12,
        capabilities));
    EXPECT_FALSE(NLS::Render::SupportsThreadedRenderFoundationPath(
        NLS::Render::NativeBackendType::Metal,
        capabilities));
    EXPECT_FALSE(NLS::Render::SupportsThreadedRenderFoundationPath(
        NLS::Render::NativeBackendType::Vulkan,
        capabilities));
}

TEST(GraphicsBackendUtilsTests, OrderedParallelSubmissionAcceptsTierABackendsWithRequiredCapabilities)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.backendReady = true;
    capabilities.supportsGraphics = true;
    capabilities.supportsCompute = true;
    capabilities.supportsSwapchain = true;
    capabilities.supportsCurrentSceneRenderer = true;
    capabilities.supportsOffscreenFramebuffers = true;
    capabilities.supportsMultiRenderTargets = true;
    capabilities.supportsExplicitBarriers = true;
    capabilities.supportsCentralizedDescriptorManagement = true;
    capabilities.supportsPipelineStateCache = true;

    EXPECT_TRUE(NLS::Render::SupportsOrderedParallelCommandSubmissionPath(
        NLS::Render::NativeBackendType::DX12,
        capabilities));
    EXPECT_TRUE(NLS::Render::SupportsOrderedParallelCommandSubmissionPath(
        NLS::Render::NativeBackendType::Metal,
        capabilities));
    EXPECT_TRUE(NLS::Render::SupportsOrderedParallelCommandSubmissionPath(
        NLS::Render::NativeBackendType::Vulkan,
        capabilities));
    EXPECT_FALSE(NLS::Render::SupportsOrderedParallelCommandSubmissionPath(
        NLS::Render::NativeBackendType::OpenGL,
        capabilities));
    EXPECT_FALSE(NLS::Render::SupportsOrderedParallelCommandSubmissionPath(
        NLS::Render::NativeBackendType::DX11,
        capabilities));
}

TEST(GraphicsBackendUtilsTests, Phase1EditorAndGameConsumersShareTheSamePlatformRestriction)
{
    const auto unsupportedBackend = UnsupportedBackend();
    const auto editorRestriction = NLS::Render::GetPhase1BackendRestrictionMessage(
        unsupportedBackend,
        "Editor runtime");
    const auto gameRestriction = NLS::Render::GetPhase1BackendRestrictionMessage(
        unsupportedBackend,
        "Game runtime");

    ASSERT_TRUE(editorRestriction.has_value());
    ASSERT_TRUE(gameRestriction.has_value());
    const std::string requiredMessage =
        "only supports " + std::string(NLS::Render::ToString(RequiredBackend())) +
        " during UE5 alignment phase 1";
    EXPECT_NE(editorRestriction->find(requiredMessage), std::string::npos);
    EXPECT_NE(gameRestriction->find(requiredMessage), std::string::npos);
    EXPECT_NE(editorRestriction->find(NLS::Render::ToString(unsupportedBackend)), std::string::npos);
    EXPECT_NE(gameRestriction->find(NLS::Render::ToString(unsupportedBackend)), std::string::npos);
}

TEST(GraphicsBackendUtilsTests, WindowsPhase1DefaultBackendMatchesTheOnlyAcceptedRuntimeBackend)
{
    EXPECT_EQ(
        NLS::Render::GetPlatformDefaultGraphicsBackend(),
        NLS::Render::GetPhase1RequiredRuntimeBackend());
}

TEST(GraphicsBackendUtilsTests, BackendPhaseGateReportExplainsUnsupportedBackendFallback)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::BackendReady, true);

    const auto unsupportedBackend = UnsupportedBackend();
    const auto report = NLS::Render::EvaluateBackendPhaseGate(
        unsupportedBackend,
        NLS::Render::RuntimeConsumer::Editor,
        capabilities);

    EXPECT_EQ(report.requestedBackend, unsupportedBackend);
    EXPECT_EQ(report.fallbackBackend, NLS::Render::EGraphicsBackend::NONE);
    ASSERT_FALSE(report.gates.empty());
    EXPECT_EQ(report.gates.front().phase, NLS::Render::BackendPhaseGate::BackendSelection);
    EXPECT_EQ(report.gates.front().severity, NLS::Render::BackendPhaseGateSeverity::Error);
    EXPECT_NE(report.gates.front().reason.find(
        "only supports " + std::string(NLS::Render::ToString(RequiredBackend()))), std::string::npos);
    EXPECT_NE(
        report.summary.find(NLS::Render::ToString(unsupportedBackend)),
        std::string::npos);
    EXPECT_NE(report.summary.find("fallback=None"), std::string::npos);
}

TEST(GraphicsBackendUtilsTests, BackendPhaseGateReportIncludesMissingCapabilityReason)
{
    NLS::Render::RHIDeviceCapabilities capabilities;
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::BackendReady, true);
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::CurrentSceneRenderer, true);
    capabilities.SetFeature(
        NLS::Render::RHIDeviceFeature::OffscreenFramebuffers,
        false,
        "Offscreen allocator missing for this backend");
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::UITextureHandles, true);
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::DepthBlit, true);
    capabilities.SetFeature(NLS::Render::RHIDeviceFeature::Cubemaps, true);

    const auto report = NLS::Render::EvaluateBackendPhaseGate(
        RequiredBackend(),
        NLS::Render::RuntimeConsumer::Editor,
        capabilities);

    ASSERT_FALSE(report.gates.empty());
    EXPECT_EQ(report.gates.front().phase, NLS::Render::BackendPhaseGate::CapabilityValidation);
    EXPECT_EQ(report.fallbackBackend, NLS::Render::EGraphicsBackend::NONE);
    EXPECT_NE(report.gates.front().reason.find("Offscreen allocator missing"), std::string::npos);
    EXPECT_NE(report.summary.find("CapabilityValidation"), std::string::npos);
}
