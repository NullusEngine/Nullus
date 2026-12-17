#include <gtest/gtest.h>
#include <Engine/ECS/RenderWorld.h>
#include <Engine/SceneSystem/Scene.h>
#include <Engine/Rendering/SceneProxySourceRegistry.h>
#include <Rendering/Context/DriverInternal.h>
#include <Rendering/Context/RhiCommandListExecutor.h>
#include <Rendering/RHI/Backends/RHIDeviceFactory.h>
#include <Rendering/RHI/BindingPointMap.h>
#include <Rendering/ShaderCompiler/ShaderCompiler.h>
#include <Rendering/Entities/Camera.h>
#include <Rendering/Tooling/MaterialVisualEvidence.h>
#include <Math/Transform.h>
#include <filesystem>
#include <cstring>

namespace
{
namespace E=NLS::Engine;
namespace EC = E;
namespace R=NLS::Render;
namespace C = R;
namespace H = R;
class SpriteGpuResources final : public EC::IRenderResourceResolver
{
public:
    std::shared_ptr<const E::SpriteRenderProxy> sprite;
    E::SceneProxyResourceBinding ResolveMesh(const EC::RenderAssetReference&,
                                             const EC::RenderAssetReference&, std::string& error) override
    { error="This GPU fixture provides only Sprite assets"; return {}; }
    std::shared_ptr<const E::SpriteRenderProxy> ResolveSprite(const EC::RenderAssetReference&,
                                                              const EC::RenderAssetReference&, std::string& error) override
    {
        error.clear();
        return sprite;
    }
};
TEST(ECSRenderGpu, NativeSpriteWorldFeedsTheProductionPassAndRetainsAnInFlightFrameAfterDeletion)
{
#if !defined(_WIN32)
    GTEST_SKIP()<<"DX12 acceptance runs on Windows";
#else
    auto& executor=C::RhiCommandListExecutor::Get(); ASSERT_FALSE(executor.IsInitialized());
    executor.Initialize(C::RhiThreadMode::None,{});
    struct Shutdown { C::RhiCommandListExecutor& executor; ~Shutdown(){executor.Shutdown();} } shutdown{executor};
    R::DriverSettings settings;
    settings.graphicsBackend = R::EGraphicsBackend::DX12;
    settings.debugMode = true;
    auto device = R::CreateRhiDevice(settings);
    ASSERT_TRUE(device && device->IsBackendReady());
    executor.SetTargets(C::RhiCommandListExecutor::CreateDeviceTargets(device));
    const auto outputRoot=std::filesystem::path(NLS_BUILD_DIR)/"ecs-render-validation/evidence";
    auto program = std::make_shared<E::SpriteShaderSnapshot>();
    program->identity = 0xEC500001;
    R::ShaderCompiler compiler;
    for (bool pixel:{false,true})
    {
        R::ShaderCompilationInput input;
        input.assetPath=(std::filesystem::path(NLS_ROOT_DIR)/"App/Assets/Engine/Shaders/NullusShaderLibrary/SpriteUnlit.hlsl").string();
        input.stage = pixel ? R::ShaderCompilationStage::Pixel : R::ShaderCompilationStage::Vertex;
        input.options.targetPlatform=R::ShaderTargetPlatform::DXIL;
        input.options.entryPoint=pixel?"SpritePS":"SpriteVS"; input.options.targetProfile=pixel?"ps_6_0":"vs_6_0";
        input.options.artifactDirectory=outputRoot.string();
        const auto compiled=compiler.Compile(input);
        ASSERT_EQ(compiled.status, R::ShaderCompilationStatus::Succeeded) << compiled.diagnostics;
        H::RHIShaderModuleDesc module; module.stage=pixel?H::ShaderStage::Fragment:H::ShaderStage::Vertex;
        module.targetBackend=H::NativeBackendType::DX12; module.entryPoint=input.options.entryPoint;
        module.bytecode=compiled.bytecode; program->shaders.push_back(std::move(module));
    }
    program->materialLayout.entries.push_back({"MaterialProperties",H::BindingType::UniformBuffer,
        H::BindingPointMap::kMaterialDescriptorSet,0,1,H::ShaderStageMask::Fragment,H::BindingPointMap::kMaterialBindingSpace,0});
    E::SpriteShaderSnapshot::Constant constant;
    constant.bytes.resize(16);
    const std::array<float,4> white{1,1,1,1}; std::memcpy(constant.bytes.data(),white.data(),16); program->constants.push_back(constant);
    const std::array<uint8_t,4> texel{255,255,255,255};
    H::RHITextureDesc textureDesc; textureDesc.extent={1,1,1}; textureDesc.format=H::TextureFormat::RGBA8;
    H::RHITextureUploadDesc upload; upload.data=texel.data(); upload.dataSize=4; upload.rowPitch=upload.slicePitch=4; upload.extent=textureDesc.extent;
    auto texture=device->CreateTexture(textureDesc,upload); ASSERT_TRUE(texture);
    H::RHITextureViewDesc viewDesc; viewDesc.format=H::TextureFormat::RGBA8;
    auto artifact=std::make_shared<NLS::Core::SpriteArtifact>();
    artifact->sourceWidth=artifact->sourceHeight=artifact->width=artifact->height=1; artifact->pixelsPerUnit=1;
    artifact->id=NLS::Guid::New().ToString(); artifact->textureAssetId=NLS::Core::AssetId::New(); artifact->textureSubAssetKey="texture:main";
    auto proxy = std::make_shared<E::SpriteRenderProxy>();
    proxy->sprite = artifact;
    proxy->program = program;
    proxy->texture=device->CreateTextureView(texture,viewDesc); ASSERT_TRUE(proxy->texture);
    auto resources=std::make_shared<SpriteGpuResources>(); resources->sprite=proxy;
    E::Scene scene; NLS::ECS::World world; EC::RegisterTransformSystem(world);
    EC::RenderWorld rendering(world,resources); rendering.AttachScene(scene);
    const auto entity=world.CreateEntity(); EC::AddTransform(world,entity);
    EC::SpriteRender data; data.sprite={NLS::Guid::New().ToString(),"sprite:hero"}; data.color={.25f,.5f,.75f,1};
    world.AddComponent<EC::SpriteRender>(entity,data); world.Systems().RunPhase(NLS::ECS::SystemPhase::LateUpdate,{});
    auto snapshot=rendering.Capture(); ASSERT_EQ(snapshot->sprites.size(),1u); EXPECT_TRUE(scene.GetGameObjects().empty());
    E::SceneProxySourceRegistry registry;
    auto extracted=registry.CaptureSprites(scene); ASSERT_EQ(extracted.size(),1u);
    EXPECT_EQ(extracted[0],snapshot->sprites[0]);
    NLS::Maths::Transform cameraTransform;
    R::Camera camera(&cameraTransform);
    camera.SetProjectionMode(R::EProjectionMode::ORTHOGRAPHIC);
    camera.SetSize(1);
    camera.SetPosition({0,0,2}); camera.SetRotation({0,1,0,0}); camera.CacheMatrices(64,64);
    R::FrameDescriptor frame;
    frame.camera = &camera;
    frame.renderWidth = frame.renderHeight = 64;
    const auto frozen = R::FreezeFrameDescriptor(frame);
    auto outputDesc=textureDesc; outputDesc.extent={64,64,1}; outputDesc.usage=H::TextureUsageFlags::ColorAttachment|H::TextureUsageFlags::CopySrc;
    auto output=device->CreateTexture(outputDesc); auto outputView=device->CreateTextureView(output,viewDesc);
    C::RenderScenePackage package; package.renderWidth=package.renderHeight=64;
    package.externalSceneOutputColorView=outputView; package.clearColorValue={0,0,0,1}; package.clearColorBuffer=true;
    auto renderer = std::make_unique<E::SpriteSceneRenderer>();
    std::string error;
    ASSERT_TRUE(renderer->AppendPass(device,package,frozen,extracted,error))<<error;
    ASSERT_FALSE(package.passCommandInputs.empty());
    uint32_t drawCount=0;
    for (const auto& input:package.passCommandInputs) drawCount+=input.drawCount;
    ASSERT_EQ(drawCount,1u);
    // Delete and withdraw the source before recording/submission. The already
    // captured production draw must still retain its geometry/program/texture.
    world.DestroyEntity(entity); rendering.Capture(); rendering.Stop(); resources->sprite.reset();
    proxy.reset(); snapshot.reset(); extracted.clear();
    renderer.reset(); program.reset(); texture.reset(); artifact.reset(); resources.reset();
    EXPECT_TRUE(registry.CaptureSprites(scene).empty());
    auto pool=device->CreateCommandPool(H::QueueType::Graphics,"ECSRenderAcceptance");
    auto commands=pool->CreateCommandBuffer("ECSRenderAcceptance"); commands->Begin();
    for (const auto& input:package.passCommandInputs)
    {
        H::RHIRenderPassDesc pass; pass.renderArea={0,0,64,64};
        H::RHIRenderPassColorAttachmentDesc color; color.view=outputView; color.clearValue={0,0,0,1};
        color.loadOp=input.clearColor?H::LoadOp::Clear:H::LoadOp::Load; pass.colorAttachments={color};
        commands->BeginRenderPass(pass); commands->SetViewport({0,0,64,64,0,1}); commands->SetScissor({0,0,64,64});
        EXPECT_EQ(C::Detail::RecordPreparedDrawCommandsForPass(commands.get(),input),input.drawCount); commands->EndRenderPass();
    }
    commands->End(); auto fence=device->CreateFence("ECSRenderAcceptance"); fence->Reset();
    H::RHISubmitDesc submit; submit.commandBuffers={commands}; submit.signalFence=fence;
    const auto submitted=device->GetQueue(H::QueueType::Graphics)->SubmitChecked(submit); ASSERT_TRUE(submitted.Succeeded())<<submitted.message;
    ASSERT_TRUE(fence->Wait(30000000000ull));
    std::vector<uint8_t> pixels(64*64*4);
    const auto read = device->BeginReadPixels(output, 0, 0, 64, 64, R::EPixelDataFormat::RGBA, R::EPixelDataType::UNSIGNED_BYTE, pixels.data());
    ASSERT_TRUE(read.Succeeded())<<read.message;
    if (read.completion) ASSERT_TRUE(read.completion->Wait(30000000000ull).Succeeded());
    const size_t center=(32*64+32)*4;
    EXPECT_NEAR(pixels[center],64,1); EXPECT_NEAR(pixels[center+1],128,1); EXPECT_NEAR(pixels[center+2],191,1);
    EXPECT_EQ(pixels[0],0); EXPECT_EQ(pixels[1],0); EXPECT_EQ(pixels[2],0);
    ASSERT_TRUE(R::WriteMaterialVisualEvidencePng((outputRoot / "ecs-native-sprite.png").string(),
                                                  pixels.data(),
                                                  64,
                                                  64,
                                                  4,
                                                  256,
                                                  &error))
        << error;
#endif
}
}
