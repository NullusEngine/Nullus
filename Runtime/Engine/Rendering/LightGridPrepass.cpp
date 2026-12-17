#include "Rendering/LightGridPrepass.h"
#include "Rendering/FrameBindingOwnership.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <string>
#include <string_view>

#include <Core/ResourceManagement/ShaderManager.h>
#include <Core/ServiceLocator.h>
#include <Debug/Logger.h>
#include <Math/Matrix4.h>
#include <Math/Vector3.h>
#include <Math/Vector4.h>
#include <Rendering/Context/DriverAccess.h>
#include <Rendering/FrameGraph/FrameGraphExecutionPlan.h>
#include <Rendering/RHI/BindingPointMap.h>
#include <Rendering/RHI/Core/RHIDevice.h>
#include <Rendering/RHI/Utils/PipelineCache/PipelineCache.h>
#include <Rendering/Resources/ComputeShaderUtils.h>
#include <Rendering/Shaders/LightGridShaders.h>
#include <Rendering/Settings/DriverSettings.h>

#include <Profiling/Profiler.h>

namespace
{
    constexpr uint32_t kLightWordStride = 16u;
    constexpr float kDefaultAmbientFloor = 0.05f;
    constexpr uint64_t kMaxLightGridBufferElementCount = 16ull * 1024ull * 1024ull;

    template<typename TValue>
    void AppendValueBytes(std::vector<uint8_t>& bytes, const TValue& value)
    {
        const auto* begin = reinterpret_cast<const uint8_t*>(&value);
        bytes.insert(bytes.end(), begin, begin + sizeof(TValue));
    }

    uint32_t PackFloat(float value)
    {
        uint32_t bits = 0u;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    }

    void PackCapturedLight(
        const NLS::Engine::LightGridPrepass::CapturedLight& light,
        std::vector<uint32_t>& packedWords)
    {
        packedWords.push_back(PackFloat(light.position.x));
        packedWords.push_back(PackFloat(light.position.y));
        packedWords.push_back(PackFloat(light.position.z));
        packedWords.push_back(PackFloat(light.range));

        packedWords.push_back(PackFloat(light.forward.x));
        packedWords.push_back(PackFloat(light.forward.y));
        packedWords.push_back(PackFloat(light.forward.z));
        packedWords.push_back(static_cast<uint32_t>(light.type));

        packedWords.push_back(PackFloat(light.color.x));
        packedWords.push_back(PackFloat(light.color.y));
        packedWords.push_back(PackFloat(light.color.z));
        packedWords.push_back(PackFloat(light.intensity));

        packedWords.push_back(PackFloat(light.outerCutoff));
        packedWords.push_back(0u);
        packedWords.push_back(0u);
        packedWords.push_back(0u);
    }

    bool ShouldLogLightGridHotPathFailureDiagnostics(const NLS::Render::Driver& driver)
    {
        return NLS::Engine::LightGridPrepass::ShouldLogHotPathFailureDiagnostics(
            NLS::Render::DriverRendererAccess::GetDiagnosticsSettings(driver));
    }

    void LogLightGridHotPathFailure(
        const NLS::Render::Driver& driver,
        const std::string& message)
    {
        if (ShouldLogLightGridHotPathFailureDiagnostics(driver))
            NLS_LOG_ERROR(message);
    }

    bool PipelineCacheKeysEqual(
        const NLS::Render::PipelineCacheKey& lhs,
        const NLS::Render::PipelineCacheKey& rhs)
    {
        return lhs.hash == rhs.hash &&
            lhs.backend == rhs.backend &&
            lhs.stableDebugName == rhs.stableDebugName;
    }

    bool IsPipelineCacheKeyUnset(const NLS::Render::PipelineCacheKey& key)
    {
        return key.hash == 0u &&
            key.backend == NLS::Render::NativeBackendType::None &&
            key.stableDebugName.empty();
    }

    bool MatchesPipelineCacheKey(
        const NLS::Render::PipelineCacheKey& cachedKey,
        const NLS::Render::PipelineCacheKey& currentKey)
    {
        return IsPipelineCacheKeyUnset(cachedKey) ||
            PipelineCacheKeysEqual(cachedKey, currentKey);
    }

    bool AreSameLightGridSettings(
        const NLS::Engine::ClusteredShadingSettings& lhs,
        const NLS::Engine::ClusteredShadingSettings& rhs)
    {
        return lhs.lightGridPixelSize == rhs.lightGridPixelSize &&
            lhs.gridSizeX == rhs.gridSizeX &&
            lhs.gridSizeY == rhs.gridSizeY &&
            lhs.gridSizeZ == rhs.gridSizeZ &&
            lhs.maxLightsPerCluster == rhs.maxLightsPerCluster;
    }

    bool AreSameCapturedLights(
        const std::vector<NLS::Engine::LightGridPrepass::CapturedLight>& lhs,
        const std::vector<NLS::Engine::LightGridPrepass::CapturedLight>& rhs)
    {
        if (lhs.size() != rhs.size())
            return false;

        for (size_t index = 0u; index < lhs.size(); ++index)
        {
            const auto& left = lhs[index];
            const auto& right = rhs[index];
            if (!(left.position == right.position) ||
                !(left.forward == right.forward) ||
                !(left.color == right.color) ||
                left.range != right.range ||
                left.intensity != right.intensity ||
                left.outerCutoff != right.outerCutoff ||
                left.type != right.type)
                return false;
        }

        return true;
    }

    std::shared_ptr<NLS::Render::RHIBuffer> FindBindingBuffer(
        const std::shared_ptr<NLS::Render::RHIBindingSet>& bindingSet,
        const std::string_view name,
        const NLS::Render::BindingType type,
        const uint32_t binding)
    {
        if (bindingSet == nullptr || bindingSet->GetDesc().layout == nullptr)
            return nullptr;

        const auto& layoutEntries = bindingSet->GetDesc().layout->GetDesc().entries;
        const auto layoutEntry = std::find_if(
            layoutEntries.begin(),
            layoutEntries.end(),
            [name, type, binding](const NLS::Render::RHIBindingLayoutEntry& entry)
            {
                return entry.name == name && entry.type == type && entry.binding == binding;
            });
        if (layoutEntry == layoutEntries.end())
            return nullptr;

        const auto& bindingEntries = bindingSet->GetDesc().entries;
        const auto bindingEntry = std::find_if(
            bindingEntries.begin(),
            bindingEntries.end(),
            [layoutEntry](const NLS::Render::RHIBindingSetEntry& entry)
            {
                return entry.type == layoutEntry->type && entry.binding == layoutEntry->binding;
            });
        return bindingEntry != bindingEntries.end() ? bindingEntry->buffer : nullptr;
    }

}

namespace NLS::Engine
{
    NLS::Render::ShaderParameterStruct LightGridPrepass::LightGridBuildParameters::Build()
    {
        return NLS::Render::LightGridBuildCS::GetStaticShaderType().GetRootParameterStructs().front();
    }

    NLS::Render::ShaderParameterStruct LightGridPrepass::LightGridGraphicsParameters::Build()
    {
        return NLS::Render::ShaderParameterStructBuilder("LightGridGraphicsParameters")
            .SetGroup(NLS::Render::ShaderParameterGroupKind::Pass)
            .AddUniformBuffer("ForwardLightData", 0u, sizeof(ForwardLightData), NLS::Render::ShaderStageMask::AllGraphics)
            .AddStructuredBuffer("u_ForwardLocalLightBuffer", 0u, NLS::Render::ShaderStageMask::AllGraphics)
            .AddStructuredBuffer("u_NumCulledLightsGrid", 1u, NLS::Render::ShaderStageMask::AllGraphics)
            .AddStructuredBuffer("u_CulledLightDataGrid", 2u, NLS::Render::ShaderStageMask::AllGraphics)
            .Build();
    }

    LightGridPrepass::LightGridPrepass(NLS::Render::Driver& driver)
        : m_driver(driver)
    {
    }

    LightGridPrepass::~LightGridPrepass() = default;

    bool LightGridPrepass::ShouldLogHotPathFailureDiagnostics(
        const NLS::Render::EngineDiagnosticsSettings& diagnostics)
    {
        return diagnostics.logRenderDrawPath;
    }

    LightGridPrepass::PreparedFrameInputs LightGridPrepass::CaptureFrameInputs(
        const NLS::Render::LightingDescriptor& lightingDescriptor,
        const bool hasSkyboxTexture)
    {
        NLS_PROFILE_SCOPE();
        PreparedFrameInputs preparedInputs;
        preparedInputs.hasSkyboxTexture = hasSkyboxTexture;
        preparedInputs.lights.reserve(lightingDescriptor.lights.size());

        for (const auto& lightRef : lightingDescriptor.lights)
        {
            const auto& light = lightRef.get();
            CapturedLight capturedLight;
            capturedLight.position = light.transform->GetWorldPosition();
            capturedLight.forward = light.transform->GetWorldForward();
            capturedLight.color = light.color;
            capturedLight.range = light.GetSafeRange();
            capturedLight.intensity = light.intensity;
            capturedLight.outerCutoff = light.outerCutoff;
            capturedLight.type = light.type;
            preparedInputs.lights.push_back(capturedLight);
        }

        return preparedInputs;
    }

    bool LightGridPrepass::Prepare(
        const NLS::Render::FrameDescriptor& frameDescriptor,
        const NLS::Render::LightingDescriptor& lightingDescriptor,
        const bool hasSkyboxTexture)
    {
        NLS_PROFILE_SCOPE();
        return Prepare(
            frameDescriptor,
            CaptureFrameInputs(lightingDescriptor, hasSkyboxTexture));
    }

    bool LightGridPrepass::Prepare(
        const NLS::Render::FrameDescriptor& frameDescriptor,
        const PreparedFrameInputs& preparedFrameInputs)
    {
        NLS_PROFILE_SCOPE();
        m_computeDispatchInputs.clear();
        m_graphicsPassBindingSet.reset();
        auto& frameData = m_frameScratch;
        if (!BuildFrameData(frameDescriptor, preparedFrameInputs, preparedFrameInputs.hasSkyboxTexture, frameData))
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::Prepare failed: frame data could not be built.");
            return false;
        }

        auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(m_driver);
        if (device == nullptr)
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::Prepare failed: explicit RHI device is unavailable.");
            return false;
        }

        if (!EnsureShadersLoaded())
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::Prepare failed: clustered lighting shaders are not loaded.");
            return false;
        }

        if (!EnsurePipelines())
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::Prepare failed: clustered lighting compute pipelines are unavailable.");
            return false;
        }

        const auto preparedCacheKey = BuildPreparedResourceCacheKey(frameDescriptor, preparedFrameInputs);
        if (preparedCacheKey.has_value() && TryReusePreparedResources(preparedCacheKey.value(), frameData.forwardLightData))
            return true;

        NLS::Render::RHIBufferDesc constantsDesc;
        constantsDesc.size = sizeof(ForwardLightData);
        constantsDesc.usage = NLS::Render::BufferUsageFlags::Uniform;
        constantsDesc.memoryUsage = NLS::Render::MemoryUsage::CPUToGPU;
        constantsDesc.debugName = "ForwardLightDataUniformBuffer";
        NLS::Render::RHIBufferUploadDesc constantsUploadDesc;
        constantsUploadDesc.data = &frameData.forwardLightData;
        constantsUploadDesc.dataSize = sizeof(frameData.forwardLightData);
        constantsUploadDesc.debugName = "ForwardLightDataInitialUpload";
        auto constantsBuffer = device->CreateBuffer(constantsDesc, constantsUploadDesc);

        auto createStorageBuffer = [&](std::string_view debugName, const std::vector<uint32_t>& data)
        {
            NLS::Render::RHIBufferDesc desc;
            desc.size = std::max<size_t>(sizeof(uint32_t), data.size() * sizeof(uint32_t));
            desc.usage = NLS::Render::BufferUsageFlags::Storage;
            desc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
            desc.debugName = std::string(debugName);
            if (data.empty())
                return device->CreateBuffer(desc);

            NLS::Render::RHIBufferUploadDesc uploadDesc;
            uploadDesc.data = data.data();
            uploadDesc.dataSize = data.size() * sizeof(uint32_t);
            uploadDesc.debugName = desc.debugName + "InitialUpload";
            return device->CreateBuffer(desc, uploadDesc);
        };

        auto CreateOrReusePreparedBuffer = [&](
            std::shared_ptr<NLS::Render::RHIBuffer>& cachedBuffer,
            size_t& cachedSize,
            std::string_view debugName,
            const std::vector<uint32_t>& data)
        {
            const size_t requestedSize = std::max<size_t>(sizeof(uint32_t), data.size() * sizeof(uint32_t));
            if (cachedBuffer != nullptr && cachedSize == requestedSize)
                return cachedBuffer;

            NLS::Render::RHIBufferDesc desc;
            desc.size = requestedSize;
            desc.usage = NLS::Render::BufferUsageFlags::Storage;
            desc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
            desc.debugName = std::string(debugName);
            if (debugName == "NumCulledLightsGrid")
            {
                std::vector<uint32_t> initialHeaders(data.size(), 0u);
                for (size_t index = 1u; index < initialHeaders.size(); index += 2u)
                    initialHeaders[index] = 0x80000000u;
                NLS::Render::RHIBufferUploadDesc upload;
                upload.data = initialHeaders.data();
                upload.dataSize = initialHeaders.size() * sizeof(uint32_t);
                upload.debugName = "LightGridInitialFullLightingHeaders";
                cachedBuffer = device->CreateBuffer(desc, upload);
            }
            else
                cachedBuffer = device->CreateBuffer(desc);
            cachedSize = cachedBuffer != nullptr ? requestedSize : 0u;
            return cachedBuffer;
        };

        // Light values are immutable while this key matches. Camera motion only
        // needs new frame constants and bindings, not another GPU light upload.
        auto forwardLocalLightBuffer = preparedCacheKey.has_value() && m_preparedResourceCache.valid &&
            AreSamePreparedResourceCacheKeys(m_preparedResourceCache.key, *preparedCacheKey)
            ? FindBindingBuffer(m_preparedResourceCache.graphicsPassBindingSet,
                "u_ForwardLocalLightBuffer", NLS::Render::BindingType::StructuredBuffer, 0u)
            : nullptr;
        if (forwardLocalLightBuffer == nullptr)
            forwardLocalLightBuffer = createStorageBuffer("ForwardLocalLightBuffer", frameData.forwardLocalLightData);
        auto numCulledLightsGridBuffer = CreateOrReusePreparedBuffer(
            m_preparedBufferCache.numCulledLightsGrid,
            m_preparedBufferCache.numCulledLightsGridSize,
            "NumCulledLightsGrid",
            frameData.numCulledLightsGrid);
        auto culledLightDataGridBuffer = CreateOrReusePreparedBuffer(
            m_preparedBufferCache.culledLightDataGrid,
            m_preparedBufferCache.culledLightDataGridSize,
            "CulledLightDataGrid",
            frameData.culledLightDataGrid);

        if (constantsBuffer == nullptr ||
            forwardLocalLightBuffer == nullptr ||
            numCulledLightsGridBuffer == nullptr ||
            culledLightDataGridBuffer == nullptr)
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::Prepare failed: one or more clustered lighting buffers could not be created.");
            return false;
        }

        const auto descriptorLifetime = NLS::Render::DescriptorAllocationLifetime::Persistent;

        auto buildSetDesc = NLS::Render::BuildBindingSetDescFromShaderParameters(
            m_buildGlobalShader.parameters,
            m_buildBindingLayout,
            {
                NLS::Render::ShaderParameterBindingValue::UniformBuffer("Forward", constantsBuffer, sizeof(ForwardLightData)),
                NLS::Render::ShaderParameterBindingValue::StructuredBuffer("u_ForwardLocalLightBuffer", forwardLocalLightBuffer, frameData.forwardLocalLightData.size() * sizeof(uint32_t)),
                NLS::Render::ShaderParameterBindingValue::StorageBuffer("u_NumCulledLightsGrid", numCulledLightsGridBuffer, frameData.numCulledLightsGrid.size() * sizeof(uint32_t)),
                NLS::Render::ShaderParameterBindingValue::StorageBuffer("u_CulledLightDataGrid", culledLightDataGridBuffer, frameData.culledLightDataGrid.size() * sizeof(uint32_t))
            },
            "LightGridBuildBindingSet");
        auto buildBindingSet = NLS::Render::DriverRendererAccess::CreateExplicitBindingSet(
            m_driver, buildSetDesc, descriptorLifetime);

        auto graphicsSetDesc = NLS::Render::BuildBindingSetDescFromShaderParameters(
            LightGridGraphicsParameters::Build(),
            m_graphicsBindingLayout,
            {
                NLS::Render::ShaderParameterBindingValue::UniformBuffer("ForwardLightData", constantsBuffer, sizeof(ForwardLightData)),
                NLS::Render::ShaderParameterBindingValue::StructuredBuffer("u_ForwardLocalLightBuffer", forwardLocalLightBuffer, frameData.forwardLocalLightData.size() * sizeof(uint32_t)),
                NLS::Render::ShaderParameterBindingValue::StructuredBuffer("u_NumCulledLightsGrid", numCulledLightsGridBuffer, frameData.numCulledLightsGrid.size() * sizeof(uint32_t)),
                NLS::Render::ShaderParameterBindingValue::StructuredBuffer("u_CulledLightDataGrid", culledLightDataGridBuffer, frameData.culledLightDataGrid.size() * sizeof(uint32_t))
            },
            "LightGridGraphicsBindingSet");
        m_graphicsPassBindingSet = NLS::Render::DriverRendererAccess::CreateExplicitBindingSet(
            m_driver,
            graphicsSetDesc,
            descriptorLifetime);

        if (buildBindingSet == nullptr || m_graphicsPassBindingSet == nullptr)
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::Prepare failed: one or more clustered lighting binding sets could not be created.");
            return false;
        }

        const LightGridDimensions gridDimensions{
            static_cast<uint32_t>(frameData.forwardLightData.gridParams.x),
            static_cast<uint32_t>(frameData.forwardLightData.gridParams.y),
            static_cast<uint32_t>(frameData.forwardLightData.gridParams.z)
        };
        const auto gridDispatchGroups = CalculateLightGridDispatchGroups(gridDimensions);

        auto buildDispatchInput = NLS::Render::ComputeShaderUtils::BuildRecordedDispatch(
            m_buildGlobalShader, m_buildPipeline, buildBindingSet,
            { gridDispatchGroups.x, gridDispatchGroups.y, gridDispatchGroups.z }, "LightGridBuild");
        buildDispatchInput.shaderReadBuffersBefore = { forwardLocalLightBuffer };
        buildDispatchInput.shaderWriteBuffersBefore = { numCulledLightsGridBuffer, culledLightDataGridBuffer };
        buildDispatchInput.shaderReadBuffersAfter = { numCulledLightsGridBuffer, culledLightDataGridBuffer };
        m_computeDispatchInputs = { std::move(buildDispatchInput) };

        if (preparedCacheKey.has_value())
            StorePreparedResourceCache(preparedCacheKey.value());

        return true;
    }

    std::optional<LightGridPrepass::PreparedResourceCacheKey> LightGridPrepass::BuildPreparedResourceCacheKey(
        const NLS::Render::FrameDescriptor& frameDescriptor,
        const PreparedFrameInputs& preparedFrameInputs) const
    {
        if (frameDescriptor.camera == nullptr)
            return std::nullopt;

        PreparedResourceCacheKey key;
        key.renderWidth = frameDescriptor.renderWidth;
        key.renderHeight = frameDescriptor.renderHeight;
        key.nearPlane = frameDescriptor.camera->GetNear();
        key.farPlane = frameDescriptor.camera->GetFar();
        key.settings = m_settings;
        key.hasSkyboxTexture = preparedFrameInputs.hasSkyboxTexture;
        key.applyToneMapping = frameDescriptor.applyToneMapping;
        key.lights = preparedFrameInputs.lights;
        return key;
    }

    bool LightGridPrepass::TryReusePreparedResources(
        const PreparedResourceCacheKey& key,
        const ForwardLightData& forwardLightData)
    {
        if (!m_preparedResourceCache.valid ||
            !LightGridPrepass::AreSamePreparedResourceCacheKeys(m_preparedResourceCache.key, key) ||
            m_preparedResourceCache.forwardLightDataBuffer == nullptr ||
            m_preparedResourceCache.graphicsPassBindingSet == nullptr ||
            m_preparedResourceCache.computeDispatchInputs.size() != 1u ||
            m_preparedResourceCache.computeDispatchInputs[0].pipeline != m_buildPipeline)
            return false;

        // A previous frame can still read this uniform buffer. Changed camera
        // constants get a new owned buffer; unchanged frames reuse the whole set.
        if (!AreSameForwardLightData(m_preparedResourceCache.forwardLightData, forwardLightData))
            return false;

        m_graphicsPassBindingSet = m_preparedResourceCache.graphicsPassBindingSet;
        // CPU preparation does not prove that an earlier package reached the
        // GPU. Every published clustered frame carries its producers with it.
        m_computeDispatchInputs = m_preparedResourceCache.computeDispatchInputs;
        return true;
    }

    bool LightGridPrepass::EnsureGraphicsBindingLayout()
    {
        if (m_graphicsBindingLayout != nullptr)
            return true;

        auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(m_driver);
        if (device == nullptr)
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::EnsureGraphicsBindingLayout failed: explicit RHI device is unavailable.");
            return false;
        }

        auto desc = NLS::Render::BuildBindingLayoutDescFromShaderParameters(
            LightGridGraphicsParameters::Build(),
            "LightGridGraphicsBindingLayout");
        m_graphicsBindingLayout = device->CreateBindingLayout(desc);
        return m_graphicsBindingLayout != nullptr;
    }

    bool LightGridPrepass::EnsureFallbackGraphicsPassBindingSet(
        const NLS::Render::FrameDescriptor& frameDescriptor,
        const bool hasSkyboxTexture)
    {
        PreparedFrameInputs inputs;
        inputs.hasSkyboxTexture = hasSkyboxTexture;
        return EnsureFallbackGraphicsPassBindingSet(frameDescriptor, inputs);
    }

    bool LightGridPrepass::ShouldUseClusteredLighting(
        const NLS::Render::FrameDescriptor& frameDescriptor,
        const PreparedFrameInputs& inputs)
    {
        if (frameDescriptor.camera == nullptr)
            return false;
        uint32_t localCount = 0u;
        uint32_t containingCameraCount = 0u;
        const auto cameraPosition = frameDescriptor.camera->GetPosition();
        for (const auto& light : inputs.lights)
        {
            if (light.type != NLS::Render::ELightType::POINT &&
                light.type != NLS::Render::ELightType::SPOT)
                continue;
            ++localCount;
            const auto delta = light.position - cameraPosition;
            if (light.type == NLS::Render::ELightType::POINT && light.range > 0.0f &&
                delta.x * delta.x + delta.y * delta.y + delta.z * delta.z < light.range * light.range * 0.25f)
                ++containingCameraCount;
        }
        // Few lights and strongly overlapping point lights cannot repay grid
        // setup. Both modes retain every light and use the same shading loop.
        return localCount >= 8u && containingCameraCount * 4u < localCount * 3u;
    }

    bool LightGridPrepass::EnsureFallbackGraphicsPassBindingSet(
        const NLS::Render::FrameDescriptor& frameDescriptor,
        const PreparedFrameInputs& preparedFrameInputs)
    {
        NLS_PROFILE_SCOPE();
        m_computeDispatchInputs.clear();
        m_graphicsPassBindingSet.reset();
        PackedFrameData frameData;
        if (!BuildFallbackFrameData(frameDescriptor, preparedFrameInputs, frameData))
            return false;
        const auto key = BuildPreparedResourceCacheKey(frameDescriptor, preparedFrameInputs);
        const auto slot = NLS::Render::DriverRendererAccess::GetActiveFrameContextSlotIndex(m_driver);
        const size_t cacheIndex = slot ? *slot + 1u : 0u;
        if (cacheIndex >= m_fallbackResourceCaches.size())
            m_fallbackResourceCaches.resize(cacheIndex + 1u);
        auto& bindings = m_fallbackResourceCaches[cacheIndex];
        auto& cache = bindings.current;
        const bool sameLights = key.has_value() && cache.valid && AreSamePreparedResourceCacheKeys(cache.key, *key);
        if (sameLights && AreSameForwardLightData(cache.forwardLightData, frameData.forwardLightData))
        {
            m_graphicsPassBindingSet = cache.graphicsPassBindingSet;
            return true;
        }
        auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(m_driver);
        if (device == nullptr)
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::EnsureFallbackGraphicsPassBindingSet failed: explicit RHI device is unavailable.");
            return false;
        }

        if (!EnsureGraphicsBindingLayout())
            return false;

        NLS::Render::RHIBufferDesc constantsDesc;
        constantsDesc.size = sizeof(ForwardLightData);
        constantsDesc.usage = NLS::Render::BufferUsageFlags::Uniform;
        constantsDesc.memoryUsage = NLS::Render::MemoryUsage::CPUToGPU;
        constantsDesc.debugName = "ForwardLightDataUniformBuffer";
        NLS::Render::RHIBufferUploadDesc constantsUploadDesc;
        constantsUploadDesc.data = &frameData.forwardLightData;
        constantsUploadDesc.dataSize = sizeof(frameData.forwardLightData);
        constantsUploadDesc.debugName = "ForwardLightDataFallbackInitialUpload";
        if (sameLights && slot)
        {
            // Command lists can retain the last binding until recording restarts on this slot.
            for (auto* candidate : {&cache.graphicsPassBindingSet, &bindings.spare})
            {
                if (!*candidate)
                    continue;
                const auto buffer = FindBindingBuffer(*candidate, "ForwardLightData", NLS::Render::BindingType::UniformBuffer, 0u);
                if (!CanUpdateFrameBinding(*candidate, buffer) || !buffer->UpdateData(constantsUploadDesc).Succeeded())
                    continue;

                if (candidate == &bindings.spare)
                    bindings.spare.swap(cache.graphicsPassBindingSet);
                cache.forwardLightData = frameData.forwardLightData;
                m_graphicsPassBindingSet = cache.graphicsPassBindingSet;
                return true;
            }
        }
        auto constantsBuffer = device->CreateBuffer(constantsDesc, constantsUploadDesc);

        auto createStructuredBuffer = [&device](std::string_view debugName, const std::vector<uint32_t>& data)
        {
            NLS::Render::RHIBufferDesc desc;
            desc.size = std::max<size_t>(sizeof(uint32_t), data.size() * sizeof(uint32_t));
            desc.usage = NLS::Render::BufferUsageFlags::Storage;
            desc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
            desc.debugName = std::string(debugName);
            if (data.empty())
                return device->CreateBuffer(desc);

            NLS::Render::RHIBufferUploadDesc uploadDesc;
            uploadDesc.data = data.data();
            uploadDesc.dataSize = data.size() * sizeof(uint32_t);
            uploadDesc.debugName = desc.debugName + "InitialUpload";
            return device->CreateBuffer(desc, uploadDesc);
        };

        // Fallback grids are immutable sentinels. The packed light buffer depends only on the lights,
        // while camera constants and descriptor ownership stay with their original frame slot.
        auto gridSource = cache.graphicsPassBindingSet;
        auto lightSource = sameLights ? cache.graphicsPassBindingSet : nullptr;
        if (!lightSource)
        {
            for (const auto& other : m_fallbackResourceCaches)
            {
                const auto& candidate = other.current;
                if (!candidate.valid || !candidate.graphicsPassBindingSet)
                    continue;
                if (!gridSource)
                    gridSource = candidate.graphicsPassBindingSet;
                if (AreSameCapturedLights(candidate.key.lights, preparedFrameInputs.lights))
                {
                    lightSource = candidate.graphicsPassBindingSet;
                    break;
                }
            }
        }
        auto forwardLocalLightBuffer = FindBindingBuffer(lightSource,
                                                         "u_ForwardLocalLightBuffer",
                                                         NLS::Render::BindingType::StructuredBuffer,
                                                         0u);
        if (forwardLocalLightBuffer == nullptr)
            forwardLocalLightBuffer = createStructuredBuffer("ForwardLocalLightBuffer", frameData.forwardLocalLightData);
        auto numCulledLightsGridBuffer = FindBindingBuffer(gridSource,
                                                           "u_NumCulledLightsGrid",
                                                           NLS::Render::BindingType::StructuredBuffer,
                                                           1u);
        if (numCulledLightsGridBuffer == nullptr)
            numCulledLightsGridBuffer = createStructuredBuffer("NumCulledLightsGrid", frameData.numCulledLightsGrid);
        auto culledLightDataGridBuffer = FindBindingBuffer(gridSource,
                                                           "u_CulledLightDataGrid",
                                                           NLS::Render::BindingType::StructuredBuffer,
                                                           2u);
        if (culledLightDataGridBuffer == nullptr)
            culledLightDataGridBuffer = createStructuredBuffer("CulledLightDataGrid", frameData.culledLightDataGrid);
        if (constantsBuffer == nullptr ||
            forwardLocalLightBuffer == nullptr ||
            numCulledLightsGridBuffer == nullptr ||
            culledLightDataGridBuffer == nullptr)
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::EnsureFallbackGraphicsPassBindingSet failed: one or more fallback buffers could not be created.");
            return false;
        }

        auto graphicsSetDesc = NLS::Render::BuildBindingSetDescFromShaderParameters(
            LightGridGraphicsParameters::Build(),
            m_graphicsBindingLayout,
            {
                NLS::Render::ShaderParameterBindingValue::UniformBuffer("ForwardLightData", constantsBuffer, sizeof(ForwardLightData)),
                NLS::Render::ShaderParameterBindingValue::StructuredBuffer("u_ForwardLocalLightBuffer", forwardLocalLightBuffer, frameData.forwardLocalLightData.size() * sizeof(uint32_t)),
                NLS::Render::ShaderParameterBindingValue::StructuredBuffer("u_NumCulledLightsGrid", numCulledLightsGridBuffer, frameData.numCulledLightsGrid.size() * sizeof(uint32_t)),
                NLS::Render::ShaderParameterBindingValue::StructuredBuffer("u_CulledLightDataGrid", culledLightDataGridBuffer, frameData.culledLightDataGrid.size() * sizeof(uint32_t))
            },
            "LightGridFallbackGraphicsBindingSet");
        m_graphicsPassBindingSet = NLS::Render::DriverRendererAccess::CreateExplicitBindingSet(
            m_driver,
            graphicsSetDesc,
            NLS::Render::DescriptorAllocationLifetime::Persistent);
        if (m_graphicsPassBindingSet != nullptr && key.has_value())
        {
            cache.valid = true;
            cache.key = *key;
            cache.forwardLightData = frameData.forwardLightData;
            bindings.spare = sameLights && slot ? std::move(cache.graphicsPassBindingSet) : nullptr;
            cache.graphicsPassBindingSet = m_graphicsPassBindingSet;
        }
        return m_graphicsPassBindingSet != nullptr;
    }

    void LightGridPrepass::StorePreparedResourceCache(const PreparedResourceCacheKey& key)
    {
        m_preparedResourceCache.valid =
            m_graphicsPassBindingSet != nullptr &&
            !m_computeDispatchInputs.empty();
        if (!m_preparedResourceCache.valid)
        {
            m_preparedResourceCache = {};
            return;
        }

        m_preparedResourceCache.key = key;
        m_preparedResourceCache.forwardLightData = m_frameScratch.forwardLightData;
        m_preparedResourceCache.forwardLightDataBuffer = FindBindingBuffer(
            m_graphicsPassBindingSet,
            "ForwardLightData",
            NLS::Render::BindingType::UniformBuffer,
            0u);
        m_preparedResourceCache.graphicsPassBindingSet = m_graphicsPassBindingSet;
        m_preparedResourceCache.computeDispatchInputs = m_computeDispatchInputs;
    }

    bool LightGridPrepass::AreSamePreparedResourceCacheKeys(
        const PreparedResourceCacheKey& lhs,
        const PreparedResourceCacheKey& rhs)
    {
        return lhs.renderWidth == rhs.renderWidth &&
            lhs.renderHeight == rhs.renderHeight &&
            lhs.nearPlane == rhs.nearPlane &&
            lhs.farPlane == rhs.farPlane &&
            AreSameLightGridSettings(lhs.settings, rhs.settings) &&
            lhs.applyToneMapping == rhs.applyToneMapping && lhs.hasSkyboxTexture == rhs.hasSkyboxTexture &&
            AreSameCapturedLights(lhs.lights, rhs.lights);
    }

    bool LightGridPrepass::AreSameForwardLightData(
        const ForwardLightData& lhs,
        const ForwardLightData& rhs)
    {
        return std::memcmp(&lhs, &rhs, sizeof(lhs)) == 0;
    }

    LightGridPrepass::PreparedComputeRequest LightGridPrepass::BuildPreparedComputeRequest(
        const NLS::Render::FrameDescriptor& frameDescriptor,
        const std::shared_ptr<LightGridPrepass>& lightGridPrepass,
        const std::optional<PreparedFrameInputs>& preparedFrameInputs)
    {
        PreparedComputeRequest request;
        request.frameDescriptor = frameDescriptor;
        request.lightGridPrepass = lightGridPrepass;
        request.preparedFrameInputs = preparedFrameInputs;
        return request;
    }

    NLS::Render::PreparedComputeDispatchSource LightGridPrepass::BuildPreparedComputeDispatchSource(
        const PreparedComputeRequest& preparedComputeRequest)
    {
        NLS_PROFILE_SCOPE();
        const auto& lightGridPrepass = preparedComputeRequest.lightGridPrepass;
        const auto& preparedFrameInputs = preparedComputeRequest.preparedFrameInputs;
        if (lightGridPrepass == nullptr)
        {
            return {};
        }

        if (!preparedFrameInputs.has_value())
        {
            LogLightGridHotPathFailure(
                lightGridPrepass->m_driver,
                "LightGridPrepass::BuildPreparedComputeDispatchSource failed: prepared frame inputs are missing.");
            return {};
        }

        try
        {
            if (!lightGridPrepass->Prepare(preparedComputeRequest.frameDescriptor, preparedFrameInputs.value()))
            {
                LogLightGridHotPathFailure(
                    lightGridPrepass->m_driver,
                    "LightGridPrepass::BuildPreparedComputeDispatchSource failed: LightGridPrepass::Prepare returned false.");
                return {};
            }
        }
        catch (const std::exception& exception)
        {
            LogLightGridHotPathFailure(
                lightGridPrepass->m_driver,
                std::string("LightGridPrepass::BuildPreparedComputeDispatchSource failed: exception during prepare: ") +
                    exception.what());
            return {};
        }
        catch (...)
        {
            LogLightGridHotPathFailure(
                lightGridPrepass->m_driver,
                "LightGridPrepass::BuildPreparedComputeDispatchSource failed: unknown exception during prepare.");
            return {};
        }
        return lightGridPrepass->GetPreparedComputeDispatchSource();
    }

    const std::shared_ptr<NLS::Render::RHIBindingSet>& LightGridPrepass::GetGraphicsPassBindingSet() const
    {
        return m_graphicsPassBindingSet;
    }

    NLS::Render::PreparedComputeDispatchSource LightGridPrepass::GetPreparedComputeDispatchSource() const
    {
        return NLS::Render::BuildPreparedComputeDispatchSource(m_computeDispatchInputs);
    }

    std::vector<NLS::Render::RecordedComputeDispatchInput> LightGridPrepass::GetPreparedComputeDispatchInputs() const
    {
        return m_computeDispatchInputs;
    }

    bool LightGridPrepass::EnsureShadersLoaded()
    {
        NLS_PROFILE_SCOPE();
        if (!NLS::Core::ServiceLocator::Contains<NLS::Core::ShaderManager>())
            return false;
        if (m_buildShader == nullptr)
            m_buildShader = NLS_SERVICE(NLS::Core::ShaderManager)[":Shaders/LightGridBuild.hlsl"];
        return m_buildShader != nullptr;
    }

    bool LightGridPrepass::EnsurePipelines()
    {
        NLS_PROFILE_SCOPE();
        auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(m_driver);
        if (device == nullptr || m_buildShader == nullptr)
            return false;
        const auto generation = m_buildShader->GetGeneration();
        if (m_buildPipeline != nullptr && m_pipelineDevice == device.get() && m_buildShaderGeneration == generation)
            return true;
        m_buildGlobalShader = { "LightGridBuildCS", NLS::Render::ShaderCompilationStage::Compute,
            m_buildShader, LightGridBuildParameters::Build() };
        if (m_buildBindingLayout == nullptr)
            m_buildBindingLayout = NLS::Render::ComputeShaderUtils::CreatePassBindingLayout(
                device, m_buildGlobalShader.parameters);
        if (!EnsureGraphicsBindingLayout())
            return false;
        if (m_buildPipelineLayout == nullptr)
            m_buildPipelineLayout = NLS::Render::ComputeShaderUtils::CreatePipelineLayout(
                device, m_buildBindingLayout, "LightGridBuildPipelineLayout");
        m_buildPipeline = NLS::Render::ComputeShaderUtils::CreateComputePipeline(
            device, NLS::Render::DriverRendererAccess::GetPipelineCache(m_driver),
            m_buildGlobalShader, m_buildPipelineLayout, m_buildPipeline, m_buildPipelineKey,
            "LightGridBuildPipeline");
        if (m_buildPipeline != nullptr)
        {
            m_pipelineDevice = device.get();
            m_buildShaderGeneration = generation;
        }
        return m_buildPipeline != nullptr;
    }

    bool LightGridPrepass::BuildFrameData(
        const NLS::Render::FrameDescriptor& frameDescriptor,
        const NLS::Render::LightingDescriptor& lightingDescriptor,
        const bool hasSkyboxTexture,
        PackedFrameData& outFrameData) const
    {
        return BuildFrameData(
            frameDescriptor,
            CaptureFrameInputs(lightingDescriptor, hasSkyboxTexture),
            hasSkyboxTexture,
            outFrameData);
    }

    bool LightGridPrepass::BuildFrameData(
        const NLS::Render::FrameDescriptor& frameDescriptor,
        const PreparedFrameInputs& preparedFrameInputs,
        const bool hasSkyboxTexture,
        PackedFrameData& outFrameData) const
    {
        if (frameDescriptor.camera == nullptr)
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::BuildFrameData failed: frame descriptor camera is null.");
            return false;
        }

        outFrameData.forwardLightData.viewMatrix = NLS::Maths::Matrix4::Transpose(frameDescriptor.camera->GetViewMatrix());
        outFrameData.forwardLightData.projectionMatrix = NLS::Maths::Matrix4::Transpose(frameDescriptor.camera->GetGpuProjectionMatrix());
        const auto viewProjection = frameDescriptor.camera->GetGpuProjectionMatrix() * frameDescriptor.camera->GetViewMatrix();
        outFrameData.forwardLightData.inverseViewProjection = NLS::Maths::Matrix4::Transpose(NLS::Maths::Matrix4::Inverse(viewProjection));
        outFrameData.forwardLightData.clipToView = NLS::Maths::Matrix4::Transpose(
            NLS::Maths::Matrix4::Inverse(frameDescriptor.camera->GetGpuProjectionMatrix()));
        outFrameData.forwardLightData.cameraWorldPositionNearPlane = {
            frameDescriptor.camera->GetPosition().x,
            frameDescriptor.camera->GetPosition().y,
            frameDescriptor.camera->GetPosition().z,
            frameDescriptor.camera->GetNear()
        };
        outFrameData.forwardLightData.renderSizeFarPlane = {
            static_cast<float>(frameDescriptor.renderWidth),
            static_cast<float>(frameDescriptor.renderHeight),
            1.0f / static_cast<float>(frameDescriptor.renderWidth == 0u ? 1u : frameDescriptor.renderWidth),
            frameDescriptor.camera->GetFar()
        };
        const auto gridDimensions = CalculateLightGridDimensions(
            m_settings,
            frameDescriptor.renderWidth,
            frameDescriptor.renderHeight);
        const float cameraFar = frameDescriptor.camera->GetFar() + 10.0f;
        float lightGridFar = frameDescriptor.camera->GetNear() + 1.0f;
        for (const auto& light : preparedFrameInputs.lights)
        {
            if (light.type != NLS::Render::ELightType::POINT &&
                light.type != NLS::Render::ELightType::SPOT)
                continue;
            const auto viewPosition = frameDescriptor.camera->GetViewMatrix() *
                NLS::Maths::Vector4(light.position.x, light.position.y, light.position.z, 1.0f);
            if (!std::isfinite(viewPosition.z) || !std::isfinite(light.range))
            {
                lightGridFar = cameraFar;
                break;
            }
            lightGridFar = std::max(lightGridFar, -viewPosition.z + std::max(light.range, 0.0f) + 0.01f);
        }
        // Concentrate slices where local lights can reach. The final slice still
        // covers distant geometry; camera clipping and reconstruction stay intact.
        const auto zParams = CalculateLightGridZParams(
            frameDescriptor.camera->GetNear(),
            std::min(cameraFar, lightGridFar),
            gridDimensions.z);
        uint64_t clusterCount = 0u;
        uint64_t numCulledLightsGridCount = 0u;
        uint64_t culledLightDataGridCount = 0u;
        if (!TryCalculateLightGridBufferElementCounts(
            m_settings,
            gridDimensions,
            NLS::Engine::GetNumCulledLightsGridStride(),
            kMaxLightGridBufferElementCount,
            clusterCount,
            numCulledLightsGridCount,
            culledLightDataGridCount))
        {
            LogLightGridHotPathFailure(
                m_driver,
                "LightGridPrepass::BuildFrameData failed: light grid buffer element counts exceeded startup safety budget renderWidth=" +
                    std::to_string(frameDescriptor.renderWidth) +
                    " renderHeight=" +
                    std::to_string(frameDescriptor.renderHeight) +
                    " grid=(" +
                    std::to_string(gridDimensions.x) +
                    "," +
                    std::to_string(gridDimensions.y) +
                    "," +
                    std::to_string(gridDimensions.z) +
                    ") maxLightsPerCluster=" +
                    std::to_string(m_settings.maxLightsPerCluster));
            return false;
        }

        outFrameData.forwardLightData.gridParams = {
            static_cast<float>(gridDimensions.x),
            static_cast<float>(gridDimensions.y),
            static_cast<float>(gridDimensions.z),
            static_cast<float>(m_settings.maxLightsPerCluster)
        };
        outFrameData.forwardLightData.lightingParams = {
            static_cast<float>(preparedFrameInputs.lights.size()),
            0.15f,
            kDefaultAmbientFloor,
            hasSkyboxTexture ? 1.0f : 0.0f
        };
        outFrameData.forwardLightData.zParams = {
            zParams.x,
            zParams.y,
            zParams.z,
            0.0f
        };
        outFrameData.forwardLightData.pixelParams = {
            static_cast<float>(m_settings.lightGridPixelSize),
            1.0f / static_cast<float>(frameDescriptor.renderHeight == 0u ? 1u : frameDescriptor.renderHeight),
            frameDescriptor.applyToneMapping ? 0.0f : 1.0f,
            0.0f
        };

        outFrameData.forwardLocalLightData.clear();
        outFrameData.forwardLocalLightData.reserve(preparedFrameInputs.lights.size() * kLightWordStride);
        for (const auto& light : preparedFrameInputs.lights)
            PackCapturedLight(light, outFrameData.forwardLocalLightData);

        auto& deferredSceneLightWords = outFrameData.forwardLightData.deferredSceneLightWords;
        deferredSceneLightWords.fill(0u);
        const size_t deferredSceneLightCount = std::min<size_t>(
            preparedFrameInputs.lights.size(),
            kDeferredSceneLightCapacity);
        std::copy_n(
            outFrameData.forwardLocalLightData.begin(),
            deferredSceneLightCount * kLightWordStride,
            deferredSceneLightWords.begin());

        const auto frameDevice = NLS::Render::DriverRendererAccess::GetExplicitDevice(m_driver);
        if (preparedFrameInputs.lights.size() > kDeferredSceneLightCapacity && frameDevice != nullptr &&
            frameDevice->GetAdapter() != nullptr &&
            frameDevice->GetAdapter()->GetBackendType() == NLS::Render::NativeBackendType::Vulkan)
        {
            static std::atomic_bool s_loggedDeferredLightTruncation = false;
            bool expected = false;
            if (s_loggedDeferredLightTruncation.compare_exchange_strong(expected, true))
            {
                NLS_LOG_WARNING(
                    "Vulkan deferred lighting supports at most " +
                    std::to_string(kDeferredSceneLightCapacity) +
                    " scene lights; the remaining lights stay available to the clustered-light buffers but are omitted from the deferred Vulkan pass.");
            }
        }

        outFrameData.numCulledLightsGrid.resize(static_cast<size_t>(numCulledLightsGridCount));
        outFrameData.culledLightDataGrid.resize(static_cast<size_t>(culledLightDataGridCount));
        return true;
    }

    bool LightGridPrepass::BuildFallbackFrameData(
        const NLS::Render::FrameDescriptor& frameDescriptor,
        const PreparedFrameInputs& preparedFrameInputs,
        PackedFrameData& outFrameData) const
    {
        if (frameDescriptor.camera == nullptr)
        {
            LogLightGridHotPathFailure(m_driver, "LightGridPrepass::BuildFallbackFrameData failed: frame descriptor camera is null.");
            return false;
        }

        outFrameData = {};
        outFrameData.forwardLightData.viewMatrix = NLS::Maths::Matrix4::Transpose(frameDescriptor.camera->GetViewMatrix());
        outFrameData.forwardLightData.projectionMatrix = NLS::Maths::Matrix4::Transpose(frameDescriptor.camera->GetGpuProjectionMatrix());
        const auto viewProjection = frameDescriptor.camera->GetGpuProjectionMatrix() * frameDescriptor.camera->GetViewMatrix();
        outFrameData.forwardLightData.inverseViewProjection = NLS::Maths::Matrix4::Transpose(NLS::Maths::Matrix4::Inverse(viewProjection));
        outFrameData.forwardLightData.clipToView = NLS::Maths::Matrix4::Transpose(
            NLS::Maths::Matrix4::Inverse(frameDescriptor.camera->GetGpuProjectionMatrix()));
        outFrameData.forwardLightData.cameraWorldPositionNearPlane = {
            frameDescriptor.camera->GetPosition().x,
            frameDescriptor.camera->GetPosition().y,
            frameDescriptor.camera->GetPosition().z,
            frameDescriptor.camera->GetNear()
        };
        outFrameData.forwardLightData.renderSizeFarPlane = {
            static_cast<float>(frameDescriptor.renderWidth),
            static_cast<float>(frameDescriptor.renderHeight),
            1.0f / static_cast<float>(frameDescriptor.renderWidth == 0u ? 1u : frameDescriptor.renderWidth),
            frameDescriptor.camera->GetFar()
        };
        const auto zParams = CalculateLightGridZParams(
            frameDescriptor.camera->GetNear(),
            frameDescriptor.camera->GetFar() + 10.0f,
            1u);

        outFrameData.forwardLightData.gridParams = {
            1.0f,
            1.0f,
            1.0f,
            static_cast<float>(m_settings.maxLightsPerCluster)
        };
        outFrameData.forwardLightData.lightingParams = {
            static_cast<float>(preparedFrameInputs.lights.size()),
            0.15f,
            kDefaultAmbientFloor,
            preparedFrameInputs.hasSkyboxTexture ? 1.0f : 0.0f
        };
        outFrameData.forwardLightData.zParams = {
            zParams.x,
            zParams.y,
            zParams.z,
            0.0f
        };
        outFrameData.forwardLightData.pixelParams = {
            static_cast<float>(m_settings.lightGridPixelSize),
            1.0f / static_cast<float>(frameDescriptor.renderHeight == 0u ? 1u : frameDescriptor.renderHeight),
            frameDescriptor.applyToneMapping ? 0.0f : 1.0f,
            -1.0f
        };

        outFrameData.forwardLocalLightData.reserve(preparedFrameInputs.lights.size() * kLightWordStride);
        for (const auto& light : preparedFrameInputs.lights)
            PackCapturedLight(light, outFrameData.forwardLocalLightData);
        auto& deferredWords = outFrameData.forwardLightData.deferredSceneLightWords;
        const auto deferredCount = (std::min)(preparedFrameInputs.lights.size(), size_t(kDeferredSceneLightCapacity));
        std::copy_n(outFrameData.forwardLocalLightData.begin(), deferredCount * kLightWordStride, deferredWords.begin());
        if (outFrameData.forwardLocalLightData.empty())
            outFrameData.forwardLocalLightData.assign(1u, 0u);
        // The one-cell header selects the complete light array in the same
        // iterator used by clustered and overflow cells. No light is discarded.
        outFrameData.numCulledLightsGrid = { 0u, 0x80000000u };
        outFrameData.culledLightDataGrid.assign(1u, 0u);
        return true;
    }
}
