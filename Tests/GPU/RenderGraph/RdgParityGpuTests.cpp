// Real-frame RDG parity probes.
//
// Each probe renders actual frames on a self-created DX12 device and captures
// the parity report the scene renderer emits for them. Synthetic parity unit
// tests (RdgParityCheckTests) cover the comparison logic; these tests exist to
// prove that the real deferred and forward planners produce a topology the RDG
// view agrees with.
//
// Driver/executor lifecycle copies the established GPU fixture shape used by
// SceneViewDrawModeGpuTests: create the device first, suspend the threaded
// workers, attach the device to a driver that never auto-creates one, and
// reinstall the executor targets. Publishing a frame then drains synchronously
// through the ordered FIFO.
#include <gtest/gtest.h>

#include <Engine/Rendering/DeferredSceneRenderer.h>
#include <Engine/Rendering/ForwardSceneRenderer.h>
#include <Engine/SceneSystem/Scene.h>

#include <Components/CameraComponent.h>
#include <Components/SkyBoxComponent.h>
#include <Components/LightComponent.h>
#include <Components/MeshFilter.h>
#include <Components/MeshRenderer.h>

#include <Core/ServiceLocator.h>
#include <Core/ResourceManagement/MeshManager.h>
#include <Core/ResourceManagement/ShaderManager.h>
#include <Core/ResourceManagement/TextureManager.h>

#include <Math/Matrix4.h>
#include <Math/Vector4.h>

#include <Rendering/Context/Driver.h>
#include <Rendering/Context/DriverAccess.h>
#include <Rendering/Context/RenderScenePackage.h>
#include <Rendering/Context/RhiCommandListExecutor.h>
#include <Rendering/FrameGraph/RdgParityCheck.h>
#include <Rendering/Geometry/BoundingSphere.h>
#include <Rendering/Geometry/Vertex.h>
#include <Rendering/RHI/Backends/RHIDeviceFactory.h>
#include <Rendering/RHI/Core/RHIDevice.h>
#include <Rendering/RHI/Core/RHIResource.h>
#include <Rendering/RHI/Core/RHISync.h>
#include <Rendering/Resources/Loaders/ShaderLoader.h>
#include <Rendering/Resources/Loaders/TextureLoader.h>
#include <Rendering/Resources/Texture2D.h>
#include <Rendering/Resources/Material.h>
#include <Rendering/Resources/Mesh.h>
#include <Rendering/Settings/DriverSettings.h>
#include <Rendering/Settings/ELightType.h>

#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace
{
namespace R = NLS::Render;
namespace E = NLS::Engine;
using namespace NLS::Render;

/** Which scene planner a probe exercises. */
enum class EProbePath
{
    Deferred,
    Forward
};

/**
 * Renders two real frames of a one-quad, one-light scene and returns every
 * parity report the planner emitted.
 *
 * Two frames is the minimum that publishes a real package: the first warms lazy
 * pipeline/material state.
 *
 * The probe drawable uses each path's own shading contract. A deferred draw must
 * carry the renderer's G-buffer shader and the standard deferred parameter block
 * (an empty block omits the material CBV and D3D12 then rejects the pipeline).
 * A forward draw uses the ordinary material shader directly.
 */
std::vector<RdgParityReport> RunParityProbe(const EProbePath path)
{
    auto& executor = R::RhiCommandListExecutor::Get();
    executor.Initialize(R::RhiThreadMode::None, {});
    struct ExecutorShutdown
    {
        R::RhiCommandListExecutor& executor;
        ~ExecutorShutdown() { executor.Shutdown(); }
    } executorShutdown{ executor };

    R::DriverSettings settings;
    settings.debugMode = false;
    settings.graphicsBackend = R::EGraphicsBackend::DX12;
    settings.enableExplicitRHI = true;
    auto device = R::CreateRhiDevice(settings);
    if (!device || !device->IsBackendReady())
    {
        std::cout << "[rdg-parity] SKIP: DX12 device is unavailable" << std::endl;
        return {};
    }

    // The driver must not create its own device: the probe owns this one and
    // suspends the workers so publication happens on the caller's thread.
    R::DriverSettings nullSettings;
    nullSettings.graphicsBackend = R::EGraphicsBackend::NONE;
    R::Driver driver(nullSettings);
    R::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    R::DriverTestAccess::SetExplicitDevice(driver, device);
    executor.Initialize(R::RhiThreadMode::None, executor.CreateDeviceTargets(device));
    struct DriverServiceRestore
    {
        ~DriverServiceRestore()
        {
            NLS::Core::ServiceLocator::Remove<R::Driver>();
            NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
            NLS::Core::ServiceLocator::Remove<NLS::Core::ShaderManager>();
            NLS::Core::ServiceLocator::Remove<NLS::Core::TextureManager>();
        }
    } driverServiceRestore;
    // Renderer internals (fullscreen quad, material cache) resolve the driver
    // through the service locator, so it must be published before construction.
    NLS::Core::ServiceLocator::Provide(driver);
    if (R::TryGetLocatedDriver() != &driver)
        return {};

    // A skybox draw needs the mesh and shader managers: SkyBoxComponent resolves
    // both by path, so the probe publishes them like every other GPU fixture.
    NLS::Core::ShaderManager shaders;
    NLS::Core::MeshManager meshes;
    NLS::Core::TextureManager textures;
    NLS::Core::ServiceLocator::Provide(shaders);
    NLS::Core::ServiceLocator::Provide(meshes);
    NLS::Core::ServiceLocator::Provide(textures);
    const auto engineAssets = (std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine").string() + "/";
    shaders.ProvideAssetPaths("", engineAssets);
    meshes.ProvideAssetPaths("", engineAssets);
    textures.ProvideAssetPaths("", engineAssets);

    R::RHITextureDesc colorDesc;
    colorDesc.extent = { 128u, 128u, 1u };
    colorDesc.format = R::TextureFormat::RGBA8;
    colorDesc.usage = R::TextureUsageFlags::ColorAttachment |
        R::TextureUsageFlags::CopySrc |
        R::TextureUsageFlags::Sampled;
    auto color = device->CreateTexture(colorDesc);
    R::RHITextureDesc depthDesc = colorDesc;
    depthDesc.format = R::TextureFormat::Depth24Stencil8;
    depthDesc.usage = R::TextureUsageFlags::DepthStencilAttachment;
    auto depth = device->CreateTexture(depthDesc);
    if (color == nullptr || depth == nullptr)
        return {};

    R::RHITextureViewDesc viewDesc;
    viewDesc.format = colorDesc.format;
    auto colorView = device->CreateTextureView(color, viewDesc);
    viewDesc.format = depthDesc.format;
    auto depthView = device->CreateTextureView(depth, viewDesc);
    if (colorView == nullptr || depthView == nullptr)
        return {};

    std::vector<RdgParityReport> reports;
    auto previous = SetRdgParityObserver(
        [&reports](const RdgParityReport& report) { reports.push_back(report); });
    struct Restore
    {
        RdgParityObserver previous;
        ~Restore() { SetRdgParityObserver(std::move(previous)); }
    } restore{ std::move(previous) };

    // Also install the execution-plan migration seam: it re-derives every compile
    // through RDG at the single chokepoint all CompileAndApply overloads funnel
    // into. A clean report here proves the seam agrees on a real frame, which is
    // the gate for ever letting RDG drive submission.
    std::vector<RdgParityReport> seamReports;
    auto previousSeam = SetRdgExecutionMigrationObserver(
        [&seamReports](const RdgParityReport& report) { seamReports.push_back(report); });
    struct SeamRestore
    {
        RdgMigrationReport previous;
        ~SeamRestore()
        {
            // Authoritative mode must be cleared before the observer, or a later
            // compile could be selected by a provider whose report sink is gone.
            SetRdgExecutionAuthoritative(false);
            SetRdgExecutionMigrationObserver(std::move(previous));
        }
    } seamRestore{ std::move(previousSeam) };

    // The switch under test: RDG now owns the executable pass set. Every real
    // compile must either match the legacy set exactly or throw; a silent pass
    // drop would remove rendering with no visible error.
    SetRdgExecutionAuthoritative(true);

    E::Scene scene;
    auto& cameraObject = scene.CreateGameObject("ParityProbeCamera");
    cameraObject.GetTransform()->SetWorldPosition({ 0.0f, 0.0f, 5.0f });
    if (cameraObject.AddComponent<E::CameraComponent>() == nullptr)
        return {};

    // The frame must contain something to shade; an unlit, lightless scene
    // collapses the plan and would prove far less about parity.
    auto& lightObject = scene.CreateGameObject("ParityProbeLight");
    lightObject.GetTransform()->SetWorldPosition({ 2.0f, 2.0f, 3.0f });
    auto* lightComponent = lightObject.AddComponent<E::LightComponent>();
    if (lightComponent == nullptr)
        return {};
    lightComponent->SetLightType(R::ELightType::POINT);

    const bool deferred = path == EProbePath::Deferred;
    std::unique_ptr<R::Material> probeMaterial;
    std::unique_ptr<R::Mesh> probeMesh;
    std::unique_ptr<R::Texture2D> whiteTexture;
    R::Shader* shader = nullptr;

    // Register the sky cube the engine's SkyBoxComponent expects. The probe
    // exercises the skybox pass because it runs the same per-pass plumbing as
    // the opaque pass but has its own draw queue and depth policy.
    std::vector<R::Vertex> skyVertices(3);
    skyVertices[0].position[0] = -1.0f;
    skyVertices[0].position[1] = -1.0f;
    skyVertices[1].position[1] = 1.0f;
    skyVertices[2].position[0] = 1.0f;
    skyVertices[2].position[1] = -1.0f;
    auto* skyMesh = meshes.RegisterResource(":Models/SkyCube.obj", new R::Mesh(
        skyVertices, {}, 0u, R::MeshBufferUploadMode::CpuToGpu, { { 0.0f, 0.0f, 0.0f }, 2.0f }));
    if (skyMesh == nullptr)
        return {};

    {
        if (deferred)
        {
            // A deferred draw must use the renderer's own G-buffer shader; a
            // generic Unlit material cannot build a deferred G-buffer pipeline.
            shader = nullptr; // resolved after the renderer exists, below.
        }
        else
        {
            shader = R::ShaderLoader::CreateBuiltInHlsl(
                R::ShaderLoader::ResolveTrustedBuiltInEngineShaderPath("Unlit.hlsl"));
        }
        if (!deferred)
        {
            if (shader == nullptr)
                return {};
            probeMaterial = std::make_unique<R::Material>(shader);
        }

        std::vector<R::Vertex> vertices(4);
        const float xy[4][2] = { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f } };
        for (size_t index = 0u; index < vertices.size(); ++index)
        {
            vertices[index].position[0] = xy[index][0];
            vertices[index].position[1] = xy[index][1];
            vertices[index].position[2] = 0.0f;
            vertices[index].normals[2] = 1.0f;
            vertices[index].texCoords[0] = (xy[index][0] + 1.0f) * 0.5f;
            vertices[index].texCoords[1] = (xy[index][1] + 1.0f) * 0.5f;
        }
        probeMesh = std::make_unique<R::Mesh>(
            vertices,
            std::vector<uint32_t>{ 0u, 1u, 2u, 0u, 2u, 3u },
            0u,
            R::MeshBufferUploadMode::CpuToGpu,
            R::BoundingSphere{ { 0.0f, 0.0f, 0.0f }, 2.0f });
    }

    std::unique_ptr<E::BaseSceneRenderer> renderer;
    if (deferred)
    {
        auto deferredRenderer = std::make_unique<E::DeferredSceneRenderer>(driver);
        auto* gbufferShader = E::DeferredSceneRendererTestAccess::GetGBufferShader(*deferredRenderer);
        if (gbufferShader == nullptr)
            return {};
        probeMaterial = std::make_unique<R::Material>(gbufferShader);
        whiteTexture.reset(R::TextureLoader::CreatePixel(255, 255, 255, 255));
        if (whiteTexture == nullptr)
            return {};
        for (const char* textureName : { "u_MaskMap", "u_DiffuseMap", "u_OpacityMap", "u_AlbedoMap" })
            probeMaterial->Set<R::Texture2D*>(textureName, whiteTexture.get());
        probeMaterial->SetRawParameter("u_Diffuse", NLS::Maths::Vector4(0.3f, 0.3f, 0.3f, 1));
        probeMaterial->SetRawParameter("u_Albedo", NLS::Maths::Vector4(0.3f, 0.3f, 0.3f, 1));
        renderer = std::move(deferredRenderer);
    }
    else
    {
        renderer = std::make_unique<E::ForwardSceneRenderer>(driver);
    }

    {
        auto& probeObject = scene.CreateGameObject("ParityProbeQuad");
        probeObject.GetTransform()->SetWorldPosition({ 0.0f, 0.0f, 0.0f });
        probeObject.AddComponent<E::MeshFilter>()->SetMesh(probeMesh.get());
        probeObject.AddComponent<E::MeshRenderer>()->FillWithMaterial(*probeMaterial);
    }

    // A real skybox so the skybox pass has a draw queue of its own. Without it
    // the pass is (correctly) dropped before execution and contributes nothing.
    {
        auto& skyObject = scene.CreateGameObject("ParityProbeSkybox");
        if (skyObject.AddComponent<E::SkyBoxComponent>() == nullptr)
            return {};
    }

    NLS::Maths::Transform cameraTransform;
    R::Camera camera(&cameraTransform);
    R::FrameDescriptor frame;
    frame.camera = &camera;
    frame.renderWidth = 128u;
    frame.renderHeight = 128u;
    frame.clearColorOverride = NLS::Maths::Vector4(0, 0, 0, 1);
    frame.outputColorTexture = color;
    frame.outputColorView = colorView;
    frame.outputDepthStencilTexture = depth;
    frame.outputDepthStencilView = depthView;

    for (uint32_t pass = 0u; pass < 2u; ++pass)
    {
        E::BaseSceneRenderer::SceneDescriptor sceneDescriptor{ scene, std::nullopt, nullptr };
        renderer->AddDescriptor(std::move(sceneDescriptor));

        renderer->BeginFrame(frame);
        renderer->DrawFrame();
        renderer->EndFrame();
        if (!R::DriverTestAccess::TryDrainThreadedRendering(driver))
        {
            std::cout << "[rdg-parity] SKIP: threaded rendering did not drain" << std::endl;
            return reports;
        }
        if (R::RhiCommandListExecutor::Get().HasFailed())
        {
            // An authoritative-selection rejection surfaces here: the build
            // callback throws, the frame fails, and the diagnostic carries the
            // reason. That is the fail-closed path working as designed.
            const auto diagnostic = R::RhiCommandListExecutor::Get().GetFailureDiagnostic();
            std::cout << "[rdg-parity] FAIL: RHI failure under authoritative "
                         "selection: " << diagnostic << std::endl;
            return {};
        }
    }

    if (shader != nullptr)
        R::ShaderLoader::Destroy(shader);

    // The seam re-derives every compile through RDG at the chokepoint all
    // CompileAndApply overloads funnel into. Reporting it here is the migration
    // gate: a clean seam report on a real frame is what allows RDG to drive
    // submission next.
    std::cout << "[rdg-seam] reports=" << seamReports.size();
    for (const auto& seamReport : seamReports)
    {
        if (!seamReport.IsClean())
        {
            std::cout << "\n[rdg-seam] MISMATCH: " << seamReport.ToString() << std::endl;
            return {};
        }
    }
    std::cout << " clean" << std::endl;
    if (seamReports.empty())
    {
        std::cout << "[rdg-seam] no compile reached the seam" << std::endl;
    }

    return reports;
}

/**
 * Shared assertions for either planner.
 *
 * `minimumPassCount` encodes how thick the real plan must be. A plan that
 * resolved no passes would satisfy every equality by accident, so the count is
 * pinned from the planner's own contract.
 */
void ExpectCleanParity(
    const std::vector<RdgParityReport>& reports,
    const char* const pathName,
    const uint32_t minimumPassCount)
{
    ASSERT_FALSE(reports.empty())
        << "The " << pathName << " path must emit one parity report per built package";
    const auto& report = reports.back();
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_GE(report.legacyPassCount, minimumPassCount)
        << "The " << pathName << " probe frame must produce a real pass plan, not a collapsed one";
    EXPECT_GT(report.comparedResourceCount, 0u)
        << "The " << pathName << " parity report must have compared real resources; "
           "a zero count means the lifetime check never ran and a clean result is vacuous";
    std::cout << "[rdg-parity][" << pathName << "] " << report.ToString() << std::endl;

    // Every legacy pass is declared with a side effect, so the parity graph
    // keeps all of them alive. A count mismatch therefore means the graph lost
    // or duplicated a pass the frame will actually submit.
    EXPECT_EQ(report.rdgExecutedPassCount, report.legacyPassCount) << report.ToString();
    EXPECT_TRUE(report.IsClean()) << report.ToString();

    for (size_t index = 0u; index < report.legacyPassAccessCounts.size(); ++index)
    {
        EXPECT_GT(report.legacyPassAccessCounts[index], 0u)
            << pathName << " pass '" << report.legacyPassNames[index]
            << "' declares no resource accesses. Memory aliasing can only be "
               "derived from declared accesses, so this pass is invisible to "
               "the alias planner even though the frame runs it.";
    }
}
} // namespace

TEST(RdgParityGpuTests, DeferredFrameTopologyIsDescribedByRdg)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "Requires NLS_ENABLE_TEST_HOOKS for driver test access.";
#else
    const auto reports = RunParityProbe(EProbePath::Deferred);
    // The real deferred plan is a fixed pair: G-buffer, then lighting resolve.
    ExpectCleanParity(reports, "deferred", 2u);
#endif
}

TEST(RdgParityGpuTests, ForwardFrameTopologyIsDescribedByRdg)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "Requires NLS_ENABLE_TEST_HOOKS for driver test access.";
#else
    const auto reports = RunParityProbe(EProbePath::Forward);
    // One opaque quad plus its lighting resolve.
    ExpectCleanParity(reports, "forward", 1u);
#endif
}
