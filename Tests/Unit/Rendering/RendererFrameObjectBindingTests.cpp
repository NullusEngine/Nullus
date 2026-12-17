#include <gtest/gtest.h>
#include "Tests/Support/RenderingThreadTestHelpers.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <limits>
#include <span>
#include <stdexcept>
#include <thread>
#include <vector>

#include "Guid.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ServiceLocator.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Assets/DistanceFieldArtifact.h"
#include "Rendering/DistanceField/DistanceFieldSystem.h"
#include "Rendering/Buffers/Framebuffer.h"
#include "Rendering/Core/CompositeRenderer.h"
#include "Rendering/Core/FrameObjectBindingProvider.h"
#include "Rendering/BaseSceneRenderer.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Context/DriverInternal.h"
#include "Rendering/Context/FrameLatencyController.h"
#include "Rendering/Context/RenderCommandPipe.h"
#include "Rendering/Context/RenderCommandFence.h"
#include "Rendering/Buffers/UniformBuffer.h"
#include "Rendering/Data/FrameDescriptor.h"
#include "Rendering/Data/ObjectDataLimits.h"
#include "Rendering/DeferredSceneRenderer.h"
#include "Rendering/EngineDrawableDescriptor.h"
#include "Rendering/EngineFrameObjectBindingProvider.h"
#include "Rendering/EditorIconCommandCache.h"
#include "Rendering/SceneGizmoIcons.h"
#include "Rendering/Entities/Camera.h"
#include "Rendering/FrameGraph/SceneRenderGraphBuilderDeferred.h"
#include "Rendering/FrameGraph/ExternalResourceBridge.h"
#include "Rendering/ForwardSceneRenderer.h"
#include "Rendering/Geometry/Vertex.h"
#include "Rendering/LargeSceneSettings.h"
#include "Rendering/RenderScene.h"
#include "Rendering/RHI/BindingPointMap.h"
#include "Rendering/RHI/Core/RHICommand.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Utils/DescriptorAllocator/DescriptorAllocator.h"
#include "Rendering/Resources/Loaders/ShaderLoader.h"
#include "Rendering/Resources/IndexedObjectDataShaderSupport.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Resources/Shader.h"
#include "Rendering/Resources/ShaderParameterStruct.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"
#include "Components/LightComponent.h"
#include "Components/CameraComponent.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "SceneSystem/Scene.h"

namespace
{
    bool NativeDxcUnavailableForFrameObjectBindingTests()
    {
        static const bool unavailable =
            NLS::Render::GetCurrentShaderCompilerToolchainIdentity().compilerPath ==
            "unavailable";
        return unavailable;
    }

#define NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE()      \
    do                                                                \
    {                                                                 \
        if (NativeDxcUnavailableForFrameObjectBindingTests())         \
            GTEST_SKIP() << "Native dxc is unavailable in this environment."; \
    } while (false)

    struct CopyTrackedDrawableDescriptor
    {
        CopyTrackedDrawableDescriptor() = default;
        explicit CopyTrackedDrawableDescriptor(int descriptorValue)
            : value(descriptorValue)
        {
        }
        CopyTrackedDrawableDescriptor(const CopyTrackedDrawableDescriptor& other)
            : value(other.value)
        {
            ++copyCount;
        }

        CopyTrackedDrawableDescriptor& operator=(const CopyTrackedDrawableDescriptor& other)
        {
            value = other.value;
            ++copyCount;
            return *this;
        }

        int value = 0;
        static inline uint32_t copyCount = 0u;
    };

    static_assert(sizeof(NLS::Render::ObjectDrawConstants) == 16u);
    static_assert(offsetof(NLS::Render::ObjectDrawConstants, objectIndex) == 0u);
    static_assert(offsetof(NLS::Render::ObjectDrawConstants, objectFlags) == 4u);
    static_assert(offsetof(NLS::Render::ObjectDrawConstants, padding0) == 8u);
    static_assert(offsetof(NLS::Render::ObjectDrawConstants, padding1) == 12u);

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

    class ScopedShaderManagerService final
    {
    public:
        explicit ScopedShaderManagerService(NLS::Core::ShaderManager& shaderManager)
        {
            NLS::Core::ServiceLocator::Provide(shaderManager);
        }

        ~ScopedShaderManagerService()
        {
            NLS::Core::ServiceLocator::Remove<NLS::Core::ShaderManager>();
        }

        ScopedShaderManagerService(const ScopedShaderManagerService&) = delete;
        ScopedShaderManagerService& operator=(const ScopedShaderManagerService&) = delete;
    };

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
#endif

    NLS::Render::Shader* CreateTestComputeShader(const std::string& sourcePath)
    {
        NLS::Render::ShaderArtifact artifact;
        artifact.sourcePath = sourcePath;
        artifact.subAssetKey = "shader:test-compute";
        artifact.stages.push_back({
            NLS::Render::ShaderCompilationStage::Compute,
            NLS::Render::ShaderTargetPlatform::DXIL,
            "CSMain",
            "cs_6_0",
            {
                NLS::Render::ShaderCompilationStatus::Succeeded,
                {1u, 2u, 3u, 4u},
                {},
                {},
                "test-compute",
                "test-compute.shader"
            }
        });

        const auto root = std::filesystem::temp_directory_path() /
            ("nullus_compute_shader_" + NLS::Guid::New().ToString());
        const auto path = root / "15debd90c0c3b528ccbf6b82e43e45d4e0e3328e401b9e5c721f4085138711b3";
        std::filesystem::create_directories(path.parent_path());
        const auto bytes = NLS::Render::SerializeShaderArtifact(artifact);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        output.close();
        auto* shader = NLS::Render::ShaderLoader::Create(path.string());
        std::filesystem::remove_all(root);
        return shader;
    }

    NLS::Render::ShaderConstantBufferDesc MakeObjectDrawConstantsReflection(
        uint32_t byteSize = sizeof(NLS::Render::ObjectDrawConstants),
        NLS::Render::ShaderStageMask stageMask = NLS::Render::ShaderStageMask::Vertex);

    NLS::Render::Shader* CreateTestGraphicsShader(const std::string& sourcePath)
    {
        NLS::Render::ShaderArtifact artifact;
        artifact.sourcePath = sourcePath;
        artifact.subAssetKey = "shader:test-graphics";
        artifact.reflection.constantBuffers.push_back({
            "MaterialConstants",
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            0u,
            16u,
            {
                {"u_TestColor", NLS::Render::UniformType::UNIFORM_FLOAT_VEC4, 0u, 16u, 1u}
            }
        });
        artifact.reflection.constantBuffers.push_back(MakeObjectDrawConstantsReflection());
        artifact.reflection.properties.push_back({
            "u_TestColor",
            NLS::Render::UniformType::UNIFORM_FLOAT_VEC4,
            NLS::Render::ShaderResourceKind::Value,
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            0u,
            -1,
            1,
            0u,
            16u,
            "MaterialConstants"
        });
        artifact.reflection.properties.push_back({
            "u_MaterialSampler",
            NLS::Render::UniformType::UNIFORM_SAMPLER_2D,
            NLS::Render::ShaderResourceKind::Sampler,
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            1u,
            -1,
            1,
            0u,
            0u,
            {}
        });
        artifact.stages.push_back({
            NLS::Render::ShaderCompilationStage::Vertex,
            NLS::Render::ShaderTargetPlatform::DXIL,
            "VSMain",
            "vs_6_0",
            {
                NLS::Render::ShaderCompilationStatus::Succeeded,
                {1u, 2u, 3u, 4u},
                {},
                {},
                "test-vertex",
                "test-graphics.shader"
            }
        });
        artifact.stages.push_back({
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::ShaderTargetPlatform::DXIL,
            "PSMain",
            "ps_6_0",
            {
                NLS::Render::ShaderCompilationStatus::Succeeded,
                {5u, 6u, 7u, 8u},
                {},
                {},
                "test-pixel",
                "test-graphics.shader"
            }
        });

        const auto root = std::filesystem::temp_directory_path() /
            ("nullus_graphics_shader_" + NLS::Guid::New().ToString());
        const auto path = root / "15debd90c0c3b528ccbf6b82e43e45d4e0e3328e401b9e5c721f4085138711b3";
        std::filesystem::create_directories(path.parent_path());
        const auto bytes = NLS::Render::SerializeShaderArtifact(artifact);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        output.close();
        auto* shader = NLS::Render::ShaderLoader::Create(path.string());
        std::filesystem::remove_all(root);
        return shader;
    }

    NLS::Render::Shader* CreateTestShaderLabGraphicsPass(
        const std::string& sourcePath,
        const std::string& subAssetKey,
        const std::string& lightMode)
    {
        auto* shader = CreateTestGraphicsShader(sourcePath);
        if (shader == nullptr)
            return nullptr;

        shader->SetImportedShaderLabPassForTesting(
            sourcePath,
            subAssetKey,
            lightMode,
            NLS::Render::ShaderLabPassState{});
        return shader;
    }

    NLS::Render::Shader* CreateReflectionOnlyImportedShader(
        const std::string& sourcePath,
        const NLS::Render::ShaderReflection& reflection,
        const std::string& subAssetKey)
    {
        NLS::Render::ShaderArtifact artifact;
        artifact.sourcePath = sourcePath;
        artifact.subAssetKey = subAssetKey;
        artifact.reflection = reflection;

        const auto root = std::filesystem::temp_directory_path() /
            ("nullus_reflection_shader_" + NLS::Guid::New().ToString());
        const auto path = root / "15debd90c0c3b528ccbf6b82e43e45d4e0e3328e401b9e5c721f4085138711b3";
        std::filesystem::create_directories(path.parent_path());
        const auto bytes = NLS::Render::SerializeShaderArtifact(artifact);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        output.close();
        auto* shader = NLS::Render::ShaderLoader::Create(path.string());
        std::filesystem::remove_all(root);
        return shader;
    }

    NLS::Render::ShaderConstantBufferDesc MakeObjectDrawConstantsReflection(
        const uint32_t byteSize,
        const NLS::Render::ShaderStageMask stageMask)
    {
        NLS::Render::ShaderConstantBufferDesc constants;
        constants.name = "ObjectIndexConstants";
        constants.stage = NLS::Render::ShaderCompilationStage::Vertex;
        constants.bindingSpace = NLS::Render::BindingPointMap::kObjectBindingSpace;
        constants.bindingIndex = 1u;
        constants.byteSize = byteSize;
        constants.stageMask = stageMask;
        if (byteSize == sizeof(NLS::Render::ObjectDrawConstants))
        {
            constants.members = {
                { "u_ObjectIndex", NLS::Render::UniformType::UNIFORM_INT, 0u, 4u, 1u },
                { "u_ObjectFlags", NLS::Render::UniformType::UNIFORM_INT, 4u, 4u, 1u },
                { "u_ObjectPadding0", NLS::Render::UniformType::UNIFORM_INT, 8u, 4u, 1u },
                { "u_ObjectPadding1", NLS::Render::UniformType::UNIFORM_INT, 12u, 4u, 1u }
            };
        }
        return constants;
    }

    NLS::Render::ShaderReflection MakeIndexedObjectDataReflection(
        const bool includeObjectConstants = true,
        const uint32_t objectConstantsByteSize = sizeof(NLS::Render::ObjectDrawConstants),
        const NLS::Render::ShaderStageMask objectConstantsStageMask =
            NLS::Render::ShaderStageMask::Vertex)
    {
        NLS::Render::ShaderReflection reflection;
        reflection.properties.push_back({
            "ObjectData",
            NLS::Render::UniformType::UNIFORM_FLOAT_MAT4,
            NLS::Render::ShaderResourceKind::StructuredBuffer,
            NLS::Render::ShaderCompilationStage::Vertex,
            NLS::Render::BindingPointMap::kObjectBindingSpace,
            0u,
            -1,
            1,
            0u,
            sizeof(NLS::Maths::Matrix4),
            {}
        });
        if (includeObjectConstants)
        {
            reflection.constantBuffers.push_back(MakeObjectDrawConstantsReflection(
                objectConstantsByteSize,
                objectConstantsStageMask));
        }
        return reflection;
    }

    NLS::Render::ShaderReflection MakeFrameConstantOnlyReflection(const std::string& constantBufferName)
    {
        NLS::Render::ShaderReflection reflection;
        reflection.constantBuffers.push_back({
            constantBufferName,
            NLS::Render::ShaderCompilationStage::Vertex,
            NLS::Render::BindingPointMap::kFrameBindingSpace,
            0u,
            sizeof(NLS::Maths::Matrix4),
            {}
        });
        return reflection;
    }

    NLS::Render::ShaderReflection MakeMaterialColorReflection(const std::string& propertyName)
    {
        NLS::Render::ShaderReflection reflection;
        reflection.constantBuffers.push_back({
            propertyName + "Constants",
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            0u,
            sizeof(NLS::Maths::Vector4),
            {
                {propertyName, NLS::Render::UniformType::UNIFORM_FLOAT_VEC4, 0u, 16u, 1u}
            }
        });
        reflection.properties.push_back({
            propertyName,
            NLS::Render::UniformType::UNIFORM_FLOAT_VEC4,
            NLS::Render::ShaderResourceKind::Value,
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            0u,
            -1,
            1,
            0u,
            16u,
            propertyName + "Constants"
        });
        return reflection;
    }

    NLS::Render::ShaderReflection MakeIndexedObjectDataMaterialReflection(
        const std::string& propertyName,
        const uint32_t objectConstantsByteSize)
    {
        auto reflection = MakeIndexedObjectDataReflection(true, objectConstantsByteSize);
        reflection.properties.push_back({
            propertyName,
            NLS::Render::UniformType::UNIFORM_SAMPLER_2D,
            NLS::Render::ShaderResourceKind::Sampler,
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            0u,
            -1,
            1,
            0u,
            0u,
            {}
        });
        return reflection;
    }

    NLS::Render::ShaderReflection MakePassConstantOnlyReflection(const std::string& constantBufferName)
    {
        NLS::Render::ShaderReflection reflection;
        reflection.constantBuffers.push_back({
            constantBufferName,
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kPassBindingSpace,
            0u,
            sizeof(NLS::Maths::Vector4),
            {}
        });
        return reflection;
    }

    void RegisterLightGridTestShaders(NLS::Core::ShaderManager& shaderManager)
    {
        shaderManager.RegisterResource(":Shaders/LightGridBuild.hlsl",
            CreateTestComputeShader("App/Assets/Engine/Shaders/LightGridBuild.hlsl"));
    }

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
        void BindGraphicsPipeline(const std::shared_ptr<NLS::Render::RHIGraphicsPipeline>&) override
        {
            ++bindGraphicsPipelineCalls;
        }
        void BindComputePipeline(const std::shared_ptr<NLS::Render::RHIComputePipeline>&) override {}
        void BindBindingSet(
            const uint32_t setIndex,
            const std::shared_ptr<NLS::Render::RHIBindingSet>& bindingSet) override
        {
            if (setIndex == NLS::Render::BindingPointMap::kObjectDescriptorSet)
                lastObjectBindingSet = bindingSet;
        }
        void PushConstants(
            NLS::Render::ShaderStageMask stageMask,
            uint32_t,
            uint32_t size,
            const void* data) override
        {
            lastPushConstantStageMask = stageMask;
            lastPushConstantSize = size;
            lastPushConstantBytes.resize(size);
            if (data != nullptr && size != 0u)
            {
                std::memcpy(lastPushConstantBytes.data(), data, size);
                if (size >= sizeof(uint32_t))
                    std::memcpy(&lastObjectIndexPushConstant, data, sizeof(lastObjectIndexPushConstant));
            }
            ++pushConstantCalls;
        }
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

        uint32_t pushConstantCalls = 0u;
        uint32_t bindGraphicsPipelineCalls = 0u;
        uint32_t lastObjectIndexPushConstant = 0u;
        NLS::Render::ShaderStageMask lastPushConstantStageMask =
            NLS::Render::ShaderStageMask::None;
        uint32_t lastPushConstantSize = 0u;
        std::vector<uint8_t> lastPushConstantBytes;
        std::shared_ptr<NLS::Render::RHIBindingSet> lastObjectBindingSet;
    };

    class TestCommandPool final : public NLS::Render::RHICommandPool
    {
    public:
        explicit TestCommandPool(
            const NLS::Render::QueueType queueType,
            std::string debugName)
            : m_queueType(queueType)
            , m_debugName(std::move(debugName))
        {
        }

        std::string_view GetDebugName() const override { return m_debugName; }
        NLS::Render::QueueType GetQueueType() const override { return m_queueType; }
        std::shared_ptr<NLS::Render::RHICommandBuffer> CreateCommandBuffer(std::string = {}) override
        {
            return std::make_shared<TestCommandBuffer>();
        }
        void Reset() override {}

    private:
        NLS::Render::QueueType m_queueType = NLS::Render::QueueType::Graphics;
        std::string m_debugName;
    };

    class TestFence final : public NLS::Render::RHIFence
    {
    public:
        explicit TestFence(std::string debugName)
            : m_debugName(std::move(debugName))
        {
        }

        std::string_view GetDebugName() const override { return m_debugName; }
        bool IsSignaled() const override { return m_signaled; }
        void Reset() override { m_signaled = false; }
        void Signal() { m_signaled = true; }
        bool Wait(const uint64_t timeoutNanoseconds = 0u) override
        {
            m_lastWaitTimeoutNanoseconds = timeoutNanoseconds;
            m_maxWaitTimeoutNanoseconds = (std::max)(m_maxWaitTimeoutNanoseconds, timeoutNanoseconds);
            ++m_waitCount;
            if (m_waitSucceeds)
                m_signaled = true;
            return m_waitSucceeds;
        }
        void SetWaitSucceeds(const bool waitSucceeds) { m_waitSucceeds = waitSucceeds; }
        uint64_t GetLastWaitTimeoutNanoseconds() const { return m_lastWaitTimeoutNanoseconds; }
        uint64_t GetMaxWaitTimeoutNanoseconds() const { return m_maxWaitTimeoutNanoseconds; }
        uint64_t GetWaitCount() const { return m_waitCount; }

    private:
        std::string m_debugName;
        bool m_signaled = true;
        bool m_waitSucceeds = true;
        uint64_t m_lastWaitTimeoutNanoseconds = 0u;
        uint64_t m_maxWaitTimeoutNanoseconds = 0u;
        uint64_t m_waitCount = 0u;
    };

    class TestSemaphore final : public NLS::Render::RHISemaphore
    {
    public:
        explicit TestSemaphore(std::string debugName)
            : m_debugName(std::move(debugName))
        {
        }

        std::string_view GetDebugName() const override { return m_debugName; }
        bool IsSignaled() const override { return false; }
        void Reset() override {}

    private:
        std::string m_debugName;
    };

    class RecordingBindingProvider final : public NLS::Render::FrameObjectBindingProvider
    {
    public:
        RecordingBindingProvider(
            NLS::Render::CompositeRenderer& renderer,
            std::vector<std::string>& events)
            : FrameObjectBindingProvider(renderer)
            , m_events(events)
        {
        }

    protected:
        void OnBeginFrame(const NLS::Render::FrameDescriptor&) override
        {
            m_events.push_back("begin");
        }

        void OnEndFrame() override
        {
            m_events.push_back("end");
        }

        bool OnPrepareDraw(PipelineState&, const NLS::Render::Drawable&) override
        {
            m_events.push_back("before");
            return true;
        }

        void OnPrepareExplicitDraw(
            NLS::Render::RHICommandBuffer&,
            PipelineState&,
            const NLS::Render::Drawable&) override
        {
            m_events.push_back("prepare");
        }

    private:
        std::vector<std::string>& m_events;
    };

    class PreparedProbeBindingSet final : public NLS::Render::RHIBindingSet
    {
    public:
        explicit PreparedProbeBindingSet(std::string debugName)
        {
            m_desc.debugName = std::move(debugName);
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIBindingSetDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIBindingSetDesc m_desc {};
    };

    class PreparedBindingProbeProvider final : public NLS::Render::FrameObjectBindingProvider
    {
    public:
        explicit PreparedBindingProbeProvider(
            NLS::Render::CompositeRenderer& renderer,
            const bool captureFrameSeparately = true)
            : FrameObjectBindingProvider(renderer)
            , m_captureFrameSeparately(captureFrameSeparately)
        {
        }

        uint32_t prepareDrawCount = 0u;
        uint32_t captureFrameBindingSetCount = 0u;
        uint32_t captureBindingSetCount = 0u;
        const NLS::Render::Material* lastPreparedMaterial = nullptr;
		std::optional<uint32_t> objectIndexOverride;

    protected:
        bool OnCaptureFrameBindingSet(
            std::shared_ptr<NLS::Render::RHIBindingSet>& outBindingSet) override
        {
            if (!m_captureFrameSeparately)
                return false;

            ++captureFrameBindingSetCount;
            outBindingSet = std::make_shared<PreparedProbeBindingSet>(
                "PreparedFrameBindingSet" + std::to_string(captureFrameBindingSetCount));
            return true;
        }

        bool OnPrepareDraw(PipelineState&, const NLS::Render::Drawable&) override
        {
            ++prepareDrawCount;
            lastPreparedMaterial = GetPreparedMaterial();
            return true;
        }

        bool OnCapturePreparedBindingSets(
            PipelineState&,
            const NLS::Render::Drawable&,
            PreparedBindingSets& outBindings) override
        {
            ++captureBindingSetCount;
			if (objectIndexOverride.has_value())
			{
				outBindings.objectConstants.objectIndex = *objectIndexOverride;
				outBindings.usesObjectIndex = true;
			}
            if (!m_captureFrameSeparately)
            {
                outBindings.frameBindingSet = std::make_shared<PreparedProbeBindingSet>(
                    "LegacyPreparedFrameBindingSet" + std::to_string(captureBindingSetCount));
            }
            outBindings.objectBindingSet = std::make_shared<PreparedProbeBindingSet>(
                "PreparedObjectBindingSet" + std::to_string(captureBindingSetCount));
            return true;
        }

    private:
        bool m_captureFrameSeparately = true;
    };

    class CameraMatrixProbeBindingProvider final : public NLS::Render::FrameObjectBindingProvider
    {
    public:
        CameraMatrixProbeBindingProvider(
            NLS::Render::CompositeRenderer& renderer,
            const NLS::Render::Camera& camera)
            : FrameObjectBindingProvider(renderer)
            , m_camera(camera)
        {
        }

        NLS::Maths::Matrix4 observedViewMatrix = NLS::Maths::Matrix4::Identity;

    protected:
        void OnBeginFrame(const NLS::Render::FrameDescriptor&) override
        {
            observedViewMatrix = m_camera.GetViewMatrix();
        }

    private:
        const NLS::Render::Camera& m_camera;
    };

    class ProviderAwareRenderer final : public NLS::Render::CompositeRenderer
    {
    public:
        ProviderAwareRenderer(NLS::Render::Driver& driver)
            : CompositeRenderer(driver)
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

        void BindPreparedGraphicsPipeline(const PreparedRecordedDraw&) const override {}
        void BindPreparedMaterialBindingSet(const PreparedRecordedDraw&) const override {}
        void SubmitPreparedDraw(const PreparedRecordedDraw&) const override {}

    private:
        std::shared_ptr<NLS::Render::RHICommandBuffer> m_commandBuffer;
    };

    class PackageProbeSceneRenderer final : public NLS::Engine::BaseSceneRenderer
    {
    public:
        using BaseSceneRenderer::GetLastHZBOcclusionFrameInput;

        explicit PackageProbeSceneRenderer(NLS::Render::Driver& driver)
            : BaseSceneRenderer(driver)
        {
        }

        NLS::Render::RenderScenePackage CaptureRenderScenePackage(
            const NLS::Render::RenderFramePacket& packet,
            const NLS::Render::RenderSceneBuildData& scene) const
        {
            return NLS::Render::BuildRenderScenePackage(packet, scene);
        }

        std::shared_ptr<const NLS::Engine::SceneRenderStore> CaptureAndDropSceneView(
            const NLS::Render::FrozenFrameDescriptor& frame)
        {
            auto input = BeginSceneParse(frame);
            auto store = input.scenes.front().syncRequest.proxyStore;
            ReleaseUnresolvedSceneParseCapture(input);
            return store;
        }

		AllDrawables ParseOcclusionFrameForTesting(const NLS::Render::FrameDescriptor& frame)
		{
			const auto frozen = NLS::Render::FreezeFrameDescriptor(frame);
			auto input = BeginSceneParse(frozen);
			// This fixture tests the temporal CPU handoff; its fake device does
			// not execute HZB shaders or claim the native capability contract.
			input.occlusionSettings.enableHZBOcclusion = true;
			input.occlusionSettings.enableLOD = false;
			return NLS::Tests::RunOnRenderThread([&] { return ResolveSceneParse(input, frozen); });
		}

		NLS::Engine::SceneOcclusionObservationStats ObserveOcclusionForTesting(
			const std::vector<uint32_t>& flags)
		{
			return NLS::Tests::RunOnRenderThread([&]
			{
				const auto packets = GetLastHZBOcclusionPrimitivePacketBuildResult();
				BeginHZBOcclusionObservationFrame(GetLastHZBOcclusionFrameInput(), packets->primitiveInputs);
				return CompleteHZBOcclusionObservationFrame(flags);
			});
		}

        NLS::Render::RenderScenePackage PrepareDistanceFieldForTesting(
            const NLS::Render::FrameDescriptor& frame,
            NLS::Render::DistanceFieldDebugSettings debug = {}, bool sampling = false)
        {
            NLS::Render::RenderScenePackage package;
            AppendDistanceFieldScenePass(package, NLS::Render::FreezeFrameDescriptor(frame), debug, 1u, sampling);
            return package;
        }
    };

    class RecordedDrawCacheProbeSceneRenderer final : public NLS::Engine::BaseSceneRenderer
    {
    public:
        using PreparedDrawForTesting = PreparedRecordedDraw;
        using PreparedFrameScopeForTesting = PreparedFrameScope;

        explicit RecordedDrawCacheProbeSceneRenderer(NLS::Render::Driver& driver)
            : BaseSceneRenderer(driver)
        {
        }

        void BeginFrame(const NLS::Render::FrameDescriptor& frameDescriptor) override
        {
            NLS::Render::CompositeRenderer::BeginFrame(frameDescriptor);
        }

        NLS::Render::RenderSceneBuildCommand BuildRenderSceneCommand(
            const NLS::Render::RenderFramePacket&) override
        {
            // This probe validates caches without native submission buffers.
            return {};
        }

        bool PrepareDrawResourcesForTesting(const Drawable& drawable, PreparedDrawForTesting& outDraw) const
        {
            NLS::Render::MaterialPipelineStateOverrides overrides;
            overrides.hasDepthAttachment = false;
            return NLS::Render::ABaseRenderer::PrepareRecordedDraw(
                drawable, overrides, NLS::Render::EComparaisonAlgorithm::LESS, "Forward", outDraw);
        }

        bool PrepareDrawResourcesForTesting(
            PipelineState pipelineState, const Drawable& drawable, PreparedDrawForTesting& outDraw) const
        {
            return NLS::Render::ABaseRenderer::PrepareRecordedDraw(pipelineState, drawable, outDraw);
        }

		bool CaptureTemplateForTesting(const Drawable& drawable, Material& material,
			const PreparedDrawForTesting& drawTemplate, PreparedDrawForTesting& outDraw)
		{
			return CaptureThreadedPreparedDraw(drawable, material, {},
				NLS::Render::EComparaisonAlgorithm::LESS, "Forward", outDraw,
				nullptr, &drawTemplate, material.ResolveShaderForLightMode("Forward"));
		}

        bool CaptureDrawForTesting(
            const Drawable& drawable,
            NLS::Render::MaterialPipelineStateOverrides overrides,
            const NLS::Render::EComparaisonAlgorithm depthCompareOverride)
        {
            PreparedRecordedDraw preparedDraw;
            return CaptureThreadedPreparedDraw(
                drawable,
                std::move(overrides),
                depthCompareOverride,
                "Forward",
                preparedDraw) &&
                QueueThreadedRecordedDraw(preparedDraw);
        }

        bool CaptureDrawForTesting(
            const Drawable& drawable,
            NLS::Render::MaterialPipelineStateOverrides overrides,
            const NLS::Render::EComparaisonAlgorithm depthCompareOverride,
            const std::string_view lightMode)
        {
            PreparedRecordedDraw preparedDraw;
            return CaptureThreadedPreparedDraw(
                drawable,
                std::move(overrides),
                depthCompareOverride,
                lightMode,
                preparedDraw) &&
                QueueThreadedRecordedDraw(preparedDraw);
        }

        bool CaptureDrawForTesting(
            const Drawable& drawable,
            Material& effectiveMaterial,
            NLS::Render::MaterialPipelineStateOverrides overrides,
            const NLS::Render::EComparaisonAlgorithm depthCompareOverride)
        {
            PreparedRecordedDraw preparedDraw;
            return CaptureThreadedPreparedDraw(
                drawable,
                effectiveMaterial,
                std::move(overrides),
                depthCompareOverride,
                "Forward",
                preparedDraw) &&
                QueueThreadedRecordedDraw(preparedDraw);
        }

        std::optional<NLS::Render::RenderSceneBuildData> CaptureSceneBuildDataForTesting() const
        {
            const auto packet = BuildRenderFramePacket(GetFrameDescriptor());
            if (!packet.has_value())
                return std::nullopt;
            NLS::Render::RenderSceneBuildData snapshot;
            snapshot.recordedDrawCommands = m_threadedRecordedDrawCommands;
            return snapshot;
        }

#if defined(NLS_ENABLE_TEST_HOOKS)
        size_t GetPreparedRecordedDrawStaticBaseCacheSizeForTesting() const
        {
            return NLS::Render::ABaseRenderer::GetPreparedRecordedDrawStaticBaseCacheSizeForTesting();
        }

        size_t GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting() const
        {
            return NLS::Render::ABaseRenderer::GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting();
        }

        size_t GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting() const
        {
            return NLS::Render::ABaseRenderer::
                GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting();
        }

        uint64_t GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting() const
        {
            return NLS::Render::ABaseRenderer::
                GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
        }

        uint64_t GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting() const
        {
            return NLS::Render::ABaseRenderer::
                GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting();
        }

        uint64_t GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting() const
        {
            return NLS::Render::ABaseRenderer::
                GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting();
        }

        void SetActivePreparedPassBindingSetForTesting(
            const std::shared_ptr<NLS::Render::RHIBindingSet>& bindingSet)
        {
            SetActivePreparedPassBindingSet(bindingSet);
        }

        void SetPreparedRecordedDrawStaticBaseRevisionDigestMaskForTesting(const uint64_t mask)
        {
            NLS::Render::ABaseRenderer::
                SetPreparedRecordedDrawStaticBaseRevisionDigestMaskForTesting(mask);
        }

        void ClearPreparedRecordedDrawStaticBaseCacheForTesting() const
        {
            NLS::Render::ABaseRenderer::ClearPreparedRecordedDrawStaticBaseCache();
        }

        static size_t GetPreparedRecordedDrawStaticBaseCacheMaxEntriesForTesting()
        {
            return NLS::Render::ABaseRenderer::GetPreparedRecordedDrawStaticBaseCacheMaxEntriesForTesting();
        }

        static size_t GetPreparedRecordedDrawStaticBaseRevisionIndexMaxEntriesForTesting()
        {
            return NLS::Render::ABaseRenderer::
                GetPreparedRecordedDrawStaticBaseRevisionIndexMaxEntriesForTesting();
        }

        static bool IsPreparedRecordedDrawStaticBaseRevisionLookupKeyCompactForTesting()
        {
            return NLS::Render::ABaseRenderer::
                IsPreparedRecordedDrawStaticBaseRevisionLookupKeyCompactForTesting();
        }

        static size_t GetPreparedRecordedDrawStaticBaseRevisionLookupKeySizeForTesting()
        {
            return NLS::Render::ABaseRenderer::
                GetPreparedRecordedDrawStaticBaseRevisionLookupKeySizeForTesting();
        }

        static size_t GetPreparedRecordedDrawStaticBaseRevisionLookupKeyMaxSizeForTesting()
        {
            return NLS::Render::ABaseRenderer::
                GetPreparedRecordedDrawStaticBaseRevisionLookupKeyMaxSizeForTesting();
        }

        static uint64_t GetPreparedRecordedDrawStaticBaseCacheMaxFrameAgeForTesting()
        {
            return NLS::Render::ABaseRenderer::GetPreparedRecordedDrawStaticBaseCacheMaxFrameAgeForTesting();
        }

        static size_t GetPreparedRecordedDrawStaticBaseCacheAgeSweepBudgetForTesting()
        {
            return NLS::Render::ABaseRenderer::GetPreparedRecordedDrawStaticBaseCacheAgeSweepBudgetForTesting();
        }

        size_t AdvancePreparedRecordedDrawStaticBaseCacheForTesting(const uint64_t frameCount) const
        {
            return NLS::Render::ABaseRenderer::AdvancePreparedRecordedDrawStaticBaseCacheForTesting(frameCount);
        }
#endif
    };

    class TestAdapter final : public NLS::Render::RHIAdapter
    {
    public:
        std::string_view GetDebugName() const override { return "RendererFrameObjectBindingTestsAdapter"; }
        NLS::Render::NativeBackendType GetBackendType() const override { return NLS::Render::NativeBackendType::DX12; }
        std::string_view GetVendor() const override { return "TestVendor"; }
        std::string_view GetHardware() const override { return "TestHardware"; }
    };

    class TestTexture final : public NLS::Render::RHITexture
    {
    public:
        explicit TestTexture(NLS::Render::RHITextureDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHITextureDesc& GetDesc() const override { return m_desc; }
        NLS::Render::ResourceState GetState() const override { return NLS::Render::ResourceState::Unknown; }

    private:
        NLS::Render::RHITextureDesc m_desc {};
    };

    class TestBuffer final : public NLS::Render::RHIBuffer
    {
    public:
        TestBuffer(
            NLS::Render::RHIBufferDesc desc,
            const NLS::Render::RHIBufferUploadDesc& uploadDesc = {})
            : m_desc(std::move(desc))
        {
            if (uploadDesc.HasData())
            {
                uploadData.resize(uploadDesc.dataSize);
                std::memcpy(uploadData.data(), uploadDesc.data, uploadDesc.dataSize);
            }
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIBufferDesc& GetDesc() const override { return m_desc; }
        NLS::Render::ResourceState GetState() const override { return NLS::Render::ResourceState::Unknown; }
        uint64_t GetGPUAddress() const override { return 0u; }
        NLS::Render::RHIUpdateResult UpdateData(const NLS::Render::RHIBufferUploadDesc& uploadDesc) override
        {
            if (failUpdates)
                return { NLS::Render::RHIUpdateStatusCode::Unsupported, "updates disabled by test" };
            if (!uploadDesc.HasData())
            {
                return {
                    NLS::Render::RHIUpdateStatusCode::InvalidArgument,
                    "missing upload data"
                };
            }
            if (uploadDesc.destinationOffset + uploadDesc.dataSize > m_desc.size)
            {
                return {
                    NLS::Render::RHIUpdateStatusCode::InvalidArgument,
                    "upload exceeds buffer size"
                };
            }

            if (uploadData.size() < m_desc.size)
                uploadData.resize(m_desc.size, 0u);
            std::memcpy(
                uploadData.data() + static_cast<size_t>(uploadDesc.destinationOffset),
                uploadDesc.data,
                uploadDesc.dataSize);
            ++updateCalls;
            lastUpdate = uploadDesc;
            return { NLS::Render::RHIUpdateStatusCode::Success, {} };
        }
        std::vector<uint8_t> uploadData;
        uint32_t updateCalls = 0u;
        bool failUpdates = false;
        NLS::Render::RHIBufferUploadDesc lastUpdate {};

    private:
        NLS::Render::RHIBufferDesc m_desc {};
    };

    std::vector<NLS::Render::Vertex> MakeTriangleVertices()
    {
        std::vector<NLS::Render::Vertex> vertices(3u);
        vertices[0].position[0] = 0.0f;
        vertices[1].position[0] = 1.0f;
        vertices[2].position[1] = 1.0f;
        return vertices;
    }

    class TestTextureView final : public NLS::Render::RHITextureView
    {
    public:
        TestTextureView(
            std::shared_ptr<NLS::Render::RHITexture> texture,
            NLS::Render::RHITextureViewDesc desc)
            : m_texture(std::move(texture))
            , m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHITextureViewDesc& GetDesc() const override { return m_desc; }
        const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override { return m_texture; }

    private:
        std::shared_ptr<NLS::Render::RHITexture> m_texture;
        NLS::Render::RHITextureViewDesc m_desc {};
    };

    class TestBindingSet final : public NLS::Render::RHIBindingSet
    {
    public:
        explicit TestBindingSet(NLS::Render::RHIBindingSetDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIBindingSetDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIBindingSetDesc m_desc {};
    };

    class TestBindingLayout final : public NLS::Render::RHIBindingLayout
    {
    public:
        explicit TestBindingLayout(NLS::Render::RHIBindingLayoutDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIBindingLayoutDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIBindingLayoutDesc m_desc {};
    };

    class TestMesh final : public NLS::Render::RHIMesh
    {
    public:
        explicit TestMesh(std::shared_ptr<NLS::Render::RHIBuffer> vertexBuffer)
            : m_vertexBuffer(std::move(vertexBuffer))
        {
        }

        std::shared_ptr<NLS::Render::RHIBuffer> GetVertexBuffer() const override { return m_vertexBuffer; }
        std::shared_ptr<NLS::Render::RHIBuffer> GetIndexBuffer() const override { return nullptr; }
        uint32_t GetVertexCount() const override { return 3u; }
        uint32_t GetIndexCount() const override { return 0u; }
        NLS::Render::EPrimitiveMode GetPrimitiveMode() const override { return NLS::Render::EPrimitiveMode::TRIANGLES; }
        uint32_t GetVertexStride() const override { return sizeof(float) * 3u; }
        NLS::Render::IndexType GetIndexType() const override { return NLS::Render::IndexType::UInt32; }

    private:
        std::shared_ptr<NLS::Render::RHIBuffer> m_vertexBuffer;
    };

    class ObjectIndexSubmitRenderer final : public NLS::Render::CompositeRenderer
    {
    public:
        explicit ObjectIndexSubmitRenderer(NLS::Render::Driver& driver)
            : CompositeRenderer(driver)
        {
            NLS::Render::RHIBufferDesc vertexDesc;
            vertexDesc.size = sizeof(float) * 9u;
            vertexDesc.usage = NLS::Render::BufferUsageFlags::Vertex;
            vertexDesc.memoryUsage = NLS::Render::MemoryUsage::CPUToGPU;
            vertexDesc.debugName = "ObjectIndexSubmitVertexBuffer";
            auto vertexBuffer = std::make_shared<TestBuffer>(vertexDesc);
            mesh = std::make_shared<TestMesh>(std::move(vertexBuffer));
            commandBuffer = std::make_shared<TestCommandBuffer>();
        }

        void SubmitWithObjectConstants(
            const NLS::Render::ObjectDrawConstants& objectConstants,
            const bool usesObjectIndex = true) const
        {
            PreparedRecordedDraw draw;
            draw.commandBuffer = commandBuffer;
            draw.mesh = mesh;
            draw.instanceCount = 1u;
            draw.objectConstants = objectConstants;
            draw.usesObjectIndex = usesObjectIndex;
            SubmitPreparedDraw(draw);
        }

        std::shared_ptr<TestCommandBuffer> commandBuffer;
        std::shared_ptr<TestMesh> mesh;
    };

    class ImmediateObjectIndexRenderer final : public NLS::Render::CompositeRenderer
    {
    public:
        explicit ImmediateObjectIndexRenderer(NLS::Render::Driver& driver)
            : CompositeRenderer(driver)
            , m_commandBuffer(std::make_shared<TestCommandBuffer>())
        {
            NLS::Render::RHIBufferDesc vertexDesc;
            vertexDesc.size = sizeof(float) * 9u;
            vertexDesc.usage = NLS::Render::BufferUsageFlags::Vertex;
            vertexDesc.memoryUsage = NLS::Render::MemoryUsage::CPUToGPU;
            vertexDesc.debugName = "ImmediateObjectIndexVertexBuffer";
            auto vertexBuffer = std::make_shared<TestBuffer>(vertexDesc);
            mesh = std::make_shared<TestMesh>(std::move(vertexBuffer));
        }

        std::shared_ptr<TestCommandBuffer> commandBuffer() const { return m_commandBuffer; }
        std::shared_ptr<TestMesh> mesh;

    protected:
        bool PrepareRecordedDraw(
            PipelineState,
            const NLS::Render::Drawable& drawable,
            PreparedRecordedDraw& outDraw) const override
        {
            outDraw.commandBuffer = m_commandBuffer;
            outDraw.materialBindingSet = std::make_shared<TestBindingSet>(NLS::Render::RHIBindingSetDesc{});
            outDraw.mesh = mesh;
            outDraw.instanceCount = drawable.instanceCount != 0u ? drawable.instanceCount : 1u;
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
            ++m_commandBuffer->bindGraphicsPipelineCalls;
        }

        void BindPreparedMaterialBindingSet(const PreparedRecordedDraw&) const override {}

    private:
        std::shared_ptr<TestCommandBuffer> m_commandBuffer;
    };

    class PipelineAttachmentOverrideProbeRenderer final : public NLS::Render::CompositeRenderer
    {
    public:
        explicit PipelineAttachmentOverrideProbeRenderer(NLS::Render::Driver& driver)
            : CompositeRenderer(driver)
        {
        }

        bool Prepare(
            NLS::Render::PipelineState pipelineState,
            const NLS::Render::Drawable& drawable)
        {
            PreparedRecordedDraw draw;
            return PrepareRecordedDraw(pipelineState, drawable, draw);
        }

        bool Prepare(
            NLS::Render::PipelineState pipelineState,
            const NLS::Render::Drawable& drawable,
            std::string_view lightMode)
        {
            PreparedRecordedDraw draw;
            return PrepareRecordedDraw(pipelineState, drawable, lightMode, draw);
        }

        bool Prepare(
            const NLS::Render::Drawable& drawable,
            NLS::Render::MaterialPipelineStateOverrides overrides)
        {
            PreparedRecordedDraw draw;
            return PrepareRecordedDraw(
                drawable,
                std::move(overrides),
                NLS::Render::EComparaisonAlgorithm::LESS,
                draw);
        }
    };

    class TestPipelineLayout final : public NLS::Render::RHIPipelineLayout
    {
    public:
        explicit TestPipelineLayout(NLS::Render::RHIPipelineLayoutDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIPipelineLayoutDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIPipelineLayoutDesc m_desc {};
    };

    class TestShaderModule final : public NLS::Render::RHIShaderModule
    {
    public:
        explicit TestShaderModule(NLS::Render::RHIShaderModuleDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIShaderModuleDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIShaderModuleDesc m_desc {};
    };

    class TestGraphicsPipeline final : public NLS::Render::RHIGraphicsPipeline
    {
    public:
        explicit TestGraphicsPipeline(NLS::Render::RHIGraphicsPipelineDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIGraphicsPipelineDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIGraphicsPipelineDesc m_desc {};
    };

    class TestComputePipeline final : public NLS::Render::RHIComputePipeline
    {
    public:
        explicit TestComputePipeline(NLS::Render::RHIComputePipelineDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHIComputePipelineDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIComputePipelineDesc m_desc {};
    };

    class TestSampler final : public NLS::Render::RHISampler
    {
    public:
        explicit TestSampler(NLS::Render::SamplerDesc desc)
            : m_desc(desc)
        {
        }

        std::string_view GetDebugName() const override { return "RendererFrameObjectBindingTestsSampler"; }
        const NLS::Render::SamplerDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::SamplerDesc m_desc {};
    };

    class TestQueue final : public NLS::Render::RHIQueue
    {
    public:
        std::string_view GetDebugName() const override { return "RendererFrameObjectBindingTestsQueue"; }
        NLS::Render::QueueType GetType() const override { return NLS::Render::QueueType::Graphics; }
        void Submit(const NLS::Render::RHISubmitDesc&) override {}
        NLS::Render::RHIQueueOperationResult SubmitChecked(
            const NLS::Render::RHISubmitDesc& submitDesc) override
        {
            Submit(submitDesc);
            NLS::Render::RHIQueueOperationResult result;
            result.mayHaveQueuedGpuWork = !submitDesc.commandBuffers.empty();
            if (auto fence = std::dynamic_pointer_cast<TestFence>(submitDesc.signalFence); fence != nullptr)
            {
                fence->Signal();
                result.frameFenceSignalQueued = true;
            }
            return result;
        }
        void Present(const NLS::Render::RHIPresentDesc&) override {}
        NLS::Render::RHIQueueOperationResult PresentChecked(
            const NLS::Render::RHIPresentDesc& presentDesc) override
        {
            Present(presentDesc);
            NLS::Render::RHIQueueOperationResult result;
            if (auto fence = std::dynamic_pointer_cast<TestFence>(presentDesc.signalFence); fence != nullptr)
            {
                fence->Signal();
                result.frameFenceSignalQueued = true;
            }
            return result;
        }
    };

    class TestExplicitDevice final : public NLS::Render::RHIDevice
    {
    public:
        using NLS::Render::RHIDevice::CreateBuffer;
        using NLS::Render::RHIDevice::CreateTexture;

        TestExplicitDevice()
            : m_adapter(std::make_shared<TestAdapter>())
            , m_queue(std::make_shared<TestQueue>())
        {
            m_nativeDeviceInfo.backend = NLS::Render::NativeBackendType::DX12;
            m_capabilities.backendReady = true;
            m_capabilities.supportsGraphics = true;
            m_capabilities.supportsCompute = true;
            m_capabilities.supportsSwapchain = true;
            m_capabilities.supportsCurrentSceneRenderer = true;
            m_capabilities.supportsOffscreenFramebuffers = true;
            m_capabilities.supportsMultiRenderTargets = true;
            m_capabilities.supportsExplicitBarriers = true;
            m_capabilities.supportsCentralizedDescriptorManagement = true;
            m_capabilities.supportsPipelineStateCache = true;
        }

        void SetNativeBackendType(const NLS::Render::NativeBackendType backend)
        {
            m_nativeDeviceInfo.backend = backend;
        }

        void SetDistanceFieldSupport(bool supported)
        {
            m_capabilities.SetFeature(NLS::Render::RHIDeviceFeature::DistanceFields, supported);
        }

        std::string_view GetDebugName() const override { return "RendererFrameObjectBindingTestsDevice"; }
        const std::shared_ptr<NLS::Render::RHIAdapter>& GetAdapter() const override { return m_adapter; }
        const NLS::Render::RHIDeviceCapabilities& GetCapabilities() const override { return m_capabilities; }
        NLS::Render::NativeRenderDeviceInfo GetNativeDeviceInfo() const override { return m_nativeDeviceInfo; }
        bool IsBackendReady() const override { return true; }
        std::shared_ptr<NLS::Render::RHIQueue> GetQueue(NLS::Render::QueueType) override { return m_queue; }
        std::shared_ptr<NLS::Render::RHISwapchain> CreateSwapchain(const NLS::Render::SwapchainDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIBuffer> CreateBuffer(
            const NLS::Render::RHIBufferDesc& desc,
            const NLS::Render::RHIBufferUploadDesc& uploadDesc) override
        {
            if ((failLegacyObjectRingCreation && desc.debugName == "EngineLegacyObjectConstantsRing") ||
                (failObjectSnapshotCreation && desc.debugName == "EngineObjectConstantsSnapshot") ||
                (failFrameSnapshotCreation && desc.debugName == "EngineFrameConstantsSnapshot") ||
                (failSnapshotPageCreation && desc.debugName == "ImmutableUniformSnapshotPage"))
                return nullptr;
            auto buffer = std::make_shared<TestBuffer>(desc, uploadDesc);
            buffer->failUpdates = failSnapshotPageUpdates && desc.debugName == "ImmutableUniformSnapshotPage";
            buffers.push_back(buffer);
            return buffer;
        }
        std::shared_ptr<NLS::Render::RHITexture> CreateTexture(
            const NLS::Render::RHITextureDesc& desc,
            const NLS::Render::RHITextureUploadDesc&) override
        {
            textureCreationThreads.push_back(NLS::Render::RenderingThreadSystem::IsInRenderingThread());
            return std::make_shared<TestTexture>(desc);
        }

        std::vector<bool> textureCreationThreads;
        std::shared_ptr<NLS::Render::RHITextureView> CreateTextureView(
            const std::shared_ptr<NLS::Render::RHITexture>& texture,
            const NLS::Render::RHITextureViewDesc& desc) override
        {
            return std::make_shared<TestTextureView>(texture, desc);
        }
        std::shared_ptr<NLS::Render::RHISampler> CreateSampler(const NLS::Render::SamplerDesc& desc, std::string = {}) override
        {
            if (failSamplerCreation)
                return nullptr;
            return std::make_shared<TestSampler>(desc);
        }
        std::shared_ptr<NLS::Render::RHIBindingLayout> CreateBindingLayout(const NLS::Render::RHIBindingLayoutDesc& desc) override
        {
            ++bindingLayoutCreateCalls;
            return std::make_shared<TestBindingLayout>(desc);
        }
        std::shared_ptr<NLS::Render::RHIBindingSet> CreateBindingSet(const NLS::Render::RHIBindingSetDesc& desc) override
        {
            std::lock_guard lock(bindingSetMutex);
            ++bindingSetCreateCalls;
            lastBindingSetDesc = desc;
            bindingSetDescs.push_back(desc);
            return std::make_shared<TestBindingSet>(desc);
        }
        std::mutex bindingSetMutex;
        std::shared_ptr<NLS::Render::RHIPipelineLayout> CreatePipelineLayout(const NLS::Render::RHIPipelineLayoutDesc& desc) override
        {
            ++pipelineLayoutCreateCalls;
            lastPipelineLayoutDesc = desc;
            return std::make_shared<TestPipelineLayout>(desc);
        }
        std::shared_ptr<NLS::Render::RHIShaderModule> CreateShaderModule(const NLS::Render::RHIShaderModuleDesc& desc) override
        {
            ++shaderModuleCreateCalls;
            return std::make_shared<TestShaderModule>(desc);
        }
        std::shared_ptr<NLS::Render::RHIGraphicsPipeline> CreateGraphicsPipeline(const NLS::Render::RHIGraphicsPipelineDesc& desc) override
        {
            if (onGraphicsPipelineCreate)
                onGraphicsPipelineCreate();
            ++graphicsPipelineCreateCalls;
            lastGraphicsPipelineDesc = desc;
            graphicsPipelineDescs.push_back(desc);
            return std::make_shared<TestGraphicsPipeline>(desc);
        }
        std::shared_ptr<NLS::Render::RHIComputePipeline> CreateComputePipeline(const NLS::Render::RHIComputePipelineDesc& desc) override
        {
            ++computePipelineCreateCalls;
            return std::make_shared<TestComputePipeline>(desc);
        }
        std::shared_ptr<NLS::Render::RHICommandPool> CreateCommandPool(
            NLS::Render::QueueType queueType,
            std::string debugName = {}) override
        {
            return std::make_shared<TestCommandPool>(queueType, std::move(debugName));
        }
        std::shared_ptr<NLS::Render::RHIFence> CreateFence(std::string debugName = {}) override
        {
            return std::make_shared<TestFence>(std::move(debugName));
        }
        std::shared_ptr<NLS::Render::RHISemaphore> CreateSemaphore(std::string debugName = {}) override
        {
            return std::make_shared<TestSemaphore>(std::move(debugName));
        }
        void ReadPixels(
            const std::shared_ptr<NLS::Render::RHITexture>&,
            uint32_t,
            uint32_t,
            uint32_t,
            uint32_t,
            NLS::Render::EPixelDataFormat,
            NLS::Render::EPixelDataType,
            void*) override {}

        uint32_t bindingLayoutCreateCalls = 0u;
        uint32_t bindingSetCreateCalls = 0u;
        uint32_t pipelineLayoutCreateCalls = 0u;
        uint32_t shaderModuleCreateCalls = 0u;
        uint32_t graphicsPipelineCreateCalls = 0u;
        uint32_t computePipelineCreateCalls = 0u;
        bool failSamplerCreation = false;
        bool failLegacyObjectRingCreation = false;
        bool failObjectSnapshotCreation = false;
        bool failFrameSnapshotCreation = false;
        bool failSnapshotPageCreation = false;
        bool failSnapshotPageUpdates = false;
        std::function<void()> onGraphicsPipelineCreate;
        NLS::Render::RHIBindingSetDesc lastBindingSetDesc {};
        std::vector<NLS::Render::RHIBindingSetDesc> bindingSetDescs;
        std::vector<NLS::Render::RHIGraphicsPipelineDesc> graphicsPipelineDescs;
        std::vector<std::shared_ptr<TestBuffer>> buffers;
        NLS::Render::RHIPipelineLayoutDesc lastPipelineLayoutDesc {};
        NLS::Render::RHIGraphicsPipelineDesc lastGraphicsPipelineDesc {};

    private:
        std::shared_ptr<NLS::Render::RHIAdapter> m_adapter;
        std::shared_ptr<NLS::Render::RHIQueue> m_queue;
        NLS::Render::NativeRenderDeviceInfo m_nativeDeviceInfo {};
        NLS::Render::RHIDeviceCapabilities m_capabilities {};
    };

    struct LegacyObjectBindingFixture
    {
        static NLS::Render::DriverSettings MakeSettings()
        {
            NLS::Render::DriverSettings settings;
            settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
            settings.enableExplicitRHI = false;
            settings.framesInFlight = 2u;
            return settings;
        }

        LegacyObjectBindingFixture()
            : driver(MakeSettings()), driverService(driver), device(std::make_shared<TestExplicitDevice>()),
              renderer(driver), provider(renderer)
        {
            NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
            NLS::Render::DriverTestAccess::SetExplicitDevice(driver, device);
            frame.renderWidth = 256u;
            frame.renderHeight = 144u;
            frame.camera = &camera;
            for (size_t slot = 0u; slot < 2u; ++slot)
            {
                auto& context = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, slot);
                context.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(2048u);
            }
        }

        void BeginFrame(const size_t slot)
        {
            auto& context = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, slot);
            if (context.descriptorAllocator == nullptr)
                context.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(2048u);
            context.descriptorAllocator->BeginFrame(++context.frameIndex);
            resources.emplace(driver, slot);
            provider.BeginFrame(frame);
        }

        void EndFrame()
        {
            provider.EndFrame();
            resources.reset();
        }

        std::shared_ptr<NLS::Render::RHIBindingSet> Capture(
            const NLS::Maths::Matrix4& model, bool* immutableBinding = nullptr,
            const bool requiresImmutableBinding = false)
        {
            NLS::Render::Drawable drawable;
            NLS::Engine::EngineDrawableDescriptor descriptor;
            descriptor.modelMatrix = model;
            descriptor.requiresImmutableObjectBinding = requiresImmutableBinding;
            drawable.AddDescriptor(std::move(descriptor));
            NLS::Render::PipelineState pso;
            EXPECT_TRUE(provider.PrepareDraw(pso, drawable));
            NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
            EXPECT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
            EXPECT_FALSE(bindings.usesObjectIndex);
            if (immutableBinding != nullptr)
                *immutableBinding = bindings.objectBindingImmutable;
            return bindings.objectBindingSet;
        }

        size_t ObjectBindingCreationCount() const
        {
            return std::count_if(device->bindingSetDescs.begin(), device->bindingSetDescs.end(),
                [](const auto& desc) { return desc.debugName == "EngineObjectBindingSet"; });
        }

        NLS::Render::Driver driver;
        ScopedDriverService driverService;
        std::shared_ptr<TestExplicitDevice> device;
        ProviderAwareRenderer renderer;
        NLS::Engine::EngineFrameObjectBindingProvider provider;
        NLS::Render::Camera camera;
        NLS::Render::FrameDescriptor frame;
        std::optional<NLS::Render::ScopedFrameResourceContext> resources;
    };

    void ExpectLegacyObjectMatrix(
        const std::shared_ptr<NLS::Render::RHIBindingSet>& binding,
        const NLS::Maths::Matrix4& model)
    {
        ASSERT_NE(binding, nullptr);
        ASSERT_EQ(binding->GetDesc().entries.size(), 1u);
        const auto& entry = binding->GetDesc().entries.front();
        const auto buffer = std::dynamic_pointer_cast<TestBuffer>(entry.buffer);
        ASSERT_NE(buffer, nullptr);
        ASSERT_GE(buffer->uploadData.size(), entry.bufferOffset + sizeof(NLS::Maths::Matrix4));
        NLS::Maths::Matrix4 captured;
        std::memcpy(&captured, buffer->uploadData.data() + entry.bufferOffset, sizeof(captured));
        const auto expected = NLS::Maths::Matrix4::Transpose(model);
        for (size_t index = 0u; index < std::size(captured.data); ++index)
            EXPECT_FLOAT_EQ(captured.data[index], expected.data[index]);
    }

    void ExpectDeferredDecalPipelineState(const NLS::Render::RHIGraphicsPipelineDesc& desc)
    {
        constexpr auto rgbMask = NLS::Render::RHIColorWriteMask::Red |
            NLS::Render::RHIColorWriteMask::Green |
            NLS::Render::RHIColorWriteMask::Blue;
        EXPECT_TRUE(desc.blendState.enabled);
        EXPECT_TRUE(desc.blendState.independentBlendEnable);
        ASSERT_EQ(desc.blendState.renderTargets.size(), 3u);
        EXPECT_TRUE(desc.blendState.renderTargets[0].blendEnable);
        EXPECT_EQ(desc.blendState.renderTargets[0].colorWriteMask, rgbMask);
        EXPECT_FALSE(desc.blendState.renderTargets[1].blendEnable);
        EXPECT_EQ(desc.blendState.renderTargets[1].colorWriteMask, NLS::Render::RHIColorWriteMask::None);
        EXPECT_FALSE(desc.blendState.renderTargets[2].blendEnable);
        EXPECT_EQ(desc.blendState.renderTargets[2].colorWriteMask, NLS::Render::RHIColorWriteMask::None);
        EXPECT_FALSE(desc.depthStencilState.depthWrite);
        EXPECT_EQ(desc.depthStencilState.stencilWriteMask, 0u);
    }

    void AddDecalMeshToScene(
        NLS::Engine::Scene& scene,
        NLS::Render::Mesh& mesh,
        NLS::Render::Material& material)
    {
        auto& meshActor = scene.CreateGameObject("DecalMeshActor");
        auto* meshFilter = meshActor.AddComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = meshActor.AddComponent<NLS::Engine::MeshRenderer>();
        ASSERT_NE(meshFilter, nullptr);
        ASSERT_NE(meshRenderer, nullptr);
        meshFilter->SetMesh(&mesh);
        meshRenderer->FillWithMaterial(material);
        meshActor.GetTransform()->SetWorldPosition({0.0f, 0.0f, -6.0f});
    }

    void AddOpaqueMeshToScene(
        NLS::Engine::Scene& scene,
        NLS::Render::Mesh& mesh,
        NLS::Render::Material& material)
    {
        auto& meshActor = scene.CreateGameObject("OpaqueMeshActor");
        auto* meshFilter = meshActor.AddComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = meshActor.AddComponent<NLS::Engine::MeshRenderer>();
        ASSERT_NE(meshFilter, nullptr);
        ASSERT_NE(meshRenderer, nullptr);
        meshFilter->SetMesh(&mesh);
        meshRenderer->FillWithMaterial(material);
        meshActor.GetTransform()->SetWorldPosition({0.0f, 0.0f, -6.0f});
    }

    NLS::Render::Shader* CreateMaterialSamplerShader()
    {
        auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
        if (shader == nullptr)
            return nullptr;

        shader->SetParameterStructsForTesting({});
        NLS::Render::ShaderReflection reflection;
        reflection.properties.push_back({
            "u_MaterialSampler",
            NLS::Render::UniformType::UNIFORM_SAMPLER_2D,
            NLS::Render::ShaderResourceKind::Sampler,
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            3u,
            -1,
            1,
            0u,
            0u,
            {}
        });
        shader->SetReflectionForTesting(std::move(reflection));
        return shader;
    }

    NLS::Render::Shader* CreateMaterialTextureShader()
    {
        auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
        if (shader == nullptr)
            return nullptr;

        shader->SetParameterStructsForTesting({});
        NLS::Render::ShaderReflection reflection;
        reflection.properties.push_back({
            "u_MaterialTexture",
            NLS::Render::UniformType::UNIFORM_SAMPLER_2D,
            NLS::Render::ShaderResourceKind::SampledTexture,
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            0u,
            -1,
            1,
            0u,
            0u,
            {}
        });
        shader->SetReflectionForTesting(std::move(reflection));
        return shader;
    }

    NLS::Render::Shader* CreateMaterialStructuredBufferShader()
    {
        auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
        if (shader == nullptr)
            return nullptr;

        shader->SetParameterStructsForTesting({});
        NLS::Render::ShaderReflection reflection;
        reflection.properties.push_back({
            "u_MissingStructuredBuffer",
            NLS::Render::UniformType::UNIFORM_FLOAT,
            NLS::Render::ShaderResourceKind::StructuredBuffer,
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            4u,
            -1,
            1,
            0u,
            0u,
            {}
        });
        shader->SetReflectionForTesting(std::move(reflection));
        return shader;
    }

    NLS::Render::Shader* CreateMaterialConstantBufferShader()
    {
        auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
        if (shader == nullptr)
            return nullptr;

        shader->SetParameterStructsForTesting({});
        NLS::Render::ShaderReflection reflection;
        reflection.constantBuffers.push_back({
            "MaterialConstants",
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            0u,
            16u,
            {
                {"u_TestColor", NLS::Render::UniformType::UNIFORM_FLOAT_VEC4, 0u, 16u, 1u}
            }
        });
        reflection.properties.push_back({
            "u_TestColor",
            NLS::Render::UniformType::UNIFORM_FLOAT_VEC4,
            NLS::Render::ShaderResourceKind::Value,
            NLS::Render::ShaderCompilationStage::Pixel,
            NLS::Render::BindingPointMap::kMaterialBindingSpace,
            0u,
            -1,
            1,
            0u,
            16u,
            "MaterialConstants"
        });
        shader->SetReflectionForTesting(std::move(reflection));
        return shader;
    }

    NLS::Render::Shader* CreateConflictingMaterialBindingShader()
    {
        auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
        if (shader == nullptr)
            return nullptr;

        shader->SetParameterStructsForTesting({});
        NLS::Render::ShaderReflection reflection;
        reflection.properties = {
            {
                "u_Buffer",
                NLS::Render::UniformType::UNIFORM_FLOAT,
                NLS::Render::ShaderResourceKind::StructuredBuffer,
                NLS::Render::ShaderCompilationStage::Pixel,
                NLS::Render::BindingPointMap::kMaterialBindingSpace,
                0u,
                -1,
                1,
                0u,
                0u,
                {}
            },
            {
                "u_OtherBuffer",
                NLS::Render::UniformType::UNIFORM_SAMPLER_2D,
                NLS::Render::ShaderResourceKind::StructuredBuffer,
                NLS::Render::ShaderCompilationStage::Pixel,
                NLS::Render::BindingPointMap::kMaterialBindingSpace,
                0u,
                -1,
                1,
                0u,
                0u,
                {}
            }
        };
        shader->SetReflectionForTesting(std::move(reflection));
        return shader;
    }

    NLS::Render::Shader* CreateReflectionOnlyObjectDataShader()
    {
        auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
        if (shader == nullptr)
            return nullptr;

        shader->SetParameterStructsForTesting({});
        NLS::Render::ShaderReflection reflection;
        reflection.properties.push_back({
            "ObjectData",
            NLS::Render::UniformType::UNIFORM_FLOAT_MAT4,
            NLS::Render::ShaderResourceKind::StructuredBuffer,
            NLS::Render::ShaderCompilationStage::Vertex,
            NLS::Render::BindingPointMap::kObjectBindingSpace,
            0u,
            -1,
            1,
            0u,
            sizeof(NLS::Maths::Matrix4),
            {}
        });
        reflection.constantBuffers.push_back(MakeObjectDrawConstantsReflection());
        shader->SetReflectionForTesting(std::move(reflection));
        return shader;
    }

    class ScopedShaderManagerAssetPaths final
    {
    public:
        ScopedShaderManagerAssetPaths(
            const std::string& projectAssetsPath,
            const std::string& engineAssetsPath)
        {
            NLS::Core::ShaderManager::ProvideAssetPaths(
                projectAssetsPath,
                engineAssetsPath);
        }

        ~ScopedShaderManagerAssetPaths()
        {
            NLS::Core::ShaderManager::ProvideAssetPaths({}, {});
            NLS::Render::ShaderLoader::SetDefaultProjectAssetsPath({});
        }

        ScopedShaderManagerAssetPaths(const ScopedShaderManagerAssetPaths&) = delete;
        ScopedShaderManagerAssetPaths& operator=(const ScopedShaderManagerAssetPaths&) = delete;
    };
}

TEST(RendererFrameObjectBindingTests, DroppedSceneViewStillAppliesProxyUpdatesOnTheRenderPipe)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Engine::Scene scene;
    scene.CreateGameObject("DroppedViewLight").AddComponent<NLS::Engine::LightComponent>();
    PackageProbeSceneRenderer renderer(driver);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene, std::nullopt, nullptr});
    Camera camera;
    FrameDescriptor frame;
    frame.camera = &camera;
    frame.renderWidth = 64u;
    frame.renderHeight = 64u;
    RenderCommandEvent release;
    EnqueueRenderCommand<struct HoldProxyUpdates>(
        [release] { (void)release.WaitFor(std::chrono::seconds(3)); });
    const auto store = renderer.CaptureAndDropSceneView(NLS::Render::FreezeFrameDescriptor(frame));
    const auto countBeforeRender = store != nullptr ? store->GetProxyCount() : 0u;
    RenderCommandFence fence;
    fence.BeginFence(RenderCommandSyncDepth::Render);
    release.Signal();
    const bool completed = fence.WaitFor(std::chrono::seconds(3));
    const bool drained = DriverRendererAccess::TryDrainThreadedRendering(driver, false);
    ASSERT_NE(store, nullptr);
    EXPECT_EQ(countBeforeRender, 0u);
    EXPECT_TRUE(completed);
    EXPECT_TRUE(drained);
    EXPECT_EQ(store->GetProxyCount(), 1u);
}

TEST(RendererFrameObjectBindingTests, QueuedProxyUpdatesOutliveTheViewRenderer)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Engine::Scene scene;
    scene.CreateGameObject("RetainedProxyLight").AddComponent<NLS::Engine::LightComponent>();
    auto renderer = std::make_unique<PackageProbeSceneRenderer>(driver);
    renderer->AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene, std::nullopt, nullptr});
    Camera camera;
    FrameDescriptor frame;
    frame.camera = &camera;
    frame.renderWidth = 64u;
    frame.renderHeight = 64u;
    RenderCommandEvent release;
    EnqueueRenderCommand<struct HoldViewDestruction>(
        [release] { (void)release.WaitFor(std::chrono::seconds(3)); });
    auto* view = renderer.release();
    EnqueueRenderCommand<struct DestroyViewBeforeItsProxyUpdate>([view] { delete view; });
    const auto store = view->CaptureAndDropSceneView(NLS::Render::FreezeFrameDescriptor(frame));
    RenderCommandFence fence;
    fence.BeginFence(RenderCommandSyncDepth::Render);
    release.Signal();
    ASSERT_TRUE(fence.WaitFor(std::chrono::seconds(3)));
    ASSERT_TRUE(fence.Succeeded()) << fence.GetDiagnostic();
    ASSERT_NE(store, nullptr);
    EXPECT_EQ(store->GetProxyCount(), 1u);
}

TEST(RendererFrameObjectBindingTests, ObjectDrawConstantsAndDrawableDescriptorDefaultsMatchShadowAbi)
{
    constexpr uint32_t expectedDefaultFlags =
        NLS::Render::kDrawableObjectFlagReceiveShadows |
        NLS::Render::kDrawableObjectFlagCastShadows;

    const NLS::Render::ObjectDrawConstants constants;
    EXPECT_EQ(constants.objectIndex, NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex);
    EXPECT_EQ(constants.objectFlags, expectedDefaultFlags);
    EXPECT_EQ(constants.padding0, 0u);
    EXPECT_EQ(constants.padding1, 0u);

    const NLS::Render::DrawableObjectDescriptor descriptor;
    EXPECT_EQ(descriptor.objectIndex, NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex);
    EXPECT_EQ(descriptor.objectFlags, expectedDefaultFlags);
}

TEST(RendererFrameObjectBindingTests, ProviderTracksFrameLifecycle)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    std::vector<std::string> events;
    ProviderAwareRenderer renderer(*driver);
    auto provider = std::make_unique<RecordingBindingProvider>(renderer, events);
    auto* providerPtr = provider.get();
    renderer.SetFrameObjectBindingProvider(std::move(provider));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    providerPtr->BeginFrame(frameDescriptor);
    EXPECT_TRUE(providerPtr->IsFramePrepared());
    EXPECT_FALSE(providerPtr->IsObjectPrepared());

    providerPtr->EndFrame();
    EXPECT_FALSE(providerPtr->IsFramePrepared());
    EXPECT_FALSE(providerPtr->IsObjectPrepared());
    EXPECT_EQ(events, std::vector<std::string>({ "begin", "end" }));
}

TEST(RendererFrameObjectBindingTests, ProviderCapturesFrameBindingWithoutPreparingDrawable)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    ProviderAwareRenderer renderer(*driver);
    PreparedBindingProbeProvider provider(renderer);
    std::shared_ptr<NLS::Render::RHIBindingSet> frameBindingSet;
    EXPECT_FALSE(provider.CaptureFrameBindingSet(frameBindingSet));
    EXPECT_EQ(frameBindingSet, nullptr);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    ASSERT_TRUE(provider.CaptureFrameBindingSet(frameBindingSet));
    ASSERT_NE(frameBindingSet, nullptr);
    EXPECT_EQ(frameBindingSet->GetDebugName(), "PreparedFrameBindingSet1");
    EXPECT_EQ(provider.captureFrameBindingSetCount, 1u);
    EXPECT_EQ(provider.prepareDrawCount, 0u);
    provider.EndFrame();

    EXPECT_FALSE(provider.CaptureFrameBindingSet(frameBindingSet));
    EXPECT_EQ(frameBindingSet, nullptr);
}

TEST(RendererFrameObjectBindingTests, ObjectCapturePreservesLegacyProviderFrameBinding)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    ProviderAwareRenderer renderer(*driver);
    PreparedBindingProbeProvider provider(renderer, false);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    NLS::Render::PipelineState pso;
    NLS::Render::Drawable drawable;
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedObjectBindingSet(pso, drawable, bindings));
    ASSERT_NE(bindings.frameBindingSet, nullptr);
    ASSERT_NE(bindings.objectBindingSet, nullptr);
    EXPECT_EQ(bindings.frameBindingSet->GetDebugName(), "LegacyPreparedFrameBindingSet1");
    EXPECT_EQ(bindings.objectBindingSet->GetDebugName(), "PreparedObjectBindingSet1");
    EXPECT_EQ(provider.captureFrameBindingSetCount, 0u);
    EXPECT_EQ(provider.captureBindingSetCount, 1u);

    provider.EndFrame();
}

TEST(RendererFrameObjectBindingTests, ProviderPreparesObjectStateDuringDrawsWithoutFeatures)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(*driver, explicitDevice);
    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(*driver, 0u);
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();

    std::vector<std::string> events;
    ProviderAwareRenderer renderer(*driver);
    auto provider = std::make_unique<RecordingBindingProvider>(renderer, events);
    auto* providerPtr = provider.get();
    renderer.SetFrameObjectBindingProvider(std::move(provider));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    renderer.BeginFrame(frameDescriptor);

    NLS::Render::PipelineState pipelineState;
    NLS::Render::Drawable drawable;
    renderer.DrawEntity(pipelineState, drawable);

    EXPECT_TRUE(providerPtr->IsFramePrepared());
    EXPECT_TRUE(providerPtr->IsObjectPrepared());
    EXPECT_EQ(providerPtr->GetPreparedDrawCount(), 1u);
    EXPECT_EQ(events, std::vector<std::string>({ "begin", "before", "prepare" }));

    renderer.EndFrame();
    EXPECT_FALSE(providerPtr->IsFramePrepared());
    EXPECT_FALSE(providerPtr->IsObjectPrepared());
    EXPECT_EQ(events, std::vector<std::string>({ "begin", "before", "prepare", "end" }));
}

TEST(RendererFrameObjectBindingTests, RenderScenePackageMarksFrameAndObjectDataReadyForResolvedDraws)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    PackageProbeSceneRenderer renderer(driver);

    NLS::Render::RenderFramePacket packet;
    NLS::Render::RenderSceneBuildData snapshot;
    snapshot.visibleOpaqueDrawCount = 2u;
    snapshot.visibleTransparentDrawCount = 1u;
    snapshot.visibleSkyboxDrawCount = 1u;

    const auto package = renderer.CaptureRenderScenePackage(packet, snapshot);

    EXPECT_TRUE(package.hasVisibleDraws);
    EXPECT_EQ(package.visibleDrawCount, 4u);
    EXPECT_EQ(package.opaqueDrawCount, 2u);
    EXPECT_EQ(package.transparentDrawCount, 1u);
    EXPECT_EQ(package.skyboxDrawCount, 1u);
    EXPECT_TRUE(package.hasOpaquePass);
    EXPECT_TRUE(package.hasTransparentPass);
    EXPECT_TRUE(package.hasSkyboxPass);
    EXPECT_EQ(package.passPlanCount, 3u);
    EXPECT_TRUE(package.frameDataReady);
    EXPECT_TRUE(package.objectDataReady);
    EXPECT_EQ(package.drawCommandCount, 4u);
    EXPECT_EQ(package.materialBatchCount, 4u);
    EXPECT_EQ(package.renderTargetUseCount, 1u);
    EXPECT_TRUE(package.containsCommandInputs);
    ASSERT_EQ(package.passCommandInputs.size(), 3u);
    EXPECT_EQ(package.passCommandInputs[0].kind, NLS::Render::RenderPassCommandKind::Opaque);
    EXPECT_EQ(package.passCommandInputs[0].drawCount, 2u);
    EXPECT_EQ(package.passCommandInputs[1].kind, NLS::Render::RenderPassCommandKind::Skybox);
    EXPECT_EQ(package.passCommandInputs[1].drawCount, 1u);
    EXPECT_EQ(package.passCommandInputs[2].kind, NLS::Render::RenderPassCommandKind::Transparent);
    EXPECT_EQ(package.passCommandInputs[2].drawCount, 1u);
}

TEST(RendererFrameObjectBindingTests, EngineProviderPreparesFrameObjectDataIntoRenderScenePackage)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    ProviderAwareRenderer renderer(*driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::RenderFramePacket packet;

    NLS::Render::RenderScenePackage package;
    package.visibleDrawCount = 3u;
    EXPECT_FALSE(package.frameDataReady);
    EXPECT_FALSE(package.objectDataReady);

    provider.PrepareRenderScenePackage(packet, package);

    EXPECT_TRUE(package.frameDataReady);
    EXPECT_TRUE(package.objectDataReady);
}

TEST(RendererFrameObjectBindingTests, EngineProviderCapturesCurrentFrameBindingWithoutDrawable)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 29u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(16u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    std::shared_ptr<NLS::Render::RHIBindingSet> frameBindingSet;
    ASSERT_TRUE(provider.CaptureFrameBindingSet(frameBindingSet));
    ASSERT_NE(frameBindingSet, nullptr);
    EXPECT_EQ(frameBindingSet->GetDebugName(), "EngineFrameBindingSet");
    EXPECT_EQ(provider.GetPreparedDrawCount(), 0u);

    provider.EndFrame();
    explicitFrameResources.reset();
}

namespace
{
    struct FrameBindingReuseFixture : LegacyObjectBindingFixture
    {
        FrameBindingReuseFixture() { camera.transform = &transform; }
        ~FrameBindingReuseFixture() { camera.transform = nullptr; }
        void Begin(float value, size_t slot = 0u)
        {
            camera.SetPosition({value, value + 1.0f, value + 2.0f});
            camera.CacheMatrices(frame.renderWidth, frame.renderHeight);
            frame.gameTime = value + 0.25;
            BeginFrame(slot);
        }
        std::shared_ptr<NLS::Render::RHIBindingSet> CaptureFrame()
        {
            std::shared_ptr<NLS::Render::RHIBindingSet> binding;
            EXPECT_TRUE(provider.CaptureFrameBindingSet(binding));
            return binding;
        }
        void DropInspectionOwners()
        {
            std::lock_guard lock(device->bindingSetMutex);
            device->bindingSetDescs.clear();
            device->lastBindingSetDesc = {};
            device->buffers.clear();
        }
        NLS::Maths::Transform transform;
    };

    std::vector<uint8_t> FrameBindingBytes(const std::shared_ptr<NLS::Render::RHIBindingSet>& binding)
    {
        EXPECT_NE(binding, nullptr);
        if (!binding || binding->GetDesc().entries.empty()) return {};
        const auto& entry = binding->GetDesc().entries.front();
        const auto* buffer = dynamic_cast<TestBuffer*>(entry.buffer.get());
        EXPECT_NE(buffer, nullptr);
        if (!buffer || entry.bufferOffset + entry.bufferRange > buffer->uploadData.size()) return {};
        return {buffer->uploadData.begin() + entry.bufferOffset,
                buffer->uploadData.begin() + entry.bufferOffset + entry.bufferRange};
    }

    void ExpectFrameBindingValue(const std::vector<uint8_t>& bytes, float value)
    {
        ASSERT_EQ(bytes.size(), 2u * sizeof(NLS::Maths::Matrix4) + sizeof(NLS::Maths::Vector3) + sizeof(float));
        NLS::Maths::Vector3 position;
        float time = 0.0f;
        std::memcpy(&position, bytes.data() + sizeof(NLS::Maths::Matrix4), sizeof(position));
        std::memcpy(&time, bytes.data() + sizeof(NLS::Maths::Matrix4) + sizeof(position), sizeof(time));
        EXPECT_FLOAT_EQ(position.x, value); EXPECT_FLOAT_EQ(position.y, value + 1.0f); EXPECT_FLOAT_EQ(position.z, value + 2.0f);
        EXPECT_FLOAT_EQ(time, value + 0.25f);
    }
}

TEST(RendererFrameObjectBindingTests, FrameBindingReuseSharesTheSameProducingSnapshotAcrossCaptureThreads)
{
    FrameBindingReuseFixture fixture;
    fixture.Begin(3.0f);
    const auto helper = fixture.CaptureFrame();
    ASSERT_NE(helper, nullptr);
    const auto expected = FrameBindingBytes(helper);
    const auto creations = fixture.renderer.GetExplicitUniformBindingSetCreationCount();
    const auto frozen = fixture.provider.FreezeCaptureFrame();
    fixture.EndFrame();
    std::shared_ptr<NLS::Render::RHIBindingSet> scene;
    std::thread capture([&]
    {
        NLS::Render::ScopedFrameResourceContext resources(fixture.driver, 0u);
        frozen(0u);
        EXPECT_TRUE(fixture.provider.CaptureFrameBindingSet(scene));
        fixture.provider.UnbindCaptureFrameSlot();
    });
    capture.join();
    EXPECT_EQ(scene, helper);
    EXPECT_EQ(fixture.renderer.GetExplicitUniformBindingSetCreationCount(), creations);
    EXPECT_EQ(FrameBindingBytes(scene), expected);
    fixture.Begin(30.0f);
    const auto next = fixture.CaptureFrame();
    EXPECT_NE(next, helper);
    ExpectFrameBindingValue(FrameBindingBytes(next), 30.0f);
    EXPECT_EQ(FrameBindingBytes(helper), expected);
    fixture.EndFrame();
}

TEST(RendererFrameObjectBindingTests, FrameBindingReuseWaitsForOwnersAndBoundsTheSnapshotPool)
{
    FrameBindingReuseFixture fixture;
    std::vector<std::shared_ptr<NLS::Render::RHIBindingSet>> retained;
    std::vector<std::vector<uint8_t>> payloads;
    for (uint32_t frame = 0u; frame < 16u; ++frame)
    {
        fixture.Begin(static_cast<float>(frame));
        retained.push_back(fixture.CaptureFrame());
        payloads.push_back(FrameBindingBytes(retained.back()));
        fixture.EndFrame();
        fixture.DropInspectionOwners();
    }
    for (size_t frame = 0u; frame < retained.size(); ++frame)
    {
        EXPECT_EQ(FrameBindingBytes(retained[frame]), payloads[frame]);
        ExpectFrameBindingValue(payloads[frame], static_cast<float>(frame));
    }
    const std::weak_ptr<NLS::Render::RHIBindingSet> cached = retained.front(), overflow = retained[8];
    const auto creations = fixture.renderer.GetExplicitUniformBindingSetCreationCount();
    retained.clear();
    EXPECT_FALSE(cached.expired());
    EXPECT_TRUE(overflow.expired()) << "Overflow bindings must not grow the cache.";
    for (uint32_t frame = 16u; frame < 32u; ++frame)
    {
        fixture.Begin(static_cast<float>(frame));
        const auto binding = fixture.CaptureFrame();
        ExpectFrameBindingValue(FrameBindingBytes(binding), static_cast<float>(frame));
        fixture.EndFrame();
        fixture.DropInspectionOwners();
    }
    EXPECT_EQ(fixture.renderer.GetExplicitUniformBindingSetCreationCount(), creations);
}

TEST(RendererFrameObjectBindingTests, FrameBindingReusePreservesIndependentlyRetainedBuffersAndNativeSets)
{
    for (const bool keepNative : {false, true})
    {
        SCOPED_TRACE(keepNative);
        FrameBindingReuseFixture fixture;
        fixture.Begin(1.0f);
        auto first = fixture.CaptureFrame();
        ASSERT_NE(first, nullptr);
        const auto originalAddress = first.get();
        const auto expected = FrameBindingBytes(first);
        auto inner = keepNative ? first->GetWrappedBindingSetShared() : nullptr;
        auto buffer = keepNative ? std::shared_ptr<NLS::Render::RHIBuffer>{} : first->GetDesc().entries.front().buffer;
        fixture.EndFrame(); fixture.DropInspectionOwners(); first.reset();
        fixture.Begin(2.0f);
        auto second = fixture.CaptureFrame();
        fixture.EndFrame(); fixture.DropInspectionOwners(); second.reset();
        fixture.Begin(3.0f);
        auto third = fixture.CaptureFrame();
        EXPECT_NE(third.get(), originalAddress);
        if (keepNative) EXPECT_EQ(FrameBindingBytes(inner), expected);
        else
        {
            const auto* data = dynamic_cast<TestBuffer*>(buffer.get());
            ASSERT_NE(data, nullptr); EXPECT_EQ(data->uploadData, expected);
        }
        fixture.EndFrame(); fixture.DropInspectionOwners(); third.reset();
        inner.reset(); buffer.reset();
        fixture.Begin(4.0f);
        const auto fourth = fixture.CaptureFrame();
        EXPECT_EQ(fourth.get(), originalAddress);
        ExpectFrameBindingValue(FrameBindingBytes(fourth), 4.0f);
        fixture.EndFrame();
    }
}

TEST(RendererFrameObjectBindingTests, FrameBindingReuseDiscardsFailedUploadsAndUsesANewSnapshot)
{
    FrameBindingReuseFixture fixture;
    fixture.Begin(1.0f);
    auto first = fixture.CaptureFrame();
    ASSERT_NE(first, nullptr);
    const std::weak_ptr<NLS::Render::RHIBuffer> failed = first->GetDesc().entries.front().buffer;
    dynamic_cast<TestBuffer*>(first->GetDesc().entries.front().buffer.get())->failUpdates = true;
    fixture.EndFrame(); fixture.DropInspectionOwners(); first.reset();
    fixture.Begin(2.0f);
    auto second = fixture.CaptureFrame();
    fixture.EndFrame(); fixture.DropInspectionOwners(); second.reset();
    const auto creations = fixture.renderer.GetExplicitUniformBindingSetCreationCount();
    fixture.Begin(3.0f);
    const auto replacement = fixture.CaptureFrame();
    ASSERT_NE(replacement, nullptr);
    EXPECT_TRUE(failed.expired());
    EXPECT_EQ(fixture.renderer.GetExplicitUniformBindingSetCreationCount(), creations + 1u);
    ExpectFrameBindingValue(FrameBindingBytes(replacement), 3.0f);
    fixture.EndFrame();
}

TEST(RendererFrameObjectBindingTests, FrameBindingReuseLeavesSharedSnapshotPagesOutsideThePool)
{
    FrameBindingReuseFixture fixture;
    std::weak_ptr<NLS::Render::RHIBuffer> page;
    {
        NLS::Render::ScopedUniformBufferSnapshotBatch batch;
        fixture.Begin(1.0f);
        const auto binding = fixture.CaptureFrame();
        ASSERT_NE(binding, nullptr);
        EXPECT_EQ(binding->GetDesc().entries.front().buffer->GetDebugName(), "ImmutableUniformSnapshotPage");
        page = binding->GetDesc().entries.front().buffer;
        fixture.EndFrame(); fixture.DropInspectionOwners();
    }
    for (uint32_t frame = 2u; frame <= 3u; ++frame)
    {
        fixture.Begin(static_cast<float>(frame));
        const auto binding = fixture.CaptureFrame();
        ExpectFrameBindingValue(FrameBindingBytes(binding), static_cast<float>(frame));
        fixture.EndFrame(); fixture.DropInspectionOwners();
    }
    EXPECT_TRUE(page.expired()) << "A shared upload page must not be retained as rewritable frame storage.";
}

TEST(RendererFrameObjectBindingTests, FrameBindingReuseRejectsMutableFallbackAndRetriesTheFrozenSnapshot)
{
    FrameBindingReuseFixture fixture;
    fixture.device->failFrameSnapshotCreation = true;
    fixture.Begin(6.0f);
    const auto fallback = fixture.CaptureFrame();
    ASSERT_NE(fallback, nullptr);
    EXPECT_EQ(fallback->GetDesc().entries.front().buffer->GetDebugName(), "UniformBuffer");
    const auto frozen = fixture.provider.FreezeCaptureFrame();
    fixture.EndFrame();
    fixture.device->failFrameSnapshotCreation = false;
    frozen(0u);
    const auto snapshot = fixture.CaptureFrame();
    EXPECT_NE(snapshot, fallback);
    ExpectFrameBindingValue(FrameBindingBytes(snapshot), 6.0f);
    fixture.provider.UnbindCaptureFrameSlot();
}

TEST(RendererFrameObjectBindingTests, FrameBindingReuseInvalidatesDeviceOwnershipAndKeepsDelayedConstants)
{
    FrameBindingReuseFixture fixture;
    fixture.Begin(1.0f);
    const auto original = fixture.CaptureFrame();
    const auto expected = FrameBindingBytes(original);
    const auto frozen = fixture.provider.FreezeCaptureFrame();
    fixture.EndFrame();
    auto replacementDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(fixture.driver, replacementDevice);
    fixture.device = replacementDevice;
    fixture.Begin(2.0f);
    const auto current = fixture.CaptureFrame();
    EXPECT_NE(current->GetDesc().layout, original->GetDesc().layout);
    ExpectFrameBindingValue(FrameBindingBytes(current), 2.0f);
    fixture.EndFrame();
    auto& delayedContext = NLS::Render::DriverTestAccess::EnsureFrameContext(fixture.driver, 1u);
    delayedContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(2048u);
    delayedContext.descriptorAllocator->BeginFrame(1u);
    frozen(1u);
    const auto delayed = fixture.CaptureFrame();
    EXPECT_NE(delayed, original);
    EXPECT_EQ(FrameBindingBytes(delayed), expected);
    EXPECT_EQ(FrameBindingBytes(original), expected);
    ExpectFrameBindingValue(FrameBindingBytes(current), 2.0f);
    fixture.provider.UnbindCaptureFrameSlot();
}

TEST(RendererFrameBindingGpuTests, Dx12QueuedSnapshotsAndReleasedPoolEntriesKeepTheirProducingConstants)
{
#if !defined(_WIN32)
    GTEST_SKIP() << "Windows DX12 regression.";
#else
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::DX12;
    settings.debugMode = true; settings.framesInFlight = 2u;
    Driver driver(settings);
    const ScopedDriverService located(driver);
    const auto device = DriverRendererAccess::GetExplicitDevice(driver);
    ASSERT_NE(device, nullptr);
    auto& context = DriverTestAccess::EnsureFrameContext(driver, 0u);
    context.descriptorAllocator = CreateDefaultDescriptorAllocator(1024u);
    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);
    NLS::Maths::Transform transform;
    Camera camera(&transform);
    FrameDescriptor frame; frame.camera = &camera; frame.renderWidth = 256u; frame.renderHeight = 144u;
    const auto begin = [&](uint32_t index)
    {
        context.descriptorAllocator->BeginFrame(index + 1u);
        camera.SetPosition({float(index), float(index) + 1, float(index) + 2});
        camera.CacheMatrices(frame.renderWidth, frame.renderHeight); frame.gameTime = index + 0.25;
        provider.BeginFrame(frame);
    };
    const auto read = [&](const std::shared_ptr<RHIBindingSet>& binding, float value)
    {
        ASSERT_NE(binding, nullptr);
        const auto& entry = binding->GetDesc().entries.front();
        std::vector<uint8_t> bytes(entry.bufferRange);
        RHIBufferReadbackDesc request;
        request.source = entry.buffer; request.sourceOffset = entry.bufferOffset; request.size = entry.bufferRange;
        // Upload heaps remain in GENERIC_READ, which already includes COPY_SOURCE.
        request.sourceState = ResourceState::CopySrc; request.data = bytes.data();
        auto result = device->BeginReadBuffer(request);
        ASSERT_TRUE(result.Succeeded()) << result.message;
        ASSERT_NE(result.completion, nullptr);
        ASSERT_TRUE(result.completion->Wait(30000000000ull).Succeeded());
        ExpectFrameBindingValue(bytes, value);
    };
    std::vector<std::shared_ptr<RHIBindingSet>> helpers, captures;
    std::vector<std::function<void(size_t)>> frozen;
    std::vector<std::weak_ptr<RHIBindingSet>> cached;
    for (uint32_t index = 0; index < 12u; ++index)
    {
        ScopedFrameResourceContext resources(driver, 0u);
        begin(index);
        std::shared_ptr<RHIBindingSet> binding;
        ASSERT_TRUE(provider.CaptureFrameBindingSet(binding));
        helpers.push_back(binding); if (index < 4u) cached.push_back(binding);
        frozen.push_back(provider.FreezeCaptureFrame());
        provider.EndFrame();
    }
    for (uint32_t index = 0; index < frozen.size(); ++index)
    {
        ScopedFrameResourceContext resources(driver, 0u);
        frozen[index](0u);
        std::shared_ptr<RHIBindingSet> binding;
        ASSERT_TRUE(provider.CaptureFrameBindingSet(binding));
        captures.push_back(binding); provider.UnbindCaptureFrameSlot();
    }
    for (uint32_t index = 0; index < helpers.size(); ++index) { read(helpers[index],float(index)); read(captures[index],float(index)); }
    helpers.clear(); captures.clear(); frozen.clear();
    const auto allocations = renderer.GetExplicitUniformBindingSetCreationCount();
    for (uint32_t index = 12u; index < 24u; ++index)
    {
        ScopedFrameResourceContext resources(driver, 0u);
        begin(index);
        std::shared_ptr<RHIBindingSet> binding;
        ASSERT_TRUE(provider.CaptureFrameBindingSet(binding));
        EXPECT_TRUE(std::any_of(cached.begin(),cached.end(),[&](const auto& old){return old.lock()==binding;}));
        read(binding,float(index)); provider.EndFrame();
    }
    EXPECT_EQ(renderer.GetExplicitUniformBindingSetCreationCount(), allocations);
#endif
}

TEST(RendererFrameObjectBindingTests, EngineProviderDelayedCaptureRetainsProducingFrameConstants)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, device);
    auto& context = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    context.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    context.descriptorAllocator->BeginFrame(0u);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);
    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);
    NLS::Maths::Transform cameraTransform;
    NLS::Render::Camera camera(&cameraTransform);
    camera.SetPosition({ 3.0f, 4.0f, 5.0f });
    camera.CacheMatrices(256u, 144u);
    NLS::Render::FrameDescriptor frame;
    frame.camera = &camera;
    provider.BeginFrame(frame);
    auto frozenFrame = provider.FreezeCaptureFrame();
    ASSERT_TRUE(provider.TryReservePreparedFrameResources());

    std::atomic_bool bound = false;
    std::atomic_bool nextFrameFinished = false;
    std::shared_ptr<NLS::Render::RHIBindingSet> bindings;
    bool captured = false;
    bool objectPrepared = false;
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets drawBindings;
    std::thread capture([&]
    {
        provider.BindCaptureFrameSlot(0u);
        NLS::Render::PipelineState pso;
        NLS::Render::Drawable drawable;
        drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
            NLS::Maths::Matrix4::Translation({ 7.0f, 8.0f, 9.0f }),
            NLS::Maths::Matrix4::Identity
        });
        const bool prepared = provider.PrepareDraw(pso, drawable);
        bound.store(true, std::memory_order_release);
        while (!nextFrameFinished.load(std::memory_order_acquire))
            std::this_thread::yield();
        captured = provider.CaptureFrameBindingSet(bindings);
        objectPrepared = prepared && provider.IsObjectPrepared() &&
            provider.CapturePreparedBindingSets(pso, drawable, drawBindings);
        provider.UnbindCaptureFrameSlot();
    });
    while (!bound.load(std::memory_order_acquire))
        std::this_thread::yield();
    provider.EndFrame();
    explicitFrameResources.reset();
    camera.SetPosition({ 30.0f, 40.0f, 50.0f });
    camera.CacheMatrices(256u, 144u);
    provider.BeginFrame(frame);
    provider.EndFrame();
    nextFrameFinished.store(true, std::memory_order_release);
    capture.join();
    ASSERT_TRUE(captured);
    ASSERT_TRUE(objectPrepared);
    ASSERT_NE(drawBindings.objectBindingSet, nullptr);
    ASSERT_NE(bindings, nullptr);
    ASSERT_FALSE(bindings->GetDesc().entries.empty());
    const auto buffer = std::dynamic_pointer_cast<TestBuffer>(bindings->GetDesc().entries.front().buffer);
    ASSERT_NE(buffer, nullptr);
    ASSERT_GE(buffer->uploadData.size(), sizeof(NLS::Maths::Matrix4) + sizeof(NLS::Maths::Vector3));
    NLS::Maths::Vector3 position;
    std::memcpy(&position, buffer->uploadData.data() + sizeof(NLS::Maths::Matrix4), sizeof(position));
    EXPECT_FLOAT_EQ(position.x, 3.0f);
    EXPECT_FLOAT_EQ(position.y, 4.0f);
    EXPECT_FLOAT_EQ(position.z, 5.0f);

    // A builder may receive its slot only after later frames have finished.
    std::shared_ptr<NLS::Render::RHIBindingSet> lateBindings;
    std::thread lateCapture([&]
    {
        frozenFrame(1u);
        captured = provider.CaptureFrameBindingSet(lateBindings);
        provider.UnbindCaptureFrameSlot();
    });
    lateCapture.join();
    ASSERT_TRUE(captured);
    ASSERT_NE(lateBindings, nullptr);
    const auto lateBuffer = std::dynamic_pointer_cast<TestBuffer>(lateBindings->GetDesc().entries.front().buffer);
    ASSERT_NE(lateBuffer, nullptr);
    ASSERT_GE(lateBuffer->uploadData.size(), sizeof(NLS::Maths::Matrix4) + sizeof(position));
    std::memcpy(&position, lateBuffer->uploadData.data() + sizeof(NLS::Maths::Matrix4), sizeof(position));
    EXPECT_FLOAT_EQ(position.x, 3.0f);
    EXPECT_FLOAT_EQ(position.y, 4.0f);
    EXPECT_FLOAT_EQ(position.z, 5.0f);
}

TEST(RendererFrameObjectBindingTests, ReservedGameHelpersSurviveRenderCaptureInTheSameSlot)
{
    using namespace NLS::Render;
    for (const bool indexed : {false, true})
    {
        SCOPED_TRACE(indexed);
        DriverSettings settings;
        settings.graphicsBackend = EGraphicsBackend::NONE;
        settings.enableExplicitRHI = false;
        Driver driver(settings);
        const ScopedDriverService driverService(driver);
        DriverTestAccess::PauseThreadedRenderingWorkers(driver);
        const ScopedGameThread gameThread;
        DriverTestAccess::SetExplicitDevice(driver, std::make_shared<TestExplicitDevice>());
        const auto slot = DriverRendererAccess::ReserveReusableFrameContextSlotIndexForPreparedPublication(driver);
        ASSERT_TRUE(slot.has_value());
        ProviderAwareRenderer renderer(driver);
        NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);
        Camera camera;
        FrameDescriptor frame;
        frame.camera = &camera;
        provider.BeginFrame(frame);
        auto* shader = CreateReflectionOnlyImportedShader("Tests/Synthetic/ReservedHelpers.hlsl",
            indexed ? MakeIndexedObjectDataReflection() : MakeFrameConstantOnlyReflection("FrameConstants"),
            "shader:reserved-helpers");
        ASSERT_NE(shader, nullptr);
        Material material(shader);
        Drawable helper;
        helper.material = &material;
        const auto helperMatrix = NLS::Maths::Matrix4::Translation({2.0f, 3.0f, 5.0f});
        helper.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({helperMatrix, NLS::Maths::Matrix4::Identity});
        PipelineState pso;
        ASSERT_TRUE(provider.PrepareDraw(pso, helper));
        FrameObjectBindingProvider::PreparedBindingSets helperBindings;
        ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, helper, helperBindings));
        ASSERT_NE(helperBindings.objectBindingSet, nullptr);
        EXPECT_FALSE(helperBindings.objectBindingImmutable);
        const auto helperEntry = helperBindings.objectBindingSet->GetDesc().entries.front();
        const auto helperBuffer = std::dynamic_pointer_cast<TestBuffer>(helperEntry.buffer);
        ASSERT_NE(helperBuffer, nullptr);
        const size_t helperOffset = indexed
            ? helperBindings.objectConstants.objectIndex * sizeof(NLS::Maths::Matrix4)
            : helperEntry.bufferOffset;
        auto frozen = provider.FreezeCaptureFrame();
        provider.EndFrame();
        std::thread rendering([&]
        {
            const ScopedFrameResourceContext frameResources(driver, *slot);
            frozen(*slot);
            Drawable sceneDraw;
            sceneDraw.material = &material;
            sceneDraw.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
                NLS::Maths::Matrix4::Translation({20.0f, 30.0f, 50.0f}), NLS::Maths::Matrix4::Identity,
                indexed ? 0u : DrawableObjectDescriptor::kInvalidObjectIndex});
            FrameObjectBindingProvider::PreparedBindingSets sceneBindings;
            EXPECT_TRUE(provider.PrepareDraw(pso, sceneDraw));
            EXPECT_TRUE(provider.CapturePreparedBindingSets(pso, sceneDraw, sceneBindings));
            if (indexed)
                EXPECT_NE(sceneBindings.objectConstants.objectIndex, helperBindings.objectConstants.objectIndex);
            provider.UnbindCaptureFrameSlot();
        });
        rendering.join();
        ASSERT_GE(helperBuffer->uploadData.size(), helperOffset + sizeof(NLS::Maths::Matrix4));
        NLS::Maths::Matrix4 retained;
        std::memcpy(&retained, helperBuffer->uploadData.data() + helperOffset, sizeof(retained));
        const auto expected = NLS::Maths::Matrix4::Transpose(helperMatrix);
        for (size_t index = 0u; index < 16u; ++index)
            EXPECT_FLOAT_EQ(retained.data[index], expected.data[index]);
        EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
        DriverRendererAccess::ReleaseReservedFrameContextSlotIndex(driver, *slot);
    }
}

TEST(RendererFrameObjectBindingTests, OnlyDedicatedObjectSnapshotsAreImmutableAcrossSlotReuse)
{
    LegacyObjectBindingFixture fixture;
    const auto first = NLS::Maths::Matrix4::Translation({2.0f, 3.0f, 5.0f});
    const auto second = NLS::Maths::Matrix4::Translation({20.0f, 30.0f, 50.0f});
    bool immutable = true;
    fixture.BeginFrame(0u);
    ASSERT_NE(fixture.Capture(first, &immutable), nullptr);
    EXPECT_FALSE(immutable);
    fixture.EndFrame();

    // A failed ring allocation uses a dedicated snapshot that retains its original matrix.
    fixture.device->failLegacyObjectRingCreation = true;
    fixture.BeginFrame(1u);
    const auto snapshot = fixture.Capture(first, &immutable);
    ASSERT_NE(snapshot, nullptr);
    EXPECT_TRUE(immutable);
    fixture.EndFrame();
    fixture.BeginFrame(1u);
    ASSERT_NE(fixture.Capture(second, &immutable), nullptr);
    ExpectLegacyObjectMatrix(snapshot, first);
    fixture.EndFrame();

    // If the snapshot allocation also fails, the mutable uniform-buffer fallback is unsafe to cache.
    fixture.device->failObjectSnapshotCreation = true;
    fixture.BeginFrame(1u);
    ASSERT_NE(fixture.Capture(first, &immutable), nullptr);
    EXPECT_FALSE(immutable);
    fixture.EndFrame();
}

TEST(RendererFrameObjectBindingTests, RequestedImmutableObjectBindingSurvivesFrameSlotReuse)
{
    LegacyObjectBindingFixture fixture;
    const auto& diagnostics = static_cast<const NLS::Render::FrameObjectBindingProvider&>(fixture.provider);
    const auto original = NLS::Maths::Matrix4::Translation({2.0f, 3.0f, 5.0f});
    bool immutable = false;
    fixture.BeginFrame(0u);
    const auto snapshot = fixture.Capture(original, &immutable, true);
    ASSERT_NE(snapshot, nullptr);
    ASSERT_TRUE(immutable);
    EXPECT_EQ(diagnostics.GetLegacyObjectConstantsRingHitCount(), 0u);
    EXPECT_EQ(diagnostics.GetLegacyObjectConstantsRingFallbackCount(), 0u);
    fixture.EndFrame();

    for (size_t frame = 0u; frame < 12u; ++frame)
    {
        fixture.BeginFrame(frame % 2u);
        const auto moved = NLS::Maths::Matrix4::Translation({20.0f + static_cast<float>(frame), 30.0f, 50.0f});
        const auto ringBinding = fixture.Capture(moved, &immutable);
        ASSERT_NE(ringBinding, nullptr);
        EXPECT_FALSE(immutable);
        ExpectLegacyObjectMatrix(ringBinding, moved);
        ExpectLegacyObjectMatrix(snapshot, original);
        fixture.EndFrame();
    }
    EXPECT_EQ(diagnostics.GetLegacyObjectConstantsRingHitCount(), 12u);
}

TEST(RendererFrameObjectBindingTests, RequestedImmutableObjectBindingRejectsMutableAllocationFallback)
{
    LegacyObjectBindingFixture fixture;
    const auto& diagnostics = static_cast<const NLS::Render::FrameObjectBindingProvider&>(fixture.provider);
    fixture.device->failObjectSnapshotCreation = true;
    fixture.BeginFrame(0u);
    NLS::Render::Drawable drawable;
    NLS::Engine::EngineDrawableDescriptor descriptor;
    descriptor.requiresImmutableObjectBinding = true;
    drawable.AddDescriptor(std::move(descriptor));
    NLS::Render::PipelineState pso;
    ASSERT_TRUE(fixture.provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    EXPECT_FALSE(fixture.provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_EQ(bindings.objectBindingSet, nullptr);
    EXPECT_FALSE(bindings.objectBindingImmutable);
    EXPECT_EQ(diagnostics.GetLegacyObjectConstantsRingHitCount(), 0u);
    fixture.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EditorIconCacheRebindsCurrentFrameAndKeepsObjectsAcrossSlotReuse)
{
    using namespace NLS::Render;
    using namespace NLS::Editor;
    LegacyObjectBindingFixture fixture;
    EditorIconCommandCache cache;
    EditorIconCommandCacheKey key;
    key.sceneId = 17;
    const auto original = NLS::Maths::Matrix4::Translation({2.0f, 3.0f, 5.0f});
    fixture.BeginFrame(0u);
    bool immutable = false;
    RecordedDrawCommandInput command;
    command.objectBindingSet = fixture.Capture(original, &immutable, true);
    command.objectBindingImmutable = immutable;
    ASSERT_TRUE(immutable);
    ASSERT_TRUE(fixture.provider.CaptureFrameBindingSet(command.frameBindingSet));
    const auto originalFrameBinding = command.frameBindingSet;
    const auto originalObjectBinding = command.objectBindingSet;
    cache.Store(key, {command});
    fixture.EndFrame();

    for (size_t frame = 0; frame < 16u; ++frame)
    {
        fixture.BeginFrame(frame % 2u);
        const auto moved = NLS::Maths::Matrix4::Translation({100.0f + static_cast<float>(frame), 7.0f, 11.0f});
        ASSERT_NE(fixture.Capture(moved), nullptr);
        std::vector<RecordedDrawCommandInput> replayed;
        ASSERT_TRUE(cache.Replay(key, &fixture.provider, replayed));
        ASSERT_EQ(replayed.size(), 1u);
        EXPECT_EQ(replayed.front().objectBindingSet, originalObjectBinding);
        EXPECT_NE(replayed.front().frameBindingSet, originalFrameBinding);
        std::shared_ptr<RHIBindingSet> currentFrame;
        ASSERT_TRUE(fixture.provider.CaptureFrameBindingSet(currentFrame));
        EXPECT_EQ(replayed.front().frameBindingSet, currentFrame);
        ExpectLegacyObjectMatrix(replayed.front().objectBindingSet, original);
        fixture.EndFrame();
    }

    fixture.BeginFrame(0u);
    std::vector<RecordedDrawCommandInput> replayed;
    auto changed = key;
    ++changed.renderContentRevision;
    EXPECT_FALSE(cache.Replay(changed, &fixture.provider, replayed));
    EXPECT_FALSE(cache.Replay(std::nullopt, &fixture.provider, replayed));
    EXPECT_FALSE(cache.Replay(key, nullptr, replayed));
    command.objectBindingSet = fixture.Capture(original, &immutable);
    command.objectBindingImmutable = immutable;
    ASSERT_FALSE(immutable);
    cache.Store(key, {command});
    EXPECT_FALSE(cache.Replay(key, &fixture.provider, replayed));
    command.objectBindingSet = originalObjectBinding;
    command.objectBindingImmutable = true;
    cache.Store(key, std::vector<RecordedDrawCommandInput>(kMaxCachedEditorIconCommands + 1u, command));
    EXPECT_FALSE(cache.Replay(key, &fixture.provider, replayed));
    fixture.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EditorIconCacheTracksSceneResourcesOutputAndPresentationMode)
{
    using namespace NLS::Render;
    using namespace NLS::Editor;
    LegacyObjectBindingFixture fixture;
    NLS::Engine::Scene scene;
    auto& actor = scene.CreateGameObject("Camera icon");
    actor.AddComponent<NLS::Engine::CameraComponent>();
    auto* light = scene.CreateGameObject("Light icon").AddComponent<NLS::Engine::LightComponent>();
    auto* shader = CreateReflectionOnlyImportedShader("Tests/Synthetic/EditorIconCache.hlsl",
        MakeFrameConstantOnlyReflection("FrameConstants"), "shader:editor-icon-cache");
    ASSERT_NE(shader, nullptr);
    Material material(shader);
    const std::vector<Vertex> vertices(3u);
    Mesh mesh(vertices, {}, 0u, MeshBufferUploadMode::CpuToGpu, {{}, 1.0f});
    Framebuffer output(256u, 144u);
    fixture.frame.outputBuffer = &output;
    PipelineState pipeline;
    std::vector<int32_t> hidden;
    auto icon = Texture2D::WrapExternal(output.GetExplicitTextureHandle(), 256u, 144u);
    const std::array<Texture2D*, 1u> iconTextures {icon.get()};
    const auto makeKey = [&](bool icons3D = true, bool fade = false, float scale = 0.5f,
                             size_t count = 2u, uint64_t device = 0u)
    {
        return BuildEditorIconCommandCacheKey(scene, mesh, material, pipeline, fixture.frame,
            device ? device : fixture.device->GetCacheIdentity(), count, scale, icons3D, fade, hidden, iconTextures);
    };
    const auto initial = makeKey();
    ASSERT_TRUE(initial);
    NLS::Maths::Transform observer;
    fixture.camera.transform = &observer;
    observer.SetWorldPosition({3.0f, 5.0f, 20.0f});
    EXPECT_EQ(makeKey(), initial) << "Fixed world-size icons only need the current frame binding when the view moves.";
    EXPECT_FALSE(makeKey(false));
    EXPECT_FALSE(makeKey(true, true));
    EXPECT_FALSE(makeKey(true, false, 0.5f, kMaxCachedEditorIconCommands + 1u));
    EXPECT_NE(makeKey(true, false, 1.0f), initial);
    EXPECT_NE(makeKey(true, false, 0.5f, 2u, fixture.device->GetCacheIdentity() + 1u), initial);
    hidden.push_back(actor.GetInstanceID());
    EXPECT_NE(makeKey(), initial);
    hidden.clear();
    auto previous = makeKey();
    actor.GetTransform()->SetWorldPosition({2.0f, 3.0f, 5.0f});
    EXPECT_NE(makeKey(), previous);
    previous = makeKey();
    actor.SetActive(false);
    EXPECT_NE(makeKey(), previous);
    previous = makeKey();
    light->SetColor({1.0f, 0.0f, 0.0f});
    EXPECT_NE(makeKey(), previous);
    previous = makeKey();
    light->SetLightType(ELightType::SPOT);
    EXPECT_NE(makeKey(), previous);
    previous = makeKey();
    material.SetRawParameter("testConstant", 1.0f);
    EXPECT_NE(makeKey(), previous);
    previous = makeKey();
    mesh.Reload(vertices, {}, 0u, MeshBufferUploadMode::CpuToGpu, {{}, 2.0f});
    EXPECT_NE(makeKey(), previous);
    previous = makeKey();
    icon->SetRHITexture(fixture.device->CreateTexture(output.GetExplicitTextureHandle()->GetDesc()));
    EXPECT_NE(makeKey(), previous) << "Icon texture replacement invalidates commands without a scene mutation.";
    previous = makeKey();
    fixture.frame.renderHeight = 288u;
    EXPECT_NE(makeKey(), previous);
    previous = makeKey();
    pipeline.depthWriting = !pipeline.depthWriting;
    EXPECT_NE(makeKey(), previous);
    previous = makeKey();
    auto colorDesc = output.GetExplicitTextureHandle()->GetDesc();
    fixture.frame.outputColorTexture = fixture.device->CreateTexture(colorDesc);
    EXPECT_EQ(makeKey(), previous) << "An equivalent output texture from the next frame slot can share icon commands.";
    colorDesc.colorSpace = TextureColorSpace::SRGB;
    fixture.frame.outputColorTexture = fixture.device->CreateTexture(colorDesc);
    EXPECT_NE(makeKey(), previous);
    fixture.frame.outputBuffer = nullptr;
    fixture.frame.outputColorTexture.reset();
    EXPECT_FALSE(makeKey()) << "Swapchain/default attachments use the ordinary capture path.";
    fixture.camera.transform = nullptr;
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, ImmutableSnapshotBatchKeepsObjectsAcrossPagesAndFrameSlotReuse)
{
    LegacyObjectBindingFixture fixture;
    std::vector<std::shared_ptr<NLS::Render::RHIBindingSet>> captured;
    std::vector<NLS::Maths::Matrix4> models;
    {
        NLS::Render::ScopedUniformBufferSnapshotBatch batch;
        fixture.BeginFrame(0u);
        for (size_t index = 0u; index < 300u; ++index)
        {
            models.push_back(NLS::Maths::Matrix4::Translation({static_cast<float>(index), 3.0f, 5.0f}));
            bool immutable = false;
            captured.push_back(fixture.Capture(models.back(), &immutable, true));
            ASSERT_NE(captured.back(), nullptr);
            ASSERT_TRUE(immutable);
            const auto& entry = captured.back()->GetDesc().entries.front();
            EXPECT_EQ(entry.bufferOffset % 256u, 0u);
            EXPECT_LE(entry.bufferOffset + entry.bufferRange, entry.buffer->GetDesc().size);
        }
        fixture.EndFrame();
    }
    EXPECT_EQ(captured[0]->GetDesc().entries.front().buffer, captured[1]->GetDesc().entries.front().buffer);
    EXPECT_NE(captured[0]->GetDesc().entries.front().bufferOffset, captured[1]->GetDesc().entries.front().bufferOffset);
    EXPECT_EQ(std::count_if(fixture.device->buffers.begin(), fixture.device->buffers.end(),
        [](const auto& buffer) { return buffer->GetDebugName() == "ImmutableUniformSnapshotPage"; }), 2u);

    for (size_t frame = 0u; frame < 12u; ++frame)
    {
        fixture.BeginFrame(frame % 2u);
        const auto moved = NLS::Maths::Matrix4::Translation({1000.0f + static_cast<float>(frame), 7.0f, 11.0f});
        ExpectLegacyObjectMatrix(fixture.Capture(moved), moved);
        {
            NLS::Render::ScopedUniformBufferSnapshotBatch batch;
            const auto nextSnapshot = fixture.Capture(moved, nullptr, true);
            ASSERT_NE(nextSnapshot, nullptr);
            EXPECT_NE(nextSnapshot->GetDesc().entries.front().buffer, captured.front()->GetDesc().entries.front().buffer);
        }
        fixture.EndFrame();
    }
    for (size_t index = 0u; index < captured.size(); ++index)
        ExpectLegacyObjectMatrix(captured[index], models[index]);
}

TEST(RendererFrameObjectBindingTests, ImmutableSnapshotBatchesNestAndReleaseUnreferencedPages)
{
    LegacyObjectBindingFixture fixture;
    NLS::Render::UniformBuffer buffer(sizeof(uint32_t));
    NLS::Render::ExplicitUniformBufferSnapshot first;
    NLS::Render::ExplicitUniformBufferSnapshot second;
    std::weak_ptr<NLS::Render::RHIBuffer> nestedPage;
    {
        NLS::Render::ScopedUniformBufferSnapshotBatch outer;
        buffer.SetSubData(uint32_t{17u}, 0u);
        first = buffer.CreateExplicitSnapshot();
        ASSERT_NE(first.buffer, nullptr);
        {
            NLS::Render::ScopedUniformBufferSnapshotBatch nested;
            buffer.SetSubData(uint32_t{29u}, 0u);
            const auto nestedSnapshot = buffer.CreateExplicitSnapshot();
            ASSERT_NE(nestedSnapshot.buffer, first.buffer);
            nestedPage = nestedSnapshot.buffer;
            fixture.device->buffers.clear();
        }
        EXPECT_TRUE(nestedPage.expired());
        buffer.SetSubData(uint32_t{41u}, 0u);
        second = buffer.CreateExplicitSnapshot();
        EXPECT_EQ(second.buffer, first.buffer);
        EXPECT_NE(second.offset, first.offset);
    }
    const auto page = std::dynamic_pointer_cast<TestBuffer>(first.buffer);
    ASSERT_NE(page, nullptr);
    uint32_t value = 0u;
    std::memcpy(&value, page->uploadData.data() + first.offset, sizeof(value));
    EXPECT_EQ(value, 17u);
    std::memcpy(&value, page->uploadData.data() + second.offset, sizeof(value));
    EXPECT_EQ(value, 41u);
    const auto standalone = buffer.CreateExplicitSnapshot();
    EXPECT_NE(standalone.buffer, first.buffer);
    EXPECT_EQ(standalone.offset, 0u);
}

TEST(RendererFrameObjectBindingTests, ImmutableSnapshotBatchFallsBackWhenPageCreationOrUpdateFails)
{
    LegacyObjectBindingFixture fixture;
    NLS::Render::UniformBuffer buffer(sizeof(uint32_t));
    for (const bool failCreation : {true, false})
    {
        fixture.device->failSnapshotPageCreation = failCreation;
        fixture.device->failSnapshotPageUpdates = !failCreation;
        NLS::Render::ScopedUniformBufferSnapshotBatch batch;
        for (uint32_t value = 1u; value <= 3u; ++value)
        {
            buffer.SetSubData(value, 0u);
            const auto snapshot = buffer.CreateExplicitSnapshot("FallbackSnapshot");
            ASSERT_NE(snapshot.buffer, nullptr);
            EXPECT_EQ(snapshot.buffer->GetDebugName(), "FallbackSnapshot");
            EXPECT_EQ(snapshot.offset, 0u);
            const auto capturedBuffer = std::dynamic_pointer_cast<TestBuffer>(snapshot.buffer);
            ASSERT_NE(capturedBuffer, nullptr);
            uint32_t capturedValue = 0u;
            std::memcpy(&capturedValue, capturedBuffer->uploadData.data(), sizeof(capturedValue));
            EXPECT_EQ(capturedValue, value);
        }
    }
}

TEST(RendererFrameObjectBindingTests, ImmutableSnapshotBatchKeepsMaterialColorsAtDistinctOffsets)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();
    LegacyObjectBindingFixture fixture;
    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Unlit.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    std::vector<std::shared_ptr<NLS::Render::RHIBindingSet>> bindings;
    {
        NLS::Render::ScopedUniformBufferSnapshotBatch batch;
        for (uint32_t index = 1u; index <= 4u; ++index)
        {
            material.Set("u_Diffuse", NLS::Maths::Vector4(static_cast<float>(index) / 255.0f, 0.0f, 0.0f, 1.0f));
            bindings.push_back(material.GetExplicitBindingSet(fixture.device));
            ASSERT_NE(bindings.back(), nullptr);
        }
    }
    for (size_t index = 0u; index < bindings.size(); ++index)
    {
        const auto& entries = bindings[index]->GetDesc().entries;
        const auto constant = std::find_if(entries.begin(), entries.end(),
            [](const auto& entry) { return entry.type == NLS::Render::BindingType::UniformBuffer; });
        ASSERT_NE(constant, entries.end());
        EXPECT_EQ(constant->bufferOffset, index * 256u);
        const auto page = std::dynamic_pointer_cast<TestBuffer>(constant->buffer);
        ASSERT_NE(page, nullptr);
        NLS::Maths::Vector4 color;
        std::memcpy(&color, page->uploadData.data() + constant->bufferOffset, sizeof(color));
        EXPECT_FLOAT_EQ(color.x, static_cast<float>(index + 1u) / 255.0f);
        EXPECT_FLOAT_EQ(color.w, 1.0f);
    }
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, EngineProviderCapturesObjectConstantsFromCurrentDrawable)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 31u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(16u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    const auto modelMatrix =
        NLS::Maths::Matrix4::Translation({ 2.0f, 3.0f, 5.0f }) *
        NLS::Maths::Matrix4::Scaling({ 1.5f, 1.5f, 1.5f });
    NLS::Render::Drawable drawable;
    NLS::Engine::EngineDrawableDescriptor descriptor {
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex
    };
    descriptor.objectFlags = NLS::Render::kDrawableObjectFlagReceiveShadows;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(descriptor));

    NLS::Render::PipelineState pso;
    provider.PrepareDraw(pso, drawable);

    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindingSets;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindingSets));
    ASSERT_NE(bindingSets.objectBindingSet, nullptr);
    EXPECT_FALSE(bindingSets.usesObjectIndex);
    EXPECT_EQ(bindingSets.objectConstants.objectIndex,
        NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex);
    EXPECT_EQ(bindingSets.objectConstants.objectFlags,
        NLS::Render::kDrawableObjectFlagReceiveShadows);
    EXPECT_EQ(bindingSets.objectConstants.padding0, 0u);
    EXPECT_EQ(bindingSets.objectConstants.padding1, 0u);
    ASSERT_EQ(bindingSets.objectBindingSet->GetDesc().entries.size(), 1u);
    const auto& objectEntry = bindingSets.objectBindingSet->GetDesc().entries[0];
    ASSERT_NE(objectEntry.buffer, nullptr);
    // The object constants come from the frame slot's ring, not from a dedicated
    // snapshot buffer: the binding names a block inside the ring and the block is
    // addressed by an aligned offset.
    EXPECT_EQ(objectEntry.buffer->GetDebugName(), "EngineLegacyObjectConstantsRing");
    EXPECT_EQ(objectEntry.bufferOffset % 256u, 0u);
    EXPECT_EQ(objectEntry.bufferRange, sizeof(NLS::Maths::Matrix4));

    auto objectBuffer = std::dynamic_pointer_cast<TestBuffer>(objectEntry.buffer);
    ASSERT_NE(objectBuffer, nullptr);
    ASSERT_GE(objectBuffer->uploadData.size(),
        static_cast<size_t>(objectEntry.bufferOffset) + sizeof(NLS::Maths::Matrix4));

    NLS::Maths::Matrix4 capturedMatrix;
    std::memcpy(
        &capturedMatrix,
        objectBuffer->uploadData.data() + static_cast<size_t>(objectEntry.bufferOffset),
        sizeof(capturedMatrix));
    const auto expectedShaderMatrix = NLS::Maths::Matrix4::Transpose(modelMatrix);
    for (size_t index = 0u; index < std::size(capturedMatrix.data); ++index)
        EXPECT_FLOAT_EQ(capturedMatrix.data[index], expectedShaderMatrix.data[index]);

    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderCapturesPreparedBindingsAfterFrameEndWhenSlotIsBound)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 32u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(16u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);
    provider.EndFrame();

    provider.BindCaptureFrameSlot(0u);
    NLS::Render::PipelineState pso;
    NLS::Render::Drawable drawable;
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));

    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_NE(bindings.frameBindingSet, nullptr);
    EXPECT_NE(bindings.objectBindingSet, nullptr);
    EXPECT_EQ(bindings.frameBindingSet->GetDebugName(), "EngineFrameBindingSet");
    EXPECT_EQ(bindings.objectBindingSet->GetDebugName(), "EngineObjectBindingSet");

    provider.UnbindCaptureFrameSlot();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderCapturesPreparedReceiveShadowConstantsForIndexedDraws)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 32u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    const auto firstMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 2.0f, 3.0f });
    const auto secondMatrix = NLS::Maths::Matrix4::Translation({ 4.0f, 5.0f, 6.0f });

    NLS::Render::Drawable firstDrawable;
    NLS::Engine::EngineDrawableDescriptor firstDescriptor {
        firstMatrix,
        NLS::Maths::Matrix4::Identity,
        0u
    };
    firstDescriptor.objectFlags = NLS::Render::kDrawableObjectFlagReceiveShadows;
    firstDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(firstDescriptor));
    NLS::Render::Drawable secondDrawable;
    NLS::Engine::EngineDrawableDescriptor secondDescriptor {
        secondMatrix,
        NLS::Maths::Matrix4::Identity,
        1u
    };
    secondDescriptor.objectFlags = NLS::Render::kDrawableObjectFlagCastShadows;
    secondDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(secondDescriptor));

    NLS::Render::PipelineState pso;
    provider.PrepareDraw(pso, firstDrawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets firstBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, firstDrawable, firstBindings));
    ASSERT_NE(firstBindings.objectBindingSet, nullptr);
    EXPECT_EQ(firstBindings.objectConstants.objectIndex, 0u);
    EXPECT_EQ(firstBindings.objectConstants.objectFlags,
        NLS::Render::kDrawableObjectFlagReceiveShadows);
    EXPECT_EQ(firstBindings.objectConstants.padding0, 0u);
    EXPECT_EQ(firstBindings.objectConstants.padding1, 0u);

    provider.PrepareDraw(pso, secondDrawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets secondBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, secondDrawable, secondBindings));
    EXPECT_EQ(secondBindings.objectConstants.objectIndex, 1u);
    EXPECT_EQ(secondBindings.objectConstants.objectFlags,
        NLS::Render::kDrawableObjectFlagCastShadows);

    EXPECT_EQ(secondBindings.objectBindingSet, firstBindings.objectBindingSet);

    const auto objectSetCount = static_cast<size_t>(std::count_if(
        explicitDevice->bindingSetDescs.begin(),
        explicitDevice->bindingSetDescs.end(),
        [](const NLS::Render::RHIBindingSetDesc& desc)
        {
            return desc.debugName == "EngineObjectBindingSet";
        }));
    EXPECT_EQ(objectSetCount, 1u);

    ASSERT_NE(secondBindings.objectBindingSet, nullptr);
    ASSERT_EQ(secondBindings.objectBindingSet->GetDesc().entries.size(), 1u);
    const auto& objectEntry = secondBindings.objectBindingSet->GetDesc().entries[0];
    EXPECT_EQ(objectEntry.type, NLS::Render::BindingType::StructuredBuffer);
    ASSERT_NE(objectEntry.buffer, nullptr);
    EXPECT_EQ(objectEntry.buffer->GetDebugName(), "EngineObjectDataBuffer");
    EXPECT_EQ(objectEntry.elementStride, sizeof(NLS::Maths::Matrix4));

    auto objectBuffer = std::dynamic_pointer_cast<TestBuffer>(objectEntry.buffer);
    ASSERT_NE(objectBuffer, nullptr);
    EXPECT_EQ(objectBuffer->updateCalls, 2u);
    ASSERT_GE(objectBuffer->uploadData.size(), sizeof(NLS::Maths::Matrix4) * 2u);

    NLS::Maths::Matrix4 capturedFirst;
    NLS::Maths::Matrix4 capturedSecond;
    std::memcpy(&capturedFirst, objectBuffer->uploadData.data(), sizeof(capturedFirst));
    std::memcpy(&capturedSecond, objectBuffer->uploadData.data() + sizeof(capturedFirst), sizeof(capturedSecond));

    const auto expectedFirst = NLS::Maths::Matrix4::Transpose(firstMatrix);
    const auto expectedSecond = NLS::Maths::Matrix4::Transpose(secondMatrix);
    for (size_t index = 0u; index < std::size(capturedFirst.data); ++index)
    {
        EXPECT_FLOAT_EQ(capturedFirst.data[index], expectedFirst.data[index]);
        EXPECT_FLOAT_EQ(capturedSecond.data[index], expectedSecond.data[index]);
    }

    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderPreservesEarlierObjectDataWhenFrameBufferGrows)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 36u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    const auto firstMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 2.0f, 3.0f });
    const auto growthMatrix = NLS::Maths::Matrix4::Translation({ 9.0f, 8.0f, 7.0f });

    NLS::Render::Drawable firstDrawable;
    firstDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        firstMatrix,
        NLS::Maths::Matrix4::Identity,
        0u
    });
    NLS::Render::Drawable growthDrawable;
    growthDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        growthMatrix,
        NLS::Maths::Matrix4::Identity,
        300u
    });

    NLS::Render::PipelineState pso;
    ASSERT_TRUE(provider.PrepareDraw(pso, firstDrawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets firstBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, firstDrawable, firstBindings));

    ASSERT_TRUE(provider.PrepareDraw(pso, growthDrawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets growthBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, growthDrawable, growthBindings));

    ASSERT_NE(growthBindings.objectBindingSet, nullptr);
    ASSERT_EQ(growthBindings.objectBindingSet->GetDesc().entries.size(), 1u);
    auto objectBuffer = std::dynamic_pointer_cast<TestBuffer>(
        growthBindings.objectBindingSet->GetDesc().entries[0].buffer);
    ASSERT_NE(objectBuffer, nullptr);
    ASSERT_GE(objectBuffer->uploadData.size(), 301u * sizeof(NLS::Maths::Matrix4));

    NLS::Maths::Matrix4 capturedFirst;
    NLS::Maths::Matrix4 capturedGrowth;
    std::memcpy(&capturedFirst, objectBuffer->uploadData.data(), sizeof(capturedFirst));
    std::memcpy(
        &capturedGrowth,
        objectBuffer->uploadData.data() + 300u * sizeof(NLS::Maths::Matrix4),
        sizeof(capturedGrowth));

    const auto expectedFirst = NLS::Maths::Matrix4::Transpose(firstMatrix);
    const auto expectedGrowth = NLS::Maths::Matrix4::Transpose(growthMatrix);
    for (size_t index = 0u; index < std::size(capturedFirst.data); ++index)
    {
        EXPECT_FLOAT_EQ(capturedFirst.data[index], expectedFirst.data[index]);
        EXPECT_FLOAT_EQ(capturedGrowth.data[index], expectedGrowth.data[index]);
    }

    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderShrinksIdleHighWaterObjectBuffer)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 46u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto drawIndexedObject = [&](uint32_t objectIndex) -> std::shared_ptr<TestBuffer>
    {
        NLS::Render::Drawable drawable;
        drawable.material = &material;
        drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
            NLS::Maths::Matrix4::Identity,
            NLS::Maths::Matrix4::Identity,
            objectIndex
        });

        NLS::Render::PipelineState pso;
        EXPECT_TRUE(provider.PrepareDraw(pso, drawable));
        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
        EXPECT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
        EXPECT_NE(bindings.objectBindingSet, nullptr);
        return std::dynamic_pointer_cast<TestBuffer>(bindings.objectBindingSet->GetDesc().entries[0].buffer);
    };

    provider.BeginFrame(frameDescriptor);
    auto highWaterBuffer = drawIndexedObject(300u);
    ASSERT_NE(highWaterBuffer, nullptr);
    EXPECT_GT(highWaterBuffer->GetDesc().size, 256u * sizeof(NLS::Maths::Matrix4));
    provider.EndFrame();

    for (uint32_t idleFrame = 0u; idleFrame < 3u; ++idleFrame)
    {
        provider.BeginFrame(frameDescriptor);
        provider.EndFrame();
    }

    provider.BeginFrame(frameDescriptor);
    auto resetBuffer = drawIndexedObject(0u);
    ASSERT_NE(resetBuffer, nullptr);
    EXPECT_NE(resetBuffer, highWaterBuffer);
    EXPECT_EQ(resetBuffer->GetDesc().size, 256u * sizeof(NLS::Maths::Matrix4));
    provider.EndFrame();

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRejectsSparseExternalObjectIndexForIndexedDraw)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 42u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 2.0f, 3.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        (1u << 20u) + 1u
    });

    NLS::Render::PipelineState pso;
    EXPECT_FALSE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    EXPECT_FALSE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_TRUE(std::none_of(
        explicitDevice->buffers.begin(),
        explicitDevice->buffers.end(),
        [](const std::shared_ptr<TestBuffer>& buffer)
        {
            return buffer != nullptr && buffer->GetDebugName() == "EngineObjectDataBuffer";
        }));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderAssignsObjectIndexForManualIndexedShaderDraw)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 49u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 3.0f, 4.0f, 5.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity
    });

    NLS::Render::PipelineState pso;
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    EXPECT_EQ(provider.GetLegacyObjectBufferWriteCountForTesting(), 0u);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));

    EXPECT_TRUE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectConstants.objectIndex, 0u);
    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 2u);
    const auto& objectEntry = bindings.objectBindingSet->GetDesc().entries[0];
    EXPECT_EQ(objectEntry.type, NLS::Render::BindingType::StructuredBuffer);
    ASSERT_NE(objectEntry.buffer, nullptr);
    EXPECT_EQ(objectEntry.buffer->GetDebugName(), "EngineObjectDataBuffer");

    const auto& indirectionEntry = bindings.objectBindingSet->GetDesc().entries[1];
    EXPECT_EQ(indirectionEntry.type, NLS::Render::BindingType::StructuredBuffer);
    ASSERT_NE(indirectionEntry.buffer, nullptr);
    EXPECT_EQ(indirectionEntry.buffer->GetDebugName(), "EngineInstanceObjectIndexBuffer");
    auto indirectionBuffer = std::dynamic_pointer_cast<TestBuffer>(indirectionEntry.buffer);
    ASSERT_NE(indirectionBuffer, nullptr);
    ASSERT_GE(indirectionBuffer->uploadData.size(), sizeof(uint32_t));
    uint32_t resolvedObjectSlot = NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex;
    std::memcpy(&resolvedObjectSlot, indirectionBuffer->uploadData.data(), sizeof(resolvedObjectSlot));
    EXPECT_EQ(resolvedObjectSlot, 0u);

    auto objectBuffer = std::dynamic_pointer_cast<TestBuffer>(objectEntry.buffer);
    ASSERT_NE(objectBuffer, nullptr);
    ASSERT_GE(objectBuffer->uploadData.size(), sizeof(NLS::Maths::Matrix4));

    NLS::Maths::Matrix4 capturedMatrix;
    std::memcpy(&capturedMatrix, objectBuffer->uploadData.data(), sizeof(capturedMatrix));
    const auto expectedMatrix = NLS::Maths::Matrix4::Transpose(modelMatrix);
    for (size_t index = 0u; index < std::size(capturedMatrix.data); ++index)
        EXPECT_FLOAT_EQ(capturedMatrix.data[index], expectedMatrix.data[index]);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderUsesEffectivePassShaderForIndexedObjectData)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 50u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* rootShader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/ShaderLabRoot.hlsl",
        MakeFrameConstantOnlyReflection("FrameConstants"),
        "shader:shaderlab-root");
    auto* effectivePassShader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/ShaderLabGBuffer.hlsl",
        MakeIndexedObjectDataReflection(),
        "shader:shaderlab-gbuffer");
    ASSERT_NE(rootShader, nullptr);
    ASSERT_NE(effectivePassShader, nullptr);
    ASSERT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*rootShader));
    ASSERT_TRUE(NLS::Render::ShaderSupportsIndexedObjectData(*effectivePassShader));

    NLS::Render::Material material(rootShader);
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Translation({ 6.0f, 7.0f, 8.0f }),
        NLS::Maths::Matrix4::Identity
    });

    NLS::Render::PipelineState pso;
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable, material, *effectivePassShader));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));

    EXPECT_TRUE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectConstants.objectIndex, 0u);
    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(
        bindings.objectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::StructuredBuffer);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(effectivePassShader));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(rootShader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRestoresIndexedObjectBindingAfterLegacyObjectDraw)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 34u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    const auto indexedMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 0.0f, 0.0f });
    const auto legacyMatrix = NLS::Maths::Matrix4::Translation({ 2.0f, 0.0f, 0.0f });

    NLS::Render::Drawable indexedDrawable;
    indexedDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        indexedMatrix,
        NLS::Maths::Matrix4::Identity,
        5u
    });

    NLS::Render::Drawable legacyDrawable;
    legacyDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        legacyMatrix,
        NLS::Maths::Matrix4::Identity
    });

    NLS::Render::PipelineState pso;
    provider.PrepareDraw(pso, indexedDrawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets firstIndexedBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, indexedDrawable, firstIndexedBindings));
    ASSERT_NE(firstIndexedBindings.objectBindingSet, nullptr);
    ASSERT_EQ(firstIndexedBindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(firstIndexedBindings.objectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::StructuredBuffer);

    provider.PrepareDraw(pso, legacyDrawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets legacyBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, legacyDrawable, legacyBindings));
    ASSERT_NE(legacyBindings.objectBindingSet, nullptr);
    ASSERT_EQ(legacyBindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(legacyBindings.objectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::UniformBuffer);

    provider.PrepareDraw(pso, indexedDrawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets secondIndexedBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, indexedDrawable, secondIndexedBindings));
    EXPECT_TRUE(secondIndexedBindings.usesObjectIndex);
    EXPECT_EQ(secondIndexedBindings.objectConstants.objectIndex, 5u);
    EXPECT_EQ(secondIndexedBindings.objectBindingSet, firstIndexedBindings.objectBindingSet);
    ASSERT_NE(secondIndexedBindings.objectBindingSet, nullptr);
    ASSERT_EQ(secondIndexedBindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(secondIndexedBindings.objectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::StructuredBuffer);

    provider.EndFrame();
    explicitFrameResources.reset();
}
TEST(RendererFrameObjectBindingTests, EngineProviderResolvesSparsePersistentInstanceSlotsThroughIndirection)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 71u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);
    material.SetGPUInstances(3);

    const NLS::Maths::Matrix4 matrices[3] = {
        NLS::Maths::Matrix4::Translation({ 1.0f, 0.0f, 0.0f }),
        NLS::Maths::Matrix4::Translation({ 2.0f, 0.0f, 0.0f }),
        NLS::Maths::Matrix4::Translation({ 3.0f, 0.0f, 0.0f })
    };
    const std::array<uint32_t, 3u> persistentSlots { 7u, 2u, 11u };

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.instanceCount = 3u;
    NLS::Engine::EngineDrawableDescriptor descriptor;
    descriptor.modelMatrix = matrices[0];
    descriptor.objectCount = 3u;
    descriptor.instanceModelMatrices = { matrices[0], matrices[1], matrices[2] };
    descriptor.instanceObjectIndices.assign(persistentSlots.begin(), persistentSlots.end());
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(descriptor));

    provider.BeginFrame(frameDescriptor);

    NLS::Render::PipelineState pso;
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_TRUE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectConstants.objectIndex, 0u);

    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 2u);
    auto objectBuffer = std::dynamic_pointer_cast<TestBuffer>(
        bindings.objectBindingSet->GetDesc().entries[0].buffer);
    ASSERT_NE(objectBuffer, nullptr);
    EXPECT_EQ(objectBuffer->GetDebugName(), "EngineObjectDataBuffer");
    auto indirectionBuffer = std::dynamic_pointer_cast<TestBuffer>(
        bindings.objectBindingSet->GetDesc().entries[1].buffer);
    ASSERT_NE(indirectionBuffer, nullptr);
    EXPECT_EQ(indirectionBuffer->GetDebugName(), "EngineInstanceObjectIndexBuffer");

    std::array<uint32_t, 3u> uploadedSlots {};
    ASSERT_GE(indirectionBuffer->uploadData.size(), sizeof(uploadedSlots));
    std::memcpy(uploadedSlots.data(), indirectionBuffer->uploadData.data(), sizeof(uploadedSlots));
    EXPECT_EQ(uploadedSlots, persistentSlots);
    EXPECT_EQ(indirectionBuffer->updateCalls, 1u);

    // Sparse persistent slots force one dirty-range upload per instance.
    ASSERT_EQ(objectBuffer->updateCalls, 3u);
    for (size_t instanceIndex = 0u; instanceIndex < persistentSlots.size(); ++instanceIndex)
    {
        const auto slotOffset = static_cast<size_t>(persistentSlots[instanceIndex]) * sizeof(NLS::Maths::Matrix4);
        ASSERT_GE(objectBuffer->uploadData.size(), slotOffset + sizeof(NLS::Maths::Matrix4));
        NLS::Maths::Matrix4 capturedMatrix;
        std::memcpy(&capturedMatrix, objectBuffer->uploadData.data() + slotOffset, sizeof(capturedMatrix));
        const auto expectedMatrix = NLS::Maths::Matrix4::Transpose(matrices[instanceIndex]);
        for (size_t element = 0u; element < std::size(capturedMatrix.data); ++element)
            EXPECT_FLOAT_EQ(capturedMatrix.data[element], expectedMatrix.data[element]);
    }

    provider.EndFrame();

    // The persistent slots stay stable across frames and unchanged data is not re-uploaded.
    provider.BeginFrame(frameDescriptor);
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets secondBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, secondBindings));
    EXPECT_EQ(secondBindings.objectConstants.objectIndex, 0u);
    auto secondIndirectionBuffer = std::dynamic_pointer_cast<TestBuffer>(
        secondBindings.objectBindingSet->GetDesc().entries[1].buffer);
    ASSERT_NE(secondIndirectionBuffer, nullptr);
    EXPECT_EQ(secondIndirectionBuffer, indirectionBuffer);
    EXPECT_EQ(secondIndirectionBuffer->updateCalls, 1u);
    EXPECT_EQ(objectBuffer->updateCalls, 3u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderKeepsTransientAndExplicitObjectSlotsDisjointInEitherOrder)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 74u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
        "App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto capture = [&provider](
        NLS::Render::Drawable& drawable,
        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets& bindings)
    {
        NLS::Render::PipelineState pso;
        EXPECT_TRUE(provider.PrepareDraw(pso, drawable));
        EXPECT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
        EXPECT_TRUE(bindings.usesObjectIndex);
        ASSERT_NE(bindings.objectBindingSet, nullptr);
        ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 2u);
    };

    const auto verifyOrder = [&](const bool transientFirst, const float matrixOffset)
    {
        provider.BeginFrame(frameDescriptor);

        const auto transientMatrix = NLS::Maths::Matrix4::Translation({ matrixOffset + 1.0f, 2.0f, 3.0f });
        const auto explicitMatrix = NLS::Maths::Matrix4::Translation({ matrixOffset + 4.0f, 5.0f, 6.0f });

        NLS::Render::Drawable transientDrawable;
        transientDrawable.material = &material;
        transientDrawable.instanceCount = 1u;
        NLS::Engine::EngineDrawableDescriptor transientDescriptor;
        transientDescriptor.modelMatrix = transientMatrix;
        transientDescriptor.objectCount = 1u;
        transientDescriptor.instanceModelMatrices = { transientMatrix };
        transientDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(
            std::move(transientDescriptor));

        NLS::Render::Drawable explicitDrawable;
        explicitDrawable.material = &material;
        explicitDrawable.instanceCount = 1u;
        NLS::Engine::EngineDrawableDescriptor explicitDescriptor;
        explicitDescriptor.modelMatrix = explicitMatrix;
        explicitDescriptor.objectIndex = 0u;
        explicitDescriptor.objectCount = 1u;
        explicitDescriptor.instanceModelMatrices = { explicitMatrix };
        explicitDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(
            std::move(explicitDescriptor));

        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets transientBindings;
        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets explicitBindings;
        if (transientFirst)
        {
            capture(transientDrawable, transientBindings);
            capture(explicitDrawable, explicitBindings);
        }
        else
        {
            capture(explicitDrawable, explicitBindings);
            capture(transientDrawable, transientBindings);
        }

        auto indirectionBuffer = std::dynamic_pointer_cast<TestBuffer>(
            transientBindings.objectBindingSet->GetDesc().entries[1].buffer);
        auto objectBuffer = std::dynamic_pointer_cast<TestBuffer>(
            transientBindings.objectBindingSet->GetDesc().entries[0].buffer);
        ASSERT_NE(indirectionBuffer, nullptr);
        ASSERT_NE(objectBuffer, nullptr);

        const auto readObjectSlot = [&](const auto& bindings)
        {
            const auto byteOffset =
                static_cast<size_t>(bindings.objectConstants.objectIndex) * sizeof(uint32_t);
            EXPECT_GE(indirectionBuffer->uploadData.size(), byteOffset + sizeof(uint32_t));
            uint32_t objectSlot = NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex;
            if (indirectionBuffer->uploadData.size() >= byteOffset + sizeof(uint32_t))
            {
                std::memcpy(
                    &objectSlot,
                    indirectionBuffer->uploadData.data() + byteOffset,
                    sizeof(objectSlot));
            }
            return objectSlot;
        };
        const auto transientSlot = readObjectSlot(transientBindings);
        const auto explicitSlot = readObjectSlot(explicitBindings);
        EXPECT_NE(transientSlot, explicitSlot);

        const auto expectMatrixAtSlot = [&](const uint32_t slot, const NLS::Maths::Matrix4& expected)
        {
            const auto byteOffset = static_cast<size_t>(slot) * sizeof(NLS::Maths::Matrix4);
            ASSERT_GE(objectBuffer->uploadData.size(), byteOffset + sizeof(NLS::Maths::Matrix4));
            NLS::Maths::Matrix4 captured;
            std::memcpy(
                &captured,
                objectBuffer->uploadData.data() + byteOffset,
                sizeof(captured));
            const auto transposedExpected = NLS::Maths::Matrix4::Transpose(expected);
            for (size_t index = 0u; index < std::size(captured.data); ++index)
                EXPECT_FLOAT_EQ(captured.data[index], transposedExpected.data[index]);
        };
        expectMatrixAtSlot(transientSlot, transientMatrix);
        expectMatrixAtSlot(explicitSlot, explicitMatrix);

        NLS::Render::Drawable group;
        group.material = &material;
        group.instanceCount = 2u;
        NLS::Engine::EngineDrawableDescriptor grouped;
        grouped.objectCount = 2u;
        grouped.instanceObjectIndices = {0u, 7u};
        grouped.instanceModelMatrices = {explicitMatrix, transientMatrix};
        group.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(grouped));
        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets groupBindings;
        capture(group, groupBindings);
        indirectionBuffer = std::dynamic_pointer_cast<TestBuffer>(groupBindings.objectBindingSet->GetDesc().entries[1].buffer);
        ASSERT_NE(indirectionBuffer, nullptr);
        EXPECT_EQ(groupBindings.objectConstants.objectIndex, 2u);
        EXPECT_EQ(readObjectSlot(groupBindings), explicitSlot);
        EXPECT_NE(readObjectSlot(groupBindings), transientSlot);

        provider.EndFrame();
    };

    verifyOrder(true, 0.0f);
    ++frameContext.frameIndex;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    verifyOrder(false, 10.0f);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderGrowsIndirectionBufferForLargeSparseInstanceGroups)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 73u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    // kInitialObjectDataBufferCapacity and the indirection ring both start at 256
    // entries, so 300 sparse instances must force both buffers to grow.
    constexpr uint32_t kInstanceCount = 300u;
    NLS::Engine::EngineDrawableDescriptor descriptor;
    descriptor.modelMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 0.0f, 0.0f });
    descriptor.objectCount = kInstanceCount;
    descriptor.instanceModelMatrices.reserve(kInstanceCount);
    descriptor.instanceObjectIndices.reserve(kInstanceCount);
    for (uint32_t index = 0u; index < kInstanceCount; ++index)
    {
        descriptor.instanceModelMatrices.push_back(
            NLS::Maths::Matrix4::Translation({ static_cast<float>(index) * 0.5f, 0.0f, 0.0f }));
        descriptor.instanceObjectIndices.push_back(index * 2u);
    }

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.instanceCount = kInstanceCount;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(descriptor));

    NLS::Render::PipelineState pso;
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_TRUE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectConstants.objectIndex, 0u);

    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 2u);
    auto objectBuffer = std::dynamic_pointer_cast<TestBuffer>(
        bindings.objectBindingSet->GetDesc().entries[0].buffer);
    auto indirectionBuffer = std::dynamic_pointer_cast<TestBuffer>(
        bindings.objectBindingSet->GetDesc().entries[1].buffer);
    ASSERT_NE(objectBuffer, nullptr);
    ASSERT_NE(indirectionBuffer, nullptr);

    // Doubling from 256 covers 300 entries at 512; persistent slots reach 598 at
    // 1024 object-data entries.
    EXPECT_EQ(indirectionBuffer->GetDesc().size, 512u * sizeof(uint32_t));
    EXPECT_EQ(objectBuffer->GetDesc().size, 1024u * sizeof(NLS::Maths::Matrix4));

    std::vector<uint32_t> uploadedSlots(kInstanceCount, 0u);
    ASSERT_GE(indirectionBuffer->uploadData.size(), kInstanceCount * sizeof(uint32_t));
    std::memcpy(uploadedSlots.data(), indirectionBuffer->uploadData.data(), kInstanceCount * sizeof(uint32_t));
    for (uint32_t index = 0u; index < kInstanceCount; ++index)
        EXPECT_EQ(uploadedSlots[index], index * 2u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}
TEST(RendererFrameObjectBindingTests, EngineProviderKeepsDirectSlotPathForShadersWithoutInstanceIndirection)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 72u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = CreateReflectionOnlyObjectDataShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const NLS::Maths::Matrix4 firstMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 2.0f, 3.0f });
    const NLS::Maths::Matrix4 secondMatrix = NLS::Maths::Matrix4::Translation({ 4.0f, 5.0f, 6.0f });

    NLS::Render::Drawable contiguousDrawable;
    contiguousDrawable.material = &material;
    contiguousDrawable.instanceCount = 2u;
    NLS::Engine::EngineDrawableDescriptor contiguousDescriptor;
    contiguousDescriptor.modelMatrix = firstMatrix;
    contiguousDescriptor.objectCount = 2u;
    contiguousDescriptor.instanceModelMatrices = { firstMatrix, secondMatrix };
    contiguousDescriptor.instanceObjectIndices = { 5u, 6u };
    contiguousDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(contiguousDescriptor));

    NLS::Render::PipelineState pso;
    ASSERT_TRUE(provider.PrepareDraw(pso, contiguousDrawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, contiguousDrawable, bindings));
    EXPECT_TRUE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectConstants.objectIndex, 5u);
    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(bindings.objectBindingSet->GetDesc().entries[0].buffer->GetDebugName(), "EngineObjectDataBuffer");

    NLS::Render::Drawable sparseDrawable;
    sparseDrawable.material = &material;
    sparseDrawable.instanceCount = 2u;
    NLS::Engine::EngineDrawableDescriptor sparseDescriptor;
    sparseDescriptor.modelMatrix = firstMatrix;
    sparseDescriptor.objectCount = 2u;
    sparseDescriptor.instanceModelMatrices = { firstMatrix, secondMatrix };
    sparseDescriptor.instanceObjectIndices = { 5u, 9u };
    sparseDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(sparseDescriptor));

    EXPECT_FALSE(provider.PrepareDraw(pso, sparseDrawable));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderKeepsLegacyObjectBindingAfterIndexedObjectDraw)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 51u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    NLS::Render::Drawable legacyDrawable;
    legacyDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity
    });

    NLS::Render::Drawable indexedDrawable;
    indexedDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Translation({ 1.0f, 0.0f, 0.0f }),
        NLS::Maths::Matrix4::Identity,
        5u
    });

    NLS::Render::Drawable descriptorlessLegacyDrawable;
    NLS::Render::PipelineState pso;

    ASSERT_TRUE(provider.PrepareDraw(pso, legacyDrawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets initialLegacyBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, legacyDrawable, initialLegacyBindings));
    ASSERT_NE(initialLegacyBindings.objectBindingSet, nullptr);
    ASSERT_EQ(initialLegacyBindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(initialLegacyBindings.objectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::UniformBuffer);

    ASSERT_TRUE(provider.PrepareDraw(pso, indexedDrawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets indexedBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, indexedDrawable, indexedBindings));
    ASSERT_NE(indexedBindings.objectBindingSet, nullptr);
    ASSERT_EQ(indexedBindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(indexedBindings.objectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::StructuredBuffer);

    ASSERT_TRUE(provider.PrepareDraw(pso, descriptorlessLegacyDrawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets descriptorlessLegacyBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(
        pso,
        descriptorlessLegacyDrawable,
        descriptorlessLegacyBindings));
    EXPECT_EQ(descriptorlessLegacyBindings.objectBindingSet, initialLegacyBindings.objectBindingSet);
    ASSERT_NE(descriptorlessLegacyBindings.objectBindingSet, nullptr);
    ASSERT_EQ(descriptorlessLegacyBindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(descriptorlessLegacyBindings.objectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::UniformBuffer);

    TestCommandBuffer commandBuffer;
    provider.PrepareExplicitDraw(commandBuffer, pso, descriptorlessLegacyDrawable);
    EXPECT_EQ(commandBuffer.lastObjectBindingSet, initialLegacyBindings.objectBindingSet);
    ASSERT_NE(commandBuffer.lastObjectBindingSet, nullptr);
    ASSERT_EQ(commandBuffer.lastObjectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(commandBuffer.lastObjectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::UniformBuffer);

    ASSERT_TRUE(provider.PrepareDraw(pso, indexedDrawable));
    provider.PrepareExplicitDraw(commandBuffer, pso, indexedDrawable);
    EXPECT_EQ(commandBuffer.lastObjectBindingSet, indexedBindings.objectBindingSet);
    ASSERT_NE(commandBuffer.lastObjectBindingSet, nullptr);
    ASSERT_EQ(commandBuffer.lastObjectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(commandBuffer.lastObjectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::StructuredBuffer);

    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderUploadsObjectIndexRangeForInstancedIndexedDraw)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 33u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    const auto firstMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 0.0f, 0.0f });
    const auto secondMatrix = NLS::Maths::Matrix4::Translation({ 2.0f, 0.0f, 0.0f });
    const auto thirdMatrix = NLS::Maths::Matrix4::Translation({ 3.0f, 0.0f, 0.0f });

    NLS::Render::Drawable drawable;
    drawable.instanceCount = 3u;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        firstMatrix,
        NLS::Maths::Matrix4::Identity,
        7u,
        3u,
        { firstMatrix, secondMatrix, thirdMatrix }
    });

    NLS::Render::PipelineState pso;
    provider.PrepareDraw(pso, drawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_TRUE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectConstants.objectIndex, 7u);

    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 1u);
    const auto& objectEntry = bindings.objectBindingSet->GetDesc().entries[0];
    auto objectBuffer = std::dynamic_pointer_cast<TestBuffer>(objectEntry.buffer);
    ASSERT_NE(objectBuffer, nullptr);
    EXPECT_EQ(objectBuffer->updateCalls, 1u);
    EXPECT_EQ(objectBuffer->lastUpdate.destinationOffset, 7u * sizeof(NLS::Maths::Matrix4));
    EXPECT_EQ(objectBuffer->lastUpdate.dataSize, 3u * sizeof(NLS::Maths::Matrix4));
    ASSERT_GE(objectBuffer->uploadData.size(), 10u * sizeof(NLS::Maths::Matrix4));

    NLS::Maths::Matrix4 capturedFirst;
    NLS::Maths::Matrix4 capturedSecond;
    NLS::Maths::Matrix4 capturedThird;
    const auto baseOffset = 7u * sizeof(NLS::Maths::Matrix4);
    std::memcpy(&capturedFirst, objectBuffer->uploadData.data() + baseOffset, sizeof(capturedFirst));
    std::memcpy(&capturedSecond, objectBuffer->uploadData.data() + baseOffset + sizeof(capturedFirst), sizeof(capturedSecond));
    std::memcpy(&capturedThird, objectBuffer->uploadData.data() + baseOffset + sizeof(capturedFirst) + sizeof(capturedSecond), sizeof(capturedThird));

    const auto expectedFirst = NLS::Maths::Matrix4::Transpose(firstMatrix);
    const auto expectedSecond = NLS::Maths::Matrix4::Transpose(secondMatrix);
    const auto expectedThird = NLS::Maths::Matrix4::Transpose(thirdMatrix);
    for (size_t index = 0u; index < std::size(capturedFirst.data); ++index)
    {
        EXPECT_FLOAT_EQ(capturedFirst.data[index], expectedFirst.data[index]);
        EXPECT_FLOAT_EQ(capturedSecond.data[index], expectedSecond.data[index]);
        EXPECT_FLOAT_EQ(capturedThird.data[index], expectedThird.data[index]);
    }

    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderUploadsMaterialOwnedGpuInstanceRangeForIndexedDraw)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 35u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);
    material.SetGPUInstances(3);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 4.0f, 5.0f, 6.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        11u,
        3u,
        { modelMatrix, modelMatrix, modelMatrix }
    });

    NLS::Render::PipelineState pso;
    provider.PrepareDraw(pso, drawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_TRUE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectConstants.objectIndex, 0u);

    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 2u);
    const auto& objectEntry = bindings.objectBindingSet->GetDesc().entries[0];
    EXPECT_EQ(objectEntry.type, NLS::Render::BindingType::StructuredBuffer);
    auto objectBuffer = std::dynamic_pointer_cast<TestBuffer>(objectEntry.buffer);
    ASSERT_NE(objectBuffer, nullptr);
    EXPECT_EQ(objectBuffer->updateCalls, 1u);
    EXPECT_EQ(objectBuffer->lastUpdate.destinationOffset, 11u * sizeof(NLS::Maths::Matrix4));
    EXPECT_EQ(objectBuffer->lastUpdate.dataSize, 3u * sizeof(NLS::Maths::Matrix4));

    const auto& indirectionEntry = bindings.objectBindingSet->GetDesc().entries[1];
    EXPECT_EQ(indirectionEntry.type, NLS::Render::BindingType::StructuredBuffer);
    EXPECT_EQ(indirectionEntry.buffer->GetDebugName(), "EngineInstanceObjectIndexBuffer");
    auto indirectionBuffer = std::dynamic_pointer_cast<TestBuffer>(indirectionEntry.buffer);
    ASSERT_NE(indirectionBuffer, nullptr);
    ASSERT_GE(indirectionBuffer->uploadData.size(), 3u * sizeof(uint32_t));
    std::array<uint32_t, 3u> resolvedObjectSlots {};
    std::memcpy(resolvedObjectSlots.data(), indirectionBuffer->uploadData.data(), sizeof(resolvedObjectSlots));
    EXPECT_EQ(resolvedObjectSlots[0], 11u);
    EXPECT_EQ(resolvedObjectSlots[1], 12u);
    EXPECT_EQ(resolvedObjectSlots[2], 13u);

    NLS::Maths::Matrix4 capturedThird;
    const auto baseOffset = (11u + 2u) * sizeof(NLS::Maths::Matrix4);
    ASSERT_GE(objectBuffer->uploadData.size(), baseOffset + sizeof(capturedThird));
    std::memcpy(&capturedThird, objectBuffer->uploadData.data() + baseOffset, sizeof(capturedThird));
    const auto expectedShaderMatrix = NLS::Maths::Matrix4::Transpose(modelMatrix);
    for (size_t index = 0u; index < std::size(capturedThird.data); ++index)
        EXPECT_FLOAT_EQ(capturedThird.data[index], expectedShaderMatrix.data[index]);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderUsesLegacyObjectConstantsWhenShaderLacksObjectData)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 36u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    std::vector<NLS::Render::ShaderParameterStruct> parameterStructs;
    parameterStructs.push_back(
        NLS::Render::ShaderParameterStructBuilder("LegacyObjectParameters")
            .SetGroup(NLS::Render::ShaderParameterGroupKind::Object)
            .AddUniformBuffer(
                "ObjectConstants",
                0u,
                sizeof(NLS::Maths::Matrix4),
                NLS::Render::ShaderStageMask::Vertex)
            .Build());
    shader->SetParameterStructsForTesting(std::move(parameterStructs));

    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 7.0f, 8.0f, 9.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        13u
    });

    NLS::Render::PipelineState pso;
    provider.PrepareDraw(pso, drawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_FALSE(bindings.usesObjectIndex);

    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 1u);
    const auto& objectEntry = bindings.objectBindingSet->GetDesc().entries[0];
    EXPECT_EQ(objectEntry.type, NLS::Render::BindingType::UniformBuffer);
    ASSERT_NE(objectEntry.buffer, nullptr);
    // A shader without the indexed object-data ABI still gets its constants from
    // the per-frame ring, addressed by the block offset the binding names.
    EXPECT_EQ(objectEntry.buffer->GetDebugName(), "EngineLegacyObjectConstantsRing");
    EXPECT_EQ(objectEntry.bufferOffset % 256u, 0u);
    EXPECT_EQ(objectEntry.bufferRange, sizeof(NLS::Maths::Matrix4));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderReusesLegacyObjectBindingsForReusedFrameSlot)
{
    LegacyObjectBindingFixture fixture;
    std::array<std::shared_ptr<NLS::Render::RHIBindingSet>, 2u> firstBindings;
    for (size_t frame = 0u; frame < 8u; ++frame)
    {
        SCOPED_TRACE(frame);
        fixture.BeginFrame(0u);
        for (size_t draw = 0u; draw < firstBindings.size(); ++draw)
        {
            const auto model = NLS::Maths::Matrix4::Translation({
                static_cast<float>(frame), static_cast<float>(draw), 3.0f
            });
            const auto binding = fixture.Capture(model);
            ASSERT_NE(binding, nullptr);
            ExpectLegacyObjectMatrix(binding, model);
            if (frame == 0u)
                firstBindings[draw] = binding;
            else
                EXPECT_EQ(binding, firstBindings[draw]);
        }
        EXPECT_NE(firstBindings[0], firstBindings[1]);
        EXPECT_NE(firstBindings[0]->GetDesc().entries.front().bufferOffset,
            firstBindings[1]->GetDesc().entries.front().bufferOffset);
        EXPECT_EQ(fixture.ObjectBindingCreationCount(), 2u)
            << "Stable ring blocks must not allocate another descriptor set every frame.";
        const auto descriptorStats = NLS::Render::DriverTestAccess::EnsureFrameContext(
            fixture.driver, 0u).descriptorAllocator->GetStats();
        EXPECT_GE(descriptorStats.persistentUsed, 2u);
        EXPECT_EQ(descriptorStats.transientUsed, 0u);
        fixture.EndFrame();
    }
}

TEST(RendererFrameObjectBindingTests, EngineProviderKeepsLegacyObjectBindingsIsolatedAcrossFrameSlots)
{
    LegacyObjectBindingFixture fixture;
    const auto firstModel = NLS::Maths::Matrix4::Translation({ 2.0f, 3.0f, 5.0f });
    const auto secondModel = NLS::Maths::Matrix4::Translation({ 7.0f, 11.0f, 13.0f });
    fixture.BeginFrame(0u);
    const auto first = fixture.Capture(firstModel);
    ASSERT_NE(first, nullptr);
    fixture.EndFrame();
    fixture.BeginFrame(1u);
    const auto second = fixture.Capture(secondModel);
    ASSERT_NE(second, nullptr);
    EXPECT_NE(first, second);
    EXPECT_NE(first->GetDesc().entries.front().buffer, second->GetDesc().entries.front().buffer);
    ExpectLegacyObjectMatrix(first, firstModel);
    ExpectLegacyObjectMatrix(second, secondModel);
    fixture.EndFrame();

    fixture.BeginFrame(0u);
    const auto updated = fixture.Capture(secondModel);
    ASSERT_NE(updated, nullptr);
    EXPECT_EQ(updated, first);
    ExpectLegacyObjectMatrix(updated, secondModel);
    ExpectLegacyObjectMatrix(second, secondModel);
    EXPECT_EQ(fixture.ObjectBindingCreationCount(), 2u);
    fixture.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRebuildsLegacyObjectBindingsWhenRingGrows)
{
    LegacyObjectBindingFixture fixture;
    const auto originalModel = NLS::Maths::Matrix4::Translation({ 2.0f, 3.0f, 5.0f });
    const auto grownModel = NLS::Maths::Matrix4::Translation({ 7.0f, 11.0f, 13.0f });
    fixture.BeginFrame(0u);
    const auto original = fixture.Capture(originalModel);
    ASSERT_NE(original, nullptr);
    const auto originalBuffer = original->GetDesc().entries.front().buffer;
    const auto blockCapacity = originalBuffer->GetDesc().size / 256u;
    ASSERT_GT(blockCapacity, 0u);
    ASSERT_LT(blockCapacity, 2048u);
    for (size_t block = 1u; block < blockCapacity; ++block)
        ASSERT_NE(fixture.Capture(originalModel), nullptr);
    const auto grown = fixture.Capture(grownModel);
    ASSERT_NE(grown, nullptr);
    EXPECT_NE(grown->GetDesc().entries.front().buffer, originalBuffer);
    ExpectLegacyObjectMatrix(original, originalModel);
    ExpectLegacyObjectMatrix(grown, grownModel);
    const auto creationsAfterGrowth = fixture.ObjectBindingCreationCount();
    fixture.EndFrame();

    fixture.BeginFrame(0u);
    const auto reused = fixture.Capture(originalModel);
    ASSERT_NE(reused, nullptr);
    EXPECT_EQ(reused, grown);
    EXPECT_NE(reused->GetDesc().entries.front().buffer, originalBuffer);
    EXPECT_EQ(fixture.ObjectBindingCreationCount(), creationsAfterGrowth);
    ExpectLegacyObjectMatrix(original, originalModel);
    ExpectLegacyObjectMatrix(reused, originalModel);
    fixture.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EngineProviderInvalidatesLegacyObjectBindingsWhenDeviceChanges)
{
    LegacyObjectBindingFixture fixture;
    const auto originalModel = NLS::Maths::Matrix4::Translation({ 2.0f, 3.0f, 5.0f });
    const auto updatedModel = NLS::Maths::Matrix4::Translation({ 7.0f, 11.0f, 13.0f });
    fixture.BeginFrame(0u);
    const auto original = fixture.Capture(originalModel);
    ASSERT_NE(original, nullptr);
    fixture.EndFrame();
    fixture.device = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(fixture.driver, fixture.device);
    fixture.BeginFrame(0u);
    const auto updated = fixture.Capture(updatedModel);
    ASSERT_NE(updated, nullptr);
    EXPECT_NE(updated, original);
    EXPECT_NE(updated->GetDesc().layout, original->GetDesc().layout);
    EXPECT_NE(updated->GetDesc().entries.front().buffer, original->GetDesc().entries.front().buffer);
    ExpectLegacyObjectMatrix(original, originalModel);
    ExpectLegacyObjectMatrix(updated, updatedModel);
    EXPECT_EQ(fixture.ObjectBindingCreationCount(), 1u);
    fixture.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRejectsIndexedShaderWhenObjectDataRangeCannotBePrepared)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 38u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 3.0f, 4.0f, 5.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.instanceCount = 2u;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        17u,
        2u,
        {}
    });

    NLS::Render::PipelineState pso;
    provider.PrepareDraw(pso, drawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    EXPECT_FALSE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_FALSE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectBindingSet, nullptr);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRejectsIndexedShaderWhenObjectDataRangeExceedsSharedLimit)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 47u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 3.0f, 4.0f, 5.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.instanceCount = (1u << 20u) + 1u;
    std::vector<NLS::Maths::Matrix4> instanceMatrices(2u, modelMatrix);
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        0u,
        (1u << 20u) + 1u,
        std::move(instanceMatrices)
    });

    NLS::Render::PipelineState pso;
    EXPECT_FALSE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    EXPECT_FALSE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_EQ(bindings.objectBindingSet, nullptr);
    EXPECT_TRUE(std::none_of(
        explicitDevice->buffers.begin(),
        explicitDevice->buffers.end(),
        [](const std::shared_ptr<TestBuffer>& buffer)
        {
            return buffer != nullptr && buffer->GetDebugName() == "EngineObjectDataBuffer";
        }));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRejectsInvalidObjectIndexAfterObjectDataSlotIsFull)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

#if defined(NLS_ENABLE_TEST_HOOKS)
    const ScopedObjectDataCountLimitOverride scopedLimit(3u);
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 58u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 3.0f, 4.0f, 5.0f });
    NLS::Render::Drawable fullDrawable;
    fullDrawable.material = &material;
    fullDrawable.instanceCount = 3u;
    fullDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        0u,
        3u,
        { modelMatrix, modelMatrix, modelMatrix }
    });

    NLS::Render::PipelineState pso;
    ASSERT_TRUE(provider.PrepareDraw(pso, fullDrawable));

    NLS::Render::Drawable overflowDrawable;
    overflowDrawable.material = &material;
    overflowDrawable.instanceCount = 1u;
    overflowDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex,
        1u,
        { modelMatrix }
    });

    EXPECT_FALSE(provider.PrepareDraw(pso, overflowDrawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    EXPECT_FALSE(provider.CapturePreparedBindingSets(pso, overflowDrawable, bindings));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to override object-data limits.";
#endif
}

TEST(RendererFrameObjectBindingTests, EngineProviderRejectsIndexedShaderBeforeAllocatingWhenInstanceMatricesAreIncomplete)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 44u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 3.0f, 4.0f, 5.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.instanceCount = 2u;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        17u,
        2u,
        { modelMatrix }
    });

    NLS::Render::PipelineState pso;
    EXPECT_FALSE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    EXPECT_FALSE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_EQ(bindings.objectBindingSet, nullptr);
    EXPECT_TRUE(std::none_of(
        explicitDevice->buffers.begin(),
        explicitDevice->buffers.end(),
        [](const std::shared_ptr<TestBuffer>& buffer)
        {
            return buffer != nullptr && buffer->GetDebugName() == "EngineObjectDataBuffer";
        }));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRejectsIndexedShaderWhenObjectDescriptorIsMissing)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 40u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    NLS::Render::Drawable drawable;
    drawable.material = &material;

    NLS::Render::PipelineState pso;
    EXPECT_FALSE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    EXPECT_FALSE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_FALSE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectBindingSet, nullptr);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderUsesReflectionObjectDataShaderForIndexedDraw)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 48u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = CreateReflectionOnlyObjectDataShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 6.0f, 7.0f, 8.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        33u
    });

    NLS::Render::PipelineState pso;
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_TRUE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectConstants.objectIndex, 33u);
    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(
        bindings.objectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::StructuredBuffer);
    ASSERT_NE(bindings.objectBindingSet->GetDesc().entries[0].buffer, nullptr);
    EXPECT_EQ(bindings.objectBindingSet->GetDesc().entries[0].buffer->GetDebugName(), "EngineObjectDataBuffer");

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderKeepsCaptureStateIsolatedPerFrameSlot)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 2u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 61u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = CreateReflectionOnlyObjectDataShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    NLS::Render::PipelineState pso;
    auto captureInSlot = [&](const size_t slotIndex, const uint32_t objectIndex)
    {
        provider.BindCaptureFrameSlot(slotIndex);

        NLS::Render::Drawable drawable;
        drawable.material = &material;
        drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
            NLS::Maths::Matrix4::Translation({ static_cast<float>(objectIndex), 0.0f, 0.0f }),
            NLS::Maths::Matrix4::Identity,
            objectIndex
        });

        EXPECT_TRUE(provider.PrepareDraw(pso, drawable));
        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
        EXPECT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
        return bindings;
    };

    const auto slotZeroFirst = captureInSlot(0u, 5u);
    EXPECT_EQ(provider.GetBoundCaptureFrameSlotForTesting(), std::optional<size_t>(0u));
    ASSERT_NE(slotZeroFirst.frameBindingSet, nullptr);
    ASSERT_NE(slotZeroFirst.objectBindingSet, nullptr);
    EXPECT_EQ(slotZeroFirst.objectConstants.objectIndex, 5u);

    // A second frame slot captures its own draws without disturbing slot zero.
    const auto slotOne = captureInSlot(1u, 9u);
    EXPECT_EQ(provider.GetBoundCaptureFrameSlotForTesting(), std::optional<size_t>(1u));
    ASSERT_NE(slotOne.frameBindingSet, nullptr);
    EXPECT_EQ(slotOne.objectConstants.objectIndex, 9u);
    EXPECT_NE(slotOne.frameBindingSet, slotZeroFirst.frameBindingSet);

    // Re-capturing slot zero reuses slot zero's own frame binding set: the slot-one
    // capture neither rebuilt nor replaced it, which is the property render-thread
    // capture needs once the two frames overlap.
    const auto slotZeroAgain = captureInSlot(0u, 5u);
    EXPECT_EQ(slotZeroAgain.frameBindingSet, slotZeroFirst.frameBindingSet);
    EXPECT_EQ(slotZeroAgain.objectConstants.objectIndex, 5u);

    // Slot one kept its own captured state as well.
    const auto slotOneAgain = captureInSlot(1u, 9u);
    EXPECT_EQ(slotOneAgain.frameBindingSet, slotOne.frameBindingSet);
    EXPECT_EQ(slotOneAgain.objectConstants.objectIndex, 9u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.UnbindCaptureFrameSlot();
    EXPECT_FALSE(provider.GetBoundCaptureFrameSlotForTesting().has_value());
    provider.EndFrame();
    explicitFrameResources.reset();
}
TEST(RendererFrameObjectBindingTests, EngineProviderKeepsIndexedObjectDataShaderSupportCacheAcrossFrames)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 50u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateReflectionOnlyObjectDataShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity,
        0u
    });

    NLS::Render::PipelineState pso;
    provider.BeginFrame(frameDescriptor);
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    EXPECT_EQ(provider.GetIndexedObjectDataShaderSupportQueryCountForTesting(), 1u);
    provider.EndFrame();

    frameContext.frameIndex = 51u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    provider.BeginFrame(frameDescriptor);
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    EXPECT_EQ(provider.GetIndexedObjectDataShaderSupportQueryCountForTesting(), 0u);
    provider.EndFrame();

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderSkipsUnchangedObjectDataUploadWhenFrameSlotIsReused)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 58u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    NLS::Render::PipelineState pso;

    const auto prepareObject = [&](const NLS::Maths::Matrix4& modelMatrix)
        -> std::shared_ptr<TestBuffer>
    {
        provider.BeginFrame(frameDescriptor);
        NLS::Render::Drawable drawable;
        drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
            modelMatrix,
            NLS::Maths::Matrix4::Identity,
            0u
        });
        EXPECT_TRUE(provider.PrepareDraw(pso, drawable));
        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
        EXPECT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
        provider.EndFrame();
        return std::dynamic_pointer_cast<TestBuffer>(
            bindings.objectBindingSet->GetDesc().entries[0].buffer);
    };

    const auto firstMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 2.0f, 3.0f });
    auto objectBuffer = prepareObject(firstMatrix);
    ASSERT_NE(objectBuffer, nullptr);
    EXPECT_EQ(objectBuffer->updateCalls, 1u);

    auto reusedBuffer = prepareObject(firstMatrix);
    ASSERT_EQ(reusedBuffer, objectBuffer);
    EXPECT_EQ(objectBuffer->updateCalls, 1u);

    const auto changedMatrix = NLS::Maths::Matrix4::Translation({ 4.0f, 5.0f, 6.0f });
    auto changedBuffer = prepareObject(changedMatrix);
    ASSERT_EQ(changedBuffer, objectBuffer);
    EXPECT_EQ(objectBuffer->updateCalls, 2u);

    NLS::Maths::Matrix4 capturedMatrix;
    std::memcpy(&capturedMatrix, objectBuffer->uploadData.data(), sizeof(capturedMatrix));
    const auto expectedMatrix = NLS::Maths::Matrix4::Transpose(changedMatrix);
    for (size_t index = 0u; index < std::size(capturedMatrix.data); ++index)
        EXPECT_FLOAT_EQ(capturedMatrix.data[index], expectedMatrix.data[index]);

    const auto prepareInstances = [&](std::vector<NLS::Maths::Matrix4> modelMatrices)
        -> std::shared_ptr<TestBuffer>
    {
        provider.BeginFrame(frameDescriptor);
        NLS::Render::Drawable drawable;
        drawable.instanceCount = static_cast<uint32_t>(modelMatrices.size());
        NLS::Engine::EngineDrawableDescriptor descriptor;
        descriptor.modelMatrix = modelMatrices.front();
        descriptor.objectIndex = 0u;
        descriptor.objectCount = drawable.instanceCount;
        descriptor.instanceModelMatrices = std::move(modelMatrices);
        drawable.AddDescriptor(std::move(descriptor));
        EXPECT_TRUE(provider.PrepareDraw(pso, drawable));
        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
        EXPECT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
        provider.EndFrame();
        return std::dynamic_pointer_cast<TestBuffer>(
            bindings.objectBindingSet->GetDesc().entries[0].buffer);
    };

    std::vector<NLS::Maths::Matrix4> instanceMatrices {
        NLS::Maths::Matrix4::Translation({ 1.0f, 0.0f, 0.0f }),
        NLS::Maths::Matrix4::Translation({ 2.0f, 0.0f, 0.0f }),
        NLS::Maths::Matrix4::Translation({ 3.0f, 0.0f, 0.0f })
    };
    auto instanceBuffer = prepareInstances(instanceMatrices);
    ASSERT_EQ(instanceBuffer, objectBuffer);
    EXPECT_EQ(objectBuffer->updateCalls, 3u);

    auto reusedInstanceBuffer = prepareInstances(instanceMatrices);
    ASSERT_EQ(reusedInstanceBuffer, objectBuffer);
    EXPECT_EQ(objectBuffer->updateCalls, 3u);

    instanceMatrices[1] = NLS::Maths::Matrix4::Translation({ 8.0f, 0.0f, 0.0f });
    auto changedInstanceBuffer = prepareInstances(instanceMatrices);
    ASSERT_EQ(changedInstanceBuffer, objectBuffer);
    EXPECT_EQ(objectBuffer->updateCalls, 4u);

    NLS::Maths::Matrix4 capturedInstanceMatrix;
    std::memcpy(
        &capturedInstanceMatrix,
        objectBuffer->uploadData.data() + sizeof(NLS::Maths::Matrix4),
        sizeof(capturedInstanceMatrix));
    const auto expectedInstanceMatrix = NLS::Maths::Matrix4::Transpose(instanceMatrices[1]);
    for (size_t index = 0u; index < std::size(capturedInstanceMatrix.data); ++index)
        EXPECT_FLOAT_EQ(capturedInstanceMatrix.data[index], expectedInstanceMatrix.data[index]);

    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRevisionReuseSkipsChangedMatrixUploadInSameFrameSlot)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 59u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    NLS::Render::PipelineState pso;

    renderer.ResetFrameStatistics();
    const auto prepareObject = [&](
        NLS::Engine::EngineDrawableDescriptor descriptor,
        std::vector<NLS::Maths::Matrix4> instanceMatrices = {})
        -> std::shared_ptr<TestBuffer>
    {
        provider.BeginFrame(frameDescriptor);
        NLS::Render::Drawable drawable;
        if (!instanceMatrices.empty())
        {
            drawable.instanceCount = static_cast<uint32_t>(instanceMatrices.size());
            descriptor.instanceModelMatrices = std::move(instanceMatrices);
        }
        drawable.AddDescriptor(std::move(descriptor));
        EXPECT_TRUE(provider.PrepareDraw(pso, drawable));
        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
        EXPECT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
        provider.EndFrame();
        return std::dynamic_pointer_cast<TestBuffer>(
            bindings.objectBindingSet->GetDesc().entries[0].buffer);
    };

    NLS::Engine::EngineDrawableDescriptor trustedDescriptor;
    trustedDescriptor.modelMatrix = NLS::Maths::Matrix4::Identity;
    trustedDescriptor.objectIndex = 12u;
    trustedDescriptor.objectCount = 1u;
    trustedDescriptor.hasTrustedStaticDrawRevision = true;
    trustedDescriptor.stableSceneIdentity = { 42u, 1u, 1u };
    trustedDescriptor.transformRevision = 7u;
    trustedDescriptor.allowsSingleObjectDataReuse = true;

    auto objectBuffer = prepareObject(trustedDescriptor);
    ASSERT_NE(objectBuffer, nullptr);
    ASSERT_EQ(objectBuffer->updateCalls, 1u);
    const auto primeWork = provider.GetObjectDataWorkCountsForTesting();
    EXPECT_EQ(primeWork.validityScanCount, 0u);
    EXPECT_EQ(primeWork.memcmpCount, 0u);
    EXPECT_EQ(primeWork.transposeCount, 1u);
    EXPECT_EQ(primeWork.uploadCount, 1u);

    auto changedBytesSameRevision = trustedDescriptor;
    changedBytesSameRevision.modelMatrix =
        NLS::Maths::Matrix4::Translation({ 9.0f, 8.0f, 7.0f });
    auto reusedBuffer = prepareObject(changedBytesSameRevision);
    ASSERT_EQ(reusedBuffer, objectBuffer);
    EXPECT_EQ(objectBuffer->updateCalls, 1u);
    const auto hitWork = provider.GetObjectDataWorkCountsForTesting();
    EXPECT_EQ(hitWork.validityScanCount, primeWork.validityScanCount);
    EXPECT_EQ(hitWork.memcmpCount, primeWork.memcmpCount);
    EXPECT_EQ(hitWork.transposeCount, primeWork.transposeCount);
    EXPECT_EQ(hitWork.uploadCount, primeWork.uploadCount);

    auto sparseStableDescriptor = trustedDescriptor;
    sparseStableDescriptor.objectIndex = 3u;
    auto sparseBuffer = prepareObject(sparseStableDescriptor);
    ASSERT_EQ(sparseBuffer, objectBuffer);
    EXPECT_EQ(objectBuffer->updateCalls, 2u);

    const auto expectFallbackUpload = [&](
        NLS::Engine::EngineDrawableDescriptor descriptor,
        std::vector<NLS::Maths::Matrix4> instanceMatrices = {})
    {
        const auto before = provider.GetObjectDataWorkCountsForTesting();
        auto buffer = prepareObject(std::move(descriptor), std::move(instanceMatrices));
        ASSERT_NE(buffer, nullptr);
        const auto after = provider.GetObjectDataWorkCountsForTesting();
        EXPECT_EQ(after.transposeCount, before.transposeCount + 1u);
        EXPECT_EQ(after.uploadCount, before.uploadCount + 1u);
    };

    auto changedTransformRevision = trustedDescriptor;
    changedTransformRevision.transformRevision = 8u;
    changedTransformRevision.modelMatrix =
        NLS::Maths::Matrix4::Translation({ 1.0f, 0.0f, 0.0f });
    expectFallbackUpload(changedTransformRevision);

    auto changedObjectIndex = trustedDescriptor;
    changedObjectIndex.objectIndex = 13u;
    changedObjectIndex.modelMatrix =
        NLS::Maths::Matrix4::Translation({ 2.0f, 0.0f, 0.0f });
    expectFallbackUpload(changedObjectIndex);

    auto changedObjectCount = trustedDescriptor;
    changedObjectCount.objectCount = 2u;
    expectFallbackUpload(
        changedObjectCount,
        {
            NLS::Maths::Matrix4::Translation({ 3.0f, 0.0f, 0.0f }),
            NLS::Maths::Matrix4::Translation({ 4.0f, 0.0f, 0.0f })
        });

    auto mergedGroup = trustedDescriptor;
    mergedGroup.groupIdentity = 71u;
    mergedGroup.modelMatrix =
        NLS::Maths::Matrix4::Translation({ 5.0f, 0.0f, 0.0f });
    expectFallbackUpload(mergedGroup);

    auto reuseDisallowed = trustedDescriptor;
    reuseDisallowed.allowsSingleObjectDataReuse = false;
    reuseDisallowed.modelMatrix =
        NLS::Maths::Matrix4::Translation({ 6.0f, 0.0f, 0.0f });
    expectFallbackUpload(reuseDisallowed);

    auto untrusted = trustedDescriptor;
    untrusted.hasTrustedStaticDrawRevision = false;
    untrusted.modelMatrix =
        NLS::Maths::Matrix4::Translation({ 7.0f, 0.0f, 0.0f });
    expectFallbackUpload(untrusted);

    auto untrustedSparse = sparseStableDescriptor;
    untrustedSparse.hasTrustedStaticDrawRevision = false;
    untrustedSparse.allowsSingleObjectDataReuse = false;
    untrustedSparse.modelMatrix =
        NLS::Maths::Matrix4::Translation({ 8.0f, 0.0f, 0.0f });
    expectFallbackUpload(untrustedSparse);
    auto repairedSparseBuffer = prepareObject(sparseStableDescriptor);
    ASSERT_EQ(repairedSparseBuffer, objectBuffer);

    renderer.FinalizeFrameStatistics();
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionReuseHitCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionReuseFallbackCount, 10u);
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionDescriptorFallbackCount, 5u);
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionMetadataUnavailableCount, 2u);
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionMetadataUninitializedCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionMetadataMismatchCount, 2u);
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionMetadataInvalidCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionStableIdentityMismatchCount, 0u);
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionTransformMismatchCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionObjectIndexMismatchCount, 0u);
    EXPECT_EQ(renderer.GetFrameInfo().objectDataRevisionObjectCountMismatchCount, 0u);

    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRevisionMetadataIsSlotLocalAndInvalidatedByStorageChanges)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 2u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto firstDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, firstDevice);
    for (size_t slotIndex = 0u; slotIndex < 2u; ++slotIndex)
    {
        auto& frameContext =
            NLS::Render::DriverTestAccess::EnsureFrameContext(driver, slotIndex);
        frameContext.frameIndex = 70u + slotIndex;
        frameContext.descriptorAllocator =
            NLS::Render::CreateDefaultDescriptorAllocator(32u);
        ASSERT_NE(frameContext.descriptorAllocator, nullptr);
        frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    }
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    NLS::Render::PipelineState pso;

    NLS::Engine::EngineDrawableDescriptor descriptor;
    descriptor.modelMatrix = NLS::Maths::Matrix4::Identity;
    descriptor.objectIndex = 12u;
    descriptor.objectCount = 1u;
    descriptor.hasTrustedStaticDrawRevision = true;
    descriptor.stableSceneIdentity = { 42u, 1u, 1u };
    descriptor.transformRevision = 7u;
    descriptor.allowsSingleObjectDataReuse = true;

    const auto prepareInSlot = [&](
        const size_t slotIndex,
        NLS::Engine::EngineDrawableDescriptor drawDescriptor)
        -> std::shared_ptr<TestBuffer>
    {
        provider.SetActiveObjectDataSlotIndexForTesting(slotIndex);
        provider.BeginFrame(frameDescriptor);
        NLS::Render::Drawable drawable;
        drawable.AddDescriptor(std::move(drawDescriptor));
        EXPECT_TRUE(provider.PrepareDraw(pso, drawable));
        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
        if (!provider.CapturePreparedBindingSets(pso, drawable, bindings))
        {
            ADD_FAILURE() << "Failed to capture prepared bindings for slot " << slotIndex;
            provider.EndFrame();
            return nullptr;
        }
        provider.EndFrame();
        return std::dynamic_pointer_cast<TestBuffer>(
            bindings.objectBindingSet->GetDesc().entries[0].buffer);
    };

    auto slot0Buffer = prepareInSlot(0u, descriptor);
    ASSERT_NE(slot0Buffer, nullptr);
    const auto afterSlot0Prime = provider.GetObjectDataWorkCountsForTesting();

    auto slot1Descriptor = descriptor;
    slot1Descriptor.modelMatrix =
        NLS::Maths::Matrix4::Translation({ 1.0f, 0.0f, 0.0f });
    auto slot1Buffer = prepareInSlot(1u, slot1Descriptor);
    ASSERT_NE(slot1Buffer, nullptr);
    EXPECT_NE(slot1Buffer, slot0Buffer);
    const auto afterSlot1Fallback = provider.GetObjectDataWorkCountsForTesting();
    EXPECT_EQ(afterSlot1Fallback.transposeCount, afterSlot0Prime.transposeCount + 1u);
    EXPECT_EQ(afterSlot1Fallback.uploadCount, afterSlot0Prime.uploadCount + 1u);

    auto slot0ReusedBuffer = prepareInSlot(0u, slot1Descriptor);
    EXPECT_EQ(slot0ReusedBuffer, slot0Buffer);
    const auto afterSlot0Hit = provider.GetObjectDataWorkCountsForTesting();
    EXPECT_EQ(afterSlot0Hit.validityScanCount, afterSlot1Fallback.validityScanCount);
    EXPECT_EQ(afterSlot0Hit.memcmpCount, afterSlot1Fallback.memcmpCount);
    EXPECT_EQ(afterSlot0Hit.transposeCount, afterSlot1Fallback.transposeCount);
    EXPECT_EQ(afterSlot0Hit.uploadCount, afterSlot1Fallback.uploadCount);

    provider.ResetObjectDataSlotForTesting(0u);
    auto resetBuffer = prepareInSlot(0u, descriptor);
    ASSERT_NE(resetBuffer, nullptr);
    EXPECT_NE(resetBuffer, slot0Buffer);
    const auto afterResetFallback = provider.GetObjectDataWorkCountsForTesting();
    EXPECT_EQ(afterResetFallback.transposeCount, afterSlot0Hit.transposeCount + 1u);
    EXPECT_EQ(afterResetFallback.uploadCount, afterSlot0Hit.uploadCount + 1u);

    auto growthDescriptor = descriptor;
    growthDescriptor.stableSceneIdentity = { 43u, 2u, 1u };
    growthDescriptor.transformRevision = 1u;
    growthDescriptor.objectIndex = 300u;
    growthDescriptor.modelMatrix =
        NLS::Maths::Matrix4::Translation({ 2.0f, 0.0f, 0.0f });
    ASSERT_NE(prepareInSlot(0u, growthDescriptor), nullptr);
    const auto afterGrowth = provider.GetObjectDataWorkCountsForTesting();
    const auto hitCountBeforePreservedDraw =
        renderer.GetFrameInfo().objectDataRevisionReuseHitCount;
    const auto fallbackCountBeforePreservedDraw =
        renderer.GetFrameInfo().objectDataRevisionReuseFallbackCount;
    auto preservedBuffer = prepareInSlot(0u, descriptor);
    ASSERT_NE(preservedBuffer, nullptr);
    const auto afterGrowthReuse = provider.GetObjectDataWorkCountsForTesting();
    EXPECT_EQ(afterGrowthReuse.validityScanCount, afterGrowth.validityScanCount);
    EXPECT_EQ(afterGrowthReuse.memcmpCount, afterGrowth.memcmpCount);
    EXPECT_EQ(afterGrowthReuse.transposeCount, afterGrowth.transposeCount);
    EXPECT_EQ(afterGrowthReuse.uploadCount, afterGrowth.uploadCount);
    EXPECT_EQ(
        renderer.GetFrameInfo().objectDataRevisionReuseHitCount,
        hitCountBeforePreservedDraw + 1u);
    EXPECT_EQ(
        renderer.GetFrameInfo().objectDataRevisionReuseFallbackCount,
        fallbackCountBeforePreservedDraw);

    const auto hitCountBeforeRearmedDraw =
        renderer.GetFrameInfo().objectDataRevisionReuseHitCount;
    const auto fallbackCountAfterGrowthComparison =
        renderer.GetFrameInfo().objectDataRevisionReuseFallbackCount;
    auto rearmedBuffer = prepareInSlot(0u, descriptor);
    ASSERT_EQ(rearmedBuffer, preservedBuffer);
    const auto afterRearmedHit = provider.GetObjectDataWorkCountsForTesting();
    EXPECT_EQ(afterRearmedHit.validityScanCount, afterGrowthReuse.validityScanCount);
    EXPECT_EQ(afterRearmedHit.memcmpCount, afterGrowthReuse.memcmpCount);
    EXPECT_EQ(afterRearmedHit.transposeCount, afterGrowthReuse.transposeCount);
    EXPECT_EQ(afterRearmedHit.uploadCount, afterGrowthReuse.uploadCount);
    EXPECT_EQ(
        renderer.GetFrameInfo().objectDataRevisionReuseHitCount,
        hitCountBeforeRearmedDraw + 1u);
    EXPECT_EQ(
        renderer.GetFrameInfo().objectDataRevisionReuseFallbackCount,
        fallbackCountAfterGrowthComparison);

    auto secondDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, secondDevice);
    auto& secondDeviceFrameContext =
        NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    secondDeviceFrameContext.frameIndex = 80u;
    secondDeviceFrameContext.descriptorAllocator =
        NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(secondDeviceFrameContext.descriptorAllocator, nullptr);
    secondDeviceFrameContext.descriptorAllocator->BeginFrame(secondDeviceFrameContext.frameIndex);
    auto deviceChangedBuffer = prepareInSlot(0u, descriptor);
    ASSERT_NE(deviceChangedBuffer, nullptr);
    EXPECT_NE(deviceChangedBuffer, preservedBuffer);
    const auto afterDeviceFallback = provider.GetObjectDataWorkCountsForTesting();
    EXPECT_EQ(afterDeviceFallback.transposeCount, afterGrowthReuse.transposeCount + 1u);
    EXPECT_EQ(afterDeviceFallback.uploadCount, afterGrowthReuse.uploadCount + 1u);

    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, SpatialVisibilityPipelineDrawsKeepRendererAssignedObjectIndices)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 49u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    auto* shader = CreateReflectionOnlyObjectDataShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);
    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        {{0.0f, 0.0f, 0.0f}, 1.0f});

    NLS::Engine::Scene scene;
    auto& object = scene.CreateGameObject("SpatialObjectIndexVisible");
    auto* meshFilter = object.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = object.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshFilter, nullptr);
    ASSERT_NE(meshRenderer, nullptr);
    meshFilter->SetMesh(&mesh);
    meshRenderer->FillWithMaterial(material);
    meshRenderer->SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
    object.GetTransform()->SetWorldPosition({0.0f, 0.0f, -6.0f});

    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 1u);

    NLS::Render::Frustum frustum;
    const auto view = NLS::Maths::Matrix4::CreateView(
        0.0f, 0.0f, 0.0f,
        0.0f, 0.0f, -1.0f,
        0.0f, 1.0f, 0.0f);
    const auto projection = NLS::Maths::Matrix4::CreatePerspective(90.0f, 1.0f, 0.1f, 100.0f);
    frustum.CalculateFrustum(projection * view);

    auto largeSceneSettings = NLS::Engine::LargeSceneSettings::Defaults();
    largeSceneSettings.enableSpatialIndex = true;
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.frustum = &frustum;
    visibilityOptions.cameraPosition = {};
    visibilityOptions.largeSceneSettings = &largeSceneSettings;

    const auto visibleQueues = renderScene.GatherVisibleCommands(
        visibilityOptions,
        NLS::Engine::RenderSceneVisibilityMode::Serial);
    ASSERT_EQ(visibleQueues.opaques.size(), 1u);

    NLS::Engine::EngineDrawableDescriptor descriptor;
    ASSERT_TRUE(visibleQueues.opaques.front().second.TryGetDescriptor(descriptor));
    EXPECT_EQ(descriptor.objectIndex, 0u);
    EXPECT_EQ(descriptor.objectCount, 1u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    NLS::Render::PipelineState pso;
    ASSERT_TRUE(provider.PrepareDraw(pso, visibleQueues.opaques.front().second));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, visibleQueues.opaques.front().second, bindings));
    EXPECT_TRUE(bindings.usesObjectIndex);
    EXPECT_EQ(bindings.objectConstants.objectIndex, 0u);
    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(
        bindings.objectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::StructuredBuffer);
    ASSERT_NE(bindings.objectBindingSet->GetDesc().entries[0].buffer, nullptr);
    EXPECT_EQ(bindings.objectBindingSet->GetDesc().entries[0].buffer->GetDebugName(), "EngineObjectDataBuffer");

    provider.EndFrame();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRebuildsIndexedObjectDataResourcesWhenExplicitDeviceChanges)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto firstDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, firstDevice);

    auto& firstFrameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    firstFrameContext.frameIndex = 49u;
    firstFrameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(firstFrameContext.descriptorAllocator, nullptr);
    firstFrameContext.descriptorAllocator->BeginFrame(firstFrameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateReflectionOnlyObjectDataShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity,
        7u
    });

    NLS::Render::PipelineState pso;
    provider.BeginFrame(frameDescriptor);
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets firstBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, firstBindings));
    ASSERT_NE(firstBindings.objectBindingSet, nullptr);
    EXPECT_GE(firstDevice->bindingLayoutCreateCalls, 1u);
    EXPECT_GE(firstDevice->bindingSetCreateCalls, 1u);
    const auto firstBindingSet = firstBindings.objectBindingSet;
    const auto firstBuffer = firstBindings.objectBindingSet->GetDesc().entries[0].buffer;
    ASSERT_NE(firstBuffer, nullptr);
    provider.EndFrame();

    auto secondDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, secondDevice);
    auto& secondFrameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    secondFrameContext.frameIndex = 50u;
    secondFrameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(secondFrameContext.descriptorAllocator, nullptr);
    secondFrameContext.descriptorAllocator->BeginFrame(secondFrameContext.frameIndex);
    explicitFrameResources.emplace(driver, 0u);

    provider.BeginFrame(frameDescriptor);
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets secondBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, secondBindings));
    provider.EndFrame();

    ASSERT_NE(secondBindings.objectBindingSet, nullptr);
    EXPECT_GE(secondDevice->bindingLayoutCreateCalls, 1u);
    EXPECT_GE(secondDevice->bindingSetCreateCalls, 1u);
    ASSERT_FALSE(secondDevice->buffers.empty());
    EXPECT_NE(secondBindings.objectBindingSet, firstBindingSet);
    EXPECT_NE(secondBindings.objectBindingSet->GetDesc().entries[0].buffer, firstBuffer);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, EngineProviderRebuildsExplicitFrameObjectBindingSetsWhenExplicitDeviceChanges)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    auto firstDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, firstDevice);

    auto& firstFrameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    firstFrameContext.frameIndex = 53u;
    firstFrameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(firstFrameContext.descriptorAllocator, nullptr);
    firstFrameContext.descriptorAllocator->BeginFrame(firstFrameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    NLS::Render::Drawable drawable;
    drawable.AddDescriptor<NLS::Render::DrawableObjectDescriptor>({
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity,
        NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex
    });

    NLS::Render::PipelineState pso;
    provider.BeginFrame(frameDescriptor);
    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets firstBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, firstBindings));
    ASSERT_NE(firstBindings.frameBindingSet, nullptr);
    ASSERT_NE(firstBindings.objectBindingSet, nullptr);
    const auto firstFrameBindingSet = firstBindings.frameBindingSet;
    const auto firstObjectBindingSet = firstBindings.objectBindingSet;
    provider.EndFrame();

    auto secondDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, secondDevice);
    auto& secondFrameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    secondFrameContext.frameIndex = 54u;
    secondFrameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(secondFrameContext.descriptorAllocator, nullptr);
    secondFrameContext.descriptorAllocator->BeginFrame(secondFrameContext.frameIndex);
    explicitFrameResources.emplace(driver, 0u);

    ASSERT_TRUE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets secondBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, secondBindings));
    provider.EndFrame();

    ASSERT_NE(secondBindings.frameBindingSet, nullptr);
    ASSERT_NE(secondBindings.objectBindingSet, nullptr);
    EXPECT_NE(secondBindings.frameBindingSet, firstFrameBindingSet);
    EXPECT_NE(secondBindings.objectBindingSet, firstObjectBindingSet);
    EXPECT_GE(secondDevice->bindingSetCreateCalls, 2u);

    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, ReflectionObjectDataRequiresMatrixStrideForIndexedDraw)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 49u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    auto* shader = CreateReflectionOnlyObjectDataShader();
    ASSERT_NE(shader, nullptr);
    auto reflection = shader->GetReflection();
    ASSERT_EQ(reflection.properties.size(), 1u);
    reflection.properties[0].byteSize = sizeof(uint32_t);
    shader->SetReflectionForTesting(std::move(reflection));

    NLS::Render::Material material;
    material.SetShader(shader);

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity,
        34u
    });

    NLS::Render::PipelineState pso;
    EXPECT_TRUE(provider.PrepareDraw(pso, drawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
    EXPECT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
    EXPECT_FALSE(bindings.usesObjectIndex);
    ASSERT_NE(bindings.objectBindingSet, nullptr);
    ASSERT_EQ(bindings.objectBindingSet->GetDesc().entries.size(), 1u);
    EXPECT_EQ(
        bindings.objectBindingSet->GetDesc().entries[0].type,
        NLS::Render::BindingType::UniformBuffer);
    EXPECT_NE(bindings.objectBindingSet->GetDesc().entries[0].buffer->GetDebugName(), "EngineObjectDataBuffer");

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, ImmediateIndexedShaderDrawIsSkippedWhenObjectDataRangeCannotBePrepared)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 39u;
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    ImmediateObjectIndexRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(
        std::make_unique<NLS::Engine::EngineFrameObjectBindingProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    renderer.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 6.0f, 7.0f, 8.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.instanceCount = 2u;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        23u,
        2u,
        {}
    });

    NLS::Render::PipelineState pso;
    renderer.DrawEntity(pso, drawable);

    EXPECT_EQ(renderer.commandBuffer()->bindGraphicsPipelineCalls, 0u);
    EXPECT_EQ(renderer.commandBuffer()->pushConstantCalls, 0u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    renderer.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EngineProviderKeepsIndexedObjectBuffersIsolatedAcrossFrameSlots)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    const ScopedDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    for (size_t slotIndex = 0u; slotIndex < 2u; ++slotIndex)
    {
        auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, slotIndex);
        frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
        ASSERT_NE(frameContext.descriptorAllocator, nullptr);
        frameContext.descriptorAllocator->BeginFrame(slotIndex + 1u);
    }

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    provider.BeginFrame(frameDescriptor);
    provider.BindCaptureFrameSlot(0u);

    const auto firstMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 2.0f, 3.0f });
    NLS::Render::Drawable firstDrawable;
    firstDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        firstMatrix,
        NLS::Maths::Matrix4::Identity,
        0u
    });

    NLS::Render::PipelineState pso;
    provider.PrepareDraw(pso, firstDrawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets firstBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, firstDrawable, firstBindings));
    ASSERT_TRUE(firstBindings.usesObjectIndex);
    ASSERT_NE(firstBindings.objectBindingSet, nullptr);
    ASSERT_EQ(firstBindings.objectBindingSet->GetDesc().entries.size(), 1u);
    auto firstBuffer = std::dynamic_pointer_cast<TestBuffer>(firstBindings.objectBindingSet->GetDesc().entries[0].buffer);
    ASSERT_NE(firstBuffer, nullptr);
    ASSERT_GE(firstBuffer->uploadData.size(), sizeof(NLS::Maths::Matrix4));

    provider.UnbindCaptureFrameSlot();
    provider.EndFrame();

    provider.BeginFrame(frameDescriptor);
    provider.BindCaptureFrameSlot(1u);

    const auto secondMatrix = NLS::Maths::Matrix4::Translation({ 4.0f, 5.0f, 6.0f });
    NLS::Render::Drawable secondDrawable;
    secondDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        secondMatrix,
        NLS::Maths::Matrix4::Identity,
        0u
    });

    provider.PrepareDraw(pso, secondDrawable);
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets secondBindings;
    ASSERT_TRUE(provider.CapturePreparedBindingSets(pso, secondDrawable, secondBindings));
    ASSERT_TRUE(secondBindings.usesObjectIndex);
    ASSERT_NE(secondBindings.objectBindingSet, nullptr);
    ASSERT_EQ(secondBindings.objectBindingSet->GetDesc().entries.size(), 1u);
    auto secondBuffer = std::dynamic_pointer_cast<TestBuffer>(secondBindings.objectBindingSet->GetDesc().entries[0].buffer);
    ASSERT_NE(secondBuffer, nullptr);

    EXPECT_NE(secondBuffer, firstBuffer);

    NLS::Maths::Matrix4 capturedFirst;
    std::memcpy(&capturedFirst, firstBuffer->uploadData.data(), sizeof(capturedFirst));
    const auto expectedFirst = NLS::Maths::Matrix4::Transpose(firstMatrix);
    for (size_t index = 0u; index < std::size(capturedFirst.data); ++index)
        EXPECT_FLOAT_EQ(capturedFirst.data[index], expectedFirst.data[index]);

    provider.UnbindCaptureFrameSlot();
    provider.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EngineProviderFailsClosedWhenPreparedThreadedSlotsAreBackPressured)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 2u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 40u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    auto& secondFrameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 1u);
    secondFrameContext.frameIndex = 41u;
    secondFrameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(secondFrameContext.descriptorAllocator, nullptr);
    secondFrameContext.descriptorAllocator->BeginFrame(secondFrameContext.frameIndex);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    NLS::Render::PipelineState pso;

    const auto prepareFrame = [&](const NLS::Maths::Matrix4& matrix) -> std::shared_ptr<TestBuffer>
    {
        provider.BeginFrame(frameDescriptor);
        NLS::Render::Drawable drawable;
        drawable.material = &material;
        drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
            matrix,
            NLS::Maths::Matrix4::Identity,
            0u
        });

        if (!provider.PrepareDraw(pso, drawable))
        {
            ADD_FAILURE() << "Expected indexed object data preparation to succeed";
            provider.EndFrame();
            return nullptr;
        }

        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
        if (!provider.CapturePreparedBindingSets(pso, drawable, bindings) ||
            !bindings.usesObjectIndex ||
            bindings.objectBindingSet == nullptr ||
            bindings.objectBindingSet->GetDesc().entries.empty())
        {
            ADD_FAILURE() << "Expected prepared object data binding set";
            provider.EndFrame();
            return nullptr;
        }

        auto buffer = std::dynamic_pointer_cast<TestBuffer>(bindings.objectBindingSet->GetDesc().entries[0].buffer);
        EXPECT_NE(buffer, nullptr);
        return buffer;
    };

    const auto firstMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 2.0f, 3.0f });
    const auto secondMatrix = NLS::Maths::Matrix4::Translation({ 4.0f, 5.0f, 6.0f });
    auto firstBuffer = prepareFrame(firstMatrix);
    ASSERT_NE(firstBuffer, nullptr);

    NLS::Render::RenderFramePacket firstSnapshot;
    firstSnapshot.frameId = 101u;
    NLS::Render::RenderScenePackage firstPackage;
    firstPackage.frameId = firstSnapshot.frameId;
    size_t firstPublishedSlot = 99u;
    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(
        driver,
        firstSnapshot,
        [firstPackage](size_t) { return firstPackage; },
        &firstPublishedSlot));
    provider.EndFrame();
    EXPECT_EQ(firstPublishedSlot, 0u);

    auto secondBuffer = prepareFrame(secondMatrix);
    ASSERT_NE(secondBuffer, nullptr);
    EXPECT_NE(secondBuffer, firstBuffer);

    NLS::Render::RenderFramePacket secondSnapshot;
    secondSnapshot.frameId = 102u;
    NLS::Render::RenderScenePackage secondPackage;
    secondPackage.frameId = secondSnapshot.frameId;
    size_t secondPublishedSlot = 99u;
    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(
        driver,
        secondSnapshot,
        [secondPackage](size_t) { return secondPackage; },
        &secondPublishedSlot));
    provider.EndFrame();
    EXPECT_EQ(secondPublishedSlot, 1u);

    provider.BeginFrame(frameDescriptor);
    const auto thirdMatrix = NLS::Maths::Matrix4::Translation({ 7.0f, 8.0f, 9.0f });
    NLS::Render::Drawable thirdDrawable;
    thirdDrawable.material = &material;
    thirdDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        thirdMatrix,
        NLS::Maths::Matrix4::Identity,
        0u
    });

    EXPECT_FALSE(provider.PrepareDraw(pso, thirdDrawable));
    NLS::Render::FrameObjectBindingProvider::PreparedBindingSets thirdBindings;
    EXPECT_FALSE(provider.CapturePreparedBindingSets(pso, thirdDrawable, thirdBindings));
    provider.EndFrame();

    NLS::Maths::Matrix4 capturedFirst;
    std::memcpy(&capturedFirst, firstBuffer->uploadData.data(), sizeof(capturedFirst));
    const auto expectedFirst = NLS::Maths::Matrix4::Transpose(firstMatrix);
    for (size_t index = 0u; index < std::size(capturedFirst.data); ++index)
        EXPECT_FLOAT_EQ(capturedFirst.data[index], expectedFirst.data[index]);

    const auto objectSetCount = static_cast<size_t>(std::count_if(
        explicitDevice->bindingSetDescs.begin(),
        explicitDevice->bindingSetDescs.end(),
        [](const NLS::Render::RHIBindingSetDesc& desc)
        {
            return desc.debugName == "EngineObjectBindingSet";
        }));
    EXPECT_LE(objectSetCount, 2u);
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, EngineProviderPreparedFrameResourcePreflightFailsWhenThreadedSlotsAreBackPressured)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 2u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    for (size_t slotIndex = 0u; slotIndex < 2u; ++slotIndex)
    {
        auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, slotIndex);
        frameContext.frameIndex = 50u + slotIndex;
        frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
        ASSERT_NE(frameContext.descriptorAllocator, nullptr);
        frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    }

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    const auto publishPreparedFrame = [&](const uint64_t frameId, const size_t expectedSlot)
    {
        NLS::Render::RenderFramePacket snapshot;
        snapshot.frameId = frameId;
        NLS::Render::RenderScenePackage package;
        package.frameId = snapshot.frameId;
        size_t publishedSlot = 99u;
        ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(
            driver,
            snapshot,
            [package](size_t) { return package; },
            &publishedSlot));
        EXPECT_EQ(publishedSlot, expectedSlot);
    };

    provider.BeginFrame(frameDescriptor);
    ASSERT_TRUE(provider.TryReservePreparedFrameResources());
    publishPreparedFrame(301u, 0u);
    provider.EndFrame();

    provider.BeginFrame(frameDescriptor);
    ASSERT_TRUE(provider.TryReservePreparedFrameResources());
    publishPreparedFrame(302u, 1u);
    provider.EndFrame();

    provider.BeginFrame(frameDescriptor);
    EXPECT_FALSE(provider.TryReservePreparedFrameResources());

    auto* shader = CreateReflectionOnlyObjectDataShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity,
        0u
    });

    NLS::Render::PipelineState pso;
    EXPECT_FALSE(provider.PrepareDraw(pso, drawable));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    provider.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EngineProviderWaitsForFrameBudgetWithoutDroppingSlowFrames)
{
    using namespace NLS::Render;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::SetExplicitDevice(driver, std::make_shared<TestExplicitDevice>());
    auto* controller = DriverTestAccess::GetImplForTesting(driver)->frameLatency.get();
    ASSERT_NE(controller, nullptr);
    ASSERT_TRUE(controller->BeginFrame());

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frame;
    frame.renderWidth = 256u;
    frame.renderHeight = 144u;
    frame.camera = &camera;
    provider.BeginFrame(frame);

    auto reservation = std::async(std::launch::async, [&provider]
        { return provider.TryReservePreparedFrameResources(); });
    const auto observationDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (controller->GetStalledFrameCount() == 0u && std::chrono::steady_clock::now() < observationDeadline)
        std::this_thread::yield();
    EXPECT_EQ(controller->GetStalledFrameCount(), 1u);
    EXPECT_EQ(reservation.wait_for(std::chrono::milliseconds(32)), std::future_status::timeout);
    EXPECT_TRUE(controller->CompleteOldestFrame());
    if (reservation.wait_for(std::chrono::seconds(2)) != std::future_status::ready)
        controller->Stop();
    EXPECT_TRUE(reservation.get());
    EXPECT_EQ(controller->GetStallTimeoutCount(), 0u);
    EXPECT_EQ(controller->GetInFlightFrameCount(), 1u);
    EXPECT_TRUE(provider.HasReservedPreparedFrameResources());
    provider.EndFrame();
    EXPECT_EQ(controller->GetInFlightFrameCount(), 0u);
}

TEST(RendererFrameObjectBindingTests, DriverReservationSharesRemainingDeadlineWithDeferredFence)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    auto fence = std::make_shared<TestFence>("RemainingDeadlineFence");
    fence->Reset();
    fence->SetWaitSucceeds(false);
    frameContext.frameFence = fence;

    auto* impl = NLS::Render::DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl->frameResourceSlots, nullptr);
    size_t slotIndex = 99u;
    {
        std::lock_guard retirementLock(impl->frameResourceRetirementMutex);
        auto* slot = impl->frameResourceSlots->AcquireSlot();
        ASSERT_NE(slot, nullptr);
        slotIndex = slot->slotIndex;
        impl->frameResourceSlots->RetireSlot(slotIndex, fence);
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(32);
    const auto reservedSlot =
        NLS::Render::DriverRendererAccess::ReserveReusableFrameContextSlotIndexForPreparedPublication(
            driver,
            deadline);

    EXPECT_FALSE(reservedSlot.has_value());
    EXPECT_GT(fence->GetWaitCount(), 0u);
    EXPECT_GT(fence->GetLastWaitTimeoutNanoseconds(), 0u);
    EXPECT_LE(fence->GetMaxWaitTimeoutNanoseconds(), 1'000'000u);
    EXPECT_GE(std::chrono::steady_clock::now(), deadline);
    EXPECT_FALSE(
        NLS::Render::DriverRendererAccess::GetReservedFrameContextSlotIndex(driver).has_value());
    EXPECT_FALSE(impl->frameResourceSlots->IsSlotAvailable(slotIndex));
    EXPECT_EQ(impl->frameResourceSlots->PeekSlot(slotIndex)->gpuFence, fence);
    fence->SetWaitSucceeds(true);
    EXPECT_TRUE(fence->Wait());
}

TEST(RendererFrameObjectBindingTests, EngineProviderHonorsExpiredPreparedResourceDeadline)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto* impl = NLS::Render::DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl->frameResourceSlots, nullptr);
    size_t occupiedSlot = 99u;
    {
        std::lock_guard retirementLock(impl->frameResourceRetirementMutex);
        auto* slot = impl->frameResourceSlots->AcquireSlot();
        ASSERT_NE(slot, nullptr);
        occupiedSlot = slot->slotIndex;
    }

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    provider.BeginFrame(frameDescriptor);

    const auto callStart = std::chrono::steady_clock::now();
    EXPECT_FALSE(provider.TryReservePreparedFrameResourcesUntil(
        callStart - std::chrono::milliseconds(1)));
    EXPECT_LT(std::chrono::steady_clock::now() - callStart, std::chrono::milliseconds(5));
    EXPECT_FALSE(
        NLS::Render::DriverRendererAccess::GetReservedFrameContextSlotIndex(driver).has_value());
    provider.EndFrame();

    EXPECT_FALSE(impl->frameResourceSlots->IsSlotAvailable(occupiedSlot));
    std::lock_guard retirementLock(impl->frameResourceRetirementMutex);
    impl->frameResourceSlots->RetireSlot(occupiedSlot, nullptr);
}

TEST(RendererFrameObjectBindingTests, EngineProviderCanReleasePreparedFrameReservationAfterPublishFailure)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 70u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    provider.BeginFrame(frameDescriptor);
    ASSERT_TRUE(provider.TryReservePreparedFrameResources());
    EXPECT_EQ(
        NLS::Render::DriverRendererAccess::GetReservedFrameContextSlotIndex(driver),
        std::optional<size_t>(0u));

    provider.ReleaseReservedPreparedFrameResources();
    EXPECT_FALSE(NLS::Render::DriverRendererAccess::GetReservedFrameContextSlotIndex(driver).has_value());

    NLS::Render::RenderFramePacket snapshot;
    snapshot.frameId = 401u;
    NLS::Render::RenderScenePackage package;
    package.frameId = snapshot.frameId;
    size_t publishedSlot = 99u;
    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(
        driver,
        snapshot,
        [package](size_t) { return package; },
        &publishedSlot));
    EXPECT_EQ(publishedSlot, 0u);

    provider.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EngineProviderSelectionReservationGuardDoesNotReleaseExistingGBufferPreflight)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 71u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    provider.BeginFrame(frameDescriptor);
    ASSERT_TRUE(provider.TryReservePreparedFrameResources());
    ASSERT_TRUE(provider.HasReservedPreparedFrameResources());
    EXPECT_EQ(
        NLS::Render::DriverRendererAccess::GetReservedFrameContextSlotIndex(driver),
        std::optional<size_t>(0u));

    const bool hadPreparedFrameReservationBeforeSelection = provider.HasReservedPreparedFrameResources();
    const auto releaseSelectionOwnedReservation = [&provider, hadPreparedFrameReservationBeforeSelection]()
    {
        if (!hadPreparedFrameReservationBeforeSelection && provider.HasReservedPreparedFrameResources())
            provider.ReleaseReservedPreparedFrameResources();
    };
    releaseSelectionOwnedReservation();

    EXPECT_TRUE(provider.HasReservedPreparedFrameResources())
        << "Selection outline fallback paths must not release the GBuffer reservation they did not create.";
    EXPECT_EQ(
        NLS::Render::DriverRendererAccess::GetReservedFrameContextSlotIndex(driver),
        std::optional<size_t>(0u));

    provider.ReleaseReservedPreparedFrameResources();
    EXPECT_FALSE(provider.HasReservedPreparedFrameResources());
    provider.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EngineProviderSelectionReservationGuardReleasesLateSelectionReservation)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 72u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    provider.BeginFrame(frameDescriptor);
    ASSERT_FALSE(provider.HasReservedPreparedFrameResources());
    const bool hadPreparedFrameReservationBeforeSelection = provider.HasReservedPreparedFrameResources();

    ASSERT_TRUE(provider.TryReservePreparedFrameResources());
    ASSERT_TRUE(provider.HasReservedPreparedFrameResources());

    const auto releaseSelectionOwnedReservation = [&provider, hadPreparedFrameReservationBeforeSelection]()
    {
        if (!hadPreparedFrameReservationBeforeSelection && provider.HasReservedPreparedFrameResources())
            provider.ReleaseReservedPreparedFrameResources();
    };
    releaseSelectionOwnedReservation();

    EXPECT_FALSE(provider.HasReservedPreparedFrameResources());
    EXPECT_FALSE(NLS::Render::DriverRendererAccess::GetReservedFrameContextSlotIndex(driver).has_value());
    provider.EndFrame();
}

TEST(RendererFrameObjectBindingTests, EngineProviderReusesPreparedObjectBufferAfterFrameResourceRetires)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 2u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 41u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    auto& secondFrameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 1u);
    secondFrameContext.frameIndex = 42u;
    secondFrameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(secondFrameContext.descriptorAllocator, nullptr);
    secondFrameContext.descriptorAllocator->BeginFrame(secondFrameContext.frameIndex);

    ProviderAwareRenderer renderer(driver);
    NLS::Engine::EngineFrameObjectBindingProvider provider(renderer);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    NLS::Render::PipelineState pso;

    const auto prepareFrame = [&](const NLS::Maths::Matrix4& matrix) -> std::shared_ptr<TestBuffer>
    {
        provider.BeginFrame(frameDescriptor);
        NLS::Render::Drawable drawable;
        drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
            matrix,
            NLS::Maths::Matrix4::Identity,
            0u
        });
        EXPECT_TRUE(provider.PrepareDraw(pso, drawable));
        NLS::Render::FrameObjectBindingProvider::PreparedBindingSets bindings;
        EXPECT_TRUE(provider.CapturePreparedBindingSets(pso, drawable, bindings));
        return std::dynamic_pointer_cast<TestBuffer>(bindings.objectBindingSet->GetDesc().entries[0].buffer);
    };

    const auto firstMatrix = NLS::Maths::Matrix4::Translation({ 1.0f, 2.0f, 3.0f });
    const auto secondMatrix = NLS::Maths::Matrix4::Translation({ 4.0f, 5.0f, 6.0f });
    auto firstBuffer = prepareFrame(firstMatrix);
    ASSERT_NE(firstBuffer, nullptr);

    NLS::Render::RenderFramePacket firstSnapshot;
    firstSnapshot.frameId = 201u;
    NLS::Render::RenderScenePackage firstPackage;
    firstPackage.frameId = firstSnapshot.frameId;
    size_t firstPublishedSlot = 99u;
    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(
        driver,
        firstSnapshot,
        [firstPackage](size_t) { return firstPackage; },
        &firstPublishedSlot));
    provider.EndFrame();
    NLS::Render::DriverTestAccess::DrainThreadedRendering(driver);
    auto* impl = NLS::Render::DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl->frameResourceSlots, nullptr);
    EXPECT_TRUE(impl->frameResourceSlots->IsSlotAvailable(firstPublishedSlot));

    auto secondBuffer = prepareFrame(secondMatrix);
    ASSERT_NE(secondBuffer, nullptr);
    EXPECT_NE(firstBuffer, secondBuffer);

    NLS::Render::RenderFramePacket secondSnapshot;
    secondSnapshot.frameId = 202u;
    NLS::Render::RenderScenePackage secondPackage;
    secondPackage.frameId = secondSnapshot.frameId;
    size_t secondPublishedSlot = 99u;
    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(
        driver,
        secondSnapshot,
        [secondPackage](size_t) { return secondPackage; },
        &secondPublishedSlot));
    provider.EndFrame();
    EXPECT_NE(secondPublishedSlot, firstPublishedSlot);
    EXPECT_FALSE(impl->frameResourceSlots->IsSlotAvailable(secondPublishedSlot));

    const auto thirdMatrix = NLS::Maths::Matrix4::Translation({ 7.0f, 8.0f, 9.0f });
    auto thirdBuffer = prepareFrame(thirdMatrix);
    ASSERT_NE(thirdBuffer, nullptr);
    EXPECT_EQ(thirdBuffer, firstBuffer);
    provider.EndFrame();
}

TEST(RendererFrameObjectBindingTests, ImmediateIndexedDrawPushesReceiveShadowObjectConstantsAfterProviderBindsObjectData)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 37u;
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    ImmediateObjectIndexRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(
        std::make_unique<NLS::Engine::EngineFrameObjectBindingProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    renderer.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 2.0f, 4.0f, 6.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.instanceCount = 1u;
    NLS::Engine::EngineDrawableDescriptor descriptor {
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        21u
    };
    descriptor.objectFlags = NLS::Render::kDrawableObjectFlagReceiveShadows;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(descriptor));

    NLS::Render::PipelineState pso;
    renderer.DrawEntity(pso, drawable);

    EXPECT_EQ(renderer.commandBuffer()->bindGraphicsPipelineCalls, 1u);
    EXPECT_EQ(renderer.commandBuffer()->pushConstantCalls, 1u);
    // Indexed object-data shaders address the per-draw instance indirection table.
    EXPECT_EQ(renderer.commandBuffer()->lastObjectIndexPushConstant, 0u);
    EXPECT_EQ(renderer.commandBuffer()->lastPushConstantSize,
        sizeof(NLS::Render::ObjectDrawConstants));
    EXPECT_TRUE(NLS::Render::HasShaderStage(
        renderer.commandBuffer()->lastPushConstantStageMask,
        NLS::Render::ShaderStageMask::Vertex));
    EXPECT_TRUE(NLS::Render::HasShaderStage(
        renderer.commandBuffer()->lastPushConstantStageMask,
        NLS::Render::ShaderStageMask::Fragment));
    ASSERT_EQ(renderer.commandBuffer()->lastPushConstantBytes.size(),
        sizeof(NLS::Render::ObjectDrawConstants));
    NLS::Render::ObjectDrawConstants capturedConstants;
    std::memcpy(
        &capturedConstants,
        renderer.commandBuffer()->lastPushConstantBytes.data(),
        sizeof(capturedConstants));
    EXPECT_EQ(capturedConstants.objectIndex, 0u);
    EXPECT_EQ(capturedConstants.objectFlags,
        NLS::Render::kDrawableObjectFlagReceiveShadows);
    EXPECT_EQ(capturedConstants.padding0, 0u);
    EXPECT_EQ(capturedConstants.padding1, 0u);
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    renderer.EndFrame();
}

TEST(RendererFrameObjectBindingTests, ImmediateNonIndexedDrawPushesCompleteObjectConstants)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 39u;
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    ImmediateObjectIndexRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(
        std::make_unique<NLS::Engine::EngineFrameObjectBindingProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    renderer.BeginFrame(frameDescriptor);

    auto reflection = MakeFrameConstantOnlyReflection("FrameConstants");
    reflection.constantBuffers.push_back(MakeObjectDrawConstantsReflection(
        sizeof(NLS::Render::ObjectDrawConstants),
        NLS::Render::ShaderStageMask::Fragment));
    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/NonIndexedObjectConstants.hlsl",
        reflection,
        "shader:non-indexed-object-constants");
    ASSERT_NE(shader, nullptr);
    ASSERT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*shader));

    NLS::Render::Material material(shader);
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.instanceCount = 1u;
    NLS::Engine::EngineDrawableDescriptor descriptor {
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity,
        NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex
    };
    descriptor.objectFlags = NLS::Render::kDrawableObjectFlagReceiveShadows;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(descriptor));

    NLS::Render::PipelineState pso;
    renderer.DrawEntity(pso, drawable);

    EXPECT_EQ(renderer.commandBuffer()->bindGraphicsPipelineCalls, 1u);
    EXPECT_EQ(renderer.commandBuffer()->pushConstantCalls, 1u);
    ASSERT_EQ(renderer.commandBuffer()->lastPushConstantBytes.size(),
        sizeof(NLS::Render::ObjectDrawConstants));
    NLS::Render::ObjectDrawConstants capturedConstants;
    std::memcpy(
        &capturedConstants,
        renderer.commandBuffer()->lastPushConstantBytes.data(),
        sizeof(capturedConstants));
    EXPECT_EQ(capturedConstants.objectIndex,
        NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex);
    EXPECT_EQ(capturedConstants.objectFlags,
        NLS::Render::kDrawableObjectFlagReceiveShadows);
    EXPECT_EQ(capturedConstants.padding0, 0u);
    EXPECT_EQ(capturedConstants.padding1, 0u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    renderer.EndFrame();
}

TEST(RendererFrameObjectBindingTests, ImmediateIndexedShaderDrawAssignsObjectIndexWhenMissing)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 41u;
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    ImmediateObjectIndexRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(
        std::make_unique<NLS::Engine::EngineFrameObjectBindingProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    renderer.BeginFrame(frameDescriptor);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material;
    material.SetShader(shader);

    const auto modelMatrix = NLS::Maths::Matrix4::Translation({ 2.0f, 4.0f, 6.0f });
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.instanceCount = 1u;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        modelMatrix,
        NLS::Maths::Matrix4::Identity,
        NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex
    });

    NLS::Render::PipelineState pso;
    renderer.DrawEntity(pso, drawable);

    EXPECT_EQ(renderer.commandBuffer()->bindGraphicsPipelineCalls, 1u);
    EXPECT_EQ(renderer.commandBuffer()->pushConstantCalls, 1u);
    EXPECT_EQ(renderer.commandBuffer()->lastObjectIndexPushConstant, 0u);

    const auto indexedObjectSetCount = static_cast<size_t>(std::count_if(
        explicitDevice->bindingSetDescs.begin(),
        explicitDevice->bindingSetDescs.end(),
        [](const NLS::Render::RHIBindingSetDesc& desc)
        {
            return desc.debugName == "EngineObjectBindingSet" &&
                !desc.entries.empty() &&
                desc.entries[0].type == NLS::Render::BindingType::StructuredBuffer;
        }));
    EXPECT_EQ(indexedObjectSetCount, 1u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    renderer.EndFrame();
}

TEST(RendererFrameObjectBindingTests, PreparedDrawPushesReceiveShadowObjectConstantsBeforeSubmission)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    ObjectIndexSubmitRenderer renderer(*driver);
    NLS::Render::ObjectDrawConstants constants;
    constants.objectIndex = 9u;
    constants.objectFlags = NLS::Render::kDrawableObjectFlagReceiveShadows;
    renderer.SubmitWithObjectConstants(constants);

    EXPECT_EQ(renderer.commandBuffer->pushConstantCalls, 1u);
    EXPECT_EQ(renderer.commandBuffer->lastObjectIndexPushConstant, 9u);
    EXPECT_EQ(renderer.commandBuffer->lastPushConstantSize, sizeof(constants));
    EXPECT_TRUE(NLS::Render::HasShaderStage(
        renderer.commandBuffer->lastPushConstantStageMask,
        NLS::Render::ShaderStageMask::Vertex));
    EXPECT_TRUE(NLS::Render::HasShaderStage(
        renderer.commandBuffer->lastPushConstantStageMask,
        NLS::Render::ShaderStageMask::Fragment));
    ASSERT_EQ(renderer.commandBuffer->lastPushConstantBytes.size(), sizeof(constants));
    NLS::Render::ObjectDrawConstants capturedConstants;
    std::memcpy(&capturedConstants, renderer.commandBuffer->lastPushConstantBytes.data(), sizeof(capturedConstants));
    EXPECT_EQ(capturedConstants.objectIndex, constants.objectIndex);
    EXPECT_EQ(capturedConstants.objectFlags, constants.objectFlags);
    EXPECT_EQ(capturedConstants.padding0, 0u);
    EXPECT_EQ(capturedConstants.padding1, 0u);
}

TEST(RendererFrameObjectBindingTests, PreparedNonIndexedDrawPushesCompleteObjectConstantsBeforeSubmission)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    ObjectIndexSubmitRenderer renderer(*driver);
    NLS::Render::ObjectDrawConstants constants;
    constants.objectIndex = NLS::Render::DrawableObjectDescriptor::kInvalidObjectIndex;
    constants.objectFlags = NLS::Render::kDrawableObjectFlagReceiveShadows;
    renderer.SubmitWithObjectConstants(constants, false);

    EXPECT_EQ(renderer.commandBuffer->pushConstantCalls, 1u);
    EXPECT_EQ(renderer.commandBuffer->lastPushConstantSize, sizeof(constants));
    ASSERT_EQ(renderer.commandBuffer->lastPushConstantBytes.size(), sizeof(constants));
    NLS::Render::ObjectDrawConstants capturedConstants;
    std::memcpy(&capturedConstants, renderer.commandBuffer->lastPushConstantBytes.data(), sizeof(capturedConstants));
    EXPECT_EQ(capturedConstants.objectIndex, constants.objectIndex);
    EXPECT_EQ(capturedConstants.objectFlags, constants.objectFlags);
    EXPECT_EQ(capturedConstants.padding0, 0u);
    EXPECT_EQ(capturedConstants.padding1, 0u);
}

TEST(RendererFrameObjectBindingTests, ExplicitBindingSetCreationRequiresCentralDescriptorAllocator)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    const ScopedDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 23u;
    frameContext.descriptorAllocator.reset();
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    NLS::Render::RHIBindingSetDesc desc;
    desc.debugName = "MainlineBindings";
    desc.entries.resize(2u);
    desc.entries[0].binding = 0u;
    desc.entries[0].type = NLS::Render::BindingType::UniformBuffer;
    desc.entries[1].binding = 1u;
    desc.entries[1].type = NLS::Render::BindingType::Texture;

    auto bindingSet = NLS::Render::DriverRendererAccess::CreateExplicitBindingSet(
        driver,
        desc,
        NLS::Render::DescriptorAllocationLifetime::TransientFrame);
    EXPECT_EQ(bindingSet, nullptr);

    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(16u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    bindingSet = NLS::Render::DriverRendererAccess::CreateExplicitBindingSet(
        driver,
        desc,
        NLS::Render::DescriptorAllocationLifetime::TransientFrame);
    ASSERT_NE(bindingSet, nullptr);

    const auto descriptorStats = frameContext.descriptorAllocator->GetStats();
    EXPECT_EQ(descriptorStats.transientUsed, 2u);

    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, MaterialExplicitBindingSetUsesProvidedDeviceInsteadOfLocatedDriver)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateMaterialSamplerShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();

    const auto& bindingSet = material.GetExplicitBindingSet(explicitDevice);

    ASSERT_NE(bindingSet, nullptr);
    EXPECT_EQ(explicitDevice->bindingLayoutCreateCalls, 1u);
    EXPECT_EQ(explicitDevice->bindingSetCreateCalls, 1u);
    ASSERT_NE(explicitDevice->lastBindingSetDesc.layout, nullptr);
    const auto samplerEntry = std::find_if(
        explicitDevice->lastBindingSetDesc.entries.begin(),
        explicitDevice->lastBindingSetDesc.entries.end(),
        [](const NLS::Render::RHIBindingSetEntry& entry)
        {
            return entry.type == NLS::Render::BindingType::Sampler;
        });
    ASSERT_NE(samplerEntry, explicitDevice->lastBindingSetDesc.entries.end());
    EXPECT_NE(samplerEntry->sampler, nullptr);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialExplicitBindingSetIsReusedUntilMaterialBindingChanges)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateMaterialSamplerShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();

    const auto firstBindingSet = material.GetExplicitBindingSet(explicitDevice);
    const auto firstCreationCount = material.GetExplicitBindingSetCreationCount();
    const auto secondBindingSet = material.GetExplicitBindingSet(explicitDevice);

    ASSERT_NE(firstBindingSet, nullptr);
    EXPECT_EQ(secondBindingSet, firstBindingSet);
    EXPECT_EQ(material.GetExplicitBindingSetCreationCount(), firstCreationCount);
    EXPECT_EQ(explicitDevice->bindingSetCreateCalls, 1u);

    NLS::Render::SamplerDesc samplerOverride;
    samplerOverride.minFilter = NLS::Render::TextureFilter::Nearest;
    material.SetSamplerOverride("u_MaterialSampler", samplerOverride);
    const auto changedBindingSet = material.GetExplicitBindingSet(explicitDevice);

    ASSERT_NE(changedBindingSet, nullptr);
    EXPECT_NE(changedBindingSet, firstBindingSet);
    EXPECT_EQ(material.GetExplicitBindingSetCreationCount(), firstCreationCount + 1u);
    EXPECT_EQ(explicitDevice->bindingSetCreateCalls, 2u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, RepeatedRawMaterialValuesKeepExplicitBindingsUntilTheValueChanges)
{
    LegacyObjectBindingFixture fixture;
    auto* shader = CreateMaterialSamplerShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    material.SetRawParameter("u_FrameColor", NLS::Maths::Vector3(1,2,3));
    const auto first = material.GetExplicitBindingSet(fixture.device);
    ASSERT_NE(first, nullptr);
    const auto creations = material.GetExplicitBindingSetCreationCount();
    for (int frame = 0; frame < 5; ++frame)
    {
        material.SetRawParameter("u_FrameColor", NLS::Maths::Vector3(1,2,3));
        EXPECT_EQ(material.GetExplicitBindingSet(fixture.device), first);
    }
    EXPECT_EQ(material.GetExplicitBindingSetCreationCount(), creations);
    material.SetRawParameter("u_FrameColor", NLS::Maths::Vector3(1,2,4));
    EXPECT_NE(material.GetExplicitBindingSet(fixture.device), first);
    EXPECT_EQ(material.GetExplicitBindingSetCreationCount(), creations + 1);
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialBindingsRetainTheirCapturedResourcesAcrossThreadedResets)
{
    LegacyObjectBindingFixture fixture;
    auto* shader = CreateMaterialSamplerShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    const auto& pipeline = material.GetExplicitPipelineLayout(fixture.device);
    const auto& layout = material.GetExplicitBindingLayout(fixture.device);
    const auto& bindings = material.GetExplicitBindingSet(fixture.device);
    ASSERT_NE(pipeline, nullptr);
    ASSERT_NE(layout, nullptr);
    ASSERT_NE(bindings, nullptr);

    const auto edit = [&]
    {
        material.SetRawParameter("u_FrameColor", NLS::Maths::Vector3(1, 2, 3));
        material.SetShader(nullptr);
    };
    std::thread editor(edit);
    editor.join();

    EXPECT_NE(pipeline, nullptr);
    EXPECT_NE(layout, nullptr);
    EXPECT_NE(bindings, nullptr);
    EXPECT_EQ(material.GetRecordedBindingSet(fixture.device), nullptr);
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialResourceChangesPreserveLayoutsAndRefreshBindings)
{
    LegacyObjectBindingFixture fixture;
    auto* shader = CreateMaterialSamplerShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    const auto firstLayout = material.GetExplicitPipelineLayout(fixture.device);
    const auto bindingLayout = material.GetExplicitBindingLayout(fixture.device);
    const auto firstBinding = material.GetExplicitBindingSet(fixture.device);
    ASSERT_NE(firstLayout, nullptr);
    ASSERT_NE(firstBinding, nullptr);

    NLS::Render::SamplerDesc sampler;
    sampler.minFilter = NLS::Render::TextureFilter::Nearest;
    material.SetSamplerOverride("u_MaterialSampler", sampler);
    EXPECT_EQ(material.GetExplicitPipelineLayout(fixture.device), firstLayout);
    EXPECT_EQ(material.GetExplicitBindingLayout(fixture.device), bindingLayout);
    EXPECT_NE(material.GetExplicitBindingSet(fixture.device), firstBinding);
    material.MarkParametersDirty();
    EXPECT_EQ(material.GetExplicitPipelineLayout(fixture.device), firstLayout);
    EXPECT_EQ(fixture.device->pipelineLayoutCreateCalls, 1u);

    auto otherDevice = std::make_shared<TestExplicitDevice>();
    EXPECT_NE(material.GetExplicitPipelineLayout(otherDevice), firstLayout);
    EXPECT_EQ(otherDevice->pipelineLayoutCreateCalls, 1u);
    EXPECT_EQ(material.GetExplicitPipelineLayout(fixture.device), firstLayout);
    material.RebuildBindingLayout();
    EXPECT_NE(material.GetExplicitPipelineLayout(fixture.device), firstLayout);
    EXPECT_EQ(fixture.device->pipelineLayoutCreateCalls, 2u);
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialSetSamePointerValueDoesNotInvalidateExplicitBindings)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateMaterialTextureShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    int firstTexture = 1;
    int secondTexture = 2;

    material.Set<int*>("u_MaterialTexture", &firstTexture);
    const auto firstBindingRevision = material.GetBindingRevision();

    material.Set<int*>("u_MaterialTexture", &firstTexture);
    EXPECT_EQ(material.GetBindingRevision(), firstBindingRevision);

    material.Set<int*>("u_MaterialTexture", &secondTexture);
    EXPECT_GT(material.GetBindingRevision(), firstBindingRevision);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MeshAndShaderInstanceIdsDistinguishResourceInstances)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);

    auto* firstShader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    auto* secondShader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(firstShader, nullptr);
    ASSERT_NE(secondShader, nullptr);
    EXPECT_NE(firstShader->GetInstanceId(), 0u);
    EXPECT_NE(secondShader->GetInstanceId(), 0u);
    EXPECT_NE(firstShader->GetInstanceId(), secondShader->GetInstanceId());

    NLS::Render::Mesh firstMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);
    NLS::Render::Mesh secondMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);
    EXPECT_NE(firstMesh.GetInstanceId(), 0u);
    EXPECT_NE(secondMesh.GetInstanceId(), 0u);
    EXPECT_NE(firstMesh.GetInstanceId(), secondMesh.GetInstanceId());

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(firstShader));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(secondShader));
}

TEST(RendererFrameObjectBindingTests, MaterialExplicitBindingSetReportsMissingRequiredBindings)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateMaterialStructuredBufferShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();

    const auto& bindingSet = material.GetExplicitBindingSet(explicitDevice);

    ASSERT_NE(bindingSet, nullptr);
    EXPECT_TRUE(explicitDevice->lastBindingSetDesc.entries.empty());
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);
    const auto diagnostic = material.GetLastExplicitBindingDiagnostics().front();
    EXPECT_EQ(diagnostic.severity, NLS::Render::MaterialBindingDiagnosticSeverity::Error);
    EXPECT_EQ(diagnostic.bindingName, "u_MissingStructuredBuffer");
    EXPECT_NE(diagnostic.message.find("missing"), std::string::npos);
    EXPECT_TRUE(material.HasExplicitBindingErrors());

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialExplicitBindingSetReportsConstantBufferValueCopyFailures)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateMaterialConstantBufferShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    material.SetRawParameter("u_TestColor", 1.0f);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();

    const auto& bindingSet = material.GetExplicitBindingSet(explicitDevice);

    ASSERT_NE(bindingSet, nullptr);
    EXPECT_TRUE(explicitDevice->lastBindingSetDesc.entries.empty());
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);
    const auto diagnostic = material.GetLastExplicitBindingDiagnostics().front();
    EXPECT_EQ(diagnostic.severity, NLS::Render::MaterialBindingDiagnosticSeverity::Error);
    EXPECT_EQ(diagnostic.bindingName, "MaterialConstants");
    EXPECT_NE(diagnostic.message.find("u_TestColor"), std::string::npos);
    EXPECT_TRUE(material.HasExplicitBindingErrors());

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialExplicitBindingSetReportsNullSamplerDescriptor)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateMaterialSamplerShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->failSamplerCreation = true;

    const auto& bindingSet = material.GetExplicitBindingSet(explicitDevice);

    ASSERT_NE(bindingSet, nullptr);
    EXPECT_TRUE(explicitDevice->lastBindingSetDesc.entries.empty());
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);
    const auto diagnostic = material.GetLastExplicitBindingDiagnostics().front();
    EXPECT_EQ(diagnostic.severity, NLS::Render::MaterialBindingDiagnosticSeverity::Error);
    EXPECT_EQ(diagnostic.bindingName, "u_MaterialSampler");
    EXPECT_NE(diagnostic.message.find("sampler"), std::string::npos);
    EXPECT_TRUE(material.HasExplicitBindingErrors());

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialExplicitBindingSetReportsShaderReflectionValidationErrors)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateConflictingMaterialBindingShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();

    const auto& bindingSet = material.GetExplicitBindingSet(explicitDevice);

    EXPECT_EQ(bindingSet, nullptr);
    EXPECT_EQ(explicitDevice->bindingLayoutCreateCalls, 0u);
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);
    const auto diagnostic = material.GetLastExplicitBindingDiagnostics().front();
    EXPECT_EQ(diagnostic.severity, NLS::Render::MaterialBindingDiagnosticSeverity::Error);
    EXPECT_NE(diagnostic.message.find("conflict"), std::string::npos);
    EXPECT_TRUE(material.HasExplicitBindingErrors());

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialExplicitBindingLayoutValidationDiagnosticsDoNotAccumulate)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateConflictingMaterialBindingShader();
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();

    EXPECT_EQ(material.GetExplicitBindingLayout(explicitDevice), nullptr);
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);
    EXPECT_EQ(material.GetExplicitBindingLayout(explicitDevice), nullptr);
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, EngineGraphicsShadersExposeRendererOwnedParameterStructs)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    const std::vector<std::string> shaderPaths = {
        "App/Assets/Engine/Shaders/Standard.hlsl",
        "App/Assets/Engine/Shaders/Lambert.hlsl",
        "App/Assets/Engine/Shaders/StandardPBR.hlsl",
        "App/Assets/Engine/Shaders/DeferredLighting.hlsl"
    };

    for (const auto& shaderPath : shaderPaths)
    {
        auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(shaderPath);
        ASSERT_NE(shader, nullptr) << shaderPath;
        ASSERT_TRUE(shader->HasParameterStructs()) << shaderPath;

        const auto parameterStructs = shader->GetParameterStructs();
        ASSERT_EQ(parameterStructs.size(), 4u) << shaderPath;
        EXPECT_EQ(parameterStructs[0].groupKind, NLS::Render::ShaderParameterGroupKind::Frame);
        EXPECT_EQ(parameterStructs[1].groupKind, NLS::Render::ShaderParameterGroupKind::Material);
        EXPECT_EQ(parameterStructs[2].groupKind, NLS::Render::ShaderParameterGroupKind::Object);
        EXPECT_EQ(parameterStructs[3].groupKind, NLS::Render::ShaderParameterGroupKind::Pass);
        EXPECT_FALSE(parameterStructs[1].members.empty()) << shaderPath;
        EXPECT_FALSE(parameterStructs[3].members.empty()) << shaderPath;

        EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    }
}

TEST(RendererFrameObjectBindingTests, MaterialPipelineLayoutUsesRendererOwnedShaderParameterStructs)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    ASSERT_TRUE(shader->HasParameterStructs());

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();

    const auto& materialLayout = material.GetExplicitBindingLayout(explicitDevice);
    ASSERT_NE(materialLayout, nullptr);
    ASSERT_EQ(materialLayout->GetDesc().entries.size(), 7u);
    EXPECT_EQ(materialLayout->GetDesc().entries[0].name, "MaterialConstants");
    EXPECT_EQ(materialLayout->GetDesc().entries[1].name, "u_DiffuseMap");
    EXPECT_EQ(materialLayout->GetDesc().entries[6].name, "u_LinearWrapSampler");

    const auto& pipelineLayout = material.GetExplicitPipelineLayout(explicitDevice);
    ASSERT_NE(pipelineLayout, nullptr);
    ASSERT_EQ(explicitDevice->lastPipelineLayoutDesc.bindingLayouts.size(), 4u);
    EXPECT_EQ(explicitDevice->lastPipelineLayoutDesc.bindingLayouts[0]->GetDesc().entries[0].name, "FrameConstants");
    EXPECT_EQ(explicitDevice->lastPipelineLayoutDesc.bindingLayouts[1]->GetDesc().entries[0].name, "MaterialConstants");
    EXPECT_EQ(explicitDevice->lastPipelineLayoutDesc.bindingLayouts[2]->GetDesc().entries[0].name, "ObjectData");
    EXPECT_EQ(
        explicitDevice->lastPipelineLayoutDesc.bindingLayouts[2]->GetDesc().entries[0].type,
        NLS::Render::BindingType::StructuredBuffer);
    ASSERT_EQ(explicitDevice->lastPipelineLayoutDesc.pushConstants.size(), 1u);
    EXPECT_EQ(explicitDevice->lastPipelineLayoutDesc.pushConstants[0].shaderRegister, 1u);
    EXPECT_EQ(
        explicitDevice->lastPipelineLayoutDesc.pushConstants[0].registerSpace,
        NLS::Render::BindingPointMap::kObjectBindingSpace);
    ASSERT_EQ(explicitDevice->lastPipelineLayoutDesc.bindingLayouts[3]->GetDesc().entries.size(), 4u);
    EXPECT_EQ(explicitDevice->lastPipelineLayoutDesc.bindingLayouts[3]->GetDesc().entries[0].name, "ForwardLightData");
    EXPECT_EQ(explicitDevice->lastPipelineLayoutDesc.bindingLayouts[3]->GetDesc().entries[0].type, NLS::Render::BindingType::UniformBuffer);
    EXPECT_EQ(explicitDevice->lastPipelineLayoutDesc.bindingLayouts[3]->GetDesc().entries[0].binding, 0u);
    EXPECT_EQ(explicitDevice->lastPipelineLayoutDesc.bindingLayouts[3]->GetDesc().entries[0].registerSpace, NLS::Render::BindingPointMap::kPassBindingSpace);
    EXPECT_EQ(explicitDevice->lastPipelineLayoutDesc.bindingLayouts[3]->GetDesc().entries[1].name, "u_ForwardLocalLightBuffer");

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, SelectionOutlineMaskPipelineLayoutSkipsRendererOwnedObjectIndexConstants)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/SelectionOutlineMask.hlsl",
        MakeIndexedObjectDataReflection(),
        "shader:selection-outline-mask");
    ASSERT_NE(shader, nullptr);
    ASSERT_TRUE(NLS::Render::ShaderSupportsIndexedObjectData(*shader));
    const auto validation = NLS::Render::ValidateIndexedObjectDataShader(*shader);
    EXPECT_EQ(validation.status, NLS::Render::IndexedObjectDataShaderStatus::Compatible);
    EXPECT_TRUE(validation.diagnostic.empty());

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::DX12);

    const auto& pipelineLayout = material.GetExplicitPipelineLayout(explicitDevice);
    ASSERT_NE(pipelineLayout, nullptr);
    ASSERT_EQ(explicitDevice->lastPipelineLayoutDesc.pushConstants.size(), 1u);
    EXPECT_EQ(explicitDevice->lastPipelineLayoutDesc.pushConstants[0].shaderRegister, 1u);
    EXPECT_EQ(
        explicitDevice->lastPipelineLayoutDesc.pushConstants[0].registerSpace,
        NLS::Render::BindingPointMap::kObjectBindingSpace);

    const auto& bindingLayouts = explicitDevice->lastPipelineLayoutDesc.bindingLayouts;
    auto objectLayout = std::find_if(
        bindingLayouts.begin(),
        bindingLayouts.end(),
        [](const std::shared_ptr<NLS::Render::RHIBindingLayout>& layout)
        {
            return layout != nullptr &&
                std::any_of(
                    layout->GetDesc().entries.begin(),
                    layout->GetDesc().entries.end(),
                    [](const NLS::Render::RHIBindingLayoutEntry& entry)
                    {
                        return entry.registerSpace == NLS::Render::BindingPointMap::kObjectBindingSpace;
                    });
        });
    ASSERT_NE(objectLayout, bindingLayouts.end());

    const auto& entries = (*objectLayout)->GetDesc().entries;
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].name, "ObjectData");
    EXPECT_EQ(entries[0].type, NLS::Render::BindingType::StructuredBuffer);
    EXPECT_EQ(entries[0].binding, 0u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, LegacyFourByteObjectConstantsAreNotIndexedCompatible)
{
    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/LegacyIndexed.hlsl",
        MakeIndexedObjectDataReflection(true, sizeof(uint32_t)),
        "shader:legacy-indexed");
    ASSERT_NE(shader, nullptr);

    const auto validation = NLS::Render::ValidateIndexedObjectDataShader(*shader);
    EXPECT_EQ(validation.status, NLS::Render::IndexedObjectDataShaderStatus::Incompatible);
    EXPECT_FALSE(validation.diagnostic.empty());
    EXPECT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*shader));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MissingObjectConstantsAreNotIndexedCompatible)
{
    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/MissingIndexedConstants.hlsl",
        MakeIndexedObjectDataReflection(false),
        "shader:missing-indexed-constants");
    ASSERT_NE(shader, nullptr);

    const auto validation = NLS::Render::ValidateIndexedObjectDataShader(*shader);
    EXPECT_EQ(validation.status, NLS::Render::IndexedObjectDataShaderStatus::Incompatible);
    EXPECT_FALSE(validation.diagnostic.empty());
    EXPECT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*shader));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, WrongObjectConstantStageAndBindingAreNotIndexedCompatible)
{
    auto wrongStageReflection = MakeIndexedObjectDataReflection(
        true,
        sizeof(NLS::Render::ObjectDrawConstants),
        NLS::Render::ShaderStageMask::Fragment);
    auto* wrongStageShader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/WrongIndexedStage.hlsl",
        wrongStageReflection,
        "shader:wrong-indexed-stage");
    ASSERT_NE(wrongStageShader, nullptr);
    EXPECT_EQ(
        NLS::Render::ValidateIndexedObjectDataShader(*wrongStageShader).status,
        NLS::Render::IndexedObjectDataShaderStatus::Incompatible);
    EXPECT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*wrongStageShader));

    auto wrongBindingReflection = MakeIndexedObjectDataReflection();
    wrongBindingReflection.constantBuffers.front().bindingIndex = 2u;
    auto* wrongBindingShader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/WrongIndexedBinding.hlsl",
        wrongBindingReflection,
        "shader:wrong-indexed-binding");
    ASSERT_NE(wrongBindingShader, nullptr);
    EXPECT_EQ(
        NLS::Render::ValidateIndexedObjectDataShader(*wrongBindingShader).status,
        NLS::Render::IndexedObjectDataShaderStatus::Incompatible);
    EXPECT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*wrongBindingShader));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(wrongStageShader));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(wrongBindingShader));
}

TEST(RendererFrameObjectBindingTests, ObjectConstantMembersMustMatchTheExactIndexedAbi)
{
    const auto expectIncompatible = [](NLS::Render::ShaderReflection reflection, const std::string& caseName)
    {
        SCOPED_TRACE(caseName);
        auto* shader = CreateReflectionOnlyImportedShader(
            "Tests/Synthetic/InvalidIndexedMembers.hlsl",
            reflection,
            "shader:invalid-indexed-members-" + caseName);
        ASSERT_NE(shader, nullptr);
        EXPECT_EQ(
            NLS::Render::ValidateIndexedObjectDataShader(*shader).status,
            NLS::Render::IndexedObjectDataShaderStatus::Incompatible);
        EXPECT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*shader));
        EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    };

    auto wrongSpace = MakeIndexedObjectDataReflection();
    wrongSpace.constantBuffers.front().bindingSpace = NLS::Render::BindingPointMap::kMaterialBindingSpace;
    expectIncompatible(std::move(wrongSpace), "wrong-space");

    auto emptyMembers = MakeIndexedObjectDataReflection();
    emptyMembers.constantBuffers.front().members.clear();
    expectIncompatible(std::move(emptyMembers), "empty-members");

    auto wrongName = MakeIndexedObjectDataReflection();
    wrongName.constantBuffers.front().members[1].name = "u_UnexpectedFlags";
    expectIncompatible(std::move(wrongName), "wrong-name");

    auto wrongOrder = MakeIndexedObjectDataReflection();
    std::swap(wrongOrder.constantBuffers.front().members[0], wrongOrder.constantBuffers.front().members[1]);
    expectIncompatible(std::move(wrongOrder), "wrong-order");

    auto wrongType = MakeIndexedObjectDataReflection();
    wrongType.constantBuffers.front().members[0].type = NLS::Render::UniformType::UNIFORM_FLOAT;
    expectIncompatible(std::move(wrongType), "wrong-type");

    auto wrongOffset = MakeIndexedObjectDataReflection();
    wrongOffset.constantBuffers.front().members[2].byteOffset = 12u;
    expectIncompatible(std::move(wrongOffset), "wrong-offset");
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(RendererFrameObjectBindingTests, MaterialNegativeCachesIncompatibleIndexedShaderPerDeviceAndGeneration)
{
    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/NegativeCachedIndexedMaterial.hlsl",
        MakeIndexedObjectDataReflection(true, sizeof(uint32_t)),
        "shader:negative-cached-indexed-material");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material material(shader);
    auto firstDevice = std::make_shared<TestExplicitDevice>();
    auto secondDevice = std::make_shared<TestExplicitDevice>();
    auto* otherShader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/OtherNegativeCachedIndexedMaterial.hlsl",
        MakeIndexedObjectDataReflection(true, sizeof(uint32_t)),
        "shader:other-negative-cached-indexed-material");
    ASSERT_NE(otherShader, nullptr);
    ASSERT_NE(shader->GetInstanceId(), otherShader->GetInstanceId());

    EXPECT_EQ(material.GetExplicitPipelineLayout(firstDevice), nullptr);
    EXPECT_EQ(material.GetExplicitPipelineLayout(firstDevice), nullptr);
    EXPECT_EQ(firstDevice->pipelineLayoutCreateCalls, 0u);
    EXPECT_EQ(material.GetIndexedObjectDataShaderValidationCountForTesting(), 1u);
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);
    EXPECT_EQ(material.GetLastExplicitBindingDiagnostics().front().bindingName, "ObjectIndexConstants");

    material.MarkParametersDirty();
    EXPECT_EQ(material.GetExplicitPipelineLayout(firstDevice), nullptr);
    EXPECT_EQ(material.GetIndexedObjectDataShaderValidationCountForTesting(), 1u);
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);
    EXPECT_EQ(material.GetLastExplicitBindingDiagnostics().front().bindingName, "ObjectIndexConstants");

    EXPECT_EQ(material.GetExplicitBindingSet(firstDevice), nullptr);
    EXPECT_EQ(material.GetExplicitPipelineLayout(firstDevice), nullptr);
    EXPECT_EQ(material.GetIndexedObjectDataShaderValidationCountForTesting(), 1u);
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);
    EXPECT_EQ(material.GetLastExplicitBindingDiagnostics().front().bindingName, "ObjectIndexConstants");

    EXPECT_EQ(material.GetExplicitPipelineLayout(firstDevice, otherShader), nullptr);
    EXPECT_EQ(firstDevice->pipelineLayoutCreateCalls, 0u);
    EXPECT_EQ(material.GetIndexedObjectDataShaderValidationCountForTesting(), 2u);
    EXPECT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 2u);
    EXPECT_EQ(
        material.GetExplicitBindingDiagnosticCountForTesting(shader->GetInstanceId(), shader->GetGeneration()),
        1u);
    EXPECT_EQ(
        material.GetExplicitBindingDiagnosticCountForTesting(otherShader->GetInstanceId(), otherShader->GetGeneration()),
        1u);

    EXPECT_EQ(material.GetExplicitPipelineLayout(secondDevice), nullptr);
    EXPECT_EQ(secondDevice->pipelineLayoutCreateCalls, 0u);
    EXPECT_EQ(material.GetIndexedObjectDataShaderValidationCountForTesting(), 3u);
    EXPECT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 2u);

    const auto malformedGeneration = shader->GetGeneration();
    shader->SetReflectionForTesting(MakeIndexedObjectDataReflection());
    EXPECT_GT(shader->GetGeneration(), malformedGeneration);
    EXPECT_NE(material.GetExplicitPipelineLayout(firstDevice), nullptr);
    EXPECT_EQ(firstDevice->pipelineLayoutCreateCalls, 1u);
    EXPECT_EQ(material.GetIndexedObjectDataShaderValidationCountForTesting(), 4u);
    EXPECT_TRUE(material.GetLastExplicitBindingDiagnostics().empty());

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(otherShader));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, EffectivePassReloadPrunesItsOldGenerationCachesAndDiagnostic)
{
    auto* forward = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/EffectiveReload.shader",
        MakeMaterialColorReflection("_Color"),
        "shader:EffectiveReload/Forward#0");
    auto* depth = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/EffectiveReload.shader",
        MakeIndexedObjectDataMaterialReflection("u_MaterialSampler", sizeof(uint32_t)),
        "shader:EffectiveReload/DepthOnly#1");
    ASSERT_NE(forward, nullptr);
    ASSERT_NE(depth, nullptr);

    NLS::Render::Material material(forward);
    auto device = std::make_shared<TestExplicitDevice>();
    const auto oldGeneration = depth->GetGeneration();

    EXPECT_NE(material.GetExplicitBindingLayout(device, depth), nullptr);
    EXPECT_NE(material.GetExplicitBindingSet(device, depth), nullptr);
    EXPECT_EQ(material.GetExplicitPipelineLayout(device, depth), nullptr);
    EXPECT_EQ(device->pipelineLayoutCreateCalls, 0u);
    EXPECT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);

    const auto oldCounts = material.GetExplicitShaderCacheEntryCountsForTesting(
        depth->GetInstanceId(),
        oldGeneration);
    EXPECT_EQ(oldCounts.bindingLayouts, 1u);
    EXPECT_EQ(oldCounts.bindingSets, 1u);
    EXPECT_EQ(oldCounts.pipelineLayouts, 1u);
    EXPECT_EQ(material.GetExplicitBindingDiagnosticCountForTesting(depth->GetInstanceId(), oldGeneration), 1u);

    depth->SetReflectionForTesting(MakeIndexedObjectDataMaterialReflection(
        "u_MaterialSampler",
        sizeof(NLS::Render::ObjectDrawConstants)));
    ASSERT_GT(depth->GetGeneration(), oldGeneration);
    const auto currentGeneration = depth->GetGeneration();

    EXPECT_NE(material.GetExplicitPipelineLayout(device, depth), nullptr);
    EXPECT_EQ(device->pipelineLayoutCreateCalls, 1u);
    EXPECT_FALSE(material.HasExplicitBindingErrors());
    EXPECT_TRUE(material.GetLastExplicitBindingDiagnostics().empty());

    const auto prunedCounts = material.GetExplicitShaderCacheEntryCountsForTesting(
        depth->GetInstanceId(),
        oldGeneration);
    EXPECT_EQ(prunedCounts.bindingLayouts, 0u);
    EXPECT_EQ(prunedCounts.bindingSets, 0u);
    EXPECT_EQ(prunedCounts.pipelineLayouts, 0u);
    EXPECT_EQ(material.GetExplicitBindingDiagnosticCountForTesting(depth->GetInstanceId(), oldGeneration), 0u);

    const auto currentCounts = material.GetExplicitShaderCacheEntryCountsForTesting(
        depth->GetInstanceId(),
        currentGeneration);
    EXPECT_EQ(currentCounts.bindingLayouts, 0u);
    EXPECT_EQ(currentCounts.bindingSets, 0u);
    EXPECT_EQ(currentCounts.pipelineLayouts, 1u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(depth));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(forward));
}

TEST(RendererFrameObjectBindingTests, EffectivePassReloadPreservesAnotherMalformedPassDiagnostic)
{
    auto* forward = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/MultiMalformed.shader",
        MakeMaterialColorReflection("_Color"),
        "shader:MultiMalformed/Forward#0");
    auto* depth = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/MultiMalformed.shader",
        MakeIndexedObjectDataMaterialReflection("u_MaterialSampler", sizeof(uint32_t)),
        "shader:MultiMalformed/DepthOnly#1");
    auto* shadow = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/MultiMalformed.shader",
        MakeIndexedObjectDataMaterialReflection("u_MaterialSampler", sizeof(uint32_t)),
        "shader:MultiMalformed/ShadowCaster#2");
    ASSERT_NE(forward, nullptr);
    ASSERT_NE(depth, nullptr);
    ASSERT_NE(shadow, nullptr);

    NLS::Render::Material material(forward);
    auto device = std::make_shared<TestExplicitDevice>();
    const auto depthOldGeneration = depth->GetGeneration();
    const auto shadowGeneration = shadow->GetGeneration();

    EXPECT_NE(material.GetExplicitBindingLayout(device, depth), nullptr);
    EXPECT_NE(material.GetExplicitBindingSet(device, depth), nullptr);
    EXPECT_EQ(material.GetExplicitPipelineLayout(device, depth), nullptr);
    EXPECT_NE(material.GetExplicitBindingLayout(device, shadow), nullptr);
    EXPECT_NE(material.GetExplicitBindingSet(device, shadow), nullptr);
    EXPECT_EQ(material.GetExplicitPipelineLayout(device, shadow), nullptr);
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 2u);
    EXPECT_EQ(material.GetExplicitBindingDiagnosticCountForTesting(depth->GetInstanceId(), depthOldGeneration), 1u);
    EXPECT_EQ(material.GetExplicitBindingDiagnosticCountForTesting(shadow->GetInstanceId(), shadowGeneration), 1u);
    const auto shadowCountsBeforeReload = material.GetExplicitShaderCacheEntryCountsForTesting(
        shadow->GetInstanceId(),
        shadowGeneration);
    EXPECT_EQ(shadowCountsBeforeReload.bindingLayouts, 1u);
    EXPECT_EQ(shadowCountsBeforeReload.bindingSets, 1u);
    EXPECT_EQ(shadowCountsBeforeReload.pipelineLayouts, 1u);

    depth->SetReflectionForTesting(MakeIndexedObjectDataMaterialReflection(
        "u_MaterialSampler",
        sizeof(NLS::Render::ObjectDrawConstants)));
    EXPECT_NE(material.GetExplicitPipelineLayout(device, depth), nullptr);

    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);
    EXPECT_EQ(material.GetExplicitBindingDiagnosticCountForTesting(depth->GetInstanceId(), depthOldGeneration), 0u);
    EXPECT_EQ(material.GetExplicitBindingDiagnosticCountForTesting(shadow->GetInstanceId(), shadowGeneration), 1u);
    EXPECT_TRUE(material.HasExplicitBindingErrors());
    const auto shadowCountsAfterReload = material.GetExplicitShaderCacheEntryCountsForTesting(
        shadow->GetInstanceId(),
        shadowGeneration);
    EXPECT_EQ(shadowCountsAfterReload.bindingLayouts, 1u);
    EXPECT_EQ(shadowCountsAfterReload.bindingSets, 1u);
    EXPECT_EQ(shadowCountsAfterReload.pipelineLayouts, 1u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shadow));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(depth));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(forward));
}

TEST(RendererFrameObjectBindingTests, EffectivePassReloadPrunesOldGenerationAcrossDevices)
{
    auto* forward = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/MultiDeviceReload.shader",
        MakeMaterialColorReflection("_Color"),
        "shader:MultiDeviceReload/Forward#0");
    auto* depth = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/MultiDeviceReload.shader",
        MakeIndexedObjectDataMaterialReflection("u_MaterialSampler", sizeof(uint32_t)),
        "shader:MultiDeviceReload/DepthOnly#1");
    ASSERT_NE(forward, nullptr);
    ASSERT_NE(depth, nullptr);

    NLS::Render::Material material(forward);
    auto firstDevice = std::make_shared<TestExplicitDevice>();
    auto secondDevice = std::make_shared<TestExplicitDevice>();
    const auto oldGeneration = depth->GetGeneration();

    for (const auto& device : { firstDevice, secondDevice })
    {
        EXPECT_NE(material.GetExplicitBindingLayout(device, depth), nullptr);
        EXPECT_NE(material.GetExplicitBindingSet(device, depth), nullptr);
        EXPECT_EQ(material.GetExplicitPipelineLayout(device, depth), nullptr);
    }
    const auto oldCounts = material.GetExplicitShaderCacheEntryCountsForTesting(
        depth->GetInstanceId(),
        oldGeneration);
    EXPECT_EQ(oldCounts.bindingLayouts, 2u);
    EXPECT_EQ(oldCounts.bindingSets, 2u);
    EXPECT_EQ(oldCounts.pipelineLayouts, 2u);

    depth->SetReflectionForTesting(MakeIndexedObjectDataMaterialReflection(
        "u_MaterialSampler",
        sizeof(NLS::Render::ObjectDrawConstants)));
    const auto currentGeneration = depth->GetGeneration();

    const auto firstPipeline = material.GetExplicitPipelineLayout(firstDevice, depth);
    ASSERT_NE(firstPipeline, nullptr);
    const auto prunedCounts = material.GetExplicitShaderCacheEntryCountsForTesting(
        depth->GetInstanceId(),
        oldGeneration);
    EXPECT_EQ(prunedCounts.bindingLayouts, 0u);
    EXPECT_EQ(prunedCounts.bindingSets, 0u);
    EXPECT_EQ(prunedCounts.pipelineLayouts, 0u);

    EXPECT_NE(material.GetExplicitBindingLayout(secondDevice, depth), nullptr);
    EXPECT_NE(material.GetExplicitBindingSet(secondDevice, depth), nullptr);
    const auto secondPipeline = material.GetExplicitPipelineLayout(secondDevice, depth);
    ASSERT_NE(secondPipeline, nullptr);
    EXPECT_NE(firstPipeline, secondPipeline);
    EXPECT_EQ(firstDevice->pipelineLayoutCreateCalls, 1u);
    EXPECT_EQ(secondDevice->pipelineLayoutCreateCalls, 1u);

    const auto currentCounts = material.GetExplicitShaderCacheEntryCountsForTesting(
        depth->GetInstanceId(),
        currentGeneration);
    EXPECT_EQ(currentCounts.bindingLayouts, 1u);
    EXPECT_EQ(currentCounts.bindingSets, 1u);
    EXPECT_EQ(currentCounts.pipelineLayouts, 2u);
    EXPECT_TRUE(material.GetLastExplicitBindingDiagnostics().empty());

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(depth));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(forward));
}
#endif

TEST(RendererFrameObjectBindingTests, MaterialPipelineLayoutRejectsLegacyIndexedObjectConstantsWithDiagnostic)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/LegacyIndexedMaterial.hlsl",
        MakeIndexedObjectDataReflection(true, sizeof(uint32_t)),
        "shader:legacy-indexed-material");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::DX12);

    const auto& pipelineLayout = material.GetExplicitPipelineLayout(explicitDevice);
    EXPECT_EQ(pipelineLayout, nullptr);
    EXPECT_EQ(explicitDevice->pipelineLayoutCreateCalls, 0u);
    EXPECT_TRUE(material.HasExplicitBindingErrors());
    const auto& diagnostics = material.GetLastExplicitBindingDiagnostics();
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.back().message.find("ObjectIndexConstants"), std::string::npos);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, SelectionOutlineCompositeShaderDoesNotRequireIndexedObjectData)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/SelectionOutlineComposite.hlsl",
        MakeFrameConstantOnlyReflection("FrameConstants"),
        "shader:selection-outline-composite");
    ASSERT_NE(shader, nullptr);
    const auto validation = NLS::Render::ValidateIndexedObjectDataShader(*shader);
    EXPECT_EQ(validation.status, NLS::Render::IndexedObjectDataShaderStatus::NotIndexed);
    EXPECT_TRUE(validation.diagnostic.empty());
    EXPECT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*shader));

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::DX12);

    const auto& pipelineLayout = material.GetExplicitPipelineLayout(explicitDevice);
    ASSERT_NE(pipelineLayout, nullptr);

    const auto& bindingLayouts = explicitDevice->lastPipelineLayoutDesc.bindingLayouts;
    const auto objectLayout = std::find_if(
        bindingLayouts.begin(),
        bindingLayouts.end(),
        [](const std::shared_ptr<NLS::Render::RHIBindingLayout>& layout)
        {
            return layout != nullptr &&
                std::any_of(
                    layout->GetDesc().entries.begin(),
                    layout->GetDesc().entries.end(),
                    [](const NLS::Render::RHIBindingLayoutEntry& entry)
                    {
                        return entry.registerSpace == NLS::Render::BindingPointMap::kObjectBindingSpace &&
                            entry.name == "ObjectData";
                    });
        });
    EXPECT_EQ(objectLayout, bindingLayouts.end());
    EXPECT_TRUE(explicitDevice->lastPipelineLayoutDesc.pushConstants.empty());

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialRequiresPassDescriptorSetWhenParameterStructDefinesPassBindings)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::ShaderReflection reflectionWithoutPassBindings;
    shader->SetReflectionForTesting(std::move(reflectionWithoutPassBindings));
    std::vector<NLS::Render::ShaderParameterStruct> parameterStructs;
    parameterStructs.push_back(
        NLS::Render::ShaderParameterStructBuilder("MaterialOnlyParameters")
            .SetGroup(NLS::Render::ShaderParameterGroupKind::Material)
            .AddUniformBuffer(
                "MaterialConstants",
                0u,
                sizeof(NLS::Maths::Vector4),
                NLS::Render::ShaderStageMask::Fragment)
            .Build());
    parameterStructs.push_back(
        NLS::Render::ShaderParameterStructBuilder("PassOnlyParameters")
            .SetGroup(NLS::Render::ShaderParameterGroupKind::Pass)
            .AddStructuredBuffer(
                "ForwardLightData",
                0u,
                NLS::Render::ShaderStageMask::Fragment)
            .Build());
    shader->SetParameterStructsForTesting(std::move(parameterStructs));

    NLS::Render::Material material(shader);

    EXPECT_TRUE(material.RequiresPassDescriptorSet());

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialExplicitBindingLayoutUsesEffectiveShaderPassReflection)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* forward = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/Multi.shader",
        MakeMaterialColorReflection("_ForwardColor"),
        "shader:Multi/Forward#0");
    auto* depth = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/Multi.shader",
        MakeMaterialColorReflection("_DepthColor"),
        "shader:Multi/DepthOnly#1");
    ASSERT_NE(forward, nullptr);
    ASSERT_NE(depth, nullptr);
    forward->SetImportedShaderLabPassForTesting(
        "Assets/Shaders/Multi.shader",
        "shader:Multi/Forward#0",
        "Forward",
        {});
    depth->SetImportedShaderLabPassForTesting(
        "Assets/Shaders/Multi.shader",
        "shader:Multi/DepthOnly#1",
        "DepthOnly",
        {});

    NLS::Render::Material material(forward);
    material.SetShaderLabSourcePath("Assets/Shaders/Multi.shader");
    material.RegisterShaderLabPassShader(forward);
    material.RegisterShaderLabPassShader(depth);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();

    const auto& forwardLayout = material.GetExplicitBindingLayout(explicitDevice, forward);
    ASSERT_NE(forwardLayout, nullptr);
    ASSERT_FALSE(forwardLayout->GetDesc().entries.empty());
    EXPECT_EQ(forwardLayout->GetDesc().entries.front().name, "_ForwardColorConstants");

    const auto& depthLayout = material.GetExplicitBindingLayout(explicitDevice, depth);
    ASSERT_NE(depthLayout, nullptr);
    ASSERT_FALSE(depthLayout->GetDesc().entries.empty());
    EXPECT_EQ(depthLayout->GetDesc().entries.front().name, "_DepthColorConstants")
        << "Material binding layout must be rebuilt from the LightMode-selected pass shader.";

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(forward));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(depth));
}

TEST(RendererFrameObjectBindingTests, MaterialPassDescriptorSetQueryUsesEffectiveShaderPassReflection)
{
    auto* forward = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/Multi.shader",
        MakeMaterialColorReflection("_ForwardColor"),
        "shader:Multi/Forward#0");
    auto* depth = CreateReflectionOnlyImportedShader(
        "Assets/Shaders/Multi.shader",
        MakePassConstantOnlyReflection("DepthPassConstants"),
        "shader:Multi/DepthOnly#1");
    ASSERT_NE(forward, nullptr);
    ASSERT_NE(depth, nullptr);

    NLS::Render::Material material(forward);

    EXPECT_FALSE(material.RequiresPassDescriptorSet(forward));
    EXPECT_TRUE(material.RequiresPassDescriptorSet(depth));
    EXPECT_TRUE(material.RequiresPassDescriptorSet(depth));

    depth->SetReflectionForTesting(MakeMaterialColorReflection("_DepthColor"));
    EXPECT_FALSE(material.RequiresPassDescriptorSet(depth));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(forward));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(depth));
}

TEST(RendererFrameObjectBindingTests, MaterialClearsShaderLabPassReferencesWhenShaderIsUnregistered)
{
    auto* forward = NLS::Render::Shader::CreateForTesting("Library/Artifacts/12/forwardhash");
    auto* depth = NLS::Render::Shader::CreateForTesting("Library/Artifacts/34/depthhash");
    ASSERT_NE(forward, nullptr);
    ASSERT_NE(depth, nullptr);

    forward->SetImportedShaderLabPassForTesting(
        "Assets/Shaders/Multi.shader",
        "shader:Multi/Forward#0",
        "Forward",
        {});
    depth->SetImportedShaderLabPassForTesting(
        "Assets/Shaders/Multi.shader",
        "shader:Multi/DepthOnly#1",
        "DepthOnly",
        {});

    NLS::Render::Material material(forward);
    material.SetShaderLabSourcePath("Assets/Shaders/Multi.shader");
    material.RegisterShaderLabPassShader(forward);
    material.RegisterShaderLabPassShader(depth);
    ASSERT_EQ(material.ResolveShaderForLightMode("DepthOnly"), depth);

    material.ClearShaderReferences(depth);

    EXPECT_EQ(material.ResolveShaderForLightMode("DepthOnly"), nullptr);
    EXPECT_EQ(material.ResolveShaderForLightMode("Forward"), forward);

    NLS::Render::Shader::DestroyForTesting(forward);
    NLS::Render::Shader::DestroyForTesting(depth);
}

TEST(RendererFrameObjectBindingTests, MaterialPipelineLayoutSupportsIndexedObjectDataOnVulkan)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/VulkanIndexedObjectData.hlsl",
        MakeIndexedObjectDataReflection(),
        "shader:vulkan-indexed-object-data");
    ASSERT_NE(shader, nullptr);
    ASSERT_TRUE(NLS::Render::ShaderSupportsIndexedObjectData(*shader));

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::Vulkan);

    const auto& pipelineLayout = material.GetExplicitPipelineLayout(explicitDevice);
    ASSERT_NE(pipelineLayout, nullptr);
    EXPECT_EQ(explicitDevice->pipelineLayoutCreateCalls, 1u);
    ASSERT_EQ(explicitDevice->lastPipelineLayoutDesc.pushConstants.size(), 1u);
    const auto& objectConstantRange = explicitDevice->lastPipelineLayoutDesc.pushConstants.front();
    EXPECT_EQ(objectConstantRange.size, sizeof(NLS::Render::ObjectDrawConstants));
    EXPECT_TRUE(NLS::Render::HasShaderStage(
        objectConstantRange.stageMask,
        NLS::Render::ShaderStageMask::Vertex));
    EXPECT_TRUE(NLS::Render::HasShaderStage(
        objectConstantRange.stageMask,
        NLS::Render::ShaderStageMask::Fragment));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialPipelineLayoutUsesShadowObjectConstantsOnSupportedBackend)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
        "App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    ASSERT_TRUE(shader->HasParameterStructs());

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::DX12);

    const auto& pipelineLayout = material.GetExplicitPipelineLayout(explicitDevice);
    ASSERT_NE(pipelineLayout, nullptr);
    ASSERT_EQ(explicitDevice->lastPipelineLayoutDesc.pushConstants.size(), 1u);
    const auto& objectConstantRange = explicitDevice->lastPipelineLayoutDesc.pushConstants.front();
    EXPECT_EQ(objectConstantRange.size, sizeof(NLS::Render::ObjectDrawConstants));
    EXPECT_TRUE(NLS::Render::HasShaderStage(
        objectConstantRange.stageMask,
        NLS::Render::ShaderStageMask::Vertex));
    EXPECT_TRUE(NLS::Render::HasShaderStage(
        objectConstantRange.stageMask,
        NLS::Render::ShaderStageMask::Fragment));

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialPipelineLayoutUsesObjectConstantsWithoutIndexedObjectDataOnDx12)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto reflection = MakeFrameConstantOnlyReflection("FrameConstants");
    reflection.constantBuffers.push_back(MakeObjectDrawConstantsReflection(
        sizeof(NLS::Render::ObjectDrawConstants),
        NLS::Render::ShaderStageMask::Fragment));
    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/NonIndexedObjectConstants.hlsl",
        reflection,
        "shader:non-indexed-object-constants-layout");
    ASSERT_NE(shader, nullptr);
    EXPECT_EQ(
        NLS::Render::ValidateObjectDrawConstants(*shader).status,
        NLS::Render::ObjectDrawConstantsStatus::Compatible);
    EXPECT_EQ(
        NLS::Render::ValidateIndexedObjectDataShader(*shader).status,
        NLS::Render::IndexedObjectDataShaderStatus::NotIndexed);
    EXPECT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*shader));

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::DX12);

    const auto& pipelineLayout = material.GetExplicitPipelineLayout(explicitDevice);
    ASSERT_NE(pipelineLayout, nullptr);
    ASSERT_EQ(explicitDevice->lastPipelineLayoutDesc.pushConstants.size(), 1u);
    const auto& objectConstantRange = explicitDevice->lastPipelineLayoutDesc.pushConstants.front();
    EXPECT_EQ(objectConstantRange.shaderRegister, 1u);
    EXPECT_EQ(objectConstantRange.registerSpace,
        NLS::Render::BindingPointMap::kObjectBindingSpace);
    EXPECT_EQ(objectConstantRange.size, sizeof(NLS::Render::ObjectDrawConstants));
    EXPECT_EQ(objectConstantRange.stageMask,
        NLS::Render::ShaderStageMask::Vertex |
            NLS::Render::ShaderStageMask::Fragment);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialPipelineLayoutPreservesLegacyObjectIndexConstantsAsDescriptorOnDx12)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto reflection = MakeFrameConstantOnlyReflection("FrameConstants");
    reflection.constantBuffers.push_back(MakeObjectDrawConstantsReflection(
        sizeof(uint32_t),
        NLS::Render::ShaderStageMask::Vertex));
    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/LegacyObjectIndexConstants.hlsl",
        reflection,
        "shader:legacy-object-index-constants-layout");
    ASSERT_NE(shader, nullptr);
    EXPECT_EQ(
        NLS::Render::ValidateObjectDrawConstants(*shader).status,
        NLS::Render::ObjectDrawConstantsStatus::Absent);
    EXPECT_EQ(
        NLS::Render::ValidateIndexedObjectDataShader(*shader).status,
        NLS::Render::IndexedObjectDataShaderStatus::NotIndexed);

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::DX12);

    const auto& pipelineLayout = material.GetExplicitPipelineLayout(explicitDevice);
    ASSERT_NE(pipelineLayout, nullptr);
    EXPECT_TRUE(explicitDevice->lastPipelineLayoutDesc.pushConstants.empty());

    const auto& bindingLayouts = explicitDevice->lastPipelineLayoutDesc.bindingLayouts;
    const auto objectLayout = std::find_if(
        bindingLayouts.begin(),
        bindingLayouts.end(),
        [](const std::shared_ptr<NLS::Render::RHIBindingLayout>& layout)
        {
            return layout != nullptr &&
                std::any_of(
                    layout->GetDesc().entries.begin(),
                    layout->GetDesc().entries.end(),
                    [](const NLS::Render::RHIBindingLayoutEntry& entry)
                    {
                        return entry.name == "ObjectIndexConstants";
                    });
        });
    ASSERT_NE(objectLayout, bindingLayouts.end());
    const auto& objectEntries = (*objectLayout)->GetDesc().entries;
    ASSERT_EQ(objectEntries.size(), 1u);
    EXPECT_EQ(objectEntries[0].name, "ObjectIndexConstants");
    EXPECT_EQ(objectEntries[0].type, NLS::Render::BindingType::UniformBuffer);
    EXPECT_EQ(objectEntries[0].binding, 1u);
    EXPECT_EQ(objectEntries[0].registerSpace,
        NLS::Render::BindingPointMap::kObjectBindingSpace);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialPipelineLayoutRejectsWrongBindingObjectIndexConstantsOnDx12)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto reflection = MakeFrameConstantOnlyReflection("FrameConstants");
    auto objectConstants = MakeObjectDrawConstantsReflection();
    objectConstants.bindingIndex = 2u;
    reflection.constantBuffers.push_back(std::move(objectConstants));
    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/WrongBindingObjectIndexConstants.hlsl",
        reflection,
        "shader:wrong-binding-object-index-constants-layout");
    ASSERT_NE(shader, nullptr);

    const auto validation = NLS::Render::ValidateObjectDrawConstants(*shader);
    EXPECT_EQ(validation.status, NLS::Render::ObjectDrawConstantsStatus::Incompatible);
    EXPECT_NE(validation.diagnostic.find("ObjectIndexConstants"), std::string::npos);

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::DX12);

    EXPECT_EQ(material.GetExplicitPipelineLayout(explicitDevice), nullptr);
    EXPECT_EQ(explicitDevice->pipelineLayoutCreateCalls, 0u);
    EXPECT_TRUE(material.HasExplicitBindingErrors());
    const auto& diagnostics = material.GetLastExplicitBindingDiagnostics();
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.back().message.find("ObjectIndexConstants"), std::string::npos);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, MaterialPipelineLayoutRejectsMixedLegacyAndRendererObjectIndexConstantsOnDx12)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto reflection = MakeFrameConstantOnlyReflection("FrameConstants");
    reflection.constantBuffers.push_back(MakeObjectDrawConstantsReflection());
    reflection.constantBuffers.push_back(MakeObjectDrawConstantsReflection(sizeof(uint32_t)));
    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/DuplicateObjectIndexConstants.hlsl",
        reflection,
        "shader:duplicate-object-index-constants-layout");
    ASSERT_NE(shader, nullptr);

    const auto validation = NLS::Render::ValidateObjectDrawConstants(*shader);
    EXPECT_EQ(validation.status, NLS::Render::ObjectDrawConstantsStatus::Incompatible);
    EXPECT_NE(validation.diagnostic.find("more than once"), std::string::npos);

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::DX12);

    EXPECT_EQ(material.GetExplicitPipelineLayout(explicitDevice), nullptr);
    EXPECT_EQ(explicitDevice->pipelineLayoutCreateCalls, 0u);
    EXPECT_TRUE(material.HasExplicitBindingErrors());
    const auto& diagnostics = material.GetLastExplicitBindingDiagnostics();
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.back().message.find("more than once"), std::string::npos);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, SharedEditorUnlitShaderKeepsLegacyObjectConstantsForBackendCompatibility)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/Unlit.hlsl",
        MakeFrameConstantOnlyReflection("FrameConstants"),
        "shader:shared-editor-unlit");
    ASSERT_NE(shader, nullptr);
    EXPECT_FALSE(NLS::Render::ShaderSupportsIndexedObjectData(*shader));

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::Vulkan);

    const auto& pipelineLayout = material.GetExplicitPipelineLayout(explicitDevice);
    EXPECT_NE(pipelineLayout, nullptr);
    EXPECT_TRUE(explicitDevice->lastPipelineLayoutDesc.pushConstants.empty());

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, DeferredLightingPipelineLayoutSkipsEmptyFrameAndObjectDescriptorSets)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/DeferredLighting.hlsl");
    ASSERT_NE(shader, nullptr);
    ASSERT_TRUE(shader->HasParameterStructs());

    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    explicitDevice->SetNativeBackendType(NLS::Render::NativeBackendType::Vulkan);

    const auto& pipelineLayout = material.GetExplicitPipelineLayout(explicitDevice);
    ASSERT_NE(pipelineLayout, nullptr);

    const auto& bindingLayouts = explicitDevice->lastPipelineLayoutDesc.bindingLayouts;
	// Vulkan requires empty descriptor-set placeholders so the vector index
	// remains the reflected register-space/set index.
	ASSERT_EQ(bindingLayouts.size(), 4u);
	ASSERT_NE(bindingLayouts[0], nullptr);
	ASSERT_NE(bindingLayouts[1], nullptr);
	ASSERT_NE(bindingLayouts[2], nullptr);
	ASSERT_NE(bindingLayouts[3], nullptr);
	bool foundMaterialConstants = false;
	bool foundForwardLightData = false;
	for (const auto& bindingLayout : bindingLayouts)
	{
		ASSERT_NE(bindingLayout, nullptr);
		for (const auto& entry : bindingLayout->GetDesc().entries)
		{
			if (entry.name == "MaterialConstants")
			{
				foundMaterialConstants = true;
				EXPECT_EQ(entry.set, NLS::Render::BindingPointMap::kMaterialDescriptorSet);
			}
			if (entry.name == "ForwardLightData")
			{
				foundForwardLightData = true;
				EXPECT_EQ(entry.set, NLS::Render::BindingPointMap::kPassDescriptorSet);
			}
		}
	}
	EXPECT_TRUE(foundMaterialConstants);
	EXPECT_TRUE(foundForwardLightData);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, LightGridFallbackGraphicsBindingSetUsesShaderExpectedPassBufferNames)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 11u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(16u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 320u;
    frameDescriptor.renderHeight = 180u;
    frameDescriptor.camera = &camera;

    NLS::Engine::LightGridPrepass lightGridPrepass(driver);
    ASSERT_TRUE(lightGridPrepass.EnsureFallbackGraphicsPassBindingSet(frameDescriptor, false));

    const auto& bindingSet = lightGridPrepass.GetGraphicsPassBindingSet();
    ASSERT_NE(bindingSet, nullptr);
    ASSERT_NE(bindingSet->GetDesc().layout, nullptr);

    const auto& layoutEntries = bindingSet->GetDesc().layout->GetDesc().entries;
    const auto hasStructuredBuffer = [&layoutEntries](std::string_view name, uint32_t binding)
    {
        return std::any_of(
            layoutEntries.begin(),
            layoutEntries.end(),
            [name, binding](const NLS::Render::RHIBindingLayoutEntry& entry)
            {
                return entry.name == name &&
                    entry.type == NLS::Render::BindingType::StructuredBuffer &&
                    entry.binding == binding;
            });
    };

    EXPECT_TRUE(hasStructuredBuffer("u_ForwardLocalLightBuffer", 0u));
    EXPECT_TRUE(hasStructuredBuffer("u_NumCulledLightsGrid", 1u));
    EXPECT_TRUE(hasStructuredBuffer("u_CulledLightDataGrid", 2u));

    const auto& bindingEntries = bindingSet->GetDesc().entries;
    EXPECT_EQ(bindingEntries.size(), 4u);

    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, LightGridFallbackGraphicsBindingSetUsesCompactEmptyGridBuffers)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 11u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(16u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 1920u;
    frameDescriptor.renderHeight = 1080u;
    frameDescriptor.camera = &camera;

    NLS::Engine::LightGridPrepass lightGridPrepass(driver);
    ASSERT_TRUE(lightGridPrepass.EnsureFallbackGraphicsPassBindingSet(frameDescriptor, false));

    const auto findBuffer = [&](std::string_view debugName) -> const TestBuffer*
    {
        const auto found = std::find_if(
            explicitDevice->buffers.begin(),
            explicitDevice->buffers.end(),
            [debugName](const std::shared_ptr<TestBuffer>& buffer)
            {
                return buffer != nullptr && buffer->GetDebugName() == debugName;
            });
        return found != explicitDevice->buffers.end() ? found->get() : nullptr;
    };

    const auto* forwardLocalLightBuffer = findBuffer("ForwardLocalLightBuffer");
    const auto* numCulledLightsGridBuffer = findBuffer("NumCulledLightsGrid");
    const auto* culledLightDataGridBuffer = findBuffer("CulledLightDataGrid");
    ASSERT_NE(forwardLocalLightBuffer, nullptr);
    ASSERT_NE(numCulledLightsGridBuffer, nullptr);
    ASSERT_NE(culledLightDataGridBuffer, nullptr);
    EXPECT_EQ(forwardLocalLightBuffer->GetDesc().size, sizeof(uint32_t));
    EXPECT_EQ(numCulledLightsGridBuffer->GetDesc().size, 2u * sizeof(uint32_t));
    EXPECT_EQ(culledLightDataGridBuffer->GetDesc().size, sizeof(uint32_t));

    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, LightGridFullLightFallbackPreservesEveryLightAndOwnsFrameConstants)
{
    using namespace NLS::Render;
    using Prepass = NLS::Engine::LightGridPrepass;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);
    auto& frameContext = DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 13u;
    frameContext.descriptorAllocator = CreateDefaultDescriptorAllocator(128u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    ScopedFrameResourceContext frameResources(driver, 0u);
    NLS::Maths::Transform cameraTransform;
    Camera camera(&cameraTransform);
    camera.CacheMatrices(320u, 180u);
    FrameDescriptor frame;
    frame.camera = &camera; frame.renderWidth = 320u; frame.renderHeight = 180u;
    Prepass::PreparedFrameInputs inputs;
    inputs.lights.resize(66u);
    for (size_t i = 0u; i < inputs.lights.size(); ++i)
    {
        inputs.lights[i].position = { float(i), 2.0f, -4.0f };
        inputs.lights[i].range = 4.0f;
        inputs.lights[i].intensity = float(i + 1u);
    }
    Prepass prepass(driver);
    const auto buffer = [](const std::shared_ptr<RHIBindingSet>& set,
                           BindingType type, uint32_t binding) -> const TestBuffer*
    {
        for (const auto& entry : set->GetDesc().entries)
            if (entry.type == type && entry.binding == binding)
                return dynamic_cast<const TestBuffer*>(entry.buffer.get());
        return nullptr;
    };
    ASSERT_TRUE(prepass.EnsureFallbackGraphicsPassBindingSet(frame, inputs));
    const auto first = prepass.GetGraphicsPassBindingSet();
    const auto* lights = buffer(first, BindingType::StructuredBuffer, 0u);
    const auto* grid = buffer(first, BindingType::StructuredBuffer, 1u);
    const auto* constants = buffer(first, BindingType::UniformBuffer, 0u);
    ASSERT_NE(lights, nullptr); ASSERT_NE(grid, nullptr); ASSERT_NE(constants, nullptr);
    ASSERT_EQ(lights->uploadData.size(), 66u * 16u * sizeof(uint32_t));
    float lastIntensity = 0.0f;
    std::memcpy(&lastIntensity, lights->uploadData.data() + (65u * 16u + 11u) * sizeof(uint32_t), sizeof(float));
    EXPECT_FLOAT_EQ(lastIntensity, 66.0f);
    float count = 0.0f;
    // ForwardLightData ABI: four matrices, camera/render/grid vectors, lighting.
    std::memcpy(&count, constants->uploadData.data() + 4u * sizeof(NLS::Maths::Matrix4) +
        3u * sizeof(NLS::Maths::Vector4), sizeof(float));
    EXPECT_FLOAT_EQ(count, 66.0f);
    uint32_t header[2]{};
    std::memcpy(header, grid->uploadData.data(), sizeof(header));
    EXPECT_EQ(header[1], 0x80000000u);
    EXPECT_TRUE(prepass.GetPreparedComputeDispatchInputs().empty());
    const auto bufferCount = device->buffers.size();
    ASSERT_TRUE(prepass.EnsureFallbackGraphicsPassBindingSet(frame, inputs));
    EXPECT_EQ(prepass.GetGraphicsPassBindingSet(), first);
    EXPECT_EQ(device->buffers.size(), bufferCount);
    const auto firstBytes = constants->uploadData;
    camera.SetPosition({ 1.0f, 0.0f, 0.0f });
    camera.CacheMatrices(320u, 180u);
    ASSERT_TRUE(prepass.EnsureFallbackGraphicsPassBindingSet(frame, inputs));
    const auto moved = prepass.GetGraphicsPassBindingSet();
    EXPECT_NE(moved, first);
    EXPECT_EQ(buffer(moved, BindingType::StructuredBuffer, 0u), lights);
    EXPECT_NE(buffer(moved, BindingType::UniformBuffer, 0u), constants);
    EXPECT_EQ(constants->uploadData, firstBytes);
    inputs.lights.back().intensity = 127.0f;
    ASSERT_TRUE(prepass.EnsureFallbackGraphicsPassBindingSet(frame, inputs));
    const auto* edited = buffer(prepass.GetGraphicsPassBindingSet(), BindingType::StructuredBuffer, 0u);
    ASSERT_NE(edited, nullptr);
    EXPECT_NE(edited, lights);
    std::memcpy(&lastIntensity, edited->uploadData.data() + (65u * 16u + 11u) * sizeof(uint32_t), sizeof(float));
    EXPECT_FLOAT_EQ(lastIntensity, 127.0f);
    std::memcpy(&lastIntensity, lights->uploadData.data() + (65u * 16u + 11u) * sizeof(uint32_t), sizeof(float));
    EXPECT_FLOAT_EQ(lastIntensity, 66.0f);
}

TEST(RendererFrameObjectBindingTests, FallbackSlotsShareOnlyImmutableLightBuffers)
{
    using namespace NLS::Render;
    using Prepass = NLS::Engine::LightGridPrepass;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);
    for (uint32_t index = 0; index < 2u; ++index)
    {
        auto& context = DriverTestAccess::EnsureFrameContext(driver, index);
        context.descriptorAllocator = CreateDefaultDescriptorAllocator(128u);
        ASSERT_NE(context.descriptorAllocator, nullptr);
        context.descriptorAllocator->BeginFrame(context.frameIndex);
    }
    NLS::Maths::Transform transform;
    Camera camera(&transform);
    FrameDescriptor frame;
    frame.camera = &camera;
    frame.renderHeight = 180u;
    Prepass prepass(driver);
    Prepass::PreparedFrameInputs inputs;
    inputs.lights.resize(1u);
    inputs.lights.front().intensity = 1.0f;
    const auto capture = [&](uint32_t slot, uint16_t width)
    {
        ScopedFrameResourceContext resources(driver, slot);
        frame.renderWidth = width;
        camera.CacheMatrices(width, frame.renderHeight);
        EXPECT_TRUE(prepass.EnsureFallbackGraphicsPassBindingSet(frame, inputs));
        return prepass.GetGraphicsPassBindingSet();
    };
    const auto buffer = [](const std::shared_ptr<RHIBindingSet>& set, BindingType type, uint32_t binding)
    {
        for (const auto& entry : set->GetDesc().entries)
            if (entry.type == type && entry.binding == binding)
                return entry.buffer;
        return std::shared_ptr<RHIBuffer>{};
    };
    const auto first = capture(0u, 320u);
    const auto next = capture(1u, 640u);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(next, nullptr);
    EXPECT_NE(first, next);
    EXPECT_NE(buffer(first, BindingType::UniformBuffer, 0u), buffer(next, BindingType::UniformBuffer, 0u));
    for (uint32_t binding = 0u; binding < 3u; ++binding)
    {
        const auto original = buffer(first, BindingType::StructuredBuffer, binding);
        ASSERT_NE(original, nullptr);
        EXPECT_EQ(original, buffer(next, BindingType::StructuredBuffer, binding));
    }
    inputs.lights.front().intensity = 7.0f;
    const auto changed = capture(1u, 640u);
    ASSERT_NE(changed, nullptr);
    EXPECT_NE(buffer(first, BindingType::StructuredBuffer, 0u), buffer(changed, BindingType::StructuredBuffer, 0u));
    EXPECT_EQ(buffer(first, BindingType::StructuredBuffer, 1u), buffer(changed, BindingType::StructuredBuffer, 1u));
    EXPECT_EQ(buffer(first, BindingType::StructuredBuffer, 2u), buffer(changed, BindingType::StructuredBuffer, 2u));
}

TEST(RendererFrameObjectBindingTests, FallbackLightConstantsFollowTheRetiredSlotAndRecoverFromRejectedUpdates)
{
    using namespace NLS::Render;
    using Prepass = NLS::Engine::LightGridPrepass;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);
    auto& context = DriverTestAccess::EnsureFrameContext(driver, 0u);
    context.descriptorAllocator = CreateDefaultDescriptorAllocator(128u);
    ASSERT_NE(context.descriptorAllocator, nullptr);
    context.descriptorAllocator->BeginFrame(context.frameIndex);
    ScopedFrameResourceContext resources(driver, 0u);
    NLS::Maths::Transform transform;
    Camera camera(&transform);
    FrameDescriptor frame;
    frame.camera = &camera;
    frame.renderWidth = 320u;
    frame.renderHeight = 180u;
    Prepass prepass(driver);
    const Prepass::PreparedFrameInputs inputs{};
    const auto move = [&](float x)
    {
        camera.SetPosition({x, 0.0f, 0.0f});
        camera.CacheMatrices(frame.renderWidth, frame.renderHeight);
        const bool ready = prepass.EnsureFallbackGraphicsPassBindingSet(frame, inputs);
        std::lock_guard lock(device->bindingSetMutex);
        device->bindingSetDescs.clear();
        device->lastBindingSetDesc = {};
        device->buffers.clear();
        return ready;
    };
    const auto constants = [&]() -> TestBuffer*
    {
        for (const auto& entry : prepass.GetGraphicsPassBindingSet()->GetDesc().entries)
            if (entry.type == BindingType::UniformBuffer && entry.binding == 0u)
                return dynamic_cast<TestBuffer*>(entry.buffer.get());
        return nullptr;
    };

    ASSERT_TRUE(move(0.0f));
    auto* first = constants();
    ASSERT_NE(first, nullptr);
    const auto initialBytes = first->uploadData;
    ASSERT_TRUE(move(1.0f));
    EXPECT_EQ(constants(), first);
    EXPECT_NE(first->uploadData, initialBytes);
    const auto movedBytes = first->uploadData;
    auto held = prepass.GetGraphicsPassBindingSet()->GetWrappedBindingSetShared();
    ASSERT_NE(held, nullptr);
    ASSERT_TRUE(move(2.0f));
    auto occupied = prepass.GetGraphicsPassBindingSet();
    const auto* second = constants();
    ASSERT_NE(second, nullptr);
    EXPECT_NE(second, first);
    EXPECT_EQ(first->uploadData, movedBytes);
    const auto secondBytes = second->uploadData;

    held.reset();
    ASSERT_TRUE(move(3.0f));
    EXPECT_EQ(constants(), first);
    EXPECT_NE(first->uploadData, movedBytes);
    EXPECT_EQ(second->uploadData, secondBytes);
    const auto beforeFailure = first->uploadData;
    first->failUpdates = true;
    ASSERT_TRUE(move(4.0f));
    ASSERT_NE(constants(), nullptr);
    EXPECT_NE(constants(), first);
    EXPECT_NE(constants()->uploadData, beforeFailure);
    EXPECT_EQ(first->uploadData, beforeFailure);
    EXPECT_EQ(second->uploadData, secondBytes);
    EXPECT_NE(prepass.GetGraphicsPassBindingSet(), occupied);

    auto retained = prepass.GetGraphicsPassBindingSet()->GetDesc().entries.front().buffer;
    const auto* saved = dynamic_cast<TestBuffer*>(retained.get());
    ASSERT_EQ(saved, constants());
    ASSERT_NE(saved, nullptr);
    const auto savedBytes = saved->uploadData;
    ASSERT_TRUE(move(5.0f));
    EXPECT_NE(constants(), saved);
    EXPECT_EQ(saved->uploadData, savedBytes);
}

TEST(RendererFrameObjectBindingTests, LightGridCameraMotionKeepsCapturedConstantsImmutableAndReusesLightValues)
{
    using namespace NLS::Render;
    using Prepass = NLS::Engine::LightGridPrepass;
    const ScopedShaderManagerAssetPaths shaderAssetPaths("", "App/Assets/Engine/");
    static auto shaderManager = std::make_unique<NLS::Core::ShaderManager>();
    const ScopedShaderManagerService shaderManagerService(*shaderManager);
    RegisterLightGridTestShaders(*shaderManager);
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);
    auto& frameContext = DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 14u;
    frameContext.descriptorAllocator = CreateDefaultDescriptorAllocator(128u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    ScopedFrameResourceContext frameResources(driver, 0u);
    NLS::Maths::Transform cameraTransform;
    Camera camera(&cameraTransform);
    camera.SetFar(5000.0f);
    camera.CacheMatrices(320u, 180u);
    FrameDescriptor frame;
    frame.camera = &camera; frame.renderWidth = 320u; frame.renderHeight = 180u;
    Prepass::PreparedFrameInputs inputs;
    inputs.lights.emplace_back();
    inputs.lights.back().position = { 0.0f, 0.0f, -4.0f };
    Prepass prepass(driver);
    ASSERT_TRUE(prepass.Prepare(frame, inputs));
    const auto captured = prepass.GetGraphicsPassBindingSet();
    const auto buffer = [](const std::shared_ptr<RHIBindingSet>& set,
                           BindingType type) -> const TestBuffer*
    {
        for (const auto& entry : set->GetDesc().entries)
            if (entry.type == type && entry.binding == 0u)
                return dynamic_cast<const TestBuffer*>(entry.buffer.get());
        return nullptr;
    };
    const auto* capturedConstants = buffer(captured, BindingType::UniformBuffer);
    const auto* capturedLights = buffer(captured, BindingType::StructuredBuffer);
    ASSERT_NE(capturedConstants, nullptr); ASSERT_NE(capturedLights, nullptr);
    const auto expectGridDepth = [&](const TestBuffer* constants, float farDepth)
    {
        ASSERT_NE(constants, nullptr);
        constexpr size_t vectorsOffset = sizeof(NLS::Maths::Matrix4) * 4u;
        ASSERT_GE(constants->uploadData.size(), vectorsOffset + sizeof(NLS::Maths::Vector4) * 5u);
        NLS::Maths::Vector4 renderSizeFarPlane, gridParams, zParams;
        std::memcpy(&renderSizeFarPlane, constants->uploadData.data() + vectorsOffset + sizeof(NLS::Maths::Vector4), sizeof(renderSizeFarPlane));
        std::memcpy(&gridParams, constants->uploadData.data() + vectorsOffset + sizeof(NLS::Maths::Vector4) * 2u, sizeof(gridParams));
        std::memcpy(&zParams, constants->uploadData.data() + vectorsOffset + sizeof(NLS::Maths::Vector4) * 4u, sizeof(zParams));
        EXPECT_FLOAT_EQ(renderSizeFarPlane.w, 5000.0f) << "Grid depth must not clip distant geometry.";
        const float lastFiniteSlice = (std::exp2((gridParams.z - 1.0f) / zParams.z) - zParams.y) / zParams.x;
        EXPECT_NEAR(lastFiniteSlice, farDepth, std::max(0.001f, farDepth * 0.00001f));
    };
    const auto localReach = [&]
    {
        const auto& light = inputs.lights.front();
        const auto view = camera.GetViewMatrix() * NLS::Maths::Vector4(light.position.x, light.position.y, light.position.z, 1.0f);
        return std::max(camera.GetNear() + 1.0f, -view.z + light.range + 0.01f);
    };
    expectGridDepth(capturedConstants, localReach());
    const auto bytes = capturedConstants->uploadData;
    ASSERT_TRUE(prepass.Prepare(frame, inputs));
    EXPECT_EQ(prepass.GetGraphicsPassBindingSet(), captured);
    EXPECT_EQ(prepass.GetPreparedComputeDispatchInputs().size(), 1u)
        << "Preparing a package alone cannot prove a previous grid reached the GPU.";
    camera.SetPosition({ 0.5f, 0.0f, 2.0f });
    camera.CacheMatrices(320u, 180u);
    ASSERT_TRUE(prepass.Prepare(frame, inputs));
    const auto moved = prepass.GetGraphicsPassBindingSet();
    EXPECT_NE(moved, captured);
    EXPECT_NE(buffer(moved, BindingType::UniformBuffer), capturedConstants);
    EXPECT_EQ(buffer(moved, BindingType::StructuredBuffer), capturedLights);
    EXPECT_EQ(capturedConstants->uploadData, bytes);
    EXPECT_EQ(capturedConstants->updateCalls, 0u);
    EXPECT_EQ(prepass.GetPreparedComputeDispatchInputs().size(), 1u);
    expectGridDepth(buffer(moved, BindingType::UniformBuffer), localReach());

    auto& globalLight = inputs.lights.emplace_back();
    globalLight.type = ELightType::DIRECTIONAL;
    globalLight.position = { 0.0f, 0.0f, -10000.0f };
    globalLight.range = 10000.0f;
    ASSERT_TRUE(prepass.Prepare(frame, inputs));
    expectGridDepth(buffer(prepass.GetGraphicsPassBindingSet(), BindingType::UniformBuffer), localReach());

    inputs.lights.front().type = ELightType::SPOT;
    inputs.lights.front().range = 10000.0f;
    ASSERT_TRUE(prepass.Prepare(frame, inputs));
    expectGridDepth(buffer(prepass.GetGraphicsPassBindingSet(), BindingType::UniformBuffer), camera.GetFar() + 10.0f);

    inputs.lights.front().range = std::numeric_limits<float>::infinity();
    ASSERT_TRUE(prepass.Prepare(frame, inputs));
    expectGridDepth(buffer(prepass.GetGraphicsPassBindingSet(), BindingType::UniformBuffer), camera.GetFar() + 10.0f);
}

TEST(RendererFrameObjectBindingTests, LightGridComputeBindingSetsUseShaderExpectedResourceNames)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    const ScopedShaderManagerAssetPaths shaderAssetPaths("", "App/Assets/Engine/");
    static auto shaderManager = std::make_unique<NLS::Core::ShaderManager>();
    const ScopedShaderManagerService shaderManagerService(*shaderManager);
    RegisterLightGridTestShaders(*shaderManager);

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 12u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    NLS::Maths::Transform lightTransform;
    lightTransform.SetWorldPosition({ 0.0f, 0.0f, 5.0f });
    NLS::Render::Light pointLight(&lightTransform);
    pointLight.type = NLS::Render::ELightType::POINT;
    pointLight.range = 25.0f;
    pointLight.intensity = 8.0f;

    NLS::Render::LightingDescriptor lightingDescriptor;
    lightingDescriptor.lights.emplace_back(std::cref(pointLight));

    NLS::Render::Camera camera;
    camera.CacheMatrices(320u, 180u);
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 320u;
    frameDescriptor.renderHeight = 180u;
    frameDescriptor.camera = &camera;

    NLS::Engine::LightGridPrepass lightGridPrepass(driver);
    ASSERT_TRUE(lightGridPrepass.Prepare(frameDescriptor, lightingDescriptor, false));
    ASSERT_GE(explicitDevice->bindingSetDescs.size(), 2u);

    const auto findSet = [&](std::string_view debugName) -> const NLS::Render::RHIBindingSetDesc*
    {
        const auto found = std::find_if(
            explicitDevice->bindingSetDescs.begin(),
            explicitDevice->bindingSetDescs.end(),
            [debugName](const NLS::Render::RHIBindingSetDesc& desc)
            {
                return desc.debugName == debugName;
            });
        return found != explicitDevice->bindingSetDescs.end() ? &(*found) : nullptr;
    };
    const auto hasEntry = [](const NLS::Render::RHIBindingSetDesc& desc, std::string_view name, NLS::Render::BindingType type, uint32_t binding)
    {
        return std::any_of(
            desc.layout->GetDesc().entries.begin(),
            desc.layout->GetDesc().entries.end(),
            [name, type, binding](const NLS::Render::RHIBindingLayoutEntry& entry)
            {
                return entry.name == name && entry.type == type && entry.binding == binding;
            });
    };

    const auto* buildSet = findSet("LightGridBuildBindingSet");
    ASSERT_NE(buildSet, nullptr);
    EXPECT_TRUE(hasEntry(*buildSet, "u_ForwardLocalLightBuffer", NLS::Render::BindingType::StructuredBuffer, 0u));
    EXPECT_TRUE(hasEntry(*buildSet, "u_NumCulledLightsGrid", NLS::Render::BindingType::StorageBuffer, 1u));
    EXPECT_TRUE(hasEntry(*buildSet, "u_CulledLightDataGrid", NLS::Render::BindingType::StorageBuffer, 2u));
    const auto dispatches = lightGridPrepass.GetPreparedComputeDispatchInputs();
    ASSERT_EQ(dispatches.size(), 1u);
    EXPECT_EQ(dispatches.front().shaderReadBuffersBefore.size(), 1u);
    EXPECT_EQ(dispatches.front().shaderWriteBuffersBefore.size(), 2u);
    EXPECT_EQ(dispatches.front().shaderReadBuffersAfter.size(), 2u);

    explicitFrameResources.reset();
    shaderManager->UnloadResources();
}

TEST(RendererFrameObjectBindingTests, DeferredGBufferPipelineOverridesUseThreeRenderTargets)
{
#if !defined(_WIN32)
    GTEST_SKIP() << "DX12 recorded material pipeline override test requires the phase-1 Windows DX12 runtime.";
#endif

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::DX12;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/DeferredGBuffer.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    auto pipelineCache = NLS::Render::CreateDefaultPipelineCache();

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.colorWrite = true;
    static constexpr NLS::Render::TextureFormat kGBufferFormats[] = {
        NLS::Render::TextureFormat::RGBA8,
        NLS::Render::TextureFormat::RGBA8,
        NLS::Render::TextureFormat::RGBA8
    };
    overrides.SetColorFormats(kGBufferFormats);

    const NLS::Render::PipelineState pipelineState;
    const auto pipeline = material.BuildRecordedGraphicsPipeline(
        explicitDevice,
        pipelineCache,
        NLS::Render::EPrimitiveMode::TRIANGLES,
        pipelineState,
        overrides);

    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(explicitDevice->graphicsPipelineCreateCalls, 1u);
    ASSERT_EQ(explicitDevice->lastGraphicsPipelineDesc.renderTargetLayout.colorFormats.size(), 3u);
    ASSERT_EQ(explicitDevice->lastGraphicsPipelineDesc.blendState.renderTargets.size(), 3u);
    for (const auto colorFormat : explicitDevice->lastGraphicsPipelineDesc.renderTargetLayout.colorFormats)
        EXPECT_EQ(colorFormat, NLS::Render::TextureFormat::RGBA8);
    for (const auto& renderTargetBlend : explicitDevice->lastGraphicsPipelineDesc.blendState.renderTargets)
        EXPECT_EQ(renderTargetBlend.colorWriteMask, NLS::Render::RHIColorWriteMask::All);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, DeferredGBufferPipelineOverridesOwnDepthAndSampleState)
{
    NLS::Render::Material source;
    const auto overrides =
        NLS::Engine::DeferredSceneRendererTestAccess::BuildGBufferMaterialOverridesForTesting(source);

    ASSERT_TRUE(overrides.hasDepthAttachment.has_value());
    EXPECT_TRUE(*overrides.hasDepthAttachment);
    ASSERT_TRUE(overrides.depthFormat.has_value());
    EXPECT_EQ(*overrides.depthFormat, NLS::Render::kDeferredGBufferDepthFormat);
    ASSERT_TRUE(overrides.sampleCount.has_value());
    EXPECT_EQ(*overrides.sampleCount, 1u);
}

TEST(RendererFrameObjectBindingTests, RecordedPipelineOverridesUseOutputViewFormats)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::DX12;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.frameIndex = 71u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    NLS::Render::RHITextureDesc colorTextureDesc;
    colorTextureDesc.format = NLS::Render::TextureFormat::RGBA8;
    colorTextureDesc.sampleCount = 4u;
    auto colorTexture = std::make_shared<TestTexture>(colorTextureDesc);
    NLS::Render::RHITextureViewDesc colorViewDesc;
    colorViewDesc.format = NLS::Render::TextureFormat::RGBA16F;
    auto colorView = std::make_shared<TestTextureView>(colorTexture, colorViewDesc);

    NLS::Render::RHITextureDesc depthTextureDesc;
    depthTextureDesc.format = NLS::Render::TextureFormat::Depth24Stencil8;
    depthTextureDesc.sampleCount = 4u;
    auto depthTexture = std::make_shared<TestTexture>(depthTextureDesc);
    NLS::Render::RHITextureViewDesc depthViewDesc;
    depthViewDesc.format = NLS::Render::TextureFormat::Depth32F;
    auto depthView = std::make_shared<TestTextureView>(depthTexture, depthViewDesc);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;
    frameDescriptor.outputColorView = colorView;
    frameDescriptor.outputDepthStencilView = depthView;

    PipelineAttachmentOverrideProbeRenderer renderer(driver);
    renderer.BeginFrame(frameDescriptor);

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/TestGraphics.shader");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh resourceMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &resourceMesh;
    drawable.instanceCount = 1u;

    ASSERT_TRUE(renderer.Prepare({}, drawable));
    const auto& desc = explicitDevice->lastGraphicsPipelineDesc;
    ASSERT_EQ(desc.renderTargetLayout.colorFormats.size(), 1u);
    EXPECT_EQ(desc.renderTargetLayout.colorFormats[0], NLS::Render::TextureFormat::RGBA16F);
    EXPECT_TRUE(desc.renderTargetLayout.hasDepth);
    EXPECT_EQ(desc.renderTargetLayout.depthFormat, NLS::Render::TextureFormat::Depth32F);
    EXPECT_EQ(desc.renderTargetLayout.sampleCount, 4u);

    NLS::Render::MaterialPipelineStateOverrides colorOnlyOverrides;
    colorOnlyOverrides.depthTest = false;
    colorOnlyOverrides.depthWrite = false;
    colorOnlyOverrides.hasDepthAttachment = false;
    ASSERT_TRUE(renderer.Prepare(drawable, colorOnlyOverrides));
    const auto& colorOnlyDesc = explicitDevice->lastGraphicsPipelineDesc;
    EXPECT_FALSE(colorOnlyDesc.renderTargetLayout.hasDepth);
    EXPECT_FALSE(colorOnlyDesc.depthStencilState.depthTest);
    EXPECT_FALSE(colorOnlyDesc.depthStencilState.depthWrite);
    EXPECT_EQ(colorOnlyDesc.renderTargetLayout.sampleCount, 4u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    renderer.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, PipelineStateRecordedDrawCanSelectShaderLabLightModePass)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::DX12;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.frameIndex = 73u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    PipelineAttachmentOverrideProbeRenderer renderer(driver);
    renderer.BeginFrame(frameDescriptor);

    auto* forward = CreateTestGraphicsShader("Assets/Shaders/Multi.shader");
    auto* depth = CreateTestGraphicsShader("Assets/Shaders/Multi.shader");
    ASSERT_NE(forward, nullptr);
    ASSERT_NE(depth, nullptr);

    NLS::Render::ShaderLabPassState forwardState;
    forwardState.cullMode = NLS::Render::ShaderLabCullMode::Back;
    forward->SetImportedShaderLabPassForTesting(
        "Assets/Shaders/Multi.shader",
        "shader:Multi/Forward#0",
        "Forward",
        forwardState);

    NLS::Render::ShaderLabPassState depthState;
    depthState.cullMode = NLS::Render::ShaderLabCullMode::Off;
    depth->SetImportedShaderLabPassForTesting(
        "Assets/Shaders/Multi.shader",
        "shader:Multi/DepthOnly#1",
        "DepthOnly",
        depthState);

    NLS::Render::Material material(forward);
    material.SetShaderLabSourcePath("Assets/Shaders/Multi.shader");
    material.RegisterShaderLabPassShader(forward);
    material.RegisterShaderLabPassShader(depth);
    NLS::Render::Mesh resourceMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &resourceMesh;
    drawable.instanceCount = 1u;

    ASSERT_TRUE(renderer.Prepare({}, drawable, "DepthOnly"));
    EXPECT_FALSE(explicitDevice->lastGraphicsPipelineDesc.rasterState.cullEnabled);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(forward));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(depth));
    renderer.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, PipelineStateRecordedDrawDefaultsShaderLabMaterialsToForwardPass)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::DX12;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.frameIndex = 74u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    PipelineAttachmentOverrideProbeRenderer renderer(driver);
    renderer.BeginFrame(frameDescriptor);

    auto* forward = CreateTestGraphicsShader("Assets/Shaders/Multi.shader");
    auto* depth = CreateTestGraphicsShader("Assets/Shaders/Multi.shader");
    ASSERT_NE(forward, nullptr);
    ASSERT_NE(depth, nullptr);

    NLS::Render::ShaderLabPassState forwardState;
    forwardState.cullMode = NLS::Render::ShaderLabCullMode::Back;
    forward->SetImportedShaderLabPassForTesting(
        "Assets/Shaders/Multi.shader",
        "shader:Multi/Forward#0",
        "Forward",
        forwardState);

    NLS::Render::ShaderLabPassState depthState;
    depthState.cullMode = NLS::Render::ShaderLabCullMode::Off;
    depth->SetImportedShaderLabPassForTesting(
        "Assets/Shaders/Multi.shader",
        "shader:Multi/DepthOnly#1",
        "DepthOnly",
        depthState);

    NLS::Render::Material material(depth);
    material.SetShaderLabSourcePath("Assets/Shaders/Multi.shader");
    material.RegisterShaderLabPassShader(depth);
    NLS::Render::Mesh resourceMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &resourceMesh;
    drawable.instanceCount = 1u;

    EXPECT_FALSE(renderer.Prepare({}, drawable))
        << "Forward rendering must skip ShaderLab materials that have no Forward LightMode pass.";
    EXPECT_EQ(explicitDevice->graphicsPipelineCreateCalls, 0u);

    material.RegisterShaderLabPassShader(forward);
    ASSERT_TRUE(renderer.Prepare({}, drawable));
    EXPECT_TRUE(explicitDevice->lastGraphicsPipelineDesc.rasterState.cullEnabled);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(forward));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(depth));
    renderer.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, RecordedPipelineFailsClosedForMixedAttachmentSampleCounts)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::DX12;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.frameIndex = 72u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(32u);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    NLS::Render::RHITextureDesc colorTextureDesc;
    colorTextureDesc.format = NLS::Render::TextureFormat::RGBA8;
    colorTextureDesc.sampleCount = 1u;
    auto colorTexture = std::make_shared<TestTexture>(colorTextureDesc);
    NLS::Render::RHITextureViewDesc colorViewDesc;
    colorViewDesc.format = NLS::Render::TextureFormat::RGBA8;
    auto colorView = std::make_shared<TestTextureView>(colorTexture, colorViewDesc);

    NLS::Render::RHITextureDesc depthTextureDesc;
    depthTextureDesc.format = NLS::Render::TextureFormat::Depth24Stencil8;
    depthTextureDesc.sampleCount = 4u;
    auto depthTexture = std::make_shared<TestTexture>(depthTextureDesc);
    NLS::Render::RHITextureViewDesc depthViewDesc;
    depthViewDesc.format = NLS::Render::TextureFormat::Depth24Stencil8;
    auto depthView = std::make_shared<TestTextureView>(depthTexture, depthViewDesc);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;
    frameDescriptor.outputColorView = colorView;
    frameDescriptor.outputDepthStencilView = depthView;

    PipelineAttachmentOverrideProbeRenderer renderer(driver);
    renderer.BeginFrame(frameDescriptor);

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/TestGraphics.shader");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh resourceMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &resourceMesh;
    drawable.instanceCount = 1u;

    EXPECT_FALSE(renderer.Prepare({}, drawable));
    EXPECT_EQ(explicitDevice->graphicsPipelineCreateCalls, 0u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    renderer.EndFrame();
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, RecordedPipelineOverridesCanForceBlending)
{
#if !defined(_WIN32)
    GTEST_SKIP() << "DX12 recorded material pipeline override test requires the phase-1 Windows DX12 runtime.";
#endif

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::DX12;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/DeferredGBuffer.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material material(shader);
    material.SetBlendable(false);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    auto pipelineCache = NLS::Render::CreateDefaultPipelineCache();

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.blending = true;
    overrides.colorWrite = true;

    NLS::Render::PipelineState pipelineState;
    pipelineState.blending = false;

    const auto pipeline = material.BuildRecordedGraphicsPipeline(
        explicitDevice,
        pipelineCache,
        NLS::Render::EPrimitiveMode::TRIANGLES,
        pipelineState,
        overrides);

    ASSERT_NE(pipeline, nullptr);
    EXPECT_TRUE(explicitDevice->lastGraphicsPipelineDesc.blendState.enabled);
    ASSERT_FALSE(explicitDevice->lastGraphicsPipelineDesc.blendState.renderTargets.empty());
    EXPECT_TRUE(explicitDevice->lastGraphicsPipelineDesc.blendState.renderTargets.front().blendEnable);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, DisabledDepthStateKeepsExplicitRenderPassDepthAttachment)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/TestGraphics.shader");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    auto pipelineCache = NLS::Render::CreateDefaultPipelineCache();

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.depthTest = false;
    overrides.depthWrite = false;
    overrides.stencilTest = false;
    overrides.hasDepthAttachment = true;
    overrides.depthFormat = NLS::Render::TextureFormat::Depth24Stencil8;

    NLS::Render::PipelineState pipelineState;
    pipelineState.depthTest = false;
    pipelineState.depthWriting = false;
    pipelineState.stencilTest = false;

    const auto pipeline = material.BuildRecordedGraphicsPipeline(
        explicitDevice,
        pipelineCache,
        NLS::Render::EPrimitiveMode::TRIANGLES,
        pipelineState,
        overrides);

    ASSERT_NE(pipeline, nullptr);
    const auto& desc = explicitDevice->lastGraphicsPipelineDesc;
    EXPECT_TRUE(desc.renderTargetLayout.hasDepth);
    EXPECT_EQ(desc.renderTargetLayout.depthFormat, NLS::Render::TextureFormat::Depth24Stencil8);
    EXPECT_FALSE(desc.depthStencilState.depthTest);
    EXPECT_FALSE(desc.depthStencilState.depthWrite);
    EXPECT_FALSE(desc.depthStencilState.stencilTest);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, RecordedPipelineOverridesCanUseIndependentDecalGBufferBlendState)
{
#if !defined(_WIN32)
    GTEST_SKIP() << "DX12 recorded material pipeline override test requires the phase-1 Windows DX12 runtime.";
#endif

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::DX12;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/DeferredGBuffer.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    auto pipelineCache = NLS::Render::CreateDefaultPipelineCache();

    const auto overrides =
        NLS::Engine::DeferredSceneRendererTestAccess::BuildDeferredDecalMaterialOverridesForTesting(
            material);

    NLS::Render::PipelineState pipelineState;
    pipelineState.stencilTest = true;
    pipelineState.stencilWriteMask = 0xFFu;

    const auto pipeline = material.BuildRecordedGraphicsPipeline(
        explicitDevice,
        pipelineCache,
        NLS::Render::EPrimitiveMode::TRIANGLES,
        pipelineState,
        overrides);

    ASSERT_NE(pipeline, nullptr);
    const auto& desc = explicitDevice->lastGraphicsPipelineDesc;
    constexpr auto rgbMask = NLS::Render::RHIColorWriteMask::Red |
        NLS::Render::RHIColorWriteMask::Green |
        NLS::Render::RHIColorWriteMask::Blue;
    EXPECT_TRUE(desc.blendState.enabled);
    EXPECT_TRUE(desc.blendState.independentBlendEnable);
    ASSERT_EQ(desc.blendState.renderTargets.size(), 3u);
    EXPECT_TRUE(desc.blendState.renderTargets[0].blendEnable);
    EXPECT_EQ(desc.blendState.renderTargets[0].colorWriteMask, rgbMask);
    EXPECT_EQ(desc.blendState.renderTargets[0].srcColor, NLS::Render::RHIBlendFactor::SrcAlpha);
    EXPECT_EQ(desc.blendState.renderTargets[0].dstColor, NLS::Render::RHIBlendFactor::InvSrcAlpha);
    EXPECT_FALSE(desc.blendState.renderTargets[1].blendEnable);
    EXPECT_EQ(desc.blendState.renderTargets[1].colorWriteMask, NLS::Render::RHIColorWriteMask::None);
    EXPECT_FALSE(desc.blendState.renderTargets[2].blendEnable);
    EXPECT_EQ(desc.blendState.renderTargets[2].colorWriteMask, NLS::Render::RHIColorWriteMask::None);
    EXPECT_FALSE(desc.depthStencilState.stencilTest);
    EXPECT_EQ(desc.depthStencilState.stencilWriteMask, 0u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, RecordedPipelinePadsPerTargetBlendOverridesWithNoWriteTargets)
{
#if !defined(_WIN32)
    GTEST_SKIP() << "DX12 recorded material pipeline override test requires the phase-1 Windows DX12 runtime.";
#endif

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::DX12;
    settings.enableExplicitRHI = false;

    auto driver = std::make_unique<NLS::Render::Driver>(settings);
    const ScopedDriverService driverService(*driver);

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl("App/Assets/Engine/Shaders/DeferredGBuffer.hlsl");
    ASSERT_NE(shader, nullptr);

    NLS::Render::Material material(shader);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    auto pipelineCache = NLS::Render::CreateDefaultPipelineCache();

    static constexpr NLS::Render::TextureFormat kGBufferFormats[] = {
        NLS::Render::TextureFormat::RGBA8,
        NLS::Render::TextureFormat::RGBA8,
        NLS::Render::TextureFormat::RGBA8
    };

    NLS::Render::RHIRenderTargetBlendStateDesc albedoTarget;
    albedoTarget.blendEnable = true;
    albedoTarget.colorWriteMask = NLS::Render::RHIColorWriteMask::All;

    NLS::Render::RHIRenderTargetBlendStateDesc normalTarget;
    normalTarget.blendEnable = false;
    normalTarget.colorWriteMask = NLS::Render::RHIColorWriteMask::None;

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.SetColorFormats(kGBufferFormats);
    overrides.blending = true;
    overrides.colorWrite = true;
    const std::array<NLS::Render::RHIRenderTargetBlendStateDesc, 2u> shortTargets = {
        albedoTarget,
        normalTarget
    };
    overrides.SetRenderTargetBlendStates(shortTargets);

    const NLS::Render::PipelineState pipelineState;
    const auto pipeline = material.BuildRecordedGraphicsPipeline(
        explicitDevice,
        pipelineCache,
        NLS::Render::EPrimitiveMode::TRIANGLES,
        pipelineState,
        overrides);

    ASSERT_NE(pipeline, nullptr);
    const auto& desc = explicitDevice->lastGraphicsPipelineDesc;
    ASSERT_EQ(desc.renderTargetLayout.colorFormats.size(), 3u);
    ASSERT_EQ(desc.blendState.renderTargets.size(), 3u);
    EXPECT_TRUE(desc.blendState.renderTargets[0].blendEnable);
    EXPECT_EQ(desc.blendState.renderTargets[0].colorWriteMask, NLS::Render::RHIColorWriteMask::All);
    EXPECT_FALSE(desc.blendState.renderTargets[1].blendEnable);
    EXPECT_EQ(desc.blendState.renderTargets[1].colorWriteMask, NLS::Render::RHIColorWriteMask::None);
    EXPECT_FALSE(desc.blendState.renderTargets[2].blendEnable);
    EXPECT_EQ(desc.blendState.renderTargets[2].colorWriteMask, NLS::Render::RHIColorWriteMask::None);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, DeferredDecalOverridesBlendAlbedoOnlyAndDisableStencilWrites)
{
    NLS::Render::Material decalMaterial;
    decalMaterial.SetSurfaceMode(NLS::Render::MaterialSurfaceMode::Decal);
    decalMaterial.SetDepthTest(false);

    const auto overrides =
        NLS::Engine::DeferredSceneRendererTestAccess::BuildDeferredDecalMaterialOverridesForTesting(
            decalMaterial);

    ASSERT_TRUE(overrides.blending.has_value());
    EXPECT_TRUE(*overrides.blending);
    ASSERT_TRUE(overrides.depthTest.has_value());
    EXPECT_TRUE(*overrides.depthTest);
    ASSERT_TRUE(overrides.depthWrite.has_value());
    EXPECT_FALSE(*overrides.depthWrite);
    ASSERT_TRUE(overrides.hasDepthAttachment.has_value());
    EXPECT_TRUE(*overrides.hasDepthAttachment);
    ASSERT_TRUE(overrides.HasRenderTargetBlendStatesOverride());
    const auto targets = overrides.GetRenderTargetBlendStates();
    ASSERT_EQ(targets.size(), NLS::Render::kDeferredGBufferColorAttachmentCount);
    constexpr auto rgbMask = NLS::Render::RHIColorWriteMask::Red |
        NLS::Render::RHIColorWriteMask::Green |
        NLS::Render::RHIColorWriteMask::Blue;
    EXPECT_TRUE(targets[0].blendEnable);
    EXPECT_EQ(targets[0].colorWriteMask, rgbMask);
    EXPECT_FALSE(NLS::Render::HasColorWriteMask(
        targets[0].colorWriteMask,
        NLS::Render::RHIColorWriteMask::Alpha));
    EXPECT_FALSE(targets[1].blendEnable);
    EXPECT_EQ(targets[1].colorWriteMask, NLS::Render::RHIColorWriteMask::None);
    EXPECT_FALSE(targets[2].blendEnable);
    EXPECT_EQ(targets[2].colorWriteMask, NLS::Render::RHIColorWriteMask::None);
    ASSERT_TRUE(overrides.stencilTest.has_value());
    EXPECT_FALSE(*overrides.stencilTest);
    ASSERT_TRUE(overrides.stencilWriteMask.has_value());
    EXPECT_EQ(*overrides.stencilWriteMask, 0u);
    EXPECT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalDepthCompareForTesting(),
        NLS::Render::EComparaisonAlgorithm::LESS_EQUAL);
}

TEST(RendererFrameObjectBindingTests, DeferredDecalResolutionUsesSourcePassAndKeepsFallbackIdentitySeparateFromGBuffer)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    NLS::Engine::DeferredSceneRenderer renderer(driver, options);

    auto* gbufferFallbackShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/DeferredGBufferFallback.hlsl");
    auto* decalFallbackShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/DeferredDecalFallback.hlsl");
    auto* forwardShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/DeferredDecalSource.shader");
    auto* decalPassShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/DeferredDecalSource.shader");
    ASSERT_NE(gbufferFallbackShader, nullptr);
    ASSERT_NE(decalFallbackShader, nullptr);
    ASSERT_NE(forwardShader, nullptr);
    ASSERT_NE(decalPassShader, nullptr);
    decalPassShader->SetImportedShaderLabPassForTesting(
        "Tests/Shaders/DeferredDecalSource.shader",
        "shader:DeferredDecalSource/DeferredDecal#1",
        "DeferredDecal",
        NLS::Render::ShaderLabPassState{});

    NLS::Engine::DeferredSceneRendererTestAccess::SetGBufferShader(renderer, gbufferFallbackShader);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, decalFallbackShader);

    NLS::Render::Material sourceWithPass(forwardShader);
    sourceWithPass.SetShaderLabSourcePath("Tests/Shaders/DeferredDecalSource.shader");
    sourceWithPass.RegisterShaderLabPassShader(forwardShader);
    sourceWithPass.RegisterShaderLabPassShader(decalPassShader);

    auto* sourceResolve =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            sourceWithPass);
    EXPECT_EQ(sourceResolve, &sourceWithPass);
    EXPECT_EQ(sourceWithPass.ResolveShaderForLightMode("DeferredDecal"), decalPassShader);

    NLS::Render::Material sourceWithoutPass(forwardShader);
    auto* decalFallback =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            sourceWithoutPass);
    auto& gbufferFallback =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveGBufferDrawableMaterialForTesting(
            renderer,
            sourceWithoutPass);
    ASSERT_NE(decalFallback, nullptr);
    EXPECT_NE(decalFallback, &gbufferFallback);
    EXPECT_EQ(decalFallback->GetShader(), decalFallbackShader);
    EXPECT_EQ(gbufferFallback.GetShader(), gbufferFallbackShader);
    EXPECT_TRUE(decalFallback->GetParameterBlock().Contains("u_Albedo"));
    EXPECT_TRUE(decalFallback->GetParameterBlock().Contains("u_AlbedoMap"));
    EXPECT_TRUE(decalFallback->GetParameterBlock().Contains("u_OpacityMap"));
    EXPECT_FALSE(decalFallback->GetParameterBlock().Contains("u_Roughness"));
    EXPECT_FALSE(decalFallback->GetParameterBlock().Contains("u_MetallicMap"));
    EXPECT_FALSE(decalFallback->GetParameterBlock().Contains("u_NormalMap"));
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalMaterialCache(renderer).size(), 1u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetGBufferMaterialCache(renderer).size(), 1u);

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);
    NLS::Engine::DeferredSceneRendererTestAccess::SetGBufferShader(renderer, nullptr);
    NLS::Render::Shader::DestroyForTesting(decalPassShader);
    NLS::Render::Shader::DestroyForTesting(forwardShader);
    NLS::Render::Shader::DestroyForTesting(decalFallbackShader);
    NLS::Render::Shader::DestroyForTesting(gbufferFallbackShader);
}

TEST(RendererFrameObjectBindingTests, DeferredDecalResolutionReusesAndSynchronizesOnePersistentFallbackEntry)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    NLS::Engine::DeferredSceneRenderer renderer(driver, options);

    auto* fallbackShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/DeferredDecalFallback.hlsl");
    auto* sourceShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/LegacyDecalSource.hlsl");
    ASSERT_NE(fallbackShader, nullptr);
    ASSERT_NE(sourceShader, nullptr);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, fallbackShader);

    NLS::Render::Material source(sourceShader);
    source.SetRawParameter("u_TestColor", NLS::Maths::Vector4{ 0.1f, 0.2f, 0.3f, 1.0f });

    NLS::Engine::DeferredSceneRendererTestAccess::ClearFrameDeferredDecalMaterialResolveCache(renderer);
    auto* first =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source);
    auto* second =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(second, first);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalMaterialCache(renderer).size(), 1u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveCacheSize(renderer), 1u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveHitCount(renderer), 1u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveMissCount(renderer), 1u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalMaterialCache(renderer).begin()->second.syncCount, 1u);

    NLS::Engine::DeferredSceneRendererTestAccess::ResetFrameDeferredDecalMaterialResolveStats(renderer);
    auto* nextFrame =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source);
    EXPECT_EQ(nextFrame, first);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveCacheSize(renderer), 1u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveHitCount(renderer), 1u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveMissCount(renderer), 0u);

    source.SetRawParameter("u_TestColor", NLS::Maths::Vector4{ 0.8f, 0.7f, 0.6f, 1.0f });
    auto* propertyChanged =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source);
    source.SetTextureResourcePath("u_AlbedoMap", ":Textures/DeferredDecal.ntx");
    auto* bindingChanged =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source);

    EXPECT_EQ(propertyChanged, first);
    EXPECT_EQ(bindingChanged, first);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalMaterialCache(renderer).size(), 1u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveCacheSize(renderer), 1u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveHitCount(renderer), 1u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveMissCount(renderer), 2u);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalMaterialCache(renderer).begin()->second.syncCount, 3u);

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);
    NLS::Render::Shader::DestroyForTesting(sourceShader);
    NLS::Render::Shader::DestroyForTesting(fallbackShader);
}

TEST(RendererFrameObjectBindingTests, DeferredDecalResolutionKeepsSamePathMaterialInstancesIsolatedAcrossABA)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    NLS::Engine::DeferredSceneRenderer renderer(driver, options);

    auto* fallbackShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/DeferredDecalFallback.hlsl");
    auto* sourceShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/LegacyDecalSource.hlsl");
    ASSERT_NE(fallbackShader, nullptr);
    ASSERT_NE(sourceShader, nullptr);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, fallbackShader);

    NLS::Render::Material sourceA(sourceShader);
    NLS::Render::Material sourceB(sourceShader);
    sourceA.path = ":Materials/SharedDeferredDecal.nmat";
    sourceB.path = sourceA.path;
    const NLS::Maths::Vector4 colorA{0.1f, 0.2f, 0.3f, 0.4f};
    const NLS::Maths::Vector4 colorB{0.8f, 0.7f, 0.6f, 0.5f};
    sourceA.SetRawParameter("_BaseColor", colorA);
    sourceB.SetRawParameter("_BaseColor", colorB);

    auto* firstA =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            sourceA);
    auto* resolvedB =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            sourceB);
    auto* secondA =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            sourceA);

    ASSERT_NE(firstA, nullptr);
    ASSERT_NE(resolvedB, nullptr);
    ASSERT_NE(secondA, nullptr);
    EXPECT_NE(firstA, resolvedB);
    EXPECT_EQ(secondA, firstA);
    EXPECT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalMaterialCache(renderer).size(),
        2u);
    const auto* resolvedColor = secondA->GetParameterBlock().TryGet("u_Albedo");
    ASSERT_NE(resolvedColor, nullptr);
    ASSERT_EQ(resolvedColor->type(), typeid(NLS::Maths::Vector4));
    const auto& actualColor = std::any_cast<const NLS::Maths::Vector4&>(*resolvedColor);
    EXPECT_FLOAT_EQ(actualColor.x, colorA.x);
    EXPECT_FLOAT_EQ(actualColor.y, colorA.y);
    EXPECT_FLOAT_EQ(actualColor.z, colorA.z);
    EXPECT_FLOAT_EQ(actualColor.w, colorA.w);

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);
    NLS::Render::Shader::DestroyForTesting(sourceShader);
    NLS::Render::Shader::DestroyForTesting(fallbackShader);
}

TEST(RendererFrameObjectBindingTests, DeferredDecalFallbackSynchronizesDirectTexturePointersAndPaths)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    NLS::Engine::DeferredSceneRenderer renderer(driver, options);

    auto* fallbackShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/DeferredDecalFallback.hlsl");
    auto* sourceShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/LegacyDecalSource.hlsl");
    ASSERT_NE(fallbackShader, nullptr);
    ASSERT_NE(sourceShader, nullptr);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, fallbackShader);

    NLS::Render::RHITextureDesc textureDesc;
    textureDesc.format = NLS::Render::TextureFormat::RGBA8;
    auto firstTexture = NLS::Render::Texture2D::WrapExternal(
        std::make_shared<TestTexture>(textureDesc),
        1u,
        1u);
    auto secondTexture = NLS::Render::Texture2D::WrapExternal(
        std::make_shared<TestTexture>(textureDesc),
        1u,
        1u);
    ASSERT_NE(firstTexture, nullptr);
    ASSERT_NE(secondTexture, nullptr);

    NLS::Render::Material source(sourceShader);
    source.SetRawParameter("u_AlbedoMap", firstTexture.get());
    source.SetTextureResourcePath("u_AlbedoMap", ":Textures/DirectAlbedoA.ntx");
    source.SetRawParameter("u_OpacityMap", firstTexture.get());
    source.SetTextureResourcePath("u_OpacityMap", ":Textures/DirectOpacityA.ntx");

    auto* fallback =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source);
    ASSERT_NE(fallback, nullptr);
    const auto expectTexture = [&](const char* name, NLS::Render::Texture2D* expected, const char* path)
    {
        const auto* value = fallback->GetParameterBlock().TryGet(name);
        ASSERT_NE(value, nullptr);
        ASSERT_EQ(value->type(), typeid(NLS::Render::Texture2D*));
        EXPECT_EQ(std::any_cast<NLS::Render::Texture2D*>(*value), expected);
        EXPECT_EQ(fallback->GetTextureResourcePath(name), path);
    };
    expectTexture("u_AlbedoMap", firstTexture.get(), ":Textures/DirectAlbedoA.ntx");
    expectTexture("u_OpacityMap", firstTexture.get(), ":Textures/DirectOpacityA.ntx");

    source.SetRawParameter("u_AlbedoMap", secondTexture.get());
    source.SetTextureResourcePath("u_AlbedoMap", ":Textures/DirectAlbedoB.ntx");
    source.SetRawParameter("u_OpacityMap", secondTexture.get());
    source.SetTextureResourcePath("u_OpacityMap", ":Textures/DirectOpacityB.ntx");
    EXPECT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source),
        fallback);
    expectTexture("u_AlbedoMap", secondTexture.get(), ":Textures/DirectAlbedoB.ntx");
    expectTexture("u_OpacityMap", secondTexture.get(), ":Textures/DirectOpacityB.ntx");

    source.SetRawParameter("u_AlbedoMap", static_cast<NLS::Render::Texture2D*>(nullptr));
    source.ClearTextureResourcePath("u_AlbedoMap");
    source.SetRawParameter("u_OpacityMap", static_cast<NLS::Render::Texture2D*>(nullptr));
    source.ClearTextureResourcePath("u_OpacityMap");
    EXPECT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source),
        fallback);
    expectTexture("u_AlbedoMap", nullptr, "");
    expectTexture("u_OpacityMap", nullptr, "");

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);
    NLS::Render::Shader::DestroyForTesting(sourceShader);
    NLS::Render::Shader::DestroyForTesting(fallbackShader);
}

TEST(RendererFrameObjectBindingTests, DeferredDecalFallbackAliasPrecedenceOwnsPointerAndEmptyPath)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    NLS::Engine::DeferredSceneRenderer renderer(driver, options);

    auto* fallbackShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/DeferredDecalFallback.hlsl");
    auto* sourceShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/LegacyDecalSource.hlsl");
    ASSERT_NE(fallbackShader, nullptr);
    ASSERT_NE(sourceShader, nullptr);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, fallbackShader);

    NLS::Render::RHITextureDesc textureDesc;
    textureDesc.format = NLS::Render::TextureFormat::RGBA8;
    auto directTexture = NLS::Render::Texture2D::WrapExternal(
        std::make_shared<TestTexture>(textureDesc),
        1u,
        1u);
    auto aliasTexture = NLS::Render::Texture2D::WrapExternal(
        std::make_shared<TestTexture>(textureDesc),
        1u,
        1u);
    ASSERT_NE(directTexture, nullptr);
    ASSERT_NE(aliasTexture, nullptr);

    NLS::Render::Material source(sourceShader);
    source.SetRawParameter("u_AlbedoMap", directTexture.get());
    source.SetTextureResourcePath("u_AlbedoMap", ":Textures/DirectAlbedo.ntx");
    source.SetRawParameter("u_OpacityMap", directTexture.get());
    source.SetTextureResourcePath("u_OpacityMap", ":Textures/DirectOpacity.ntx");
    source.SetRawParameter("_BaseMap", aliasTexture.get());
    source.SetTextureResourcePath("_BaseMap", ":Textures/AliasAlbedo.ntx");
    source.SetRawParameter("_OpacityMap", aliasTexture.get());
    source.SetTextureResourcePath("_OpacityMap", ":Textures/AliasOpacity.ntx");

    auto* fallback =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source);
    ASSERT_NE(fallback, nullptr);
    const auto expectTexture = [&](const char* name, NLS::Render::Texture2D* expected, const char* path)
    {
        const auto* value = fallback->GetParameterBlock().TryGet(name);
        ASSERT_NE(value, nullptr);
        ASSERT_EQ(value->type(), typeid(NLS::Render::Texture2D*));
        EXPECT_EQ(std::any_cast<NLS::Render::Texture2D*>(*value), expected);
        EXPECT_EQ(fallback->GetTextureResourcePath(name), path);
    };
    expectTexture("u_AlbedoMap", aliasTexture.get(), ":Textures/AliasAlbedo.ntx");
    expectTexture("u_OpacityMap", aliasTexture.get(), ":Textures/AliasOpacity.ntx");

    source.ClearTextureResourcePath("_BaseMap");
    source.ClearTextureResourcePath("_OpacityMap");
    EXPECT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source),
        fallback);
    expectTexture("u_AlbedoMap", aliasTexture.get(), "");
    expectTexture("u_OpacityMap", aliasTexture.get(), "");

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);
    NLS::Render::Shader::DestroyForTesting(sourceShader);
    NLS::Render::Shader::DestroyForTesting(fallbackShader);
}

TEST(RendererFrameObjectBindingTests, DeferredDecalFallbackPreservesTransparentBlackBaseColor)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    NLS::Engine::DeferredSceneRenderer renderer(driver, options);

    auto* fallbackShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/DeferredDecalFallback.hlsl");
    auto* sourceShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/LegacyDecalSource.hlsl");
    ASSERT_NE(fallbackShader, nullptr);
    ASSERT_NE(sourceShader, nullptr);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, fallbackShader);

    NLS::Render::Material source(sourceShader);
    source.SetRawParameter("_BaseColor", NLS::Maths::Vector4{0.0f, 0.0f, 0.0f, 0.0f});
    auto* fallback =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source);
    ASSERT_NE(fallback, nullptr);
    const auto* albedo = fallback->GetParameterBlock().TryGet("u_Albedo");
    ASSERT_NE(albedo, nullptr);
    ASSERT_EQ(albedo->type(), typeid(NLS::Maths::Vector4));
    const auto& actual = std::any_cast<const NLS::Maths::Vector4&>(*albedo);
    EXPECT_FLOAT_EQ(actual.x, 0.0f);
    EXPECT_FLOAT_EQ(actual.y, 0.0f);
    EXPECT_FLOAT_EQ(actual.z, 0.0f);
    EXPECT_FLOAT_EQ(actual.w, 0.0f);

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);
    NLS::Render::Shader::DestroyForTesting(sourceShader);
    NLS::Render::Shader::DestroyForTesting(fallbackShader);
}

TEST(RendererFrameObjectBindingTests, DeferredDecalBuiltInFallbackDefaultsMissingAlbedoToWhite)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Engine::DeferredSceneRenderer renderer(driver);

    auto* fallbackShader =
        NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalShader(renderer);
    auto* sourceShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/LegacyDecalSourceWithoutAlbedo.hlsl");
    ASSERT_NE(fallbackShader, nullptr);
    ASSERT_NE(sourceShader, nullptr);

    NLS::Render::Material source(sourceShader);
    auto* fallback =
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source);
    ASSERT_NE(fallback, nullptr);
    const auto* albedo = fallback->GetParameterBlock().TryGet("u_Albedo");
    ASSERT_NE(albedo, nullptr);
    ASSERT_EQ(albedo->type(), typeid(NLS::Maths::Vector4));
    const auto& actual = std::any_cast<const NLS::Maths::Vector4&>(*albedo);
    EXPECT_FLOAT_EQ(actual.x, 1.0f);
    EXPECT_FLOAT_EQ(actual.y, 1.0f);
    EXPECT_FLOAT_EQ(actual.z, 1.0f);
    EXPECT_FLOAT_EQ(actual.w, 1.0f);

    NLS::Render::Shader::DestroyForTesting(sourceShader);
}

TEST(RendererFrameObjectBindingTests, DeferredDecalResolutionFailsClosedWithoutFallbackShader)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    NLS::Engine::DeferredSceneRenderer renderer(driver, options);

    auto* sourceShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/LegacyDecalSource.hlsl");
    ASSERT_NE(sourceShader, nullptr);
    NLS::Render::Material source(sourceShader);

    EXPECT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source),
        nullptr);
    EXPECT_TRUE(NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalMaterialCache(renderer).empty());

    NLS::Render::Shader::DestroyForTesting(sourceShader);
}

TEST(RendererFrameObjectBindingTests, DeferredPipelineReadinessDoesNotRequireOptionalDecalFallbackShader)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Engine::DeferredSceneRenderer renderer(driver);
    NLS::Engine::DeferredSceneRendererTestAccess::EnsureGBufferTargets(renderer, 64u, 64u);

    auto* decalShader = NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalShader(renderer);
    ASSERT_NE(decalShader, nullptr);
    EXPECT_TRUE(
        NLS::Engine::DeferredSceneRendererTestAccess::HasDeferredThreadedPipelineResourcesForTesting(
            renderer));

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);
    EXPECT_TRUE(
        NLS::Engine::DeferredSceneRendererTestAccess::HasDeferredThreadedPipelineResourcesForTesting(
            renderer));
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, decalShader);
}

TEST(RendererFrameObjectBindingTests, DeferredDecalFrameBoundaryRetainsResolveCacheAndResetsFrameStats)
{
    class FrameBoundaryRenderer final : public NLS::Engine::DeferredSceneRenderer
    {
    public:
        using DeferredSceneRenderer::DeferredSceneRenderer;
        void ResolveFrameBoundary(const NLS::Render::FrozenFrameDescriptor& frame)
        {
            NLS::Render::RenderSceneBuildData snapshot;
            DeferredThreadedCaptureInput capture;
            (void)ResolveThreadedSceneCapture(snapshot, capture, frame);
        }
    };
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    FrameBoundaryRenderer renderer(driver, options);

    auto* fallbackShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/DeferredDecalFallback.hlsl");
    auto* sourceShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/LegacyDecalSource.hlsl");
    ASSERT_NE(fallbackShader, nullptr);
    ASSERT_NE(sourceShader, nullptr);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, fallbackShader);
    NLS::Render::Material source(sourceShader);
    ASSERT_NE(
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source),
        nullptr);
    ASSERT_NE(
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source),
        nullptr);
    ASSERT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveCacheSize(
            renderer),
        1u);
    ASSERT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveHitCount(
            renderer),
        1u);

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
    renderer.BeginFrame(frameDescriptor);
    renderer.EndFrame();
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveHitCount(renderer), 1u);
    const auto frozenFrame = NLS::Render::FreezeFrameDescriptor(frameDescriptor);
    NLS::Tests::RunOnRenderThread([&]
    {
        renderer.ResolveFrameBoundary(frozenFrame);
    });

    EXPECT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveCacheSize(
            renderer),
        1u);
    EXPECT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveHitCount(
            renderer),
        0u);
    EXPECT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveMissCount(
            renderer),
        0u);
    EXPECT_EQ(
        NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalMaterialCache(renderer).size(),
        1u);

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);
    NLS::Render::Shader::DestroyForTesting(sourceShader);
    NLS::Render::Shader::DestroyForTesting(fallbackShader);
}

TEST(RendererFrameObjectBindingTests, DeferredDecalShaderDestroyReleasesFallbackMaterialsFirst)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    NLS::Engine::DeferredSceneRenderer renderer(driver, options);

    auto* fallbackShader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
        "App/Assets/Engine/Shaders/DeferredDecal.hlsl");
    auto* sourceShader = NLS::Render::Shader::CreateForTesting(
        "Tests/Shaders/LegacyDecalSource.hlsl");
    ASSERT_NE(fallbackShader, nullptr);
    ASSERT_NE(sourceShader, nullptr);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, fallbackShader);
    NLS::Render::Material source(sourceShader);
    ASSERT_NE(
        NLS::Engine::DeferredSceneRendererTestAccess::ResolveDeferredDecalDrawableMaterialForTesting(
            renderer,
            source),
        nullptr);
    ASSERT_FALSE(
        NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalMaterialCache(renderer).empty());

    bool observedBeforeDestroy = false;
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShaderDestroyProbe(
        renderer,
        [&]()
        {
            observedBeforeDestroy = true;
            EXPECT_TRUE(
                NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalMaterialCache(renderer).empty());
            EXPECT_EQ(
                NLS::Engine::DeferredSceneRendererTestAccess::GetFrameDeferredDecalMaterialResolveCacheSize(
                    renderer),
                0u);
            EXPECT_EQ(
                NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalShader(renderer),
                fallbackShader);
        });
    NLS::Engine::DeferredSceneRendererTestAccess::ReleaseDeferredDecalPipelineResourcesForTesting(renderer);

    EXPECT_TRUE(observedBeforeDestroy);
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalShader(renderer), nullptr);
    NLS::Render::Shader::DestroyForTesting(sourceShader);
}

TEST(RendererFrameObjectBindingTests, ThreadedDeferredDecalDrawUsesDeferredDecalPassAndPipelineState)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    NLS::Render::Framebuffer outputBuffer(64u, 64u);
    NLS::Engine::DeferredSceneRenderer renderer(driver);
    NLS::Render::Mesh sceneMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        {{0.0f, 0.0f, 0.0f}, 1.0f});

    static const std::string shaderPath = "Tests/Shaders/DeferredDecalRouting.shader";
    auto* forwardPassShader = CreateTestShaderLabGraphicsPass(
        shaderPath,
        "shader:DeferredDecalRouting/Forward#0",
        "Forward");
    auto* gbufferPassShader = CreateTestShaderLabGraphicsPass(
        shaderPath,
        "shader:DeferredDecalRouting/GBuffer#1",
        "GBuffer");
    auto* decalPassShader = CreateTestShaderLabGraphicsPass(
        shaderPath,
        "shader:DeferredDecalRouting/DeferredDecal#2",
        "DeferredDecal");
    ASSERT_NE(forwardPassShader, nullptr);
    ASSERT_NE(gbufferPassShader, nullptr);
    ASSERT_NE(decalPassShader, nullptr);

    NLS::Render::Material decalMaterial(forwardPassShader);
    decalMaterial.SetShaderLabSourcePath(shaderPath);
    decalMaterial.RegisterShaderLabPassShader(forwardPassShader);
    decalMaterial.RegisterShaderLabPassShader(gbufferPassShader);
    decalMaterial.RegisterShaderLabPassShader(decalPassShader);
    decalMaterial.SetSurfaceMode(NLS::Render::MaterialSurfaceMode::Decal);

    NLS::Engine::Scene scene;
    AddDecalMeshToScene(scene, sceneMesh, decalMaterial);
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
    frameDescriptor.outputBuffer = &outputBuffer;

    auto* fallbackShader =
        NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalShader(renderer);
    ASSERT_NE(fallbackShader, nullptr);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);
    auto observedScene = NLS::Tests::ObserveNextRenderSceneForTest(driver);
    ASSERT_NO_THROW(renderer.BeginFrame(frameDescriptor));
    ASSERT_NO_THROW(renderer.EndFrame());

    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
    ASSERT_EQ(observedScene.wait_for(std::chrono::seconds::zero()), std::future_status::ready);
    const auto package = observedScene.get();
    ASSERT_EQ(package.decalDrawCount, 1u);

    const auto expectedFragmentShader = decalPassShader->GetOrCreateExplicitShaderModule(
        explicitDevice,
        NLS::Render::ShaderCompilationStage::Pixel);
    ASSERT_NE(expectedFragmentShader, nullptr);
    const auto decalCommand = std::find_if(
        package.recordedDrawCommands.begin(),
        package.recordedDrawCommands.end(),
        [&](const auto& command)
        {
            return command.pipeline != nullptr &&
                command.pipeline->GetDesc().fragmentShader == expectedFragmentShader;
        });
    EXPECT_NE(decalCommand, package.recordedDrawCommands.end())
        << "Threaded decal capture must select the material's DeferredDecal LightMode pass.";
    if (decalCommand != package.recordedDrawCommands.end())
        ExpectDeferredDecalPipelineState(decalCommand->pipeline->GetDesc());

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, fallbackShader);
    NLS::Render::DriverTestAccess::DrainThreadedRendering(driver);
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(decalPassShader));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(gbufferPassShader));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(forwardPassShader));
}

TEST(RendererFrameObjectBindingTests, RenderCommandDeferredDecalDrawUsesDeferredDecalPassAndPipelineState)
{
    // Compiles the deferred decal pass through the real shader toolchain, so it
    // shares the native DXC requirement with the other deferred decal cases.
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    const ScopedDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 121u;
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    NLS::Render::Framebuffer outputBuffer(64u, 64u);
    NLS::Engine::DeferredSceneRenderer renderer(driver);
    NLS::Render::Mesh sceneMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        {{0.0f, 0.0f, 0.0f}, 1.0f});

    static const std::string shaderPath = "Tests/Shaders/DeferredDecalRouting.shader";
    auto* forwardPassShader = CreateTestShaderLabGraphicsPass(
        shaderPath,
        "shader:DeferredDecalRouting/Forward#0",
        "Forward");
    auto* gbufferPassShader = CreateTestShaderLabGraphicsPass(
        shaderPath,
        "shader:DeferredDecalRouting/GBuffer#1",
        "GBuffer");
    auto* decalPassShader = CreateTestShaderLabGraphicsPass(
        shaderPath,
        "shader:DeferredDecalRouting/DeferredDecal#2",
        "DeferredDecal");
    ASSERT_NE(forwardPassShader, nullptr);
    ASSERT_NE(gbufferPassShader, nullptr);
    ASSERT_NE(decalPassShader, nullptr);

    NLS::Render::Material decalMaterial(forwardPassShader);
    decalMaterial.SetShaderLabSourcePath(shaderPath);
    decalMaterial.RegisterShaderLabPassShader(forwardPassShader);
    decalMaterial.RegisterShaderLabPassShader(gbufferPassShader);
    decalMaterial.RegisterShaderLabPassShader(decalPassShader);
    decalMaterial.SetSurfaceMode(NLS::Render::MaterialSurfaceMode::Decal);

    NLS::Engine::Scene scene;
    AddDecalMeshToScene(scene, sceneMesh, decalMaterial);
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
    frameDescriptor.outputBuffer = &outputBuffer;

    auto* fallbackShader =
        NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalShader(renderer);
    ASSERT_NE(fallbackShader, nullptr);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);
    ASSERT_NO_THROW(renderer.BeginFrame(frameDescriptor));
    ASSERT_NO_THROW(renderer.DrawFrame());
    ASSERT_NO_THROW(renderer.EndFrame());
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    const auto expectedFragmentShader = decalPassShader->GetOrCreateExplicitShaderModule(
        explicitDevice,
        NLS::Render::ShaderCompilationStage::Pixel);
    ASSERT_NE(expectedFragmentShader, nullptr);
    const auto decalPipeline = std::find_if(
        explicitDevice->graphicsPipelineDescs.begin(),
        explicitDevice->graphicsPipelineDescs.end(),
        [&](const auto& desc)
        {
            return desc.fragmentShader == expectedFragmentShader;
        });
    EXPECT_NE(decalPipeline, explicitDevice->graphicsPipelineDescs.end())
        << "Render-command decal capture must select the material's DeferredDecal LightMode pass.";
    if (decalPipeline != explicitDevice->graphicsPipelineDescs.end())
        ExpectDeferredDecalPipelineState(*decalPipeline);

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, fallbackShader);
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(decalPassShader));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(gbufferPassShader));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(forwardPassShader));
}

TEST(RendererFrameObjectBindingTests, ThreadedDeferredDecalMissingFallbackSkipsOnlyUnresolvedDecal)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    NLS::Render::Framebuffer outputBuffer(64u, 64u);
    NLS::Engine::DeferredSceneRenderer renderer(driver);
    auto* gbufferShader = NLS::Engine::DeferredSceneRendererTestAccess::GetGBufferShader(renderer);
    auto* decalShader = NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalShader(renderer);
    ASSERT_NE(gbufferShader, nullptr);
    ASSERT_NE(decalShader, nullptr);

    NLS::Render::Mesh sceneMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        {{0.0f, 0.0f, 0.0f}, 1.0f});
    NLS::Render::Material decalMaterial(gbufferShader);
    decalMaterial.SetSurfaceMode(NLS::Render::MaterialSurfaceMode::Decal);
    NLS::Engine::Scene scene;
    AddDecalMeshToScene(scene, sceneMesh, decalMaterial);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene,
        std::nullopt,
        nullptr
    });
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;
    frameDescriptor.outputBuffer = &outputBuffer;

    auto preparedScene = NLS::Tests::ObserveNextRenderSceneForTest(driver);
    ASSERT_NO_THROW(renderer.BeginFrame(frameDescriptor));
    ASSERT_NO_THROW(renderer.EndFrame());

    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
    ASSERT_EQ(preparedScene.wait_for(std::chrono::seconds(0)), std::future_status::ready);
    const auto package = preparedScene.get();
    EXPECT_EQ(package.decalDrawCount, 0u);
    EXPECT_EQ(package.recordedDrawCommands.size(), 1u);

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, decalShader);
}

TEST(RendererFrameObjectBindingTests, RenderCommandDeferredDecalMissingFallbackSkipsOnlyUnresolvedDecal)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    const ScopedDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 122u;
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    NLS::Render::Framebuffer outputBuffer(64u, 64u);
    NLS::Engine::DeferredSceneRenderer renderer(driver);
    auto* gbufferShader = NLS::Engine::DeferredSceneRendererTestAccess::GetGBufferShader(renderer);
    auto* decalShader = NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalShader(renderer);
    ASSERT_NE(gbufferShader, nullptr);
    ASSERT_NE(decalShader, nullptr);

    NLS::Render::Mesh sceneMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        {{0.0f, 0.0f, 0.0f}, 1.0f});
    NLS::Render::Material decalMaterial(gbufferShader);
    decalMaterial.SetSurfaceMode(NLS::Render::MaterialSurfaceMode::Decal);
    NLS::Engine::Scene scene;
    AddDecalMeshToScene(scene, sceneMesh, decalMaterial);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene,
        std::nullopt,
        nullptr
    });
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;
    frameDescriptor.outputBuffer = &outputBuffer;

    ASSERT_NO_THROW(renderer.BeginFrame(frameDescriptor));
    ASSERT_NO_THROW(renderer.DrawFrame());
    ASSERT_NO_THROW(renderer.EndFrame());

    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
    EXPECT_FALSE(explicitDevice->graphicsPipelineDescs.empty());
    const auto unresolvedDecalFragment = gbufferShader->GetOrCreateExplicitShaderModule(
        explicitDevice,
        NLS::Render::ShaderCompilationStage::Pixel);
    ASSERT_NE(unresolvedDecalFragment, nullptr);
    EXPECT_EQ(
        std::count_if(
            explicitDevice->graphicsPipelineDescs.begin(),
            explicitDevice->graphicsPipelineDescs.end(),
            [&](const auto& desc)
            {
                return desc.fragmentShader == unresolvedDecalFragment;
            }),
        0u);
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, decalShader);
}

TEST(RendererFrameObjectBindingTests, ThreadedDeferredFrameWithoutDecalsPublishesWhenFallbackShaderMissing)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    NLS::Render::Framebuffer outputBuffer(64u, 64u);
    NLS::Engine::DeferredSceneRenderer renderer(driver);
    auto* gbufferShader = NLS::Engine::DeferredSceneRendererTestAccess::GetGBufferShader(renderer);
    auto* decalShader = NLS::Engine::DeferredSceneRendererTestAccess::GetDeferredDecalShader(renderer);
    ASSERT_NE(gbufferShader, nullptr);
    ASSERT_NE(decalShader, nullptr);

    NLS::Render::Mesh sceneMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        {{0.0f, 0.0f, 0.0f}, 1.0f});
    NLS::Render::Material opaqueMaterial(gbufferShader);
    NLS::Engine::Scene scene;
    AddOpaqueMeshToScene(scene, sceneMesh, opaqueMaterial);
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene,
        std::nullopt,
        nullptr
    });
    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, nullptr);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;
    frameDescriptor.outputBuffer = &outputBuffer;

    auto preparedScene = NLS::Tests::ObserveNextRenderSceneForTest(driver);
    ASSERT_NO_THROW(renderer.BeginFrame(frameDescriptor));
    ASSERT_NO_THROW(renderer.EndFrame());

    EXPECT_EQ(preparedScene.wait_for(std::chrono::seconds(0)), std::future_status::timeout);
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
    ASSERT_EQ(preparedScene.wait_for(std::chrono::seconds(0)), std::future_status::ready);
    const auto package = preparedScene.get();
    EXPECT_EQ(package.opaqueDrawCount, 1u);
    EXPECT_EQ(package.decalDrawCount, 0u);

    NLS::Engine::DeferredSceneRendererTestAccess::SetDeferredDecalShader(renderer, decalShader);
}

TEST(RendererFrameObjectBindingTests, ThreadedDeferredFramePublishFailsClosedWhenLightingDrawIsMissing)
{
    NLS::Render::RenderSceneBuildData snapshot;
    snapshot.visibleOpaqueDrawCount = 1u;
    snapshot.visibleDecalDrawCount = 1u;
    snapshot.visibleTransparentDrawCount = 1u;
    snapshot.visibleSkyboxDrawCount = 1u;

    EXPECT_TRUE(
        NLS::Engine::DeferredSceneRendererTestAccess::ShouldSkipThreadedDeferredFramePublishForTesting(
            snapshot,
            1u,
            1u,
            0u,
            1u));
    EXPECT_FALSE(
        NLS::Engine::DeferredSceneRendererTestAccess::ShouldSkipThreadedDeferredFramePublishForTesting(
            snapshot,
            1u,
            1u,
            1u,
            1u));
}

TEST(RendererFrameObjectBindingTests, ThreadedDeferredFramePublishFailsClosedWhenAnySceneQueueIsPartial)
{
    NLS::Render::RenderSceneBuildData snapshot;
    snapshot.visibleOpaqueDrawCount = 2u;
    snapshot.visibleDecalDrawCount = 2u;
    snapshot.visibleTransparentDrawCount = 2u;

    EXPECT_TRUE(
        NLS::Engine::DeferredSceneRendererTestAccess::ShouldSkipThreadedDeferredFramePublishForTesting(
            snapshot,
            1u,
            2u,
            1u,
            2u));
    EXPECT_TRUE(
        NLS::Engine::DeferredSceneRendererTestAccess::ShouldSkipThreadedDeferredFramePublishForTesting(
            snapshot,
            2u,
            1u,
            1u,
            2u));
    EXPECT_TRUE(
        NLS::Engine::DeferredSceneRendererTestAccess::ShouldSkipThreadedDeferredFramePublishForTesting(
            snapshot,
            2u,
            2u,
            1u,
            1u));
    EXPECT_FALSE(
        NLS::Engine::DeferredSceneRendererTestAccess::ShouldSkipThreadedDeferredFramePublishForTesting(
            snapshot,
            2u,
            2u,
            1u,
            2u));
}

TEST(RendererFrameObjectBindingTests, ThreadedDeferredSnapshotSynchronizationClampsTransparentToRecordedRemainder)
{
    NLS::Render::RenderSceneBuildData snapshot;
    snapshot.visibleOpaqueDrawCount = 2u;
    snapshot.visibleDecalDrawCount = 2u;
    snapshot.visibleTransparentDrawCount = 2u;
    snapshot.recordedDrawCommands.resize(4u);

    NLS::Engine::DeferredSceneRendererTestAccess::SynchronizeThreadedDeferredSnapshotForTesting(
        snapshot,
        2u,
        1u,
        1u,
        2u);

    EXPECT_EQ(snapshot.visibleOpaqueDrawCount, 2u);
    EXPECT_EQ(snapshot.visibleDecalDrawCount, 1u);
    EXPECT_EQ(snapshot.visibleTransparentDrawCount, 0u);
}

TEST(RendererFrameObjectBindingTests, ThreadedPreparedBindingSetCreationUsesBoundFrameDescriptorAllocator)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 7u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(16u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);

    const NLS::Render::ScopedFrameResourceContext frameResources(driver, 0u);
    NLS::Render::RHIBindingSetDesc desc;
    desc.debugName = "ThreadedPreparedBindings";
    desc.entries.resize(2u);
    desc.entries[0].binding = 0u;
    desc.entries[0].type = NLS::Render::BindingType::UniformBuffer;
    desc.entries[1].binding = 1u;
    desc.entries[1].type = NLS::Render::BindingType::Texture;

    const auto bindingSet = NLS::Render::DriverRendererAccess::CreateExplicitBindingSet(
        driver,
        desc,
        NLS::Render::DescriptorAllocationLifetime::Persistent);
    ASSERT_NE(bindingSet, nullptr);

    const auto descriptorStats = frameContext.descriptorAllocator->GetStats();
    EXPECT_EQ(descriptorStats.persistentUsed, 2u);
}

TEST(RendererFrameObjectBindingTests, FrameResourceContextRestoresNestedScopeAfterException)
{
    using namespace NLS::Render;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 2u;
    Driver driver(settings);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    DriverTestAccess::SetExplicitDevice(driver, std::make_shared<TestExplicitDevice>());
    DriverTestAccess::EnsureFrameContext(driver, 1u);
    const auto first = DriverTestAccess::EnsureFrameContext(driver, 0u).descriptorAllocator;
    const auto second = DriverTestAccess::EnsureFrameContext(driver, 1u).descriptorAllocator;
    ASSERT_NE(first, second);
    EXPECT_EQ(DriverRendererAccess::GetActiveDescriptorAllocator(driver), nullptr);
    {
        const ScopedFrameResourceContext outer(driver, 0u);
        EXPECT_EQ(NLS::Render::Detail::GetActiveFrameContext(*DriverTestAccess::GetImplForTesting(driver)),
            &DriverTestAccess::EnsureFrameContext(driver, 0u));
        EXPECT_EQ(DriverRendererAccess::GetActiveDescriptorAllocator(driver), first);
        EXPECT_THROW((ScopedFrameResourceContext(driver, 2u)), std::out_of_range);
        EXPECT_EQ(DriverRendererAccess::GetActiveFrameContextSlotIndex(driver), 0u);
        try
        {
            const ScopedFrameResourceContext inner(driver, 1u);
            EXPECT_EQ(NLS::Render::Detail::GetActiveFrameContext(*DriverTestAccess::GetImplForTesting(driver)),
                &DriverTestAccess::EnsureFrameContext(driver, 1u));
            EXPECT_EQ(DriverRendererAccess::GetActiveDescriptorAllocator(driver), second);
            throw std::runtime_error("capture failed");
        }
        catch (const std::runtime_error&) {}
        EXPECT_EQ(DriverRendererAccess::GetActiveFrameContextSlotIndex(driver), 0u);
        EXPECT_EQ(DriverRendererAccess::GetActiveDescriptorAllocator(driver), first);
    }
    EXPECT_FALSE(DriverRendererAccess::GetActiveFrameContextSlotIndex(driver).has_value());
    EXPECT_EQ(DriverRendererAccess::GetActiveDescriptorAllocator(driver), nullptr);
    EXPECT_EQ(NLS::Render::Detail::GetActiveFrameContext(*DriverTestAccess::GetImplForTesting(driver)), nullptr);
}

TEST(RendererFrameObjectBindingTests, FrameResourceContextIsolatesConcurrentBindingAllocations)
{
    using namespace NLS::Render;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 2u;
    Driver driver(settings);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    DriverTestAccess::SetExplicitDevice(driver, std::make_shared<TestExplicitDevice>());
    auto& first = DriverTestAccess::EnsureFrameContext(driver, 0u);
    auto& second = DriverTestAccess::EnsureFrameContext(driver, 1u);
    first.frameIndex = 7u;
    second.frameIndex = 9u;
    first.descriptorAllocator->BeginFrame(7u);
    second.descriptorAllocator->BeginFrame(9u);
    std::promise<void> release;
    const auto start = release.get_future().share();
    const auto capture = [&](const size_t slot)
    {
        const ScopedFrameResourceContext resources(driver, slot);
        start.wait();
        EXPECT_EQ(DriverRendererAccess::GetActiveFrameContextSlotIndex(driver), slot);
        NLS::Render::RHIBindingSetDesc desc;
        desc.entries.resize(slot + 1u);
        return DriverRendererAccess::CreateExplicitBindingSet(
            driver, desc, NLS::Render::DescriptorAllocationLifetime::TransientFrame);
    };
    auto firstCapture = std::async(std::launch::async, capture, 0u);
    auto secondCapture = std::async(std::launch::async, capture, 1u);
    release.set_value();
    ASSERT_NE(firstCapture.get(), nullptr);
    ASSERT_NE(secondCapture.get(), nullptr);
    EXPECT_EQ(first.descriptorAllocator->GetStats().transientUsed, 1u);
    EXPECT_EQ(second.descriptorAllocator->GetStats().transientUsed, 2u);
    first.descriptorAllocator->BeginFrame(8u);
    EXPECT_EQ(first.descriptorAllocator->GetStats().transientUsed, 0u);
    EXPECT_EQ(second.descriptorAllocator->GetStats().transientUsed, 2u);
    second.descriptorAllocator->BeginFrame(10u);
    EXPECT_EQ(second.descriptorAllocator->GetStats().transientUsed, 0u);
}

TEST(RendererFrameObjectBindingTests, UnboundWorkerDoesNotBorrowGameFrameReservation)
{
    using namespace NLS::Render;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    const ScopedGameThread gameThread;
    DriverTestAccess::SetExplicitDevice(driver, std::make_shared<TestExplicitDevice>());
    const auto reserved = DriverRendererAccess::ReserveReusableFrameContextSlotIndexForPreparedPublication(driver);
    ASSERT_TRUE(reserved.has_value());
    EXPECT_NE(DriverRendererAccess::GetActiveDescriptorAllocator(driver), nullptr);
    auto allocator = std::async(std::launch::async, [&]
    {
        return DriverRendererAccess::GetActiveDescriptorAllocator(driver);
    });
    EXPECT_EQ(allocator.get(), nullptr);
    EXPECT_TRUE(DriverRendererAccess::ReleaseReservedFrameContextSlotIndex(driver, *reserved));
    EXPECT_EQ(DriverRendererAccess::GetActiveDescriptorAllocator(driver), nullptr);
}

TEST(RendererFrameObjectBindingTests, MaterialTextureResourcePathsAdvanceBindingRevision)
{
    NLS::Render::Material material;
    const auto initialRevision = material.GetBindingRevision();

    material.SetTextureResourcePath("u_AlbedoMap", ":Textures/First.ntx");
    const auto firstPathRevision = material.GetBindingRevision();
    EXPECT_GT(firstPathRevision, initialRevision);

    material.SetTextureResourcePath("u_AlbedoMap", ":Textures/First.ntx");
    EXPECT_EQ(material.GetBindingRevision(), firstPathRevision);

    material.SetTextureResourcePath("u_AlbedoMap", ":Textures/Second.ntx");
    const auto changedPathRevision = material.GetBindingRevision();
    EXPECT_GT(changedPathRevision, firstPathRevision);

    material.ClearTextureResourcePath("u_AlbedoMap");
    EXPECT_GT(material.GetBindingRevision(), changedPathRevision);
}

TEST(RendererFrameObjectBindingTests, MaterialPipelineStateOverridesEqualityDistinguishesExplicitEmptyColorFormats)
{
    NLS::Render::MaterialPipelineStateOverrides implicitFormats;
    NLS::Render::MaterialPipelineStateOverrides explicitEmptyFormats;
    explicitEmptyFormats.SetColorFormats(std::span<const NLS::Render::TextureFormat>{});

    EXPECT_NE(implicitFormats, explicitEmptyFormats);
    EXPECT_NE(implicitFormats.GetHash(), explicitEmptyFormats.GetHash());
}

TEST(RendererFrameObjectBindingTests, RhiDeviceCacheIdentityDoesNotReusePointerIdentity)
{
    auto firstDevice = std::make_shared<TestExplicitDevice>();
    auto secondDevice = std::make_shared<TestExplicitDevice>();

    EXPECT_NE(firstDevice->GetCacheIdentity(), 0u);
    EXPECT_NE(secondDevice->GetCacheIdentity(), 0u);
    EXPECT_NE(firstDevice->GetCacheIdentity(), secondDevice->GetCacheIdentity());
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(RendererFrameObjectBindingTests, PreparedDrawReusesMalformedShaderNegativeCacheAcrossDrawablesAndFrames)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 39u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateReflectionOnlyImportedShader(
        "Tests/Synthetic/PreparedMalformedIndexed.hlsl",
        MakeIndexedObjectDataReflection(true, sizeof(uint32_t)),
        "shader:prepared-malformed-indexed");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    material.SetGPUInstances(1);

    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.depthTest = true;
    overrides.depthWrite = true;
    overrides.colorWrite = true;
    overrides.hasDepthAttachment = false;

    NLS::Render::Drawable firstDrawable;
    firstDrawable.material = &material;
    firstDrawable.mesh = &mesh;
    firstDrawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    firstDrawable.instanceCount = 1u;
    firstDrawable.vertexCount = 3u;

    auto secondDrawable = firstDrawable;
    secondDrawable.vertexStart = 1u;
    secondDrawable.vertexCount = 2u;

    renderer.BeginFrame(frameDescriptor);
    EXPECT_FALSE(renderer.CaptureDrawForTesting(
        firstDrawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    EXPECT_FALSE(renderer.CaptureDrawForTesting(
        secondDrawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    renderer.EndFrame();

    frameContext.frameIndex = 40u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    EXPECT_FALSE(renderer.CaptureDrawForTesting(
        firstDrawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    renderer.EndFrame();

    EXPECT_EQ(explicitDevice->pipelineLayoutCreateCalls, 0u);
    EXPECT_EQ(material.GetIndexedObjectDataShaderValidationCountForTesting(), 1u);
    ASSERT_EQ(material.GetLastExplicitBindingDiagnostics().size(), 1u);
    EXPECT_EQ(material.GetLastExplicitBindingDiagnostics().front().bindingName, "ObjectIndexConstants");
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), 0u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}
#endif

TEST(RendererFrameObjectBindingTests, PreparedRecordedDrawStaticBaseCacheReusesPipelineMaterialAndMeshOnly)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 41u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    auto provider = std::make_unique<PreparedBindingProbeProvider>(renderer);
    auto* providerPtr = provider.get();
    renderer.SetFrameObjectBindingProvider(std::move(provider));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    renderer.BeginFrame(frameDescriptor);

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    material.SetGPUInstances(7);
    NLS::Render::Material overrideMaterial(shader);
    overrideMaterial.SetGPUInstances(7);

    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.depthTest = true;
    overrides.depthWrite = true;
    overrides.colorWrite = true;
    overrides.hasDepthAttachment = false;

    NLS::Render::Drawable firstDrawable;
    firstDrawable.material = &material;
    firstDrawable.mesh = &mesh;
    firstDrawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    firstDrawable.instanceCount = 2u;
    firstDrawable.vertexStart = 0u;
    firstDrawable.vertexCount = 2u;
    firstDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Translation({ 1.0f, 2.0f, 3.0f }),
        NLS::Maths::Matrix4::Identity
    });
    firstDrawable.AddDescriptor<CopyTrackedDrawableDescriptor>(CopyTrackedDrawableDescriptor{ 17 });

    NLS::Render::Drawable secondDrawable;
    secondDrawable.material = &material;
    secondDrawable.mesh = &mesh;
    secondDrawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    secondDrawable.instanceCount = 5u;
    secondDrawable.vertexStart = 1u;
    secondDrawable.vertexCount = 1u;
    secondDrawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Translation({ 4.0f, 5.0f, 6.0f }),
        NLS::Maths::Matrix4::Identity
    });

    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        firstDrawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        secondDrawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    CopyTrackedDrawableDescriptor::copyCount = 0u;
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        firstDrawable,
        overrideMaterial,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    EXPECT_EQ(CopyTrackedDrawableDescriptor::copyCount, 0u);
    EXPECT_EQ(providerPtr->lastPreparedMaterial, &overrideMaterial);

    const auto snapshot = renderer.CaptureSceneBuildDataForTesting();
    ASSERT_TRUE(snapshot.has_value());
    ASSERT_EQ(snapshot->recordedDrawCommands.size(), 3u);
    EXPECT_EQ(snapshot->recordedDrawCommands[0].instanceCount, 2u);
    EXPECT_EQ(snapshot->recordedDrawCommands[0].vertexStart, 0u);
    EXPECT_EQ(snapshot->recordedDrawCommands[0].vertexCount, 2u);
    EXPECT_EQ(snapshot->recordedDrawCommands[1].instanceCount, 5u);
    EXPECT_EQ(snapshot->recordedDrawCommands[1].vertexStart, 1u);
    EXPECT_EQ(snapshot->recordedDrawCommands[1].vertexCount, 1u);
    EXPECT_NE(snapshot->recordedDrawCommands[0].objectBindingSet, nullptr);
    EXPECT_NE(snapshot->recordedDrawCommands[1].objectBindingSet, nullptr);
    EXPECT_NE(snapshot->recordedDrawCommands[0].objectBindingSet, snapshot->recordedDrawCommands[1].objectBindingSet);
    EXPECT_EQ(snapshot->recordedDrawCommands[0].pipeline, snapshot->recordedDrawCommands[1].pipeline);
    EXPECT_EQ(snapshot->recordedDrawCommands[0].materialBindingSet, snapshot->recordedDrawCommands[1].materialBindingSet);
    EXPECT_EQ(snapshot->recordedDrawCommands[0].mesh, snapshot->recordedDrawCommands[1].mesh);
    EXPECT_NE(snapshot->recordedDrawCommands[0].frameBindingSet, nullptr);
    // Preserve the provider's binding for each capture instead of substituting
    // the first draw's binding from renderer-wide mutable state.
    EXPECT_NE(snapshot->recordedDrawCommands[0].frameBindingSet, snapshot->recordedDrawCommands[1].frameBindingSet);
    EXPECT_NE(snapshot->recordedDrawCommands[0].frameBindingSet, snapshot->recordedDrawCommands[2].frameBindingSet);
    EXPECT_EQ(snapshot->recordedDrawCommands[2].instanceCount, 2u);
    EXPECT_EQ(snapshot->recordedDrawCommands[2].mesh, snapshot->recordedDrawCommands[0].mesh);
    EXPECT_NE(snapshot->recordedDrawCommands[2].materialBindingSet, snapshot->recordedDrawCommands[0].materialBindingSet);
    EXPECT_EQ(providerPtr->prepareDrawCount, 3u);
    EXPECT_EQ(providerPtr->captureFrameBindingSetCount, 3u);
    EXPECT_EQ(providerPtr->captureBindingSetCount, 3u);

    renderer.EndFrame();
    const auto& frameInfo = renderer.GetFrameInfo();
    EXPECT_EQ(frameInfo.preparedRecordedDrawStaticBaseCacheMissCount, 2u);
    EXPECT_EQ(frameInfo.preparedRecordedDrawStaticBaseCacheHitCount, 1u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(RendererFrameObjectBindingTests, BatchDrawTemplateRefreshesBindingsAcrossFramesAndRejectsFrameOwnedTemplates)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;
    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, device);
    auto& context = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    context.frameIndex = 41u;
    context.commandBuffer = nullptr;
    context.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(context.descriptorAllocator, nullptr);
    context.descriptorAllocator->BeginFrame(context.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> resources(std::in_place, driver, 0u);
    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    auto provider = std::make_unique<PreparedBindingProbeProvider>(renderer);
    auto* providerPtr = provider.get();
    renderer.SetFrameObjectBindingProvider(std::move(provider));
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frame;
    frame.renderWidth = 256u;
    frame.renderHeight = 144u;
    frame.camera = &camera;
    renderer.BeginFrame(frame);
    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh mesh(MakeTriangleVertices(), {}, 0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &mesh;
    drawable.instanceCount = 1u;
    RecordedDrawCacheProbeSceneRenderer::PreparedDrawForTesting drawTemplate, first, second;
    ASSERT_TRUE(renderer.PrepareDrawResourcesForTesting(drawable, drawTemplate));
    providerPtr->objectIndexOverride = 3u;
    ASSERT_TRUE(renderer.CaptureTemplateForTesting(drawable, material, drawTemplate, first));
    ASSERT_NE(first.frameBindingSet, nullptr);
    ASSERT_NE(first.objectBindingSet, nullptr);
    EXPECT_TRUE(first.usesObjectIndex);
    EXPECT_EQ(first.objectConstants.objectIndex, 3u);
    renderer.EndFrame();
    context.frameIndex = 42u;
    context.descriptorAllocator->BeginFrame(context.frameIndex);
    renderer.BeginFrame(frame);
    providerPtr->objectIndexOverride = 9u;
    ASSERT_TRUE(renderer.CaptureTemplateForTesting(drawable, material, drawTemplate, second));
    EXPECT_NE(second.frameBindingSet, first.frameBindingSet);
    EXPECT_NE(second.objectBindingSet, first.objectBindingSet);
    EXPECT_EQ(second.objectConstants.objectIndex, 9u);
    EXPECT_EQ(first.objectConstants.objectIndex, 3u);
    EXPECT_EQ(second.pipeline, first.pipeline);
    EXPECT_EQ(second.materialBindingSet, first.materialBindingSet);
    EXPECT_EQ(second.mesh, first.mesh);
    EXPECT_EQ(drawTemplate.frameBindingSet, nullptr);
    EXPECT_EQ(drawTemplate.objectBindingSet, nullptr);
    EXPECT_EQ(providerPtr->prepareDrawCount, 2u);
	providerPtr->objectIndexOverride.reset();
	RecordedDrawCacheProbeSceneRenderer::PreparedDrawForTesting legacy;
	ASSERT_TRUE(renderer.CaptureTemplateForTesting(drawable, material, drawTemplate, legacy));
	EXPECT_FALSE(legacy.usesObjectIndex);
	EXPECT_NE(legacy.frameBindingSet, second.frameBindingSet);
	EXPECT_NE(legacy.objectBindingSet, second.objectBindingSet);
	EXPECT_EQ(providerPtr->prepareDrawCount, 3u);
    EXPECT_FALSE(renderer.CaptureTemplateForTesting(drawable, material, first, second));
    EXPECT_EQ(providerPtr->prepareDrawCount, 3u);
    renderer.EndFrame();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    resources.reset();
}

TEST(RendererFrameObjectBindingTests, PreparedDrawCacheMaintenanceWaitsForRecordingAndKeepsDrawResourcesAlive)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, device);
    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(1u);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frame;
    frame.renderWidth = 256u;
    frame.renderHeight = 144u;
    frame.camera = &camera;
    renderer.BeginFrame(frame);

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh mesh(
        MakeTriangleVertices(), {}, 0u, NLS::Render::MeshBufferUploadMode::CpuToGpu);
    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &mesh;
    drawable.instanceCount = 1u;
    drawable.vertexCount = 3u;

    std::promise<void> pipelineEntered;
    auto pipelineEnteredEvent = pipelineEntered.get_future();
    std::promise<void> releasePipeline;
    auto releasePipelineEvent = releasePipeline.get_future().share();
    device->onGraphicsPipelineCreate = [&]()
    {
        pipelineEntered.set_value();
        releasePipelineEvent.wait();
    };

    RecordedDrawCacheProbeSceneRenderer::PreparedDrawForTesting preparedDraw;
    auto prepare = std::async(std::launch::async, [&]()
    {
        return renderer.PrepareDrawResourcesForTesting(drawable, preparedDraw);
    });
    const auto entered = pipelineEnteredEvent.wait_for(std::chrono::seconds(2));
    if (entered != std::future_status::ready)
    {
        releasePipeline.set_value();
        prepare.get();
    }
    ASSERT_EQ(entered, std::future_status::ready);

    std::promise<void> maintenanceStarted;
    auto maintenanceStartedEvent = maintenanceStarted.get_future();
    auto maintenance = std::async(std::launch::async, [&]()
    {
        maintenanceStarted.set_value();
        renderer.AdvancePreparedRecordedDrawStaticBaseCacheForTesting(
            renderer.GetPreparedRecordedDrawStaticBaseCacheMaxFrameAgeForTesting() + 1u);
        renderer.ClearPreparedRecordedDrawStaticBaseCacheForTesting();
    });
    maintenanceStartedEvent.wait();
    const auto maintenanceWhileRecording = maintenance.wait_for(std::chrono::milliseconds(100));
    releasePipeline.set_value();
    const bool prepared = prepare.get();
    maintenance.get();
    device->onGraphicsPipelineCreate = {};

    EXPECT_EQ(maintenanceWhileRecording, std::future_status::timeout);
    ASSERT_TRUE(prepared);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), 0u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting(), 0u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting(), 0u);
    ASSERT_NE(preparedDraw.pipeline, nullptr);
    EXPECT_EQ(preparedDraw.pipeline->GetDesc().debugName, device->lastGraphicsPipelineDesc.debugName);
    ASSERT_NE(preparedDraw.materialBindingSet, nullptr);
    ASSERT_NE(preparedDraw.mesh, nullptr);

    RecordedDrawCacheProbeSceneRenderer::PreparedDrawForTesting nextDraw;
    ASSERT_TRUE(renderer.PrepareDrawResourcesForTesting(drawable, nextDraw));
    ASSERT_TRUE(renderer.PrepareDrawResourcesForTesting(drawable, nextDraw));
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), 1u);
    renderer.ClearPreparedRecordedDrawStaticBaseCacheForTesting();
    EXPECT_NE(nextDraw.pipeline, nullptr);
    renderer.AbortFrameForBackgroundPreview();
    NLS::Render::ABaseRenderer::EndGlobalFrameForBackgroundPreview();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}
#endif

TEST(RendererFrameObjectBindingTests, PreparedDrawUsesCapturedFrameAfterTheGameThreadChangesOutputAttachments)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);
    auto& frameContext = DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = std::make_shared<TestCommandBuffer>();
    frameContext.descriptorAllocator = CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(1u);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RHITextureDesc color;
    color.format = TextureFormat::RGBA16F;
    color.sampleCount = 4u;
    RHITextureDesc depth;
    depth.format = TextureFormat::Depth32F;
    depth.sampleCount = 4u;
    Camera camera;
    FrameDescriptor frame;
    frame.renderWidth = 64u;
    frame.renderHeight = 64u;
    frame.camera = &camera;
    frame.outputColorTexture = std::make_shared<TestTexture>(color);
    frame.outputDepthStencilTexture = std::make_shared<TestTexture>(depth);
    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    renderer.BeginFrame(frame);
    const auto frozen = NLS::Render::FreezeFrameDescriptor(frame);
    auto pipeline = renderer.CreatePipelineState();
    pipeline.depthWriting = false;
    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    Material material(shader);
    Mesh mesh(MakeTriangleVertices(), {}, 0u, MeshBufferUploadMode::CpuToGpu);
    Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &mesh;
    drawable.instanceCount = 1u;
    drawable.vertexCount = 3u;

    std::promise<void> scopeEntered;
    auto scopeEnteredEvent = scopeEntered.get_future();
    std::promise<void> frameChanged;
    auto frameChangedEvent = frameChanged.get_future().share();
    auto record = std::async(std::launch::async, [&]()
    {
        RecordedDrawCacheProbeSceneRenderer::PreparedFrameScopeForTesting scope(renderer, frozen.descriptor, pipeline);
        scopeEntered.set_value();
        frameChangedEvent.wait();
        EXPECT_EQ(renderer.GetFrameDescriptor().renderWidth, 64u);
        EXPECT_EQ(renderer.GetFrameDescriptor().camera, frozen.camera.get());
        EXPECT_FALSE(renderer.CreatePipelineState().depthWriting);
        EXPECT_TRUE(renderer.IsFrameActive());
        RecordedDrawCacheProbeSceneRenderer::PreparedDrawForTesting psoDraw;
        const bool psoPrepared = renderer.PrepareDrawResourcesForTesting(renderer.CreatePipelineState(), drawable, psoDraw);
        EXPECT_EQ(psoDraw.commandBuffer, nullptr);
        if (psoPrepared)
        {
            const auto& layout = psoDraw.pipeline->GetDesc().renderTargetLayout;
            EXPECT_EQ(layout.colorFormats, std::vector<TextureFormat> { TextureFormat::RGBA16F });
            EXPECT_TRUE(layout.hasDepth);
            EXPECT_EQ(layout.depthFormat, TextureFormat::Depth32F);
            EXPECT_EQ(layout.sampleCount, 4u);
        }
        RecordedDrawCacheProbeSceneRenderer::PreparedDrawForTesting overrideDraw;
        const bool overridesPrepared = renderer.PrepareDrawResourcesForTesting(drawable, overrideDraw);
        if (overridesPrepared)
            EXPECT_EQ(overrideDraw.pipeline->GetDesc().renderTargetLayout.sampleCount, 4u);
        return psoPrepared && overridesPrepared;
    });
    scopeEnteredEvent.wait();
    renderer.AbortFrameForBackgroundPreview();
    ABaseRenderer::EndGlobalFrameForBackgroundPreview();
    frame.renderWidth = 128u;
    frame.renderHeight = 128u;
    color.format = TextureFormat::RGBA8;
    color.sampleCount = 1u;
    frame.outputColorTexture = std::make_shared<TestTexture>(color);
    frame.outputDepthStencilTexture.reset();
    renderer.BeginFrame(frame);
    EXPECT_EQ(renderer.GetFrameDescriptor().renderWidth, 128u);
    frameChanged.set_value();
    EXPECT_TRUE(record.get());
    renderer.AbortFrameForBackgroundPreview();
    ABaseRenderer::EndGlobalFrameForBackgroundPreview();
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, PreparedFrameScopesRestoreOuterFrameAndPipelineAfterAnException)
{
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);
    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    Camera camera;
    FrameDescriptor outerFrame;
    outerFrame.camera = &camera;
    outerFrame.renderWidth = 64u;
    outerFrame.renderHeight = 64u;
    renderer.BeginFrame(outerFrame);
    const auto livePipeline = renderer.CreatePipelineState();
    auto innerFrame = outerFrame;
    innerFrame.renderWidth = 128u;
    PipelineState outerPipeline;
    outerPipeline.depthWriting = false;
    PipelineState innerPipeline;
    innerPipeline.depthWriting = true;
    {
        RecordedDrawCacheProbeSceneRenderer::PreparedFrameScopeForTesting outer(renderer, outerFrame, outerPipeline);
        try
        {
            RecordedDrawCacheProbeSceneRenderer::PreparedFrameScopeForTesting inner(renderer, innerFrame, innerPipeline);
            EXPECT_EQ(renderer.GetFrameDescriptor().renderWidth, 128u);
            EXPECT_TRUE(renderer.CreatePipelineState().depthWriting);
            throw std::runtime_error("prepared frame failed");
        }
        catch (const std::runtime_error&)
        {
        }
        EXPECT_EQ(renderer.GetFrameDescriptor().renderWidth, 64u);
        EXPECT_FALSE(renderer.CreatePipelineState().depthWriting);
    }
    EXPECT_EQ(renderer.GetFrameDescriptor().renderWidth, 64u);
    EXPECT_EQ(renderer.CreatePipelineState().depthWriting, livePipeline.depthWriting);
    renderer.AbortFrameForBackgroundPreview();
    ABaseRenderer::EndGlobalFrameForBackgroundPreview();
}

TEST(RendererFrameObjectBindingTests, PreparedRecordedDrawStaticBaseTrustedRevisionUsesPreKeyFastPath)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 42u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(std::make_unique<PreparedBindingProbeProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    auto* depthShader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    ASSERT_NE(depthShader, nullptr);
    shader->SetImportedShaderLabPassForTesting(
        "Assets/Shaders/TrustedRevision.shader",
        "shader:TrustedRevision/Forward#0",
        "Forward",
        NLS::Render::ShaderLabPassState{});
    depthShader->SetImportedShaderLabPassForTesting(
        "Assets/Shaders/TrustedRevision.shader",
        "shader:TrustedRevision/DepthOnly#1",
        "DepthOnly",
        NLS::Render::ShaderLabPassState{});
    NLS::Render::Material material(shader);
    material.SetShaderLabSourcePath("Assets/Shaders/TrustedRevision.shader");
    material.RegisterShaderLabPassShader(shader);
    material.RegisterShaderLabPassShader(depthShader);
    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.depthTest = true;
    overrides.depthWrite = true;
    overrides.colorWrite = true;
    overrides.hasDepthAttachment = false;

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &mesh;
    drawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    drawable.instanceCount = 1u;
    drawable.vertexCount = 3u;
    NLS::Engine::EngineDrawableDescriptor descriptor;
    descriptor.hasTrustedStaticDrawRevision = true;
    descriptor.stableSceneIdentity = { 11u, 7u, 3u };
    descriptor.cachedCommandBuildSerial = 19u;
    descriptor.meshInstanceId = mesh.GetInstanceId();
    descriptor.meshContentRevision = mesh.GetContentRevision();
    descriptor.materialInstanceId = material.GetInstanceId();
    descriptor.materialParameterRevision = material.GetParameterRevision();
    descriptor.materialRenderStateRevision = material.GetRenderStateRevision();
    descriptor.materialBindingRevision = material.GetBindingRevision();
    descriptor.shaderInstanceId = shader->GetInstanceId();
    descriptor.shaderGeneration = shader->GetGeneration();
    descriptor.transformRevision = 5u;
    descriptor.allowsSingleObjectDataReuse = true;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(descriptor));

    EXPECT_TRUE(RecordedDrawCacheProbeSceneRenderer::
        IsPreparedRecordedDrawStaticBaseRevisionLookupKeyCompactForTesting());
    EXPECT_LE(
        RecordedDrawCacheProbeSceneRenderer::
            GetPreparedRecordedDrawStaticBaseRevisionLookupKeySizeForTesting(),
        RecordedDrawCacheProbeSceneRenderer::
            GetPreparedRecordedDrawStaticBaseRevisionLookupKeyMaxSizeForTesting());
    EXPECT_GT(
        RecordedDrawCacheProbeSceneRenderer::
            GetPreparedRecordedDrawStaticBaseRevisionIndexMaxEntriesForTesting(),
        RecordedDrawCacheProbeSceneRenderer::
            GetPreparedRecordedDrawStaticBaseCacheMaxEntriesForTesting());

    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    const auto fullKeyBuildCountAfterGeneralMiss =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    const auto lruSpliceCountAfterGeneralMiss =
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting();
    const auto generalCacheLookupCountAfterGeneralMiss =
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting();

    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    renderer.EndFrame();

    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountAfterGeneralMiss);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting(),
        lruSpliceCountAfterGeneralMiss);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting(),
        generalCacheLookupCountAfterGeneralMiss);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathMissCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathHitCount, 2u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 0u);

    frameContext.frameIndex = 43u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);

    using StaticDescriptor = NLS::Engine::EngineDrawableDescriptor;
    struct RevisionCase
    {
        const char* name = nullptr;
        uint64_t StaticDescriptor::* member = nullptr;
    };
    const std::array<RevisionCase, 11u> revisionCases = {{
        { "command build serial", &StaticDescriptor::cachedCommandBuildSerial },
        { "mesh identity", &StaticDescriptor::meshInstanceId },
        { "mesh content revision", &StaticDescriptor::meshContentRevision },
        { "material identity", &StaticDescriptor::materialInstanceId },
        { "material parameter revision", &StaticDescriptor::materialParameterRevision },
        { "material render revision", &StaticDescriptor::materialRenderStateRevision },
        { "material binding revision", &StaticDescriptor::materialBindingRevision },
        { "shader identity", &StaticDescriptor::shaderInstanceId },
        { "shader generation", &StaticDescriptor::shaderGeneration },
        { "transform revision", &StaticDescriptor::transformRevision },
        { "group identity", &StaticDescriptor::groupIdentity }
    }};

    const auto expectMissThenRefresh =
        [&](const char* caseName, NLS::Render::Drawable changedDrawable)
        {
            SCOPED_TRACE(caseName);
            const auto fullKeyBuildCountBeforeMiss =
                renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
            const auto lruSpliceCountBeforeMiss =
                renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting();
            ASSERT_TRUE(renderer.CaptureDrawForTesting(
                changedDrawable,
                overrides,
                NLS::Render::EComparaisonAlgorithm::LESS));
            EXPECT_EQ(
                renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
                fullKeyBuildCountBeforeMiss + 1u);
            EXPECT_EQ(
                renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting(),
                lruSpliceCountBeforeMiss + 1u);

            const auto fullKeyBuildCountAfterRefresh =
                renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
            const auto lruSpliceCountAfterRefresh =
                renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting();
            ASSERT_TRUE(renderer.CaptureDrawForTesting(
                changedDrawable,
                overrides,
                NLS::Render::EComparaisonAlgorithm::LESS));
            EXPECT_EQ(
                renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
                fullKeyBuildCountAfterRefresh);
            EXPECT_EQ(
                renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting(),
                lruSpliceCountAfterRefresh);
        };

    for (const auto& revisionCase : revisionCases)
    {
        auto changedDrawable = drawable;
        auto* changedDescriptor = changedDrawable.TryGetDescriptor<StaticDescriptor>();
        ASSERT_NE(changedDescriptor, nullptr);
        ++(changedDescriptor->*(revisionCase.member));
        expectMissThenRefresh(revisionCase.name, std::move(changedDrawable));
    }

    auto changedStableIdentityDrawable = drawable;
    auto* changedStableIdentityDescriptor =
        changedStableIdentityDrawable.TryGetDescriptor<StaticDescriptor>();
    ASSERT_NE(changedStableIdentityDescriptor, nullptr);
    ++changedStableIdentityDescriptor->stableSceneIdentity.primitiveGeneration;
    expectMissThenRefresh("stable scene identity", std::move(changedStableIdentityDrawable));

    auto changedReusePermissionDrawable = drawable;
    auto* changedReusePermissionDescriptor =
        changedReusePermissionDrawable.TryGetDescriptor<StaticDescriptor>();
    ASSERT_NE(changedReusePermissionDescriptor, nullptr);
    changedReusePermissionDescriptor->allowsSingleObjectDataReuse = false;
    expectMissThenRefresh("single object data reuse permission", std::move(changedReusePermissionDrawable));

    auto passBindingSet = std::make_shared<TestBindingSet>(NLS::Render::RHIBindingSetDesc{});
    renderer.SetActivePreparedPassBindingSetForTesting(passBindingSet);
    const auto fullKeyBuildCountBeforePassBindingChange =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    const auto generalCacheLookupCountBeforePassBindingChange =
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting();
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    EXPECT_GT(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforePassBindingChange);
    EXPECT_GT(
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting(),
        generalCacheLookupCountBeforePassBindingChange);
    const auto fullKeyBuildCountAfterPassBindingRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    const auto lruSpliceCountAfterPassBindingRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting();
    const auto generalCacheLookupCountAfterPassBindingRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting();
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountAfterPassBindingRefresh);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting(),
        lruSpliceCountAfterPassBindingRefresh);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting(),
        generalCacheLookupCountAfterPassBindingRefresh);
    renderer.SetActivePreparedPassBindingSetForTesting(nullptr);

    const auto fullKeyBuildCountBeforeOverrideChange =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    const auto lruSpliceCountBeforeOverrideChange =
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting();
    auto changedOverrides = overrides;
    changedOverrides.blending = true;
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        changedOverrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    EXPECT_GT(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeOverrideChange);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting(),
        lruSpliceCountBeforeOverrideChange);
    const auto fullKeyBuildCountAfterOverrideRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    const auto lruSpliceCountAfterOverrideRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting();
    const auto generalCacheLookupCountAfterOverrideRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting();
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        changedOverrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountAfterOverrideRefresh);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting(),
        lruSpliceCountAfterOverrideRefresh);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting(),
        generalCacheLookupCountAfterOverrideRefresh);
    renderer.EndFrame();

    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathMissCount, 15u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathHitCount, 15u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 2u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 13u);

    renderer.ClearPreparedRecordedDrawStaticBaseCacheForTesting();
    renderer.SetPreparedRecordedDrawStaticBaseRevisionDigestMaskForTesting(0u);
    frameContext.frameIndex = 431u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));

    auto collidingOverrides = overrides;
    collidingOverrides.blending = true;
    const auto fullKeyBuildCountBeforeCollidingOverride =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        collidingOverrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    EXPECT_GT(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeCollidingOverride);

    const auto fullKeyBuildCountBeforeCollidingOriginal =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    EXPECT_GT(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeCollidingOriginal);
    renderer.EndFrame();
    renderer.SetPreparedRecordedDrawStaticBaseRevisionDigestMaskForTesting((std::numeric_limits<uint64_t>::max)());
    renderer.ClearPreparedRecordedDrawStaticBaseCacheForTesting();
    frameContext.frameIndex = 432u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    renderer.EndFrame();

    frameContext.frameIndex = 44u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS,
        "DepthOnly"));
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS,
        "DepthOnly"));
    const auto fullKeyBuildCountBeforeDepthShaderReload =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    NLS::Render::ShaderLabPassState reloadedDepthState;
    reloadedDepthState.cullMode = NLS::Render::ShaderLabCullMode::Off;
    depthShader->SetShaderLabPassStateForTesting(reloadedDepthState);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS,
        "DepthOnly"));
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS,
        "DepthOnly"));
    renderer.EndFrame();

    EXPECT_GT(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeDepthShaderReload);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathMissCount, 2u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathHitCount, 2u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 2u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 0u);

    NLS::Render::Material effectiveMaterial(shader);
    frameContext.frameIndex = 45u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        effectiveMaterial,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        effectiveMaterial,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    const auto fullKeyBuildCountBeforeEffectiveMaterialMutation =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    effectiveMaterial.SetBackfaceCulling(false);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        effectiveMaterial,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        effectiveMaterial,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    renderer.EndFrame();

    EXPECT_GT(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeEffectiveMaterialMutation);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathMissCount, 2u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathHitCount, 2u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 2u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 0u);

    auto untrustedDrawable = drawable;
    auto* untrustedDescriptor = untrustedDrawable.TryGetDescriptor<StaticDescriptor>();
    ASSERT_NE(untrustedDescriptor, nullptr);
    untrustedDescriptor->hasTrustedStaticDrawRevision = false;
    frameContext.frameIndex = 46u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    const auto fullKeyBuildCountBeforeUntrustedDraws =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    const auto lruSpliceCountBeforeUntrustedDraws =
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting();
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        untrustedDrawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        untrustedDrawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    renderer.EndFrame();

    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeUntrustedDraws + 2u);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting(),
        lruSpliceCountBeforeUntrustedDraws + 2u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathMissCount, 0u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathHitCount, 0u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 0u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 2u);
    EXPECT_GT(renderer.GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting(), 0u);
    renderer.ClearPreparedRecordedDrawStaticBaseCacheForTesting();
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), 0u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting(), 0u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting(), 0u);

    frameContext.frameIndex = 47u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    const auto generalCacheLimit =
        RecordedDrawCacheProbeSceneRenderer::GetPreparedRecordedDrawStaticBaseCacheMaxEntriesForTesting();
    const auto revisionIndexLimit =
        RecordedDrawCacheProbeSceneRenderer::GetPreparedRecordedDrawStaticBaseRevisionIndexMaxEntriesForTesting();
    const auto sceneIdentityCount = generalCacheLimit + 32u;
    const auto captureSceneIdentity = [&](const size_t index)
    {
        auto uniqueIdentityDrawable = drawable;
        auto* uniqueIdentityDescriptor =
            uniqueIdentityDrawable.TryGetDescriptor<StaticDescriptor>();
        if (uniqueIdentityDescriptor == nullptr)
            return false;
        uniqueIdentityDescriptor->stableSceneIdentity.primitiveIndex = static_cast<uint32_t>(index);
        return renderer.CaptureDrawForTesting(
            uniqueIdentityDrawable,
            overrides,
            NLS::Render::EComparaisonAlgorithm::LESS);
    };
    for (size_t index = 0u; index < sceneIdentityCount; ++index)
        ASSERT_TRUE(captureSceneIdentity(index));

    const auto fullKeyBuildCountBeforeSecondSceneScan =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    for (size_t index = 0u; index < sceneIdentityCount; ++index)
        ASSERT_TRUE(captureSceneIdentity(index));
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeSecondSceneScan);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting(),
        sceneIdentityCount);

    renderer.ClearPreparedRecordedDrawStaticBaseCacheForTesting();
    for (size_t index = 0u; index < revisionIndexLimit; ++index)
        ASSERT_TRUE(captureSceneIdentity(index));
    EXPECT_EQ(renderer.AdvancePreparedRecordedDrawStaticBaseCacheForTesting(1u), 0u);
    for (size_t index = 0u; index < revisionIndexLimit; ++index)
        ASSERT_TRUE(captureSceneIdentity(index));
    ASSERT_TRUE(captureSceneIdentity(revisionIndexLimit));
    const auto fullKeyBuildCountBeforeAllHotRevisionOverflowProbe =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    ASSERT_TRUE(captureSceneIdentity(revisionIndexLimit));
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeAllHotRevisionOverflowProbe);

    renderer.ClearPreparedRecordedDrawStaticBaseCacheForTesting();
    for (size_t index = 0u; index < revisionIndexLimit; ++index)
        ASSERT_TRUE(captureSceneIdentity(index));
    constexpr size_t hotRevisionIdentity = 33u;
    constexpr size_t coldRevisionIdentity = 34u;
    EXPECT_EQ(renderer.AdvancePreparedRecordedDrawStaticBaseCacheForTesting(1u), 0u);
    ASSERT_TRUE(captureSceneIdentity(hotRevisionIdentity));
    for (size_t index = revisionIndexLimit; index < revisionIndexLimit + 32u; ++index)
    {
        ASSERT_TRUE(captureSceneIdentity(index));
        if (index == revisionIndexLimit)
        {
            EXPECT_EQ(renderer.AdvancePreparedRecordedDrawStaticBaseCacheForTesting(1u), 0u);
            ASSERT_TRUE(captureSceneIdentity(hotRevisionIdentity));
        }
    }

    const auto fullKeyBuildCountBeforeHotRevisionProbe =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    ASSERT_TRUE(captureSceneIdentity(hotRevisionIdentity));
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeHotRevisionProbe);

    const auto fullKeyBuildCountBeforeColdRevisionProbe =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    ASSERT_TRUE(captureSceneIdentity(coldRevisionIdentity));
    EXPECT_GT(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeColdRevisionProbe);
    renderer.EndFrame();

    EXPECT_LE(
        renderer.GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting(),
        revisionIndexLimit);
    renderer.AdvancePreparedRecordedDrawStaticBaseCacheForTesting(
        RecordedDrawCacheProbeSceneRenderer::GetPreparedRecordedDrawStaticBaseCacheMaxFrameAgeForTesting() + 1u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting(), 0u);

    auto secondDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, secondDevice);
    auto& secondFrameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    secondFrameContext.frameIndex = 48u;
    secondFrameContext.commandBuffer = nullptr;
    secondFrameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(secondFrameContext.descriptorAllocator, nullptr);
    secondFrameContext.descriptorAllocator->BeginFrame(secondFrameContext.frameIndex);
    explicitFrameResources.emplace(driver, 0u);
    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    const auto fullKeyBuildCountAfterDeviceRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    const auto lruSpliceCountAfterDeviceRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting();
    const auto generalCacheLookupCountAfterDeviceRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting();
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    renderer.EndFrame();
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountAfterDeviceRefresh);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting(),
        lruSpliceCountAfterDeviceRefresh);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting(),
        generalCacheLookupCountAfterDeviceRefresh);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathMissCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathHitCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 0u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(depthShader));
    explicitFrameResources.reset();
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(RendererFrameObjectBindingTests, PreparedRecordedDrawStaticBaseRejectsSyntheticFullscreenAndIncompleteTrustedDescriptors)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 51u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(std::make_unique<PreparedBindingProbeProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.depthTest = true;
    overrides.depthWrite = true;
    overrides.colorWrite = true;
    overrides.hasDepthAttachment = false;

    using StaticDescriptor = NLS::Engine::EngineDrawableDescriptor;
    NLS::Render::Drawable trustedDrawable;
    trustedDrawable.material = &material;
    trustedDrawable.mesh = &mesh;
    trustedDrawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    trustedDrawable.instanceCount = 1u;
    trustedDrawable.vertexCount = 3u;
    StaticDescriptor trustedDescriptor;
    trustedDescriptor.hasTrustedStaticDrawRevision = true;
    trustedDescriptor.stableSceneIdentity = { 31u, 2u, 1u };
    trustedDescriptor.cachedCommandBuildSerial = 7u;
    trustedDescriptor.meshInstanceId = mesh.GetInstanceId();
    trustedDescriptor.meshContentRevision = mesh.GetContentRevision();
    trustedDescriptor.materialInstanceId = material.GetInstanceId();
    trustedDescriptor.materialParameterRevision = material.GetParameterRevision();
    trustedDescriptor.materialRenderStateRevision = material.GetRenderStateRevision();
    trustedDescriptor.materialBindingRevision = material.GetBindingRevision();
    trustedDescriptor.shaderInstanceId = shader->GetInstanceId();
    trustedDescriptor.shaderGeneration = shader->GetGeneration();
    trustedDescriptor.transformRevision = 3u;
    trustedDescriptor.allowsSingleObjectDataReuse = true;
    trustedDrawable.AddDescriptor<StaticDescriptor>(std::move(trustedDescriptor));

    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        trustedDrawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    renderer.EndFrame();

    frameContext.frameIndex = 52u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);

    auto syntheticDrawable = trustedDrawable;
    auto* syntheticDescriptor = syntheticDrawable.TryGetDescriptor<StaticDescriptor>();
    ASSERT_NE(syntheticDescriptor, nullptr);
    *syntheticDescriptor = StaticDescriptor{};
    syntheticDescriptor->hasTrustedStaticDrawRevision = true;

    auto zeroRevisionDrawable = trustedDrawable;
    auto* zeroRevisionDescriptor = zeroRevisionDrawable.TryGetDescriptor<StaticDescriptor>();
    ASSERT_NE(zeroRevisionDescriptor, nullptr);
    zeroRevisionDescriptor->meshContentRevision = 0u;

    auto missingRevisionDrawable = trustedDrawable;
    auto* missingRevisionDescriptor = missingRevisionDrawable.TryGetDescriptor<StaticDescriptor>();
    ASSERT_NE(missingRevisionDescriptor, nullptr);
    missingRevisionDescriptor->transformRevision = 0u;

    auto fullscreenDrawable = trustedDrawable;
    fullscreenDrawable.RemoveDescriptor<StaticDescriptor>();

    const auto fullKeyBuildCountBeforeRejectedDraws =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    const auto generalCacheLookupCountBeforeRejectedDraws =
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting();
    for (const auto& rejectedDrawable : {
             std::cref(syntheticDrawable),
             std::cref(fullscreenDrawable),
             std::cref(zeroRevisionDrawable),
             std::cref(missingRevisionDrawable) })
    {
        ASSERT_TRUE(renderer.CaptureDrawForTesting(
            rejectedDrawable.get(),
            overrides,
            NLS::Render::EComparaisonAlgorithm::LESS));
    }
    renderer.EndFrame();

    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathMissCount, 0u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathHitCount, 0u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 0u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 4u);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeRejectedDraws + 4u);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting(),
        generalCacheLookupCountBeforeRejectedDraws + 4u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}
#endif

TEST(RendererFrameObjectBindingTests, RenderSceneOpaqueCommandsEmitResolvedTrustedStaticDrawMetadata)
{
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;
    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 81u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        {{ 0.0f, 0.0f, 0.0f }, 1.0f});
    std::vector<std::unique_ptr<NLS::Render::Mesh>> lodResources;
    lodResources.push_back(std::make_unique<NLS::Render::Mesh>(
        MakeTriangleVertices(),
        std::vector<uint32_t>{},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        NLS::Render::BoundingSphere{{ 0.0f, 0.0f, 0.0f }, 1.0f}));
    mesh.SetLODResources(std::move(lodResources), { 1.0f, 0.15f });
    auto* resolvedLodMesh = mesh.GetLODMesh(1u);
    ASSERT_NE(resolvedLodMesh, nullptr);
    ASSERT_NE(resolvedLodMesh, &mesh);

    NLS::Engine::Scene scene;
    const auto addObject = [&](const char* name, const float x)
    {
        auto& object = scene.CreateGameObject(name);
        object.GetTransform()->SetWorldPosition({ x, 0.0f, -10.0f });
        auto* meshFilter = object.AddComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = object.AddComponent<NLS::Engine::MeshRenderer>();
        EXPECT_NE(meshFilter, nullptr);
        EXPECT_NE(meshRenderer, nullptr);
        if (meshFilter != nullptr)
            meshFilter->SetMesh(&mesh);
        if (meshRenderer != nullptr)
            meshRenderer->FillWithMaterial(material);
        return &object;
    };

    auto* firstObject = addObject("TrustedStaticDrawFirst", -1.0f);
    ASSERT_NE(firstObject, nullptr);
    NLS::Engine::RenderScene renderScene;
    NLS::Engine::RenderSceneSyncOptions syncOptions;
    syncOptions.defaultMaterial = &material;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 1u);

    NLS::Engine::LargeSceneSettings largeSceneSettings;
    largeSceneSettings.enableLOD = true;
    largeSceneSettings.enableSpatialIndex = false;
    NLS::Engine::RenderSceneVisibilityOptions visibilityOptions;
    visibilityOptions.largeSceneSettings = &largeSceneSettings;
    visibilityOptions.cameraPosition = {};
    visibilityOptions.verticalFovRadians = 1.57079632679f;
    auto visible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(visible.opaques.size(), 1u);
    const auto& singleDrawable = visible.opaques.front().second;
    ASSERT_EQ(singleDrawable.mesh, resolvedLodMesh);
    const auto* singleDescriptor =
        singleDrawable.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>();
    ASSERT_NE(singleDescriptor, nullptr);
    ASSERT_TRUE(singleDescriptor->hasTrustedStaticDrawRevision);
    ASSERT_TRUE(singleDescriptor->stableSceneIdentity.IsValid());
    const auto liveHandles = renderScene.GetLivePrimitiveHandles();
    ASSERT_EQ(liveHandles.size(), 1u);
    EXPECT_EQ(singleDescriptor->stableSceneIdentity.sceneId, liveHandles.front().sceneId);
    EXPECT_EQ(singleDescriptor->stableSceneIdentity.primitiveIndex, liveHandles.front().index);
    EXPECT_EQ(singleDescriptor->stableSceneIdentity.primitiveGeneration, liveHandles.front().generation);
    EXPECT_NE(singleDescriptor->cachedCommandBuildSerial, 0u);
    EXPECT_EQ(singleDescriptor->meshInstanceId, resolvedLodMesh->GetInstanceId());
    EXPECT_EQ(singleDescriptor->meshContentRevision, resolvedLodMesh->GetContentRevision());
    ASSERT_NE(singleDrawable.material, nullptr);
    EXPECT_EQ(singleDescriptor->materialInstanceId, singleDrawable.material->GetInstanceId());
    EXPECT_EQ(singleDescriptor->materialParameterRevision, singleDrawable.material->GetParameterRevision());
    EXPECT_EQ(singleDescriptor->materialRenderStateRevision, singleDrawable.material->GetRenderStateRevision());
    EXPECT_EQ(singleDescriptor->materialBindingRevision, singleDrawable.material->GetBindingRevision());
    ASSERT_NE(singleDrawable.material->GetShader(), nullptr);
    EXPECT_EQ(singleDescriptor->shaderInstanceId, singleDrawable.material->GetShader()->GetInstanceId());
    EXPECT_EQ(singleDescriptor->shaderGeneration, singleDrawable.material->GetShader()->GetGeneration());
    EXPECT_EQ(singleDescriptor->transformRevision, firstObject->GetTransform()->GetRenderRevision());
    EXPECT_EQ(
        singleDescriptor->groupIdentity,
        NLS::Engine::EngineDrawableDescriptor::kInvalidStaticDrawGroupIdentity);
    EXPECT_TRUE(singleDescriptor->allowsSingleObjectDataReuse);

    ASSERT_NE(addObject("TrustedStaticDrawSecond", 1.0f), nullptr);
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 1u);
    visible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(visible.opaques.size(), 1u);
    const auto* groupDescriptor = visible.opaques.front().second.TryGetDescriptor<
        NLS::Engine::EngineDrawableDescriptor>();
    ASSERT_NE(groupDescriptor, nullptr);
    ASSERT_TRUE(groupDescriptor->hasTrustedStaticDrawRevision);
    EXPECT_NE(
        groupDescriptor->groupIdentity,
        NLS::Engine::EngineDrawableDescriptor::kInvalidStaticDrawGroupIdentity);
    EXPECT_FALSE(groupDescriptor->allowsSingleObjectDataReuse);
    const auto groupIdentity = groupDescriptor->groupIdentity;
    const auto groupCommandBuildSerial = groupDescriptor->cachedCommandBuildSerial;
    const auto groupTransformRevision = groupDescriptor->transformRevision;

    const auto repeatedVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(repeatedVisible.opaques.size(), 1u);
    const auto* repeatedGroupDescriptor = repeatedVisible.opaques.front().second.TryGetDescriptor<
        NLS::Engine::EngineDrawableDescriptor>();
    ASSERT_NE(repeatedGroupDescriptor, nullptr);
    EXPECT_EQ(repeatedGroupDescriptor->groupIdentity, groupIdentity);
    EXPECT_EQ(repeatedGroupDescriptor->cachedCommandBuildSerial, groupCommandBuildSerial);
    EXPECT_EQ(repeatedGroupDescriptor->transformRevision, groupTransformRevision);

    NLS::Render::Material transparentMaterial(shader);
    transparentMaterial.SetBlendable(true);
    syncOptions.overrideMaterial = &transparentMaterial;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 2u);
    const auto transparentVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(transparentVisible.transparents.size(), 2u);
    const std::weak_ptr<NLS::Render::Material> transparentSnapshot = transparentMaterial.CaptureRenderSnapshot();
    ASSERT_EQ(transparentVisible.transparents.front().second.material, transparentSnapshot.lock().get());
    for (const auto& entry : transparentVisible.transparents)
    {
        const auto* transparentDescriptor = entry.second.TryGetDescriptor<
            NLS::Engine::EngineDrawableDescriptor>();
        ASSERT_NE(transparentDescriptor, nullptr);
        EXPECT_FALSE(transparentDescriptor->hasTrustedStaticDrawRevision);
    }

    NLS::Render::Material decalMaterial(shader);
    decalMaterial.SetSurfaceMode(NLS::Render::MaterialSurfaceMode::Decal);
    syncOptions.overrideMaterial = &decalMaterial;
    ASSERT_EQ(NLS::Tests::SynchronizeSceneForTest(renderScene, scene, syncOptions).rebuiltCachedCommandCount, 2u);
    const auto decalVisible = renderScene.GatherVisibleCommands(visibilityOptions);
    ASSERT_EQ(decalVisible.decals.size(), 2u);
    ASSERT_FALSE(transparentSnapshot.expired());
    for (const auto& entry : decalVisible.decals)
    {
        const auto* decalDescriptor = entry.second.TryGetDescriptor<
            NLS::Engine::EngineDrawableDescriptor>();
        ASSERT_NE(decalDescriptor, nullptr);
        EXPECT_FALSE(decalDescriptor->hasTrustedStaticDrawRevision);
    }

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(std::make_unique<PreparedBindingProbeProvider>(renderer));
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    const auto captureUntrustedVisibleDraws =
        [&](const auto& visibleDraws, const uint64_t frameIndex, const char* category)
        {
            SCOPED_TRACE(category);
            frameContext.frameIndex = frameIndex;
            frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
            renderer.BeginFrame(frameDescriptor);
            const auto fullKeyBuildCountBefore =
                renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
            const auto generalCacheLookupCountBefore =
                renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting();
            for (const auto& entry : visibleDraws)
            {
                ASSERT_TRUE(renderer.CaptureDrawForTesting(
                    entry.second,
                    {},
                    NLS::Render::EComparaisonAlgorithm::LESS));
            }
            renderer.EndFrame();

            EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathMissCount, 0u);
            EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathHitCount, 0u);
            EXPECT_GT(
                renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
                fullKeyBuildCountBefore);
            EXPECT_GT(
                renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting(),
                generalCacheLookupCountBefore);
            EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 1u);
            EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 1u);
        };

    captureUntrustedVisibleDraws(transparentVisible.transparents, 82u, "transparent");
    captureUntrustedVisibleDraws(decalVisible.decals, 83u, "decal");

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, PreparedRecordedDrawStaticBaseCachePersistsAcrossFramesUntilMaterialDirty)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 51u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    auto provider = std::make_unique<PreparedBindingProbeProvider>(renderer);
    auto* providerPtr = provider.get();
    renderer.SetFrameObjectBindingProvider(std::move(provider));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    material.SetGPUInstances(1);

    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.depthTest = true;
    overrides.depthWrite = true;
    overrides.colorWrite = true;
    overrides.hasDepthAttachment = false;

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &mesh;
    drawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    drawable.instanceCount = 1u;
    drawable.vertexStart = 0u;
    drawable.vertexCount = 3u;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Translation({ 1.0f, 2.0f, 3.0f }),
        NLS::Maths::Matrix4::Identity
    });

    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    auto firstSnapshot = renderer.CaptureSceneBuildDataForTesting();
    ASSERT_TRUE(firstSnapshot.has_value());
    ASSERT_EQ(firstSnapshot->recordedDrawCommands.size(), 1u);
    const auto firstPipeline = firstSnapshot->recordedDrawCommands[0].pipeline;
    const auto firstMaterialBinding = firstSnapshot->recordedDrawCommands[0].materialBindingSet;
    const auto firstMesh = firstSnapshot->recordedDrawCommands[0].mesh;
    renderer.EndFrame();
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 0u);

    frameContext.frameIndex = 52u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    auto secondSnapshot = renderer.CaptureSceneBuildDataForTesting();
    ASSERT_TRUE(secondSnapshot.has_value());
    ASSERT_EQ(secondSnapshot->recordedDrawCommands.size(), 1u);
    EXPECT_EQ(secondSnapshot->recordedDrawCommands[0].pipeline, firstPipeline);
    EXPECT_EQ(secondSnapshot->recordedDrawCommands[0].materialBindingSet, firstMaterialBinding);
    EXPECT_EQ(secondSnapshot->recordedDrawCommands[0].mesh, firstMesh);
    renderer.EndFrame();
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 0u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 1u);

#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Render::SamplerDesc samplerOverride;
    samplerOverride.minFilter = NLS::Render::TextureFilter::Nearest;
    samplerOverride.magFilter = NLS::Render::TextureFilter::Nearest;
    material.SetSamplerOverride("u_MaterialSampler", samplerOverride);

    frameContext.frameIndex = 53u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    renderer.EndFrame();
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 0u);
#endif

    size_t expectedFrameCount = 2u;
#if defined(NLS_ENABLE_TEST_HOOKS)
    expectedFrameCount += 1u;
#endif
    EXPECT_EQ(providerPtr->prepareDrawCount, expectedFrameCount);
    EXPECT_EQ(providerPtr->captureBindingSetCount, expectedFrameCount);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(RendererFrameObjectBindingTests, PreparedRecordedDrawStaticBaseCacheInvalidatesWhenExplicitDeviceChanges)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto firstDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, firstDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 61u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(std::make_unique<PreparedBindingProbeProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.depthTest = true;
    overrides.depthWrite = true;
    overrides.colorWrite = true;
    overrides.hasDepthAttachment = false;

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &mesh;
    drawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    drawable.instanceCount = 1u;
    drawable.vertexStart = 0u;
    drawable.vertexCount = 3u;
    NLS::Engine::EngineDrawableDescriptor descriptor;
    descriptor.hasTrustedStaticDrawRevision = true;
    descriptor.stableSceneIdentity = { 41u, 0u, 1u };
    descriptor.cachedCommandBuildSerial = 1u;
    descriptor.meshInstanceId = mesh.GetInstanceId();
    descriptor.meshContentRevision = mesh.GetContentRevision();
    descriptor.materialInstanceId = material.GetInstanceId();
    descriptor.materialParameterRevision = material.GetParameterRevision();
    descriptor.materialRenderStateRevision = material.GetRenderStateRevision();
    descriptor.materialBindingRevision = material.GetBindingRevision();
    descriptor.shaderInstanceId = shader->GetInstanceId();
    descriptor.shaderGeneration = shader->GetGeneration();
    descriptor.transformRevision = 1u;
    descriptor.allowsSingleObjectDataReuse = true;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>(std::move(descriptor));

    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    const auto firstSnapshot = renderer.CaptureSceneBuildDataForTesting();
    ASSERT_TRUE(firstSnapshot.has_value());
    ASSERT_EQ(firstSnapshot->recordedDrawCommands.size(), 1u);
    const auto firstPipeline = firstSnapshot->recordedDrawCommands[0].pipeline;
    const auto firstMaterialBinding = firstSnapshot->recordedDrawCommands[0].materialBindingSet;
    renderer.EndFrame();
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 1u);
    EXPECT_EQ(firstDevice->graphicsPipelineCreateCalls, 1u);
    EXPECT_EQ(firstDevice->bindingSetCreateCalls, 1u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), 1u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting(), 1u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting(), 1u);

    auto secondDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, secondDevice);
    auto& secondFrameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    secondFrameContext.frameIndex = 62u;
    secondFrameContext.commandBuffer = nullptr;
    secondFrameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(secondFrameContext.descriptorAllocator, nullptr);
    secondFrameContext.descriptorAllocator->BeginFrame(secondFrameContext.frameIndex);
    explicitFrameResources.emplace(driver, 0u);
    renderer.BeginFrame(frameDescriptor);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), 0u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting(), 0u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting(), 0u);
    const auto fullKeyBuildCountBeforeDeviceRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    const auto generalCacheLookupCountBeforeDeviceRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting();
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeDeviceRefresh + 2u);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting(),
        generalCacheLookupCountBeforeDeviceRefresh + 1u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), 1u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting(), 1u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting(), 1u);
    const auto secondSnapshot = renderer.CaptureSceneBuildDataForTesting();
    ASSERT_TRUE(secondSnapshot.has_value());
    ASSERT_EQ(secondSnapshot->recordedDrawCommands.size(), 1u);
    EXPECT_NE(secondSnapshot->recordedDrawCommands[0].pipeline, firstPipeline);
    EXPECT_NE(secondSnapshot->recordedDrawCommands[0].materialBindingSet, firstMaterialBinding);
    const auto fullKeyBuildCountAfterDeviceRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    const auto generalCacheLookupCountAfterDeviceRefresh =
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting();
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountAfterDeviceRefresh);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting(),
        generalCacheLookupCountAfterDeviceRefresh);
    renderer.EndFrame();
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathMissCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseFastPathHitCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 0u);
    EXPECT_EQ(secondDevice->graphicsPipelineCreateCalls, 1u);
    EXPECT_EQ(secondDevice->bindingSetCreateCalls, 1u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, PreparedRecordedDrawStaticBaseCacheIsBoundedUnderUniqueMaterialChurn)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 71u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(std::make_unique<PreparedBindingProbeProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &mesh;
    drawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    drawable.instanceCount = 1u;
    drawable.vertexStart = 0u;
    drawable.vertexCount = 3u;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity
    });

    const auto cacheLimit = RecordedDrawCacheProbeSceneRenderer::GetPreparedRecordedDrawStaticBaseCacheMaxEntriesForTesting();
    auto hotMaterial = std::make_unique<NLS::Render::Material>(shader);
    auto coldMaterial = std::make_unique<NLS::Render::Material>(shader);
    std::vector<std::unique_ptr<NLS::Render::Material>> materials;
    materials.reserve(cacheLimit + 32u);
    std::vector<NLS::Render::Material*> materialsByIdentity(cacheLimit + 32u, nullptr);

    renderer.BeginFrame(frameDescriptor);
    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.depthTest = true;
    overrides.depthWrite = true;
    overrides.colorWrite = true;
    overrides.hasDepthAttachment = false;

    auto* descriptor = drawable.TryGetDescriptor<NLS::Engine::EngineDrawableDescriptor>();
    ASSERT_NE(descriptor, nullptr);
    descriptor->hasTrustedStaticDrawRevision = true;
    descriptor->cachedCommandBuildSerial = 1u;
    descriptor->meshInstanceId = mesh.GetInstanceId();
    descriptor->meshContentRevision = mesh.GetContentRevision();
    descriptor->shaderInstanceId = shader->GetInstanceId();
    descriptor->shaderGeneration = shader->GetGeneration();
    descriptor->transformRevision = 1u;
    descriptor->allowsSingleObjectDataReuse = true;

    const auto captureMaterial = [&](NLS::Render::Material& target, const size_t identity)
    {
        drawable.material = &target;
        descriptor->stableSceneIdentity = { 37u, static_cast<uint32_t>(identity), 1u };
        descriptor->materialInstanceId = target.GetInstanceId();
        descriptor->materialParameterRevision = target.GetParameterRevision();
        descriptor->materialRenderStateRevision = target.GetRenderStateRevision();
        descriptor->materialBindingRevision = target.GetBindingRevision();
        return renderer.CaptureDrawForTesting(
            drawable,
            overrides,
            NLS::Render::EComparaisonAlgorithm::LESS);
    };

    constexpr size_t hotMaterialIdentity = 33u;
    constexpr size_t coldMaterialIdentity = 34u;
    for (size_t index = 0u; index < cacheLimit; ++index)
    {
        if (index == hotMaterialIdentity)
        {
            materialsByIdentity[index] = hotMaterial.get();
            ASSERT_TRUE(captureMaterial(*hotMaterial, index));
        }
        else if (index == coldMaterialIdentity)
        {
            materialsByIdentity[index] = coldMaterial.get();
            ASSERT_TRUE(captureMaterial(*coldMaterial, index));
        }
        else
        {
            materials.push_back(std::make_unique<NLS::Render::Material>(shader));
            materialsByIdentity[index] = materials.back().get();
            ASSERT_TRUE(captureMaterial(*materials.back(), index));
        }
    }

    EXPECT_EQ(renderer.AdvancePreparedRecordedDrawStaticBaseCacheForTesting(1u), 0u);
    ASSERT_TRUE(captureMaterial(*hotMaterial, hotMaterialIdentity));

    for (size_t index = 0u; index < 32u; ++index)
    {
        materials.push_back(std::make_unique<NLS::Render::Material>(shader));
        materialsByIdentity[cacheLimit + index] = materials.back().get();
        ASSERT_TRUE(captureMaterial(*materials.back(), cacheLimit + index));
        if (index == 0u)
        {
            EXPECT_EQ(renderer.AdvancePreparedRecordedDrawStaticBaseCacheForTesting(1u), 0u);
            ASSERT_TRUE(captureMaterial(*hotMaterial, hotMaterialIdentity));
        }
    }

    const auto fullKeyBuildCountBeforeHotProbe =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    ASSERT_TRUE(captureMaterial(*hotMaterial, hotMaterialIdentity));
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeHotProbe);

    const auto fullKeyBuildCountBeforeColdProbe =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    ASSERT_TRUE(captureMaterial(*coldMaterial, coldMaterialIdentity));
    EXPECT_GT(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeColdProbe);
    renderer.EndFrame();

    EXPECT_LE(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), cacheLimit);
    EXPECT_LE(renderer.GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting(), cacheLimit);
    EXPECT_LE(
        renderer.GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting(),
        RecordedDrawCacheProbeSceneRenderer::
            GetPreparedRecordedDrawStaticBaseRevisionIndexMaxEntriesForTesting());

    const auto ageSweepBudget =
        RecordedDrawCacheProbeSceneRenderer::GetPreparedRecordedDrawStaticBaseCacheAgeSweepBudgetForTesting();
    const auto maxFrameAge =
        RecordedDrawCacheProbeSceneRenderer::GetPreparedRecordedDrawStaticBaseCacheMaxFrameAgeForTesting();
    const auto sizeBeforeAgeSweep = renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting();
    ASSERT_GT(sizeBeforeAgeSweep, ageSweepBudget);
    EXPECT_EQ(
        renderer.AdvancePreparedRecordedDrawStaticBaseCacheForTesting(maxFrameAge + 1u),
        ageSweepBudget);
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(),
        sizeBeforeAgeSweep - ageSweepBudget);

    while (renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting() != 0u)
    {
        const auto sizeBeforeSweep = renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting();
        const auto evictedCount = renderer.AdvancePreparedRecordedDrawStaticBaseCacheForTesting(1u);
        EXPECT_EQ(evictedCount, std::min(ageSweepBudget, sizeBeforeSweep));
        EXPECT_EQ(
            renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(),
            sizeBeforeSweep - evictedCount);
    }
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting(), 0u);

    frameContext.frameIndex = 72u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    for (size_t index = 0u; index < cacheLimit; ++index)
    {
        ASSERT_NE(materialsByIdentity[index], nullptr);
        ASSERT_TRUE(captureMaterial(*materialsByIdentity[index], index));
    }
    EXPECT_EQ(renderer.AdvancePreparedRecordedDrawStaticBaseCacheForTesting(1u), 0u);
    for (size_t index = 0u; index < cacheLimit; ++index)
        ASSERT_TRUE(captureMaterial(*materialsByIdentity[index], index));
    ASSERT_NE(materialsByIdentity[cacheLimit], nullptr);
    ASSERT_TRUE(captureMaterial(*materialsByIdentity[cacheLimit], cacheLimit));
    const auto fullKeyBuildCountBeforeAllHotGeneralOverflowProbe =
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting();
    ASSERT_TRUE(captureMaterial(*materialsByIdentity[cacheLimit], cacheLimit));
    EXPECT_EQ(
        renderer.GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting(),
        fullKeyBuildCountBeforeAllHotGeneralOverflowProbe);
    renderer.EndFrame();

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, PreparedRecordedDrawStaticBaseCacheHitDoesNotGrowStableIndex)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 81u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(std::make_unique<PreparedBindingProbeProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.depthTest = true;
    overrides.depthWrite = true;
    overrides.colorWrite = true;
    overrides.hasDepthAttachment = false;

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &mesh;
    drawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    drawable.instanceCount = 1u;
    drawable.vertexStart = 0u;
    drawable.vertexCount = 3u;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity
    });

    renderer.BeginFrame(frameDescriptor);
    for (uint32_t index = 0u; index < 32u; ++index)
    {
        ASSERT_TRUE(renderer.CaptureDrawForTesting(
            drawable,
            overrides,
            NLS::Render::EComparaisonAlgorithm::LESS));
    }
    renderer.EndFrame();

    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), 1u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting(), 1u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, PreparedRecordedDrawStaticBaseCacheReplacesEntryWhenMeshContentChanges)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 101u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(std::make_unique<PreparedBindingProbeProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::MaterialPipelineStateOverrides overrides;
    overrides.depthTest = true;
    overrides.depthWrite = true;
    overrides.colorWrite = true;
    overrides.hasDepthAttachment = false;

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &mesh;
    drawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    drawable.instanceCount = 1u;
    drawable.vertexStart = 0u;
    drawable.vertexCount = 3u;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity
    });

    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    auto firstSnapshot = renderer.CaptureSceneBuildDataForTesting();
    ASSERT_TRUE(firstSnapshot.has_value());
    ASSERT_EQ(firstSnapshot->recordedDrawCommands.size(), 1u);
    const auto firstMesh = firstSnapshot->recordedDrawCommands[0].mesh;
    renderer.EndFrame();
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 1u);

    NLS::Render::BoundingSphere updatedBounds {};
    updatedBounds.radius = 1.0f;
    mesh.Reload(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        updatedBounds);

    frameContext.frameIndex = 102u;
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        overrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    auto secondSnapshot = renderer.CaptureSceneBuildDataForTesting();
    ASSERT_TRUE(secondSnapshot.has_value());
    ASSERT_EQ(secondSnapshot->recordedDrawCommands.size(), 1u);
    EXPECT_NE(secondSnapshot->recordedDrawCommands[0].mesh, firstMesh);
    renderer.EndFrame();

    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 1u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 0u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), 1u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting(), 1u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, PreparedRecordedDrawStaticBaseCacheSeparatesPipelineDimensions)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 111u;
    frameContext.commandBuffer = nullptr;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(64u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    renderer.SetFrameObjectBindingProvider(std::make_unique<PreparedBindingProbeProvider>(renderer));

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    NLS::Render::Material material(shader);
    NLS::Render::Mesh mesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu);

    NLS::Render::MaterialPipelineStateOverrides baseOverrides;
    baseOverrides.depthTest = true;
    baseOverrides.depthWrite = true;
    baseOverrides.colorWrite = true;
    baseOverrides.hasDepthAttachment = false;

    NLS::Render::Drawable drawable;
    drawable.material = &material;
    drawable.mesh = &mesh;
    drawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    drawable.instanceCount = 1u;
    drawable.vertexStart = 0u;
    drawable.vertexCount = 3u;
    drawable.AddDescriptor<NLS::Engine::EngineDrawableDescriptor>({
        NLS::Maths::Matrix4::Identity,
        NLS::Maths::Matrix4::Identity
    });

    renderer.BeginFrame(frameDescriptor);
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        baseOverrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        baseOverrides,
        NLS::Render::EComparaisonAlgorithm::LESS));

    drawable.primitiveMode = NLS::Render::EPrimitiveMode::LINES;
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        baseOverrides,
        NLS::Render::EComparaisonAlgorithm::LESS));

    drawable.primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        baseOverrides,
        NLS::Render::EComparaisonAlgorithm::GREATER));

    auto blendOverrides = baseOverrides;
    blendOverrides.blending = true;
    ASSERT_TRUE(renderer.CaptureDrawForTesting(
        drawable,
        blendOverrides,
        NLS::Render::EComparaisonAlgorithm::LESS));
    renderer.EndFrame();

    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheMissCount, 4u);
    EXPECT_EQ(renderer.GetFrameInfo().preparedRecordedDrawStaticBaseCacheHitCount, 1u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseCacheSizeForTesting(), 4u);
    EXPECT_EQ(renderer.GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting(), 4u);

    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
    explicitFrameResources.reset();
}

TEST(RendererFrameObjectBindingTests, ExplicitUniformBindingLayoutCacheIsDeviceAware)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    auto firstDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, firstDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 91u;
    frameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(16u);
    ASSERT_NE(frameContext.descriptorAllocator, nullptr);
    frameContext.descriptorAllocator->BeginFrame(frameContext.frameIndex);
    std::optional<NLS::Render::ScopedFrameResourceContext> explicitFrameResources(std::in_place, driver, 0u);

    RecordedDrawCacheProbeSceneRenderer renderer(driver);
    NLS::Render::UniformBuffer uniformBuffer(sizeof(float) * 4u);

    NLS::Render::ABaseRenderer::ExplicitUniformBufferBindingDesc desc;
    desc.set = 2u;
    desc.registerSpace = 3u;
    desc.binding = 4u;
    desc.range = sizeof(float) * 4u;
    desc.entryName = "TestUniform";
    desc.layoutDebugName = "TestUniformLayout";
    desc.setDebugName = "TestUniformSet";
    desc.snapshotDebugName = "TestUniformSnapshot";

    ASSERT_NE(renderer.CreateExplicitUniformBufferBindingSet(uniformBuffer, desc), nullptr);
    ASSERT_NE(renderer.CreateExplicitUniformBufferBindingSet(uniformBuffer, desc), nullptr);
    EXPECT_EQ(firstDevice->bindingLayoutCreateCalls, 1u);

    auto secondDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, secondDevice);
    auto& secondFrameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    secondFrameContext.frameIndex = 92u;
    secondFrameContext.descriptorAllocator = NLS::Render::CreateDefaultDescriptorAllocator(16u);
    ASSERT_NE(secondFrameContext.descriptorAllocator, nullptr);
    secondFrameContext.descriptorAllocator->BeginFrame(secondFrameContext.frameIndex);
    explicitFrameResources.emplace(driver, 0u);
    ASSERT_NE(renderer.CreateExplicitUniformBufferBindingSet(uniformBuffer, desc), nullptr);

    EXPECT_EQ(secondDevice->bindingLayoutCreateCalls, 1u);
    explicitFrameResources.reset();
}

#endif

TEST(RendererFrameObjectBindingTests, PublishedHZBInputsCullNextFrameAndInvalidateForCameraOrObjectMotion)
{
    using namespace NLS::Engine;
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    DriverTestAccess::SetExplicitDevice(driver, std::make_shared<TestExplicitDevice>());
    PackageProbeSceneRenderer renderer(driver);
    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    Material material(shader);
    Mesh frontMesh(MakeTriangleVertices(), {}, 0u, MeshBufferUploadMode::CpuToGpu);
    Mesh targetMesh(MakeTriangleVertices(), {}, 0u, MeshBufferUploadMode::CpuToGpu);
    NLS::Engine::Scene scene;
    NLS::Maths::Transform cameraTransform;
    Camera camera(&cameraTransform);
    const auto forward = camera.transform->GetWorldForward();
    const auto addObject = [&](const char* name, Mesh& mesh, float distance) -> NLS::Engine::GameObject&
    {
        auto& object = scene.CreateGameObject(name);
        object.AddComponent<NLS::Engine::MeshFilter>()->SetMesh(&mesh);
        object.AddComponent<NLS::Engine::MeshRenderer>()->FillWithMaterial(material);
        object.GetTransform()->SetWorldPosition(forward * distance);
        return object;
    };
    auto& front = addObject("Front", frontMesh, 6.0f);
    auto& target = addObject("Behind", targetMesh, 12.0f);
    FrameDescriptor frame;
    frame.camera = &camera; frame.renderWidth = 128u; frame.renderHeight = 96u;
    renderer.AddDescriptor<BaseSceneRenderer::SceneDescriptor>({ scene, std::nullopt, nullptr });
    camera.CacheMatrices(frame.renderWidth, frame.renderHeight);
    const auto first = renderer.ParseOcclusionFrameForTesting(frame);
    ASSERT_EQ(first.opaques.size(), 2u);
    const auto originalPackets = renderer.GetLastHZBOcclusionPrimitivePacketBuildResult();
    ASSERT_NE(originalPackets, nullptr);
    ASSERT_EQ(originalPackets->primitiveInputs.size(), 2u);
    const auto targetDraw = std::find_if(first.opaques.begin(), first.opaques.end(),
        [&](const auto& draw) { return draw.second.mesh == &targetMesh; });
    ASSERT_NE(targetDraw, first.opaques.end());
    const auto* descriptor = targetDraw->second.TryGetDescriptor<EngineDrawableDescriptor>();
    ASSERT_NE(descriptor, nullptr);
    const auto targetIndex = descriptor->stableSceneIdentity.primitiveIndex;
    const auto observeHidden = [&]
    {
        const auto packets = renderer.GetLastHZBOcclusionPrimitivePacketBuildResult();
        std::vector<uint32_t> flags(packets->primitiveInputs.size(), 0u);
        for (size_t index = 0u; index < flags.size(); ++index)
            if (packets->primitiveInputs[index].handle.index == targetIndex) flags[index] = 1u;
        return renderer.ObserveOcclusionForTesting(flags);
    };
    EXPECT_EQ(observeHidden().occludedPrimitiveCount, 1u);
    const auto occluded = renderer.ParseOcclusionFrameForTesting(frame);
    ASSERT_EQ(occluded.opaques.size(), 1u);
    EXPECT_EQ(occluded.opaques.front().second.mesh, &frontMesh);
    EXPECT_EQ(originalPackets->primitiveInputs.size(), 2u)
        << "A published packet owner retained by a reader must remain immutable.";
    for (size_t stableFrame = 0u; stableFrame < 8u; ++stableFrame)
    {
        EXPECT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 1u);
        EXPECT_FALSE(renderer.GetLastHZBOcclusionFrameInput().requestObservation);
        EXPECT_EQ(renderer.GetLastHZBOcclusionPrimitivePacketBuildResult(), originalPackets)
            << "An unchanged depth scene retains its completed query without rebuilding packets.";
    }

    camera.SetPosition({ 1.0f, 0.0f, 0.0f });
    camera.CacheMatrices(frame.renderWidth, frame.renderHeight);
    EXPECT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 2u)
        << "A changed camera must recover conservatively before new observations arrive.";
    EXPECT_FALSE(renderer.GetLastHZBOcclusionFrameInput().requestObservation);
    EXPECT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 2u);
    EXPECT_TRUE(renderer.GetLastHZBOcclusionFrameInput().requestObservation);
    EXPECT_EQ(observeHidden().occludedPrimitiveCount, 1u);
    EXPECT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 1u);
    target.GetTransform()->SetWorldPosition(forward * 12.0f + NLS::Maths::Vector3{ 0.25f, 0.0f, 0.0f });
    EXPECT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 2u)
        << "Changed transforms must invalidate the prior hidden classification.";
    renderer.ParseOcclusionFrameForTesting(frame);
    EXPECT_EQ(observeHidden().occludedPrimitiveCount, 1u);
    EXPECT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 1u);
    front.GetTransform()->SetWorldPosition(forward * 6.0f + NLS::Maths::Vector3{ 1.0f, 0.0f, 0.0f });
    EXPECT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 2u)
        << "Moving an occluder reveals unchanged targets immediately.";
    renderer.ParseOcclusionFrameForTesting(frame);
    EXPECT_EQ(observeHidden().occludedPrimitiveCount, 1u);
    EXPECT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 1u);
    ASSERT_TRUE(scene.DestroyGameObject(front));
    const auto afterRemoval = renderer.ParseOcclusionFrameForTesting(frame);
    ASSERT_EQ(afterRemoval.opaques.size(), 1u);
    EXPECT_EQ(afterRemoval.opaques.front().second.mesh, &targetMesh)
        << "Removing an occluder invalidates hidden targets even when their own bounds did not change.";
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, AdditiveOccluderChangesInvalidateUnchangedPrimaryTargetsBeforeGather)
{
    using namespace NLS::Engine;
    using namespace NLS::Render;
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    DriverTestAccess::SetExplicitDevice(driver, std::make_shared<TestExplicitDevice>());
    PackageProbeSceneRenderer renderer(driver);
    auto* shader = CreateTestGraphicsShader("App/Assets/Engine/Shaders/Standard.hlsl");
    ASSERT_NE(shader, nullptr);
    Material material(shader);
    Mesh frontMesh(MakeTriangleVertices(), {}, 0u, MeshBufferUploadMode::CpuToGpu);
    Mesh targetMesh(MakeTriangleVertices(), {}, 0u, MeshBufferUploadMode::CpuToGpu);
    NLS::Engine::Scene primary, additive;
    NLS::Maths::Transform cameraTransform;
    Camera camera(&cameraTransform);
    const auto forward = camera.transform->GetWorldForward();
    const auto addObject = [&](NLS::Engine::Scene& scene, Mesh& mesh, float distance)
        -> NLS::Engine::GameObject&
    {
        auto& object = scene.CreateGameObject("OcclusionFixture");
        object.AddComponent<NLS::Engine::MeshFilter>()->SetMesh(&mesh);
        object.AddComponent<NLS::Engine::MeshRenderer>()->FillWithMaterial(material);
        object.GetTransform()->SetWorldPosition(forward * distance);
        return object;
    };
    addObject(primary, targetMesh, 12.0f);
    auto& front = addObject(additive, frontMesh, 6.0f);
    FrameDescriptor frame;
    frame.camera = &camera;
    frame.renderWidth = 128u;
    frame.renderHeight = 96u;
    renderer.AddDescriptor<BaseSceneRenderer::SceneDescriptor>({ primary, std::nullopt, nullptr, { &additive } });
    camera.CacheMatrices(frame.renderWidth, frame.renderHeight);
    ASSERT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 2u);
    ASSERT_EQ(renderer.GetLastHZBOcclusionPrimitivePacketBuildResult()->primitiveInputs.size(), 2u);
    EXPECT_EQ(renderer.ObserveOcclusionForTesting({ 1u, 0u }).occludedPrimitiveCount, 1u);
    ASSERT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 1u);

    front.GetTransform()->SetWorldPosition(forward * 6.0f + NLS::Maths::Vector3{ 1.0f, 0.0f, 0.0f });
    EXPECT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 2u)
        << "The additive scene must synchronize before primary-scene visibility consumes old history.";
    renderer.ParseOcclusionFrameForTesting(frame);
    EXPECT_EQ(renderer.ObserveOcclusionForTesting({ 1u, 0u }).occludedPrimitiveCount, 1u);
    EXPECT_EQ(renderer.ParseOcclusionFrameForTesting(frame).opaques.size(), 1u);

    renderer.RemoveDescriptor<BaseSceneRenderer::SceneDescriptor>();
    renderer.AddDescriptor<BaseSceneRenderer::SceneDescriptor>({ primary, std::nullopt, nullptr });
    const auto afterRemoval = renderer.ParseOcclusionFrameForTesting(frame);
    ASSERT_EQ(afterRemoval.opaques.size(), 1u);
    EXPECT_EQ(afterRemoval.opaques.front().second.mesh, &targetMesh);
    EXPECT_TRUE(NLS::Render::ShaderLoader::Destroy(shader));
}

TEST(RendererFrameObjectBindingTests, DeferredThreadedOffscreenPackageCarriesExternalOutputAttachmentViewForLightingPass)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    NLS::Render::Framebuffer outputBuffer(256u, 144u);
    NLS::Engine::DeferredSceneRenderer renderer(driver);
    NLS::Render::Mesh sceneMesh(
        MakeTriangleVertices(),
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        {{0.0f, 0.0f, 0.0f}, 1.0f});
    auto* gbufferShader = NLS::Engine::DeferredSceneRendererTestAccess::GetGBufferShader(renderer);
    ASSERT_NE(gbufferShader, nullptr);
    if (gbufferShader->GetCompiledArtifacts().empty())
        GTEST_SKIP() << "Deferred threaded offscreen packaging requires compiled shader artifacts.";
    NLS::Render::Material sceneMaterial;
    sceneMaterial.SetShader(gbufferShader);

    NLS::Engine::Scene scene;
    auto& meshActor = scene.CreateGameObject("MeshActor");
    auto* meshFilter = meshActor.AddComponent<NLS::Engine::MeshFilter>();
    ASSERT_NE(meshFilter, nullptr);
    meshFilter->SetMesh(&sceneMesh);
    auto* meshRenderer = meshActor.AddComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(meshRenderer, nullptr);
    meshRenderer->FillWithMaterial(sceneMaterial);
    meshActor.GetTransform()->SetWorldPosition({0.0f, 0.0f, -6.0f});
    scene.CreateGameObject("LightActor").AddComponent<NLS::Engine::LightComponent>();
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    frameDescriptor.outputBuffer = &outputBuffer;

    using NLS::Render::ERasterizationMode;
    for (const auto mode : { ERasterizationMode::FILL, ERasterizationMode::LINE, ERasterizationMode::FILL })
    {
        SCOPED_TRACE(static_cast<int>(mode));
        NLS::Render::DriverUIAccess::SetPolygonMode(driver, mode);
        renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
            scene, std::nullopt, nullptr
        });
        auto observedScene = NLS::Tests::ObserveNextRenderSceneForTest(driver);
        ASSERT_NO_THROW(renderer.BeginFrame(frameDescriptor));
        EXPECT_FALSE(renderer.HasPendingLightGridFrameInputs());
        ASSERT_NO_THROW(renderer.EndFrame());

        EXPECT_EQ(observedScene.wait_for(std::chrono::seconds::zero()), std::future_status::timeout);
        ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
        ASSERT_EQ(observedScene.wait_for(std::chrono::seconds::zero()), std::future_status::ready);
        const auto package = observedScene.get();
        ASSERT_EQ(package.passCommandInputs.size(), 2u);
        const auto& geometryPass = package.passCommandInputs[0];
        ASSERT_EQ(geometryPass.recordedDrawCommands.size(), 1u);
        ASSERT_NE(geometryPass.recordedDrawCommands.front().pipeline, nullptr);
        EXPECT_EQ(geometryPass.recordedDrawCommands.front().pipeline->GetDesc().rasterState.wireframe,
            mode == ERasterizationMode::LINE);

        const auto& lightingPass = package.passCommandInputs[1];
        EXPECT_EQ(lightingPass.kind, NLS::Render::RenderPassCommandKind::Lighting);
        EXPECT_FALSE(lightingPass.targetsSwapchain);
        EXPECT_TRUE(lightingPass.usesColorAttachment);
        ASSERT_FALSE(lightingPass.colorAttachmentViews.empty());
        EXPECT_NE(lightingPass.colorAttachmentViews.front(), nullptr);
        ASSERT_EQ(lightingPass.recordedDrawCommands.size(), 1u);
        ASSERT_NE(lightingPass.recordedDrawCommands.front().pipeline, nullptr);
        EXPECT_FALSE(lightingPass.recordedDrawCommands.front().pipeline->GetDesc().rasterState.wireframe);
        ASSERT_FALSE(package.extractedTextures.empty());
        EXPECT_NE(package.extractedTextures.front(), nullptr);
    }
}

TEST(RendererFrameObjectBindingTests, SceneViewWireframeSwitchSkipsShadedPassesAndPreservesCurrentDepth)
{
    using namespace NLS::Engine;
    using namespace NLS::Render;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    DriverTestAccess::SetExplicitDevice(driver, std::make_shared<TestExplicitDevice>());

    NLS::Render::Framebuffer output(128u, 96u);
    DeferredSceneRenderer renderer(driver);
    auto* shader = DeferredSceneRendererTestAccess::GetGBufferShader(renderer);
    ASSERT_NE(shader, nullptr);
    NLS_FRAME_OBJECT_BINDING_SKIP_IF_NATIVE_DXC_UNAVAILABLE();
    NLS::Render::Material material(shader);
    NLS::Render::Mesh mesh(MakeTriangleVertices(), {}, 0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        {{0.0f, 0.0f, 0.0f}, 1.0f});
    NLS::Engine::Scene scene;
    auto& object = scene.CreateGameObject("Wireframe switch regression");
    object.AddComponent<NLS::Engine::MeshFilter>()->SetMesh(&mesh);
    object.AddComponent<NLS::Engine::MeshRenderer>()->FillWithMaterial(material);
    object.GetTransform()->SetWorldPosition({0.0f, 0.0f, -6.0f});
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frame;
    frame.renderWidth = 128u;
    frame.renderHeight = 96u;
    frame.camera = &camera;
    frame.outputBuffer = &output;

    std::shared_ptr<NLS::Render::RHIGraphicsPipeline> previousWirePipeline;
    for (const auto mode : {SceneGeometryDrawMode::Shaded, SceneGeometryDrawMode::Wireframe,
        SceneGeometryDrawMode::Wireframe, SceneGeometryDrawMode::Shaded})
    {
        SCOPED_TRACE(static_cast<int>(mode));
        BaseSceneRenderer::SceneDescriptor descriptor{scene, std::nullopt, nullptr};
        descriptor.viewOptions.geometryMode = mode;
        descriptor.suppressHZBOcclusion = true;
        renderer.AddDescriptor<BaseSceneRenderer::SceneDescriptor>(std::move(descriptor));
        auto observed = NLS::Tests::ObserveNextRenderSceneForTest(driver);
        renderer.BeginFrame(frame);
        const auto helperDepth = renderer.GetDeferredPreparedSceneDepthViewForEditorHelpers();
        renderer.EndFrame();
        ASSERT_TRUE(DriverTestAccess::TryDrainThreadedRendering(driver));
        ASSERT_EQ(observed.wait_for(std::chrono::seconds::zero()), std::future_status::ready);
        const auto package = observed.get();
        const bool wire = mode == SceneGeometryDrawMode::Wireframe;
        size_t shadedPasses = 0u, diagnosticDraws = 0u;
        for (const auto& pass : package.passCommandInputs)
        {
            if (pass.kind == RenderPassCommandKind::GBuffer || pass.kind == RenderPassCommandKind::Lighting)
                ++shadedPasses;
            if (pass.debugName == "SceneDebugGeometry")
            {
                diagnosticDraws += pass.recordedDrawCommands.size();
                EXPECT_EQ(pass.depthStencilAttachmentView, helperDepth);
                ASSERT_EQ(pass.recordedDrawCommands.size(), 1u);
                EXPECT_TRUE(pass.recordedDrawCommands.front().pipeline->GetDesc().rasterState.wireframe);
                if (previousWirePipeline)
                    EXPECT_EQ(pass.recordedDrawCommands.front().pipeline, previousWirePipeline)
                        << "An unchanged wireframe frame must reuse its graphics pipeline.";
                previousWirePipeline = pass.recordedDrawCommands.front().pipeline;
            }
        }
        EXPECT_EQ(shadedPasses, wire ? 0u : 2u);
        EXPECT_EQ(diagnosticDraws, wire ? 1u : 0u);
    }
}

TEST(RendererFrameObjectBindingTests, DeferredRenderCommandHandlesMissingDescriptor)
{
    using namespace NLS::Render;
    class DescriptorProbeRenderer final : public NLS::Engine::DeferredSceneRenderer
    {
    public:
        using DeferredSceneRenderer::DeferredSceneRenderer;
        using DeferredSceneRenderer::DeferredSceneDescriptor;
    };

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    DriverTestAccess::SetExplicitDevice(driver, std::make_shared<TestExplicitDevice>());
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.deferPipelineResourcesUntilFirstFrame = true;
    DescriptorProbeRenderer renderer(driver, options);
    NLS::Engine::Scene scene;
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frame;
    frame.renderWidth = 64u;
    frame.renderHeight = 64u;
    frame.camera = &camera;
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>(
        {scene, std::nullopt, nullptr});

    auto observedScene = NLS::Tests::ObserveNextRenderSceneForTest(driver);
    ASSERT_NO_THROW(renderer.BeginFrame(frame));
    ASSERT_TRUE(renderer.IsFrameActive());
    ASSERT_TRUE(renderer.HasDescriptor<DescriptorProbeRenderer::DeferredSceneDescriptor>());
    renderer.RemoveDescriptor<DescriptorProbeRenderer::DeferredSceneDescriptor>();
    ASSERT_NO_THROW(renderer.DrawFrame());
    ASSERT_NO_THROW(renderer.EndFrame());
    ASSERT_TRUE(renderer.WasLastThreadedFramePublished());
    ASSERT_TRUE(DriverRendererAccess::TryDrainThreadedRendering(driver, true));
    ASSERT_EQ(observedScene.wait_for(std::chrono::seconds::zero()), std::future_status::ready);
    const auto package = observedScene.get();
    EXPECT_TRUE(package.recordedDrawCommands.empty());
    EXPECT_TRUE(package.passCommandInputs.empty());
}

TEST(RendererFrameObjectBindingTests, DeferredEmptySceneRenderCommandDoesNotCreateLightingWork)
{
    using namespace NLS::Render;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    DriverTestAccess::SetExplicitDevice(driver, std::make_shared<TestExplicitDevice>());
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.deferPipelineResourcesUntilFirstFrame = true;
    NLS::Engine::DeferredSceneRenderer renderer(driver, options);
    NLS::Engine::Scene scene;
    scene.CreateGameObject("LightOnly").AddComponent<NLS::Engine::LightComponent>();
    NLS::Render::Framebuffer output(64u, 64u);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frame;
    frame.renderWidth = 64u;
    frame.renderHeight = 64u;
    frame.camera = &camera;
    frame.outputBuffer = &output;
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>(
        {scene, std::nullopt, nullptr});

    auto observedScene = NLS::Tests::ObserveNextRenderSceneForTest(driver);
    auto observedRhiFrame = NLS::Tests::ObserveNextRhiFrameForTest(driver);
    ASSERT_NO_THROW(renderer.BeginFrame(frame));
    ASSERT_TRUE(renderer.IsFrameActive());
    EXPECT_EQ(renderer.GetLastThreadedFrameId(), 0u);
    ASSERT_NO_THROW(renderer.DrawFrame());
    ASSERT_NO_THROW(renderer.EndFrame());
    ASSERT_TRUE(renderer.WasLastThreadedFramePublished());
    ASSERT_TRUE(DriverRendererAccess::TryDrainThreadedRendering(driver, true));
    ASSERT_EQ(observedScene.wait_for(std::chrono::seconds::zero()), std::future_status::ready);
    const auto package = observedScene.get();
    EXPECT_EQ(renderer.GetLastThreadedFrameId(), package.frameId);
    EXPECT_TRUE(package.recordedDrawCommands.empty());
    EXPECT_TRUE(package.passCommandInputs.empty());
    EXPECT_FALSE(package.targetsSwapchain);
    ASSERT_EQ(observedRhiFrame.wait_for(std::chrono::seconds::zero()), std::future_status::ready);
    const auto submission = observedRhiFrame.get();
    EXPECT_TRUE(submission.submittedSuccessfully);
    EXPECT_EQ(submission.commandRecordingFailureCount, 0u);
    ASSERT_FALSE(package.extractedTextures.empty());
    EXPECT_EQ(package.extractedTextures.front(), output.GetExplicitTextureHandle());
    EXPECT_FALSE(renderer.HasPendingLightGridFrameInputs());
    EXPECT_FALSE(NLS::Engine::DeferredSceneRendererTestAccess::
        HasDeferredThreadedPipelineResourcesForTesting(renderer));
    EXPECT_EQ(NLS::Engine::DeferredSceneRendererTestAccess::GetGBufferAlbedoTexture(renderer), nullptr);
}

TEST(RendererFrameObjectBindingTests, DeferredHelperDepthFirstUseAndResizeExecuteOnRenderThread)
{
    using namespace NLS::Render;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Driver driver(settings);
    const ScopedDriverService driverService(driver);
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    NLS::Engine::DeferredSceneRenderer renderer(driver, options);
    NLS::Engine::Scene scene;
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frame;
    frame.renderWidth = 128u;
    frame.renderHeight = 96u;
    frame.camera = &camera;
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>(
        {scene, std::nullopt, nullptr});
    renderer.BeginFrame(frame);
    device->textureCreationThreads.clear();
    const auto firstDepth = renderer.GetDeferredPreparedSceneDepthViewForEditorHelpers();
    ASSERT_NE(firstDepth, nullptr);
    ASSERT_NE(firstDepth->GetTexture(), nullptr);
    EXPECT_EQ(firstDepth->GetTexture()->GetDesc().extent.width, 128u);
    const auto creationCount = device->textureCreationThreads.size();
    EXPECT_EQ(renderer.GetDeferredPreparedSceneDepthViewForEditorHelpers(), firstDepth);
    EXPECT_EQ(device->textureCreationThreads.size(), creationCount);
    ASSERT_GT(creationCount, 0u);
    for (const auto onRenderThread : device->textureCreationThreads)
        EXPECT_TRUE(onRenderThread);
    renderer.EndFrame();
    frame.renderWidth = 256u;
    frame.renderHeight = 144u;
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>(
        {scene, std::nullopt, nullptr});
    renderer.BeginFrame(frame);
    device->textureCreationThreads.clear();
    const auto resizedDepth = renderer.GetDeferredPreparedSceneDepthViewForEditorHelpers();
    ASSERT_NE(resizedDepth, nullptr);
    EXPECT_NE(resizedDepth->GetTexture(), firstDepth->GetTexture());
    EXPECT_EQ(resizedDepth->GetTexture()->GetDesc().extent.width, 256u);
    EXPECT_EQ(resizedDepth->GetTexture()->GetDesc().extent.height, 144u);
    EXPECT_EQ(firstDepth->GetTexture()->GetDesc().extent.width, 128u);
    ASSERT_GT(device->textureCreationThreads.size(), 0u);
    for (const auto onRenderThread : device->textureCreationThreads)
        EXPECT_TRUE(onRenderThread);
    renderer.EndFrame();
}

TEST(RendererFrameObjectBindingTests, RendererCachesCameraMatricesBeforeFrameObjectBindingBeginFrame)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    NLS::Render::CompositeRenderer renderer(driver);
    const NLS::Maths::Vector3 cameraPosition{ -10.0f, 3.0f, 10.0f };
    const NLS::Maths::Quaternion cameraRotation{ NLS::Maths::Vector3(0.0f, 135.0f, 0.0f) };
    NLS::Maths::Transform cameraTransform;
    cameraTransform.SetWorldPosition(cameraPosition);
    cameraTransform.SetWorldRotation(cameraRotation);
    NLS::Render::Camera camera(&cameraTransform);
    NLS::Maths::Transform expectedCameraTransform;
    expectedCameraTransform.SetWorldPosition(cameraPosition);
    expectedCameraTransform.SetWorldRotation(cameraRotation);
    NLS::Render::Camera expectedCamera(&expectedCameraTransform);
    expectedCamera.CacheMatrices(256u, 144u);
    const auto expectedViewMatrix = expectedCamera.GetViewMatrix();

    auto provider = std::make_unique<CameraMatrixProbeBindingProvider>(renderer, camera);
    auto* providerPtr = provider.get();
    renderer.SetFrameObjectBindingProvider(std::move(provider));

    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;

    ASSERT_NO_THROW(renderer.BeginFrame(frameDescriptor));
    for (size_t index = 0u; index < std::size(providerPtr->observedViewMatrix.data); ++index)
        EXPECT_FLOAT_EQ(providerPtr->observedViewMatrix.data[index], expectedViewMatrix.data[index]);
    ASSERT_NO_THROW(renderer.EndFrame());
}

TEST(RendererFrameObjectBindingTests, ForwardThreadedOffscreenPackageRegistersExternalOutputExtraction)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    const ScopedDriverService driverService(driver);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    NLS::Render::Framebuffer outputBuffer(256u, 144u);
    NLS::Engine::ForwardSceneRenderer renderer(driver);

    NLS::Engine::Scene scene;
    scene.CreateGameObject("MeshActor").AddComponent<NLS::Engine::MeshRenderer>();
    renderer.AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({
        scene,
        std::nullopt,
        nullptr
    });

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 256u;
    frameDescriptor.renderHeight = 144u;
    frameDescriptor.camera = &camera;
    frameDescriptor.outputBuffer = &outputBuffer;

    auto observedScene = NLS::Tests::ObserveNextRenderSceneForTest(driver);
    ASSERT_NO_THROW(renderer.BeginFrame(frameDescriptor));
    EXPECT_FALSE(renderer.HasPendingLightGridFrameInputs());
    ASSERT_NO_THROW(renderer.EndFrame());

    EXPECT_EQ(observedScene.wait_for(std::chrono::seconds::zero()), std::future_status::timeout);
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
    ASSERT_EQ(observedScene.wait_for(std::chrono::seconds::zero()), std::future_status::ready);
    const auto package = observedScene.get();
    ASSERT_FALSE(package.passCommandInputs.empty());
    ASSERT_FALSE(package.extractedTextures.empty());
    EXPECT_EQ(
        package.extractedTextures.front(),
        outputBuffer.GetExplicitTextureHandle());
}
namespace
{
    struct DistanceFieldSnapshotFixture : LegacyObjectBindingFixture
    {
        DistanceFieldSnapshotFixture()
            : mesh(MakeTriangleVertices(), {}, 0u, NLS::Render::MeshBufferUploadMode::CpuToGpu,
                {{0, 0, 0}, 1.f})
        {
            namespace ca = NLS::Core;
            namespace df = NLS::Render;
            material.SetShader(CreateReflectionOnlyObjectDataShader());
            manifest.sourceAssetId = ca::AssetId::New();
            manifest.targetPlatform = "editor";
            meshPath = "df-snapshot/" + NLS::Guid::New().ToString() + "/mesh.nmesh";
            const std::string key = "mesh:mesh/snapshot/primitive/0";
            manifest.subAssets.push_back({manifest.sourceAssetId, key, ca::ArtifactType::Mesh,
                "mesh", "editor", meshPath, "mesh", "Mesh"});
            manifest.subAssets.push_back({manifest.sourceAssetId, df::DistanceFieldSubAssetKey(key), ca::ArtifactType::MeshDistanceField,
                "mesh-distance-field", "editor", meshPath + ".nldf", "field", "Field"});
            df::RegisterDistanceFieldManifest(manifest);
            mesh.SetSourceArtifactPath(meshPath);
            options.defaultMaterial = &material;
            options.trustSceneRenderContentRevision = true;
            for (uint32_t index = 0; index < 8; ++index) AddObject();
            Sync();
        }
        ~DistanceFieldSnapshotFixture()
        {
            manifest.subAssets.clear();
            NLS::Render::RegisterDistanceFieldManifest(manifest);
        }
        NLS::Engine::GameObject* AddObject()
        {
            auto& object = scene.CreateGameObject("DF snapshot object");
            object.AddComponent<NLS::Engine::MeshFilter>()->SetMesh(&mesh);
            object.AddComponent<NLS::Engine::MeshRenderer>()->FillWithMaterial(material);
            objects.push_back(&object);
            return &object;
        }
        void Sync() { (void)NLS::Tests::SynchronizeSceneForTest(renderScene, scene, options); }
        auto Snapshot() { return NLS::Tests::RunOnRenderThread([&] { return renderScene.GetDistanceFieldObjectSnapshot(); }); }
        uint64_t Inspections() const { return renderScene.GetDistanceFieldObjectInspectionCountForTesting(); }
        NLS::Render::Material material;
        NLS::Render::Mesh mesh;
        NLS::Core::ArtifactManifest manifest;
        std::string meshPath;
        NLS::Engine::Scene scene;
        NLS::Engine::RenderScene renderScene;
        NLS::Engine::RenderSceneSyncOptions options;
        std::vector<NLS::Engine::GameObject*> objects;
    };
}

TEST(DistanceFieldObjectSnapshotTests, CameraOnlyFramesReuseSnapshotAndDirtySlotsAccumulate)
{
    DistanceFieldSnapshotFixture fixture;
    const auto original = fixture.Snapshot();
    ASSERT_EQ(original->size(), 8u);
    const auto initialInspections = fixture.Inspections();
    for (uint32_t frame = 0; frame < 4; ++frame)
    {
        // Camera visibility changes do not modify the scene's DF object inputs.
        NLS::Engine::RenderSceneVisibilityOptions visibility;
        visibility.cameraPosition = {float(frame), 2, 3};
        (void)fixture.renderScene.GatherVisibleCommands(visibility);
        fixture.Sync();
        EXPECT_EQ(fixture.Snapshot(), original);
    }
    EXPECT_EQ(fixture.Inspections(), initialInspections);
    fixture.objects[2]->GetTransform()->SetWorldPosition({3, 4, 5});
    fixture.Sync();
    const auto moved = fixture.Snapshot();
    EXPECT_NE(moved, original);
    EXPECT_EQ(fixture.Inspections() - initialInspections, 1u);
    EXPECT_FLOAT_EQ((*original)[2].localToWorld.data[3], 0.f);
    EXPECT_FLOAT_EQ((*moved)[2].localToWorld.data[3], 3.f);
    fixture.objects[1]->GetTransform()->SetWorldPosition({8, 0, 0});
    fixture.Sync();
    fixture.objects[3]->GetTransform()->SetWorldPosition({9, 0, 0});
    fixture.Sync();
    const auto accumulated = fixture.Snapshot();
    EXPECT_EQ(fixture.Inspections() - initialInspections, 3u);
    EXPECT_FLOAT_EQ((*accumulated)[1].localToWorld.data[3], 8.f);
    EXPECT_FLOAT_EQ((*accumulated)[3].localToWorld.data[3], 9.f);
    EXPECT_EQ(fixture.Snapshot(), accumulated);
}

TEST(DistanceFieldObjectSnapshotTests, MembershipFlagsSourceReimportAndPathChangesInvalidate)
{
    DistanceFieldSnapshotFixture fixture;
    const auto original = fixture.Snapshot();
    auto* renderer = fixture.objects[0]->GetComponent<NLS::Engine::MeshRenderer>();
    ASSERT_NE(renderer, nullptr);
    renderer->SetAffectDistanceField(false);
    fixture.Sync();
    EXPECT_EQ(fixture.Snapshot()->size(), 7u);
    renderer->SetAffectDistanceField(true);
    renderer->SetDistanceFieldMostlyStatic(false);
    fixture.Sync();
    auto snapshot = fixture.Snapshot();
    ASSERT_EQ(snapshot->size(), 8u);
    EXPECT_FALSE(snapshot->front().mostlyStatic);
    auto* added = fixture.AddObject();
    fixture.Sync();
    EXPECT_EQ(fixture.Snapshot()->size(), 9u);
    ASSERT_TRUE(fixture.scene.DestroyGameObject(*added));
    fixture.scene.CollectGarbages();
    fixture.Sync();
    EXPECT_EQ(fixture.Snapshot()->size(), 8u);
    const auto rasterEpoch = NLS::Render::Mesh::GetGlobalMutationEpoch();
    fixture.mesh.SetSourceArtifactPath("no-distance-field-source");
    EXPECT_EQ(NLS::Render::Mesh::GetGlobalMutationEpoch(), rasterEpoch);
    EXPECT_TRUE(fixture.Snapshot()->empty());
    fixture.mesh.SetSourceArtifactPath(fixture.meshPath);
    EXPECT_EQ(fixture.Snapshot()->size(), 8u);
    fixture.manifest.subAssets.pop_back();
    NLS::Render::RegisterDistanceFieldManifest(fixture.manifest);
    EXPECT_TRUE(fixture.Snapshot()->empty());
    EXPECT_EQ(original->size(), 8u);
    EXPECT_TRUE(original->front().mostlyStatic);
}

TEST(DistanceFieldObjectSnapshotTests, ClearingAndMovingScenesPreserveOldSnapshotOwners)
{
    DistanceFieldSnapshotFixture fixture;
    const auto original = fixture.Snapshot();
    fixture.renderScene.ClearDistanceFieldObjectCache();
    EXPECT_EQ(original->size(), 8u);
    EXPECT_NE(fixture.Snapshot(), original);
    NLS::Engine::RenderScene target;
    const auto empty = target.GetDistanceFieldObjectSnapshot();
    EXPECT_TRUE(empty->empty());
    target = std::move(fixture.renderScene);
    const auto moved = target.GetDistanceFieldObjectSnapshot();
    EXPECT_EQ(moved->size(), 8u);
    EXPECT_TRUE(fixture.renderScene.GetDistanceFieldObjectSnapshot()->empty());
    EXPECT_TRUE(empty->empty());
    EXPECT_EQ(original->size(), 8u);
}

TEST(DistanceFieldDemandTests, InactiveFramesSkipMaintenanceAndRequestsResumeIt)
{
    LegacyObjectBindingFixture fixture;
    fixture.device->SetDistanceFieldSupport(true);
    PackageProbeSceneRenderer renderer(fixture.driver);
    const auto bufferCount = fixture.device->buffers.size();
    const auto textureCount = fixture.device->textureCreationThreads.size();
    for (int frame = 0; frame < 3; ++frame)
    {
        const auto package = renderer.PrepareDistanceFieldForTesting(fixture.frame);
        EXPECT_TRUE(package.passCommandInputs.empty());
        EXPECT_FALSE(renderer.GetDistanceFieldStats().maintenanceActive);
        EXPECT_EQ(renderer.GetDistanceFieldGpuResources(), nullptr);
    }
    EXPECT_EQ(fixture.device->buffers.size(), bufferCount);
    EXPECT_EQ(fixture.device->textureCreationThreads.size(), textureCount);
    NLS::Render::DistanceFieldDebugSettings debug;
    debug.visualization = NLS::Render::DistanceFieldVisualization::Global;
    (void)renderer.PrepareDistanceFieldForTesting(fixture.frame, debug);
    EXPECT_TRUE(renderer.GetDistanceFieldStats().maintenanceActive);
    // This mock intentionally has no volume UAV formats: demand must reach the
    // system and report its limitation, rather than silently skip requested work.
    EXPECT_FALSE(renderer.GetDistanceFieldStats().diagnostic.empty());
    (void)renderer.PrepareDistanceFieldForTesting(fixture.frame);
    EXPECT_FALSE(renderer.GetDistanceFieldStats().maintenanceActive);
    debug = {}; debug.forceRebuild = true;
    (void)renderer.PrepareDistanceFieldForTesting(fixture.frame, debug);
    EXPECT_TRUE(renderer.GetDistanceFieldStats().maintenanceActive);
    (void)renderer.PrepareDistanceFieldForTesting(fixture.frame, {}, true);
    EXPECT_TRUE(renderer.GetDistanceFieldStats().maintenanceActive);
    fixture.device->SetDistanceFieldSupport(false);
    (void)renderer.PrepareDistanceFieldForTesting(fixture.frame, {}, true);
    EXPECT_FALSE(renderer.GetDistanceFieldStats().maintenanceActive);
}

TEST(DistanceFieldDemandTests, QueuedForwardAndDeferredFramesUseCapturedSamplingDemand)
{
    const auto verify = []<class SceneRenderer>()
    {
        LegacyObjectBindingFixture fixture;
        fixture.device->SetDistanceFieldSupport(true);
        NLS::Render::Framebuffer output(256u, 144u);
        SceneRenderer renderer(fixture.driver);
        NLS::Engine::Scene scene;
        fixture.frame.outputBuffer = &output;
        for (const bool captured : {false, true, false})
        {
            renderer.SetDistanceFieldSamplingRequired(captured);
            renderer.template AddDescriptor<NLS::Engine::BaseSceneRenderer::SceneDescriptor>({scene, std::nullopt, nullptr});
            renderer.BeginFrame(fixture.frame);
            renderer.EndFrame();
            renderer.SetDistanceFieldSamplingRequired(!captured);
            ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(fixture.driver));
            EXPECT_EQ(renderer.GetDistanceFieldStats().maintenanceActive, captured);
        }
    };
    verify.operator()<NLS::Engine::ForwardSceneRenderer>();
    verify.operator()<NLS::Engine::DeferredSceneRenderer>();
}
