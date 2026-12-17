#include <gtest/gtest.h>
#include <algorithm>
#include <filesystem>
#include <thread>
#include <chrono>
#include <fstream>
#include <cstdlib>
#if !defined(_WIN32)
#endif
#include <Guid.h>
#include <Rendering/Context/RhiCommandListExecutor.h>
#include <Rendering/RHI/Backends/RHIDeviceFactory.h>
#include <Rendering/RHI/Backends/Vulkan/VulkanExplicitDeviceFactory.h>
#include <Rendering/Settings/DriverSettings.h>
#include <Rendering/ShaderCompiler/ShaderCompiler.h>
#include "Rendering/EditorGridRenderer.h"
#include "VFX/Editor/VfxPreviewCamera.h"
#include "VFX/Editor/VfxSession.h"
#include "VFX/Editor/VfxSystemPreview.h"
#include <Rendering/Context/RenderCommandPipe.h>

#include "Tests/Support/GpuTestWindow.h"

namespace
{
void ValidateSharedGrid(bool vulkan,bool axes = false,bool planarXY = false,bool validateCache = false)
{
    using namespace NLS;
    namespace rhi = NLS::Render; namespace sc = Render;  // ShaderCompiler is a directory, not a namespace: its types are declared in NLS::Render
    auto& executor = Render::RhiCommandListExecutor::Get();
    if (executor.IsInitialized()) GTEST_SKIP() << "Another fixture owns the RHI executor";
    executor.Initialize(Render::RhiThreadMode::None,{});
    struct Shutdown { Render::RhiCommandListExecutor& value; ~Shutdown() { value.Shutdown(); } } shutdown{executor};
    NLS::Windowing::Window* surfaceWindow = nullptr;
#if !defined(_WIN32)
    NLS::Tests::GpuTestWindow window;
    if (vulkan)
    {
        if (!window.Ensure("Shared grid validation", 96, 96)) GTEST_SKIP() << "Vulkan WSI window unavailable";
        surfaceWindow = window.GetWindow();
    }
#else
    // The Windows native backend supplies no surface provider, so Vulkan variants skip. DX12
    // does not need a window and keeps running.
    if (vulkan) GTEST_SKIP() << "Vulkan WSI needs a surface provider, which Windows no longer links";
#endif
    Render::DriverSettings settings; settings.debugMode = true; settings.window = surfaceWindow;
    settings.graphicsBackend = vulkan ? Render::EGraphicsBackend::VULKAN : Render::EGraphicsBackend::DX12;
    auto device = Render::CreateRhiDevice(settings);
    if (!device || !device->IsBackendReady()) GTEST_SKIP() << "Requested GPU unavailable";
    executor.SetTargets(Render::RhiCommandListExecutor::CreateDeviceTargets(device));
    const auto validation = Render::GetVulkanValidationErrorCountForTesting();
    const auto root = std::filesystem::temp_directory_path()/("NullusEditorGrid_"+Guid::New().ToString());
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code error; std::filesystem::remove_all(path,error); } } cleanup{root};
    auto shaders = std::make_shared<Editor::EditorGridShaders>();
    sc::ShaderCompiler compiler;
    for (bool pixel : {false,true})
    {
        sc::ShaderCompilationInput input;
        input.assetPath = axes ? "App/Assets/Engine/Shaders/DebugPrimitive.hlsl" : "App/Assets/Editor/Shaders/Grid.hlsl";
        input.stage = pixel ? sc::ShaderCompilationStage::Pixel : sc::ShaderCompilationStage::Vertex;
        input.options.targetPlatform = vulkan ? sc::ShaderTargetPlatform::SPIRV : sc::ShaderTargetPlatform::DXIL;
        input.options.entryPoint = pixel ? "PSMain" : "VSMain"; input.options.targetProfile = pixel ? "ps_6_0" : "vs_6_0";
        input.options.artifactDirectory = root.string();
        const auto binary = compiler.Compile(input);
        ASSERT_EQ(binary.status,sc::ShaderCompilationStatus::Succeeded) << binary.diagnostics;
        auto& module = pixel ? shaders->fragment : shaders->vertex;
        module.stage = pixel ? rhi::ShaderStage::Fragment : rhi::ShaderStage::Vertex;
        module.targetBackend = device->GetAdapter()->GetBackendType(); module.entryPoint = input.options.entryPoint; module.bytecode = binary.bytecode;
    }
    rhi::RHITextureDesc colorDesc; colorDesc.extent = {96,96,1}; colorDesc.format = rhi::TextureFormat::RGBA8;
    colorDesc.usage = rhi::TextureUsageFlags::ColorAttachment|rhi::TextureUsageFlags::CopySrc;
    auto color = device->CreateTexture(colorDesc); rhi::RHITextureViewDesc viewDesc; viewDesc.format = colorDesc.format;
    auto colorView = device->CreateTextureView(color,viewDesc);
    auto depthDesc = colorDesc; depthDesc.format = rhi::TextureFormat::Depth32F; depthDesc.usage = rhi::TextureUsageFlags::DepthStencilAttachment;
    auto depth = device->CreateTexture(depthDesc); viewDesc.format = depthDesc.format;
    auto depthView = device->CreateTextureView(depth,viewDesc); ASSERT_TRUE(colorView && depthView);
    Editor::VfxPreviewCamera camera; camera.Camera().SetPosition({3,5,10});
    camera.Camera().SetRotation(Maths::Quaternion::LookAt(Maths::Vector3::Normalize({-3,-5,-10}),Maths::Vector3::Up));
    if (planarXY)
    {
        camera.Camera().SetPosition({3,5,10});
        camera.Camera().SetRotation(Maths::Quaternion::LookAt(-Maths::Vector3::Forward, Maths::Vector3::Up));
        camera.Camera().SetProjectionMode(Render::EProjectionMode::ORTHOGRAPHIC);
        camera.Camera().SetSize(8.0f);
    }
    const auto cameraView = camera.MakeView(96,96); Maths::Matrix4 matrix;
    std::copy(cameraView.viewProjection.begin(),cameraView.viewProjection.end(),std::begin(matrix.data));
    rhi::RHIRenderTargetLayoutDesc targets; targets.colorFormats = {colorDesc.format}; targets.hasDepth = true; targets.depthFormat = depthDesc.format;
    Editor::EditorGridRenderer renderer; std::string error;
    std::vector<Render::RecordedDrawCommandInput> draws;
    if (axes)
    {
        auto prepared = renderer.PrepareAxes(device,shaders,targets,matrix,camera.Camera().GetPosition(),error);
        ASSERT_TRUE(prepared) << error;
        for (auto& draw : *prepared) draws.push_back(std::move(draw));
    }
    else
    {
        auto prepared = renderer.Prepare(device,shaders,targets,matrix,camera.Camera().GetPosition(),{0.5f,0.5f,0.5f},error,planarXY);
        ASSERT_TRUE(prepared) << error; draws.push_back(std::move(*prepared));
    }
    for (const auto& draw : draws)
    {
        ASSERT_TRUE(draw.resourceOwner);
        EXPECT_FALSE(draw.pipeline->GetDesc().depthStencilState.depthWrite);
        EXPECT_TRUE(draw.pipeline->GetDesc().depthStencilState.depthTest);
        EXPECT_EQ(draw.pipeline->GetDesc().primitiveTopology,axes ? rhi::PrimitiveTopology::LineList : rhi::PrimitiveTopology::TriangleList);
    }
    const auto render = [&](float clearDepth)
    {
        std::vector<uint8_t> pixels(96*96*4);
        auto pool = device->CreateCommandPool(rhi::QueueType::Graphics,"EditorGridTest");
        auto commands = pool->CreateCommandBuffer("EditorGridTest"); commands->Begin();
        rhi::RHIRenderPassDesc pass; pass.renderArea = {0,0,96,96};
        rhi::RHIRenderPassColorAttachmentDesc attachment; attachment.view = colorView; attachment.clearValue = {0,0,0,1}; pass.colorAttachments = {attachment};
        rhi::RHIRenderPassDepthStencilAttachmentDesc depthAttachment; depthAttachment.view = depthView; depthAttachment.clearValue.depth = clearDepth; pass.depthStencilAttachment = depthAttachment;
        for (const auto& draw : draws)
        {
            Editor::EditorGridRenderer::Record(*commands,draw,pass);
            pass.colorAttachments[0].loadOp = rhi::LoadOp::Load;
            pass.depthStencilAttachment->depthLoadOp = rhi::LoadOp::Load;
        }
        commands->End();
        auto fence = device->CreateFence("EditorGridTest"); fence->Reset(); rhi::RHISubmitDesc submit; submit.commandBuffers = {commands}; submit.signalFence = fence;
        const auto accepted = device->GetQueue(rhi::QueueType::Graphics)->SubmitChecked(submit);
        EXPECT_TRUE(accepted.Succeeded()) << accepted.message;
        if (!accepted.Succeeded()) return pixels;
        EXPECT_TRUE(fence->Wait(30000000000ull));
        auto read = device->BeginReadPixels(color,0,0,96,96,Render::EPixelDataFormat::RGBA,Render::EPixelDataType::UNSIGNED_BYTE,pixels.data());
        EXPECT_TRUE(read.Succeeded()) << read.message;
        if (read.completion) EXPECT_TRUE(read.completion->Wait(30000000000ull).Succeeded());
        return pixels;
    };
    const auto visible = render(1); size_t visiblePixels = 0;
    for (size_t index = 0; index < visible.size(); index += 4) visiblePixels += visible[index] || visible[index+1] || visible[index+2];
    EXPECT_GT(visiblePixels,axes ? 20u : 100u) << "Scene helpers must draw visible lines in the preview camera";
    if (axes)
    {
        std::array<size_t,3> colors{};
        for (size_t pixel = 0; pixel < visible.size(); pixel += 4)
            for (size_t axis = 0; axis < colors.size(); ++axis)
                colors[axis] += visible[pixel+axis] > 200 && visible[pixel+(axis+1)%3] < 10 && visible[pixel+(axis+2)%3] < 10;
        for (size_t axis = 0; axis < colors.size(); ++axis) EXPECT_GT(colors[axis],5u) << "Missing axis " << axis;
    }
    const auto occluded = render(0); size_t occludedPixels = 0;
    for (size_t index = 0; index < occluded.size(); index += 4) occludedPixels += occluded[index] || occluded[index+1] || occluded[index+2];
    EXPECT_EQ(occludedPixels,0u) << "Grid lines must respect scene depth";
    if (validateCache)
    {
        using Draw = Render::RecordedDrawCommandInput;
        const auto originalDraws = draws;
        const auto eye = camera.Camera().GetPosition();
        const Maths::Vector3 gridColor{0.5f,0.5f,0.5f};
        const auto prepare = [&](const Maths::Matrix4& viewProjection,const Maths::Vector3& position,
            const Maths::Vector3& tint,bool xy,const std::shared_ptr<const Editor::EditorGridShaders>& shaderSnapshot,
            const rhi::RHIRenderTargetLayoutDesc& layout)
        {
            std::vector<Draw> result;
            if (axes)
            {
                auto prepared = renderer.PrepareAxes(device,shaderSnapshot,layout,viewProjection,position,error);
                EXPECT_TRUE(prepared) << error;
                if (prepared) result.assign(prepared->begin(),prepared->end());
            }
            else
            {
                auto prepared = renderer.Prepare(device,shaderSnapshot,layout,viewProjection,position,tint,error,xy);
                EXPECT_TRUE(prepared) << error;
                if (prepared) result.push_back(std::move(*prepared));
            }
            return result;
        };
        const auto expectResources = [](const std::vector<Draw>& a,const std::vector<Draw>& b,bool same)
        {
            ASSERT_EQ(a.size(),b.size());
            for (size_t index = 0; index < a.size(); ++index)
            {
                EXPECT_EQ(a[index].resourceOwner == b[index].resourceOwner,same);
                if (same)
                {
                    EXPECT_EQ(a[index].frameBindingSet,b[index].frameBindingSet);
                    EXPECT_EQ(a[index].materialBindingSet,b[index].materialBindingSet);
                    EXPECT_EQ(a[index].objectBindingSet,b[index].objectBindingSet);
                }
                else EXPECT_TRUE(a[index].frameBindingSet != b[index].frameBindingSet ||
                    a[index].materialBindingSet != b[index].materialBindingSet ||
                    a[index].objectBindingSet != b[index].objectBindingSet);
            }
        };
        for (size_t repeat = 0; repeat < 8; ++repeat)
        {
            error = "previous failure";
            const auto same = prepare(matrix,eye,gridColor,planarXY,shaders,targets);
            expectResources(originalDraws,same,true);
            EXPECT_TRUE(error.empty());
        }

        auto rotated = matrix; rotated.data[0] += 0.125f;
        const auto rotationDraws = prepare(rotated,eye,gridColor,planarXY,shaders,targets);
        expectResources(originalDraws,rotationDraws,false);
        for (size_t index = 0; index < originalDraws.size(); ++index)
        {
            EXPECT_NE(originalDraws[index].frameBindingSet,rotationDraws[index].frameBindingSet);
            EXPECT_EQ(originalDraws[index].materialBindingSet,rotationDraws[index].materialBindingSet);
            EXPECT_EQ(originalDraws[index].objectBindingSet,rotationDraws[index].objectBindingSet);
            const auto& original = originalDraws[index].frameBindingSet->GetDesc().entries.front();
            const auto& rotatedEntry = rotationDraws[index].frameBindingSet->GetDesc().entries.front();
            EXPECT_EQ(original.buffer,rotatedEntry.buffer);
            EXPECT_NE(original.bufferOffset,rotatedEntry.bufferOffset);
            EXPECT_EQ(rotatedEntry.bufferOffset % 256u,0u);
            EXPECT_EQ(rotatedEntry.bufferRange,original.bufferRange);
        }
        expectResources(rotationDraws,prepare(rotated,eye,gridColor,planarXY,shaders,targets),true);

        // Retain draws across page rollover and exhaustion. Their bytes must not
        // be overwritten, and releasing old draws must make pages reusable.
        std::vector<std::vector<Draw>> retained;
        std::vector<Draw> preserved;
        std::vector<uint8_t> preservedPixels;
        bool usedFallback = false;
        for (int step = 0; step < 2300; ++step)
        {
            auto movingMatrix = matrix; movingMatrix.data[0] += .001f * (step+1);
            auto moving = prepare(movingMatrix,eye,gridColor,planarXY,shaders,targets);
            ASSERT_FALSE(moving.empty());
            const auto& entry = moving.front().frameBindingSet->GetDesc().entries.front();
            EXPECT_EQ(entry.bufferOffset % 256u,0u);
            EXPECT_LE(entry.bufferOffset+entry.bufferRange,entry.buffer->GetDesc().size);
            usedFallback |= entry.buffer->GetDesc().size < 64u*1024u;
            if (step % 128 == 0) retained.push_back(moving);
            if (step == 384)
            {
                preserved = moving; draws = preserved; preservedPixels = render(1);
            }
        }
        EXPECT_TRUE(usedFallback) << "Pinned pages must use an independent allocation at the pool limit";
        draws = preserved;
        EXPECT_EQ(render(1),preservedPixels) << "Later page allocations must preserve earlier GPU constants";
        draws = originalDraws; preserved.clear(); retained.clear();
        auto recycleMatrix = matrix; recycleMatrix.data[0] += 9.0f;
        const auto recycled = prepare(recycleMatrix,eye,gridColor,planarXY,shaders,targets);
        ASSERT_FALSE(recycled.empty());
        EXPECT_EQ(recycled.front().frameBindingSet->GetDesc().entries.front().buffer->GetDesc().size,64u*1024u);
        EXPECT_EQ(render(1),visible);

        const auto beforeTranslation = prepare(matrix,eye,gridColor,planarXY,shaders,targets);
        auto movedEye = eye; movedEye.x += 1.0f;
        expectResources(beforeTranslation,prepare(matrix,movedEye,gridColor,planarXY,shaders,targets),false);

        if (!axes)
        {
            const auto beforeTint = prepare(matrix,eye,gridColor,planarXY,shaders,targets);
            const auto tinted = prepare(matrix,eye,{1.0f,0.1f,0.1f},planarXY,shaders,targets);
            expectResources(beforeTint,tinted,false);
            draws = tinted;
            EXPECT_NE(render(1),visible) << "A changed grid color must reach new GPU constants";
            const auto beforePlane = prepare(matrix,eye,gridColor,planarXY,shaders,targets);
            expectResources(beforePlane,prepare(matrix,eye,gridColor,!planarXY,shaders,targets),false);
        }

        const auto beforeShader = prepare(matrix,eye,gridColor,planarXY,shaders,targets);
        auto reloadedShaders = std::make_shared<Editor::EditorGridShaders>(*shaders);
        ++reloadedShaders->generation;
        const auto reloaded = prepare(matrix,eye,gridColor,planarXY,reloadedShaders,targets);
        ASSERT_FALSE(beforeShader.empty()); ASSERT_FALSE(reloaded.empty());
        expectResources(beforeShader,reloaded,false);
        EXPECT_NE(beforeShader.front().pipeline,reloaded.front().pipeline);
        auto noDepth = targets; noDepth.hasDepth = false;
        const auto changedTargets = prepare(matrix,eye,gridColor,planarXY,reloadedShaders,noDepth);
        ASSERT_FALSE(changedTargets.empty());
        expectResources(reloaded,changedTargets,false);
        EXPECT_FALSE(changedTargets.front().pipeline->GetDesc().depthStencilState.depthTest);

        // The bounded cache must release an evicted snapshot once no published
        // draw owns it; retained old draws must still render their original data.
        auto transientEye = eye; transientEye.x += 37.0f;
        auto transient = prepare(matrix,transientEye,gridColor,planarXY,shaders,targets);
        ASSERT_FALSE(transient.empty());
        const std::weak_ptr<const void> transientOwner = transient.front().resourceOwner;
        transient.clear();
        EXPECT_FALSE(transientOwner.expired());
        transientEye.x += 1.0f;
        ASSERT_FALSE(prepare(matrix,transientEye,gridColor,planarXY,shaders,targets).empty());
        EXPECT_TRUE(transientOwner.expired());
        draws = originalDraws;
        EXPECT_EQ(render(1),visible) << "Cache replacement must not mutate previously published grid/axis constants";
        if (vulkan) EXPECT_EQ(Render::GetVulkanValidationErrorCountForTesting(),validation);
        return;
    }
    if (planarXY) return;
    // Exercise the same draw through the whole-system preview, including a
    // paused redraw when only the grid visibility changes.
    Editor::VfxSession session; ASSERT_TRUE(session.Rebuild()); session.playing = false;
    Editor::VfxSystemPreview preview;
    struct Drain { Editor::VfxSystemPreview& preview; ~Drain() { preview.Clear(); Render::RenderCommandDispatcher::FlushToDrain(); } } drain{preview};
    Editor::VfxSystemPreviewInput input; input.width = 96; input.height = 96;
    input.camera = cameraView; input.gridEye = camera.Camera().GetPosition();
    input.gridColor = {0.5f,0.5f,0.5f}; input.background = {0,0,0,1};
    input.gridShaders = axes ? nullptr : shaders; input.showGrid = !axes;
    input.axesShaders = axes ? shaders : nullptr; input.showOriginAxis = axes;
    preview.Update(device,session.Program(),session.TakeFrames(),root,input);
    std::shared_ptr<rhi::RHITextureView> shown;
    const auto waitForView = [&](std::shared_ptr<rhi::RHITextureView> previous)
    {
        const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(30);
        std::shared_ptr<rhi::RHITextureView> result;
        while (std::chrono::steady_clock::now() < deadline)
        {
            preview.Update(device,session.Program(),{},root,input); Render::RenderCommandDispatcher::Dispatch();
            result = preview.View(); if (result && result != previous) return result;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return std::shared_ptr<rhi::RHITextureView>{};
    };
    shown = waitForView({}); ASSERT_TRUE(shown) << preview.Status();
    const auto readView = [&](const std::shared_ptr<rhi::RHITextureView>& view)
    {
        std::vector<uint8_t> pixels(96*96*4);
        auto read = device->BeginReadPixels(view->GetTexture(),0,0,96,96,Render::EPixelDataFormat::RGBA,Render::EPixelDataType::UNSIGNED_BYTE,pixels.data());
        EXPECT_TRUE(read.Succeeded()); if (read.completion) EXPECT_TRUE(read.completion->Wait(30000000000ull).Succeeded()); return pixels;
    };
    const auto gridPixels = readView(shown);
    size_t differentBytes = 0, previewLit = 0; int largestDifference = 0;
    for (size_t index = 0; index < gridPixels.size(); ++index)
    {
        differentBytes += gridPixels[index] != visible[index];
        largestDifference = (std::max)(largestDifference,std::abs(static_cast<int>(gridPixels[index])-visible[index]));
        if (index%4 == 0) previewLit += gridPixels[index] || gridPixels[index+1] || gridPixels[index+2];
    }
    if (const char* capture = std::getenv("NLS_VIEWPORT_CAPTURE_DIR"))
    {
        std::filesystem::create_directories(capture);
        for (bool preview : {false,true})
        {
            const auto& pixels = preview ? gridPixels : visible;
            const auto path = std::filesystem::path(capture)/((vulkan ? "vulkan" : "dx12")+std::string(axes ? "-axes" : "")+std::string(preview ? "-preview.ppm" : "-scene.ppm"));
            std::ofstream output(path,std::ios::binary); output << "P6\n96 96\n255\n";
            for (size_t index = 0; index < pixels.size(); index += 4) output.write(reinterpret_cast<const char*>(pixels.data()+index),3);
        }
    }
    EXPECT_EQ(gridPixels,visible) << "different bytes=" << differentBytes << " max difference=" << largestDifference << " preview lit=" << previewLit << " scene lit=" << visiblePixels;
    input.showGrid = false;
    input.showOriginAxis = false;
    const auto hidden = waitForView(shown); ASSERT_TRUE(hidden) << preview.Status();
    const auto hiddenPixels = readView(hidden);
    size_t hiddenCount = 0; for (size_t index = 0; index < hiddenPixels.size(); index += 4) hiddenCount += hiddenPixels[index] || hiddenPixels[index+1] || hiddenPixels[index+2];
    EXPECT_EQ(hiddenCount,0u); EXPECT_EQ(readView(shown),gridPixels);
    if (axes)
    {
        input.showOriginAxis = true;
        auto restored = waitForView(hidden); ASSERT_TRUE(restored) << preview.Status();
        EXPECT_EQ(readView(restored),visible) << "Axes must toggle without the grid or simulation advancing";
        EXPECT_EQ(session.Instance().Age(),0);
        // A later camera publication must neither mutate an earlier draw nor
        // leave a paused preview on the previous camera's axes.
        camera.Camera().SetPosition({12,4,7});
        camera.Camera().SetRotation(Maths::Quaternion::LookAt(Maths::Vector3::Normalize({-12,-4,-7}),Maths::Vector3::Up));
        input.camera = camera.MakeView(96,96); input.gridEye = camera.Camera().GetPosition();
        std::copy(input.camera.viewProjection.begin(),input.camera.viewProjection.end(),std::begin(matrix.data));
        auto moved = renderer.PrepareAxes(device,shaders,targets,matrix,input.gridEye,error); ASSERT_TRUE(moved) << error;
        draws.assign(moved->begin(),moved->end());
        const auto directMoved = render(1);
        const auto previewMoved = waitForView(restored); ASSERT_TRUE(previewMoved) << preview.Status();
        EXPECT_EQ(readView(previewMoved),directMoved); EXPECT_NE(directMoved,visible);
        EXPECT_EQ(readView(shown),visible);
    }
    if (vulkan) EXPECT_EQ(Render::GetVulkanValidationErrorCountForTesting(),validation);
}
}
TEST(EditorGridRenderer, Dx12SharedSceneGridProducesPixelsAndRespectsDepth) { ValidateSharedGrid(false); }
TEST(EditorGridRenderer, Dx12OrthographicXYGridProducesPixelsAndRespectsDepth) { ValidateSharedGrid(false,false,true); }
TEST(EditorGridRenderer, VulkanSharedSceneGridProducesPixelsAndRespectsDepth) { ValidateSharedGrid(true); }
TEST(EditorOriginAxes, Dx12SceneAndPreviewAxesMatchAndRespectDepth) { ValidateSharedGrid(false,true); }
TEST(EditorOriginAxes, VulkanSceneAndPreviewAxesMatchAndRespectDepth) { ValidateSharedGrid(true,true); }
TEST(EditorGridRenderer, Dx12PreparedDrawCacheReusesAndInvalidatesImmutableSnapshots) { ValidateSharedGrid(false,false,false,true); }
TEST(EditorOriginAxes, Dx12PreparedDrawCacheRetainsAllAxesAndEvictsOldSnapshots) { ValidateSharedGrid(false,true,false,true); }
TEST(EditorOriginAxes, SceneAxisGeometryRetainsColorsExtentAndDepthPolicy)
{
    using namespace NLS;
    const Maths::Vector3 eye{2,3,4};
    const auto axes = Editor::BuildEditorOriginAxes(eye,10);
    for (size_t index = 0; index < axes.size(); ++index)
    {
        const auto& line = axes[index];
        EXPECT_EQ(line.type,Render::DebugDrawPrimitiveType::Line);
        EXPECT_EQ(line.options.category,Render::DebugDrawCategory::Grid);
        EXPECT_EQ(line.options.lifetime.mode,Render::DebugDrawLifetimeMode::Persistent);
        EXPECT_EQ(line.options.style.depthMode,Render::DebugDrawDepthMode::DepthTest);
        EXPECT_FLOAT_EQ(line.options.style.lineWidth,1);
        for (size_t component = 0; component < axes.size(); ++component)
        {
            EXPECT_FLOAT_EQ(line.options.style.color[component],component == index ? 1 : 0);
            EXPECT_FLOAT_EQ(line.points[0][component],component == index ? eye[component]-10 : 0);
            EXPECT_FLOAT_EQ(line.points[1][component],component == index ? eye[component]+10 : 0);
        }
    }
}
