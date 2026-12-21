#include <gtest/gtest.h>
#include "Tests/Support/RenderingThreadTestHelpers.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "Guid.h"
#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/SerializedFile.h"
#include "Core/ServiceLocator.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/MeshManager.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ResourceManagement/TextureManager.h"
#include "Jobs/JobSystem.h"
#include "TaskGraph/TaskGraphSystem.h"
#include "Math/Matrix4.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/RHI/Core/RHIMesh.h"
#include "Rendering/SceneProxySourceRegistry.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/BaseSceneRenderer.h"
#include "Rendering/Data/Frustum.h"
#include "Rendering/Data/DrawableInstanceCount.h"
#include "Rendering/Data/ObjectDataLimits.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/EngineDrawableDescriptor.h"
#include "Rendering/Geometry/Vertex.h"
#include "Rendering/RenderScene.h"
#include "Rendering/SceneObjectIndexAllocator.h"
#include "Rendering/Resources/Loaders/ShaderLoader.h"
#include "Rendering/Resources/Loaders/TextureLoader.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/Resources/IndexedObjectDataShaderSupport.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/SceneHLOD.h"
#include "Rendering/SceneVisibilityPipeline.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"
#include "Rendering/ShaderLab/ShaderLabTypes.h"
#include "Serialize/ObjectReferenceResolver.h"
#include "Serialize/ObjectRef.h"
#include "Components/CameraComponent.h"
#include "Components/LightComponent.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Engine/Assets/ModelPrefabBuilder.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Rendering/Assets/HlodProxyBuilder.h"
#include "Rendering/Assets/HlodProxySchema.h"
#include "ModelData/ImportedScene.h"
#include "Rendering/Assets/SceneImportPipeline.h"
#include "SceneSystem/Scene.h"

namespace
{
    static_assert(std::is_same_v<
        decltype(std::declval<NLS::Render::Material&>().GetShader()),
        NLS::Render::Shader*>);

    class RenderSceneReadyTestTexture final : public NLS::Render::RHITexture
    {
    public:
        RenderSceneReadyTestTexture()
        {
            m_desc.extent = {1u, 1u, 1u};
            m_desc.dimension = NLS::Render::TextureDimension::Texture2D;
            m_desc.format = NLS::Render::TextureFormat::RGBA8;
            m_desc.debugName = "RenderSceneReadyTestTexture";
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHITextureDesc& GetDesc() const override { return m_desc; }
        NLS::Render::ResourceState GetState() const override
        {
            return NLS::Render::ResourceState::Unknown;
        }

    private:
        NLS::Render::RHITextureDesc m_desc {};
    };

    NLS::Render::Texture2D* CreateReadyTestTexture()
    {
        return NLS::Render::Texture2D::WrapExternal(
            std::make_shared<RenderSceneReadyTestTexture>(),
            1u,
            1u).release();
    }

    bool IsDxcUnavailableDiagnosticForTests(const std::string& diagnostics)
    {
        return diagnostics.find("Unable to locate dxc.exe.") != std::string::npos ||
            diagnostics.find("Unable to locate an executable native dxc.") != std::string::npos ||
            diagnostics.find("Failed to spawn shader compiler process (") != std::string::npos ||
            diagnostics.find("[dxc-exit-code] 126") != std::string::npos ||
            diagnostics.find("[dxc-exit-code] 127") != std::string::npos;
    }

    bool IsNativeDxcUnavailableForRenderSceneCacheTests()
    {
        const auto directory = std::filesystem::temp_directory_path() /
            "NullusRenderSceneCacheTests" /
            ("DxcProbe-" + NLS::Guid::New().ToString());
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        if (error)
            return false;

        const auto shaderPath = directory / "NativeDxcProbe.hlsl";
        std::ofstream shaderFile(shaderPath, std::ios::binary | std::ios::trunc);
        if (!shaderFile)
            return false;

        shaderFile
            << "struct VSOutput { float4 position : SV_Position; };\n"
            << "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
            << "    VSOutput output;\n"
            << "    output.position = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
            << "    return output;\n"
            << "}\n";
        shaderFile.close();
        if (!shaderFile)
            return false;

        NLS::Render::ShaderCompilationInput input;
        input.assetPath = shaderPath.string();
        input.stage = NLS::Render::ShaderCompilationStage::Vertex;
        input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
        input.options.targetProfile = "vs_6_0";
        input.options.entryPoint = "VSMain";
        input.options.artifactDirectory = (directory / "Artifacts").string();
        input.options.includeDirectories.push_back(directory.string());

        NLS::Render::ShaderCompiler compiler;
        const auto output = compiler.Compile(input);
        std::filesystem::remove_all(directory, error);
        return output.status != NLS::Render::ShaderCompilationStatus::Succeeded &&
            IsDxcUnavailableDiagnosticForTests(output.diagnostics);
    }

    bool NativeDxcUnavailableForTests()
    {
        static const bool unavailable = IsNativeDxcUnavailableForRenderSceneCacheTests();
        return unavailable;
    }

#define NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE()        \
    do                                                                \
    {                                                                 \
        if (NativeDxcUnavailableForTests())                           \
            GTEST_SKIP() << "Native dxc is unavailable in this environment."; \
    } while (false)

    void ClearRenderSceneResourceManagerServicesForTesting()
    {
        NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
        NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
        NLS::Core::ServiceLocator::Remove<NLS::Core::TextureManager>();
        NLS::Core::ServiceLocator::Remove<NLS::Core::ShaderManager>();
        NLS::Core::MeshManager::ProvideAssetPaths({}, {});
        NLS::Core::MaterialManager::ProvideAssetPaths({}, {});
        NLS::Core::TextureManager::ProvideAssetPaths({}, {});
        NLS::Core::ShaderManager::ProvideAssetPaths({}, {});
    }

    class ScopedDriverService final
    {
    public:
        explicit ScopedDriverService(NLS::Render::Driver& driver)
        {
            NLS::Core::ServiceLocator::Provide(driver);
        }

        ~ScopedDriverService()
        {
            NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();
        }

        ScopedDriverService(const ScopedDriverService&) = delete;
        ScopedDriverService& operator=(const ScopedDriverService&) = delete;
    };

    class ScopedRenderSceneCacheJobSystem
    {
    public:
        explicit ScopedRenderSceneCacheJobSystem(const uint32_t workerCount)
        {
            if (NLS::Base::IsJobSystemInitialized())
                return;

            NLS::Base::JobSystemConfig config;
            config.workerCount = workerCount;
            m_ownsRuntime = NLS::Base::TryInitializeJobSystem(config);
        }

        ~ScopedRenderSceneCacheJobSystem()
        {
            if (!m_ownsRuntime)
                return;

            NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
#if defined(NLS_ENABLE_TEST_HOOKS)
            NLS::Base::ResetJobSystemForTesting();
#endif
        }

        bool IsInitialized() const
        {
            return NLS::Base::IsJobSystemInitialized();
        }

    private:
        bool m_ownsRuntime = false;
    };

    class ScopedRenderSceneCacheTaskGraph
    {
    public:
        explicit ScopedRenderSceneCacheTaskGraph(const uint32_t workerCount)
        {
#if defined(NLS_ENABLE_TEST_HOOKS)
            NLS::Base::ResetGlobalTaskGraphForTesting();
#endif
            NLS::Base::TaskGraphConfig config;
            config.workerCount = workerCount;
            config.enableDiagnostics = true;
            m_initialized = NLS::Base::InitializeGlobalTaskGraph(config);
        }

        ~ScopedRenderSceneCacheTaskGraph()
        {
#if defined(NLS_ENABLE_TEST_HOOKS)
            NLS::Base::ResetGlobalTaskGraphForTesting();
#endif
        }

        bool IsInitialized() const { return m_initialized; }

    private:
        bool m_initialized = false;
    };

    NLS::Render::Driver& EnsureRenderSceneTestDriver()
    {
        ClearRenderSceneResourceManagerServicesForTesting();
        static auto driver = std::make_unique<NLS::Render::Driver>([]()
        {
            NLS::Render::DriverSettings settings;
            settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
            settings.enableExplicitRHI = false;
            return settings;
        }());
        NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(*driver);
        NLS::Core::ServiceLocator::Provide(*driver);
        return *driver;
    }

    NLS::Render::Vertex VertexAt(const float x, const float y, const float z)
    {
        NLS::Render::Vertex vertex{};
        vertex.position[0] = x;
        vertex.position[1] = y;
        vertex.position[2] = z;
        vertex.normals[2] = 1.0f;
        return vertex;
    }

    NLS::Render::Mesh* CreateTriangleMesh(
        const uint32_t materialIndex,
        const NLS::Render::BoundingSphere& boundingSphere)
    {
        return new NLS::Render::Mesh(
            std::vector<NLS::Render::Vertex>{
                VertexAt(-0.5f, -0.5f, 0.0f),
                VertexAt(0.5f, -0.5f, 0.0f),
                VertexAt(0.0f, 0.5f, 0.0f)
            },
            std::vector<uint32_t>{0u, 1u, 2u},
            materialIndex,
            NLS::Render::MeshBufferUploadMode::GpuOnly,
            boundingSphere);
    }

    NLS::Render::Mesh* CreateSingleMesh(const uint32_t materialIndex = 0u)
    {
        return CreateTriangleMesh(materialIndex, {{0.0f, 0.0f, 0.0f}, 1.0f});
    }

    NLS::Render::Mesh* CreateFarMesh()
    {
        return CreateTriangleMesh(0u, {{250.0f, 0.0f, 0.0f}, 1.0f});
    }

    struct RenderableFixture
    {
        NLS::Engine::Scene scene;
        NLS::Render::Shader* shader = nullptr;
        NLS::Render::Material material;
        NLS::Render::Mesh* mesh = nullptr;
        NLS::Engine::MeshFilter* meshFilter = nullptr;
        NLS::Engine::MeshRenderer* meshRenderer = nullptr;

        RenderableFixture()
        {
            EnsureRenderSceneTestDriver();
            shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
            material.SetShader(shader);
            mesh = CreateSingleMesh();
            auto& actor = scene.CreateGameObject("RetainedSceneActor");
            meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
            meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
            meshFilter->SetMesh(mesh);
            meshRenderer->FillWithMaterial(material);
        }

        ~RenderableFixture()
        {
            delete mesh;
            if (shader != nullptr)
                EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
        }
    };

    NLS::Render::Frustum CreateForwardFrustum()
    {
        NLS::Render::Frustum frustum;
        const auto view = NLS::Maths::Matrix4::CreateView(
            0.0f, 0.0f, 0.0f,
            0.0f, 0.0f, -1.0f,
            0.0f, 1.0f, 0.0f);
        const auto projection = NLS::Maths::Matrix4::CreatePerspective(90.0f, 1.0f, 0.1f, 100.0f);
        frustum.CalculateFrustum(projection * view);
        return frustum;
    }

    struct ManyPrimitiveFixture
    {
        NLS::Engine::Scene scene;
        NLS::Render::Shader* shader = nullptr;
        NLS::Render::Material material;
        NLS::Render::Material decalMaterial;
        NLS::Render::Material transparentMaterial;
        std::vector<NLS::Render::Mesh*> meshes;

        explicit ManyPrimitiveFixture(
            const size_t primitiveCount,
            const bool mixSurfaceModes = false)
        {
            EnsureRenderSceneTestDriver();
            shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
            material.SetShader(shader);
            decalMaterial.SetShader(shader);
            decalMaterial.SetSurfaceMode(NLS::Render::MaterialSurfaceMode::Decal);
            transparentMaterial.SetShader(shader);
            transparentMaterial.SetBlendable(true);
            meshes.reserve(primitiveCount);
            std::vector<std::unique_ptr<NLS::Engine::GameObject>> pendingObjects;
            std::vector<NLS::Engine::GameObject*> objects;
            pendingObjects.reserve(primitiveCount);
            objects.reserve(primitiveCount);

            for (size_t index = 0u; index < primitiveCount; ++index)
            {
                auto* mesh = CreateSingleMesh();
                meshes.push_back(mesh);

                auto pendingObject = std::make_unique<NLS::Engine::GameObject>(
                    "VisibilityPrimitive" + std::to_string(index));
                auto& object = *pendingObject;
                auto* meshFilter = object.AddComponent<NLS::Engine::MeshFilter>();
                auto* meshRenderer = object.AddComponent<NLS::Engine::MeshRenderer>();
                meshFilter->SetMesh(mesh);
                meshRenderer->SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
                auto* selectedMaterial = &material;
                if (mixSurfaceModes)
                {
                    if ((index % 4u) == 1u)
                        selectedMaterial = &decalMaterial;
                    else if ((index % 4u) == 2u)
                        selectedMaterial = &transparentMaterial;
                }
                meshRenderer->FillWithMaterial(*selectedMaterial);

                const bool visible = (index % 3u) != 0u;
                object.GetTransform()->SetWorldPosition({
                    visible ? static_cast<float>(index % 7u) * 0.2f - 0.6f : 250.0f,
                    0.0f,
                    visible ? -6.0f - static_cast<float>(index % 5u) : -6.0f
                });
                objects.push_back(pendingObject.get());
                pendingObjects.push_back(std::move(pendingObject));
            }

            // Build the component index once; these tests measure visibility,
            // not repeated scene registration while constructing the fixture.
            EXPECT_TRUE(scene.AddGameObjects(objects));
            for (auto& object : pendingObjects)
                (void)object.release();
        }

        ~ManyPrimitiveFixture()
        {
            for (auto* mesh : meshes)
                delete mesh;

            if (shader != nullptr)
                EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
        }
    };

    std::vector<const NLS::Render::Mesh*> ExtractMeshes(
        const NLS::Engine::RenderSceneVisibleQueues& queues)
    {
        std::vector<const NLS::Render::Mesh*> result;
        result.reserve(queues.opaques.size() + queues.decals.size() + queues.transparents.size());

        for (const auto& entry : queues.opaques)
            result.push_back(entry.second.mesh);
        for (const auto& entry : queues.decals)
            result.push_back(entry.second.mesh);
        for (const auto& entry : queues.transparents)
            result.push_back(entry.second.mesh);

        std::sort(result.begin(), result.end());
        return result;
    }

    struct QueueSortFixture
    {
        NLS::Engine::Scene scene;
        NLS::Render::Shader* shader = nullptr;
        NLS::Render::Material opaqueMaterialA;
        NLS::Render::Material opaqueMaterialB;
        NLS::Render::Material decalMaterial;
        NLS::Render::Material transparentMaterial;
        NLS::Render::Mesh* sharedMesh = nullptr;
        NLS::Render::Mesh* otherMesh = nullptr;

        QueueSortFixture()
        {
            EnsureRenderSceneTestDriver();
            shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
            opaqueMaterialA.SetShader(shader);
            opaqueMaterialB.SetShader(shader);
            decalMaterial.SetShader(shader);
            decalMaterial.SetSurfaceMode(NLS::Render::MaterialSurfaceMode::Decal);
            transparentMaterial.SetShader(shader);
            transparentMaterial.SetBlendable(true);
            sharedMesh = CreateSingleMesh();
            otherMesh = CreateSingleMesh();
        }

        ~QueueSortFixture()
        {
            delete sharedMesh;
            delete otherMesh;
            if (shader != nullptr)
                EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
        }

        NLS::Engine::GameObject& AddObject(
            const char* name,
            NLS::Render::Mesh& mesh,
            NLS::Render::Material& material,
            const float distance)
        {
            auto& object = scene.CreateGameObject(name);
            auto* meshFilter = object.AddComponent<NLS::Engine::MeshFilter>();
            auto* meshRenderer = object.AddComponent<NLS::Engine::MeshRenderer>();
            meshFilter->SetMesh(&mesh);
            meshRenderer->FillWithMaterial(material);
            object.GetTransform()->SetWorldPosition({ distance, 0.0f, 0.0f });
            return object;
        }
    };

    uint32_t ResolveVisibleInstanceCount(const NLS::Render::Drawable& drawable)
    {
        return NLS::Render::ResolveDrawableInstanceCount(drawable).count;
    }

    NLS::Engine::RenderSceneVisibleQueues::SceneDrawables ExpandMergedOpaqueForShadowFlagTest(
        const NLS::Engine::RenderSceneVisibleQueues::SceneDrawables::value_type& mergedEntry)
    {
        NLS::Engine::EngineDrawableDescriptor mergedDescriptor;
        EXPECT_TRUE(mergedEntry.second.TryGetDescriptor(mergedDescriptor));

        NLS::Engine::RenderSceneVisibleQueues::SceneDrawables drawables;
        drawables.reserve(mergedDescriptor.instanceModelMatrices.size());
        for (size_t index = 0u; index < mergedDescriptor.instanceModelMatrices.size(); ++index)
        {
            NLS::Render::Drawable drawable;
            drawable.mesh = mergedEntry.second.mesh;
            drawable.material = mergedEntry.second.material;
            drawable.stateMask = mergedEntry.second.stateMask;
            drawable.primitiveMode = mergedEntry.second.primitiveMode;
            drawable.instanceCount = 1u;
            drawable.vertexStart = mergedEntry.second.vertexStart;
            drawable.vertexCount = mergedEntry.second.vertexCount;

            auto descriptor = mergedDescriptor;
            descriptor.modelMatrix = mergedDescriptor.instanceModelMatrices[index];
            descriptor.objectIndex = NLS::Engine::EngineDrawableDescriptor::kInvalidObjectIndex;
            descriptor.objectCount = 1u;
            descriptor.instanceModelMatrices.clear();
            drawable.AddDescriptor(std::move(descriptor));
            drawables.emplace_back(mergedEntry.first + static_cast<float>(index), std::move(drawable));
        }
        return drawables;
    }

#if defined(NLS_ENABLE_TEST_HOOKS)
    class ScopedObjectDataCountLimitOverride final
    {
    public:
        explicit ScopedObjectDataCountLimitOverride(const uint32_t limit)
            : m_previousLimit(NLS::Render::GetObjectDataCountLimitForTesting())
        {
            NLS::Render::SetObjectDataCountLimitForTesting(limit);
        }

        ~ScopedObjectDataCountLimitOverride()
        {
            NLS::Render::SetObjectDataCountLimitForTesting(m_previousLimit);
        }

        ScopedObjectDataCountLimitOverride(const ScopedObjectDataCountLimitOverride&) = delete;
        ScopedObjectDataCountLimitOverride& operator=(const ScopedObjectDataCountLimitOverride&) = delete;

    private:
        uint32_t m_previousLimit = 0u;
    };

    class ScopedObjectDataCountPerDrawLimitOverride final
    {
    public:
        explicit ScopedObjectDataCountPerDrawLimitOverride(const uint32_t limit)
            : m_previousLimit(NLS::Render::GetObjectDataCountPerDrawLimitForTesting())
        {
            NLS::Render::SetObjectDataCountPerDrawLimitForTesting(limit);
        }

        ~ScopedObjectDataCountPerDrawLimitOverride()
        {
            NLS::Render::SetObjectDataCountPerDrawLimitForTesting(m_previousLimit);
        }

        ScopedObjectDataCountPerDrawLimitOverride(const ScopedObjectDataCountPerDrawLimitOverride&) = delete;
        ScopedObjectDataCountPerDrawLimitOverride& operator=(const ScopedObjectDataCountPerDrawLimitOverride&) = delete;

    private:
        uint32_t m_previousLimit = 0u;
    };
#endif

    template <typename T>
    NLS::Engine::ObjectRef<T> MakeRenderSceneObjectRef(
        const NLS::Engine::ObjectIdentifier& identifier)
    {
        return NLS::Engine::ObjectRef<T>(
            NLS::Engine::PersistentManager::Instance().ObjectIdentifierToInstanceID(identifier));
    }

    class ScopedTempDirectory final
    {
    public:
        explicit ScopedTempDirectory(std::filesystem::path path)
            : m_path(std::move(path))
        {
        }

        ~ScopedTempDirectory()
        {
            std::error_code error;
            std::filesystem::remove_all(m_path, error);
        }

        const std::filesystem::path& Path() const
        {
            return m_path;
        }

    private:
        std::filesystem::path m_path;
    };

    class ScopedRenderSceneResourceManagers final
    {
    public:
        ScopedRenderSceneResourceManagers(
            NLS::Core::MeshManager& meshManager,
            NLS::Core::MaterialManager& materialManager,
            NLS::Core::ShaderManager& shaderManager,
            const std::string& projectAssetsRoot,
            const std::string& engineAssetsRoot)
            : m_meshManager(meshManager)
            , m_materialManager(materialManager)
            , m_shaderManager(shaderManager)
        {
            NLS::Core::MeshManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);
            NLS::Core::MaterialManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);
            NLS::Core::ShaderManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);
            NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(m_meshManager);
            NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(m_materialManager);
            NLS::Core::ServiceLocator::Provide<NLS::Core::ShaderManager>(m_shaderManager);
        }

        ~ScopedRenderSceneResourceManagers()
        {
            m_materialManager.UnloadResources();
            m_meshManager.UnloadResources();
            m_shaderManager.UnloadResources();
            NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
            NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
            NLS::Core::ServiceLocator::Remove<NLS::Core::ShaderManager>();
            NLS::Core::MeshManager::ProvideAssetPaths({}, {});
            NLS::Core::MaterialManager::ProvideAssetPaths({}, {});
            NLS::Core::ShaderManager::ProvideAssetPaths({}, {});
        }

        ScopedRenderSceneResourceManagers(const ScopedRenderSceneResourceManagers&) = delete;
        ScopedRenderSceneResourceManagers& operator=(const ScopedRenderSceneResourceManagers&) = delete;

    private:
        NLS::Core::MeshManager& m_meshManager;
        NLS::Core::MaterialManager& m_materialManager;
        NLS::Core::ShaderManager& m_shaderManager;
    };

    class SceneDrawableProbeRenderer final : public NLS::Engine::BaseSceneRenderer
    {
    public:
        explicit SceneDrawableProbeRenderer(NLS::Render::Driver& driver)
            : BaseSceneRenderer(driver)
        {
        }

        AllDrawables CaptureSceneDrawables(const NLS::Render::FrameDescriptor& frameDescriptor)
        {
            m_frameDescriptor = frameDescriptor;
            // ParseScene consumes a frozen descriptor, so the probe freezes the
            // same inputs the production callers do.
            return ParseScene(
                NLS::Render::FreezeFrameDescriptor(frameDescriptor));
        }

        // By value: the getter now returns a copy of a published snapshot, so a
        // reference return here would dangle.
        NLS::Engine::SceneOcclusionFrameInput GetLastHZBFrameInputForTesting() const
        {
            return GetLastHZBOcclusionFrameInput();
        }

        /** Pins the publication accessors used by game-thread readers. */
        std::shared_ptr<const std::vector<NLS::Engine::ScenePickablePrimitiveDrawSource>>
        GetPublishedPickableSourcesForTesting() const
        {
            return GetLastVisiblePickablePrimitiveDrawSources();
        }

        std::shared_ptr<const NLS::Engine::SceneOcclusionPrimitivePacketBuildResult>
        GetPublishedHZBPacketBuildForTesting() const
        {
            return GetLastHZBOcclusionPrimitivePacketBuildResult();
        }
    };

TEST(RenderSceneCacheTests, BaseSceneRendererStoresLargeSceneSettingsOverride)
    {
        NLS::Render::DriverSettings driverSettings;
        driverSettings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
        NLS::Render::Driver driver(driverSettings);
        ScopedDriverService driverService(driver);
        SceneDrawableProbeRenderer renderer(driver);

        auto settings = NLS::Engine::LargeSceneSettings::Defaults();
        settings.enableSpatialIndex = false;
        settings.enableParallelVisibility = false;
        settings.enableLOD = false;
        settings.enableHLOD = true;
        settings.enableHZBOcclusion = true;
        settings.maxVisibilityJobs = 3u;
        settings.parallelVisibilityPrimitiveThreshold = 4096u;
        settings.parallelVisibilityPrimitivesPerTask = 256u;
        settings.staticRebuildDirtyRatio = 0.45;
        settings.staticRebuildBudgetUs = 500u;
        settings.streamingCpuBudgetUs = 2500u;
        settings.streamingGpuUploadBudgetBytes = 6ull * 1024ull * 1024ull;
        settings.streamingIoBudgetBytes = 12ull * 1024ull * 1024ull;
        settings.streamingCpuMemoryBudgetBytes = 384ull * 1024ull * 1024ull;
        settings.streamingGpuMemoryBudgetBytes = 768ull * 1024ull * 1024ull;
        settings.maxOcclusionHistoryAge = 4u;

        renderer.SetLargeSceneSettings(settings);
        const auto& stored = renderer.GetLargeSceneSettings();

        EXPECT_FALSE(stored.enableSpatialIndex);
        EXPECT_FALSE(stored.enableParallelVisibility);
        EXPECT_FALSE(stored.enableLOD);
        EXPECT_TRUE(stored.enableHLOD);
        EXPECT_TRUE(stored.enableHZBOcclusion);
        EXPECT_EQ(stored.maxVisibilityJobs, 3u);
        EXPECT_EQ(stored.parallelVisibilityPrimitiveThreshold, 4096u);
        EXPECT_EQ(stored.parallelVisibilityPrimitivesPerTask, 256u);
        EXPECT_DOUBLE_EQ(stored.staticRebuildDirtyRatio, 0.45);
        EXPECT_EQ(stored.staticRebuildBudgetUs, 500u);
        EXPECT_EQ(stored.streamingCpuBudgetUs, 2500u);
        EXPECT_EQ(stored.streamingGpuUploadBudgetBytes, 6ull * 1024ull * 1024ull);
        EXPECT_EQ(stored.streamingIoBudgetBytes, 12ull * 1024ull * 1024ull);
        EXPECT_EQ(stored.streamingCpuMemoryBudgetBytes, 384ull * 1024ull * 1024ull);
        EXPECT_EQ(stored.streamingGpuMemoryBudgetBytes, 768ull * 1024ull * 1024ull);
        EXPECT_EQ(stored.maxOcclusionHistoryAge, 4u);
    }

    void WriteCubeMeshArtifact(const std::filesystem::path& artifactPath)
    {
        std::filesystem::create_directories(artifactPath.parent_path());

        NLS::Render::MeshArtifactData artifact;
        artifact.vertices = {
            VertexAt(-0.5f, -0.5f, 0.0f),
            VertexAt(0.5f, -0.5f, 0.0f),
            VertexAt(0.0f, 0.5f, 0.0f)
        };
        artifact.indices = {0u, 1u, 2u};

        const auto bytes = NLS::Render::SerializeMeshArtifact(artifact);
        std::ofstream output(artifactPath, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    void WriteTwoLevelMeshArtifact(const std::filesystem::path& artifactPath)
    {
        NLS::Render::MeshArtifactBundle bundle;
        bundle.lodResources.resize(2u);
        bundle.lodResources[0].screenSize = 1.0f;
        bundle.lodResources[0].mesh.vertices = {
            VertexAt(-1.0f, -1.0f, 0.0f), VertexAt(1.0f, -1.0f, 0.0f),
            VertexAt(1.0f, 1.0f, 0.0f), VertexAt(-1.0f, 1.0f, 0.0f)};
        bundle.lodResources[0].mesh.indices = {0u, 1u, 2u, 0u, 2u, 3u};
        bundle.lodResources[0].mesh.boundingSphere = {{0.0f, 0.0f, 0.0f}, 1.0f};
        bundle.lodResources[0].mesh.hasBoundingSphere = true;
        bundle.lodResources[1].screenSize = 0.15f;
        bundle.lodResources[1].mesh.vertices = {
            VertexAt(-1.0f, -1.0f, 0.0f), VertexAt(1.0f, -1.0f, 0.0f),
            VertexAt(0.0f, 1.0f, 0.0f)};
        bundle.lodResources[1].mesh.indices = {0u, 1u, 2u};
        bundle.lodResources[1].mesh.boundingSphere = {{0.0f, 0.0f, 0.0f}, 1.0f};
        bundle.lodResources[1].mesh.hasBoundingSphere = true;
        std::filesystem::create_directories(artifactPath.parent_path());
        const auto bytes = NLS::Render::SerializeMeshArtifactBundle(bundle);
        std::ofstream output(artifactPath, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    std::filesystem::path BuiltinMeshArtifactPath(
        const std::filesystem::path& engineAssetsRoot,
        const std::string& virtualSourcePath)
    {
        const auto fileName = NLS::Core::BuildArtifactStorageFileName(
            "BuiltinMeshArtifact:" + virtualSourcePath,
            32u);
        return engineAssetsRoot / "Library" / "BuiltinArtifacts" / "Models" / fileName;
    }

    void RegisterCubeTestMesh(NLS::Core::MeshManager& meshManager)
    {
        NLS::Render::MeshArtifactData mesh;
        mesh.vertices = {
            VertexAt(-0.5f, -0.5f, 0.0f),
            VertexAt(0.5f, -0.5f, 0.0f),
            VertexAt(0.0f, 0.5f, 0.0f)};
        mesh.indices = {0u, 1u, 2u};

        NLS::Render::MeshArtifactBundle artifact;
        artifact.lodResources.push_back({std::move(mesh), 1.0f});
        auto resource = NLS::Render::Mesh::CreateFromArtifact(artifact);
        ASSERT_NE(resource, nullptr);
        meshManager.RegisterResource("builtin:Primitive/Cube", resource.release());
    }

    void WriteBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
    {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    void WriteMaterialArtifact(const std::filesystem::path& artifactPath)
    {
        NLS::Core::SerializedFileMetadata metadata;
        metadata.artifactType = NLS::Core::ArtifactType::Material;
        metadata.schemaName = "material";
        metadata.schemaVersion = 1u;

        const std::string payload =
            "shaderLabMaterialVersion=1\n"
            "shader=?\n"
            "surfaceMode=Opaque\n"
            "alphaMode=Opaque\n"
            "doubleSided=false\n"
            "depthWrite=true\n";
        const std::vector<uint8_t> bytes(payload.begin(), payload.end());
        WriteBytes(artifactPath, NLS::Core::WriteSerializedFile(std::move(metadata), bytes));
    }

    void WriteTextureArtifact(const std::filesystem::path& artifactPath)
    {
        NLS::Render::TextureArtifactData texture;
        texture.width = 1u;
        texture.height = 1u;
        texture.format = NLS::Render::TextureFormat::RGBA8;
        texture.colorSpace = NLS::Render::TextureArtifactColorSpace::Srgb;
        texture.mips.push_back({0u, 1u, 1u, 4u, 4u, {255u, 255u, 255u, 255u}});

        WriteBytes(artifactPath, NLS::Render::SerializeTextureArtifact(texture));
    }

    std::filesystem::path ContentAddressedArtifactPath(
        const std::filesystem::path& root,
        const std::string& key)
    {
        const auto fileName = NLS::Core::BuildArtifactStorageFileName(key);
        return root / "Library" / "Artifacts" / NLS::Core::BuildArtifactStorageRelativePath(fileName);
    }

	void RegisterImportedShaderLabArtifact(
		const std::filesystem::path& projectRoot,
		NLS::Core::ShaderManager& shaderManager,
		const std::string& sourcePath,
		const std::string& subAssetKey,
		const std::string& fileName)
	{
		NLS::Render::ShaderArtifact artifact;
		artifact.sourcePath = sourcePath;
		artifact.subAssetKey = subAssetKey;
		if (subAssetKey.find("ForwardPreview") != std::string::npos)
			artifact.shaderLabLightMode = "ForwardPreview";
		else if (subAssetKey.find("Picking") != std::string::npos)
			artifact.shaderLabLightMode = "Picking";
		else
			artifact.shaderLabLightMode = "Forward";
		artifact.shaderLabPassState = NLS::Render::ShaderLabPassState{};
		artifact.stages.push_back({
            NLS::Render::ShaderCompilationStage::Vertex,
            NLS::Render::ShaderTargetPlatform::DXIL,
            "VSMain",
            "vs_6_0",
            {
                NLS::Render::ShaderCompilationStatus::Succeeded,
                { 0x44u, 0x58u, 0x49u, 0x4cu, 0x56u, 0x53u },
                {},
                {},
                "standard-pbr-forward-vs-cache",
                "StandardPBR.vs.dxil"
            }
        });
        artifact.stages.push_back({
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::ShaderTargetPlatform::DXIL,
            "PSMain",
            "ps_6_0",
            {
                NLS::Render::ShaderCompilationStatus::Succeeded,
                { 0x44u, 0x58u, 0x49u, 0x4cu, 0x50u, 0x53u },
                {},
                {},
                "standard-pbr-forward-ps-cache",
                "StandardPBR.ps.dxil"
            }
        });

        const auto artifactPath =
            projectRoot /
            "Library" /
            "Artifacts" /
            fileName;
        const auto serialized = NLS::Render::SerializeShaderArtifact(artifact);
        ASSERT_FALSE(serialized.empty());
        WriteBytes(artifactPath, serialized);
        ASSERT_TRUE(std::filesystem::is_regular_file(artifactPath)) << artifactPath.string();
        ASSERT_EQ(std::filesystem::file_size(artifactPath), serialized.size()) << artifactPath.string();
        ASSERT_TRUE(NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
                        artifactPath, NLS::Core::ArtifactType::Shader, 1u, 0u, 16u * 1024u)
                        .has_value())
            << artifactPath.string();

        auto* shader = NLS::Render::ShaderLoader::Create(artifactPath.string());
        ASSERT_NE(shader, nullptr);
        shaderManager.RegisterResource(artifactPath.generic_string(), shader);
    }

    void RegisterImportedFallbackShaderArtifact(
        const std::filesystem::path& projectRoot,
        NLS::Core::ShaderManager& shaderManager)
    {
        RegisterImportedShaderLabArtifact(
            projectRoot,
            shaderManager,
            "App/Assets/Engine/Shaders/ShaderLab/StandardPBR.shader",
            "shader:StandardPBR/Forward#0",
            "efb9b670c9b9f8ccf96ba7d887d80c19d3884bf71a87f8c3a02c97c6dc8dd55b");
    }

    void RegisterImportedNonDefaultShaderLabArtifact(
        const std::filesystem::path& projectRoot,
        NLS::Core::ShaderManager& shaderManager)
    {
        RegisterImportedShaderLabArtifact(
            projectRoot,
            shaderManager,
            "Assets/Project/Shaders/OnlyForPicking.shader",
            "shader:OnlyForPicking/Picking#0",
            "3a6a3e42e1d842508a0167200da19f4dce088e622f8346ca6bf5f7b449223bd0");
    }

    void RegisterImportedForwardPreviewShaderLabArtifact(
        const std::filesystem::path& projectRoot,
        NLS::Core::ShaderManager& shaderManager)
    {
        RegisterImportedShaderLabArtifact(
            projectRoot,
            shaderManager,
            "App/Assets/Engine/Shaders/ShaderLab/StandardPBR.shader",
            "shader:StandardPBR/ForwardPreview#1",
            "0a6a3e42e1d842508a0167200da19f4dce088e622f8346ca6bf5f7b449223bd1");
    }

    std::string ContentAddressedArtifactPath(const std::string& hash)
    {
        return (std::filesystem::path("Library") / "Artifacts" / hash.substr(0u, 2u) / hash).generic_string();
    }

    void WriteImportedShaderLabArtifactDatabaseRecord(
        const std::filesystem::path& projectRoot,
        const std::string& sourcePath,
        const std::string& subAssetKey,
        const std::string& artifactHash,
        const std::string& lightMode,
        const std::string& targetPlatform = "editor")
    {
        NLS::Render::ShaderArtifact artifact;
        artifact.dependencySnapshotId = artifactHash;
        artifact.sourcePath = sourcePath;
        artifact.subAssetKey = subAssetKey;
        artifact.shaderLabLightMode = lightMode;
        artifact.shaderLabPassState = NLS::Render::ShaderLabPassState{};
        artifact.stages.push_back({
            NLS::Render::ShaderCompilationStage::Vertex,
            NLS::Render::ShaderTargetPlatform::DXIL,
            "VSMain",
            "vs_6_0",
            {
                NLS::Render::ShaderCompilationStatus::Succeeded,
                { 0x44u, 0x58u, 0x49u, 0x4cu, 0x56u, 0x53u },
                {},
                {},
                "standard-pbr-forward-vs-cache",
                "StandardPBR.vs.dxil"
            }
        });
        artifact.stages.push_back({
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::ShaderTargetPlatform::DXIL,
            "PSMain",
            "ps_6_0",
            {
                NLS::Render::ShaderCompilationStatus::Succeeded,
                { 0x44u, 0x58u, 0x49u, 0x4cu, 0x50u, 0x53u },
                {},
                {},
                "standard-pbr-forward-ps-cache",
                "StandardPBR.ps.dxil"
            }
        });

        const auto artifactPath = ContentAddressedArtifactPath(artifactHash);
        WriteBytes(projectRoot / artifactPath, NLS::Render::SerializeShaderArtifact(artifact));

        const auto sourceAssetId = NLS::Core::AssetId(NLS::Guid::NewDeterministic(sourcePath));
        NLS::Core::ArtifactManifest manifest;
        manifest.sourceAssetId = sourceAssetId;
        manifest.importerId = "ShaderLabImporter";
        manifest.importerVersion = 1u;
        manifest.targetPlatform = targetPlatform;
        manifest.primarySubAssetKey = subAssetKey;
        manifest.subAssets.push_back({
            sourceAssetId,
            subAssetKey,
            NLS::Core::ArtifactType::Shader,
            "ShaderLoader",
            targetPlatform,
            artifactPath,
            artifactHash,
            "StandardPBR Forward"
        });

        NLS::Core::ImportedAssetDB database;
        database.Load(projectRoot / "Library" / "ArtifactDB");
        database.UpsertManifest(
            manifest,
            sourcePath,
            NLS::Core::ArtifactRecordStatus::UpToDate);
        ASSERT_TRUE(database.Save(projectRoot / "Library" / "ArtifactDB"));
    }
}

TEST(RenderSceneCacheTests, StableSceneReusesPersistentPrimitivesAndCachedCommandsAcrossFrames)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;

    auto first = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    const auto firstVisible = renderScene.GatherVisibleCommands({});
    const auto firstOptimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();
    auto second = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    const auto secondVisible = renderScene.GatherVisibleCommands({});
    const auto secondOptimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();

    ASSERT_EQ(renderScene.GetPrimitiveCount(), 1u);
    ASSERT_EQ(firstVisible.opaques.size(), 1u);
    ASSERT_EQ(secondVisible.opaques.size(), 1u);
    EXPECT_EQ(first.addedPrimitiveCount, 1u);
    EXPECT_EQ(first.reusedPrimitiveCount, 0u);
    EXPECT_EQ(first.rebuiltCachedCommandCount, 1u);
    EXPECT_EQ(second.addedPrimitiveCount, 0u);
    EXPECT_EQ(second.reusedPrimitiveCount, 1u);
    EXPECT_EQ(second.rebuiltCachedCommandCount, 0u);
    EXPECT_EQ(renderScene.GetCachedCommandBuildCountForTesting(), 1u);
    EXPECT_EQ(firstOptimizationStats.rawVisibleObjectCount, 1u);
    EXPECT_EQ(firstOptimizationStats.submittedSceneDrawCount, 1u);
    EXPECT_EQ(firstOptimizationStats.cachedCommandRebuildCount, 1u);
    EXPECT_EQ(secondOptimizationStats.rawVisibleObjectCount, 1u);
    EXPECT_EQ(secondOptimizationStats.submittedSceneDrawCount, 1u);
    EXPECT_EQ(secondOptimizationStats.cachedCommandRebuildCount, 0u);
}

TEST(RenderSceneCacheTests, TrustedEditorSceneRevisionSkipsStablePrimitiveScan)
{
    ManyPrimitiveFixture fixture(128u);
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    options.trustSceneRenderContentRevision = true;

    const auto first = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    ASSERT_EQ(first.rebuiltCachedCommandCount, 128u);
    EXPECT_FALSE(first.usedSceneRenderContentRevisionFastPath);

    const auto second = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    EXPECT_TRUE(second.usedSceneRenderContentRevisionFastPath);
    EXPECT_EQ(second.syncTouchedPrimitiveCount, 0u);
    EXPECT_EQ(second.reusedPrimitiveCount, 128u);
    EXPECT_EQ(
        renderScene.GetLastLargeSceneTelemetryForTesting().sceneRenderContentRevisionFastPathCount,
        1u);

    fixture.scene.MarkRenderContentChanged();
    const auto invalidated = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    EXPECT_FALSE(invalidated.usedSceneRenderContentRevisionFastPath);
    EXPECT_EQ(invalidated.syncTouchedPrimitiveCount, 0u);
    EXPECT_EQ(invalidated.syncFullSweepCount, 0u);
    EXPECT_EQ(invalidated.reusedPrimitiveCount, 128u);
    EXPECT_FALSE(invalidated.detectedRenderContentChange);
}

TEST(RenderSceneCacheTests, TrustedEditorSceneRevisionTouchesOnlyMovedPrimitive)
{
    ManyPrimitiveFixture fixture(128u);
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    options.trustSceneRenderContentRevision = true;

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).syncTouchedPrimitiveCount, 128u);
    ASSERT_TRUE(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).usedSceneRenderContentRevisionFastPath);

    auto& objects = fixture.scene.GetGameObjects();
    ASSERT_EQ(objects.size(), 128u);
    ASSERT_NE(objects[73u], nullptr);
    objects[73u]->GetTransform()->TranslateLocal({1.0f, 0.0f, 0.0f});

    const auto moved = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    EXPECT_FALSE(moved.usedSceneRenderContentRevisionFastPath);
    EXPECT_EQ(moved.syncTouchedPrimitiveCount, 1u);
    EXPECT_EQ(moved.syncFullSweepCount, 0u);
    EXPECT_EQ(moved.boundsDirtyPrimitiveCount, 1u);
    EXPECT_EQ(moved.rebuiltCachedCommandCount, 0u);
    EXPECT_TRUE(moved.detectedRenderContentChange);
}

TEST(RenderSceneCacheTests, TrustedEditorSceneRevisionInvalidatesAfterMeshReload)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    options.trustSceneRenderContentRevision = true;

    const auto first = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    ASSERT_EQ(first.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(renderScene.GatherVisibleCommands({}).opaques.size(), 1u);
    EXPECT_EQ(renderScene.GetCachedCommandBuildCountForTesting(), 1u);
    EXPECT_EQ(renderScene.GetOpaqueSortTokenBuildCountForTesting(), 1u);

    const auto stable = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    ASSERT_TRUE(stable.usedSceneRenderContentRevisionFastPath);
    ASSERT_EQ(stable.rebuiltCachedCommandCount, 0u);

    fixture.mesh->Reload(
        {
            VertexAt(-0.75f, -0.5f, 0.0f),
            VertexAt(0.75f, -0.5f, 0.0f),
            VertexAt(0.0f, 0.75f, 0.0f)
        },
        {0u, 1u, 2u},
        0u,
        NLS::Render::MeshBufferUploadMode::GpuOnly,
        {{0.0f, 0.0f, 0.0f}, 2.0f});

    const auto reloaded = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    EXPECT_FALSE(reloaded.usedSceneRenderContentRevisionFastPath);
    EXPECT_EQ(reloaded.syncTouchedPrimitiveCount, 1u);
    EXPECT_EQ(reloaded.rebuiltCachedCommandCount, 1u);
    EXPECT_EQ(reloaded.rebuiltOpaqueSortTokenCount, 1u);
    EXPECT_EQ(renderScene.GetCachedCommandBuildCountForTesting(), 2u);
    EXPECT_EQ(renderScene.GetOpaqueSortTokenBuildCountForTesting(), 2u);

    const auto visible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(visible.opaques.size(), 1u);
    NLS::Engine::EngineDrawableDescriptor descriptor;
    ASSERT_TRUE(visible.opaques.front().second.TryGetDescriptor(descriptor));
    EXPECT_NE(
        descriptor.opaqueSortToken,
        NLS::Engine::EngineDrawableDescriptor::kInvalidOpaqueSortToken);
}

TEST(RenderSceneCacheTests, TrustedEditorSceneRevisionInvalidatesAfterExplicitMaterialStateChange)
{
    QueueSortFixture fixture;
    fixture.AddObject("ExplicitMaterial", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.opaqueMaterialB;
    options.trustSceneRenderContentRevision = true;

    const auto first = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    ASSERT_EQ(first.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).usedSceneRenderContentRevisionFastPath, true);

    fixture.opaqueMaterialA.SetBackfaceCulling(!fixture.opaqueMaterialA.HasBackfaceCulling());
    const auto changed = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);

    EXPECT_FALSE(changed.usedSceneRenderContentRevisionFastPath);
    EXPECT_EQ(changed.syncTouchedPrimitiveCount, 1u);
    EXPECT_EQ(changed.rebuiltCachedCommandCount, 1u);
    EXPECT_EQ(changed.rebuiltOpaqueSortTokenCount, 1u);
    EXPECT_EQ(renderScene.GetCachedCommandBuildCountForTesting(), 2u);
    EXPECT_EQ(renderScene.GetOpaqueSortTokenBuildCountForTesting(), 2u);
}

TEST(RenderSceneCacheTests, TrustedEditorSceneRevisionInvalidatesAfterMaterialUniformReset)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    options.trustSceneRenderContentRevision = true;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);
    ASSERT_TRUE(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).usedSceneRenderContentRevisionFastPath);

    const auto mutationEpoch = NLS::Render::Material::GetGlobalMutationEpoch();
    fixture.material.FillUniform();
    EXPECT_GT(NLS::Render::Material::GetGlobalMutationEpoch(), mutationEpoch);

    const auto changed = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    EXPECT_FALSE(changed.usedSceneRenderContentRevisionFastPath);
    EXPECT_EQ(changed.syncTouchedPrimitiveCount, 1u);
    EXPECT_EQ(changed.rebuiltCachedCommandCount, 1u);
}

TEST(RenderSceneCacheTests, TrustedEditorSceneRevisionIgnoresUnrelatedMaterialMutation)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    options.trustSceneRenderContentRevision = true;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);
    ASSERT_TRUE(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).usedSceneRenderContentRevisionFastPath);

    NLS::Render::Material unrelatedMaterial;
    unrelatedMaterial.FillUniform();

    const auto unchanged = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    EXPECT_TRUE(unchanged.usedSceneRenderContentRevisionFastPath);
    EXPECT_EQ(unchanged.syncTouchedPrimitiveCount, 0u);
}

TEST(RenderSceneCacheTests, MaterialMutationSnapshotReportsChangesSinceEpoch)
{
    NLS::Render::Material material;
    const auto before = NLS::Render::Material::GetGlobalMutationEpoch();
    material.FillUniform();

    std::array<NLS::Render::MaterialMutationRecord, 8u> mutations;
    size_t mutationCount = 0u;
    ASSERT_TRUE(NLS::Render::Material::GetMutationsSince(
        before,
        mutations.data(),
        mutations.size(),
        mutationCount));
    ASSERT_GT(mutationCount, 0u);
    EXPECT_TRUE(std::any_of(
        mutations.begin(),
        mutations.begin() + static_cast<std::ptrdiff_t>(mutationCount),
        [&material](const auto& mutation)
        {
            return mutation.material == &material &&
                mutation.instanceId == material.GetInstanceId();
        }));
}

TEST(RenderSceneCacheTests, PendingCaptureOwnsMaterialAfterEditorReplacementAndDestruction)
{
    QueueSortFixture fixture;
    auto preview = std::make_unique<NLS::Render::Material>(fixture.shader);
    preview->SetRawParameter("previewValue", 0.25f);
    auto& object = fixture.AddObject("Preview", *fixture.sharedMesh, *preview, 4.0f);
    auto* renderer = object.GetComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(renderer, nullptr);
    NLS::Engine::RenderScene scene;
    auto pending = scene.BeginSynchronize(fixture.scene);
    ASSERT_EQ(pending.proxyBatch.commands.size(), 1u);
    const auto& captured = pending.proxyBatch.commands.front().payload.resources;
    ASSERT_NE(captured.material, preview.get());
    EXPECT_EQ(captured.materialInstanceId, preview->GetInstanceId());
    std::weak_ptr<NLS::Render::Material> lifetime = captured.materialSnapshot;

    preview->SetRawParameter("previewValue", 0.75f);
    preview->SetShader(nullptr);
    renderer->SetMaterialAtIndex(0u, fixture.opaqueMaterialA);
    preview.reset();

    ASSERT_EQ(NLS::Tests::CompleteSceneSynchronizationForTest(scene, std::move(pending)).rebuiltCachedCommandCount, 1u);
    ASSERT_FALSE(lifetime.expired());
    const auto visible = scene.GatherVisibleCommands({});
    ASSERT_EQ(visible.opaques.size(), 1u);
    const auto* material = visible.opaques.front().second.material;
    ASSERT_EQ(material, lifetime.lock().get());
    EXPECT_EQ(material->GetShader(), fixture.shader);
    EXPECT_EQ(material->Get<float>("previewValue"), 0.25f);
}

TEST(RenderSceneCacheTests, PickableSourcesRetainMaterialAfterReplacement)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();
    QueueSortFixture fixture;
    auto& object = fixture.AddObject("Glass", *fixture.sharedMesh, fixture.transparentMaterial, 4.0f);
    NLS::Engine::RenderScene scene;
    NLS::Tests::SynchronizeSceneForTest(scene, fixture.scene);
    const auto sources = scene.CreatePickablePrimitiveDrawSourcesForHandles(scene.GetLivePrimitiveHandles());
    ASSERT_EQ(sources.size(), 1u);
    const std::weak_ptr<NLS::Render::Material> snapshot = fixture.transparentMaterial.CaptureRenderSnapshot();
    ASSERT_EQ(sources.front().material, snapshot.lock().get());

    object.GetComponent<NLS::Engine::MeshRenderer>()->FillWithMaterial(fixture.opaqueMaterialA);
    NLS::Tests::SynchronizeSceneForTest(scene, fixture.scene);
    const auto updated = scene.CreatePickablePrimitiveDrawSourcesForHandles(scene.GetLivePrimitiveHandles());
    ASSERT_EQ(updated.size(), 1u);
    EXPECT_NE(updated.front().material, sources.front().material);
    ASSERT_FALSE(snapshot.expired());
    EXPECT_TRUE(sources.front().material->IsBlendable());
}

TEST(RenderSceneCacheTests, SamplerOnlyEditReplacesSharedSnapshotForNextCapture)
{
    QueueSortFixture fixture;
    auto& source = fixture.opaqueMaterialA;
    fixture.AddObject("First", *fixture.sharedMesh, source, 4.0f);
    fixture.AddObject("Second", *fixture.otherMesh, source, 8.0f);
    NLS::Engine::RenderScene scene;
    NLS::Engine::RenderSceneSyncOptions options;
    options.trustSceneRenderContentRevision = true;
    auto pending = scene.BeginSynchronize(fixture.scene, options);
    ASSERT_EQ(pending.proxyBatch.commands.size(), 2u);
    const auto original = pending.proxyBatch.commands.front().payload.resources.materialSnapshot;
    ASSERT_NE(original, nullptr);
    EXPECT_EQ(original, pending.proxyBatch.commands.back().payload.resources.materialSnapshot);
    NLS::Tests::CompleteSceneSynchronizationForTest(scene, std::move(pending), options);

    NLS::Render::SamplerDesc sampler;
    sampler.minFilter = NLS::Render::TextureFilter::Nearest;
    source.SetSamplerOverride("sampler_BaseMap", sampler);
    auto changed = scene.BeginSynchronize(fixture.scene, options);
    ASSERT_EQ(changed.proxyBatch.commands.size(), 2u);
    const auto updated = changed.proxyBatch.commands.front().payload.resources.materialSnapshot;
    ASSERT_NE(updated, nullptr);
    EXPECT_NE(updated, original);
    EXPECT_EQ(original->GetSamplerOverride("sampler_BaseMap"), nullptr);
    ASSERT_NE(updated->GetSamplerOverride("sampler_BaseMap"), nullptr);
    EXPECT_EQ(updated->GetSamplerOverride("sampler_BaseMap")->minFilter, sampler.minFilter);
    EXPECT_EQ(NLS::Tests::CompleteSceneSynchronizationForTest(scene, std::move(changed), options).rebuiltCachedCommandCount, 2u);
}

TEST(RenderSceneCacheTests, TrustedEditorSceneRevisionRejectsDestroyedReplacedMaterialBeforeDereference)
{
    QueueSortFixture fixture;
    auto previewMaterial = std::make_unique<NLS::Render::Material>();
    previewMaterial->SetShader(fixture.shader);
    auto& object = fixture.AddObject("PreviewMaterial", *fixture.sharedMesh, *previewMaterial, 4.0f);
    auto* meshRenderer = object.GetComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshRenderer, nullptr);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.opaqueMaterialB;
    options.trustSceneRenderContentRevision = true;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);
    ASSERT_TRUE(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).usedSceneRenderContentRevisionFastPath);

    meshRenderer->SetMaterialAtIndex(0u, fixture.opaqueMaterialA);
    previewMaterial.reset();
    const auto changed = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);

    EXPECT_FALSE(changed.usedSceneRenderContentRevisionFastPath);
    EXPECT_EQ(changed.rebuiltCachedCommandCount, 1u);
    const auto visible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.material, fixture.opaqueMaterialA.CaptureRenderSnapshot().get());
}

TEST(RenderSceneCacheTests, TrustedEditorSceneRevisionDetectsExplicitMaterialBecomingValid)
{
    QueueSortFixture fixture;
    NLS::Render::Material explicitMaterial;
    fixture.AddObject("PendingExplicitMaterial", *fixture.sharedMesh, explicitMaterial, 4.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.opaqueMaterialB;
    options.trustSceneRenderContentRevision = true;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);
    ASSERT_TRUE(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).usedSceneRenderContentRevisionFastPath);

    explicitMaterial.SetShader(fixture.shader);
    const auto changed = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);

    EXPECT_FALSE(changed.usedSceneRenderContentRevisionFastPath);
    EXPECT_EQ(changed.rebuiltCachedCommandCount, 1u);
    const auto visible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.material, explicitMaterial.CaptureRenderSnapshot().get());
}

TEST(RenderSceneCacheTests, TrustedEditorSceneRevisionTracksMeshWithoutValidCachedCommand)
{
    EnsureRenderSceneTestDriver();
    NLS::Engine::Scene scene;
    NLS::Render::Material invalidMaterial;
    auto* mesh = CreateSingleMesh();
    auto& actor = scene.CreateGameObject("InvalidCommandMesh");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    meshFilter->SetMesh(mesh);
    meshRenderer->FillWithMaterial(invalidMaterial);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions options;
    options.trustSceneRenderContentRevision = true;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, options).rebuiltCachedCommandCount, 0u);
    ASSERT_TRUE(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, options).usedSceneRenderContentRevisionFastPath);

    mesh->Reload(
        {
            VertexAt(-1.0f, -1.0f, 0.0f),
            VertexAt(1.0f, -1.0f, 0.0f),
            VertexAt(0.0f, 1.0f, 0.0f)
        },
        {0u, 1u, 2u},
        0u,
        NLS::Render::MeshBufferUploadMode::GpuOnly,
        {{0.0f, 0.0f, 0.0f}, 3.0f});
    const auto changed = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, options);

    EXPECT_FALSE(changed.usedSceneRenderContentRevisionFastPath);
    EXPECT_EQ(changed.syncTouchedPrimitiveCount, 1u);
    const auto snapshot = renderScene.CreatePrimitiveSnapshotForHandles(
        renderScene.GetLivePrimitiveHandles(),
        {});
    ASSERT_EQ(snapshot.primitiveRecords.size(), 1u);
    EXPECT_FLOAT_EQ(snapshot.primitiveRecords.front().modelBoundingSphere.radius, 3.0f);
    delete mesh;
}

TEST(RenderSceneCacheTests, TrustedSceneRevisionFastPathTracksChangesWhilePlaying)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    options.trustSceneRenderContentRevision = true;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);

	fixture.scene.Play();
	const auto firstPlaying = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
	EXPECT_FALSE(firstPlaying.usedSceneRenderContentRevisionFastPath);
	EXPECT_TRUE(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).usedSceneRenderContentRevisionFastPath);

	auto* transform = fixture.meshRenderer->gameobject()->GetTransform();
	ASSERT_NE(transform, nullptr);
	transform->TranslateLocal({ 1.0f, 0.0f, 0.0f });

	const auto playing = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
	EXPECT_FALSE(playing.usedSceneRenderContentRevisionFastPath);
	EXPECT_EQ(playing.syncTouchedPrimitiveCount, 1u);
    EXPECT_TRUE(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).usedSceneRenderContentRevisionFastPath);
}

TEST(RenderSceneCacheTests, RenderComponentChangesAdvanceSceneRevision)
{
    NLS::Engine::Scene scene;
    auto& cameraObject = scene.CreateGameObject("Camera");
    auto* camera = cameraObject.AddComponent<NLS::Engine::CameraComponent>();
    ASSERT_NE(camera, nullptr);

    const auto afterCameraAdded = scene.GetRenderContentRevision();
    camera->SetFov(camera->GetFov() + 1.0f);
    EXPECT_GT(scene.GetRenderContentRevision(), afterCameraAdded);

    auto& lightObject = scene.CreateGameObject("Light");
    auto* light = lightObject.AddComponent<NLS::Engine::LightComponent>();
    ASSERT_NE(light, nullptr);

    const auto afterLightAdded = scene.GetRenderContentRevision();
    light->SetIntensity(light->GetIntensity() + 1.0f);
    EXPECT_GT(scene.GetRenderContentRevision(), afterLightAdded);

    const auto afterComponentRemoval = scene.GetRenderContentRevision();
    ASSERT_TRUE(lightObject.RemoveComponent(light));
    EXPECT_GT(scene.GetRenderContentRevision(), afterComponentRemoval);
}

TEST(RenderSceneCacheTests, MutableTransformAccessUpdatesPrimitiveWorldMatrixWithoutCommandRebuild)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).reusedPrimitiveCount, 1u);
    auto beforeMove = renderScene.CreatePrimitiveSnapshotForHandles(
        renderScene.GetLivePrimitiveHandles(),
        {});
    ASSERT_EQ(beforeMove.primitiveRecords.size(), 1u);

    auto* owner = fixture.meshRenderer->gameobject();
    ASSERT_NE(owner, nullptr);
    owner->GetTransform()->TranslateLocal({1.0f, 0.0f, 0.0f});

    const auto moved = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    auto afterMove = renderScene.CreatePrimitiveSnapshotForHandles(
        renderScene.GetLivePrimitiveHandles(),
        {});
    ASSERT_EQ(afterMove.primitiveRecords.size(), 1u);

    EXPECT_EQ(moved.syncTouchedPrimitiveCount, 1u);
    EXPECT_EQ(moved.reusedPrimitiveCount, 1u);
    EXPECT_EQ(moved.rebuiltCachedCommandCount, 0u);
    EXPECT_FALSE(NLS::Maths::Matrix4::AreEquals(
        beforeMove.primitiveRecords.front().worldMatrix,
        afterMove.primitiveRecords.front().worldMatrix));
    EXPECT_TRUE(NLS::Maths::Matrix4::AreEquals(
        owner->GetTransform()->GetWorldMatrix(),
        afterMove.primitiveRecords.front().worldMatrix));
    EXPECT_EQ(renderScene.GatherVisibleCommands({}).opaques.size(), 1u);
}

TEST(RenderSceneCacheTests, SceneSwitchInvalidatesObjectDataWhenProxySlotsAndTransformRevisionsMatch)
{
    RenderableFixture edit;
    edit.meshRenderer->gameobject()->GetTransform()->SetLocalPosition({2.0f, 0.0f, 0.0f});
    NLS::Engine::Scene play;
    auto& actor = play.CreateGameObject("Play Actor");
    actor.AddComponent<NLS::Engine::MeshFilter>()->SetMesh(edit.mesh);
    actor.AddComponent<NLS::Engine::MeshRenderer>()->FillWithMaterial(edit.material);
    actor.GetTransform()->SetLocalPosition({-3.0f, 0.0f, 0.0f});

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &edit.material;
    const auto capture = [&](NLS::Engine::Scene& scene, NLS::Engine::EngineDrawableDescriptor& descriptor)
    {
        NLS::Tests::SynchronizeSceneForTest(renderScene, scene, options);
        const auto visible = renderScene.GatherVisibleCommands({});
        if (visible.opaques.size() != 1u || !visible.opaques.front().second.TryGetDescriptor(descriptor))
            return false;
        return descriptor.HasCompleteTrustedSingleObjectDataRevision();
    };

    NLS::Engine::EngineDrawableDescriptor before;
    NLS::Engine::EngineDrawableDescriptor during;
    NLS::Engine::EngineDrawableDescriptor after;
    ASSERT_TRUE(capture(edit.scene, before));
    ASSERT_TRUE(capture(play, during));
    ASSERT_EQ(before.objectIndex, during.objectIndex);
    ASSERT_EQ(before.transformRevision, during.transformRevision);
    ASSERT_FALSE(NLS::Maths::Matrix4::AreEquals(before.modelMatrix, during.modelMatrix));
    EXPECT_NE(before.stableSceneIdentity, during.stableSceneIdentity);

    ASSERT_TRUE(capture(edit.scene, after));
    EXPECT_NE(during.stableSceneIdentity, after.stableSceneIdentity);
    EXPECT_TRUE(NLS::Maths::Matrix4::AreEquals(before.modelMatrix, after.modelMatrix));
}

TEST(RenderSceneCacheTests, ParentMotionAdvancesChildTrustedTransformRevisionWithoutCommandRebuild)
{
    RenderableFixture fixture;
    auto& parent = fixture.scene.CreateGameObject("RetainedSceneParent");
    auto* child = fixture.meshRenderer->gameobject();
    ASSERT_NE(child, nullptr);
    child->SetParent(parent);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);
    const auto initialVisible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(initialVisible.opaques.size(), 1u);
    NLS::Engine::EngineDrawableDescriptor initialDescriptor;
    ASSERT_TRUE(initialVisible.opaques.front().second.TryGetDescriptor(initialDescriptor));
    ASSERT_TRUE(initialDescriptor.hasTrustedStaticDrawRevision);
    ASSERT_NE(initialDescriptor.transformRevision, 0u);
    const auto initialCommandBuildCount = renderScene.GetCachedCommandBuildCountForTesting();

    parent.GetTransform()->TranslateLocal({3.0f, 0.0f, 0.0f});
    const auto moved = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    const auto movedVisible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(movedVisible.opaques.size(), 1u);
    NLS::Engine::EngineDrawableDescriptor movedDescriptor;
    ASSERT_TRUE(movedVisible.opaques.front().second.TryGetDescriptor(movedDescriptor));

    EXPECT_EQ(moved.rebuiltCachedCommandCount, 0u);
    EXPECT_EQ(renderScene.GetCachedCommandBuildCountForTesting(), initialCommandBuildCount);
    EXPECT_EQ(movedDescriptor.stableSceneIdentity, initialDescriptor.stableSceneIdentity);
    EXPECT_GT(movedDescriptor.transformRevision, initialDescriptor.transformRevision);
    EXPECT_FALSE(NLS::Maths::Matrix4::AreEquals(
        initialDescriptor.modelMatrix,
        movedDescriptor.modelMatrix));
    EXPECT_TRUE(NLS::Maths::Matrix4::AreEquals(
        child->GetTransform()->GetWorldMatrix(),
        movedDescriptor.modelMatrix));
}

TEST(RenderSceneCacheTests, MaterialSlotResolutionDropsDestroyedCachedMaterial)
{
    RenderableFixture fixture;
    auto* transientMaterial = new NLS::Render::Material(fixture.shader);
    transientMaterial->path.clear();
    fixture.meshRenderer->FillWithMaterial(*transientMaterial);

    ASSERT_EQ(fixture.meshRenderer->ResolveMaterialAtIndex(0u), transientMaterial);
    delete transientMaterial;

    EXPECT_EQ(fixture.meshRenderer->ResolveMaterialAtIndex(0u), nullptr);
}

TEST(RenderSceneCacheTests, MeshContentRevisionChangeInvalidatesRetainedPrimitive)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;

    const auto first = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    ASSERT_EQ(first.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(renderScene.GatherVisibleCommands({}).opaques.size(), 1u);
    auto firstSnapshot = renderScene.CreatePrimitiveSnapshotForHandles(
        renderScene.GetLastVisiblePrimitiveHandles(),
        {});
    ASSERT_EQ(firstSnapshot.primitiveRecords.size(), 1u);
    EXPECT_EQ(firstSnapshot.primitiveRecords.front().modelBoundingSphere.radius, 1.0f);

    fixture.mesh->Reload(
        std::vector<NLS::Render::Vertex>{
            VertexAt(-2.0f, -2.0f, 0.0f),
            VertexAt(2.0f, -2.0f, 0.0f),
            VertexAt(0.0f, 2.0f, 0.0f)
        },
        std::vector<uint32_t>{0u, 1u, 2u},
        0u,
        NLS::Render::MeshBufferUploadMode::GpuOnly,
        {{0.0f, 0.0f, 0.0f}, 4.0f});

    const auto changed = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    ASSERT_EQ(renderScene.GatherVisibleCommands({}).opaques.size(), 1u);
    auto changedSnapshot = renderScene.CreatePrimitiveSnapshotForHandles(
        renderScene.GetLastVisiblePrimitiveHandles(),
        {});

    EXPECT_EQ(changed.syncTouchedPrimitiveCount, 1u)
        << "In-place mesh reloads update bounds/material identity without changing MeshFilter revisions.";
    ASSERT_EQ(changedSnapshot.primitiveRecords.size(), 1u);
    EXPECT_EQ(changedSnapshot.primitiveRecords.front().modelBoundingSphere.radius, 4.0f);
}

TEST(RenderSceneCacheTests, TransientPreviewAdditionsShareOneFastAccessRevisionUntilQueried)
{
    NLS::Engine::Scene scene;
    const auto initialRevision = scene.GetFastAccessComponentsRevision();
    auto& cameraObject = scene.CreateEditorTransientGameObject("Camera");
    auto* camera = cameraObject.AddComponent<NLS::Engine::CameraComponent>();
    auto& first = scene.CreateEditorTransientGameObject("First");
    first.AddComponent<NLS::Engine::MeshFilter>();
    auto* renderer = first.AddComponent<NLS::Engine::MeshRenderer>();

    ASSERT_NE(camera, nullptr);
    EXPECT_EQ(scene.FindMainCamera(), camera);
    EXPECT_EQ(scene.GetFastAccessComponentsRevision(), initialRevision + 1u);
    const auto& components = scene.GetFastAccessComponents();
    ASSERT_EQ(components.modelRenderers.size(), 1u);
    EXPECT_EQ(components.modelRenderers.front(), renderer);

    auto& second = scene.CreateEditorTransientGameObject("Second");
    auto* next = second.AddComponent<NLS::Engine::MeshRenderer>();
    EXPECT_EQ(scene.GetFastAccessComponentsRevision(), initialRevision + 2u);
    ASSERT_EQ(components.modelRenderers.size(), 2u);
    EXPECT_EQ(components.modelRenderers.back(), next);
    ASSERT_TRUE(scene.DestroyGameObject(first));
    ASSERT_EQ(scene.GetFastAccessComponents().modelRenderers.size(), 1u);
    EXPECT_EQ(components.modelRenderers.front(), next);
}

TEST(RenderSceneCacheTests, DestroyedGameObjectInvalidatesFastAccessSoRenderSceneDropsPrimitive)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;

    const auto first = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    ASSERT_EQ(first.addedPrimitiveCount, 1u);
    ASSERT_EQ(renderScene.GetPrimitiveCount(), 1u);

    const auto revisionBeforeDestroy = fixture.scene.GetFastAccessComponentsRevision();
    ASSERT_TRUE(fixture.scene.DestroyGameObject(*fixture.meshRenderer->gameobject()));
    const auto revisionAfterDestroy = fixture.scene.GetFastAccessComponentsRevision();

    EXPECT_GT(revisionAfterDestroy, revisionBeforeDestroy)
        << "RenderScene only removes missing MeshRenderers when Scene fast-access membership changes.";
    const auto second = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    EXPECT_EQ(second.removedPrimitiveCount, 1u);
    EXPECT_EQ(renderScene.GetPrimitiveCount(), 0u);
    EXPECT_TRUE(renderScene.GetLastRemovedPrimitiveHandles().size() >= 1u);
}

TEST(RenderSceneCacheTests, DisabledSpatialIndexDoesNotBuildIndexDuringSync)
{
    ManyPrimitiveFixture fixture(128u);
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::LargeSceneSettings largeSceneSettings;
    largeSceneSettings.enableSpatialIndex = false;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    syncOptions.largeSceneSettings = &largeSceneSettings;

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 128u);

    auto frustum = CreateForwardFrustum();
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.frustum = &frustum;
    visibilityOptions.cameraPosition = {};
    visibilityOptions.largeSceneSettings = &largeSceneSettings;
    (void)renderScene.GatherVisibleCommands(visibilityOptions);

    const auto& telemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    EXPECT_EQ(telemetry.staticPrimitiveCount, 0u);
    EXPECT_EQ(telemetry.dynamicPrimitiveCount, 0u);
    EXPECT_EQ(telemetry.unclassifiedPrimitiveCount, 128u);
    EXPECT_EQ(telemetry.staticIndexRebuildCount, 0u);
    EXPECT_EQ(telemetry.staticIndexRefitCount, 0u);
    EXPECT_EQ(telemetry.dynamicIndexUpdateCount, 0u);
}

TEST(RenderSceneCacheTests, SpatialVisibilityFinalizationAvoidsGlobalBitsetsOnRuntimeGather)
{
    ManyPrimitiveFixture fixture(256u);
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 256u);

    auto frustum = CreateForwardFrustum();
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.frustum = &frustum;
    visibilityOptions.cameraPosition = {};
    const auto visible = renderScene.GatherVisibleCommands(visibilityOptions);

    EXPECT_FALSE(visible.opaques.empty());
    const auto& telemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    EXPECT_GT(telemetry.spatialCandidateCount, 0u);
    EXPECT_EQ(telemetry.visibilityBitsetWordCount, 0u);
    EXPECT_GT(telemetry.finalizationTouchedPrimitiveCount, 0u);
	EXPECT_LT(telemetry.finalizationTouchedPrimitiveCount, telemetry.registeredPrimitiveCount);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(RenderSceneCacheTests, FullSceneSnapshotRefreshesVisibilityAndInvalidatesWhenAnOwnerIsDisabled)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;
    auto* actor = fixture.meshRenderer->gameobject();
    actor->GetTransform()->SetWorldPosition({0.0f, 0.0f, -6.0f});
    NLS::Engine::RenderSceneSyncOptions sync;
    sync.defaultMaterial = &fixture.material;
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);

    NLS::Engine::LargeSceneSettings settings;
    settings.enableSpatialIndex = false;
    NLS::Engine::RenderSceneVisibilityOptions view;
    auto frustum = CreateForwardFrustum();
    view.frustum = &frustum;
    view.largeSceneSettings = &settings;
    view.enableCullReasonDebugSnapshot = true;
    ASSERT_EQ(renderScene.GatherVisibleCommands(view).opaques.size(), 1u);
    view.hiddenObjectIds = {actor->GetInstanceID()};
    EXPECT_TRUE(renderScene.GatherVisibleCommands(view).opaques.empty());
    EXPECT_EQ(renderScene.GetSpatialCandidateSnapshotCacheHitCountForTesting(), 1u);
    view.hiddenObjectIds.clear();
    ASSERT_EQ(renderScene.GatherVisibleCommands(view).opaques.size(), 1u);

    actor->SetActive(false);
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    EXPECT_TRUE(renderScene.GatherVisibleCommands(view).opaques.empty());
    EXPECT_EQ(renderScene.GetSpatialCandidateSnapshotCacheHitCountForTesting(), 2u);
}

TEST(RenderSceneCacheTests, SpatialVisibilityReusesCandidateSnapshotAndInvalidatesAfterSceneChange)
{
	RenderableFixture fixture;
	NLS::Engine::RenderScene renderScene;
	fixture.meshRenderer->gameobject()->GetTransform()->SetWorldPosition({ 0.0f, 0.0f, -6.0f });

	NLS::Engine::RenderSceneSyncOptions syncOptions;
	syncOptions.defaultMaterial = &fixture.material;
	ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 1u);

	auto frustum = CreateForwardFrustum();
	NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
	visibilityOptions.frustum = &frustum;
	visibilityOptions.cameraPosition = {};
	ASSERT_EQ(renderScene.GatherVisibleCommands(visibilityOptions).opaques.size(), 1u);
	EXPECT_EQ(renderScene.GetSpatialCandidateSnapshotCacheHitCountForTesting(), 0u);
	ASSERT_EQ(renderScene.GatherVisibleCommands(visibilityOptions).opaques.size(), 1u);
	EXPECT_EQ(renderScene.GetSpatialCandidateSnapshotCacheHitCountForTesting(), 1u);

	fixture.meshRenderer->SetUserMatrixElement(0u, 3u, 7.0f);
	ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).syncTouchedPrimitiveCount, 1u);
	const auto changedVisible = renderScene.GatherVisibleCommands(visibilityOptions);
	ASSERT_EQ(changedVisible.opaques.size(), 1u);
	EXPECT_EQ(renderScene.GetSpatialCandidateSnapshotCacheHitCountForTesting(), 1u);
	const auto* changedDescriptor =
		changedVisible.opaques.front().second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>();
	ASSERT_NE(changedDescriptor, nullptr);
	EXPECT_FLOAT_EQ(changedDescriptor->userMatrix.data[3], 7.0f);

	ASSERT_EQ(renderScene.GatherVisibleCommands(visibilityOptions).opaques.size(), 1u);
	EXPECT_EQ(renderScene.GetSpatialCandidateSnapshotCacheHitCountForTesting(), 2u);
}
#endif

TEST(RenderSceneCacheTests, MaterialStateChangeInvalidatesOnlyAffectedCachedCommand)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);

    fixture.material.SetBlendable(true);
    const auto changed = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);

    EXPECT_EQ(changed.addedPrimitiveCount, 0u);
    EXPECT_EQ(changed.reusedPrimitiveCount, 1u);
    EXPECT_EQ(changed.rebuiltCachedCommandCount, 1u);
    EXPECT_EQ(renderScene.GetCachedCommandBuildCountForTesting(), 2u);
}

TEST(RenderSceneCacheTests, OpaqueVisiblePrimitiveBuildsHZBOcclusionCandidateSource)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    fixture.material.SetBlendable(false);
    fixture.material.SetDepthTest(true);
    fixture.material.SetDepthWriting(true);

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);

    const auto visible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(visible.opaques.size(), 1u);
    ASSERT_EQ(renderScene.GetLastVisiblePrimitiveHandles().size(), 1u);

    const auto snapshot = renderScene.CreatePrimitiveSnapshotForHandles(
        renderScene.GetLastVisiblePrimitiveHandles(),
        {});
    ASSERT_EQ(snapshot.primitiveRecords.size(), 1u);
    EXPECT_TRUE(snapshot.primitiveRecords.front().depthWriteEligibleForOcclusion);

    const auto sources = NLS::Engine::SceneOcclusionSystem::BuildHZBPrimitivePacketSources(
        snapshot,
        renderScene.GetLastVisiblePrimitiveHandles());
    ASSERT_EQ(sources.sources.size(), 1u);
    EXPECT_EQ(sources.sources.front().primitive.handle, renderScene.GetLastVisiblePrimitiveHandles().front());
    EXPECT_EQ(sources.rejectedPrimitiveCount, 0u);
}

TEST(RenderSceneCacheTests, HZBOcclusionCandidateSourceUsesMeshAABBWhenFrustumUsesCustomSphere)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    fixture.material.SetBlendable(false);
    fixture.material.SetDepthTest(true);
    fixture.material.SetDepthWriting(true);
    fixture.meshRenderer->SetFrustumBehaviour(
        NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_CUSTOM);
    fixture.meshRenderer->SetCustomBoundingSphere({ { 0.0f, 0.0f, 0.0f }, 100.0f });

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);

    const auto visible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(visible.opaques.size(), 1u);
    ASSERT_EQ(renderScene.GetLastVisiblePrimitiveHandles().size(), 1u);

    const auto snapshot = renderScene.CreatePrimitiveSnapshotForHandles(
        renderScene.GetLastVisiblePrimitiveHandles(),
        {});
    const auto sources = NLS::Engine::SceneOcclusionSystem::BuildHZBPrimitivePacketSources(
        snapshot,
        renderScene.GetLastVisiblePrimitiveHandles());

    NLS::Engine::SceneOcclusionPrimitivePacketBuildInput buildInput;
    buildInput.viewProjection = NLS::Maths::Matrix4::Identity;
    buildInput.viewportWidth = 100u;
    buildInput.viewportHeight = 100u;
    const auto packets = NLS::Engine::SceneOcclusionSystem::BuildHZBPrimitivePackets(
        buildInput,
        sources.sources);

    ASSERT_EQ(packets.primitivePackets.size(), 1u);
    const auto& packet = packets.primitivePackets.front();
    EXPECT_FLOAT_EQ(packet.screenMinX, 25.0f);
    EXPECT_FLOAT_EQ(packet.screenMaxX, 75.0f);
    EXPECT_FLOAT_EQ(packet.screenMinY, 25.0f);
    EXPECT_FLOAT_EQ(packet.screenMaxY, 75.0f);
}

TEST(RenderSceneCacheTests, GeneratedMaterialStateMaskClearsUnusedBits)
{
    constexpr uint8_t kUsedRenderStateBitsMask = 0x3Fu;
    constexpr uint8_t kUnusedRenderStateBitsMask = static_cast<uint8_t>(~kUsedRenderStateBitsMask);
    NLS::Render::Material material;

    material.SetDepthWriting(true);
    material.SetColorWriting(true);
    material.SetBlendable(true);
    material.SetDepthTest(true);
    material.SetBackfaceCulling(true);
    material.SetFrontfaceCulling(true);

    const auto stateMask = material.GenerateStateMask();

    EXPECT_EQ(stateMask.mask & kUnusedRenderStateBitsMask, 0u);
    EXPECT_EQ(stateMask.mask & kUsedRenderStateBitsMask, kUsedRenderStateBitsMask);
}

TEST(RenderSceneCacheTests, TransformAndUserMatrixUpdateVisibleObjectDescriptorWithoutRebuildingCommand)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).rebuiltCachedCommandCount, 1u);

    fixture.meshRenderer->gameobject()->GetTransform()->SetWorldPosition({3.0f, 4.0f, 5.0f});
    fixture.meshRenderer->SetUserMatrixElement(0u, 3u, 9.0f);
    const auto unchangedCommands = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);
    const auto visible = renderScene.GatherVisibleCommands({});
    const auto optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();

    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(unchangedCommands.rebuiltCachedCommandCount, 0u);

    NLS::Engine::EngineDrawableDescriptor descriptor;
    ASSERT_TRUE(visible.opaques.front().second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(descriptor));
    const auto& expectedWorldMatrix = fixture.meshRenderer->gameobject()->GetTransform()->GetWorldMatrix();
    for (size_t index = 0u; index < 16u; ++index)
        EXPECT_FLOAT_EQ(descriptor.modelMatrix.data[index], expectedWorldMatrix.data[index]);
    EXPECT_FLOAT_EQ(descriptor.userMatrix.data[3], 9.0f);
    EXPECT_EQ(renderScene.GetCachedCommandBuildCountForTesting(), 1u);
    EXPECT_EQ(optimizationStats.rawVisibleObjectCount, 1u);
    EXPECT_EQ(optimizationStats.submittedSceneDrawCount, 1u);
    EXPECT_EQ(optimizationStats.cachedCommandRebuildCount, 0u);
}

TEST(RenderSceneCacheTests, StableReservationsSurviveDynamicRangePlanningAcrossWordBoundaries)
{
    NLS::Engine::SceneObjectIndexAllocator allocator(2u);
    allocator.Reserve(64u);
    allocator.Reserve(137u);
    ASSERT_TRUE(allocator.TryClaim(64u));
    EXPECT_FALSE(allocator.TryClaim(64u));
    EXPECT_FALSE(allocator.TryClaim(65u));

    uint32_t first = 0u;
    ASSERT_TRUE(allocator.TryAllocate(63u, first));
    EXPECT_EQ(first, 0u);
    ASSERT_TRUE(allocator.TryAllocate(3u, first));
    EXPECT_EQ(first, 65u);
    ASSERT_TRUE(allocator.TryAllocate(70u, first));
    EXPECT_EQ(first, 138u);

    allocator.ResetAssignments();
    ASSERT_TRUE(allocator.TryClaim(64u));
    ASSERT_TRUE(allocator.TryAllocate(65u, first));
    EXPECT_EQ(first, 65u);
}
TEST(RenderSceneCacheTests, GatherVisibleCommandsAssignsStablePerFrameObjectIndices)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    ManyPrimitiveFixture fixture(6u);
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 6u);

    const auto firstVisible = renderScene.GatherVisibleCommands({});
    const auto secondVisible = renderScene.GatherVisibleCommands({});

    ASSERT_EQ(firstVisible.opaques.size(), 6u);
    ASSERT_EQ(secondVisible.opaques.size(), firstVisible.opaques.size());

    for (size_t drawIndex = 0u; drawIndex < firstVisible.opaques.size(); ++drawIndex)
    {
        NLS::Engine::EngineDrawableDescriptor firstDescriptor;
        ASSERT_TRUE(firstVisible.opaques[drawIndex].second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(
            firstDescriptor));

        const auto secondEntry = std::find_if(
            secondVisible.opaques.begin(),
            secondVisible.opaques.end(),
            [&firstDescriptor](const auto& entry)
            {
                const auto* descriptor = entry.second.template TryGetDescriptor<
                    NLS::Engine::EngineDrawableDescriptor>();
                return descriptor != nullptr &&
                    descriptor->stableSceneIdentity == firstDescriptor.stableSceneIdentity;
            });
        ASSERT_NE(secondEntry, secondVisible.opaques.end());

        NLS::Engine::EngineDrawableDescriptor secondDescriptor;
        ASSERT_TRUE(secondEntry->second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(
            secondDescriptor));
        EXPECT_TRUE(firstDescriptor.allowsSingleObjectDataReuse);
        EXPECT_TRUE(secondDescriptor.allowsSingleObjectDataReuse);
        EXPECT_LT(firstDescriptor.objectIndex, static_cast<uint32_t>(firstVisible.opaques.size()));
        EXPECT_LT(secondDescriptor.objectIndex, static_cast<uint32_t>(secondVisible.opaques.size()));
        EXPECT_EQ(firstDescriptor.objectIndex, secondDescriptor.objectIndex);
    }
}

TEST(RenderSceneCacheTests, RecapturingSceneReusesProxySlotsWithNewGenerations)
{
    QueueSortFixture fixture;
    fixture.AddObject("First", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("Second", *fixture.otherMesh, fixture.opaqueMaterialB, 8.0f);
    NLS::Engine::Scene empty;
    NLS::Engine::RenderScene scene;
    NLS::Engine::RenderSceneSyncOptions options;

    const auto initial = NLS::Tests::SynchronizeSceneForTest(scene, fixture.scene, options);
    EXPECT_EQ(initial.primitiveSlotReuseCount, 0u);
    const auto previous = scene.GetLastDirtyPrimitiveHandles();
    ASSERT_EQ(previous.size(), 2u);
    EXPECT_EQ(NLS::Tests::SynchronizeSceneForTest(scene, empty, options).removedPrimitiveCount, 2u);

    const auto restored = NLS::Tests::SynchronizeSceneForTest(scene, fixture.scene, options);
    EXPECT_EQ(restored.primitiveSlotReuseCount, 2u);
    const auto& current = scene.GetLastDirtyPrimitiveHandles();
    ASSERT_EQ(current.size(), 2u);
    for (const auto& old : previous)
    {
        EXPECT_FALSE(scene.IsPrimitiveHandleLiveForTesting(old));
        const auto slot = std::find_if(current.begin(), current.end(), [&](const auto& handle)
                                       { return handle.index == old.index; });
        ASSERT_NE(slot, current.end());
        EXPECT_NE(slot->generation, old.generation);
        EXPECT_TRUE(scene.IsPrimitiveHandleLiveForTesting(*slot));
    }
    EXPECT_EQ(scene.GatherVisibleCommands({}).opaques.size(), 2u);
}

TEST(RenderSceneCacheTests, RemovedMeshRendererRemovesPersistentPrimitive)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).addedPrimitiveCount, 1u);

    EXPECT_TRUE(fixture.scene.DestroyGameObject(*fixture.meshRenderer->gameobject()));
    fixture.meshRenderer = nullptr;

    const auto removed = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);

    EXPECT_EQ(removed.removedPrimitiveCount, 1u);
    EXPECT_EQ(renderScene.GetPrimitiveCount(), 0u);
    EXPECT_TRUE(renderScene.GatherVisibleCommands({}).opaques.empty());
}

TEST(RenderSceneCacheTests, MarkedDestroyedMeshRendererRemovesPersistentPrimitiveBeforeGarbageCollection)
{
    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions options;
    options.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options).addedPrimitiveCount, 1u);

    fixture.meshRenderer->gameobject()->MarkAsDestroy();

    const auto removed = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, options);

    EXPECT_EQ(removed.removedPrimitiveCount, 1u);
    EXPECT_EQ(renderScene.GetPrimitiveCount(), 0u);
    EXPECT_TRUE(renderScene.GatherVisibleCommands({}).opaques.empty());
}

TEST(RenderSceneCacheTests, SynchronizeRetriesDeferredMeshAndMaterialReferencesAfterResourceRegistration)
{
    using namespace NLS::Engine;

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    const auto meshGuid = NLS::Guid::Parse("11111111-2222-4333-8444-555555555555");
    const auto materialGuid = NLS::Guid::Parse("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee");
    const auto meshPath = std::string("Library/Artifacts/Hero/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    const auto materialPath = std::string("Library/Artifacts/Hero/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    const auto meshReference = ObjectIdentifier::Asset(
        AssetId(meshGuid),
        MakeLocalIdentifierInFile(meshGuid, "mesh:body"),
        meshPath);
    const auto materialReference = ObjectIdentifier::Asset(
        AssetId(materialGuid),
        MakeLocalIdentifierInFile(materialGuid, "material:body"),
        materialPath);

    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("Deferred");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMeshReference(MakeRenderSceneObjectRef<NLS::Render::Mesh>(meshReference));
    meshRenderer->SetMaterialReferences({
        MakeRenderSceneObjectRef<NLS::Render::Material>(materialReference)
    });

    NLS::Render::Material defaultMaterial;
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    EXPECT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 0u);
    EXPECT_EQ(meshFilter->ResolveMesh(), nullptr);

    auto* mesh = CreateSingleMesh();
    ASSERT_NE(mesh, nullptr);
    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    auto* material = new NLS::Render::Material();
    material->SetShader(shader);
    const_cast<std::string&>(material->path) = materialPath;
    meshManager.RegisterResource(meshPath, mesh);
    materialManager.RegisterResource(materialPath, material);

    const auto retried = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);

    EXPECT_EQ(retried.rebuiltCachedCommandCount, 1u);
    EXPECT_EQ(meshFilter->ResolveMesh(), mesh);
    EXPECT_EQ(meshFilter->GetMeshReference().Get(), mesh);
    EXPECT_EQ(meshRenderer->GetMaterials()[0], material);
    EXPECT_EQ(meshRenderer->GetMaterialReferences()[0].Get(), material);

    materialManager.UnloadResources();
    meshManager.UnloadResources();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
}

TEST(RenderSceneCacheTests, SynchronizeDoesNotReloadPreviouslyMissingDeferredReferencesUntilRegistered)
{
    using namespace NLS::Engine;

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MeshManager>(meshManager);
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    const auto meshGuid = NLS::Guid::Parse("22222222-3333-4444-8555-666666666666");
    const auto materialGuid = NLS::Guid::Parse("bbbbbbbb-cccc-4ddd-8eee-ffffffffffff");
    const auto meshPath = std::string("Library/Artifacts/Missing/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    const auto materialPath = std::string("Library/Artifacts/Missing/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    const auto meshReference = ObjectIdentifier::Asset(
        AssetId(meshGuid),
        MakeLocalIdentifierInFile(meshGuid, "mesh:body"),
        meshPath);
    const auto materialReference = ObjectIdentifier::Asset(
        AssetId(materialGuid),
        MakeLocalIdentifierInFile(materialGuid, "material:body"),
        materialPath);

    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("Deferred Missing");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMeshReference(MakeRenderSceneObjectRef<NLS::Render::Mesh>(meshReference));
    meshRenderer->SetMaterialReferences({
        MakeRenderSceneObjectRef<NLS::Render::Material>(materialReference)
    });

    NLS::Render::Material defaultMaterial;
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    EXPECT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 0u);
    EXPECT_EQ(meshFilter->ResolveMesh(), nullptr);
    EXPECT_EQ(meshFilter->GetMeshReference().Get(), nullptr);
    EXPECT_EQ(meshRenderer->GetMaterials()[0], nullptr);
    EXPECT_EQ(meshRenderer->GetMaterialReferences()[0].Get(), nullptr);

    EXPECT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 0u);
    EXPECT_EQ(meshFilter->ResolveMesh(), nullptr);
    EXPECT_EQ(meshFilter->GetMeshReference().Get(), nullptr);
    EXPECT_EQ(meshRenderer->GetMaterials()[0], nullptr);
    EXPECT_EQ(meshRenderer->GetMaterialReferences()[0].Get(), nullptr);

    auto* mesh = CreateSingleMesh();
    ASSERT_NE(mesh, nullptr);
    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    auto* material = new NLS::Render::Material();
    material->SetShader(shader);
    const_cast<std::string&>(material->path) = materialPath;
    meshManager.RegisterResource(meshPath, mesh);
    materialManager.RegisterResource(materialPath, material);

    const auto retried = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    EXPECT_EQ(retried.rebuiltCachedCommandCount, 1u);
    EXPECT_EQ(meshFilter->ResolveMesh(), mesh);
    EXPECT_EQ(meshRenderer->GetMaterials()[0], material);

    materialManager.UnloadResources();
    meshManager.UnloadResources();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::MeshManager>();
}

TEST(RenderSceneCacheTests, SynchronizeDrawsDirectMeshReferenceWithoutModelResource)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);
    auto* mesh = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 1.0f});

    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("DirectMeshActor");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMeshReference(NLS::Engine::ObjectRef<NLS::Render::Mesh>(mesh));
    meshRenderer->SetMaterialAtIndex(0u, material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &material;

    const auto stats = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    const auto visible = renderScene.GatherVisibleCommands({nullptr, {}});

    EXPECT_EQ(stats.rebuiltCachedCommandCount, 1u);
    EXPECT_EQ(meshFilter->ResolveMesh(), mesh);
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.mesh, mesh);

    delete mesh;
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RenderSceneCacheTests, SceneRendererDrawsLoadedPrimitiveCubeWithColdDefaultMaterial)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    auto& driver = EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_loaded_primitive_cube_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";
    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ShaderManager shaderManager;
    const ScopedRenderSceneResourceManagers resourceManagers(
        meshManager,
        materialManager,
        shaderManager,
        projectAssetsRoot,
        engineAssetsRoot);
    RegisterCubeTestMesh(meshManager);

    RegisterImportedFallbackShaderArtifact(root.Path() / "Project", shaderManager);
    NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager);
    EXPECT_FALSE(shaderManager.GetResources().empty());

    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("Loaded Primitive Cube");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);

    const auto meshGuid = NLS::Guid::Parse("33333333-4444-4555-8666-777777777777");
    meshFilter->SetMeshReference(MakeRenderSceneObjectRef<NLS::Render::Mesh>(
        NLS::Engine::ObjectIdentifier::Asset(
            NLS::Engine::AssetId(meshGuid),
            NLS::Engine::MakeLocalIdentifierInFile(meshGuid, "mesh:Cube"),
            "builtin:Primitive/Cube")));
    meshRenderer->SetMaterialReferences({});

    SceneDrawableProbeRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene,
        std::nullopt,
        nullptr
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 128u;
    frameDescriptor.renderHeight = 128u;
    frameDescriptor.camera = &camera;

    const auto drawables = renderer.CaptureSceneDrawables(frameDescriptor);

    EXPECT_FALSE(materialManager.IsResourceRegistered(":Materials\\Default.mat"));
    ASSERT_EQ(drawables.opaques.size(), 1u);
    EXPECT_EQ(drawables.opaques.front().second.mesh, meshFilter->ResolveMesh());
    ASSERT_NE(drawables.opaques.front().second.material, nullptr);
    EXPECT_TRUE(drawables.opaques.front().second.material->IsValid());
    EXPECT_NE(drawables.opaques.front().second.material->GetParameterBlock().TryGet("_BaseColor"), nullptr)
        << "Default scene fallback material must populate ShaderLab StandardPBR properties, not legacy HLSL parameter names.";
    EXPECT_EQ(drawables.opaques.front().second.material->GetParameterBlock().TryGet("u_Diffuse"), nullptr);
}

TEST(RenderSceneCacheTests, HZBFrameInputViewCompatibilityChangesWhenCameraMoves)
{
    auto& driver = EnsureRenderSceneTestDriver();

    NLS::Engine::Scene scene;
    SceneDrawableProbeRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene,
        std::nullopt,
        nullptr
    });

    NLS::Maths::Transform cameraTransform;
    NLS::Render::Camera camera(&cameraTransform);
    camera.CacheMatrices(128u, 128u);

    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 128u;
    frameDescriptor.renderHeight = 128u;
    frameDescriptor.camera = &camera;

    renderer.CaptureSceneDrawables(frameDescriptor);
    const auto firstHash = renderer.GetLastHZBFrameInputForTesting().viewCompatibilityHash;
    ASSERT_NE(firstHash, 0u);

    cameraTransform.SetWorldPosition({10.0f, 3.0f, -4.0f});
    camera.CacheMatrices(128u, 128u);

    renderer.CaptureSceneDrawables(frameDescriptor);
    const auto movedHash = renderer.GetLastHZBFrameInputForTesting().viewCompatibilityHash;

    EXPECT_NE(movedHash, firstHash);
}

TEST(RenderSceneCacheTests, SceneFallbackPreloadLoadsStandardPbrForwardFromArtifactDatabase)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_scene_fallback_artifactdb_" + NLS::Guid::New().ToString()));
    const auto projectRoot = root.Path() / "Project";
    const auto projectAssetsRoot = (projectRoot / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";

    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ShaderManager shaderManager;
    const ScopedRenderSceneResourceManagers resourceManagers(
        meshManager,
        materialManager,
        shaderManager,
        projectAssetsRoot,
        engineAssetsRoot);

    WriteImportedShaderLabArtifactDatabaseRecord(
        projectRoot,
        "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader",
        "shader:StandardPBR/Forward#0",
        "2b40aa9d7e26302abaee46d90172b24a111dda5b6d466fcf2e7a2aff001a0607",
        "Forward");

    EXPECT_TRUE(shaderManager.GetResources().empty());
    EXPECT_TRUE(NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager));

    const auto resources = shaderManager.GetResources();
    ASSERT_EQ(resources.size(), 1u);
    const auto* shader = resources.begin()->second;
    ASSERT_NE(shader, nullptr);
    EXPECT_TRUE(shader->GetShaderLabPassState().has_value());
    EXPECT_EQ(shader->GetShaderLabLightMode(), "Forward");
    EXPECT_EQ(shader->GetImportedArtifactSubAssetKey(), "shader:StandardPBR/Forward#0");
}

TEST(RenderSceneCacheTests, SceneFallbackPreloadRefreshesPreviouslyLoadedArtifactAfterReimport)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();
    const ScopedTempDirectory root(std::filesystem::temp_directory_path() /
        ("nullus_scene_fallback_reimport_" + NLS::Guid::New().ToString()));
    const auto projectRoot = root.Path() / "Project";
    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ShaderManager shaderManager;
    const ScopedRenderSceneResourceManagers resourceManagers(meshManager, materialManager, shaderManager,
        (projectRoot / "Assets").string() + "/", (root.Path() / "EngineAssets").string() + "/");
    const std::string oldHash(64u, 'a'), newHash(64u, 'b');
    const auto publish = [&](const std::string& hash)
    {
        WriteImportedShaderLabArtifactDatabaseRecord(projectRoot,
            "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", "shader:StandardPBR/Forward#0", hash, "Forward");
    };
    publish(oldHash);
    ASSERT_TRUE(NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager));
    auto* loaded = shaderManager.GetResources().begin()->second;
    ASSERT_NE(loaded, nullptr);
    NLS::Render::Material liveMaterial(loaded);
    const auto generation = loaded->GetGeneration();
    EXPECT_EQ(loaded->GetDependencySnapshotId(), oldHash);

    publish(newHash);
    ASSERT_TRUE(NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager));
    EXPECT_EQ(liveMaterial.GetShader(), loaded);
    EXPECT_GT(loaded->GetGeneration(), generation);
    EXPECT_EQ(loaded->GetDependencySnapshotId(), newHash);
    const auto refreshedGeneration = loaded->GetGeneration();
    ASSERT_TRUE(NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager));
    EXPECT_EQ(loaded->GetGeneration(), refreshedGeneration);
}

TEST(RenderSceneCacheTests, SceneFallbackPreloadAcceptsStandardPbrPrimarySubAssetForwardArtifact)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_scene_fallback_primary_subasset_" + NLS::Guid::New().ToString()));
    const auto projectRoot = root.Path() / "Project";
    const auto projectAssetsRoot = (projectRoot / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";

    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ShaderManager shaderManager;
    const ScopedRenderSceneResourceManagers resourceManagers(
        meshManager,
        materialManager,
        shaderManager,
        projectAssetsRoot,
        engineAssetsRoot);

    WriteImportedShaderLabArtifactDatabaseRecord(
        projectRoot,
        "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader",
        "shader:StandardPBR",
        "2b40aa9d7e26302abaee46d90172b24a111dda5b6d466fcf2e7a2aff001a0607",
        "Forward");

    EXPECT_TRUE(NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager));

    const auto resources = shaderManager.GetResources();
    ASSERT_EQ(resources.size(), 1u);
    const auto* shader = resources.begin()->second;
    ASSERT_NE(shader, nullptr);
    EXPECT_EQ(shader->GetShaderLabLightMode(), "Forward");
    EXPECT_EQ(shader->GetImportedArtifactSubAssetKey(), "shader:StandardPBR");
}

TEST(RenderSceneCacheTests, SceneFallbackPreloadAcceptsPackagedStandardPbrSourcePath)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_scene_fallback_packaged_source_" + NLS::Guid::New().ToString()));
    const auto projectRoot = root.Path() / "Project";
    const auto projectAssetsRoot = (projectRoot / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";

    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ShaderManager shaderManager;
    const ScopedRenderSceneResourceManagers resourceManagers(
        meshManager,
        materialManager,
        shaderManager,
        projectAssetsRoot,
        engineAssetsRoot);

    WriteImportedShaderLabArtifactDatabaseRecord(
        projectRoot,
        "App/Assets/Engine/Shaders/ShaderLab/StandardPBR.shader",
        "shader:StandardPBR/Forward#0",
        "2b40aa9d7e26302abaee46d90172b24a111dda5b6d466fcf2e7a2aff001a0607",
        "Forward");

    EXPECT_TRUE(NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager));

    const auto resources = shaderManager.GetResources();
    ASSERT_EQ(resources.size(), 1u);
    const auto* shader = resources.begin()->second;
    ASSERT_NE(shader, nullptr);
    EXPECT_EQ(shader->GetShaderLabLightMode(), "Forward");
    EXPECT_EQ(resources.begin()->first, "Library/Artifacts/2b/2b40aa9d7e26302abaee46d90172b24a111dda5b6d466fcf2e7a2aff001a0607");
}

TEST(RenderSceneCacheTests, SceneFallbackPreloadIgnoresRuntimeTargetStandardPbrArtifact)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_scene_fallback_runtime_target_ignored_" + NLS::Guid::New().ToString()));
    const auto projectRoot = root.Path() / "Project";
    const auto projectAssetsRoot = (projectRoot / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";

    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ShaderManager shaderManager;
    const ScopedRenderSceneResourceManagers resourceManagers(
        meshManager,
        materialManager,
        shaderManager,
        projectAssetsRoot,
        engineAssetsRoot);

    WriteImportedShaderLabArtifactDatabaseRecord(
        projectRoot,
        "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader",
        "shader:StandardPBR/Forward#0",
        "2b40aa9d7e26302abaee46d90172b24a111dda5b6d466fcf2e7a2aff001a0607",
        "Forward",
        "win64");

    EXPECT_FALSE(NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager, false));

    EXPECT_TRUE(shaderManager.GetResources().empty())
        << "Editor scene fallback selection must not load runtime-target ShaderLab records from ArtifactDB.";
}

TEST(RenderSceneCacheTests, SceneRendererDoesNotUseArbitraryShaderLabArtifactAsDefaultMaterialFallback)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    auto& driver = EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_loaded_primitive_cube_no_default_shader_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";
    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ShaderManager shaderManager;
    const ScopedRenderSceneResourceManagers resourceManagers(
        meshManager,
        materialManager,
        shaderManager,
        projectAssetsRoot,
        engineAssetsRoot);
    RegisterCubeTestMesh(meshManager);
    RegisterImportedNonDefaultShaderLabArtifact(root.Path() / "Project", shaderManager);
    NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager);

    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("Loaded Primitive Cube");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);

    const auto meshGuid = NLS::Guid::Parse("33333333-4444-4555-8666-777777777777");
    meshFilter->SetMeshReference(MakeRenderSceneObjectRef<NLS::Render::Mesh>(
        NLS::Engine::ObjectIdentifier::Asset(
            NLS::Engine::AssetId(meshGuid),
            NLS::Engine::MakeLocalIdentifierInFile(meshGuid, "mesh:Cube"),
            "builtin:Primitive/Cube")));
    meshRenderer->SetMaterialReferences({});

    SceneDrawableProbeRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene,
        std::nullopt,
        nullptr
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 128u;
    frameDescriptor.renderHeight = 128u;
    frameDescriptor.camera = &camera;

    const auto drawables = renderer.CaptureSceneDrawables(frameDescriptor);

    EXPECT_TRUE(drawables.opaques.empty());
}

TEST(RenderSceneCacheTests, SceneRendererUsesOnlyExactStandardPbrForwardArtifactAsFallback)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    auto& driver = EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_loaded_primitive_cube_exact_default_shader_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";
    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ShaderManager shaderManager;
    const ScopedRenderSceneResourceManagers resourceManagers(
        meshManager,
        materialManager,
        shaderManager,
        projectAssetsRoot,
        engineAssetsRoot);
    RegisterCubeTestMesh(meshManager);
    RegisterImportedForwardPreviewShaderLabArtifact(root.Path() / "Project", shaderManager);
    RegisterImportedFallbackShaderArtifact(root.Path() / "Project", shaderManager);
    NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager);

    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("Loaded Primitive Cube");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);

    const auto meshGuid = NLS::Guid::Parse("33333333-4444-4555-8666-777777777777");
    meshFilter->SetMeshReference(MakeRenderSceneObjectRef<NLS::Render::Mesh>(
        NLS::Engine::ObjectIdentifier::Asset(
            NLS::Engine::AssetId(meshGuid),
            NLS::Engine::MakeLocalIdentifierInFile(meshGuid, "mesh:Cube"),
            "builtin:Primitive/Cube")));
    meshRenderer->SetMaterialReferences({});

    SceneDrawableProbeRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene,
        std::nullopt,
        nullptr
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 128u;
    frameDescriptor.renderHeight = 128u;
    frameDescriptor.camera = &camera;

    const auto drawables = renderer.CaptureSceneDrawables(frameDescriptor);

    ASSERT_EQ(drawables.opaques.size(), 1u);
    ASSERT_NE(drawables.opaques.front().second.material, nullptr);
    ASSERT_NE(drawables.opaques.front().second.material->GetShader(), nullptr);
    EXPECT_EQ(
        drawables.opaques.front().second.material->GetShader()->GetImportedArtifactSubAssetKey(),
        "shader:StandardPBR/Forward#0");

    const auto& parameters = drawables.opaques.front().second.material->GetParameterBlock();
    const auto* ambientOcclusion = parameters.TryGet("_AmbientOcclusion");
    const auto* roughnessChannel = parameters.TryGet("_RoughnessMapChannel");
    const auto* normalScale = parameters.TryGet("_NormalScale");
    ASSERT_NE(ambientOcclusion, nullptr);
    ASSERT_NE(roughnessChannel, nullptr);
    ASSERT_NE(normalScale, nullptr);
    EXPECT_FLOAT_EQ(std::any_cast<float>(*ambientOcclusion), 1.0f);
    EXPECT_FLOAT_EQ(std::any_cast<float>(*normalScale), 1.0f);
    EXPECT_EQ(std::any_cast<NLS::Maths::Vector4>(*roughnessChannel),
        NLS::Maths::Vector4(1.0f, 0.0f, 0.0f, 0.0f));
}

TEST(RenderSceneCacheTests, SubMeshDrawsShareBuffersAndRetireIndependentlyOnReload)
{
    EnsureRenderSceneTestDriver();
    using namespace NLS::Render;
    const std::vector<Vertex> vertices(4);
    const std::vector<uint32_t> indices{0, 1, 2, 1, 3, 2};
    const std::vector<SubMesh> sections{{0, 3, 1}, {3, 3, 0}};
    Mesh model(vertices, indices, 0, MeshBufferUploadMode::GpuOnly, {}, sections);
    std::vector<std::unique_ptr<Mesh>> levels;
    levels.push_back(std::make_unique<Mesh>(vertices, indices, 0, MeshBufferUploadMode::GpuOnly, BoundingSphere{}, sections));
    model.SetLODResources(std::move(levels), {1.0f, 0.25f});
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("Two materials");
    actor.AddComponent<NLS::Engine::MeshFilter>()->SetMesh(&model);
    auto* renderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    renderer->SetMaterialPathHints({"first.mat", "second.mat"});
    NLS::Engine::SceneProxySourceRegistry registry;
    const auto added = registry.Collect(scene, {}, 1u);
    ASSERT_EQ(added.commands.size(), 2u);
    const auto& first = added.commands[0].payload.resources;
    const auto& second = added.commands[1].payload.resources;
    ASSERT_NE(first.mesh, nullptr);
    ASSERT_NE(second.mesh, nullptr);
    EXPECT_EQ(first.requestedMaterialPath, "second.mat");
    EXPECT_EQ(second.requestedMaterialPath, "first.mat");
    EXPECT_EQ(first.mesh->GetIndexCount(), 3u);
    EXPECT_EQ(second.mesh->GetIndexCount(), 3u);
    EXPECT_EQ(first.mesh->GetVertexBufferView().explicitBuffer, model.GetVertexBufferView().explicitBuffer);
    ASSERT_TRUE(second.mesh->GetIndexBufferView());
    EXPECT_EQ(second.mesh->GetIndexBufferView()->explicitBuffer, model.GetIndexBufferView()->explicitBuffer);
    EXPECT_EQ(second.mesh->GetRHIMesh()->GetIndexBufferOffset(), 3u * sizeof(uint32_t));
    ASSERT_EQ(second.mesh->GetLODCount(), 2u);
    EXPECT_EQ(second.mesh->GetLODMesh(1)->GetRHIMesh()->GetIndexBufferOffset(), 3u * sizeof(uint32_t));
    actor.GetTransform()->SetLocalPosition({2.0f, 0.0f, 0.0f});
    const auto moved = registry.Collect(scene, {}, 2u);
    ASSERT_EQ(moved.commands.size(), 2u);
    EXPECT_EQ(moved.commands[0].kind, NLS::Engine::SceneProxyCommandKind::UpdateTransform);
    EXPECT_EQ(moved.commands[1].kind, NLS::Engine::SceneProxyCommandKind::UpdateTransform);
    model.Reload(vertices, indices, 0u, MeshBufferUploadMode::GpuOnly, {});
    const auto reloaded = registry.Collect(scene, {}, 3u);
    ASSERT_EQ(reloaded.commands.size(), 2u);
    EXPECT_EQ(reloaded.commands[0].handle, added.commands[0].handle);
    EXPECT_EQ(reloaded.commands[1].kind, NLS::Engine::SceneProxyCommandKind::Remove);
    EXPECT_EQ(reloaded.commands[1].handle, added.commands[1].handle);
    EXPECT_EQ(registry.GetTrackedPrimitiveProxyCount(), 1u);
    EXPECT_EQ(second.transientMeshOwner.get(), second.mesh);
    EXPECT_EQ(second.mesh->GetIndexCount(), 3u);
}

TEST(RenderSceneCacheTests, SynchronizeResolvesOnlyMaterialSlotUsedByMesh)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    auto* usedMaterial = new NLS::Render::Material();
    auto* unusedMaterial = new NLS::Render::Material();
    usedMaterial->SetShader(shader);
    unusedMaterial->SetShader(shader);

    const auto usedPath = std::string("Library/Artifacts/HotPath/56e3516af0658948400310dcb9266e24f19000c93d95470a205df88062fcb2b9");
    const auto unusedPath = std::string("Library/Artifacts/HotPath/71af9c5b3b34a1a2ab603d8f9d551fecab5809c48c5ce9a3ab27b326c6662efa");
    const_cast<std::string&>(usedMaterial->path) = usedPath;
    const_cast<std::string&>(unusedMaterial->path) = unusedPath;
    materialManager.RegisterResource(usedPath, usedMaterial);
    materialManager.RegisterResource(unusedPath, unusedMaterial);

    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("HotPathMaterialSlots");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);

    NLS::Array<std::string> materialPaths;
    materialPaths.resize(201u);
    materialPaths[0] = usedPath;
    materialPaths[200] = unusedPath;
    meshRenderer->SetMaterialPathHints(materialPaths);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = usedMaterial;

    const auto stats = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);

    EXPECT_EQ(stats.rebuiltCachedCommandCount, 1u);
    EXPECT_EQ(meshRenderer->GetMaterials()[0], usedMaterial);
    EXPECT_EQ(meshRenderer->GetMaterials()[200], nullptr);

    delete mesh;
    materialManager.UnloadResources();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
}

TEST(RenderSceneCacheTests, SynchronizeResolvesMaterialSlotAboveLegacyByteRange)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    auto* material = new NLS::Render::Material();
    material->SetShader(shader);
    const auto materialPath = std::string("Library/Artifacts/HighSlot/7dff82104de34261a701858aeacb53f7955f1cbb7f0c46af8d1bcf2937d514f2");
    const_cast<std::string&>(material->path) = materialPath;
    materialManager.RegisterResource(materialPath, material);

    constexpr uint32_t kHighMaterialSlot = 300u;
    auto* mesh = CreateSingleMesh(kHighMaterialSlot);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("HighMaterialSlotPrimitive");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);

    NLS::Array<std::string> materialPaths;
    materialPaths.resize(static_cast<size_t>(kHighMaterialSlot) + 1u);
    materialPaths[kHighMaterialSlot] = materialPath;
    meshRenderer->SetMaterialPathHints(materialPaths);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    const auto stats = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    const auto visible = renderScene.GatherVisibleCommands({});

    EXPECT_EQ(stats.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.material, material->CaptureRenderSnapshot().get());

    delete mesh;
    materialManager.UnloadResources();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
}

TEST(RenderSceneCacheTests, ExplicitMaterialPathSuppressesDefaultMaterialUntilResolved)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    NLS::Core::MaterialManager materialManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    const auto materialPath = std::string("Library/Artifacts/Preview/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("MaterialPathPending");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);
    meshRenderer->SetMaterialPathHints({ materialPath });

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    const auto unresolved = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    EXPECT_EQ(unresolved.rebuiltCachedCommandCount, 0u);
    EXPECT_TRUE(renderScene.GatherVisibleCommands({}).opaques.empty())
        << "A generated model with an explicit but unresolved material path must not render with the white fallback.";

    auto* material = new NLS::Render::Material();
    material->SetShader(shader);
    const_cast<std::string&>(material->path) = materialPath;
    materialManager.RegisterResource(materialPath, material);

    const auto resolved = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    const auto visible = renderScene.GatherVisibleCommands({});

    EXPECT_EQ(resolved.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.material, material->CaptureRenderSnapshot().get());

    delete mesh;
    materialManager.UnloadResources();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
}

TEST(RenderSceneCacheTests, ExplicitMaterialPathSuppressesDrawUntilDeclaredTexturesResolved)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    const auto materialPath = std::string("Library/Artifacts/Preview/5a7b08f376165e7a24bca5d6717735939d1a03d386d31f76adac4e723db8b863");
    const auto texturePath = std::string("Library/Artifacts/Preview/textures/a55ac3737664a81088f904ab71979adda6090a6fae2b5bcf829cae2cbba29c37");
    NLS::Render::Material material;
    material.SetShader(shader);
    const_cast<std::string&>(material.path) = materialPath;
    material.SetTextureResourcePath("u_DiffuseMap", texturePath);

    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("MaterialTexturePending");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);
    meshRenderer->SetMaterialPathHints({ materialPath });
    meshRenderer->SetResolvedMaterialFromReference(0u, material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;
    syncOptions.requireExplicitMaterialTextures = true;

    const auto texturePending = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    EXPECT_EQ(texturePending.rebuiltCachedCommandCount, 0u);
    EXPECT_TRUE(renderScene.GatherVisibleCommands({}).opaques.empty())
        << "A generated model material with declared but unresolved textures must not render as a white/default-textured model.";

    auto* texture = CreateReadyTestTexture();
    ASSERT_NE(texture, nullptr);
    texture->path = texturePath;
    material.Set<NLS::Render::Texture2D*>("u_DiffuseMap", texture);

    const auto textureResolved = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    const auto visible = renderScene.GatherVisibleCommands({});

    EXPECT_EQ(textureResolved.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.material, material.CaptureRenderSnapshot().get());

    delete mesh;
    EXPECT_TRUE(NLS::Render::TextureLoader::Destroy(texture));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RenderSceneCacheTests, ExplicitMaterialTexturePathWithInvalidBytesDoesNotThrowDuringSync)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    NLS::Core::MaterialManager materialManager;
    NLS::Core::TextureManager textureManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);
    NLS::Core::ServiceLocator::Provide<NLS::Core::TextureManager>(textureManager);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    const auto materialPath = std::string("Library/Artifacts/Preview/textured-invalid-path.nmat");
    const std::string invalidTexturePath("Library/Artifacts/Preview/textures/body-\xff-diffuse.ntex", 58u);
    NLS::Render::Material material;
    material.SetShader(shader);
    const_cast<std::string&>(material.path) = materialPath;
    material.SetTextureResourcePath("u_DiffuseMap", invalidTexturePath);

    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("InvalidTexturePathPrefabInstance");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);
    meshRenderer->SetMaterialPathHints({ materialPath });
    meshRenderer->SetResolvedMaterialFromReference(0u, material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;
    syncOptions.requireExplicitMaterialTextures = true;

    EXPECT_NO_THROW({
        const auto stats = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
        EXPECT_EQ(stats.rebuiltCachedCommandCount, 0u);
    });
    EXPECT_TRUE(renderScene.GatherVisibleCommands({}).opaques.empty());

    delete mesh;
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::TextureManager>();
}

TEST(RenderSceneCacheTests, ExistingSceneExplicitMaterialPathRemainsVisibleWhileDeclaredTexturesArePending)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    const auto materialPath = std::string("Library/Artifacts/Existing/5a7b08f376165e7a24bca5d6717735939d1a03d386d31f76adac4e723db8b863");
    const auto texturePath = std::string("Library/Artifacts/Existing/textures/a55ac3737664a81088f904ab71979adda6090a6fae2b5bcf829cae2cbba29c37");
    NLS::Render::Material material;
    material.SetShader(shader);
    const_cast<std::string&>(material.path) = materialPath;
    material.SetTextureResourcePath("u_DiffuseMap", texturePath);

    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("ExistingSceneMaterialTexturePending");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);
    meshRenderer->SetMaterialPathHints({ materialPath });
    meshRenderer->SetResolvedMaterialFromReference(0u, material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    const auto texturePending = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    const auto visible = renderScene.GatherVisibleCommands({});

    EXPECT_EQ(texturePending.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(visible.opaques.size(), 1u)
        << "Saved or already-visible prefab instances must not disappear just because a drag preview introduced pending texture work for the same artifact.";
    EXPECT_EQ(visible.opaques.front().second.material, material.CaptureRenderSnapshot().get());

    delete mesh;
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RenderSceneCacheTests, ExplicitMaterialPathBindsCachedDeclaredTexturesBeforeSuppressingDraw)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    NLS::Core::TextureManager textureManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::TextureManager>(textureManager);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    const auto materialPath = std::string("Library/Artifacts/Preview/0c44be14dbdba8fbe4d726025cef9ade7d746f4deca0b6e540432b19191431cd");
    const auto texturePath = std::string("Library/Artifacts/Preview/textures/e7c47c17b703b2a444d73ae9c06978515fdc721130cc112034cc10a16ebe9185");
    NLS::Render::Material material;
    material.SetShader(shader);
    const_cast<std::string&>(material.path) = materialPath;
    material.SetTextureResourcePath("u_DiffuseMap", texturePath);

    auto* staleTexture = CreateReadyTestTexture();
    ASSERT_NE(staleTexture, nullptr);
    staleTexture->path = texturePath;
    material.Set<NLS::Render::Texture2D*>("u_DiffuseMap", staleTexture);

    auto* texture = CreateReadyTestTexture();
    ASSERT_NE(texture, nullptr);
    texture->path = texturePath;
    textureManager.RegisterResource(texturePath, texture);

    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("MaterialTextureCached");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);
    meshRenderer->SetMaterialPathHints({ materialPath });
    meshRenderer->SetResolvedMaterialFromReference(0u, material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    const auto textureResolved = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    const auto visible = renderScene.GatherVisibleCommands({});

    EXPECT_EQ(textureResolved.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.material, material.CaptureRenderSnapshot().get());
    EXPECT_EQ(material.Get<NLS::Render::Texture2D*>("u_DiffuseMap"), staleTexture);
    const auto* parameter = visible.opaques.front().second.material->GetParameterBlock().TryGet("u_DiffuseMap");
    ASSERT_NE(parameter, nullptr);
    ASSERT_EQ(parameter->type(), typeid(NLS::Render::Texture2D*));
    EXPECT_EQ(std::any_cast<NLS::Render::Texture2D*>(*parameter), texture);

    delete mesh;
    textureManager.UnloadResources();
    EXPECT_TRUE(NLS::Render::TextureLoader::Destroy(staleTexture));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::TextureManager>();
}

TEST(RenderSceneCacheTests, ExplicitMaterialPathRejectsManagerTextureWithoutGpuHandle)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    NLS::Core::MaterialManager materialManager;
    NLS::Core::TextureManager textureManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);
    NLS::Core::ServiceLocator::Provide<NLS::Core::TextureManager>(textureManager);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    const auto materialPath = std::string("Library/Artifacts/Preview/null-handle-material.nmat");
    const auto texturePath = std::string("Library/Artifacts/Preview/textures/null-handle-normal.ntex");
    auto* material = new NLS::Render::Material();
    material->SetShader(shader);
    material->path = materialPath;
    material->SetTextureResourcePath("_NormalMap", texturePath);
    materialManager.RegisterResource(materialPath, material);

    auto texture = NLS::Render::Texture2D::WrapExternal(nullptr, 1u, 1u);
    ASSERT_NE(texture, nullptr);
    texture->path = texturePath;
    auto* registeredTexture = textureManager.RegisterResource(texturePath, texture.release());
    ASSERT_NE(registeredTexture, nullptr);
    material->Set<NLS::Render::Texture2D*>("_NormalMap", registeredTexture);
    EXPECT_FALSE(NLS::Engine::HasResolvedDeclaredMaterialTexturesForTesting(*material));

    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("NullHandleDeclaredTexture");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);
    meshRenderer->SetMaterialPathHints({materialPath});
    meshRenderer->SetResolvedMaterialFromReference(0u, *material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;
    syncOptions.requireExplicitMaterialTextures = true;

    const auto stats = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    EXPECT_EQ(stats.rebuiltCachedCommandCount, 0u);
    EXPECT_TRUE(renderScene.GatherVisibleCommands({}).opaques.empty());

    delete mesh;
    textureManager.UnloadResources();
    materialManager.UnloadResources();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::TextureManager>();
}

TEST(RenderSceneCacheTests, TextureManagerRequestsReplacementForCachedTextureWithoutGpuHandle)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect async request state.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_replace_null_handle_texture_" + NLS::Guid::New().ToString()));
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();

    const auto texturePath = ContentAddressedArtifactPath(root.Path(), "replace-null-handle:texture");
    WriteTextureArtifact(texturePath);

    NLS::Core::TextureManager textureManager;
    auto texture = NLS::Render::Texture2D::WrapExternal(nullptr, 1u, 1u);
    ASSERT_NE(texture, nullptr);
    texture->path = texturePath.string();
    textureManager.RegisterResource(texturePath.string(), texture.release());

    EXPECT_EQ(textureManager.RequestAsyncArtifact(texturePath.string(), false), nullptr);
    EXPECT_TRUE(textureManager.IsAsyncArtifactLoadPending(texturePath.string()));

    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, ExplicitMaterialPathRebindsDeclaredTextureWhenItArrivesAfterFirstSync)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    NLS::Core::MaterialManager materialManager;
    NLS::Core::TextureManager textureManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::MaterialManager>(materialManager);
    NLS::Core::ServiceLocator::Provide<NLS::Core::TextureManager>(textureManager);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    const auto materialPath = std::string("Library/Artifacts/Preview/textured-late-body.nmat");
    const auto texturePath = std::string("Library/Artifacts/Preview/textures/late-body-diffuse.ntex");
    auto* material = new NLS::Render::Material();
    material->SetShader(shader);
    material->path = materialPath;
    material->SetTextureResourcePath("u_DiffuseMap", texturePath);
    materialManager.RegisterResource(materialPath, material);

    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("MaterialTextureArrivesLate");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);
    meshRenderer->SetMaterialPathHints({ materialPath });
    meshRenderer->SetResolvedMaterialFromReference(0u, *material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    const auto firstSync = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    EXPECT_EQ(firstSync.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(renderScene.GatherVisibleCommands({}).opaques.size(), 1u);
    const auto* firstParameter = material->GetParameterBlock().TryGet("u_DiffuseMap");
    ASSERT_NE(firstParameter, nullptr);
    ASSERT_EQ(firstParameter->type(), typeid(NLS::Render::Texture2D*));
    EXPECT_EQ(std::any_cast<NLS::Render::Texture2D*>(*firstParameter), nullptr);

    auto* texture = CreateReadyTestTexture();
    ASSERT_NE(texture, nullptr);
    texture->path = texturePath;
    textureManager.RegisterResource(texturePath, texture);

    const auto secondSync = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    EXPECT_EQ(secondSync.syncTouchedPrimitiveCount, 1u)
        << "A primitive with unresolved declared material textures must keep synchronizing until the texture cache can bind them.";
    EXPECT_EQ(secondSync.rebuiltCachedCommandCount, 1u);

    const auto visible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(material->Get<NLS::Render::Texture2D*>("u_DiffuseMap"), nullptr);
    const auto* parameter = visible.opaques.front().second.material->GetParameterBlock().TryGet("u_DiffuseMap");
    ASSERT_NE(parameter, nullptr);
    ASSERT_EQ(parameter->type(), typeid(NLS::Render::Texture2D*));
    EXPECT_EQ(std::any_cast<NLS::Render::Texture2D*>(*parameter), texture);

    delete mesh;
    materialManager.UnloadResources();
    textureManager.UnloadResources();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::MaterialManager>();
    NLS::Core::ServiceLocator::Remove<NLS::Core::TextureManager>();
}

TEST(RenderSceneCacheTests, ExplicitMaterialPathAcceptsEquivalentCachedDeclaredTexturePath)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_equivalent_texture_path_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";

    NLS::Core::TextureManager textureManager;
    NLS::Core::TextureManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);
    NLS::Core::ServiceLocator::Provide<NLS::Core::TextureManager>(textureManager);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    const auto materialPath = std::string("Library/Artifacts/Preview/14e2231dbb294e9a4c2eee8ee1fd38020fbcf5d08eb69af2c2691123d65d1837");
    const auto texturePath = std::string("Library/Artifacts/Preview/textures/48cc145633ba31931db6c0d8f531d5abba0d4c24cdba065a88ae5620e691daa3");
    const auto absoluteTexturePath = NLS::Core::TextureManager::ResolveResourcePath(texturePath);

    NLS::Render::Material material;
    material.SetShader(shader);
    const_cast<std::string&>(material.path) = materialPath;
    material.SetTextureResourcePath("u_DiffuseMap", texturePath);

    auto* texture = CreateReadyTestTexture();
    ASSERT_NE(texture, nullptr);
    texture->path = absoluteTexturePath;
    textureManager.RegisterResource(absoluteTexturePath, texture);

    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("MaterialEquivalentTexturePath");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);
    meshRenderer->SetMaterialPathHints({ materialPath });
    meshRenderer->SetResolvedMaterialFromReference(0u, material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    const auto textureResolved = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    const auto visible = renderScene.GatherVisibleCommands({});

    EXPECT_EQ(textureResolved.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(visible.opaques.size(), 1u)
        << "A cached texture registered under an equivalent absolute artifact path must satisfy the material-declared Library path.";
    EXPECT_EQ(visible.opaques.front().second.material, material.CaptureRenderSnapshot().get());
    EXPECT_EQ(material.Get<NLS::Render::Texture2D*>("u_DiffuseMap"), nullptr);
    const auto* parameter = visible.opaques.front().second.material->GetParameterBlock().TryGet("u_DiffuseMap");
    ASSERT_NE(parameter, nullptr);
    ASSERT_EQ(parameter->type(), typeid(NLS::Render::Texture2D*));
    EXPECT_EQ(std::any_cast<NLS::Render::Texture2D*>(*parameter), texture);

    delete mesh;
    textureManager.UnloadResources();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::TextureManager>();
    NLS::Core::TextureManager::ProvideAssetPaths({}, {});
}

TEST(RenderSceneCacheTests, SharedMaterialBindsDeclaredTexturesOnceAndRetriesOnNextSync)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();
    QueueSortFixture fixture;
    NLS::Core::TextureManager textureManager;
    NLS::Core::ServiceLocator::Provide<NLS::Core::TextureManager>(textureManager);
    const std::string path = "Library/Artifacts/Preview/textures/shared-snapshot.ntex";
    auto& material = fixture.opaqueMaterialA;
    material.SetTextureResourcePath("u_DiffuseMap", path);
    fixture.AddObject("First", *fixture.sharedMesh, material, 4.0f);
    fixture.AddObject("Second", *fixture.otherMesh, material, 8.0f);

    NLS::Engine::RenderScene scene;
    NLS::Engine::RenderSceneSyncOptions options;
    const auto pending = NLS::Tests::SynchronizeSceneForTest(scene, fixture.scene, options);
    EXPECT_EQ(pending.declaredTextureLookupCount, 1u);
    EXPECT_EQ(pending.syncTouchedPrimitiveCount, 2u);

    auto* texture = CreateReadyTestTexture();
    ASSERT_NE(texture, nullptr);
    texture->path = path;
    textureManager.RegisterResource(path, texture);
    const auto ready = NLS::Tests::SynchronizeSceneForTest(scene, fixture.scene, options);
    EXPECT_EQ(ready.declaredTextureLookupCount, 1u);
    EXPECT_EQ(ready.syncTouchedPrimitiveCount, 2u);
    const auto visible = scene.GatherVisibleCommands({});
    EXPECT_EQ(visible.opaques.size(), 2u);
    for (const auto& entry : visible.opaques)
        EXPECT_EQ(entry.second.material->Get<NLS::Render::Texture2D*>("u_DiffuseMap"), texture);

    textureManager.UnloadResources();
    NLS::Core::ServiceLocator::Remove<NLS::Core::TextureManager>();
}

TEST(RenderSceneCacheTests, SharedDeclaredTexturePathIsResolvedOncePerSync)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_shared_declared_texture_path_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";

    NLS::Core::TextureManager textureManager;
    NLS::Core::TextureManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);
    NLS::Core::ServiceLocator::Provide<NLS::Core::TextureManager>(textureManager);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    const auto texturePath = std::string("Library/Artifacts/Hero/shared/textures/body-basecolor.ntex");
    const auto absoluteTexturePath = NLS::Core::TextureManager::ResolveResourcePath(texturePath);
    auto* texture = CreateReadyTestTexture();
    ASSERT_NE(texture, nullptr);
    texture->path = absoluteTexturePath;
    textureManager.RegisterResource(absoluteTexturePath, texture);

    constexpr size_t kMaterialCount = 48u;
    std::vector<std::unique_ptr<NLS::Render::Material>> materials;
    std::vector<NLS::Render::Mesh*> meshes;
    materials.reserve(kMaterialCount);
    meshes.reserve(kMaterialCount);

    NLS::Engine::Scene scene;
    for (size_t index = 0u; index < kMaterialCount; ++index)
    {
        auto material = std::make_unique<NLS::Render::Material>();
        material->SetShader(shader);
        material->path = "Library/Artifacts/Hero/shared/materials/body-" + std::to_string(index) + ".nmat";
        material->SetTextureResourcePath("u_DiffuseMap", texturePath);
        ASSERT_TRUE(material->IsValid());

        auto* mesh = CreateSingleMesh(0u);
        ASSERT_NE(mesh, nullptr);
        meshes.push_back(mesh);

        auto& object = scene.CreateGameObject("SharedTextureMaterial" + std::to_string(index));
        auto* meshFilter = object.AddComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = object.AddComponent<NLS::Engine::MeshRenderer>();
        ASSERT_NE(meshFilter, nullptr);
        ASSERT_NE(meshRenderer, nullptr);
        meshFilter->SetMesh(mesh);
        meshRenderer->SetMaterialPathHints({ material->path });
        meshRenderer->SetResolvedMaterialFromReference(0u, *material);

        materials.push_back(std::move(material));
    }

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    const auto stats = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);

    EXPECT_EQ(stats.declaredTextureLookupCount, kMaterialCount);
    EXPECT_EQ(stats.declaredTextureCacheMissCount, 1u);
    EXPECT_EQ(stats.declaredTextureCacheHitCount, kMaterialCount - 1u);
    EXPECT_EQ(stats.declaredTextureResourceScanCount, 1u);
    const auto visible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(visible.opaques.size(), kMaterialCount);
    for (const auto& entry : visible.opaques)
    {
        const auto* parameter = entry.second.material->GetParameterBlock().TryGet("u_DiffuseMap");
        ASSERT_NE(parameter, nullptr);
        ASSERT_EQ(parameter->type(), typeid(NLS::Render::Texture2D*));
        EXPECT_EQ(std::any_cast<NLS::Render::Texture2D*>(*parameter), texture);
    }

    for (auto* mesh : meshes)
        delete mesh;
    textureManager.UnloadResources();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    NLS::Core::ServiceLocator::Remove<NLS::Core::TextureManager>();
    NLS::Core::TextureManager::ProvideAssetPaths({}, {});
}

TEST(RenderSceneCacheTests, ResourceManagersReturnEquivalentCachedArtifactsForAsyncRequests)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_equivalent_async_artifact_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";
    NLS::Core::MaterialManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);
    NLS::Core::TextureManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);

    NLS::Core::MaterialManager materialManager;
    NLS::Core::TextureManager textureManager;

    const auto materialPath = std::string("Library/Artifacts/Hero/000000000000d101");
    const auto texturePath = std::string("Library/Artifacts/Hero/000000000000d102");
    const auto absoluteMaterialPath =
        NLS::Core::MaterialManager::ResolveResourcePath(materialPath);
    const auto absoluteTexturePath =
        NLS::Core::TextureManager::ResolveResourcePath(texturePath);

    auto* material = new NLS::Render::Material();
    material->path = absoluteMaterialPath;
    materialManager.RegisterResource(absoluteMaterialPath, material);

    auto* texture = CreateReadyTestTexture();
    ASSERT_NE(texture, nullptr);
    texture->path = absoluteTexturePath;
    textureManager.RegisterResource(absoluteTexturePath, texture);

    EXPECT_EQ(materialManager.RequestAsyncArtifact(materialPath, true), material)
        << "Dragging a prefab must reuse a material already cached under the equivalent absolute artifact path.";
    EXPECT_FALSE(materialManager.IsAsyncArtifactLoadPending(materialPath));
    EXPECT_FALSE(materialManager.IsAsyncArtifactLoadPending(absoluteMaterialPath));

    EXPECT_EQ(textureManager.RequestAsyncArtifact(texturePath, true), texture)
        << "Dragging a prefab must reuse a texture already cached under the equivalent absolute artifact path.";
    EXPECT_FALSE(textureManager.IsAsyncArtifactLoadPending(texturePath));
    EXPECT_FALSE(textureManager.IsAsyncArtifactLoadPending(absoluteTexturePath));

    materialManager.UnloadResources();
    textureManager.UnloadResources();
    NLS::Core::MaterialManager::ProvideAssetPaths({}, {});
    NLS::Core::TextureManager::ProvideAssetPaths({}, {});
}

TEST(RenderSceneCacheTests, MaterialManagerMoveResourceDropsOldEquivalentArtifactPath)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_material_move_equivalent_artifact_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";
    NLS::Core::MaterialManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);

    NLS::Core::MaterialManager materialManager;

    const auto oldPath = std::string("Library/Artifacts/Hero/000000000000a001");
    const auto newPath = std::string("Library/Artifacts/Hero/000000000000a002");
    const auto absoluteOldPath =
        NLS::Core::MaterialManager::ResolveResourcePath(oldPath);
    const auto absoluteNewPath =
        NLS::Core::MaterialManager::ResolveResourcePath(newPath);

    auto* material = new NLS::Render::Material();
    material->path = oldPath;
    materialManager.RegisterResource(oldPath, material);

    ASSERT_EQ(materialManager.FindRegisteredMaterialByEquivalentArtifactPath(absoluteOldPath), material);
    ASSERT_TRUE(materialManager.MoveResource(oldPath, newPath));

    EXPECT_EQ(material->path, newPath);
    EXPECT_EQ(materialManager.FindRegisteredMaterialByEquivalentArtifactPath(absoluteOldPath), nullptr);
    EXPECT_EQ(materialManager.FindRegisteredMaterialByEquivalentArtifactPath(absoluteNewPath), material);

    materialManager.UnloadResources();
    NLS::Core::MaterialManager::ProvideAssetPaths({}, {});
}

TEST(RenderSceneCacheTests, ResourceManagersTrackEquivalentPendingAsyncArtifactRequests)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();
    ScopedRenderSceneCacheJobSystem jobSystem(0u);
    ASSERT_TRUE(jobSystem.IsInitialized());

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_equivalent_pending_artifact_" + NLS::Guid::New().ToString()));
    const auto projectAssetsRoot = (root.Path() / "Project" / "Assets").string() + "/";
    const auto engineAssetsRoot = (root.Path() / "EngineAssets").string() + "/";
    NLS::Core::MaterialManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);
    NLS::Core::TextureManager::ProvideAssetPaths(projectAssetsRoot, engineAssetsRoot);

    NLS::Core::MaterialManager materialManager;
    NLS::Core::TextureManager textureManager;

    const auto materialPath = std::string("Library/Artifacts/Hero/000000000000d001");
    const auto texturePath = std::string("Library/Artifacts/Hero/000000000000d002");
    const auto absoluteMaterialPath =
        NLS::Core::MaterialManager::ResolveResourcePath(materialPath);
    const auto absoluteTexturePath =
        NLS::Core::TextureManager::ResolveResourcePath(texturePath);
    WriteMaterialArtifact(absoluteMaterialPath);
    WriteTextureArtifact(absoluteTexturePath);

    materialManager.RequestAsyncArtifact(absoluteMaterialPath, true);
    textureManager.RequestAsyncArtifact(absoluteTexturePath, true);

    EXPECT_TRUE(materialManager.IsAsyncArtifactLoadPending(materialPath))
        << "Pending material artifact requests must be visible through equivalent Library/absolute path aliases.";
    EXPECT_TRUE(textureManager.IsAsyncArtifactLoadPending(texturePath))
        << "Pending texture artifact requests must be visible through equivalent Library/absolute path aliases.";

    materialManager.CancelAsyncArtifact(materialPath);
    for (size_t attempt = 0; attempt < 32u; ++attempt)
    {
        textureManager.PumpAsyncLoadsForPaths({ texturePath }, 8u);
        if (!textureManager.IsAsyncArtifactLoadPending(absoluteTexturePath))
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_FALSE(textureManager.IsAsyncArtifactLoadPending(absoluteTexturePath))
        << "Preview-owned texture pumps must complete equivalent absolute-path requests when the preview tracks a Library path.";

    textureManager.RequestAsyncArtifact(absoluteTexturePath, true);
    textureManager.CancelAsyncArtifact(texturePath);
    for (size_t attempt = 0; attempt < 32u; ++attempt)
    {
        materialManager.PumpAsyncLoads(8u);
        textureManager.PumpAsyncLoads(8u);
        if (!materialManager.IsAsyncArtifactLoadPending(absoluteMaterialPath) &&
            !textureManager.IsAsyncArtifactLoadPending(absoluteTexturePath))
        {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    NLS::Core::MaterialManager::ProvideAssetPaths({}, {});
    NLS::Core::TextureManager::ProvideAssetPaths({}, {});
}

TEST(RenderSceneCacheTests, ResourceManagersScopePendingAsyncArtifactRequestsPerOwner)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to clear global async request state.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();
    ScopedRenderSceneCacheJobSystem jobSystem(0u);
    ASSERT_TRUE(jobSystem.IsInitialized());

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_owner_scoped_pending_artifact_" + NLS::Guid::New().ToString()));
    const auto meshPath = ContentAddressedArtifactPath(root.Path(), "owner-scoped:mesh:hero");
    const auto materialPath = ContentAddressedArtifactPath(root.Path(), "owner-scoped:material:hero");
    const auto texturePath = ContentAddressedArtifactPath(root.Path(), "owner-scoped:texture:hero");
    WriteCubeMeshArtifact(meshPath);
    WriteMaterialArtifact(materialPath);
    WriteTextureArtifact(texturePath);

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::MaterialManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();

    NLS::Core::MeshManager meshA;
    NLS::Core::MeshManager meshB;
    NLS::Core::MaterialManager materialA;
    NLS::Core::MaterialManager materialB;
    NLS::Core::TextureManager textureA;
    NLS::Core::TextureManager textureB;

    EXPECT_EQ(meshA.RequestAsyncArtifact(meshPath.string(), true), nullptr);
    EXPECT_EQ(meshB.RequestAsyncArtifact(meshPath.string(), true), nullptr);
    EXPECT_TRUE(meshA.IsAsyncArtifactLoadPending(meshPath.string()));
    EXPECT_TRUE(meshB.IsAsyncArtifactLoadPending(meshPath.string()))
        << "Preview and final prefab managers may request the same mesh artifact concurrently; one must not hide the other.";

    EXPECT_EQ(materialA.RequestAsyncArtifact(materialPath.string(), true), nullptr);
    EXPECT_EQ(materialB.RequestAsyncArtifact(materialPath.string(), true), nullptr);
    EXPECT_TRUE(materialA.IsAsyncArtifactLoadPending(materialPath.string()));
    EXPECT_TRUE(materialB.IsAsyncArtifactLoadPending(materialPath.string()))
        << "Material async requests are manager-owned even when their artifact paths are identical.";

    EXPECT_EQ(textureA.RequestAsyncArtifact(texturePath.string(), true), nullptr);
    EXPECT_EQ(textureB.RequestAsyncArtifact(texturePath.string(), true), nullptr);
    EXPECT_TRUE(textureA.IsAsyncArtifactLoadPending(texturePath.string()));
    EXPECT_TRUE(textureB.IsAsyncArtifactLoadPending(texturePath.string()))
        << "Texture async requests are manager-owned even when their artifact paths are identical.";

    for (size_t attempt = 0; attempt < 64u; ++attempt)
    {
        meshB.PumpAsyncLoads(8u);
        materialB.PumpAsyncLoads(8u);
        textureB.PumpAsyncLoads(8u);
        if (!meshB.IsAsyncArtifactLoadPending(meshPath.string()) &&
            !materialB.IsAsyncArtifactLoadPending(materialPath.string()) &&
            !textureB.IsAsyncArtifactLoadPending(texturePath.string()))
        {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    EXPECT_FALSE(meshB.IsAsyncArtifactLoadPending(meshPath.string()));
    EXPECT_TRUE(meshA.IsAsyncArtifactLoadPending(meshPath.string()))
        << "Pumping one manager must not consume another manager's same-path mesh request.";
    EXPECT_FALSE(materialB.IsAsyncArtifactLoadPending(materialPath.string()));
    EXPECT_TRUE(materialA.IsAsyncArtifactLoadPending(materialPath.string()))
        << "Pumping one manager must not consume another manager's same-path material request.";
    EXPECT_FALSE(textureB.IsAsyncArtifactLoadPending(texturePath.string()));
    EXPECT_TRUE(textureA.IsAsyncArtifactLoadPending(texturePath.string()))
        << "Pumping one manager must not consume another manager's same-path texture request.";

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::MaterialManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, ResourceManagersBoundPendingAsyncArtifactRequests)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect async request state.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_bounded_pending_artifact_" + NLS::Guid::New().ToString()));
    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();

    NLS::Core::MeshManager meshManager;
    NLS::Core::TextureManager textureManager;
    for (size_t index = 0u; index < 80u; ++index)
    {
        const auto meshPath = ContentAddressedArtifactPath(root.Path(), "bounded:mesh:" + std::to_string(index));
        WriteCubeMeshArtifact(meshPath);
        EXPECT_EQ(meshManager.RequestAsyncArtifact(meshPath.string(), true), nullptr);

        const auto texturePath = ContentAddressedArtifactPath(root.Path(), "bounded:texture:" + std::to_string(index));
        WriteTextureArtifact(texturePath);
        EXPECT_EQ(textureManager.RequestAsyncArtifact(texturePath.string(), true), nullptr);
    }

    EXPECT_LE(
        NLS::Core::MeshManager::GetPendingAsyncArtifactRequestCountForTesting(),
        NLS::Core::MeshManager::GetMaxPendingAsyncArtifactRequestCountForTesting());
    EXPECT_EQ(NLS::Core::TextureManager::GetMaxPendingAsyncArtifactRequestCountForTesting(), 32u);
    EXPECT_LE(
        NLS::Core::TextureManager::GetPendingAsyncArtifactRequestCountForTesting(),
        NLS::Core::TextureManager::GetMaxPendingAsyncArtifactRequestCountForTesting());
    EXPECT_TRUE(meshManager.IsAsyncArtifactLoadPending(ContentAddressedArtifactPath(root.Path(), "bounded:mesh:79").string()))
        << "Requests beyond the active async cap must stay observable as pending instead of looking like missing resources.";
    EXPECT_TRUE(textureManager.IsAsyncArtifactLoadPending(ContentAddressedArtifactPath(root.Path(), "bounded:texture:79").string()))
        << "Texture requests beyond the active async cap must stay observable as pending instead of looking like missing resources.";

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, ResourceManagersBoundTotalQueuedAsyncArtifactRequests)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect async request state.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_total_bounded_pending_artifact_" + NLS::Guid::New().ToString()));
    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();

    NLS::Core::MeshManager meshManager;
    NLS::Core::TextureManager textureManager;
    for (size_t index = 0u; index < 320u; ++index)
    {
        const auto meshPath = ContentAddressedArtifactPath(root.Path(), "total-bounded:mesh:" + std::to_string(index));
        WriteCubeMeshArtifact(meshPath);
        EXPECT_EQ(meshManager.RequestAsyncArtifact(meshPath.string(), true), nullptr);

        const auto texturePath = ContentAddressedArtifactPath(root.Path(), "total-bounded:texture:" + std::to_string(index));
        WriteTextureArtifact(texturePath);
        EXPECT_EQ(textureManager.RequestAsyncArtifact(texturePath.string(), true), nullptr);
    }

    EXPECT_LE(NLS::Core::MeshManager::GetTotalAsyncArtifactRequestCountForTesting(), 256u)
        << "Large prefab drags must not enqueue an unbounded number of mesh artifact records.";
    EXPECT_LE(NLS::Core::TextureManager::GetTotalAsyncArtifactRequestCountForTesting(), 256u)
        << "Large prefab drags must not enqueue an unbounded number of texture artifact records.";

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, ResourceManagersBoundGlobalActiveAsyncArtifactRequestsAcrossOwners)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect async request state.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_global_active_pending_artifact_" + NLS::Guid::New().ToString()));
    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();

    std::vector<std::unique_ptr<NLS::Core::MeshManager>> meshManagers;
    std::vector<std::unique_ptr<NLS::Core::TextureManager>> textureManagers;
    meshManagers.reserve(80u);
    textureManagers.reserve(80u);

    for (size_t index = 0u; index < 80u; ++index)
    {
        auto meshManager = std::make_unique<NLS::Core::MeshManager>();
        const auto meshPath = ContentAddressedArtifactPath(root.Path(), "global-active:mesh:" + std::to_string(index));
        WriteCubeMeshArtifact(meshPath);
        EXPECT_EQ(meshManager->RequestAsyncArtifact(meshPath.string(), true), nullptr);
        meshManagers.push_back(std::move(meshManager));

        auto textureManager = std::make_unique<NLS::Core::TextureManager>();
        const auto texturePath = ContentAddressedArtifactPath(root.Path(), "global-active:texture:" + std::to_string(index));
        WriteTextureArtifact(texturePath);
        EXPECT_EQ(textureManager->RequestAsyncArtifact(texturePath.string(), true), nullptr);
        textureManagers.push_back(std::move(textureManager));
    }

    EXPECT_LE(
        NLS::Core::MeshManager::GetPendingAsyncArtifactRequestCountForTesting(),
        NLS::Core::MeshManager::GetMaxPendingAsyncArtifactRequestCountForTesting())
        << "Mesh artifact loading must use a global active cap so many preview owners cannot fill the editor background queue.";
    EXPECT_EQ(NLS::Core::TextureManager::GetMaxPendingAsyncArtifactRequestCountForTesting(), 32u);
    EXPECT_LE(
        NLS::Core::TextureManager::GetPendingAsyncArtifactRequestCountForTesting(),
        NLS::Core::TextureManager::GetMaxPendingAsyncArtifactRequestCountForTesting())
        << "Texture artifact loading must use a global active cap so many preview owners cannot fill the editor background queue.";
    EXPECT_EQ(NLS::Core::MeshManager::GetTotalAsyncArtifactRequestCountForTesting(), 80u);
    EXPECT_EQ(NLS::Core::TextureManager::GetTotalAsyncArtifactRequestCountForTesting(), 80u);

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, CancelAsyncArtifactDoesNotConsumeSharedMeshOrTextureInterest)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect async request state.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_cancel_shared_interest_artifact_" + NLS::Guid::New().ToString()));
    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();

    const auto meshPath = ContentAddressedArtifactPath(root.Path(), "cancel-shared:mesh:hero");
    WriteCubeMeshArtifact(meshPath);
    NLS::Core::MeshManager meshManager;
    EXPECT_EQ(meshManager.RequestAsyncArtifact(meshPath.string(), false), nullptr);
    EXPECT_EQ(meshManager.RequestAsyncArtifact(meshPath.string(), true), nullptr);
    meshManager.CancelAsyncArtifact(meshPath.string());
    meshManager.CancelAsyncArtifact(meshPath.string());
    EXPECT_TRUE(meshManager.IsAsyncArtifactLoadPending(meshPath.string()))
        << "Preview cleanup must not cancel shared/final mesh interest by repeating path-only cancellation.";

    const auto texturePath = ContentAddressedArtifactPath(root.Path(), "cancel-shared:texture:hero");
    WriteTextureArtifact(texturePath);
    NLS::Core::TextureManager textureManager;
    EXPECT_EQ(textureManager.RequestAsyncArtifact(texturePath.string(), false), nullptr);
    EXPECT_EQ(textureManager.RequestAsyncArtifact(texturePath.string(), true), nullptr);
    textureManager.CancelAsyncArtifact(texturePath.string());
    textureManager.CancelAsyncArtifact(texturePath.string());
    EXPECT_TRUE(textureManager.IsAsyncArtifactLoadPending(texturePath.string()))
        << "Preview cleanup must not cancel shared/final texture interest by repeating path-only cancellation.";

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, TextureManagerCancelAsyncArtifactCanReleaseSharedInterest)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect async request state.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_cancel_explicit_shared_texture_" + NLS::Guid::New().ToString()));
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();

    NLS::Core::TextureManager textureManager;
    std::filesystem::path queuedTexturePath;
    for (size_t index = 0u; index < 80u; ++index)
    {
        const auto texturePath = ContentAddressedArtifactPath(
            root.Path(),
            "explicit-shared:texture:" + std::to_string(index));
        WriteTextureArtifact(texturePath);
        EXPECT_EQ(textureManager.RequestAsyncArtifact(texturePath.string(), false), nullptr);
        queuedTexturePath = texturePath;
    }

    ASSERT_TRUE(textureManager.IsAsyncArtifactLoadPending(queuedTexturePath.string()));
    textureManager.CancelAsyncArtifact(queuedTexturePath.string(), false);
    EXPECT_FALSE(textureManager.IsAsyncArtifactLoadPending(queuedTexturePath.string()))
        << "Scene-load cleanup must be able to release shared texture interest that it registered.";

    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, TextureManagerCancellationRemainsVisibleDuringCompletion)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to synchronize async completion.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();
    ScopedRenderSceneCacheJobSystem jobSystem(1u);
    ASSERT_TRUE(jobSystem.IsInitialized());

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_cancel_completing_texture_" + NLS::Guid::New().ToString()));
    const auto texturePath = ContentAddressedArtifactPath(root.Path(), "cancel-completing:texture");
    WriteTextureArtifact(texturePath);

    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager textureManager;
    bool enteredCompletion = false;
    bool pendingDuringCompletion = false;
    NLS::Core::TextureManager::SetBeforeAsyncArtifactCompletionForTesting([&]()
    {
        enteredCompletion = true;
        pendingDuringCompletion = textureManager.IsAsyncArtifactLoadPending(texturePath.string());
        textureManager.CancelAsyncArtifact(texturePath.string(), true);
    });

    EXPECT_EQ(textureManager.RequestAsyncArtifact(texturePath.string(), true), nullptr);
    for (size_t attempt = 0u; attempt < 1000u && !enteredCompletion; ++attempt)
    {
        textureManager.PumpAsyncLoads(1u);
        if (!enteredCompletion)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    NLS::Core::TextureManager::SetBeforeAsyncArtifactCompletionForTesting({});
    EXPECT_TRUE(enteredCompletion);
    EXPECT_TRUE(pendingDuringCompletion)
        << "A request being converted into a runtime texture must remain visible to cancellation.";
    EXPECT_FALSE(textureManager.IsAsyncArtifactLoadPending(texturePath.string()));
    EXPECT_FALSE(textureManager.IsAsyncArtifactLoadFailed(texturePath.string()));
    EXPECT_EQ(textureManager.GetArtifactResource(texturePath.string(), false), nullptr);

    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, ClearingAsyncArtifactStateDrainsMeshAndTextureWorkersForTesting)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect async request state.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_clear_drains_workers_artifact_" + NLS::Guid::New().ToString()));
    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();

    NLS::Core::MeshManager meshManager;
    NLS::Core::TextureManager textureManager;
    for (size_t index = 0u; index < 8u; ++index)
    {
        const auto meshPath = ContentAddressedArtifactPath(root.Path(), "clear-drains:mesh:" + std::to_string(index));
        WriteCubeMeshArtifact(meshPath);
        EXPECT_EQ(meshManager.RequestAsyncArtifact(meshPath.string(), true), nullptr);

        const auto texturePath = ContentAddressedArtifactPath(root.Path(), "clear-drains:texture:" + std::to_string(index));
        WriteTextureArtifact(texturePath);
        EXPECT_EQ(textureManager.RequestAsyncArtifact(texturePath.string(), true), nullptr);
    }

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
    EXPECT_TRUE(NLS::Core::MeshManager::WaitForAsyncArtifactWorkersForTesting());
    EXPECT_TRUE(NLS::Core::TextureManager::WaitForAsyncArtifactWorkersForTesting());
#endif
}

TEST(RenderSceneCacheTests, ResourceManagersBoundPendingAsyncArtifactRequestsPerOwner)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect async request state.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_owner_bounded_pending_artifact_" + NLS::Guid::New().ToString()));
    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::MaterialManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();

    NLS::Core::MeshManager meshOwnerA;
    NLS::Core::MeshManager meshOwnerB;
    NLS::Core::MaterialManager materialOwnerA;
    NLS::Core::MaterialManager materialOwnerB;
    NLS::Core::TextureManager textureOwnerA;
    NLS::Core::TextureManager textureOwnerB;

    for (size_t index = 0u; index < 64u; ++index)
    {
        const auto meshPath = ContentAddressedArtifactPath(root.Path(), "owner-bounded:a:mesh:" + std::to_string(index));
        WriteCubeMeshArtifact(meshPath);
        EXPECT_EQ(meshOwnerA.RequestAsyncArtifact(meshPath.string(), true), nullptr);

        const auto materialPath = ContentAddressedArtifactPath(root.Path(), "owner-bounded:a:material:" + std::to_string(index));
        WriteMaterialArtifact(materialPath);
        EXPECT_EQ(materialOwnerA.RequestAsyncArtifact(materialPath.string(), true), nullptr);

        const auto texturePath = ContentAddressedArtifactPath(root.Path(), "owner-bounded:a:texture:" + std::to_string(index));
        WriteTextureArtifact(texturePath);
        EXPECT_EQ(textureOwnerA.RequestAsyncArtifact(texturePath.string(), true), nullptr);
    }

    const auto meshPathB = ContentAddressedArtifactPath(root.Path(), "owner-bounded:b:mesh:hero");
    const auto materialPathB = ContentAddressedArtifactPath(root.Path(), "owner-bounded:b:material:hero");
    const auto texturePathB = ContentAddressedArtifactPath(root.Path(), "owner-bounded:b:texture:hero");
    WriteCubeMeshArtifact(meshPathB);
    WriteMaterialArtifact(materialPathB);
    WriteTextureArtifact(texturePathB);

    EXPECT_EQ(meshOwnerB.RequestAsyncArtifact(meshPathB.string(), true), nullptr);
    EXPECT_TRUE(meshOwnerB.IsAsyncArtifactLoadPending(meshPathB.string()))
        << "A full preview/scene owner must not make another owner treat required mesh work as permanently unavailable.";

    EXPECT_EQ(materialOwnerB.RequestAsyncArtifact(materialPathB.string(), true), nullptr);
    EXPECT_TRUE(materialOwnerB.IsAsyncArtifactLoadPending(materialPathB.string()))
        << "A full preview/scene owner must not make another owner treat required material work as permanently unavailable.";

    EXPECT_EQ(textureOwnerB.RequestAsyncArtifact(texturePathB.string(), true), nullptr);
    EXPECT_TRUE(textureOwnerB.IsAsyncArtifactLoadPending(texturePathB.string()))
        << "A full preview/scene owner must not make another owner treat required texture work as permanently unavailable.";

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::MaterialManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, DestroyedResourceManagersReleasePendingAsyncArtifactRequests)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect async request state.";
#else
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_destroyed_owner_pending_artifact_" + NLS::Guid::New().ToString()));
    const auto meshPath = ContentAddressedArtifactPath(root.Path(), "destroyed-owner:mesh");
    const auto materialPath = ContentAddressedArtifactPath(root.Path(), "destroyed-owner:material");
    const auto texturePath = ContentAddressedArtifactPath(root.Path(), "destroyed-owner:texture");
    WriteCubeMeshArtifact(meshPath);
    WriteMaterialArtifact(materialPath);
    WriteTextureArtifact(texturePath);

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::MaterialManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();

    {
        NLS::Core::MeshManager meshManager;
        NLS::Core::MaterialManager materialManager;
        NLS::Core::TextureManager textureManager;
        EXPECT_EQ(meshManager.RequestAsyncArtifact(meshPath.string(), true), nullptr);
        EXPECT_EQ(materialManager.RequestAsyncArtifact(materialPath.string(), true), nullptr);
        EXPECT_EQ(textureManager.RequestAsyncArtifact(texturePath.string(), true), nullptr);
        ASSERT_EQ(NLS::Core::MeshManager::GetTotalAsyncArtifactRequestCountForTesting(), 1u);
        ASSERT_EQ(NLS::Core::MaterialManager::GetTotalAsyncArtifactRequestCountForTesting(), 1u);
        ASSERT_EQ(NLS::Core::TextureManager::GetTotalAsyncArtifactRequestCountForTesting(), 1u);
    }

    EXPECT_EQ(NLS::Core::MeshManager::GetTotalAsyncArtifactRequestCountForTesting(), 0u);
    EXPECT_EQ(NLS::Core::MaterialManager::GetTotalAsyncArtifactRequestCountForTesting(), 0u);
    EXPECT_EQ(NLS::Core::TextureManager::GetTotalAsyncArtifactRequestCountForTesting(), 0u);

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::MaterialManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::TextureManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, MissingMaterialPathStillUsesDefaultMaterial)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("NoMaterialPath");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    const auto stats = NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);
    const auto visible = renderScene.GatherVisibleCommands({});

    EXPECT_EQ(stats.rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.material, defaultMaterial.CaptureRenderSnapshot().get());

    delete mesh;
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RenderSceneCacheTests, ExplicitMaterialPathUsesDefaultMaterialOnlyWhenFallbackEnabled)
{
    NLS::Engine::PersistentManager::Instance().Clear();
    EnsureRenderSceneTestDriver();

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material defaultMaterial;
    defaultMaterial.SetShader(shader);
    ASSERT_TRUE(defaultMaterial.IsValid());

    auto* mesh = CreateSingleMesh(0u);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("PendingMaterialPath");
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(mesh);
    meshRenderer->SetMaterialPaths({"Library/ArtifactDB/MissingPendingSceneLoadMaterial.mat"});

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &defaultMaterial;

    EXPECT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 0u);
    EXPECT_TRUE(renderScene.GatherVisibleCommands({}).opaques.empty());

    syncOptions.allowDefaultMaterialForUnresolvedExplicitMaterials = true;
    EXPECT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 1u);
    const auto visible = renderScene.GatherVisibleCommands({});

    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.material, defaultMaterial.CaptureRenderSnapshot().get());

    delete mesh;
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RenderSceneCacheTests, BitsetVisibilityTracksPrimitiveAndMeshResults)
{
    ManyPrimitiveFixture fixture(9u);
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 9u);

    auto frustum = CreateForwardFrustum();
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.frustum = &frustum;
    visibilityOptions.cameraPosition = {};

    const auto snapshot = renderScene.EvaluateVisibilityForTesting(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    const auto visible = renderScene.GatherVisibleCommands(visibilityOptions);

    ASSERT_EQ(snapshot.primitiveBits.size(), 1u);
    ASSERT_EQ(snapshot.meshBits.size(), 1u);
    EXPECT_EQ(snapshot.primitiveCount, 9u);
    EXPECT_EQ(snapshot.visiblePrimitiveCount, 6u);
    EXPECT_EQ(snapshot.visibleMeshCount, 6u);
    EXPECT_EQ(visible.opaques.size(), snapshot.visibleMeshCount);
    EXPECT_EQ(snapshot.primitiveBits[0] & (1ull << 0u), 0u);
    EXPECT_NE(snapshot.primitiveBits[0] & (1ull << 1u), 0u);
    EXPECT_NE(snapshot.meshBits[0] & (1ull << 1u), 0u);
}

TEST(RenderSceneCacheTests, TransientRenderSuppressionHidesMeshWithoutChangingGameObjectActiveState)
{
    RenderableFixture fixture;
    ASSERT_NE(fixture.meshRenderer, nullptr);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 1u);
    auto visible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(visible.opaques.size(), 1u);

    auto* owner = fixture.meshRenderer->gameobject();
    ASSERT_NE(owner, nullptr);
    ASSERT_TRUE(owner->IsSelfActive());
    fixture.meshRenderer->SetTransientRenderingSuppressed(true);
    EXPECT_TRUE(owner->IsSelfActive())
        << "Render-only suppression must not mutate serialized GameObject active state.";

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 0u)
        << "Render-only suppression should skip retained primitive synchronization.";
    visible = renderScene.GatherVisibleCommands({});
    EXPECT_TRUE(visible.opaques.empty());

    fixture.meshRenderer->SetTransientRenderingSuppressed(false);
    EXPECT_TRUE(owner->IsSelfActive());

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 1u)
        << "Restoring render-only suppression should rebuild the retained command after the primitive was skipped.";
    visible = renderScene.GatherVisibleCommands({});
    ASSERT_EQ(visible.opaques.size(), 1u);
}

TEST(RenderSceneCacheTests, TransientRenderSuppressionRemovesPrimitiveFromRetainedSyncSet)
{
    RenderableFixture fixture;
    ASSERT_NE(fixture.meshRenderer, nullptr);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 1u);
    ASSERT_EQ(renderScene.GetPrimitiveCount(), 1u);

    fixture.meshRenderer->SetTransientRenderingSuppressed(true);

    const auto suppressedStats = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions);
    EXPECT_EQ(suppressedStats.syncTouchedPrimitiveCount, 0u);
    EXPECT_EQ(suppressedStats.removedPrimitiveCount, 1u);
    EXPECT_EQ(renderScene.GetPrimitiveCount(), 0u);
    EXPECT_TRUE(renderScene.GatherVisibleCommands({}).opaques.empty());

    const auto steadySuppressedStats = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions);
    EXPECT_EQ(steadySuppressedStats.syncTouchedPrimitiveCount, 0u);
    EXPECT_EQ(steadySuppressedStats.removedPrimitiveCount, 0u);
    EXPECT_EQ(steadySuppressedStats.rebuiltCachedCommandCount, 0u);
    EXPECT_EQ(renderScene.GetPrimitiveCount(), 0u);

    fixture.meshRenderer->SetTransientRenderingSuppressed(false);

    const auto restoredStats = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions);
    EXPECT_EQ(restoredStats.addedPrimitiveCount, 1u);
    EXPECT_EQ(restoredStats.rebuiltCachedCommandCount, 1u);
    EXPECT_EQ(renderScene.GetPrimitiveCount(), 1u);
    EXPECT_EQ(renderScene.GatherVisibleCommands({}).opaques.size(), 1u);
}

TEST(RenderSceneCacheTests, SerialAndParallelVisibilityProduceEquivalentQueues)
{
    ScopedRenderSceneCacheTaskGraph taskGraph(2u);
    ASSERT_TRUE(taskGraph.IsInitialized());

    ManyPrimitiveFixture fixture(192u, true);
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 192u);

    auto frustum = CreateForwardFrustum();
    NLS::Engine::LargeSceneSettings largeSceneSettings;
    largeSceneSettings.enableSpatialIndex = false;
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.frustum = &frustum;
    visibilityOptions.cameraPosition = {};
    visibilityOptions.largeSceneSettings = &largeSceneSettings;

    const auto serialSnapshot = renderScene.EvaluateVisibilityForTesting(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    const auto parallelSnapshot = renderScene.EvaluateVisibilityForTesting(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Parallel);
    auto serialQueues = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    auto parallelQueues = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Parallel);

    const bool parallelVisibilityWorkersAvailable =
        NLS::Base::GetGlobalTaskGraph().GetWorkerCount() > 1u;
    EXPECT_FALSE(serialSnapshot.usedParallelEvaluation);
    if (parallelVisibilityWorkersAvailable)
    {
        EXPECT_TRUE(parallelSnapshot.usedParallelEvaluation);
    }
    else
    {
        // The visibility pass falls back to the serial path when the rendering
        // budget only exposes one worker, so the equivalence checks below still
        // apply but parallel evaluation cannot be observed.
        EXPECT_FALSE(parallelSnapshot.usedParallelEvaluation);
    }
    EXPECT_EQ(serialSnapshot.primitiveBits, parallelSnapshot.primitiveBits);
    EXPECT_EQ(serialSnapshot.meshBits, parallelSnapshot.meshBits);
    EXPECT_EQ(serialSnapshot.visiblePrimitiveCount, parallelSnapshot.visiblePrimitiveCount);
    EXPECT_EQ(serialSnapshot.visibleMeshCount, parallelSnapshot.visibleMeshCount);
    EXPECT_EQ(serialQueues.opaques.size(), parallelQueues.opaques.size());
    EXPECT_EQ(serialQueues.decals.size(), parallelQueues.decals.size());
    EXPECT_EQ(serialQueues.transparents.size(), parallelQueues.transparents.size());
    EXPECT_FALSE(serialQueues.decals.empty());
    EXPECT_FALSE(serialQueues.transparents.empty());
    if (parallelVisibilityWorkersAvailable)
    {
        EXPECT_GT(
            renderScene.GetLastLargeSceneTelemetryForTesting().parallelVisibilityTimeNs,
            0u);
    }
    EXPECT_EQ(ExtractMeshes(serialQueues), ExtractMeshes(parallelQueues));
}

TEST(RenderSceneCacheTests, AutoVisibilityStaysSerialUntilTaskGraphStarts)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Base::ResetGlobalTaskGraphForTesting();
#endif
    ManyPrimitiveFixture fixture(1152u);
    NLS::Engine::RenderScene renderScene;

    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 1152u);

    auto frustum = CreateForwardFrustum();
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.frustum = &frustum;
    visibilityOptions.cameraPosition = {};

    const auto autoSnapshot = renderScene.EvaluateVisibilityForTesting(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Auto);
    const auto serialSnapshot = renderScene.EvaluateVisibilityForTesting(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);

    EXPECT_FALSE(autoSnapshot.usedParallelEvaluation);
    EXPECT_EQ(autoSnapshot.primitiveBits, serialSnapshot.primitiveBits);
    EXPECT_EQ(autoSnapshot.meshBits, serialSnapshot.meshBits);
    EXPECT_EQ(autoSnapshot.visiblePrimitiveCount, serialSnapshot.visiblePrimitiveCount);
    EXPECT_EQ(autoSnapshot.visibleMeshCount, serialSnapshot.visibleMeshCount);
}

TEST(RenderSceneCacheTests, MeshBitsetCanCullIndividualImportedPrefabNodes)
{
    RenderableFixture fixture;
    auto* farMesh = CreateFarMesh();

    auto& farObject = fixture.scene.CreateGameObject("FarImportedNode");
    auto* farMeshFilter = farObject.AddComponent<NLS::Engine::MeshFilter>();
    auto* farMeshRenderer = farObject.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(farMeshFilter, nullptr);
    ASSERT_NE(farMeshRenderer, nullptr);
    farMeshFilter->SetMesh(farMesh);
    farMeshRenderer->FillWithMaterial(fixture.material);

    fixture.meshRenderer->SetFrustumBehaviour(
        NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MESHES);
    farMeshRenderer->SetFrustumBehaviour(
        NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MESHES);
    fixture.meshRenderer->FillWithMaterial(fixture.material);
    fixture.meshRenderer->gameobject()->GetTransform()->SetWorldPosition({0.0f, 0.0f, -6.0f});

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 2u);

    auto frustum = CreateForwardFrustum();
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.frustum = &frustum;
    visibilityOptions.cameraPosition = {};

    const auto snapshot = renderScene.EvaluateVisibilityForTesting(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    const auto visible = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);

    ASSERT_EQ(snapshot.primitiveBits.size(), 1u);
    ASSERT_EQ(snapshot.meshBits.size(), 1u);
    EXPECT_EQ(snapshot.visiblePrimitiveCount, 1u);
    EXPECT_EQ(snapshot.visibleMeshCount, 1u);
    EXPECT_NE(snapshot.primitiveBits[0] & 1ull, 0u);
    EXPECT_EQ(snapshot.primitiveBits[0] & (1ull << 1u), 0u);
    EXPECT_NE(snapshot.meshBits[0] & 1ull, 0u);
    EXPECT_EQ(snapshot.meshBits[0] & (1ull << 1u), 0u);
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.mesh, fixture.mesh);

    delete farMesh;
}

TEST(RenderSceneCacheTests, PickablePrimitiveDrawSourcesUseLastVisibleHandles)
{
    RenderableFixture fixture;
    auto* farMesh = CreateFarMesh();

    auto& farObject = fixture.scene.CreateGameObject("FarPickableNode");
    auto* farMeshFilter = farObject.AddComponent<NLS::Engine::MeshFilter>();
    auto* farMeshRenderer = farObject.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(farMeshFilter, nullptr);
    ASSERT_NE(farMeshRenderer, nullptr);
    farMeshFilter->SetMesh(farMesh);
    farMeshRenderer->FillWithMaterial(fixture.material);

    fixture.meshRenderer->SetFrustumBehaviour(
        NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
    farMeshRenderer->SetFrustumBehaviour(
        NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
    fixture.meshRenderer->gameobject()->GetTransform()->SetWorldPosition({0.0f, 0.0f, -6.0f});

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 2u);

    auto frustum = CreateForwardFrustum();
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.frustum = &frustum;
    visibilityOptions.cameraPosition = {};
    const auto visible = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);

    ASSERT_EQ(visible.opaques.size(), 1u);
    ASSERT_EQ(renderScene.GetLastVisiblePrimitiveHandles().size(), 1u);

    const auto sources = renderScene.CreatePickablePrimitiveDrawSourcesForHandles(
        renderScene.GetLastVisiblePrimitiveHandles());

    ASSERT_EQ(sources.size(), 1u);
    EXPECT_EQ(sources.front().ownerInstanceId, fixture.meshRenderer->gameobject()->GetInstanceID());
    EXPECT_EQ(sources.front().mesh, fixture.mesh);
    EXPECT_EQ(sources.front().stateMask.mask, fixture.material.GenerateStateMask().mask);

    delete farMesh;
}

TEST(RenderSceneCacheTests, GatherVisibleCommandsAppliesImportedHierarchyHLODMetadata)
{
    RenderableFixture fixture;
    auto* childMeshB = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 1.0f});
    auto* proxyMesh = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 3.0f});

    auto& cluster = fixture.scene.CreateGameObject("ImportedCluster");
    cluster.SetSourceObjectKey("node/cluster");
    cluster.SetLargeSceneHLODMetadata(std::string(
        "{\"children\":[\"node/childA\",\"node/childB\"],"
        "\"clusterKey\":\"node/cluster\","
        "\"proxySubAssetKey\":\"hlod-proxy:node/cluster\","
        "\"source\":\"imported-hierarchy\"}"));

    auto* childA = fixture.meshRenderer->gameobject();
    ASSERT_NE(childA, nullptr);
    childA->SetName("ChildA");
    childA->SetParent(cluster);
    childA->SetSourceObjectKey("node/childA");

    auto& childB = fixture.scene.CreateGameObject("ChildB");
    childB.SetParent(cluster);
    childB.SetSourceObjectKey("node/childB");
    auto* childBFilter = childB.AddComponent<NLS::Engine::MeshFilter>();
    auto* childBRenderer = childB.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(childBFilter, nullptr);
    ASSERT_NE(childBRenderer, nullptr);
    childBFilter->SetMesh(childMeshB);
    childBRenderer->FillWithMaterial(fixture.material);

    auto& proxy = fixture.scene.CreateGameObject("__HLODProxy_Cluster");
    proxy.SetParent(cluster);
    proxy.SetActive(false);
    proxy.SetSourceObjectKey("hlod-proxy:node/cluster");
    auto* proxyFilter = proxy.AddComponent<NLS::Engine::MeshFilter>();
    auto* proxyRenderer = proxy.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(proxyFilter, nullptr);
    ASSERT_NE(proxyRenderer, nullptr);
    proxyFilter->SetMesh(proxyMesh);
    proxyRenderer->FillWithMaterial(fixture.material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::LargeSceneSettings largeSceneSettings;
    largeSceneSettings.enableSpatialIndex = false;
    largeSceneSettings.enableHLOD = true;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    syncOptions.largeSceneSettings = &largeSceneSettings;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 3u);

    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.cameraPosition = {0.0f, 0.0f, 500.0f};
    visibilityOptions.largeSceneSettings = &largeSceneSettings;

    const auto visible = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    const auto telemetry = renderScene.GetLastLargeSceneTelemetryForTesting();

    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.mesh, proxyMesh);
    EXPECT_EQ(telemetry.culledByReason[
        static_cast<size_t>(NLS::Engine::CullReason::HLODChildSuppressed)], 2u);
    EXPECT_EQ(telemetry.activeHLODClusterCount, 1u);

    delete childMeshB;
    delete proxyMesh;
}

TEST(RenderSceneCacheTests, ImportedHierarchyHLODUsesWorldBoundsForSelection)
{
    RenderableFixture fixture;
    auto* childMeshB = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 1.0f});
    auto* proxyMesh = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 3.0f});

    auto& cluster = fixture.scene.CreateGameObject("ImportedCluster");
    cluster.SetSourceObjectKey("node/cluster");
    cluster.SetLargeSceneHLODMetadata(std::string(
        "{\"children\":[\"node/childA\",\"node/childB\"],"
        "\"clusterKey\":\"node/cluster\","
        "\"proxySubAssetKey\":\"hlod-proxy:node/cluster\","
        "\"source\":\"imported-hierarchy\"}"));

    auto* childA = fixture.meshRenderer->gameobject();
    ASSERT_NE(childA, nullptr);
    childA->SetName("ChildA");
    childA->SetParent(cluster);
    childA->SetSourceObjectKey("node/childA");
    childA->GetTransform()->SetWorldPosition({-100.0f, 0.0f, 0.0f});

    auto& childB = fixture.scene.CreateGameObject("ChildB");
    childB.SetParent(cluster);
    childB.SetSourceObjectKey("node/childB");
    childB.GetTransform()->SetWorldPosition({100.0f, 0.0f, 0.0f});
    auto* childBFilter = childB.AddComponent<NLS::Engine::MeshFilter>();
    auto* childBRenderer = childB.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(childBFilter, nullptr);
    ASSERT_NE(childBRenderer, nullptr);
    childBFilter->SetMesh(childMeshB);
    childBRenderer->FillWithMaterial(fixture.material);

    auto& proxy = fixture.scene.CreateGameObject("__HLODProxy_Cluster");
    proxy.SetParent(cluster);
    proxy.SetActive(false);
    proxy.SetSourceObjectKey("hlod-proxy:node/cluster");
    auto* proxyFilter = proxy.AddComponent<NLS::Engine::MeshFilter>();
    auto* proxyRenderer = proxy.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(proxyFilter, nullptr);
    ASSERT_NE(proxyRenderer, nullptr);
    proxyFilter->SetMesh(proxyMesh);
    proxyRenderer->FillWithMaterial(fixture.material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::LargeSceneSettings largeSceneSettings;
    largeSceneSettings.enableSpatialIndex = false;
    largeSceneSettings.enableHLOD = true;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    syncOptions.largeSceneSettings = &largeSceneSettings;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 3u);

    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.cameraPosition = {0.0f, 0.0f, 500.0f};
    visibilityOptions.largeSceneSettings = &largeSceneSettings;

    const auto visible = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    const auto telemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    const auto meshes = ExtractMeshes(visible);

    ASSERT_EQ(meshes.size(), 2u);
    EXPECT_NE(std::find(meshes.begin(), meshes.end(), fixture.mesh), meshes.end());
    EXPECT_NE(std::find(meshes.begin(), meshes.end(), childMeshB), meshes.end());
    EXPECT_EQ(std::find(meshes.begin(), meshes.end(), proxyMesh), meshes.end());
    EXPECT_EQ(telemetry.culledByReason[
        static_cast<size_t>(NLS::Engine::CullReason::HLODChildSuppressed)], 0u);
    EXPECT_EQ(telemetry.activeHLODClusterCount, 0u);

    delete childMeshB;
    delete proxyMesh;
}

TEST(RenderSceneCacheTests, RealGeneratedPrefabHlodMetadataDrivesDistantAndNearVisibility)
{
    RenderableFixture fixture;
    // The fixture actor would add an unrelated draw; keep the scene deterministic.
    fixture.meshRenderer->gameobject()->SetActive(false);

    using namespace NLS::Render;

    ImportedScene scene;
    scene.sourceAssetId = NLS::Core::AssetId(
        NLS::Guid::Parse("61616161-6161-4161-8161-616161616161"));
    scene.sceneKey = "GeneratedPrefabHlod";
    scene.nodes.push_back({"node/root", "Root", "", "", ""});
    scene.nodes.push_back({"node/cluster", "Cluster", "node/root", "", ""});
    scene.materials.push_back({"material/body", "BodyMaterial"});

    const auto addChild = [&scene](const uint32_t index)
    {
        const auto nodeKey = "node/child" + std::to_string(index);
        const auto meshKey = "mesh/child" + std::to_string(index);
        scene.nodes.push_back({nodeKey, "Child" + std::to_string(index), "node/cluster", meshKey, ""});
        ImportedScenePrimitive primitive;
        primitive.materialKey = "material/body";
        ImportedSceneNamedRecord mesh;
        mesh.sourceKey = meshKey;
        mesh.name = nodeKey;
        mesh.primitives.push_back(primitive);
        scene.meshes.push_back(std::move(mesh));
    };
    for (uint32_t index = 0u; index < 4u; ++index)
        addChild(index);

    NLS::Core::ArtifactManifest manifest;
    manifest.sourceAssetId = scene.sourceAssetId;
    manifest.primarySubAssetKey = "prefab:GeneratedPrefabHlod";
    manifest.subAssets.push_back({scene.sourceAssetId, "prefab:GeneratedPrefabHlod",
        NLS::Core::ArtifactType::Prefab, "prefab", "editor", "prefab-path", "prefab-hash"});
    manifest.subAssets.push_back({scene.sourceAssetId, "material:material/body",
        NLS::Core::ArtifactType::Material, "material", "editor", "material-path", "material-hash"});
    for (uint32_t index = 0u; index < 4u; ++index)
        manifest.subAssets.push_back({scene.sourceAssetId, "mesh:mesh/child" + std::to_string(index),
            NLS::Core::ArtifactType::Mesh, "mesh", "editor",
            "mesh-path-" + std::to_string(index), "mesh-hash-" + std::to_string(index)});

    const auto plans = BuildImportedHlodProxyClusterPlans(scene);
    ASSERT_EQ(plans.size(), 1u) << "Four opaque children of one material form one cluster.";
    for (const auto& plan : plans)
        manifest.subAssets.push_back({scene.sourceAssetId, BuildHlodProxySubAssetKey(plan.clusterKey),
            NLS::Core::ArtifactType::Mesh, "mesh", "editor",
            "proxy-path", "proxy-hash"});

    const auto prefab = NLS::Engine::BuildGeneratedModelPrefab(
        scene,
        GenerateSceneSubAssets(scene),
        manifest);
    ASSERT_FALSE(prefab.diagnostics.HasErrors());

    // Instantiate the artifact unchanged: this is the same metadata JSON the
    // runtime receives in a real import, including the multi-form `clusters`
    // array the builder emits.
    NLS::Engine::Scene runtimeScene;
    NLS::Engine::LoadPolicy policy;
    policy.deferAssetReferenceResolution = true;
    const auto instance = NLS::Engine::InstantiatePrefabArtifact(
        prefab.artifact, runtimeScene, policy);
    ASSERT_FALSE(instance.diagnostics.HasErrors());

    auto* proxyMesh = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 3.0f});
    size_t childCount = 0u;
    size_t proxyCount = 0u;
    for (auto* object : runtimeScene.GetGameObjects())
    {
        if (object == nullptr)
            continue;
        const auto sourceKey = object->GetSourceObjectKey();
        auto* meshFilter = object->GetComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = object->GetComponent<NLS::Engine::MeshRenderer>();
        if (meshFilter == nullptr || meshRenderer == nullptr)
            continue;
        if (sourceKey.starts_with("hlod-proxy:"))
        {
            meshFilter->SetMesh(proxyMesh);
            meshRenderer->FillWithMaterial(fixture.material);
            ++proxyCount;
        }
        else if (sourceKey.starts_with("node/child"))
        {
            meshFilter->SetMesh(fixture.mesh);
            meshRenderer->FillWithMaterial(fixture.material);
            ++childCount;
        }
    }
    ASSERT_EQ(childCount, 4u) << "Every instantiated child must be renderable for the test.";
    ASSERT_EQ(proxyCount, 1u) << "The generated prefab must emit the inactive proxy object.";

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::LargeSceneSettings largeSceneSettings;
    largeSceneSettings.enableSpatialIndex = false;
    largeSceneSettings.enableHLOD = true;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    syncOptions.largeSceneSettings = &largeSceneSettings;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, runtimeScene, syncOptions).rebuiltCachedCommandCount, 5u);

    // Distant view: the cluster collapses to the single proxy draw.
    NLS::Engine::RenderSceneVisibilityOptions distantOptions;
    distantOptions.cameraPosition = {0.0f, 0.0f, 500.0f};
    distantOptions.largeSceneSettings = &largeSceneSettings;
    const auto distant = renderScene.GatherVisibleCommands(
        distantOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    const auto distantTelemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    const auto distantMeshes = ExtractMeshes(distant);
    ASSERT_EQ(renderScene.GetLastVisiblePrimitiveHandles().size(), 1u)
        << "HLOD must replace four child draws with one proxy primitive at distance.";
    ASSERT_EQ(distantMeshes.size(), 1u);
    EXPECT_EQ(distantMeshes.front(), proxyMesh);
    EXPECT_EQ(distantTelemetry.activeHLODClusterCount, 1u);
    EXPECT_EQ(distantTelemetry.culledByReason[
        static_cast<size_t>(NLS::Engine::CullReason::HLODChildSuppressed)], 4u);

    // Near view: the cluster stays inactive and every child is a visible primitive.
    NLS::Engine::RenderSceneVisibilityOptions nearOptions;
    nearOptions.cameraPosition = {0.0f, 0.0f, 5.0f};
    nearOptions.largeSceneSettings = &largeSceneSettings;
    const auto near = renderScene.GatherVisibleCommands(
        nearOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    const auto nearTelemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    ASSERT_EQ(renderScene.GetLastVisiblePrimitiveHandles().size(), 4u)
        << "Near the camera every child primitive must stay visible.";
    EXPECT_TRUE(ExtractMeshes(near).size() >= 1u);
    EXPECT_EQ(nearTelemetry.activeHLODClusterCount, 0u);
    EXPECT_EQ(nearTelemetry.culledByReason[
        static_cast<size_t>(NLS::Engine::CullReason::HLODChildSuppressed)], 0u);

    delete proxyMesh;
}

TEST(RenderSceneCacheTests, EditorInspectionRootKeepsImportedHierarchyHLODChildrenVisible)
{
    RenderableFixture fixture;
    auto* childMeshB = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 1.0f});
    auto* proxyMesh = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 3.0f});

    auto& cluster = fixture.scene.CreateGameObject("ImportedCluster");
    cluster.SetSourceObjectKey("node/cluster");
    cluster.SetLargeSceneHLODMetadata(std::string(
        "{\"children\":[\"node/childA\",\"node/childB\"],"
        "\"clusterKey\":\"node/cluster\","
        "\"proxySubAssetKey\":\"hlod-proxy:node/cluster\","
        "\"source\":\"imported-hierarchy\"}"));

    auto* childA = fixture.meshRenderer->gameobject();
    ASSERT_NE(childA, nullptr);
    childA->SetName("ChildA");
    childA->SetParent(cluster);
    childA->SetSourceObjectKey("node/childA");

    auto& childB = fixture.scene.CreateGameObject("ChildB");
    childB.SetParent(cluster);
    childB.SetSourceObjectKey("node/childB");
    auto* childBFilter = childB.AddComponent<NLS::Engine::MeshFilter>();
    auto* childBRenderer = childB.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(childBFilter, nullptr);
    ASSERT_NE(childBRenderer, nullptr);
    childBFilter->SetMesh(childMeshB);
    childBRenderer->FillWithMaterial(fixture.material);

    auto& proxy = fixture.scene.CreateGameObject("__HLODProxy_Cluster");
    proxy.SetParent(cluster);
    proxy.SetActive(false);
    proxy.SetSourceObjectKey("hlod-proxy:node/cluster");
    auto* proxyFilter = proxy.AddComponent<NLS::Engine::MeshFilter>();
    auto* proxyRenderer = proxy.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(proxyFilter, nullptr);
    ASSERT_NE(proxyRenderer, nullptr);
    proxyFilter->SetMesh(proxyMesh);
    proxyRenderer->FillWithMaterial(fixture.material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::LargeSceneSettings largeSceneSettings;
    largeSceneSettings.enableSpatialIndex = false;
    largeSceneSettings.enableHLOD = true;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    syncOptions.largeSceneSettings = &largeSceneSettings;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 3u);

    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.cameraPosition = {0.0f, 0.0f, 500.0f};
    visibilityOptions.largeSceneSettings = &largeSceneSettings;
    visibilityOptions.editorInspectionView = true;
    visibilityOptions.inspectionRootInstanceIds = { cluster.GetInstanceID() };

    const auto visible = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    const auto telemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    const auto meshes = ExtractMeshes(visible);

    ASSERT_EQ(meshes.size(), 2u);
    EXPECT_NE(std::find(meshes.begin(), meshes.end(), fixture.mesh), meshes.end());
    EXPECT_NE(std::find(meshes.begin(), meshes.end(), childMeshB), meshes.end());
    EXPECT_EQ(std::find(meshes.begin(), meshes.end(), proxyMesh), meshes.end());
    EXPECT_EQ(telemetry.culledByReason[
        static_cast<size_t>(NLS::Engine::CullReason::HLODChildSuppressed)], 0u);
    EXPECT_EQ(telemetry.activeHLODClusterCount, 0u);

    delete childMeshB;
    delete proxyMesh;
}

TEST(RenderSceneCacheTests, SubMeshesOnOriginalNodeParticipateInHlodCluster)
{
    RenderableFixture fixture;
    fixture.meshRenderer->gameobject()->SetActive(false);

    using namespace NLS::Render;

    ImportedScene scene;
    scene.sourceAssetId = NLS::Core::AssetId(
        NLS::Guid::Parse("62626262-6262-4262-8262-626262626262"));
    scene.sceneKey = "SplitPrimitiveHlod";
    scene.nodes.push_back({"node/root", "Root", "", "", ""});
    scene.nodes.push_back({"node/cluster", "Cluster", "node/root", "", ""});
    scene.materials.push_back({"material/body", "BodyMaterial"});

    // One split mesh (two primitives, shared material) plus a sibling single mesh.
    // All three primitives land in the same material group and form one cluster.
    scene.nodes.push_back({"node/body", "Body", "node/cluster", "mesh/body", ""});
    ImportedSceneNamedRecord bodyMesh;
    bodyMesh.sourceKey = "mesh/body";
    bodyMesh.name = "BodyMesh";
    bodyMesh.primitiveCount = 2u;
    ImportedScenePrimitive p0;
    p0.materialKey = "material/body";
    ImportedScenePrimitive p1;
    p1.materialKey = "material/body";
    bodyMesh.primitives.push_back(p0);
    bodyMesh.primitives.push_back(p1);
    scene.meshes.push_back(bodyMesh);

    scene.nodes.push_back({"node/sibling", "Sibling", "node/cluster", "mesh/sibling", ""});
    ImportedSceneNamedRecord siblingMesh;
    siblingMesh.sourceKey = "mesh/sibling";
    siblingMesh.name = "SiblingMesh";
    ImportedScenePrimitive siblingPrimitive;
    siblingPrimitive.materialKey = "material/body";
    siblingMesh.primitives.push_back(siblingPrimitive);
    scene.meshes.push_back(siblingMesh);

    NLS::Core::ArtifactManifest manifest;
    manifest.sourceAssetId = scene.sourceAssetId;
    manifest.primarySubAssetKey = "prefab:SplitPrimitiveHlod";
    manifest.subAssets.push_back({scene.sourceAssetId, "prefab:SplitPrimitiveHlod",
        NLS::Core::ArtifactType::Prefab, "prefab", "editor", "prefab-path", "prefab-hash"});
    manifest.subAssets.push_back({scene.sourceAssetId, "material:material/body",
        NLS::Core::ArtifactType::Material, "material", "editor", "material-path", "material-hash"});
    for (const auto& key : {"mesh:mesh/body", "mesh:mesh/sibling"})
    {
        const std::string keyText = key;
        manifest.subAssets.push_back({scene.sourceAssetId, keyText,
            NLS::Core::ArtifactType::Mesh, "mesh", "editor",
            keyText + "-path", keyText + "-hash"});
    }

    const auto plans = BuildImportedHlodProxyClusterPlans(scene);
    ASSERT_EQ(plans.size(), 1u);
    for (const auto& plan : plans)
        manifest.subAssets.push_back({scene.sourceAssetId, BuildHlodProxySubAssetKey(plan.clusterKey),
            NLS::Core::ArtifactType::Mesh, "mesh", "editor", "proxy-path", "proxy-hash"});

    const auto prefab = NLS::Engine::BuildGeneratedModelPrefab(
        scene, GenerateSceneSubAssets(scene, plans), manifest, plans);
    ASSERT_FALSE(prefab.diagnostics.HasErrors());

    NLS::Engine::Scene runtimeScene;
    NLS::Engine::LoadPolicy policy;
    policy.deferAssetReferenceResolution = true;
    const auto instance = NLS::Engine::InstantiatePrefabArtifact(prefab.artifact, runtimeScene, policy);
    ASSERT_FALSE(instance.diagnostics.HasErrors());

    auto* proxyMesh = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 3.0f});
    const std::array<SubMesh, 2> sections{{{0, 3, 0}, {3, 3, 1}}};
    Mesh body(std::vector<Vertex>(4), {0, 1, 2, 1, 3, 2}, 0, MeshBufferUploadMode::GpuOnly, {{0.0f, 0.0f, 0.0f}, 1.0f}, sections);
    size_t childRendererCount = 0u;
    size_t proxyCount = 0u;
    for (auto* object : runtimeScene.GetGameObjects())
    {
        if (object == nullptr)
            continue;
        const auto sourceKey = object->GetSourceObjectKey();
        auto* meshFilter = object->GetComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = object->GetComponent<NLS::Engine::MeshRenderer>();
        if (meshFilter == nullptr || meshRenderer == nullptr)
            continue;
        if (sourceKey.starts_with("hlod-proxy:"))
        {
            meshFilter->SetMesh(proxyMesh);
            meshRenderer->FillWithMaterial(fixture.material);
            ++proxyCount;
        }
        else if (sourceKey == "node/body" || sourceKey == "node/sibling")
        {
            meshFilter->SetMesh(sourceKey == "node/body" ? &body : fixture.mesh);
            meshRenderer->FillWithMaterial(fixture.material);
            ++childRendererCount;
        }
    }
    ASSERT_EQ(childRendererCount, 2u);
    ASSERT_EQ(proxyCount, 1u);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::LargeSceneSettings largeSceneSettings;
    largeSceneSettings.enableSpatialIndex = false;
    largeSceneSettings.enableHLOD = true;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    syncOptions.largeSceneSettings = &largeSceneSettings;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, runtimeScene, syncOptions).rebuiltCachedCommandCount, 4u);

    NLS::Engine::RenderSceneVisibilityOptions distantOptions;
    distantOptions.cameraPosition = {0.0f, 0.0f, 500.0f};
    distantOptions.largeSceneSettings = &largeSceneSettings;
    const auto distant = renderScene.GatherVisibleCommands(
        distantOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    const auto telemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    ASSERT_EQ(renderScene.GetLastVisiblePrimitiveHandles().size(), 1u)
        << "The whole split-primitive cluster must collapse to one proxy primitive.";
    EXPECT_EQ(ExtractMeshes(distant).front(), proxyMesh);
    EXPECT_EQ(telemetry.activeHLODClusterCount, 1u);
    EXPECT_EQ(telemetry.culledByReason[
        static_cast<size_t>(NLS::Engine::CullReason::HLODChildSuppressed)], 3u);

    delete proxyMesh;
}

TEST(RenderSceneCacheTests, ImportedHierarchyHLODMetadataScopesRepeatedSourceKeysPerInstance)
{
    RenderableFixture fixture;
    auto* childMeshB0 = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 1.0f});
    auto* childMeshA1 = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 1.0f});
    auto* childMeshB1 = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 1.0f});
    auto* proxyMesh0 = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 3.0f});
    auto* proxyMesh1 = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 3.0f});

    const std::string metadata =
        "{\"children\":[\"node/childA\",\"node/childB\"],"
        "\"clusterKey\":\"node/cluster\","
        "\"proxySubAssetKey\":\"hlod-proxy:node/cluster\","
        "\"source\":\"imported-hierarchy\"}";

    auto addRenderable = [&](NLS::Engine::GameObject& object, NLS::Render::Mesh& mesh)
    {
        auto* meshFilter = object.AddComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = object.AddComponent<NLS::Engine::MeshRenderer>();
        EXPECT_NE(meshFilter, nullptr);
        EXPECT_NE(meshRenderer, nullptr);
        meshFilter->SetMesh(&mesh);
        meshRenderer->FillWithMaterial(fixture.material);
    };

    auto addInstance = [&](const char* suffix, NLS::Render::Mesh& childMeshA, NLS::Render::Mesh& childMeshB, NLS::Render::Mesh& proxyMesh)
    {
        auto& cluster = fixture.scene.CreateGameObject(std::string("ImportedCluster") + suffix);
        cluster.SetSourceObjectKey("node/cluster");
        cluster.SetLargeSceneHLODMetadata(metadata);

        auto& childA = fixture.scene.CreateGameObject(std::string("ChildA") + suffix);
        childA.SetParent(cluster);
        childA.SetSourceObjectKey("node/childA");
        addRenderable(childA, childMeshA);

        auto& childB = fixture.scene.CreateGameObject(std::string("ChildB") + suffix);
        childB.SetParent(cluster);
        childB.SetSourceObjectKey("node/childB");
        addRenderable(childB, childMeshB);

        auto& proxy = fixture.scene.CreateGameObject(std::string("__HLODProxy_Cluster") + suffix);
        proxy.SetParent(cluster);
        proxy.SetActive(false);
        proxy.SetSourceObjectKey("hlod-proxy:node/cluster");
        addRenderable(proxy, proxyMesh);
    };

    fixture.meshRenderer->gameobject()->SetName("UnusedFixtureActor");
    fixture.meshRenderer->gameobject()->SetActive(false);
    addInstance("0", *fixture.mesh, *childMeshB0, *proxyMesh0);
    addInstance("1", *childMeshA1, *childMeshB1, *proxyMesh1);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::LargeSceneSettings largeSceneSettings;
    largeSceneSettings.enableSpatialIndex = false;
    largeSceneSettings.enableHLOD = true;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    syncOptions.largeSceneSettings = &largeSceneSettings;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 7u);

    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.cameraPosition = {0.0f, 0.0f, 500.0f};
    visibilityOptions.largeSceneSettings = &largeSceneSettings;

    const auto visible = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    const auto telemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    const auto meshes = ExtractMeshes(visible);

    ASSERT_EQ(meshes.size(), 2u);
    EXPECT_NE(std::find(meshes.begin(), meshes.end(), proxyMesh0), meshes.end());
    EXPECT_NE(std::find(meshes.begin(), meshes.end(), proxyMesh1), meshes.end());
    EXPECT_EQ(telemetry.culledByReason[
        static_cast<size_t>(NLS::Engine::CullReason::HLODChildSuppressed)], 4u);
    EXPECT_EQ(telemetry.activeHLODClusterCount, 2u);

    delete childMeshB0;
    delete childMeshA1;
    delete childMeshB1;
    delete proxyMesh0;
    delete proxyMesh1;
}

TEST(RenderSceneCacheTests, ImportedHierarchyHLODRecordsAreSkippedAndClearedWhenDisabled)
{
    RenderableFixture fixture;
    auto* childMeshB = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 1.0f});
    auto* proxyMesh = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 3.0f});

    auto& cluster = fixture.scene.CreateGameObject("ImportedCluster");
    cluster.SetSourceObjectKey("node/cluster");
    cluster.SetLargeSceneHLODMetadata(std::string(
        "{\"children\":[\"node/childA\",\"node/childB\"],"
        "\"clusterKey\":\"node/cluster\","
        "\"proxySubAssetKey\":\"hlod-proxy:node/cluster\","
        "\"source\":\"imported-hierarchy\"}"));

    auto* childA = fixture.meshRenderer->gameobject();
    ASSERT_NE(childA, nullptr);
    childA->SetName("ChildA");
    childA->SetParent(cluster);
    childA->SetSourceObjectKey("node/childA");

    auto& childB = fixture.scene.CreateGameObject("ChildB");
    childB.SetParent(cluster);
    childB.SetSourceObjectKey("node/childB");
    auto* childBFilter = childB.AddComponent<NLS::Engine::MeshFilter>();
    auto* childBRenderer = childB.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(childBFilter, nullptr);
    ASSERT_NE(childBRenderer, nullptr);
    childBFilter->SetMesh(childMeshB);
    childBRenderer->FillWithMaterial(fixture.material);

    auto& proxy = fixture.scene.CreateGameObject("__HLODProxy_Cluster");
    proxy.SetParent(cluster);
    proxy.SetActive(false);
    proxy.SetSourceObjectKey("hlod-proxy:node/cluster");
    auto* proxyFilter = proxy.AddComponent<NLS::Engine::MeshFilter>();
    auto* proxyRenderer = proxy.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(proxyFilter, nullptr);
    ASSERT_NE(proxyRenderer, nullptr);
    proxyFilter->SetMesh(proxyMesh);
    proxyRenderer->FillWithMaterial(fixture.material);

    NLS::Engine::LargeSceneSettings disabledSettings;
    disabledSettings.enableSpatialIndex = false;
    disabledSettings.enableHLOD = false;
    NLS::Engine::LargeSceneSettings enabledSettings = disabledSettings;
    enabledSettings.enableHLOD = true;

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    syncOptions.largeSceneSettings = &disabledSettings;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 3u);

    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.cameraPosition = {0.0f, 0.0f, 500.0f};
    visibilityOptions.largeSceneSettings = &enabledSettings;
    auto visible = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    auto telemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    EXPECT_EQ(telemetry.culledByReason[
        static_cast<size_t>(NLS::Engine::CullReason::HLODChildSuppressed)], 0u);
    EXPECT_EQ(telemetry.activeHLODClusterCount, 0u);

    syncOptions.largeSceneSettings = &enabledSettings;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 0u);
    visible = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    telemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.mesh, proxyMesh);
    EXPECT_EQ(telemetry.culledByReason[
        static_cast<size_t>(NLS::Engine::CullReason::HLODChildSuppressed)], 2u);
    EXPECT_EQ(telemetry.activeHLODClusterCount, 1u);

    syncOptions.largeSceneSettings = &disabledSettings;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 0u);
    visible = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    telemetry = renderScene.GetLastLargeSceneTelemetryForTesting();
    EXPECT_EQ(telemetry.culledByReason[
        static_cast<size_t>(NLS::Engine::CullReason::HLODChildSuppressed)], 0u);
    EXPECT_EQ(telemetry.activeHLODClusterCount, 0u);

    delete childMeshB;
    delete proxyMesh;
}

TEST(RenderSceneCacheTests, SynchronizeKeepsManuallyRegisteredHLODClusters)
{
    RenderableFixture fixture;
    auto* childMeshB = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 1.0f});
    auto* proxyMesh = CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 3.0f});

    auto& childB = fixture.scene.CreateGameObject("ManualChildB");
    auto* childBFilter = childB.AddComponent<NLS::Engine::MeshFilter>();
    auto* childBRenderer = childB.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(childBFilter, nullptr);
    ASSERT_NE(childBRenderer, nullptr);
    childBFilter->SetMesh(childMeshB);
    childBRenderer->FillWithMaterial(fixture.material);

    auto& proxy = fixture.scene.CreateGameObject("ManualProxy");
    auto* proxyFilter = proxy.AddComponent<NLS::Engine::MeshFilter>();
    auto* proxyRenderer = proxy.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(proxyFilter, nullptr);
    ASSERT_NE(proxyRenderer, nullptr);
    proxyFilter->SetMesh(proxyMesh);
    proxyRenderer->FillWithMaterial(fixture.material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 3u);
    const auto snapshot = renderScene.CreatePrimitiveSnapshotForTesting();
    std::vector<NLS::Engine::ScenePrimitiveHandle> childHandles;
    std::optional<NLS::Engine::ScenePrimitiveHandle> proxyHandle;
    for (const auto& record : snapshot.primitiveRecords)
    {
        if (record.mesh == proxyMesh)
            proxyHandle = record.handle;
        else
            childHandles.push_back(record.handle);
    }
    ASSERT_EQ(childHandles.size(), 2u);
    ASSERT_TRUE(proxyHandle.has_value());

    NLS::Engine::HLODClusterRecord cluster;
    cluster.childPrimitives = childHandles;
    cluster.proxyPrimitive = *proxyHandle;
    cluster.worldReferencePoint = {};
    cluster.worldSize = 2.0f;
    cluster.activationScreenRelativeSize = 0.03f;
    cluster.compatibilityFlags =
        NLS::Engine::HLODCompatibilityFlags::OpaqueOnly |
        NLS::Engine::HLODCompatibilityFlags::ProxySafe;
    renderScene.RegisterHLODClusterForTesting(cluster);

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 0u);

    NLS::Engine::LargeSceneSettings largeSceneSettings;
    largeSceneSettings.enableSpatialIndex = false;
    largeSceneSettings.enableHLOD = true;
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.cameraPosition = {0.0f, 0.0f, 500.0f};
    visibilityOptions.largeSceneSettings = &largeSceneSettings;

    const auto visible = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);

    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(visible.opaques.front().second.mesh, proxyMesh);

    delete childMeshB;
    delete proxyMesh;
}

TEST(RenderSceneCacheTests, OpaqueQueueGroupsCompatibleStateAndTransparentKeepsBackToFront)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    fixture.AddObject("OpaqueNearA", *fixture.sharedMesh, fixture.opaqueMaterialA, 5.0f);
    fixture.AddObject("OpaqueMiddleB", *fixture.otherMesh, fixture.opaqueMaterialB, 10.0f);
    fixture.AddObject("OpaqueFarA", *fixture.sharedMesh, fixture.opaqueMaterialA, 20.0f);
    fixture.AddObject("DecalNear", *fixture.sharedMesh, fixture.decalMaterial, 4.0f);
    fixture.AddObject("DecalFar", *fixture.sharedMesh, fixture.decalMaterial, 40.0f);
    fixture.AddObject("TransparentNear", *fixture.sharedMesh, fixture.transparentMaterial, 3.0f);
    fixture.AddObject("TransparentFar", *fixture.sharedMesh, fixture.transparentMaterial, 30.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 7u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });

    ASSERT_EQ(visible.opaques.size(), 2u);
    const auto firstInstances = ResolveVisibleInstanceCount(visible.opaques[0].second);
    const auto secondInstances = ResolveVisibleInstanceCount(visible.opaques[1].second);
    EXPECT_TRUE(
        (visible.opaques[0].second.mesh == fixture.sharedMesh && firstInstances == 2u) ||
        (visible.opaques[1].second.mesh == fixture.sharedMesh && secondInstances == 2u));

    ASSERT_EQ(visible.decals.size(), 2u);
    EXPECT_GT(visible.decals[0].first, visible.decals[1].first);

    ASSERT_EQ(visible.transparents.size(), 2u);
    EXPECT_GT(visible.transparents[0].first, visible.transparents[1].first);
}

TEST(RenderSceneCacheTests, OpaqueMaterialRunsKeepDifferentMeshesAndRespectDepthWriting)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneVisibleQueues::SceneDrawables draws;
    auto append = [&](auto* mesh, auto& material, uint64_t token)
    {
        auto& drawable = draws.emplace_back().second;
        drawable.mesh = mesh;
        drawable.material = &material;
        NLS::Engine::EngineDrawableDescriptor descriptor;
        descriptor.opaqueSortToken = token;
        drawable.AddDescriptor(std::move(descriptor));
    };
    append(fixture.sharedMesh, fixture.opaqueMaterialA, 1u);
    append(fixture.sharedMesh, fixture.opaqueMaterialB, 2u);
    append(fixture.otherMesh, fixture.opaqueMaterialA, 3u);
    renderScene.FinalizeOpaqueQueueForTesting(draws);

    ASSERT_EQ(draws.size(), 3u);
    const size_t firstA = draws[0].second.material == &fixture.opaqueMaterialA ? 0u : 1u;
    EXPECT_EQ(draws[firstA].second.material, &fixture.opaqueMaterialA);
    EXPECT_EQ(draws[firstA + 1u].second.material, &fixture.opaqueMaterialA);
    EXPECT_EQ(draws[firstA].second.mesh, fixture.sharedMesh);
    EXPECT_EQ(draws[firstA + 1u].second.mesh, fixture.otherMesh);

    fixture.opaqueMaterialB.SetDepthWriting(false);
    renderScene.FinalizeOpaqueQueueForTesting(draws);
    ASSERT_EQ(draws.size(), 3u);
    EXPECT_EQ(draws[1].second.material, &fixture.opaqueMaterialB);
}

TEST(RenderSceneCacheTests, SceneRendererKeepsTransparentBackToFrontAcrossAdditiveScenes)
{
    auto& driver = EnsureRenderSceneTestDriver();
    QueueSortFixture fixture;
    fixture.AddObject("MainTransparentNear", *fixture.sharedMesh, fixture.transparentMaterial, 3.0f);

    NLS::Engine::Scene previewScene;
    auto& previewObject = previewScene.CreateGameObject("PreviewTransparentFar");
    auto* previewMeshFilter = previewObject.AddComponent<NLS::Engine::MeshFilter>();
    auto* previewMeshRenderer = previewObject.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(previewMeshFilter, nullptr);
    ASSERT_NE(previewMeshRenderer, nullptr);
    previewMeshFilter->SetMesh(fixture.otherMesh);
    previewMeshRenderer->FillWithMaterial(fixture.transparentMaterial);
    previewObject.GetTransform()->SetWorldPosition({ 30.0f, 0.0f, 0.0f });

    SceneDrawableProbeRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        fixture.scene,
        std::nullopt,
        nullptr,
        { &previewScene }
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 128u;
    frameDescriptor.renderHeight = 128u;
    frameDescriptor.camera = &camera;

    const auto drawables = renderer.CaptureSceneDrawables(frameDescriptor);

    ASSERT_EQ(drawables.transparents.size(), 2u);
    EXPECT_EQ(drawables.transparents[0].second.mesh, fixture.otherMesh);
    EXPECT_EQ(drawables.transparents[1].second.mesh, fixture.sharedMesh);
    EXPECT_GT(drawables.transparents[0].first, drawables.transparents[1].first);
}

TEST(RenderSceneCacheTests, SceneRendererKeepsDecalsBackToFrontAcrossAdditiveScenes)
{
    auto& driver = EnsureRenderSceneTestDriver();
    QueueSortFixture fixture;
    fixture.AddObject("MainDecalNear", *fixture.sharedMesh, fixture.decalMaterial, 3.0f);

    NLS::Engine::Scene previewScene;
    auto& previewObject = previewScene.CreateGameObject("PreviewDecalFar");
    auto* previewMeshFilter = previewObject.AddComponent<NLS::Engine::MeshFilter>();
    auto* previewMeshRenderer = previewObject.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(previewMeshFilter, nullptr);
    ASSERT_NE(previewMeshRenderer, nullptr);
    previewMeshFilter->SetMesh(fixture.otherMesh);
    previewMeshRenderer->FillWithMaterial(fixture.decalMaterial);
    previewObject.GetTransform()->SetWorldPosition({ 30.0f, 0.0f, 0.0f });

    SceneDrawableProbeRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        fixture.scene,
        std::nullopt,
        nullptr,
        { &previewScene }
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 128u;
    frameDescriptor.renderHeight = 128u;
    frameDescriptor.camera = &camera;

    const auto drawables = renderer.CaptureSceneDrawables(frameDescriptor);

    ASSERT_EQ(drawables.decals.size(), 2u);
    EXPECT_EQ(drawables.decals[0].second.mesh, fixture.otherMesh);
    EXPECT_EQ(drawables.decals[1].second.mesh, fixture.sharedMesh);
    EXPECT_GT(drawables.decals[0].first, drawables.decals[1].first);
}

TEST(RenderSceneCacheTests, SceneRendererDrawsExistingAndPreviewPrefabInstancesSharingAssetReferences)
{
    using namespace NLS::Engine;

    NLS::Engine::PersistentManager::Instance().Clear();
    auto& driver = EnsureRenderSceneTestDriver();

    const auto meshGuid = NLS::Guid::Parse("24242424-2424-4424-8424-242424242424");
    const auto materialGuid = NLS::Guid::Parse("35353535-3535-4535-8535-353535353535");
    const auto meshPath = std::string("Library/Artifacts/Hero/shared/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    const auto materialPath = std::string("Library/Artifacts/Hero/shared/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    const auto meshReference = ObjectIdentifier::Asset(
        AssetId(meshGuid),
        MakeLocalIdentifierInFile(meshGuid, "mesh:body"),
        meshPath);
    const auto materialReference = ObjectIdentifier::Asset(
        AssetId(materialGuid),
        MakeLocalIdentifierInFile(materialGuid, "material:body"),
        materialPath);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    auto* existingMesh = CreateSingleMesh(0u);
    ASSERT_NE(existingMesh, nullptr);
    NLS::Render::Material existingMaterial;
    existingMaterial.path = materialPath;
    existingMaterial.SetShader(shader);
    ASSERT_TRUE(existingMaterial.IsValid());

    NLS::Engine::Scene mainScene;
    auto& existingObject = mainScene.CreateGameObject("ExistingPrefab");
    auto* existingMeshFilter = existingObject.AddComponent<NLS::Engine::MeshFilter>();
    auto* existingMeshRenderer = existingObject.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(existingMeshFilter, nullptr);
    ASSERT_NE(existingMeshRenderer, nullptr);
    existingMeshFilter->SetMeshReference(MakeRenderSceneObjectRef<NLS::Render::Mesh>(meshReference));
    existingMeshFilter->SetResolvedMeshFromReference(existingMesh);
    existingMeshRenderer->SetMaterialReferences({
        MakeRenderSceneObjectRef<NLS::Render::Material>(materialReference)
    });
    existingMeshRenderer->SetResolvedMaterialFromReference(0u, existingMaterial);
    ASSERT_EQ(existingMeshFilter->ResolveMesh(), existingMesh);
    ASSERT_EQ(existingMeshRenderer->GetMaterialAtIndex(0u), &existingMaterial);

    auto previewMesh = std::shared_ptr<NLS::Render::Mesh>(CreateSingleMesh(0u));
    ASSERT_NE(previewMesh, nullptr);
    NLS::Render::Material previewMaterial;
    previewMaterial.path = materialPath;
    previewMaterial.SetShader(shader);
    ASSERT_TRUE(previewMaterial.IsValid());

    NLS::Engine::Scene previewScene;
    auto& previewObject = previewScene.CreateGameObject("PreviewPrefab");
    auto* previewMeshFilter = previewObject.AddComponent<NLS::Engine::MeshFilter>();
    auto* previewMeshRenderer = previewObject.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(previewMeshFilter, nullptr);
    ASSERT_NE(previewMeshRenderer, nullptr);
    previewMeshFilter->SetMeshReference(MakeRenderSceneObjectRef<NLS::Render::Mesh>(meshReference));
    previewMeshFilter->SetResolvedTransientMeshFromReference(previewMesh);
    previewMeshRenderer->SetMaterialReferences({
        MakeRenderSceneObjectRef<NLS::Render::Material>(materialReference)
    });
    previewMeshRenderer->SetResolvedMaterialFromReference(0u, previewMaterial);
    ASSERT_EQ(previewMeshFilter->ResolveMesh(), previewMesh.get());
    ASSERT_EQ(previewMeshRenderer->GetMaterialAtIndex(0u), &previewMaterial);

    SceneDrawableProbeRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        mainScene,
        std::nullopt,
        nullptr,
        { &previewScene }
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 128u;
    frameDescriptor.renderHeight = 128u;
    frameDescriptor.camera = &camera;

    const auto drawables = renderer.CaptureSceneDrawables(frameDescriptor);

    ASSERT_EQ(drawables.opaques.size(), 2u)
        << "Scene View drag preview must not hide the already saved prefab, and the preview must render through the additive scene.";
    const auto drewExisting = std::any_of(
        drawables.opaques.begin(),
        drawables.opaques.end(),
        [existingMesh, &existingMaterial](const auto& entry)
        {
            return entry.second.mesh == existingMesh && entry.second.material == existingMaterial.CaptureRenderSnapshot().get();
        });
    const auto drewPreview = std::any_of(
        drawables.opaques.begin(),
        drawables.opaques.end(),
        [&previewMesh, &previewMaterial](const auto& entry)
        {
            return entry.second.mesh == previewMesh.get() && entry.second.material == previewMaterial.CaptureRenderSnapshot().get();
        });
    EXPECT_TRUE(drewExisting);
    EXPECT_TRUE(drewPreview);

    delete existingMesh;
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RenderSceneCacheTests, AdditivePreviewSceneSkipsTexturedModelUntilMaterialTexturesAreBound)
{
    using namespace NLS::Engine;

    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Engine::PersistentManager::Instance().Clear();
    NLS::ObjectTestAccess::ClearObjectRegistry();
    auto& driver = EnsureRenderSceneTestDriver();

    const auto meshGuid = NLS::Guid::Parse("25252525-2525-4525-8525-252525252525");
    const auto materialGuid = NLS::Guid::Parse("36363636-3636-4636-8636-363636363636");
    const auto meshPath = std::string("Library/Artifacts/Hero/preview/db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb");
    const auto materialPath = std::string("Library/Artifacts/Hero/preview/8ca977f3a8a054ff6767e381b334be9e47456f725e02f84e11a3b5b1f3f4218b");
    const auto texturePath = std::string("Library/Artifacts/Hero/preview/86e6c89ab4ea41e95f16e80c3e267f36ba9a256daf79cb4d867ba2e0fdf555cf");
    const auto meshReference = ObjectIdentifier::Asset(
        AssetId(meshGuid),
        MakeLocalIdentifierInFile(meshGuid, "mesh:body"),
        meshPath);
    const auto materialReference = ObjectIdentifier::Asset(
        AssetId(materialGuid),
        MakeLocalIdentifierInFile(materialGuid, "material:body"),
        materialPath);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    auto* existingMesh = CreateSingleMesh(0u);
    ASSERT_NE(existingMesh, nullptr);
    NLS::Render::Material existingMaterial;
    existingMaterial.path = materialPath;
    existingMaterial.SetShader(shader);
    ASSERT_TRUE(existingMaterial.IsValid());

    NLS::Engine::Scene mainScene;
    auto& existingObject = mainScene.CreateGameObject("ExistingPrefab");
    auto* existingMeshFilter = existingObject.AddComponent<NLS::Engine::MeshFilter>();
    auto* existingMeshRenderer = existingObject.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(existingMeshFilter, nullptr);
    ASSERT_NE(existingMeshRenderer, nullptr);
    existingMeshFilter->SetMeshReference(MakeRenderSceneObjectRef<NLS::Render::Mesh>(meshReference));
    existingMeshFilter->SetResolvedMeshFromReference(existingMesh);
    existingMeshRenderer->SetMaterialReferences({
        MakeRenderSceneObjectRef<NLS::Render::Material>(materialReference)
    });
    existingMeshRenderer->SetResolvedMaterialFromReference(0u, existingMaterial);

    auto previewMesh = std::shared_ptr<NLS::Render::Mesh>(CreateSingleMesh(0u));
    ASSERT_NE(previewMesh, nullptr);
    NLS::Render::Material previewMaterial;
    previewMaterial.path = materialPath;
    previewMaterial.SetShader(shader);
    previewMaterial.SetTextureResourcePath("u_DiffuseMap", texturePath);
    ASSERT_TRUE(previewMaterial.IsValid());

    NLS::Engine::Scene previewScene;
    auto& previewObject = previewScene.CreateGameObject("PreviewPrefab");
    auto* previewMeshFilter = previewObject.AddComponent<NLS::Engine::MeshFilter>();
    auto* previewMeshRenderer = previewObject.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(previewMeshFilter, nullptr);
    ASSERT_NE(previewMeshRenderer, nullptr);
    previewMeshFilter->SetMeshReference(MakeRenderSceneObjectRef<NLS::Render::Mesh>(meshReference));
    previewMeshFilter->SetResolvedTransientMeshFromReference(previewMesh);
    previewMeshRenderer->SetMaterialReferences({
        MakeRenderSceneObjectRef<NLS::Render::Material>(materialReference)
    });
    previewMeshRenderer->SetMaterialPathHints({ materialPath });
    previewMeshRenderer->SetResolvedMaterialFromReference(0u, previewMaterial);

    SceneDrawableProbeRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        mainScene,
        std::nullopt,
        nullptr,
        { &previewScene }
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 128u;
    frameDescriptor.renderHeight = 128u;
    frameDescriptor.camera = &camera;

    const auto texturePendingDrawables = renderer.CaptureSceneDrawables(frameDescriptor);
    ASSERT_EQ(texturePendingDrawables.opaques.size(), 1u)
        << "The saved scene must remain visible, but the additive preview must not render as a white model while its declared texture is missing.";
    EXPECT_EQ(texturePendingDrawables.opaques.front().second.mesh, existingMesh);
    EXPECT_EQ(texturePendingDrawables.opaques.front().second.material, existingMaterial.CaptureRenderSnapshot().get());

    auto* texture = CreateReadyTestTexture();
    ASSERT_NE(texture, nullptr);
    texture->path = texturePath;
    previewMaterial.Set<NLS::Render::Texture2D*>("u_DiffuseMap", texture);

    const auto textureReadyDrawables = renderer.CaptureSceneDrawables(frameDescriptor);
    ASSERT_EQ(textureReadyDrawables.opaques.size(), 2u);
    const auto drewPreview = std::any_of(
        textureReadyDrawables.opaques.begin(),
        textureReadyDrawables.opaques.end(),
        [&previewMesh, &previewMaterial](const auto& entry)
        {
            return entry.second.mesh == previewMesh.get() && entry.second.material == previewMaterial.CaptureRenderSnapshot().get();
        });
    EXPECT_TRUE(drewPreview);

    delete existingMesh;
    EXPECT_TRUE(NLS::Render::TextureLoader::Destroy(texture));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RenderSceneCacheTests, SceneRendererRespectsGlobalObjectDataCapacityAcrossAdditiveScenes)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    ScopedObjectDataCountLimitOverride objectDataLimit(2u);
#endif

    auto& driver = EnsureRenderSceneTestDriver();
    QueueSortFixture fixture;
    fixture.AddObject("MainA", *fixture.sharedMesh, fixture.opaqueMaterialA, 3.0f);
    fixture.AddObject("MainB", *fixture.otherMesh, fixture.opaqueMaterialB, 6.0f);

    NLS::Engine::Scene previewScene;
    auto& previewObject = previewScene.CreateGameObject("PreviewOverflow");
    auto* previewMeshFilter = previewObject.AddComponent<NLS::Engine::MeshFilter>();
    auto* previewMeshRenderer = previewObject.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(previewMeshFilter, nullptr);
    ASSERT_NE(previewMeshRenderer, nullptr);
    previewMeshFilter->SetMesh(fixture.otherMesh);
    previewMeshRenderer->FillWithMaterial(fixture.opaqueMaterialA);
    previewObject.GetTransform()->SetWorldPosition({ 9.0f, 0.0f, 0.0f });

    SceneDrawableProbeRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        fixture.scene,
        std::nullopt,
        nullptr,
        { &previewScene }
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 128u;
    frameDescriptor.renderHeight = 128u;
    frameDescriptor.camera = &camera;

    const auto drawables = renderer.CaptureSceneDrawables(frameDescriptor);
    ASSERT_GE(drawables.opaques.size(), 2u);
    bool sawInvalidOverflowDrawable = false;
    for (const auto& entry : drawables.opaques)
    {
        NLS::Engine::EngineDrawableDescriptor descriptor;
        ASSERT_TRUE(entry.second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(descriptor));
        if (descriptor.objectIndex == NLS::Engine::EngineDrawableDescriptor::kInvalidObjectIndex)
        {
            sawInvalidOverflowDrawable = true;
            continue;
        }

        uint32_t lastObjectIndex = 0u;
        EXPECT_TRUE(NLS::Render::TryResolveObjectDataRangeEnd(
            descriptor.objectIndex,
            std::max<uint32_t>(1u, descriptor.objectCount),
            lastObjectIndex));
    }
    EXPECT_TRUE(sawInvalidOverflowDrawable);
}

TEST(RenderSceneCacheTests, DynamicInstancingMergesCompatibleOpaqueCommandsIntoObjectIndexRange)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    fixture.AddObject("InstanceNear", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("InstanceMiddle", *fixture.sharedMesh, fixture.opaqueMaterialA, 12.0f);
    fixture.AddObject("InstanceFar", *fixture.sharedMesh, fixture.opaqueMaterialA, 24.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 3u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });

    ASSERT_EQ(visible.opaques.size(), 1u);
    const auto& drawable = visible.opaques.front().second;
    EXPECT_EQ(drawable.mesh, fixture.sharedMesh);
    EXPECT_EQ(ResolveVisibleInstanceCount(drawable), 3u);

    NLS::Engine::EngineDrawableDescriptor descriptor;
    ASSERT_TRUE(drawable.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(descriptor));
    EXPECT_EQ(descriptor.objectIndex, 0u);
    EXPECT_EQ(descriptor.objectCount, 3u);
    EXPECT_EQ(
        descriptor.objectFlags,
        NLS::Render::kDrawableObjectFlagReceiveShadows |
            NLS::Render::kDrawableObjectFlagCastShadows);
    ASSERT_EQ(descriptor.instanceModelMatrices.size(), 3u);
    EXPECT_FLOAT_EQ(descriptor.instanceModelMatrices[0].data[3], 4.0f);
    EXPECT_FLOAT_EQ(descriptor.instanceModelMatrices[1].data[3], 12.0f);
    EXPECT_FLOAT_EQ(descriptor.instanceModelMatrices[2].data[3], 24.0f);
}

TEST(RenderSceneCacheTests, OpaqueInstanceOrderRemainsStableWhenCameraMoves)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    fixture.AddObject("StableFirst", *fixture.sharedMesh, fixture.opaqueMaterialA, 3.0f);
    fixture.AddObject("StableSecond", *fixture.sharedMesh, fixture.opaqueMaterialA, 1.0f);
    fixture.AddObject("StableThird", *fixture.sharedMesh, fixture.opaqueMaterialA, 2.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 3u);

    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.cameraPosition = { 0.0f, 0.0f, 0.0f };
    const auto firstVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    visibilityOptions.cameraPosition = { 10.0f, 0.0f, 0.0f };
    const auto secondVisible = renderScene.GatherVisibleCommands(visibilityOptions);

    ASSERT_EQ(firstVisible.opaques.size(), 1u);
    ASSERT_EQ(secondVisible.opaques.size(), 1u);

    NLS::Engine::EngineDrawableDescriptor firstDescriptor;
    NLS::Engine::EngineDrawableDescriptor secondDescriptor;
    ASSERT_TRUE(firstVisible.opaques.front().second.TryGetDescriptor(firstDescriptor));
    ASSERT_TRUE(secondVisible.opaques.front().second.TryGetDescriptor(secondDescriptor));
    ASSERT_EQ(firstDescriptor.instanceModelMatrices.size(), 3u);
    ASSERT_EQ(secondDescriptor.instanceModelMatrices.size(), 3u);
    for (size_t index = 0u; index < firstDescriptor.instanceModelMatrices.size(); ++index)
        EXPECT_FLOAT_EQ(
            firstDescriptor.instanceModelMatrices[index].data[3],
            secondDescriptor.instanceModelMatrices[index].data[3]);
}

TEST(RenderSceneCacheTests, TrustedSingleObjectIndexRemainsStableWhenAVisiblePrimitiveLeavesTheQueue)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    auto& firstObject = fixture.AddObject(
        "HiddenAfterFirstFrame",
        *fixture.sharedMesh,
        fixture.opaqueMaterialA,
        6.0f);
    auto& secondObject = fixture.AddObject(
        "RetainedAcrossFrames",
        *fixture.otherMesh,
        fixture.opaqueMaterialB,
        8.0f);
    firstObject.GetTransform()->SetWorldPosition({ 0.0f, 0.0f, -6.0f });
    secondObject.GetTransform()->SetWorldPosition({ 0.0f, 0.0f, -8.0f });
    secondObject.GetComponent<NLS::Engine::MeshRenderer>()
        ->SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
    firstObject.GetComponent<NLS::Engine::MeshRenderer>()
        ->SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 2u);

    const auto frustum = CreateForwardFrustum();
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.frustum = &frustum;
    const auto firstVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(firstVisible.opaques.size(), 2u);

    NLS::Engine::EngineDrawableDescriptor firstDescriptor;
    NLS::Engine::EngineDrawableDescriptor secondDescriptor;
    ASSERT_TRUE(firstVisible.opaques[0].second.TryGetDescriptor(firstDescriptor));
    ASSERT_TRUE(firstVisible.opaques[1].second.TryGetDescriptor(secondDescriptor));
    EXPECT_TRUE(firstDescriptor.allowsSingleObjectDataReuse);
    EXPECT_TRUE(secondDescriptor.allowsSingleObjectDataReuse);
    ASSERT_NE(firstDescriptor.objectIndex, secondDescriptor.objectIndex);
    ASSERT_TRUE(
        (firstDescriptor.objectIndex == 0u && secondDescriptor.objectIndex == 1u) ||
        (firstDescriptor.objectIndex == 1u && secondDescriptor.objectIndex == 0u));

    ASSERT_NE(
        firstDescriptor.stableSceneIdentity.primitiveIndex,
        secondDescriptor.stableSceneIdentity.primitiveIndex);
    const auto& hiddenDescriptor = firstDescriptor.objectIndex == 0u
        ? firstDescriptor
        : secondDescriptor;
    auto* hiddenObject = hiddenDescriptor.stableSceneIdentity.primitiveIndex == 0u
        ? &firstObject
        : &secondObject;
    const auto retainedBefore = firstDescriptor.objectIndex == 0u ? secondDescriptor : firstDescriptor;
    ASSERT_NE(
        retainedBefore.stableSceneIdentity,
        NLS::Render::StaticDrawSceneIdentity {});
    ASSERT_NE(retainedBefore.objectIndex, 0u);

    hiddenObject->GetTransform()->SetWorldPosition({ 250.0f, 0.0f, -6.0f });
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 0u);
    const auto secondVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(secondVisible.opaques.size(), 1u);

    NLS::Engine::EngineDrawableDescriptor retainedAfter;
    ASSERT_TRUE(secondVisible.opaques.front().second.TryGetDescriptor(retainedAfter));
    EXPECT_EQ(retainedAfter.stableSceneIdentity, retainedBefore.stableSceneIdentity);
    EXPECT_EQ(retainedAfter.objectIndex, retainedBefore.objectIndex);
}

TEST(RenderSceneCacheTests, BaseSceneRendererPreservesTrustedSingleObjectIndexAcrossVisibilityChanges)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    auto& driver = EnsureRenderSceneTestDriver();
    QueueSortFixture fixture;
    auto& firstObject = fixture.AddObject(
        "BaseRendererHiddenAfterFirstFrame",
        *fixture.sharedMesh,
        fixture.opaqueMaterialA,
        6.0f);
    auto& secondObject = fixture.AddObject(
        "BaseRendererRetainedAcrossFrames",
        *fixture.otherMesh,
        fixture.opaqueMaterialB,
        8.0f);
    firstObject.GetTransform()->SetWorldPosition({ 0.0f, 0.0f, -6.0f });
    secondObject.GetTransform()->SetWorldPosition({ 0.0f, 0.0f, -8.0f });
    firstObject.GetComponent<NLS::Engine::MeshRenderer>()
        ->SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
    secondObject.GetComponent<NLS::Engine::MeshRenderer>()
        ->SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);

    SceneDrawableProbeRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        fixture.scene,
        CreateForwardFrustum(),
        nullptr
    });

    NLS::Maths::Transform cameraTransform;
    NLS::Render::Camera camera(&cameraTransform);
    camera.SetFrustumGeometryCulling(true);
    camera.CacheMatrices(128u, 128u);
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 128u;
    frameDescriptor.renderHeight = 128u;
    frameDescriptor.camera = &camera;

    const auto firstVisible = renderer.CaptureSceneDrawables(frameDescriptor);
    ASSERT_EQ(firstVisible.opaques.size(), 2u);
    NLS::Engine::EngineDrawableDescriptor firstDescriptor;
    NLS::Engine::EngineDrawableDescriptor secondDescriptor;
    ASSERT_TRUE(firstVisible.opaques[0].second.TryGetDescriptor(firstDescriptor));
    ASSERT_TRUE(firstVisible.opaques[1].second.TryGetDescriptor(secondDescriptor));
    ASSERT_NE(firstDescriptor.objectIndex, secondDescriptor.objectIndex);
    ASSERT_TRUE(
        (firstDescriptor.objectIndex == 0u && secondDescriptor.objectIndex == 1u) ||
        (firstDescriptor.objectIndex == 1u && secondDescriptor.objectIndex == 0u));

    const auto& hiddenDescriptor = firstDescriptor.objectIndex == 0u
        ? firstDescriptor
        : secondDescriptor;
    auto* hiddenObject = hiddenDescriptor.stableSceneIdentity.primitiveIndex == 0u
        ? &firstObject
        : &secondObject;
    const auto retainedBefore = firstDescriptor.objectIndex == 0u ? secondDescriptor : firstDescriptor;
    ASSERT_NE(retainedBefore.objectIndex, 0u);

    hiddenObject->GetTransform()->SetWorldPosition({ 250.0f, 0.0f, -6.0f });
    const auto secondVisible = renderer.CaptureSceneDrawables(frameDescriptor);
    ASSERT_EQ(secondVisible.opaques.size(), 1u);
    NLS::Engine::EngineDrawableDescriptor retainedAfter;
    ASSERT_TRUE(secondVisible.opaques.front().second.TryGetDescriptor(retainedAfter));
    EXPECT_EQ(retainedAfter.stableSceneIdentity, retainedBefore.stableSceneIdentity);
    EXPECT_EQ(retainedAfter.objectIndex, retainedBefore.objectIndex);
}

TEST(RenderSceneCacheTests, CachedOpaqueSortTokenReusesAcrossCameraMovesAndRebuildsForDrawRevisions)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    RenderableFixture fixture;
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.material;

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 1u);
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.cameraPosition = { 0.0f, 0.0f, 0.0f };
    const auto firstVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(firstVisible.opaques.size(), 1u);
    NLS::Engine::EngineDrawableDescriptor firstDescriptor;
    ASSERT_TRUE(firstVisible.opaques.front().second.TryGetDescriptor(firstDescriptor));
    EXPECT_NE(
        firstDescriptor.opaqueSortToken,
        NLS::Engine::EngineDrawableDescriptor::kInvalidOpaqueSortToken);
    auto optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();
    EXPECT_EQ(optimizationStats.opaqueSortTokenHitCount, 1u);
    EXPECT_EQ(optimizationStats.opaqueSortTokenRebuildCount, 1u);
    EXPECT_EQ(renderScene.GetOpaqueSortTokenBuildCountForTesting(), 1u);

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 0u);
    visibilityOptions.cameraPosition = { 10.0f, 3.0f, -4.0f };
    const auto cameraMovedVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(cameraMovedVisible.opaques.size(), 1u);
    NLS::Engine::EngineDrawableDescriptor cameraMovedDescriptor;
    ASSERT_TRUE(cameraMovedVisible.opaques.front().second.TryGetDescriptor(cameraMovedDescriptor));
    EXPECT_EQ(cameraMovedDescriptor.opaqueSortToken, firstDescriptor.opaqueSortToken);
    optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();
    EXPECT_EQ(optimizationStats.opaqueSortTokenHitCount, 1u);
    EXPECT_EQ(optimizationStats.opaqueSortTokenRebuildCount, 0u);
    EXPECT_EQ(renderScene.GetOpaqueSortTokenBuildCountForTesting(), 1u);

    fixture.material.SetBackfaceCulling(!fixture.material.HasBackfaceCulling());
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 1u);
    const auto materialChangedVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(materialChangedVisible.opaques.size(), 1u);
    NLS::Engine::EngineDrawableDescriptor materialChangedDescriptor;
    ASSERT_TRUE(materialChangedVisible.opaques.front().second.TryGetDescriptor(materialChangedDescriptor));
    EXPECT_NE(materialChangedDescriptor.opaqueSortToken, firstDescriptor.opaqueSortToken);
    optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();
    EXPECT_EQ(optimizationStats.opaqueSortTokenHitCount, 1u);
    EXPECT_EQ(optimizationStats.opaqueSortTokenRebuildCount, 1u);
    EXPECT_EQ(renderScene.GetOpaqueSortTokenBuildCountForTesting(), 2u);

    fixture.mesh->Reload(
        {
            VertexAt(-0.75f, -0.5f, 0.0f),
            VertexAt(0.75f, -0.5f, 0.0f),
            VertexAt(0.0f, 0.75f, 0.0f)
        },
        { 0u, 1u, 2u },
        0u,
        NLS::Render::MeshBufferUploadMode::GpuOnly,
        { { 0.0f, 0.0f, 0.0f }, 1.0f });
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 1u);
    const auto meshChangedVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(meshChangedVisible.opaques.size(), 1u);
    optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();
    EXPECT_EQ(optimizationStats.opaqueSortTokenHitCount, 1u);
    EXPECT_EQ(optimizationStats.opaqueSortTokenRebuildCount, 1u);
    EXPECT_EQ(renderScene.GetOpaqueSortTokenBuildCountForTesting(), 3u);
}

TEST(RenderSceneCacheTests, TransparentAndDecalOrderingRemainCameraDistanceDependentWithoutOpaqueTokens)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    fixture.AddObject("TransparentNear", *fixture.sharedMesh, fixture.transparentMaterial, 3.0f);
    fixture.AddObject("TransparentFar", *fixture.otherMesh, fixture.transparentMaterial, 30.0f);
    fixture.AddObject("DecalNear", *fixture.sharedMesh, fixture.decalMaterial, 4.0f);
    fixture.AddObject("DecalFar", *fixture.otherMesh, fixture.decalMaterial, 40.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 4u);

    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.cameraPosition = { 0.0f, 0.0f, 0.0f };
    const auto originVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(originVisible.transparents.size(), 2u);
    ASSERT_EQ(originVisible.decals.size(), 2u);
    EXPECT_EQ(originVisible.transparents.front().second.mesh, fixture.otherMesh);
    EXPECT_EQ(originVisible.decals.front().second.mesh, fixture.otherMesh);

    for (const auto* queue : { &originVisible.transparents, &originVisible.decals })
    {
        for (const auto& entry : *queue)
        {
            NLS::Engine::EngineDrawableDescriptor descriptor;
            ASSERT_TRUE(entry.second.TryGetDescriptor(descriptor));
            EXPECT_EQ(
                descriptor.opaqueSortToken,
                NLS::Engine::EngineDrawableDescriptor::kInvalidOpaqueSortToken);
        }
    }
    auto optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();
    EXPECT_EQ(optimizationStats.opaqueSortTokenHitCount, 0u);
    EXPECT_EQ(optimizationStats.opaqueSortTokenRebuildCount, 0u);

    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 0u);
    visibilityOptions.cameraPosition = { 100.0f, 0.0f, 0.0f };
    const auto movedVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(movedVisible.transparents.size(), 2u);
    ASSERT_EQ(movedVisible.decals.size(), 2u);
    EXPECT_EQ(movedVisible.transparents.front().second.mesh, fixture.sharedMesh);
    EXPECT_EQ(movedVisible.decals.front().second.mesh, fixture.sharedMesh);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(RenderSceneCacheTests, OpaqueSortKeepsStableAndDistanceFallbackKeysInStrictOrder)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    fixture.AddObject("StableHigh", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("StableLow", *fixture.sharedMesh, fixture.opaqueMaterialA, 12.0f);
    fixture.AddObject("DistanceFallback", *fixture.sharedMesh, fixture.opaqueMaterialA, 24.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 3u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });
    ASSERT_EQ(visible.opaques.size(), 1u);
    auto splitDrawables = ExpandMergedOpaqueForShadowFlagTest(visible.opaques.front());
    ASSERT_EQ(splitDrawables.size(), 3u);

    const std::array<uint64_t, 3u> stableSortKeys = {
        20u,
        10u,
        NLS::Engine::EngineDrawableDescriptor::kInvalidStableSortKey
    };
    const std::array<float, 3u> distances = { 100.0f, 0.0f, 50.0f };
    for (size_t index = 0u; index < splitDrawables.size(); ++index)
    {
        auto* descriptor = splitDrawables[index].second.TryGetDescriptor<
            NLS::Engine::EngineDrawableDescriptor>();
        ASSERT_NE(descriptor, nullptr);
        descriptor->stableSortKey = stableSortKeys[index];
        splitDrawables[index].first = distances[index];
    }

    renderScene.FinalizeOpaqueQueueForTesting(splitDrawables);

    ASSERT_EQ(splitDrawables.size(), 1u);
    NLS::Engine::EngineDrawableDescriptor mergedDescriptor;
    ASSERT_TRUE(splitDrawables.front().second.TryGetDescriptor(mergedDescriptor));
    ASSERT_EQ(mergedDescriptor.instanceModelMatrices.size(), 3u);
    EXPECT_FLOAT_EQ(mergedDescriptor.instanceModelMatrices[0].data[3], 12.0f);
    EXPECT_FLOAT_EQ(mergedDescriptor.instanceModelMatrices[1].data[3], 4.0f);
    EXPECT_FLOAT_EQ(mergedDescriptor.instanceModelMatrices[2].data[3], 24.0f);
}

TEST(RenderSceneCacheTests, PreparedQueueReuseUpdatesCameraDistancesAndKeepsFrameOwnership)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();
    QueueSortFixture fixture;
    fixture.AddObject("First", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("Second", *fixture.otherMesh, fixture.opaqueMaterialB, 12.0f);
    NLS::Engine::LargeSceneSettings settings;
    settings.enableLOD = false;
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions sync;
    sync.defaultMaterial = &fixture.opaqueMaterialA;
    sync.largeSceneSettings = &settings;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync).addedPrimitiveCount, 2u);
    NLS::Engine::RenderSceneVisibilityOptions view;
    view.largeSceneSettings = &settings;
    (void)renderScene.GatherVisibleCommands(view);
    auto first = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(first.opaques.size(), 2u);
    first.opaques.front().second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>()->modelMatrix.data[3] = 999.0f;
    view.cameraPosition = { 20.0f, 0.0f, 0.0f };
    const auto moved = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(moved.opaques.size(), 2u);
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
    EXPECT_EQ(renderScene.GetLastLargeSceneTelemetry().finalizationTouchedCommandCount, 0u);
    for (const auto& entry : moved.opaques)
    {
        const auto expectedX = entry.second.mesh == fixture.sharedMesh ? 4.0f : 12.0f;
        const auto* descriptor = entry.second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>();
        ASSERT_NE(descriptor, nullptr);
        EXPECT_FLOAT_EQ(descriptor->modelMatrix.data[3], expectedX);
        EXPECT_FLOAT_EQ(entry.first, 20.0f - expectedX);
    }
}

TEST(RenderSceneCacheTests, PreparedQueueReuseInvalidatesTransformsAndMaterialClassification)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();
    QueueSortFixture fixture;
    auto& first = fixture.AddObject("First", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("Second", *fixture.otherMesh, fixture.opaqueMaterialB, 12.0f);
    NLS::Engine::LargeSceneSettings settings;
    settings.enableLOD = false;
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions sync;
    sync.defaultMaterial = &fixture.opaqueMaterialA;
    sync.largeSceneSettings = &settings;
    NLS::Engine::RenderSceneVisibilityOptions view;
    view.largeSceneSettings = &settings;
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    (void)renderScene.GatherVisibleCommands(view);
    (void)renderScene.GatherVisibleCommands(view);
    (void)renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
    first.GetTransform()->SetWorldPosition({ 9.0f, 0.0f, 0.0f });
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    const auto transformed = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(transformed.opaques.size(), 2u);
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
    for (const auto& entry : transformed.opaques)
        if (entry.second.mesh == fixture.sharedMesh)
            EXPECT_FLOAT_EQ(entry.second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>()->modelMatrix.data[3], 9.0f);
    (void)renderScene.GatherVisibleCommands(view);
    (void)renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 2u);
    fixture.opaqueMaterialA.SetBlendable(true);
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    const auto changed = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(changed.opaques.size(), 1u);
    ASSERT_EQ(changed.transparents.size(), 1u);
    EXPECT_EQ(changed.transparents.front().second.mesh, fixture.sharedMesh);
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 2u);
}

TEST(RenderSceneCacheTests, PreparedQueueRetainsCapturedMaterialAcrossSynchronizations)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();
    QueueSortFixture fixture;
    fixture.AddObject("First", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    NLS::Engine::LargeSceneSettings settings;
    settings.enableLOD = false;
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions sync;
    sync.defaultMaterial = &fixture.opaqueMaterialA;
    sync.largeSceneSettings = &settings;
    NLS::Engine::RenderSceneVisibilityOptions view;
    view.largeSceneSettings = &settings;
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    (void)renderScene.GatherVisibleCommands(view);
    (void)renderScene.GatherVisibleCommands(view);
    (void)renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
    const auto capturedRevision = fixture.opaqueMaterialA.GetParameterRevision();
    const std::weak_ptr<NLS::Render::Material> original = fixture.opaqueMaterialA.CaptureRenderSnapshot();
    fixture.opaqueMaterialA.Set("u_Diffuse", NLS::Maths::Vector4{ 0.1f, 0.2f, 0.3f, 1.0f });
    const auto queued = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(queued.opaques.size(), 1u);
    const auto* previous = queued.opaques.front().second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>();
    ASSERT_NE(previous, nullptr);
    EXPECT_EQ(previous->materialParameterRevision, capturedRevision);
    EXPECT_NE(capturedRevision, fixture.opaqueMaterialA.GetParameterRevision());
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 2u);

    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    const auto changed = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(changed.opaques.size(), 1u);
    const auto* descriptor = changed.opaques.front().second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>();
    ASSERT_NE(descriptor, nullptr);
    EXPECT_EQ(descriptor->materialParameterRevision, fixture.opaqueMaterialA.GetParameterRevision());
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 2u);
    ASSERT_FALSE(original.expired());
    ASSERT_EQ(queued.opaques.front().second.material, original.lock().get());
    EXPECT_EQ(queued.opaques.front().second.material->GetParameterRevision(), capturedRevision);
}

TEST(RenderSceneCacheTests, PreparedQueueReuseRechecksFrustumAndMeshReplacement)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();
    QueueSortFixture fixture;
    auto& first = fixture.AddObject("First", *fixture.sharedMesh, fixture.opaqueMaterialA, 0.0f);
    auto& second = fixture.AddObject("Second", *fixture.otherMesh, fixture.opaqueMaterialB, 12.0f);
    first.GetTransform()->SetWorldPosition({ 0.0f, 0.0f, -5.0f });
    second.GetTransform()->SetWorldPosition({ 12.0f, 0.0f, -5.0f });
    NLS::Engine::LargeSceneSettings settings;
    settings.enableLOD = false;
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions sync;
    sync.defaultMaterial = &fixture.opaqueMaterialA;
    sync.largeSceneSettings = &settings;
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    auto frustum = CreateForwardFrustum();
    NLS::Engine::RenderSceneVisibilityOptions view;
    view.largeSceneSettings = &settings;
    view.frustum = &frustum;
    ASSERT_EQ(renderScene.GatherVisibleCommands(view).opaques.size(), 1u);
    ASSERT_EQ(renderScene.GatherVisibleCommands(view).opaques.size(), 1u);
    ASSERT_EQ(renderScene.GatherVisibleCommands(view).opaques.size(), 1u);
    ASSERT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
    view.cameraPosition = { 12.0f, 0.0f, 0.0f };
    frustum.CalculateFrustum(NLS::Maths::Matrix4::CreatePerspective(90.0f, 1.0f, 0.1f, 100.0f) *
        NLS::Maths::Matrix4::CreateView(12.0f, 0.0f, 0.0f, 12.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f));
    const auto moved = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(moved.opaques.size(), 1u);
    EXPECT_EQ(moved.opaques.front().second.mesh, fixture.otherMesh);
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
    second.GetComponent<NLS::Engine::MeshFilter>()->SetMesh(fixture.sharedMesh);
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    const auto replaced = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(replaced.opaques.size(), 1u);
    EXPECT_EQ(replaced.opaques.front().second.mesh, fixture.sharedMesh);
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
}

TEST(RenderSceneCacheTests, PreparedQueueReuseKeepsDecalsAndTransparentSortingCurrent)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();
    QueueSortFixture fixture;
    fixture.AddObject("Opaque", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("Decal", *fixture.otherMesh, fixture.decalMaterial, 8.0f);
    fixture.AddObject("GlassFar", *fixture.sharedMesh, fixture.transparentMaterial, 12.0f);
    fixture.AddObject("GlassNear", *fixture.otherMesh, fixture.transparentMaterial, 2.0f);
    NLS::Engine::LargeSceneSettings settings;
    settings.enableLOD = false;
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions sync;
    sync.defaultMaterial = &fixture.opaqueMaterialA;
    sync.largeSceneSettings = &settings;
    NLS::Engine::RenderSceneVisibilityOptions view;
    view.largeSceneSettings = &settings;
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    for (int frame = 0; frame < 3; ++frame) (void)renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
    view.cameraPosition = { 20.0f, 0.0f, 0.0f };
    const auto moved = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(moved.opaques.size(), 1u);
    ASSERT_EQ(moved.decals.size(), 1u);
    ASSERT_EQ(moved.transparents.size(), 2u);
    EXPECT_EQ(moved.transparents.front().second.mesh, fixture.otherMesh);
    EXPECT_FLOAT_EQ(moved.transparents.front().first, 18.0f);
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 2u);
    const std::weak_ptr<NLS::Render::Material> glass = fixture.transparentMaterial.CaptureRenderSnapshot();
    ASSERT_EQ(moved.transparents.front().second.material, glass.lock().get());
    fixture.transparentMaterial.SetBlendable(false);
    const auto queued = renderScene.GatherVisibleCommands(view);
    EXPECT_EQ(queued.transparents.size(), 2u);
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 3u);
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    const auto changed = renderScene.GatherVisibleCommands(view);
    EXPECT_EQ(changed.opaques.size(), 3u);
    EXPECT_TRUE(changed.transparents.empty());
    EXPECT_EQ(changed.decals.size(), 1u);
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 3u);
    ASSERT_FALSE(glass.expired());
    EXPECT_TRUE(moved.transparents.front().second.material->IsBlendable());
}

TEST(RenderSceneCacheTests, PreparedQueueReuseRechecksObjectCapacityAndPrimitiveLifetime)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();
    QueueSortFixture fixture;
    auto& first = fixture.AddObject("First", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("Second", *fixture.otherMesh, fixture.opaqueMaterialB, 12.0f);
    NLS::Engine::LargeSceneSettings settings;
    settings.enableLOD = false;
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions sync;
    sync.defaultMaterial = &fixture.opaqueMaterialA;
    sync.largeSceneSettings = &settings;
    NLS::Engine::RenderSceneVisibilityOptions view;
    view.largeSceneSettings = &settings;
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    (void)renderScene.GatherVisibleCommands(view);
    (void)renderScene.GatherVisibleCommands(view);
    (void)renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
    ASSERT_TRUE(fixture.scene.DestroyGameObject(first));
    fixture.AddObject("Replacement", *fixture.sharedMesh, fixture.opaqueMaterialA, 8.0f);
    NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, sync);
    ASSERT_EQ(renderScene.GatherVisibleCommands(view).opaques.size(), 2u);
    EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
    {
        ScopedObjectDataCountLimitOverride limit(1u);
        const auto limited = renderScene.GatherVisibleCommands(view);
        EXPECT_LE(limited.opaques.size(), 1u);
        EXPECT_EQ(renderScene.GetPreparedVisibleQueueCacheHitCountForTesting(), 1u);
    }
    const auto restored = renderScene.GatherVisibleCommands(view);
    EXPECT_EQ(restored.opaques.size(), 2u);
    for (const auto& entry : restored.opaques)
        if (entry.second.mesh == fixture.sharedMesh)
            EXPECT_FLOAT_EQ(entry.second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>()->modelMatrix.data[3], 8.0f);
}

TEST(RenderSceneCacheTests, ShadowCastFlagDifferenceSplitsDynamicInstances)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    fixture.AddObject("CastA", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("CastB", *fixture.sharedMesh, fixture.opaqueMaterialA, 8.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 2u);

    auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });
    ASSERT_EQ(visible.opaques.size(), 1u);
    auto splitDrawables = ExpandMergedOpaqueForShadowFlagTest(visible.opaques.front());
    ASSERT_EQ(splitDrawables.size(), 2u);

    NLS::Engine::EngineDrawableDescriptor secondDescriptor;
    ASSERT_TRUE(splitDrawables[1].second.TryGetDescriptor(secondDescriptor));
    secondDescriptor.objectFlags &= ~NLS::Render::kDrawableObjectFlagCastShadows;
    splitDrawables[1].second.RemoveDescriptor<NLS::Engine::EngineDrawableDescriptor>();
    splitDrawables[1].second.AddDescriptor(secondDescriptor);

    renderScene.FinalizeOpaqueQueueForTesting(splitDrawables);
    EXPECT_EQ(splitDrawables.size(), 2u);
}

TEST(RenderSceneCacheTests, ShadowReceiveFlagDifferenceSplitsDynamicInstances)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    fixture.AddObject("ReceiveA", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("ReceiveB", *fixture.sharedMesh, fixture.opaqueMaterialA, 8.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 2u);

    auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });
    ASSERT_EQ(visible.opaques.size(), 1u);
    auto splitDrawables = ExpandMergedOpaqueForShadowFlagTest(visible.opaques.front());
    ASSERT_EQ(splitDrawables.size(), 2u);

    NLS::Engine::EngineDrawableDescriptor secondDescriptor;
    ASSERT_TRUE(splitDrawables[1].second.TryGetDescriptor(secondDescriptor));
    secondDescriptor.objectFlags &= ~NLS::Render::kDrawableObjectFlagReceiveShadows;
    splitDrawables[1].second.RemoveDescriptor<NLS::Engine::EngineDrawableDescriptor>();
    splitDrawables[1].second.AddDescriptor(secondDescriptor);

    renderScene.FinalizeOpaqueQueueForTesting(splitDrawables);
    EXPECT_EQ(splitDrawables.size(), 2u);
}
#endif

TEST(RenderSceneCacheTests, DynamicInstancingKeepsSiblingVisibleAfterDeletingOneSharedPrefabLikeObject)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    auto& first = fixture.AddObject("SharedPrefabA", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("SharedPrefabB", *fixture.sharedMesh, fixture.opaqueMaterialA, 12.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 2u);
    ASSERT_EQ(renderScene.GatherVisibleCommands({ nullptr, {} }).opaques.size(), 1u);

    ASSERT_TRUE(fixture.scene.DestroyGameObject(first));
    const auto afterDelete = NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions);
    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });

    EXPECT_EQ(afterDelete.removedPrimitiveCount, 1u);
    ASSERT_EQ(visible.opaques.size(), 1u)
        << "Deleting one instance from a dynamically-instanced prefab group must not drop the sibling draw.";
    EXPECT_EQ(visible.opaques.front().second.mesh, fixture.sharedMesh);
    EXPECT_EQ(ResolveVisibleInstanceCount(visible.opaques.front().second), 1u);
}

TEST(RenderSceneCacheTests, DynamicInstancingKeepsPersistentNonContiguousObjectIndices)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    fixture.AddObject("IndirectA", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("IndirectB", *fixture.sharedMesh, fixture.opaqueMaterialA, 8.0f);
    auto& removed = fixture.AddObject("IndirectRemoved", *fixture.sharedMesh, fixture.opaqueMaterialA, 12.0f);
    fixture.AddObject("IndirectC", *fixture.sharedMesh, fixture.opaqueMaterialA, 16.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 4u);

    // Freeing the third proxy slot leaves persistent object slots {0, 1, 3}.
    ASSERT_TRUE(fixture.scene.DestroyGameObject(removed));
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).removedPrimitiveCount, 1u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });
    ASSERT_EQ(visible.opaques.size(), 1u);

    NLS::Engine::EngineDrawableDescriptor descriptor;
    ASSERT_TRUE(visible.opaques.front().second.TryGetDescriptor(descriptor));
    EXPECT_EQ(descriptor.objectCount, 3u);
    ASSERT_EQ(descriptor.instanceObjectIndices.size(), 3u);

    auto indices = descriptor.instanceObjectIndices;
    std::sort(indices.begin(), indices.end());
    EXPECT_EQ(indices[0], 0u);
    EXPECT_EQ(indices[1], 1u);
    EXPECT_EQ(indices[2], 3u);

    const auto optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();
    EXPECT_EQ(optimizationStats.dynamicInstanceGroupCount, 1u);
    EXPECT_EQ(optimizationStats.largestInstanceGroupSize, 3u);
}
TEST(RenderSceneCacheTests, DynamicInstancingBuildsMergedDescriptorInLinearPass)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    constexpr size_t kInstanceCount = 96u;
    for (size_t index = 0u; index < kInstanceCount; ++index)
    {
        fixture.AddObject(
            ("LinearInstance" + std::to_string(index)).c_str(),
            *fixture.sharedMesh,
            fixture.opaqueMaterialA,
            static_cast<float>(index));
    }

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, kInstanceCount);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });

    ASSERT_EQ(visible.opaques.size(), 1u);
    const auto& drawable = visible.opaques.front().second;
    EXPECT_EQ(ResolveVisibleInstanceCount(drawable), kInstanceCount);

    NLS::Engine::EngineDrawableDescriptor descriptor;
    ASSERT_TRUE(drawable.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(descriptor));
    EXPECT_EQ(descriptor.objectCount, kInstanceCount);
    ASSERT_EQ(descriptor.instanceModelMatrices.size(), kInstanceCount);
    EXPECT_EQ(descriptor.instanceModelMatrices.capacity(), kInstanceCount);
    EXPECT_FLOAT_EQ(descriptor.instanceModelMatrices.front().data[3], 0.0f);
    EXPECT_FLOAT_EQ(descriptor.instanceModelMatrices.back().data[3], static_cast<float>(kInstanceCount - 1u));

    const auto optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();
    EXPECT_EQ(optimizationStats.rawVisibleObjectCount, kInstanceCount);
    EXPECT_EQ(optimizationStats.submittedSceneDrawCount, 1u);
    EXPECT_EQ(optimizationStats.dynamicInstanceGroupCount, 1u);
    EXPECT_EQ(optimizationStats.largestInstanceGroupSize, kInstanceCount);
    EXPECT_EQ(optimizationStats.cachedCommandRebuildCount, kInstanceCount);
}

TEST(RenderSceneCacheTests, DynamicInstancingRejectsIncompatibleMeshMaterialAndTransparentCommands)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    fixture.AddObject("CompatibleA", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("CompatibleB", *fixture.sharedMesh, fixture.opaqueMaterialA, 8.0f);
    fixture.AddObject("DifferentMaterial", *fixture.sharedMesh, fixture.opaqueMaterialB, 12.0f);
    fixture.AddObject("DifferentMesh", *fixture.otherMesh, fixture.opaqueMaterialA, 16.0f);
    fixture.AddObject("TransparentA", *fixture.sharedMesh, fixture.transparentMaterial, 20.0f);
    fixture.AddObject("TransparentB", *fixture.sharedMesh, fixture.transparentMaterial, 24.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 6u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });

    ASSERT_EQ(visible.opaques.size(), 3u);
    const auto mergedOpaqueCount = static_cast<size_t>(std::count_if(
        visible.opaques.begin(),
        visible.opaques.end(),
        [](const auto& entry)
        {
            return ResolveVisibleInstanceCount(entry.second) == 2u;
        }));
    EXPECT_EQ(mergedOpaqueCount, 1u);

    ASSERT_EQ(visible.transparents.size(), 2u);
    for (const auto& entry : visible.transparents)
        EXPECT_EQ(ResolveVisibleInstanceCount(entry.second), 1u);
}

TEST(RenderSceneCacheTests, DynamicInstancingRejectsDifferentUserMatrices)
{
    QueueSortFixture fixture;
    fixture.AddObject("UserMatrixA", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("UserMatrixB", *fixture.sharedMesh, fixture.opaqueMaterialA, 8.0f);

    auto& objects = fixture.scene.GetGameObjects();
    ASSERT_GE(objects.size(), 2u);
    auto* secondRenderer = objects[1]->GetComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(secondRenderer, nullptr);
    secondRenderer->SetUserMatrixElement(0u, 3u, 7.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 2u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });

    ASSERT_EQ(visible.opaques.size(), 2u);
    for (const auto& entry : visible.opaques)
        EXPECT_EQ(ResolveVisibleInstanceCount(entry.second), 1u);
}

TEST(RenderSceneCacheTests, DynamicInstancingSplitsSubmittedDrawsWhenObjectDataLimitIsExceeded)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

#if defined(NLS_ENABLE_TEST_HOOKS)
    QueueSortFixture fixture;
    for (size_t index = 0u; index < 4u; ++index)
    {
        fixture.AddObject(
            ("SplitInstance" + std::to_string(index)).c_str(),
            *fixture.sharedMesh,
            fixture.opaqueMaterialA,
            static_cast<float>(index));
    }

    NLS::Engine::RenderScene renderScene;
    const ScopedObjectDataCountPerDrawLimitOverride scopedPerDrawLimit(3u);
    EXPECT_EQ(NLS::Render::GetObjectDataCountPerDrawLimitForTesting(), 3u);
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 4u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });
    const auto optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();

    ASSERT_EQ(visible.opaques.size(), 2u);
    EXPECT_EQ(ResolveVisibleInstanceCount(visible.opaques[0].second), 3u);
    EXPECT_EQ(ResolveVisibleInstanceCount(visible.opaques[1].second), 1u);

    NLS::Engine::EngineDrawableDescriptor firstDescriptor;
    NLS::Engine::EngineDrawableDescriptor secondDescriptor;
    ASSERT_TRUE(visible.opaques[0].second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(firstDescriptor));
    ASSERT_TRUE(visible.opaques[1].second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(secondDescriptor));
    EXPECT_EQ(firstDescriptor.objectIndex, 0u);
    EXPECT_EQ(firstDescriptor.objectCount, 3u);
    EXPECT_EQ(secondDescriptor.objectIndex, 3u);
    EXPECT_EQ(secondDescriptor.objectCount, 1u);

    EXPECT_EQ(optimizationStats.rawVisibleObjectCount, 4u);
    EXPECT_EQ(optimizationStats.submittedSceneDrawCount, 2u);
    EXPECT_EQ(optimizationStats.dynamicInstanceGroupCount, 1u);
    EXPECT_EQ(optimizationStats.largestInstanceGroupSize, 3u);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to override object-data limits.";
#endif
}

TEST(RenderSceneCacheTests, DynamicInstancingDropsOverflowObjectsWithDiagnosticWhenObjectDataCapacityIsExceeded)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

#if defined(NLS_ENABLE_TEST_HOOKS)
    QueueSortFixture fixture;
    for (size_t index = 0u; index < 4u; ++index)
    {
        fixture.AddObject(
            ("OverflowInstance" + std::to_string(index)).c_str(),
            *fixture.sharedMesh,
            fixture.opaqueMaterialA,
            static_cast<float>(index));
    }

    NLS::Engine::RenderScene renderScene;
    const ScopedObjectDataCountLimitOverride scopedTotalLimit(3u);
    EXPECT_EQ(NLS::Render::GetObjectDataCountLimitForTesting(), 3u);
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 4u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });
    const auto optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();

    ASSERT_EQ(visible.opaques.size(), 1u);
    EXPECT_EQ(ResolveVisibleInstanceCount(visible.opaques[0].second), 3u);

    NLS::Engine::EngineDrawableDescriptor assignedDescriptor;
    ASSERT_TRUE(visible.opaques[0].second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(assignedDescriptor));
    EXPECT_EQ(assignedDescriptor.objectIndex, 0u);
    EXPECT_EQ(assignedDescriptor.objectCount, 3u);

    EXPECT_EQ(optimizationStats.rawVisibleObjectCount, 4u);
    EXPECT_EQ(optimizationStats.submittedSceneDrawCount, 1u);
    EXPECT_EQ(optimizationStats.dynamicInstanceGroupCount, 1u);
    EXPECT_EQ(optimizationStats.largestInstanceGroupSize, 3u);
    EXPECT_EQ(optimizationStats.objectDataOverflowDroppedObjectCount, 1u);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to override object-data limits.";
#endif
}

TEST(RenderSceneCacheTests, NonIndexedObjectDataDrawsDoNotConsumeGlobalObjectDataCapacity)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    QueueSortFixture fixture;
    auto* legacyShader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Unlit.hlsl");
    ASSERT_NE(legacyShader, nullptr);
    ASSERT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*legacyShader));

    NLS::Render::Material legacyMaterial;
    legacyMaterial.SetShader(legacyShader);
    for (size_t index = 0u; index < 4u; ++index)
    {
        fixture.AddObject(
            ("LegacyObjectDataInstance" + std::to_string(index)).c_str(),
            *fixture.sharedMesh,
            legacyMaterial,
            static_cast<float>(index));
    }

    NLS::Engine::RenderScene renderScene;
    const ScopedObjectDataCountLimitOverride scopedTotalLimit(3u);
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &legacyMaterial;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 4u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });
    const auto optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();

    EXPECT_EQ(visible.opaques.size(), 4u);
    EXPECT_EQ(optimizationStats.objectDataOverflowDroppedObjectCount, 0u);
    for (const auto& entry : visible.opaques)
    {
        NLS::Engine::EngineDrawableDescriptor descriptor;
        ASSERT_TRUE(entry.second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(descriptor));
        EXPECT_EQ(descriptor.objectIndex, NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex);
    }

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(legacyShader));
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to override object-data limits.";
#endif
}

TEST(RenderSceneCacheTests, DynamicInstancingDropsOverflowObjectsAfterPerDrawChunksWithDiagnostic)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

#if defined(NLS_ENABLE_TEST_HOOKS)
    QueueSortFixture fixture;
    for (size_t index = 0u; index < 8u; ++index)
    {
        fixture.AddObject(
            ("OverflowChunkInstance" + std::to_string(index)).c_str(),
            *fixture.sharedMesh,
            fixture.opaqueMaterialA,
            static_cast<float>(index));
    }

    NLS::Engine::RenderScene renderScene;
    const ScopedObjectDataCountLimitOverride scopedTotalLimit(3u);
    const ScopedObjectDataCountPerDrawLimitOverride scopedPerDrawLimit(3u);
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 8u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });
    const auto optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();

    ASSERT_EQ(visible.opaques.size(), 1u);
    const std::array<uint32_t, 1u> expectedCounts{ 3u };
    for (size_t index = 0u; index < visible.opaques.size(); ++index)
    {
        EXPECT_EQ(ResolveVisibleInstanceCount(visible.opaques[index].second), expectedCounts[index]);
        NLS::Engine::EngineDrawableDescriptor descriptor;
        ASSERT_TRUE(visible.opaques[index].second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(descriptor));
        EXPECT_EQ(descriptor.objectCount, expectedCounts[index]);
        EXPECT_EQ(descriptor.objectIndex, 0u);
    }

    EXPECT_EQ(optimizationStats.rawVisibleObjectCount, 8u);
    EXPECT_EQ(optimizationStats.submittedSceneDrawCount, 1u);
    EXPECT_EQ(optimizationStats.dynamicInstanceGroupCount, 1u);
    EXPECT_EQ(optimizationStats.largestInstanceGroupSize, 3u);
    EXPECT_EQ(optimizationStats.objectDataOverflowDroppedObjectCount, 5u);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to override object-data limits.";
#endif
}

TEST(RenderSceneCacheTests, DenseCompatibleInstancesStayBoundedBySubmittedDrawLimit)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

#if defined(NLS_ENABLE_TEST_HOOKS)
    QueueSortFixture fixture;
    constexpr size_t kInstanceCount = 513u;
    for (size_t index = 0u; index < kInstanceCount; ++index)
    {
        fixture.AddObject(
            ("DenseInstance" + std::to_string(index)).c_str(),
            *fixture.sharedMesh,
            fixture.opaqueMaterialA,
            static_cast<float>(index % 64u));
    }

    NLS::Engine::RenderScene renderScene;
    const ScopedObjectDataCountPerDrawLimitOverride scopedPerDrawLimit(256u);
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, kInstanceCount);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });
    const auto optimizationStats = renderScene.GetLastDrawCallOptimizationStatsForTesting();

    ASSERT_EQ(visible.opaques.size(), 3u);
    EXPECT_EQ(ResolveVisibleInstanceCount(visible.opaques[0].second), 256u);
    EXPECT_EQ(ResolveVisibleInstanceCount(visible.opaques[1].second), 256u);
    EXPECT_EQ(ResolveVisibleInstanceCount(visible.opaques[2].second), 1u);

    EXPECT_EQ(optimizationStats.rawVisibleObjectCount, kInstanceCount);
    EXPECT_EQ(optimizationStats.submittedSceneDrawCount, 3u);
    EXPECT_EQ(optimizationStats.dynamicInstanceGroupCount, 2u);
    EXPECT_EQ(optimizationStats.largestInstanceGroupSize, 256u);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to override object-data limits.";
#endif
}

TEST(RenderSceneCacheTests, RetainedSingleDrawPreservesMaterialGpuInstances)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    QueueSortFixture fixture;
    fixture.opaqueMaterialA.SetGPUInstances(4);
    fixture.AddObject("MaterialInstancedA", *fixture.sharedMesh, fixture.opaqueMaterialA, 4.0f);
    fixture.AddObject("MaterialInstancedB", *fixture.sharedMesh, fixture.opaqueMaterialA, 8.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &fixture.opaqueMaterialA;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, fixture.scene, syncOptions).rebuiltCachedCommandCount, 2u);

    const auto visible = renderScene.GatherVisibleCommands({ nullptr, {} });

    ASSERT_EQ(visible.opaques.size(), 2u);
    const std::array<float, 2u> expectedTranslations = { 4.0f, 8.0f };
    for (size_t drawIndex = 0u; drawIndex < visible.opaques.size(); ++drawIndex)
    {
        const auto& entry = visible.opaques[drawIndex];
        EXPECT_EQ(entry.second.instanceCount, 0u);
        EXPECT_EQ(ResolveVisibleInstanceCount(entry.second), 4u);

        NLS::Engine::EngineDrawableDescriptor descriptor;
        ASSERT_TRUE(entry.second.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>(descriptor));
        EXPECT_EQ(descriptor.objectIndex, static_cast<uint32_t>(drawIndex * 4u));
        EXPECT_EQ(descriptor.objectCount, 4u);
        ASSERT_EQ(descriptor.instanceModelMatrices.size(), 4u);
        for (const auto& instanceMatrix : descriptor.instanceModelMatrices)
            EXPECT_FLOAT_EQ(instanceMatrix.data[3], expectedTranslations[drawIndex]);
    }
}

TEST(RenderSceneCacheTests, MeshManagerLoadsBundleAndLegacyArtifactsAsRuntimeLODResources)
{
    EnsureRenderSceneTestDriver();
    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_runtime_mesh_lod_" + NLS::Guid::New().ToString()));
    const auto bundlePath = root.Path() / "bundle.nmesh";
    const auto legacyPath = root.Path() / "legacy.nmesh";
    WriteTwoLevelMeshArtifact(bundlePath);
    WriteCubeMeshArtifact(legacyPath);

    NLS::Core::MeshManager meshManager;
    auto* bundleMesh = meshManager.GetResource(bundlePath.string(), true);
    auto* legacyMesh = meshManager.GetResource(legacyPath.string(), true);

    ASSERT_NE(bundleMesh, nullptr);
    ASSERT_EQ(bundleMesh->GetLODCount(), 2u);
    EXPECT_EQ(bundleMesh->GetLODMesh(0u), bundleMesh);
    ASSERT_NE(bundleMesh->GetLODMesh(1u), nullptr);
    EXPECT_EQ(bundleMesh->GetLODMesh(1u)->GetIndexCount(), 3u);
    EXPECT_FLOAT_EQ(bundleMesh->GetLODScreenSize(1u), 0.15f);
    ASSERT_NE(legacyMesh, nullptr);
    EXPECT_EQ(legacyMesh->GetLODCount(), 1u);
    EXPECT_EQ(legacyMesh->GetLODMesh(99u), legacyMesh);
}

TEST(RenderSceneCacheTests, MeshManagerAsyncArtifactReusesEquivalentAbsoluteArtifactPath)
{
    EnsureRenderSceneTestDriver();
    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_runtime_mesh_equivalent_path_" + NLS::Guid::New().ToString()));
    const auto canonicalPath = root.Path() / "mesh.nmesh";
    const auto registeredAliasPath = root.Path() / "nested" / ".." / "mesh.nmesh";
    WriteCubeMeshArtifact(canonicalPath);

    NLS::Core::MeshManager meshManager;
    auto* registeredMesh = meshManager.GetResource(registeredAliasPath.string(), true);
    ASSERT_NE(registeredMesh, nullptr);

    // The thumbnail path can be the normalized absolute artifact path while
    // the scene registered the same resource through a different spelling.
    EXPECT_EQ(meshManager.RequestAsyncArtifact(canonicalPath.string(), true), registeredMesh);
    EXPECT_FALSE(meshManager.IsAsyncArtifactLoadPending(canonicalPath.string()));
}

TEST(RenderSceneCacheTests, MeshManagerReloadReplacesRuntimeLODResources)
{
    EnsureRenderSceneTestDriver();
    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_reload_runtime_mesh_lod_" + NLS::Guid::New().ToString()));
    const auto path = root.Path() / "reload.nmesh";
    WriteTwoLevelMeshArtifact(path);

    NLS::Core::MeshManager meshManager;
    auto* mesh = meshManager.GetResource(path.string(), true);
    ASSERT_NE(mesh, nullptr);
    ASSERT_EQ(mesh->GetLODCount(), 2u);

    WriteCubeMeshArtifact(path);
    meshManager.ReloadResource(mesh, path.string());

    EXPECT_EQ(mesh->GetLODCount(), 1u);
}

TEST(RenderSceneCacheTests, MeshManagerAsyncArtifactPreservesRuntimeLODResources)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect async request state.";
#else
    EnsureRenderSceneTestDriver();
    ScopedRenderSceneCacheJobSystem jobSystem(1u);
    ASSERT_TRUE(jobSystem.IsInitialized());
    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_async_runtime_mesh_lod_" + NLS::Guid::New().ToString()));
    const auto bundlePath = root.Path() / "bundle.nmesh";
    WriteTwoLevelMeshArtifact(bundlePath);

    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
    NLS::Core::MeshManager meshManager;
    EXPECT_EQ(meshManager.RequestAsyncArtifact(bundlePath.string()), nullptr);
    for (size_t attempt = 0u; attempt < 256u && !meshManager.IsResourceRegistered(bundlePath.string()); ++attempt)
    {
        meshManager.PumpAsyncLoads(8u);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    auto* mesh = meshManager.GetResource(bundlePath.string(), false);
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(mesh->GetLODCount(), 2u);
    ASSERT_NE(mesh->GetLODMesh(1u), nullptr);
    EXPECT_EQ(mesh->GetLODMesh(1u)->GetIndexCount(), 3u);
    NLS::Core::MeshManager::ClearAsyncArtifactRequestStateForTesting();
#endif
}

TEST(RenderSceneCacheTests, GatherVisibleCommandsSubmitsSceneSelectedRuntimeMeshLOD)
{
    EnsureRenderSceneTestDriver();
    const ScopedTempDirectory root(
        std::filesystem::temp_directory_path() /
        ("nullus_scene_runtime_mesh_lod_" + NLS::Guid::New().ToString()));
    const auto bundlePath = root.Path() / "bundle.nmesh";
    WriteTwoLevelMeshArtifact(bundlePath);

    NLS::Core::MeshManager meshManager;
    auto* mesh = meshManager.GetResource(bundlePath.string(), true);
    ASSERT_NE(mesh, nullptr);
    ASSERT_EQ(mesh->GetLODCount(), 2u);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
        "App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("RuntimeLODActor");
    actor.GetTransform()->SetWorldPosition({0.0f, 0.0f, -10.0f});
    auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
    meshFilter->SetMesh(mesh);
    meshRenderer->FillWithMaterial(material);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &material;
    NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions);

    NLS::Engine::LargeSceneSettings settings;
    settings.enableLOD = true;
    settings.enableSpatialIndex = false;
    NLS::Engine::RenderSceneVisibilityOptions view;
    view.largeSceneSettings = &settings;
    view.cameraPosition = {0.0f, 0.0f, 0.0f};
    view.verticalFovRadians = 1.57079632679f;
    const auto farQueues = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(farQueues.opaques.size(), 1u);
    EXPECT_EQ(farQueues.opaques[0].second.mesh, mesh->GetLODMesh(1u));

    view.verticalFovRadians = 0.34906585039f;
    const auto narrowFovQueues = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(narrowFovQueues.opaques.size(), 1u);
    EXPECT_EQ(narrowFovQueues.opaques[0].second.mesh, mesh->GetLODMesh(0u));

    view.cameraPosition = {0.0f, 0.0f, -9.0f};
    view.verticalFovRadians = 1.57079632679f;
    const auto nearQueues = renderScene.GatherVisibleCommands(view);
    ASSERT_EQ(nearQueues.opaques.size(), 1u);
    EXPECT_EQ(nearQueues.opaques[0].second.mesh, mesh->GetLODMesh(0u));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RenderSceneCacheTests, MixedRuntimeMeshLODsGroupByResolvedMeshForDynamicInstancing)
{
    NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    EnsureRenderSceneTestDriver();
    auto* mesh = CreateSingleMesh();
    std::vector<std::unique_ptr<NLS::Render::Mesh>> lodResources;
    lodResources.emplace_back(CreateTriangleMesh(0u, {{0.0f, 0.0f, 0.0f}, 1.0f}));
    mesh->SetLODResources(std::move(lodResources), {1.0f, 0.15f});
    ASSERT_EQ(mesh->GetLODCount(), 2u);
    auto* lodMesh = mesh->GetLODMesh(1u);
    ASSERT_NE(lodMesh, nullptr);
    ASSERT_NE(lodMesh, mesh);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
        "App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    NLS::Engine::Scene scene;
    const auto addObject = [&](const char* name, const float z)
    {
        auto& actor = scene.CreateGameObject(name);
        actor.GetTransform()->SetWorldPosition({0.0f, 0.0f, z});
        auto* meshFilter = actor.AddComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = actor.AddComponent<NLS::Engine::MeshRenderer>();
        meshFilter->SetMesh(mesh);
        meshRenderer->FillWithMaterial(material);
    };
    addObject("LOD0First", -1.0f);
    addObject("LOD1First", -10.0f);
    addObject("LOD0Second", -1.0f);
    addObject("LOD1Second", -10.0f);

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 4u);

    NLS::Engine::LargeSceneSettings settings;
    settings.enableLOD = true;
    settings.enableSpatialIndex = false;
    NLS::Engine::RenderSceneVisibilityOptions view;
    view.largeSceneSettings = &settings;
    view.cameraPosition = {0.0f, 0.0f, 0.0f};
    view.verticalFovRadians = 1.57079632679f;
    const auto visible = renderScene.GatherVisibleCommands(view);

    ASSERT_EQ(visible.opaques.size(), 2u)
        << "Resolved LOD meshes must sort into contiguous runs before dynamic instancing.";
    uint64_t baseMeshToken = NLS::Engine::EngineDrawableDescriptor::kInvalidOpaqueSortToken;
    uint64_t lodMeshToken = NLS::Engine::EngineDrawableDescriptor::kInvalidOpaqueSortToken;
    for (const auto& entry : visible.opaques)
    {
        EXPECT_EQ(ResolveVisibleInstanceCount(entry.second), 2u);
        NLS::Engine::EngineDrawableDescriptor descriptor;
        ASSERT_TRUE(entry.second.TryGetDescriptor(descriptor));
        EXPECT_NE(
            descriptor.opaqueSortToken,
            NLS::Engine::EngineDrawableDescriptor::kInvalidOpaqueSortToken);
        if (entry.second.mesh == mesh)
            baseMeshToken = descriptor.opaqueSortToken;
        else if (entry.second.mesh == lodMesh)
            lodMeshToken = descriptor.opaqueSortToken;
        else
            ADD_FAILURE() << "Unexpected resolved LOD mesh.";
    }
    EXPECT_NE(baseMeshToken, NLS::Engine::EngineDrawableDescriptor::kInvalidOpaqueSortToken);
    EXPECT_NE(lodMeshToken, NLS::Engine::EngineDrawableDescriptor::kInvalidOpaqueSortToken);
    EXPECT_NE(baseMeshToken, lodMeshToken);

    const auto stats = renderScene.GetLastDrawCallOptimizationStatsForTesting();
    EXPECT_EQ(stats.rawVisibleObjectCount, 4u);
    EXPECT_EQ(stats.submittedSceneDrawCount, 2u);
    EXPECT_EQ(stats.opaqueSortTokenHitCount, 4u);

    delete mesh;
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

#undef NLS_RENDER_SCENE_CACHE_SKIP_IF_NATIVE_DXC_UNAVAILABLE

TEST(RenderSceneCacheTests, ParsePublicationsAreSharedAndOutliveLaterParses)
{
    // The accessors hand out immutable snapshots rather than references into
    // members a later parse rewrites. Holding one must keep it valid and
    // unchanged even after another parse publishes.
    NLS::Render::DriverSettings driverSettings;
    driverSettings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    NLS::Render::Driver driver(driverSettings);
    ScopedDriverService driverService(driver);
    SceneDrawableProbeRenderer renderer(driver);

    // ParseScene needs a scene descriptor; an empty scene is enough to publish.
    NLS::Engine::Scene scene;
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene,
        std::nullopt,
        nullptr
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    (void)renderer.CaptureSceneDrawables(frameDescriptor);

    const auto firstPickableSources = renderer.GetPublishedPickableSourcesForTesting();
    const auto firstHZBPacketBuild = renderer.GetPublishedHZBPacketBuildForTesting();
    ASSERT_NE(firstPickableSources, nullptr);
    ASSERT_NE(firstHZBPacketBuild, nullptr);
    const size_t firstPickableCount = firstPickableSources->size();

    // A second parse must publish a fresh snapshot without invalidating the one a
    // reader already holds.
    (void)renderer.CaptureSceneDrawables(frameDescriptor);
    const auto secondPickableSources = renderer.GetPublishedPickableSourcesForTesting();
    ASSERT_NE(secondPickableSources, nullptr);

    EXPECT_NE(firstPickableSources.get(), secondPickableSources.get())
        << "each parse must publish its own snapshot";
    EXPECT_EQ(firstPickableSources->size(), firstPickableCount)
        << "a held snapshot must not be rewritten by a later parse";

    // The small POD accessor must return a coherent copy.
    const auto hzbInput = renderer.GetLastHZBFrameInputForTesting();
    EXPECT_EQ(
        hzbInput.viewportWidth,
        static_cast<uint32_t>(frameDescriptor.renderWidth));
    EXPECT_EQ(
        hzbInput.viewportHeight,
        static_cast<uint32_t>(frameDescriptor.renderHeight));
}

TEST(RenderSceneCacheTests, PublishingAParseDoesNotInvalidateAPreviouslyAcquiredSnapshot)
{
    // The accessors used to return references into members that the next parse
    // rewrote, so a game-thread reader could observe a half-updated parse. They now
    // hand out immutable snapshots, which means a held snapshot stays valid and
    // unchanged across further parses.
    NLS::Render::DriverSettings driverSettings;
    driverSettings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    NLS::Render::Driver driver(driverSettings);
    ScopedDriverService driverService(driver);
    SceneDrawableProbeRenderer renderer(driver);

    NLS::Engine::Scene scene;
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene,
        std::nullopt,
        nullptr
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    (void)renderer.CaptureSceneDrawables(frameDescriptor);
    const auto heldPacketBuild = renderer.GetPublishedHZBPacketBuildForTesting();
    ASSERT_NE(heldPacketBuild, nullptr)
        << "a parse must publish its HZB packet build result";
    const size_t heldInputCount = heldPacketBuild->primitiveInputs.size();

    // Parse repeatedly: none of these may mutate the snapshot we already hold.
    for (uint32_t pass = 0u; pass < 3u; ++pass)
        (void)renderer.CaptureSceneDrawables(frameDescriptor);

    EXPECT_EQ(heldPacketBuild->primitiveInputs.size(), heldInputCount)
        << "a held snapshot must not be rewritten by a later parse";

    // The live accessor must also stay well-formed after those parses, including
    // the HZB input POD that game-thread readers consult every frame.
    const auto currentPacketBuild = renderer.GetPublishedHZBPacketBuildForTesting();
    ASSERT_NE(currentPacketBuild, nullptr);
    const auto hzbInput = renderer.GetLastHZBFrameInputForTesting();
    EXPECT_EQ(hzbInput.viewportWidth, static_cast<uint32_t>(frameDescriptor.renderWidth));
    EXPECT_EQ(hzbInput.viewportHeight, static_cast<uint32_t>(frameDescriptor.renderHeight));
}
