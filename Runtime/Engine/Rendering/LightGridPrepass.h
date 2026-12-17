#pragma once

#include <array>
#include <memory>
#include <optional>
#include <vector>

#include <fg/FrameGraph.hpp>

#include <Rendering/Context/RenderScenePackage.h>
#include <Rendering/Data/FrameDescriptor.h>
#include <Rendering/Data/LightingDescriptor.h>
#include <Rendering/FrameGraph/FrameGraphExecutionTypes.h>
#include <Rendering/Resources/Shader.h>
#include <Rendering/Resources/ShaderParameterStruct.h>
#include <Rendering/RHI/Utils/PipelineCache/PipelineCache.h>

#include "Rendering/ClusteredShading.h"
#include "EngineDef.h"

namespace NLS::Render
{
    class Driver;
}

namespace NLS::Render
{
    class RHIBindingLayout;
    class RHIBindingSet;
    class RHIBuffer;
    class RHIComputePipeline;
    class RHIPipelineLayout;
}

namespace NLS::Render
{
    struct EngineDiagnosticsSettings;
}

namespace NLS::Engine
{
    class NLS_ENGINE_API LightGridPrepass
    {
    public:
        struct CapturedLight
        {
            NLS::Maths::Vector3 position{ 0.0f, 0.0f, 0.0f };
            NLS::Maths::Vector3 forward{ 0.0f, 0.0f, -1.0f };
            NLS::Maths::Vector3 color{ 1.0f, 1.0f, 1.0f };
            float range = 10.0f;
            float intensity = 1.0f;
            float outerCutoff = 15.0f;
            NLS::Render::ELightType type = NLS::Render::ELightType::POINT;
        };

        struct PreparedFrameInputs
        {
            std::vector<CapturedLight> lights;
            bool hasSkyboxTexture = false;
        };

        struct PreparedComputeRequest
        {
            NLS::Render::FrameDescriptor frameDescriptor{};
            std::shared_ptr<LightGridPrepass> lightGridPrepass;
            std::optional<PreparedFrameInputs> preparedFrameInputs;
        };

        explicit LightGridPrepass(NLS::Render::Driver& driver);
        ~LightGridPrepass();

        static PreparedFrameInputs CaptureFrameInputs(
            const NLS::Render::LightingDescriptor& lightingDescriptor,
            bool hasSkyboxTexture);

        bool Prepare(
            const NLS::Render::FrameDescriptor& frameDescriptor,
            const NLS::Render::LightingDescriptor& lightingDescriptor,
            bool hasSkyboxTexture = false);
        bool Prepare(
            const NLS::Render::FrameDescriptor& frameDescriptor,
            const PreparedFrameInputs& preparedFrameInputs);
        static PreparedComputeRequest BuildPreparedComputeRequest(
            const NLS::Render::FrameDescriptor& frameDescriptor,
            const std::shared_ptr<LightGridPrepass>& lightGridPrepass,
            const std::optional<PreparedFrameInputs>& preparedFrameInputs = {});
        static NLS::Render::PreparedComputeDispatchSource BuildPreparedComputeDispatchSource(
            const PreparedComputeRequest& preparedComputeRequest);
        static bool ShouldLogHotPathFailureDiagnostics(
            const NLS::Render::EngineDiagnosticsSettings& diagnostics);

        bool EnsureFallbackGraphicsPassBindingSet(
            const NLS::Render::FrameDescriptor& frameDescriptor,
            bool hasSkyboxTexture);
        bool EnsureFallbackGraphicsPassBindingSet(
            const NLS::Render::FrameDescriptor& frameDescriptor,
            const PreparedFrameInputs& preparedFrameInputs);
        static bool ShouldUseClusteredLighting(
            const NLS::Render::FrameDescriptor& frameDescriptor,
            const PreparedFrameInputs& preparedFrameInputs);
        const std::shared_ptr<NLS::Render::RHIBindingSet>& GetGraphicsPassBindingSet() const;
        NLS::Render::PreparedComputeDispatchSource GetPreparedComputeDispatchSource() const;
        std::vector<NLS::Render::RecordedComputeDispatchInput> GetPreparedComputeDispatchInputs() const;

    private:
        static constexpr uint32_t kDeferredSceneLightCapacity = 32u;
        static constexpr uint32_t kPackedLightWordStride = 16u;

        struct ForwardLightData
        {
            NLS::Maths::Matrix4 viewMatrix;
            NLS::Maths::Matrix4 projectionMatrix;
            NLS::Maths::Matrix4 inverseViewProjection;
            NLS::Maths::Matrix4 clipToView;
            NLS::Maths::Vector4 cameraWorldPositionNearPlane;
            NLS::Maths::Vector4 renderSizeFarPlane;
            NLS::Maths::Vector4 gridParams;
            NLS::Maths::Vector4 lightingParams;
            NLS::Maths::Vector4 zParams;
            NLS::Maths::Vector4 pixelParams;
            std::array<uint32_t, kDeferredSceneLightCapacity * kPackedLightWordStride> deferredSceneLightWords{};
        };

        static_assert(sizeof(ForwardLightData) % 16u == 0u);

        struct PackedFrameData
        {
            ForwardLightData forwardLightData{};
            std::vector<uint32_t> forwardLocalLightData;
            std::vector<uint32_t> numCulledLightsGrid;
            std::vector<uint32_t> culledLightDataGrid;
        };

        struct PreparedResourceCacheKey
        {
            uint32_t renderWidth = 0u;
            uint32_t renderHeight = 0u;
            float nearPlane = 0.0f;
            float farPlane = 0.0f;
            ClusteredShadingSettings settings{};
            bool hasSkyboxTexture = false;
            bool applyToneMapping = true;
            std::vector<CapturedLight> lights;
        };

        struct PreparedResourceCache
        {
            bool valid = false;
            PreparedResourceCacheKey key{};
            ForwardLightData forwardLightData{};
            std::shared_ptr<NLS::Render::RHIBuffer> forwardLightDataBuffer;
            std::shared_ptr<NLS::Render::RHIBindingSet> graphicsPassBindingSet;
            std::vector<NLS::Render::RecordedComputeDispatchInput> computeDispatchInputs;
        };

        struct PreparedBufferCache
        {
            std::shared_ptr<NLS::Render::RHIBuffer> numCulledLightsGrid;
            size_t numCulledLightsGridSize = 0u;
            std::shared_ptr<NLS::Render::RHIBuffer> culledLightDataGrid;
            size_t culledLightDataGridSize = 0u;
        };

        struct LightGridBuildParameters
        {
            static NLS::Render::ShaderParameterStruct Build();
            std::shared_ptr<NLS::Render::RHIBuffer> Forward;
            std::shared_ptr<NLS::Render::RHIBuffer> ForwardLocalLightBuffer;
            std::shared_ptr<NLS::Render::RHIBuffer> RWNumCulledLightsGrid;
            std::shared_ptr<NLS::Render::RHIBuffer> RWCulledLightDataGrid;
        };

        struct LightGridGraphicsParameters
        {
            static NLS::Render::ShaderParameterStruct Build();
            std::shared_ptr<NLS::Render::RHIBuffer> Forward;
            std::shared_ptr<NLS::Render::RHIBuffer> ForwardLocalLightBuffer;
            std::shared_ptr<NLS::Render::RHIBuffer> NumCulledLightsGrid;
            std::shared_ptr<NLS::Render::RHIBuffer> CulledLightDataGrid;
        };

        std::optional<PreparedResourceCacheKey> BuildPreparedResourceCacheKey(
            const NLS::Render::FrameDescriptor& frameDescriptor,
            const PreparedFrameInputs& preparedFrameInputs) const;
        bool TryReusePreparedResources(
            const PreparedResourceCacheKey& key,
            const ForwardLightData& forwardLightData);
        void StorePreparedResourceCache(const PreparedResourceCacheKey& key);
        static bool AreSamePreparedResourceCacheKeys(
            const PreparedResourceCacheKey& lhs,
            const PreparedResourceCacheKey& rhs);
        static bool AreSameForwardLightData(
            const ForwardLightData& lhs,
            const ForwardLightData& rhs);
        bool EnsureGraphicsBindingLayout();

        bool EnsureShadersLoaded();
        bool EnsurePipelines();
        bool BuildFrameData(
            const NLS::Render::FrameDescriptor& frameDescriptor,
            const NLS::Render::LightingDescriptor& lightingDescriptor,
            bool hasSkyboxTexture,
            PackedFrameData& outFrameData) const;
        bool BuildFrameData(
            const NLS::Render::FrameDescriptor& frameDescriptor,
            const PreparedFrameInputs& preparedFrameInputs,
            bool hasSkyboxTexture,
            PackedFrameData& outFrameData) const;
        bool BuildFallbackFrameData(
            const NLS::Render::FrameDescriptor& frameDescriptor,
            const PreparedFrameInputs& preparedFrameInputs,
            PackedFrameData& outFrameData) const;

    private:
        NLS::Render::Driver& m_driver;
        ClusteredShadingSettings m_settings;
        uint64_t m_buildShaderGeneration = 0u;
        const NLS::Render::RHIDevice* m_pipelineDevice = nullptr;
        NLS::Render::Shader* m_buildShader = nullptr;
        NLS::Render::GlobalShader m_buildGlobalShader;
        std::shared_ptr<NLS::Render::RHIPipelineLayout> m_buildPipelineLayout;
        std::shared_ptr<NLS::Render::RHIBindingLayout> m_buildBindingLayout;
        std::shared_ptr<NLS::Render::RHIBindingLayout> m_graphicsBindingLayout;
        std::shared_ptr<NLS::Render::RHIComputePipeline> m_buildPipeline;
        NLS::Render::PipelineCacheKey m_buildPipelineKey;
        std::shared_ptr<NLS::Render::RHIBindingSet> m_graphicsPassBindingSet;
        std::vector<NLS::Render::RecordedComputeDispatchInput> m_computeDispatchInputs;
        mutable PackedFrameData m_frameScratch;
        PreparedResourceCache m_preparedResourceCache;
        struct FallbackSlot
        {
            PreparedResourceCache current;
            std::shared_ptr<NLS::Render::RHIBindingSet> spare;
        };
        std::vector<FallbackSlot> m_fallbackResourceCaches;
        PreparedBufferCache m_preparedBufferCache;
    };

}
