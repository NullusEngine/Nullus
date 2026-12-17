#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "Core/ServiceLocator.h"
#include "FrameGraph/TransientResourcePool.h"
#include "../../../Support/GpuTestWindow.h"
#include "Panels/FrameDebuggerPanel.h"
#include <UI/Controls/Image.h>
#include <UI/Controls/MinMaxSlider.h>
#include "Profiling/AllocationTracker.h"
#include "Panels/ProfilerPanel.h"
#include "Rendering/Context/FrameDebugCapture.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Backends/RHIDeviceFactory.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHISwapchain.h"
#include "Rendering/RHI/Core/RHISync.h"
#include "Rendering/Settings/DriverSettings.h"

namespace
{
using namespace NLS::Render;

FrameDebugEvent MakeEvent(FrameDebugEventType type, const char* name = "")
{
    FrameDebugEvent event;
    event.type = type;
    event.name = name;
    return event;
}

std::vector<std::string> CollectNames(const NLS::UI::UIElement& root)
{
    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(root);
    return names;
}
}

TEST(FrameDebugCaptureStoreTest, ArmRecordEndAndOwnerMatching)
{
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();
    const void* ownerA = reinterpret_cast<const void*>(uintptr_t{0xA000});
    const void* ownerB = reinterpret_cast<const void*>(uintptr_t{0xB000});

    store.RecordEvent(MakeEvent(FrameDebugEventType::Draw));
    EXPECT_FALSE(store.HasCapturedFrame());

    store.ArmNextFrame();
    store.BeginFrameCapture(ownerA);
    EXPECT_TRUE(store.IsCapturing());
    store.RecordEvent(MakeEvent(FrameDebugEventType::BeginRenderPass, "ScenePass"));
    store.EndFrameCapture(ownerB);
    EXPECT_TRUE(store.IsCapturing());
    EXPECT_FALSE(store.HasCapturedFrame());
    store.RecordEvent(MakeEvent(FrameDebugEventType::Draw));
    store.EndFrameCapture(ownerA);

    EXPECT_TRUE(store.HasCapturedFrame());
    EXPECT_FALSE(store.IsArmed());
    const auto taken = store.TakeCapturedFrame();
    ASSERT_EQ(taken.size(), 2u);
    EXPECT_EQ(taken[0].type, FrameDebugEventType::BeginRenderPass);
    EXPECT_EQ(taken[0].name, "ScenePass");
    EXPECT_EQ(taken[1].type, FrameDebugEventType::Draw);
    EXPECT_FALSE(store.HasCapturedFrame());
    store.ResetForTesting();
}

TEST(FrameDebugCaptureStoreTest, DiscardKeepsArmedForNextFrame)
{
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();
    const void* owner = reinterpret_cast<const void*>(uintptr_t{0xC000});

    store.ArmNextFrame();
    store.BeginFrameCapture(owner);
    store.RecordEvent(MakeEvent(FrameDebugEventType::Draw));
    store.DiscardCapture(owner);
    EXPECT_FALSE(store.IsCapturing());
    EXPECT_TRUE(store.IsArmed());
    EXPECT_FALSE(store.HasCapturedFrame());

    store.BeginFrameCapture(owner);
    store.RecordEvent(MakeEvent(FrameDebugEventType::Dispatch));
    store.EndFrameCapture(owner);
    const auto taken = store.TakeCapturedFrame();
    ASSERT_EQ(taken.size(), 1u);
    EXPECT_EQ(taken[0].type, FrameDebugEventType::Dispatch);
    store.ResetForTesting();
}

TEST(FrameDebugCaptureStoreTest, AttachPassSnapshotReplacesPassTarget)
{
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();
    const void* owner = reinterpret_cast<const void*>(uintptr_t{0xF000});

    auto fakeTexture = std::shared_ptr<NLS::Render::RHITexture>(
        reinterpret_cast<NLS::Render::RHITexture*>(uintptr_t{0x1111}), [](NLS::Render::RHITexture*) {});
    auto fakeView = std::shared_ptr<NLS::Render::RHITextureView>(
        reinterpret_cast<NLS::Render::RHITextureView*>(uintptr_t{0x2222}), [](NLS::Render::RHITextureView*) {});

    store.AttachPassSnapshot(fakeTexture, fakeView);
    EXPECT_FALSE(store.HasCapturedFrame());

    store.ArmNextFrame();
    store.BeginFrameCapture(owner);
    store.RecordEvent(MakeEvent(FrameDebugEventType::BeginRenderPass, "ScenePass"));
    store.RecordEvent(MakeEvent(FrameDebugEventType::Draw));
    store.AttachPassSnapshot(fakeTexture, fakeView);
    FrameDebugResourceInfo info;
    info.vertexShaderName = "MeshVS";
    info.fragmentShaderName = "MeshFS";
    info.vertexBufferName = "MeshVertices";
    info.indexBufferName = "MeshIndices";
    info.boundTextureNames = {"AlbedoTex", "NormalTex"};
    info.boundBufferNames = {"ObjectConstants"};
    store.AnnotateLastEvent(info);
    auto snapshotTexture = std::shared_ptr<NLS::Render::RHITexture>(
        reinterpret_cast<NLS::Render::RHITexture*>(uintptr_t{0x3333}), [](NLS::Render::RHITexture*) {});
    auto snapshotView = std::shared_ptr<NLS::Render::RHITextureView>(
        reinterpret_cast<NLS::Render::RHITextureView*>(uintptr_t{0x4444}), [](NLS::Render::RHITextureView*) {});
    EXPECT_TRUE(store.TryConsumeEventSnapshotBudget(1024ull));
    store.AttachSnapshotToLastEvent(snapshotTexture, snapshotView);
    store.EndFrameCapture(owner);

    const auto taken = store.TakeCapturedFrame();
    ASSERT_EQ(taken.size(), 2u);
    EXPECT_EQ(taken[0].renderTarget.get(), fakeTexture.get());
    EXPECT_EQ(taken[0].renderTargetView.get(), fakeView.get());
    EXPECT_EQ(taken[1].renderTargetView.get(), snapshotView.get());
    EXPECT_EQ(taken[1].vertexShaderName, "MeshVS");
    EXPECT_EQ(taken[1].fragmentShaderName, "MeshFS");
    EXPECT_EQ(taken[1].vertexBufferName, "MeshVertices");
    EXPECT_EQ(taken[1].indexBufferName, "MeshIndices");
    ASSERT_EQ(taken[1].boundTextureNames.size(), 2u);
    EXPECT_EQ(taken[1].boundTextureNames[0], "AlbedoTex");
    ASSERT_EQ(taken[1].boundBufferNames.size(), 1u);
    EXPECT_EQ(taken[1].boundBufferNames[0], "ObjectConstants");
    store.ResetForTesting();
}

TEST(FrameDebugCaptureStoreTest, ContinuousModeRearmsAfterEachFrame)
{
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();
    const void* owner = reinterpret_cast<const void*>(uintptr_t{0x5000});

    store.SetContinuousEnabled(true);
    EXPECT_TRUE(store.IsContinuousEnabled());
    EXPECT_TRUE(store.IsArmed());

    for (int frameIndex = 0; frameIndex < 2; ++frameIndex)
    {
        store.BeginFrameCapture(owner);
        store.RecordEvent(MakeEvent(FrameDebugEventType::Draw));
        store.EndFrameCapture(owner);
        EXPECT_TRUE(store.HasCapturedFrame());
        EXPECT_TRUE(store.IsArmed());
        const auto taken = store.TakeCapturedFrame();
        ASSERT_EQ(taken.size(), 1u);
        EXPECT_FALSE(store.HasCapturedFrame());
    }

    store.SetContinuousEnabled(false);
    EXPECT_FALSE(store.IsContinuousEnabled());
    store.BeginFrameCapture(owner);
    store.RecordEvent(MakeEvent(FrameDebugEventType::Draw));
    store.EndFrameCapture(owner);
    EXPECT_FALSE(store.IsArmed());
    store.ResetForTesting();
}

TEST(FrameDebugCaptureStoreTest, SnapshotFocusGatesBudgetUntilOrdinal)
{
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();
    const void* owner = reinterpret_cast<const void*>(uintptr_t{0x6000});

    store.ArmNextFrame();
    store.SetSnapshotFocusEventOrdinal(2u);
    EXPECT_EQ(store.GetSnapshotFocusEventOrdinal(), 2u);
    store.BeginFrameCapture(owner);
    store.RecordEvent(MakeEvent(FrameDebugEventType::Draw));
    EXPECT_FALSE(store.TryConsumeEventSnapshotBudget(1024ull));
    store.RecordEvent(MakeEvent(FrameDebugEventType::Draw));
    EXPECT_FALSE(store.TryConsumeEventSnapshotBudget(1024ull));
    store.RecordEvent(MakeEvent(FrameDebugEventType::Draw));
    EXPECT_TRUE(store.TryConsumeEventSnapshotBudget(1024ull));
    store.EndFrameCapture(owner);
    EXPECT_EQ(store.GetSnapshotFocusEventOrdinal(), 0u);
    store.ResetForTesting();
}

TEST(FrameDebugCaptureStoreTest, ReplayStreamAlignsToEventsAndClearsOnDiscard)
{
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();
    const void* owner = reinterpret_cast<const void*>(uintptr_t{0x7000});

    FrameReplayCommand discarded;
    discarded.kind = FrameReplayKind::PassEnd;
    store.AppendReplayCommand(discarded);
    std::vector<FrameReplayCommand> stream;
    EXPECT_TRUE(store.TakeCapturedFrame(&stream).empty());
    EXPECT_TRUE(stream.empty());

    store.ArmNextFrame();
    store.BeginFrameCapture(owner);
    store.RecordEvent(MakeEvent(FrameDebugEventType::BeginRenderPass, "P"));
    FrameReplayCommand first;
    first.kind = FrameReplayKind::PassBegin;
    first.passDesc.debugName = "P";
    store.AppendReplayCommand(first);
    store.RecordEvent(MakeEvent(FrameDebugEventType::Draw));
    FrameReplayCommand second;
    second.kind = FrameReplayKind::Draw;
    second.countA = 42u;
    store.AppendReplayCommand(second);
    store.DiscardCapture(owner);
    EXPECT_TRUE(store.TakeCapturedFrame(&stream).empty());
    EXPECT_TRUE(stream.empty());

    store.BeginFrameCapture(owner);
    store.RecordEvent(MakeEvent(FrameDebugEventType::BeginRenderPass, "P2"));
    store.AppendReplayCommand(first);
    store.EndFrameCapture(owner);
    const auto events = store.TakeCapturedFrame(&stream);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events.front().name, "P2");
    ASSERT_EQ(stream.size(), 1u);
    EXPECT_EQ(stream[0].eventIndex, 0u);
    EXPECT_EQ(stream[0].kind, FrameReplayKind::PassBegin);
    EXPECT_TRUE(store.TakeCapturedFrame(&stream).empty());
    EXPECT_TRUE(stream.empty());
    store.ResetForTesting();
}

TEST(FrameDebuggerPanelTest, EventListStepAndDetails)
{
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();

    NLS::Editor::FrameDebuggerPanel panel("Frame Debugger", false);
    EXPECT_FALSE(panel.HasCapture());
    EXPECT_EQ(panel.GetEventCount(), 0u);

    panel.CaptureNextFrame();
    EXPECT_TRUE(store.IsArmed());

    const void* owner = reinterpret_cast<const void*>(uintptr_t{0xD000});
    const auto submission = store.BeginSubmission(1u);
    ASSERT_NE(submission, 0u);
    store.BeginFrameCapture(owner);
    FrameDebugEvent passEvent = MakeEvent(FrameDebugEventType::BeginRenderPass, "ScenePass");
    passEvent.renderTargetName = "SceneTarget";
    passEvent.renderTargetWidth = 640u;
    passEvent.renderTargetHeight = 480u;
    store.RecordEvent(passEvent);
    FrameDebugEvent drawEvent = MakeEvent(FrameDebugEventType::DrawIndexed, "MeshPipeline");
    drawEvent.pipelineName = "MeshPipeline";
    drawEvent.resourceName = "IndirectArgs";
    drawEvent.countA = 1200u;
    drawEvent.countB = 3u;
    drawEvent.countC = 12u;
    drawEvent.countD = 5;
    drawEvent.vertexShaderName = "MeshVS";
    drawEvent.fragmentShaderName = "MeshFS";
    drawEvent.vertexShaderEntryPoint = "VSMain";
    drawEvent.fragmentShaderEntryPoint = "PSMain";
    drawEvent.materialName = "MeshMaterial";
    drawEvent.objectIndex = 42;
    drawEvent.vertexBufferName = "MeshVertices";
    drawEvent.indexBufferName = "MeshIndices";
    drawEvent.boundTextureNames = {"AlbedoTex"};
    store.RecordEvent(drawEvent);
    store.RecordEvent(MakeEvent(FrameDebugEventType::EndRenderPass, "ScenePass"));
    store.EndFrameCapture(owner);
    store.SubmitRecording(submission, owner, QueueType::Graphics);
    store.EndSubmission(submission, true);
    ASSERT_TRUE(store.HasCapturedFrame());

    auto content = panel.BuildContent(900.0f, 700.0f);
    ASSERT_NE(content, nullptr);
    auto names = CollectNames(*content);
    EXPECT_TRUE(panel.HasCapture());
    EXPECT_EQ(panel.GetEventCount(), 3u);
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-event/0"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-event/1"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-event/2"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-detail-type"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-detail-target"), names.end());

    EXPECT_EQ(panel.GetSelectedEventIndex(), 0u);
    panel.StepNextEvent();
    EXPECT_EQ(panel.GetSelectedEventIndex(), 1u);
    panel.StepNextEvent();
    panel.StepNextEvent();
    EXPECT_EQ(panel.GetSelectedEventIndex(), 2u);
    panel.StepPreviousEvent();
    EXPECT_EQ(panel.GetSelectedEventIndex(), 1u);
    panel.SelectEvent(99u);
    EXPECT_EQ(panel.GetSelectedEventIndex(), 2u);

    content = panel.BuildContent(900.0f, 700.0f);
    ASSERT_NE(content, nullptr);
    names = CollectNames(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-detail-pipeline"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-detail-resource"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-detail-shaders"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-detail-material"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-detail-object"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-detail-buffers"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-detail-textures"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-enable"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-replay"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-pass/0"), names.end());

    // Collapsing the pass hides its event rows; expanding restores them.
    panel.TogglePassCollapsed(0u);
    content = panel.BuildContent(900.0f, 700.0f);
    ASSERT_NE(content, nullptr);
    names = CollectNames(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-pass/0"), names.end());
    EXPECT_EQ(std::find(names.begin(), names.end(), "frame-debug-event/1"), names.end());
    panel.TogglePassCollapsed(0u);
    content = panel.BuildContent(900.0f, 700.0f);
    ASSERT_NE(content, nullptr);
    names = CollectNames(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-event/1"), names.end());

    // Focused recapture arms with the snapshot budget focused at the selection.
    panel.SelectEvent(1u);
    panel.RecaptureFromSelectedEvent();
    EXPECT_TRUE(store.IsArmed());
    EXPECT_EQ(store.GetSnapshotFocusEventOrdinal(), 1u);
    store.ResetForTesting();
}

namespace
{
struct FrameDebuggerFixture
{
    NLS::Tests::GpuTestWindow window;
    std::unique_ptr<NLS::Render::Driver> driver;
    std::shared_ptr<NLS::Render::RHIDevice> device;
    std::shared_ptr<NLS::Render::RHIQueue> queue;
    std::shared_ptr<NLS::Render::RHICommandPool> pool;
    std::shared_ptr<NLS::Render::RHIBuffer> source;
    std::shared_ptr<NLS::Render::RHIBuffer> destination;
    std::shared_ptr<NLS::Render::RHIFence> fence;
};

std::unique_ptr<FrameDebuggerFixture> MakeFrameDebuggerFixture(NLS::Render::EGraphicsBackend backend = NLS::Render::EGraphicsBackend::VULKAN)
{
    auto fixtureStorage = std::make_unique<FrameDebuggerFixture>();
    FrameDebuggerFixture& fixture = *fixtureStorage;
    if (!fixture.window.Ensure("Frame debugger validation", 32u, 32u))
        return nullptr;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = backend;
    settings.window = fixture.window.GetWindow();
    settings.debugMode = false;
    fixture.driver = std::make_unique<NLS::Render::Driver>(settings);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(*fixture.driver);
    fixture.device = NLS::Render::DriverRendererAccess::GetExplicitDevice(*fixture.driver);
    if (fixture.device == nullptr || !fixture.device->IsBackendReady())
        return nullptr;
    fixture.queue = fixture.device->GetQueue(NLS::Render::QueueType::Graphics);
    fixture.pool = fixture.device->CreateCommandPool(NLS::Render::QueueType::Graphics, "FrameDebugTest");
    if (fixture.queue == nullptr || fixture.pool == nullptr)
        return nullptr;

    NLS::Render::RHIBufferDesc bufferDesc;
    bufferDesc.size = 64u * 1024u;
    bufferDesc.usage = NLS::Render::BufferUsageFlags::CopySrc | NLS::Render::BufferUsageFlags::CopyDst;
    bufferDesc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
    bufferDesc.debugName = "FrameDebugTestBuffer";
    fixture.source = fixture.device->CreateBuffer(bufferDesc);
    fixture.destination = fixture.device->CreateBuffer(bufferDesc);
    fixture.fence = fixture.device->CreateFence("FrameDebugTestFence");
    if (fixture.source == nullptr || fixture.destination == nullptr || fixture.fence == nullptr)
        return nullptr;
    return fixtureStorage;
}
}

TEST(FrameDebuggerPanelTest, PreviewShowsPassTargetTexture)
{
    auto fixtureStorage = MakeFrameDebuggerFixture();
    if (fixtureStorage == nullptr || fixtureStorage->device == nullptr)
        GTEST_SKIP() << "Vulkan device unavailable on this machine";
    FrameDebuggerFixture& fixture = *fixtureStorage;

    NLS::Render::RHITextureDesc textureDesc;
    textureDesc.extent = {64u, 64u, 1u};
    textureDesc.format = NLS::Render::TextureFormat::RGBA8;
    textureDesc.usage = NLS::Render::TextureUsageFlags::ColorAttachment | NLS::Render::TextureUsageFlags::CopySrc;
    textureDesc.debugName = "PreviewTarget";
    auto texture = fixture.device->CreateTexture(textureDesc);
    ASSERT_TRUE(texture != nullptr);
    NLS::Render::RHITextureViewDesc viewDesc;
    viewDesc.format = textureDesc.format;
    auto view = fixture.device->CreateTextureView(texture, viewDesc);
    ASSERT_TRUE(view != nullptr);

    // The UI texture registry only accepts views whose texture is in a
    // shader-readable state (previous-frame RTs qualify after rendering);
    // render one empty pass into the target first.
    {
        auto warmup = fixture.pool->CreateCommandBuffer("PreviewWarmup");
        ASSERT_TRUE(warmup != nullptr);
        warmup->Begin();
        NLS::Render::RHIRenderPassDesc render;
        render.renderArea = {0u, 0u, 64u, 64u};
        NLS::Render::RHIRenderPassColorAttachmentDesc color;
        color.view = view;
        color.loadOp = NLS::Render::LoadOp::Clear;
        color.storeOp = NLS::Render::StoreOp::Store;
        render.colorAttachments.push_back(color);
        warmup->BeginRenderPass(render);
        warmup->EndRenderPass();
        NLS::Render::RHIBarrierDesc barrier;
        barrier.textureBarriers.push_back(
            {texture, NLS::Render::ResourceState::Unknown, NLS::Render::ResourceState::ShaderRead});
        warmup->Barrier(barrier);
        warmup->End();
        NLS::Render::RHISubmitDesc submit;
        submit.commandBuffers = {warmup};
        submit.signalFence = fixture.fence;
        fixture.queue->Submit(submit);
        ASSERT_TRUE(fixture.fence->Wait(10ull * 1000ull * 1000ull * 1000ull));
        fixture.fence->Reset();
    }

    NLS::Core::ServiceLocator::Provide(*fixture.driver);
    struct LocatorGuard
    {
        ~LocatorGuard() { NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>(); }
    } locatorGuard;

    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();
    const void* owner = reinterpret_cast<const void*>(uintptr_t{0xE000});
    store.ArmNextFrame();
    store.BeginFrameCapture(owner);
    FrameDebugEvent passEvent = MakeEvent(FrameDebugEventType::BeginRenderPass, "PreviewPass");
    passEvent.renderTarget = texture;
    passEvent.renderTargetView = view;
    passEvent.renderTargetName = "PreviewTarget";
    passEvent.renderTargetWidth = 64u;
    passEvent.renderTargetHeight = 64u;
    store.RecordEvent(passEvent);
    FrameReplayCommand pass;
    pass.kind = FrameReplayKind::PassBegin;
    pass.passDesc.colorAttachments.push_back({view});
    pass.passDesc.renderArea = {0, 0, 64, 64};
    store.AppendReplayCommand(std::move(pass));
    FrameDebugEvent drawEvent = MakeEvent(FrameDebugEventType::DrawIndexed);
    drawEvent.boundTextureViews = {view, view};
    drawEvent.boundTextureNames = {"PreviewTarget", "PreviewTarget"};
    store.RecordEvent(drawEvent);
    store.EndFrameCapture(owner);

    NLS::Editor::FrameDebuggerPanel panel("Frame Debugger", false);
    auto content = panel.BuildContent(900.0f, 700.0f);
    ASSERT_NE(content, nullptr);
    const auto names = CollectNames(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-preview-image"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "frame-debug-preview-caption"), names.end());

    auto* preview = dynamic_cast<NLS::UI::Image*>(content->FindByName("frame-debug-preview-image"));
    ASSERT_NE(preview, nullptr);
    EXPECT_EQ(preview->GetOptions().fit, NLS::UI::EImageFit::Contain);
    auto* levels = dynamic_cast<NLS::UI::MinMaxSlider*>(content->FindByName("frame-debug-level-range"));
    ASSERT_NE(levels, nullptr);
    EXPECT_FLOAT_EQ(levels->GetLowValue(), 0);
    EXPECT_FLOAT_EQ(levels->GetHighValue(), 1);
    ASSERT_NE(content->FindByName("frame-debug-levels"), nullptr);
    EXPECT_FLOAT_EQ(content->FindByName("frame-debug-levels")->GetLayout().offsetMin.y, 0);
    content = panel.BuildContent(420, 300);
    auto* narrow = content->FindByName("frame-debug-levels");
    ASSERT_NE(narrow, nullptr);
    EXPECT_FLOAT_EQ(narrow->GetLayout().offsetMin.y, 23);
    ASSERT_NE(content->FindByName("frame-debug-level-range"), nullptr);
    EXPECT_GT(content->FindByName("frame-debug-level-range")->GetLayout().size.x, 0);
    panel.SelectEvent(1u);
    content = panel.BuildContent(900.0f, 700.0f);
    ASSERT_NE(content, nullptr);
    const auto boundNames = CollectNames(*content);
    EXPECT_NE(std::find(boundNames.begin(), boundNames.end(), "frame-debug-bound-texture-image/0"), boundNames.end());
    EXPECT_NE(std::find(boundNames.begin(), boundNames.end(), "frame-debug-bound-texture-image/1"), boundNames.end());
    EXPECT_NE(std::find(boundNames.begin(), boundNames.end(), "frame-debug-bound-texture-caption/0"), boundNames.end());
    store.ResetForTesting();
}

TEST(FrameDebuggerVulkanTest, ReplayReproducesPassClears)
{
    auto fixtureStorage = MakeFrameDebuggerFixture();
    if (fixtureStorage == nullptr || fixtureStorage->device == nullptr)
        GTEST_SKIP() << "Vulkan device unavailable on this machine";
    FrameDebuggerFixture& fixture = *fixtureStorage;

    NLS::Render::RHITextureDesc textureDesc;
    textureDesc.extent = {64u, 64u, 1u};
    textureDesc.format = NLS::Render::TextureFormat::RGBA8;
    textureDesc.usage = NLS::Render::TextureUsageFlags::ColorAttachment |
        NLS::Render::TextureUsageFlags::CopySrc | NLS::Render::TextureUsageFlags::Sampled;
    textureDesc.debugName = "ReplayTarget";
    auto texture = fixture.device->CreateTexture(textureDesc);
    ASSERT_TRUE(texture != nullptr);
    NLS::Render::RHITextureViewDesc viewDesc;
    viewDesc.format = textureDesc.format;
    auto view = fixture.device->CreateTextureView(texture, viewDesc);
    ASSERT_TRUE(view != nullptr);

    const auto makePassBegin = [&](const size_t eventIndex, const float* clearColor) {
        FrameReplayCommand command;
        command.kind = FrameReplayKind::PassBegin;
        command.eventIndex = eventIndex;
        command.passDesc.renderArea = {0, 0, 64u, 64u};
        command.passDesc.debugName = "ReplayPass";
        NLS::Render::RHIRenderPassColorAttachmentDesc attachment;
        attachment.view = view;
        attachment.loadOp = NLS::Render::LoadOp::Clear;
        attachment.storeOp = NLS::Render::StoreOp::Store;
        attachment.clearValue = {clearColor[0], clearColor[1], clearColor[2], clearColor[3]};
        command.passDesc.colorAttachments.push_back(attachment);
        command.viewport = {0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 1.0f};
        command.hasViewport = true;
        return command;
    };
    const float red[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    const float green[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    std::vector<FrameReplayCommand> stream;
    stream.push_back(makePassBegin(0u, red));
    FrameReplayCommand passEnd;
    passEnd.kind = FrameReplayKind::PassEnd;
    passEnd.eventIndex = 1u;
    stream.push_back(passEnd);
    stream.push_back(makePassBegin(2u, green));
    FrameReplayCommand passEnd2 = passEnd;
    passEnd2.eventIndex = 3u;
    stream.push_back(passEnd2);

    std::string error;
    auto replayed = NLS::Render::DriverUIAccess::ReplayFrameDebugToEvent(
        *fixture.driver, stream, 3u, error);
    ASSERT_TRUE(replayed != nullptr) << error;

    std::vector<uint8_t> pixels(64u * 64u * 4u, 0u);
    auto read = fixture.device->BeginReadPixels(replayed, 0u, 0u, 64u, 64u,
        NLS::Render::EPixelDataFormat::RGBA, NLS::Render::EPixelDataType::UNSIGNED_BYTE, pixels.data());
    ASSERT_TRUE(read.Succeeded()) << read.message;
    if (read.completion != nullptr)
        ASSERT_TRUE(read.completion->Wait(10000000000ull).Succeeded());
    const size_t center = (32u * 64u + 32u) * 4u;
    EXPECT_GT(pixels[center + 1u], 200u);
    EXPECT_LT(pixels[center + 0u], 60u);
}

namespace
{
void CheckReplayAttachments(EGraphicsBackend backend)
{
    auto fixture = MakeFrameDebuggerFixture(backend);
    if (!fixture || !fixture->device)
        GTEST_SKIP() << "Requested graphics backend unavailable";
    const auto create = [&](TextureFormat format, TextureUsageFlags usage)
    {
        RHITextureDesc desc;
        desc.extent = {16, 16, 1};
        desc.format = format;
        desc.usage = usage | TextureUsageFlags::CopySrc | TextureUsageFlags::Sampled;
        auto texture = fixture->device->CreateTexture(desc);
        RHITextureViewDesc view;
        view.format = format;
        return texture ? fixture->device->CreateTextureView(texture, view) : nullptr;
    };
    FrameReplayCommand pass;
    pass.kind = FrameReplayKind::PassBegin;
    pass.passDesc.renderArea = {0, 0, 16, 16};
    for (int i = 0; i < 2; ++i)
    {
        RHIRenderPassColorAttachmentDesc color;
        color.view = create(TextureFormat::RGBA8, TextureUsageFlags::ColorAttachment);
        ASSERT_NE(color.view, nullptr);
        color.clearValue = {float(1 - i), float(i), 0, 1};
        pass.passDesc.colorAttachments.push_back(color);
    }
    RHIRenderPassDepthStencilAttachmentDesc depth;
    depth.view = create(TextureFormat::Depth24Stencil8, TextureUsageFlags::DepthStencilAttachment);
    ASSERT_NE(depth.view, nullptr);
    depth.stencilLoadOp = LoadOp::Clear;
    depth.stencilStoreOp = StoreOp::Store;
    depth.clearValue = {0.375f, 93};
    pass.passDesc.depthStencilAttachment = depth;
    std::string error;
    for (const int plane : {1, -1, -2})
    {
        const auto texture = DriverUIAccess::ReplayFrameDebugToEvent(*fixture->driver, {pass}, 0, error, plane);
        ASSERT_NE(texture, nullptr) << error;
        NLS::Editor::FrameDebugPixels pixels;
        ASSERT_TRUE(pixels.Read(*fixture->device, texture, plane, error)) << error;
        ASSERT_EQ(pixels.samples.size(), 256u);
        const auto center = pixels.samples[136];
        if (plane == 1)
        {
            EXPECT_LT(center[0], 0.01f);
            EXPECT_GT(center[1], 0.99f);
        }
        else
            EXPECT_NEAR(center[0], plane == -1 ? 0.375f : 93.0f / 255.0f, 0.0001f);
    }
}

} // namespace
TEST(FrameDebuggerVulkanTest, ReplaysSecondColorDepthAndStencilFromTheSamePass)
{
    CheckReplayAttachments(NLS::Render::EGraphicsBackend::VULKAN);
}

#if defined(_WIN32)
TEST(FrameDebuggerDx12Test, ReplaysSecondColorDepthAndStencilFromTheSamePass)
{
    CheckReplayAttachments(NLS::Render::EGraphicsBackend::DX12);
}
#endif

TEST(FrameDebuggerVulkanTest, CapturesCopyEventsFromRealRecording)
{
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();

    auto fixtureStorage = MakeFrameDebuggerFixture();
    if (fixtureStorage == nullptr || fixtureStorage->device == nullptr)
        GTEST_SKIP() << "Vulkan device unavailable on this machine";
    FrameDebuggerFixture& fixture = *fixtureStorage;

    store.ArmNextFrame();
    auto commandBuffer = fixture.pool->CreateCommandBuffer("FrameDebugFrame");
    ASSERT_TRUE(commandBuffer != nullptr);
    commandBuffer->Begin();
    const NLS::Render::RHIBufferCopyRegion copyRegion{0u, 0u, 64u * 1024u};
    commandBuffer->CopyBuffer(fixture.source, fixture.destination, copyRegion);
    commandBuffer->CopyBuffer(fixture.destination, fixture.source, copyRegion);
    commandBuffer->End();

    NLS::Render::RHISubmitDesc submit;
    submit.commandBuffers = {commandBuffer};
    submit.signalFence = fixture.fence;
    fixture.queue->Submit(submit);
    ASSERT_TRUE(fixture.fence->Wait(10ull * 1000ull * 1000ull * 1000ull));
    fixture.fence->Reset();

    ASSERT_TRUE(store.HasCapturedFrame());
    const auto events = store.TakeCapturedFrame();
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[0].type, FrameDebugEventType::CopyBuffer);
    EXPECT_EQ(events[0].byteCount, 64u * 1024u);
    EXPECT_EQ(events[1].type, FrameDebugEventType::CopyBuffer);
    store.ResetForTesting();
}

TEST(TransientPoolTrackingTest, PoolEntryArraysUseTrackingAllocator)
{
    auto fixtureStorage = MakeFrameDebuggerFixture();
    if (fixtureStorage == nullptr || fixtureStorage->device == nullptr)
        GTEST_SKIP() << "Vulkan device unavailable on this machine";
    FrameDebuggerFixture& fixture = *fixtureStorage;

    NLS::Base::AllocationTracker::ResetForTesting();
    {
        NLS::Render::TransientResourcePool pool;
        NLS::Render::RHITextureDesc desc;
        desc.extent = {64u, 64u, 1u};
        desc.format = NLS::Render::TextureFormat::RGBA8;
        desc.usage = NLS::Render::TextureUsageFlags::ColorAttachment |
            NLS::Render::TextureUsageFlags::CopySrc | NLS::Render::TextureUsageFlags::Sampled;
        desc.debugName = "TrackedPoolTexture";
        auto texture = pool.AcquireTexture(*fixture.device, desc);
        ASSERT_TRUE(texture != nullptr);
        pool.ReleaseTexture(*fixture.device, texture);

        const auto snapshot = NLS::Base::AllocationTracker::CaptureSnapshot();
        EXPECT_GT(snapshot.categoryBytes[static_cast<size_t>(NLS::Base::AllocationCategory::Rendering)], 0u);
        EXPECT_GT(snapshot.categoryCounts[static_cast<size_t>(NLS::Base::AllocationCategory::Rendering)], 0u);
        pool.Reset();
    }
    NLS::Base::AllocationTracker::ResetForTesting();
}

#if defined(_WIN32)
TEST(FrameDebuggerDx12Test, CapturesCopyEventsFromRealRecording)
{
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::DX12;
    settings.debugMode = true;
    auto device = NLS::Render::CreateRhiDevice(settings);
    if (device == nullptr || !device->IsBackendReady())
        GTEST_SKIP() << "DX12 device unavailable on this machine";
    auto queue = device->GetQueue(NLS::Render::QueueType::Graphics);
    auto pool = device->CreateCommandPool(NLS::Render::QueueType::Graphics, "FrameDebugDx12Test");
    ASSERT_TRUE(queue != nullptr && pool != nullptr);

    NLS::Render::RHIBufferDesc bufferDesc;
    bufferDesc.size = 64u * 1024u;
    bufferDesc.usage = NLS::Render::BufferUsageFlags::CopySrc | NLS::Render::BufferUsageFlags::CopyDst;
    bufferDesc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
    bufferDesc.debugName = "FrameDebugDx12TestBuffer";
    auto source = device->CreateBuffer(bufferDesc);
    auto destination = device->CreateBuffer(bufferDesc);
    auto fence = device->CreateFence("FrameDebugDx12TestFence");
    ASSERT_TRUE(source != nullptr && destination != nullptr && fence != nullptr);

    store.ArmNextFrame();
    auto commandBuffer = pool->CreateCommandBuffer("FrameDebugDx12Frame");
    ASSERT_TRUE(commandBuffer != nullptr);
    commandBuffer->Begin();
    const NLS::Render::RHIBufferCopyRegion copyRegion{0u, 0u, 64u * 1024u};
    commandBuffer->CopyBuffer(source, destination, copyRegion);
    commandBuffer->CopyBuffer(destination, source, copyRegion);
    commandBuffer->End();

    NLS::Render::RHISubmitDesc submit;
    submit.commandBuffers = {commandBuffer};
    submit.signalFence = fence;
    queue->Submit(submit);
    ASSERT_TRUE(fence->Wait(10ull * 1000ull * 1000ull * 1000ull));
    fence->Reset();

    ASSERT_TRUE(store.HasCapturedFrame());
    const auto events = store.TakeCapturedFrame();
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[0].type, FrameDebugEventType::CopyBuffer);
    EXPECT_EQ(events[0].byteCount, 64u * 1024u);
    EXPECT_EQ(events[1].type, FrameDebugEventType::CopyBuffer);
    store.ResetForTesting();
}
#endif
