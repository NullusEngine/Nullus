#include "Rendering/RHI/Backends/DX12/DX12ReadbackUtils.h"
#include "Containers/Vector.h"
#include "Rendering/Assets/TextureMipGenerator.h"

#if defined(_WIN32)
#include <array>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <Windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <Debug/Logger.h>
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Context/RhiCommandListExecutor.h"
#include "Rendering/RHI/Backends/DX12/DX12Command.h"
#include "Rendering/RHI/Backends/DX12/DX12FormatUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12QueueSynchronization.h"
#include "Rendering/RHI/Backends/DX12/DX12Synchronization.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"
#endif

namespace NLS::Render
{
#if defined(_WIN32)
    namespace
    {
        uint32_t AlignUp(uint32_t value, uint32_t alignment)
        {
            return alignment == 0u
                ? value
                : ((value + alignment - 1u) / alignment) * alignment;
        }

        DXGI_FORMAT ToDX12ReadbackSourceFormat(TextureFormat format)
        {
            return ToDXGIFormat(format);
        }
    }

    uint32_t GetDX12ReadbackBytesPerPixel(DXGI_FORMAT format)
    {
        return GetDXGIFormatBytesPerPixel(format);
    }

    uint32_t ConvertDX12WaitTimeoutNanosecondsToMilliseconds(uint64_t timeoutNanoseconds)
    {
        if (timeoutNanoseconds == 0u)
            return INFINITE;

        constexpr uint64_t kNanosecondsPerMillisecond = 1000000u;
        constexpr uint64_t kMaxFiniteWaitMilliseconds = static_cast<uint64_t>(INFINITE) - 1u;
        const uint64_t waitMilliseconds =
            (timeoutNanoseconds + kNanosecondsPerMillisecond - 1u) / kNanosecondsPerMillisecond;
        return static_cast<uint32_t>((std::min)(waitMilliseconds, kMaxFiniteWaitMilliseconds));
    }

    DX12ReadbackLayout BuildDX12ReadbackLayout(DXGI_FORMAT format, uint32_t width, uint32_t height)
    {
        DX12ReadbackLayout layout{};
        layout.bytesPerPixel = GetDX12ReadbackBytesPerPixel(format);

        if (layout.bytesPerPixel == 0u || width == 0u || height == 0u)
            return layout;

        const uint32_t packedRowSize = width * layout.bytesPerPixel;
        layout.rowPitch = AlignUp(packedRowSize, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
        layout.readbackSize = static_cast<uint64_t>(layout.rowPitch) * static_cast<uint64_t>(height);
        return layout;
    }

    DX12ReadbackScratchResourcePlan BuildDX12ReadbackScratchResourcePlan(
        const uint64_t currentCapacity,
        const uint64_t requiredSize)
    {
        DX12ReadbackScratchResourcePlan plan{};
        plan.committedCapacity = currentCapacity;
        if (requiredSize == 0u)
            return plan;

        if (currentCapacity < requiredSize)
        {
            plan.needsNewResource = true;
            plan.committedCapacity = requiredSize;
        }
        return plan;
    }

    DX12ReadbackBarrierStates BuildDX12ReadbackBarrierStates(ResourceState sourceState)
    {
        DX12ReadbackBarrierStates states{};
        states.beforeCopy = sourceState;
        states.afterCopy = sourceState;
        return states;
    }

    DX12ReadbackRequestValidation ValidateDX12ReadbackRequest(
        DXGI_FORMAT sourceFormat,
        NLS::Render::EPixelDataFormat requestedFormat,
        NLS::Render::EPixelDataType requestedType)
    {
        DX12ReadbackRequestValidation validation{};

        if (requestedFormat == EPixelDataFormat::RGBA && requestedType == EPixelDataType::FLOAT && (sourceFormat == DXGI_FORMAT_R16G16B16A16_FLOAT || sourceFormat == DXGI_FORMAT_R32G32B32A32_FLOAT))
        {
            validation.supported = true;
            validation.destinationBytesPerPixel = 16;
            return validation;
        }
        const bool packedDepth = sourceFormat == DXGI_FORMAT_R24G8_TYPELESS || sourceFormat == DXGI_FORMAT_D24_UNORM_S8_UINT;
        const bool floatDepth = sourceFormat == DXGI_FORMAT_D32_FLOAT || sourceFormat == DXGI_FORMAT_R32_TYPELESS;
        if (requestedFormat == EPixelDataFormat::DEPTH_COMPONENT || requestedFormat == EPixelDataFormat::STENCIL_INDEX)
        {
            const bool stencil = requestedFormat == EPixelDataFormat::STENCIL_INDEX;
            validation.supported = stencil ? packedDepth && requestedType == EPixelDataType::UNSIGNED_BYTE :
                                             (packedDepth || floatDepth) && requestedType == EPixelDataType::FLOAT;
            validation.destinationBytesPerPixel = stencil ? 1u : 4u;
            if (!validation.supported)
                validation.reason = "Requested depth/stencil plane does not match the source texture";
            return validation;
        }
        const uint32_t sourceBytesPerPixel = GetDX12ReadbackBytesPerPixel(sourceFormat);
        if (sourceBytesPerPixel == 0u)
        {
            validation.reason = "Unsupported DX12 readback source format";
            return validation;
        }

        if (requestedType != NLS::Render::EPixelDataType::UNSIGNED_BYTE)
        {
            validation.reason = "DX12 readback currently supports only UNSIGNED_BYTE destination data";
            return validation;
        }

        switch (requestedFormat)
        {
        case NLS::Render::EPixelDataFormat::RGB:
        case NLS::Render::EPixelDataFormat::BGR:
            validation.destinationBytesPerPixel = 3u;
            break;
        case NLS::Render::EPixelDataFormat::RGBA:
        case NLS::Render::EPixelDataFormat::BGRA:
            validation.destinationBytesPerPixel = 4u;
            break;
        default:
            validation.reason = "Unsupported DX12 readback destination pixel format";
            return validation;
        }

        if (validation.destinationBytesPerPixel > sourceBytesPerPixel)
        {
            validation.destinationBytesPerPixel = 0u;
            validation.reason = "DX12 readback destination format requires more channels than the source format provides";
            return validation;
        }

        validation.supported = true;
        return validation;
    }

    DX12ReadbackResult ValidateDX12ReadPixelsInputs(
        const std::shared_ptr<RHITexture>& texture,
        uint32_t width,
        uint32_t height,
        NLS::Render::EPixelDataFormat format,
        NLS::Render::EPixelDataType type,
        void* data)
    {
        if (texture == nullptr)
            return { DX12ReadbackStatusCode::InvalidArgument, "ReadPixels texture is null" };
        if (data == nullptr)
            return { DX12ReadbackStatusCode::InvalidArgument, "ReadPixels destination data is null" };
        if (width == 0u || height == 0u)
            return { DX12ReadbackStatusCode::InvalidArgument, "ReadPixels region has zero width or height" };

        const auto validation = ValidateDX12ReadbackRequest(
            ToDX12ReadbackSourceFormat(texture->GetDesc().format),
            format,
            type);
        if (!validation.supported)
            return { DX12ReadbackStatusCode::UnsupportedFormat, validation.reason };

        return { DX12ReadbackStatusCode::Success, {} };
    }

    DX12ReadbackResult BuildDX12DeviceRemovedReadbackFailure(
        const HRESULT deviceRemovedReason,
        const std::string& context)
    {
        return {
            DX12ReadbackStatusCode::DeviceLost,
            context +
                ": DX12 device removed/lost before readback could safely complete; hr=" +
                std::to_string(static_cast<long>(deviceRemovedReason))
        };
    }

    constexpr size_t kDX12ReadbackSlotCount = 3u;

    struct DX12ReadbackSlot
    {
        Microsoft::WRL::ComPtr<ID3D12Resource> readbackResource;
        Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        HANDLE fenceEvent = nullptr;
        uint64_t readbackCapacity = 0u;
        uint64_t nextFenceValue = 0u;
        bool readbackQuarantined = false;
        std::shared_ptr<std::atomic_bool> readbackInFlight =
            std::make_shared<std::atomic_bool>(false);

        ~DX12ReadbackSlot()
        {
            if (fenceEvent != nullptr)
            {
                CloseHandle(fenceEvent);
                fenceEvent = nullptr;
            }
        }
    };

    struct DX12ReadbackContext::Impl
    {
        std::array<DX12ReadbackSlot, kDX12ReadbackSlotCount> slots;
        std::mutex beginMutex;
    };

    namespace
    {
        struct DX12ReadbackPendingCopy
        {
            Microsoft::WRL::ComPtr<ID3D12Device> device;
            std::shared_ptr<RHITexture> sourceTexture;
            Microsoft::WRL::ComPtr<ID3D12Resource> readbackResource;
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
            Microsoft::WRL::ComPtr<ID3D12Fence> fence;
            std::shared_ptr<std::atomic_bool> inFlightFlag;
            uint64_t fenceValue = 0u;
            DX12ReadbackLayout layout{};
            DX12ReadbackRequestValidation validation{};
            bool packedDepth = false;
            NLS::Render::EPixelDataFormat format = NLS::Render::EPixelDataFormat::RGB;
            uint32_t width = 0u;
            uint32_t height = 0u;
            void* data = nullptr;
        };

        struct DX12BufferReadbackPendingCopy
        {
            Microsoft::WRL::ComPtr<ID3D12Device> device;
            std::shared_ptr<RHIBuffer> sourceBuffer;
            Microsoft::WRL::ComPtr<ID3D12Resource> readbackResource;
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
            Microsoft::WRL::ComPtr<ID3D12Fence> fence;
            std::shared_ptr<std::atomic_bool> inFlightFlag;
            uint64_t fenceValue = 0u;
            uint64_t readbackSize = 0u;
            void* data = nullptr;
        };

        struct DX12AbandonedReadbackRetirement
        {
            Microsoft::WRL::ComPtr<ID3D12Device> device;
            std::shared_ptr<RHITexture> sourceTexture;
            std::shared_ptr<RHIBuffer> sourceBuffer;
            Microsoft::WRL::ComPtr<ID3D12Resource> readbackResource;
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
            Microsoft::WRL::ComPtr<ID3D12Fence> fence;
            std::shared_ptr<std::atomic_bool> inFlightFlag;
            uint64_t fenceValue = 0u;
        };

        struct DX12ReadbackQuarantinedSubmission
        {
            std::shared_ptr<RHITexture> sourceTexture;
            std::shared_ptr<RHIBuffer> sourceBuffer;
            Microsoft::WRL::ComPtr<ID3D12Resource> readbackResource;
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
            Microsoft::WRL::ComPtr<ID3D12Fence> fence;
            HRESULT signalResult = S_OK;
            HRESULT deviceStatus = S_OK;
        };

        std::mutex& DX12AbandonedReadbackRetirementMutex()
        {
            static std::mutex mutex;
            return mutex;
        }

        NLS::Vector<DX12AbandonedReadbackRetirement, NLS::Base::AllocationCategory::Rendering>& DX12AbandonedReadbackRetirements()
        {
            static NLS::Vector<DX12AbandonedReadbackRetirement, NLS::Base::AllocationCategory::Rendering> retirements;
            return retirements;
        }

        bool IsDX12AbandonedReadbackRetired(const DX12AbandonedReadbackRetirement& retirement)
        {
            if (retirement.fence == nullptr)
                return true;
            if (retirement.fence->GetCompletedValue() >= retirement.fenceValue)
                return true;
            const HRESULT deviceStatus = retirement.device != nullptr
                ? retirement.device->GetDeviceRemovedReason()
                : S_OK;
            return FAILED(deviceStatus);
        }

        void RetireCompletedDX12AbandonedReadbacks()
        {
            std::lock_guard<std::mutex> lock(DX12AbandonedReadbackRetirementMutex());
            auto& retirements = DX12AbandonedReadbackRetirements();
            auto write = retirements.begin();
            for (auto read = retirements.begin(); read != retirements.end(); ++read)
            {
                if (IsDX12AbandonedReadbackRetired(*read))
                {
                    if (read->inFlightFlag != nullptr)
                        read->inFlightFlag->store(false);
                    continue;
                }
                if (write != read)
                    *write = std::move(*read);
                ++write;
            }
            retirements.erase(write, retirements.end());
        }

        void RetireAbandonedDX12Readback(DX12ReadbackPendingCopy pendingCopy)
        {
            DX12AbandonedReadbackRetirement retirement;
            retirement.device = std::move(pendingCopy.device);
            retirement.sourceTexture = std::move(pendingCopy.sourceTexture);
            retirement.readbackResource = std::move(pendingCopy.readbackResource);
            retirement.commandAllocator = std::move(pendingCopy.commandAllocator);
            retirement.commandList = std::move(pendingCopy.commandList);
            retirement.fence = std::move(pendingCopy.fence);
            retirement.inFlightFlag = std::move(pendingCopy.inFlightFlag);
            retirement.fenceValue = pendingCopy.fenceValue;

            std::lock_guard<std::mutex> lock(DX12AbandonedReadbackRetirementMutex());
            DX12AbandonedReadbackRetirements().push_back(std::move(retirement));
        }

        void RetireAbandonedDX12Readback(DX12BufferReadbackPendingCopy pendingCopy)
        {
            DX12AbandonedReadbackRetirement retirement;
            retirement.device = std::move(pendingCopy.device);
            retirement.sourceBuffer = std::move(pendingCopy.sourceBuffer);
            retirement.readbackResource = std::move(pendingCopy.readbackResource);
            retirement.commandAllocator = std::move(pendingCopy.commandAllocator);
            retirement.commandList = std::move(pendingCopy.commandList);
            retirement.fence = std::move(pendingCopy.fence);
            retirement.inFlightFlag = std::move(pendingCopy.inFlightFlag);
            retirement.fenceValue = pendingCopy.fenceValue;

            std::lock_guard<std::mutex> lock(DX12AbandonedReadbackRetirementMutex());
            DX12AbandonedReadbackRetirements().push_back(std::move(retirement));
        }

        std::mutex& DX12ReadbackQuarantineMutex()
        {
            static std::mutex mutex;
            return mutex;
        }

        NLS::Vector<DX12ReadbackQuarantinedSubmission, NLS::Base::AllocationCategory::Rendering>& DX12ReadbackQuarantine()
        {
            static NLS::Vector<DX12ReadbackQuarantinedSubmission, NLS::Base::AllocationCategory::Rendering> submissions;
            return submissions;
        }

        class DX12ReadbackInFlightClaim
        {
        public:
            explicit DX12ReadbackInFlightClaim(const std::shared_ptr<std::atomic_bool>& flag)
                : m_flag(flag)
            {
                if (m_flag == nullptr)
                    return;
                bool expected = false;
                m_claimed = m_flag->compare_exchange_strong(expected, true, std::memory_order_acq_rel);
            }

            ~DX12ReadbackInFlightClaim()
            {
                if (m_claimed && !m_released && m_flag != nullptr)
                    m_flag->store(false, std::memory_order_release);
            }

            [[nodiscard]] bool Claimed() const { return m_claimed; }

            void ReleaseToCompletionToken()
            {
                m_released = true;
            }

        private:
            std::shared_ptr<std::atomic_bool> m_flag;
            bool m_claimed = false;
            bool m_released = false;
        };

        void QuarantineDX12ReadbackSubmissionAfterExecute(
            ID3D12Device* device,
            const std::shared_ptr<RHITexture>& sourceTexture,
            const std::shared_ptr<RHIBuffer>& sourceBuffer,
            const Microsoft::WRL::ComPtr<ID3D12Resource>& readbackResource,
            const Microsoft::WRL::ComPtr<ID3D12CommandAllocator>& commandAllocator,
            const Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>& commandList,
            const Microsoft::WRL::ComPtr<ID3D12Fence>& fence,
            HRESULT signalResult)
        {
            DX12ReadbackQuarantinedSubmission submission;
            submission.sourceTexture = sourceTexture;
            submission.sourceBuffer = sourceBuffer;
            submission.readbackResource = readbackResource;
            submission.commandAllocator = commandAllocator;
            submission.commandList = commandList;
            submission.fence = fence;
            submission.signalResult = signalResult;
            submission.deviceStatus = device != nullptr ? device->GetDeviceRemovedReason() : S_OK;
            const HRESULT deviceStatus = submission.deviceStatus;

            std::lock_guard<std::mutex> lock(DX12ReadbackQuarantineMutex());
            DX12ReadbackQuarantine().push_back(std::move(submission));
            NLS::Render::MarkLocatedDriverUnsafeGpuWorkQuarantined(
                "DX12 readback queued GPU work without a reliable fence; quarantined submitted resources hr=" +
                std::to_string(signalResult));
            if (FAILED(deviceStatus))
            {
                NLS::Render::MarkLocatedDriverDeviceLost(
                    "DX12 readback detected device lost after ExecuteCommandLists; quarantined submitted resources hr=" +
                    std::to_string(deviceStatus));
            }
        }

        void CopyDX12ReadbackRowsToDestination(
            const DX12ReadbackPendingCopy& pendingCopy,
            const void* mappedData)
        {
            const auto* srcBytes = static_cast<const uint8_t*>(mappedData);
            auto* dstBytes = static_cast<uint8_t*>(pendingCopy.data);
            const size_t sourceRowPitch = static_cast<size_t>(pendingCopy.layout.rowPitch);
            const size_t packedRowSize =
                static_cast<size_t>(pendingCopy.width) *
                static_cast<size_t>(pendingCopy.validation.destinationBytesPerPixel);

            if (pendingCopy.validation.destinationBytesPerPixel == 16 && pendingCopy.layout.bytesPerPixel == 8)
            {
                for (uint32_t row = 0; row < pendingCopy.height; ++row)
                {
                    for (uint32_t component = 0; component < pendingCopy.width * 4; ++component)
                    {
                        uint16_t value = 0;
                        std::memcpy(&value, srcBytes + row * sourceRowPitch + component * 2, sizeof(value));
                        const float converted = HalfBitsToFloat(value);
                        std::memcpy(dstBytes + row * packedRowSize + component * 4, &converted, sizeof(converted));
                    }
                }
                return;
            }
            if (pendingCopy.format == EPixelDataFormat::STENCIL_INDEX || (pendingCopy.format == EPixelDataFormat::DEPTH_COMPONENT && pendingCopy.packedDepth))
            {
                for (uint32_t row = 0; row < pendingCopy.height; ++row)
                {
                    for (uint32_t col = 0; col < pendingCopy.width; ++col)
                    {
                        const auto* pixel = srcBytes + row * sourceRowPitch + col * pendingCopy.layout.bytesPerPixel;
                        const size_t offset = static_cast<size_t>(row) * pendingCopy.width + col;
                        if (pendingCopy.format == EPixelDataFormat::STENCIL_INDEX)
                            dstBytes[offset] = pixel[pendingCopy.layout.bytesPerPixel - 1];
                        else
                        {
                            uint32_t packed = 0;
                            std::memcpy(&packed, pixel, sizeof(packed));
                            const float depth = static_cast<float>(packed & 0xFFFFFFu) / 16777215.0f;
                            std::memcpy(dstBytes + offset * sizeof(depth), &depth, sizeof(depth));
                        }
                    }
                }
                return;
            }
            if ((pendingCopy.format == NLS::Render::EPixelDataFormat::RGB || pendingCopy.format == NLS::Render::EPixelDataFormat::BGR) && pendingCopy.layout.bytesPerPixel >= 3u)
            {
                const bool swapRedBlue = pendingCopy.format == NLS::Render::EPixelDataFormat::BGR;
                for (uint32_t row = 0; row < pendingCopy.height; ++row)
                {
                    for (uint32_t col = 0; col < pendingCopy.width; ++col)
                    {
                        const size_t srcIdx =
                            row * sourceRowPitch + col * static_cast<size_t>(pendingCopy.layout.bytesPerPixel);
                        const size_t dstIdx = (static_cast<size_t>(row) * pendingCopy.width + col) * 3u;
                        dstBytes[dstIdx + 0] = srcBytes[srcIdx + (swapRedBlue ? 2u : 0u)];
                        dstBytes[dstIdx + 1] = srcBytes[srcIdx + 1];
                        dstBytes[dstIdx + 2] = srcBytes[srcIdx + (swapRedBlue ? 0u : 2u)];
                    }
                }
                return;
            }

            if (pendingCopy.format == NLS::Render::EPixelDataFormat::BGRA && pendingCopy.layout.bytesPerPixel >= 4u)
            {
                for (uint32_t row = 0; row < pendingCopy.height; ++row)
                {
                    for (uint32_t col = 0; col < pendingCopy.width; ++col)
                    {
                        const size_t srcIdx = row * sourceRowPitch + col * static_cast<size_t>(pendingCopy.layout.bytesPerPixel);
                        const size_t dstIdx = (static_cast<size_t>(row) * pendingCopy.width + col) * 4u;
                        dstBytes[dstIdx + 0] = srcBytes[srcIdx + 2];
                        dstBytes[dstIdx + 1] = srcBytes[srcIdx + 1];
                        dstBytes[dstIdx + 2] = srcBytes[srcIdx + 0];
                        dstBytes[dstIdx + 3] = srcBytes[srcIdx + 3];
                    }
                }
                return;
            }

            for (uint32_t row = 0; row < pendingCopy.height; ++row)
            {
                std::memcpy(
                    dstBytes + row * packedRowSize,
                    srcBytes + row * sourceRowPitch,
                    packedRowSize);
            }
        }

        class DX12ReadbackCompletionToken final : public RHICompletionToken
        {
        public:
            explicit DX12ReadbackCompletionToken(DX12ReadbackPendingCopy pendingCopy)
                : m_pendingCopy(std::move(pendingCopy))
            {
            }

            ~DX12ReadbackCompletionToken() override
            {
                if (!m_status.IsComplete() && m_pendingCopy.fence != nullptr)
                    RetireAbandonedDX12Readback(std::move(m_pendingCopy));
            }

            std::string_view GetDebugName() const override { return "DX12ReadbackCompletionToken"; }

            bool IsComplete() override
            {
                return Poll().IsComplete();
            }

            RHICompletionStatus Poll() override
            {
                RetireCompletedDX12AbandonedReadbacks();
                if (m_status.IsComplete())
                    return m_status;
                if (m_pendingCopy.fence == nullptr ||
                    m_pendingCopy.fence->GetCompletedValue() < m_pendingCopy.fenceValue)
                {
                    const HRESULT deviceStatus = m_pendingCopy.device != nullptr
                        ? m_pendingCopy.device->GetDeviceRemovedReason()
                        : S_OK;
                    if (FAILED(deviceStatus))
                        return CompleteWithDeviceStatusFailure(
                            "ReadPixels device was removed before readback fence completion");
                    return { RHICompletionStatusCode::Pending, {} };
                }
                return FinalizeCompletedCopy();
            }

            RHICompletionStatus Wait(uint64_t timeoutNanoseconds = 0) override
            {
                RetireCompletedDX12AbandonedReadbacks();
                if (m_status.IsComplete())
                    return m_status;
                if (m_pendingCopy.fence == nullptr || m_pendingCopy.readbackResource == nullptr)
                    return CompleteWithFailure("DX12 readback completion token is missing backend resources");

                if (m_pendingCopy.fence->GetCompletedValue() < m_pendingCopy.fenceValue)
                {
                    HANDLE eventHandle = CreateEvent(nullptr, FALSE, FALSE, nullptr);
                    if (eventHandle == nullptr)
                        return CompleteWithFailure("ReadPixels failed to create fence event");

                    HRESULT hr = m_pendingCopy.fence->SetEventOnCompletion(m_pendingCopy.fenceValue, eventHandle);
                    if (FAILED(hr))
                    {
                        CloseHandle(eventHandle);
                        return CompleteWithDeviceStatusFailure(
                            "ReadPixels failed to set fence completion event hr=" +
                            std::to_string(static_cast<long>(hr)));
                    }

                    const DWORD waitMs = ConvertDX12WaitTimeoutNanosecondsToMilliseconds(timeoutNanoseconds);
                    const DWORD waitResult = WaitForSingleObject(eventHandle, waitMs);
                    CloseHandle(eventHandle);
                    if (waitResult == WAIT_TIMEOUT)
                        return { RHICompletionStatusCode::Pending, "ReadPixels completion wait timed out" };
                    if (waitResult != WAIT_OBJECT_0)
                    {
                        return CompleteWithDeviceStatusFailure(
                            "ReadPixels completion wait failed result=" +
                            std::to_string(waitResult));
                    }
                }

                return FinalizeCompletedCopy();
            }

        private:
            RHICompletionStatus FinalizeCompletedCopy() const
            {
                if (m_status.IsComplete())
                    return m_status;
                if (m_pendingCopy.readbackResource == nullptr)
                    return CompleteWithFailure("DX12 readback completion token is missing backend resources");

                void* mappedData = nullptr;
                D3D12_RANGE readRange{};
                readRange.Begin = 0;
                readRange.End = static_cast<SIZE_T>(m_pendingCopy.layout.readbackSize);
                HRESULT hr = m_pendingCopy.readbackResource->Map(0, &readRange, &mappedData);
                if (FAILED(hr) || mappedData == nullptr)
                {
                    return CompleteWithDeviceStatusFailure(
                        "ReadPixels failed to map readback resource hr=" +
                        std::to_string(static_cast<long>(hr)));
                }

                CopyDX12ReadbackRowsToDestination(m_pendingCopy, mappedData);

                D3D12_RANGE writeRange{};
                writeRange.Begin = 0;
                writeRange.End = 0;
                m_pendingCopy.readbackResource->Unmap(0, &writeRange);
                if (m_pendingCopy.inFlightFlag != nullptr)
                    m_pendingCopy.inFlightFlag->store(false);
                m_status = { RHICompletionStatusCode::Success, {} };
                return m_status;
            }

            RHICompletionStatus CompleteWithFailure(std::string message) const
            {
                if (m_pendingCopy.inFlightFlag != nullptr)
                    m_pendingCopy.inFlightFlag->store(false);
                m_status = { RHICompletionStatusCode::Failed, std::move(message) };
                return m_status;
            }

            RHICompletionStatus CompleteWithDeviceStatusFailure(std::string message) const
            {
                if (m_pendingCopy.inFlightFlag != nullptr)
                    m_pendingCopy.inFlightFlag->store(false);

                const HRESULT deviceStatus = m_pendingCopy.device != nullptr
                    ? m_pendingCopy.device->GetDeviceRemovedReason()
                    : S_OK;
                if (FAILED(deviceStatus))
                {
                    message += "; DX12 device removed/lost hr=" +
                        std::to_string(static_cast<long>(deviceStatus));
                    m_status = { RHICompletionStatusCode::DeviceLost, std::move(message) };
                    return m_status;
                }

                m_status = { RHICompletionStatusCode::Failed, std::move(message) };
                return m_status;
            }

            DX12ReadbackPendingCopy m_pendingCopy;
            mutable RHICompletionStatus m_status{};
        };

        class DX12BufferReadbackCompletionToken final : public RHICompletionToken
        {
        public:
            explicit DX12BufferReadbackCompletionToken(DX12BufferReadbackPendingCopy pendingCopy)
                : m_pendingCopy(std::move(pendingCopy))
            {
            }

            ~DX12BufferReadbackCompletionToken() override
            {
                if (!m_status.IsComplete() && m_pendingCopy.fence != nullptr)
                    RetireAbandonedDX12Readback(std::move(m_pendingCopy));
            }

            std::string_view GetDebugName() const override { return "DX12BufferReadbackCompletionToken"; }

            bool IsComplete() override
            {
                return Poll().IsComplete();
            }

            RHICompletionStatus Poll() override
            {
                RetireCompletedDX12AbandonedReadbacks();
                if (m_status.IsComplete())
                    return m_status;
                if (m_pendingCopy.fence == nullptr ||
                    m_pendingCopy.fence->GetCompletedValue() < m_pendingCopy.fenceValue)
                {
                    const HRESULT deviceStatus = m_pendingCopy.device != nullptr
                        ? m_pendingCopy.device->GetDeviceRemovedReason()
                        : S_OK;
                    if (FAILED(deviceStatus))
                        return CompleteWithDeviceStatusFailure(
                            "BeginReadBuffer device was removed before readback fence completion");
                    return { RHICompletionStatusCode::Pending, {} };
                }
                return FinalizeCompletedCopy();
            }

            RHICompletionStatus Wait(uint64_t timeoutNanoseconds = 0) override
            {
                RetireCompletedDX12AbandonedReadbacks();
                if (m_status.IsComplete())
                    return m_status;
                if (m_pendingCopy.fence == nullptr || m_pendingCopy.readbackResource == nullptr)
                    return CompleteWithFailure("DX12 buffer readback completion token is missing backend resources");

                if (m_pendingCopy.fence->GetCompletedValue() < m_pendingCopy.fenceValue)
                {
                    HANDLE eventHandle = CreateEvent(nullptr, FALSE, FALSE, nullptr);
                    if (eventHandle == nullptr)
                        return CompleteWithFailure("BeginReadBuffer failed to create fence event");

                    const HRESULT hr = m_pendingCopy.fence->SetEventOnCompletion(m_pendingCopy.fenceValue, eventHandle);
                    if (FAILED(hr))
                    {
                        CloseHandle(eventHandle);
                        return CompleteWithDeviceStatusFailure(
                            "BeginReadBuffer failed to set fence completion event hr=" +
                            std::to_string(static_cast<long>(hr)));
                    }

                    const DWORD waitMs = ConvertDX12WaitTimeoutNanosecondsToMilliseconds(timeoutNanoseconds);
                    const DWORD waitResult = WaitForSingleObject(eventHandle, waitMs);
                    CloseHandle(eventHandle);
                    if (waitResult == WAIT_TIMEOUT)
                        return { RHICompletionStatusCode::Pending, "BeginReadBuffer completion wait timed out" };
                    if (waitResult != WAIT_OBJECT_0)
                    {
                        return CompleteWithDeviceStatusFailure(
                            "BeginReadBuffer completion wait failed result=" +
                            std::to_string(waitResult));
                    }
                }

                return FinalizeCompletedCopy();
            }

        private:
            RHICompletionStatus FinalizeCompletedCopy() const
            {
                if (m_status.IsComplete())
                    return m_status;
                if (m_pendingCopy.readbackResource == nullptr || m_pendingCopy.data == nullptr || m_pendingCopy.readbackSize == 0u)
                    return CompleteWithFailure("DX12 buffer readback completion token is missing destination data");

                void* mappedData = nullptr;
                D3D12_RANGE readRange{};
                readRange.Begin = 0;
                readRange.End = static_cast<SIZE_T>(m_pendingCopy.readbackSize);
                const HRESULT hr = m_pendingCopy.readbackResource->Map(0, &readRange, &mappedData);
                if (FAILED(hr) || mappedData == nullptr)
                {
                    return CompleteWithDeviceStatusFailure(
                        "BeginReadBuffer failed to map readback resource hr=" +
                        std::to_string(static_cast<long>(hr)));
                }

                std::memcpy(m_pendingCopy.data, mappedData, static_cast<size_t>(m_pendingCopy.readbackSize));

                D3D12_RANGE writeRange{};
                writeRange.Begin = 0;
                writeRange.End = 0;
                m_pendingCopy.readbackResource->Unmap(0, &writeRange);
                if (m_pendingCopy.inFlightFlag != nullptr)
                    m_pendingCopy.inFlightFlag->store(false);
                m_status = { RHICompletionStatusCode::Success, {} };
                return m_status;
            }

            RHICompletionStatus CompleteWithFailure(std::string message) const
            {
                if (m_pendingCopy.inFlightFlag != nullptr)
                    m_pendingCopy.inFlightFlag->store(false);
                m_status = { RHICompletionStatusCode::Failed, std::move(message) };
                return m_status;
            }

            RHICompletionStatus CompleteWithDeviceStatusFailure(std::string message) const
            {
                if (m_pendingCopy.inFlightFlag != nullptr)
                    m_pendingCopy.inFlightFlag->store(false);

                const HRESULT deviceStatus = m_pendingCopy.device != nullptr
                    ? m_pendingCopy.device->GetDeviceRemovedReason()
                    : S_OK;
                if (FAILED(deviceStatus))
                {
                    message += "; DX12 device removed/lost hr=" +
                        std::to_string(static_cast<long>(deviceStatus));
                    m_status = { RHICompletionStatusCode::DeviceLost, std::move(message) };
                    return m_status;
                }

                m_status = { RHICompletionStatusCode::Failed, std::move(message) };
                return m_status;
            }

            DX12BufferReadbackPendingCopy m_pendingCopy;
            mutable RHICompletionStatus m_status{};
        };

        DX12ReadbackStatusCode ToDX12StatusCode(RHICompletionStatusCode code)
        {
            switch (code)
            {
            case RHICompletionStatusCode::Success:
                return DX12ReadbackStatusCode::Success;
            case RHICompletionStatusCode::DeviceLost:
                return DX12ReadbackStatusCode::DeviceLost;
            case RHICompletionStatusCode::Pending:
            case RHICompletionStatusCode::Failed:
            default:
                return DX12ReadbackStatusCode::BackendFailure;
            }
        }
    }

    DX12ReadbackContext::DX12ReadbackContext()
        : m_impl(std::make_shared<Impl>())
    {
    }

    DX12ReadbackContext::~DX12ReadbackContext() = default;

    DX12ReadbackContext::DX12ReadbackContext(DX12ReadbackContext&&) noexcept = default;

    DX12ReadbackContext& DX12ReadbackContext::operator=(DX12ReadbackContext&&) noexcept = default;

    DX12ReadbackResult DX12ReadbackContext::Execute(
        ID3D12Device* device,
        ID3D12CommandQueue* graphicsQueue,
        const std::shared_ptr<RHITexture>& texture,
        uint32_t x,
        uint32_t y,
        uint32_t width,
        uint32_t height,
        NLS::Render::EPixelDataFormat format,
        NLS::Render::EPixelDataType type,
        void* data)
    {
        auto result = Begin(device, graphicsQueue, texture, x, y, width, height, format, type, data);
        if (!result.Succeeded() || result.completion == nullptr)
            return result;

        const auto status = result.completion->Wait();
        result.code = ToDX12StatusCode(status.code);
        result.message = status.message;
        return result;
    }

    DX12ReadbackResult DX12ReadbackContext::Begin(
        ID3D12Device* device,
        ID3D12CommandQueue* graphicsQueue,
        const std::shared_ptr<RHITexture>& texture,
        uint32_t x,
        uint32_t y,
        uint32_t width,
        uint32_t height,
        NLS::Render::EPixelDataFormat format,
        NLS::Render::EPixelDataType type,
        void* data)
    {
        RetireCompletedDX12AbandonedReadbacks();
        (void)type;

        if (device == nullptr)
            return { DX12ReadbackStatusCode::InvalidArgument, "ReadPixels DX12 device is null" };
        if (graphicsQueue == nullptr)
            return { DX12ReadbackStatusCode::InvalidArgument, "ReadPixels DX12 graphics queue is null" };

        const HRESULT preflightDeviceStatus = device->GetDeviceRemovedReason();
        if (FAILED(preflightDeviceStatus))
            return BuildDX12DeviceRemovedReadbackFailure(preflightDeviceStatus, "ReadPixels preflight");

        const auto inputValidation = ValidateDX12ReadPixelsInputs(texture, width, height, format, type, data);
        if (!inputValidation.Succeeded())
            return inputValidation;

        auto imgHandle = texture->GetNativeImageHandle();
        ID3D12Resource* srcResource = (imgHandle.backend == NLS::Render::BackendType::DX12)
            ? static_cast<ID3D12Resource*>(imgHandle.handle)
            : nullptr;
        if (srcResource == nullptr)
            return { DX12ReadbackStatusCode::InvalidArgument, "ReadPixels texture is not a valid DX12 texture" };

        D3D12_RESOURCE_DESC srcDesc = srcResource->GetDesc();
        const uint64_t maxX = static_cast<uint64_t>(x) + static_cast<uint64_t>(width);
        const uint64_t maxY = static_cast<uint64_t>(y) + static_cast<uint64_t>(height);
        if (maxX > srcDesc.Width || maxY > static_cast<uint64_t>(srcDesc.Height))
            return { DX12ReadbackStatusCode::InvalidArgument, "ReadPixels region exceeds source texture bounds" };

        const bool plane = format == EPixelDataFormat::DEPTH_COMPONENT || format == EPixelDataFormat::STENCIL_INDEX;
        const UINT subresource = format == EPixelDataFormat::STENCIL_INDEX ? srcDesc.MipLevels * srcDesc.DepthOrArraySize : 0;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        auto readbackLayout = BuildDX12ReadbackLayout(srcDesc.Format, width, height);
        if (plane)
        {
            if (x || y || width != srcDesc.Width || height != srcDesc.Height || srcDesc.SampleDesc.Count != 1 || !(srcDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL))
                return {DX12ReadbackStatusCode::UnsupportedFormat, "Depth/stencil readback requires a complete single-sample attachment"};
            UINT64 bytes = 0;
            UINT64 rowSize = 0;
            device->GetCopyableFootprints(&srcDesc, subresource, 1, 0, &footprint, nullptr, &rowSize, &bytes);
            if (rowSize != static_cast<UINT64>(width) * 4 && !(format == EPixelDataFormat::STENCIL_INDEX && rowSize == width))
                return {DX12ReadbackStatusCode::UnsupportedFormat, "Unexpected plane layout"};
            readbackLayout.bytesPerPixel = static_cast<uint32_t>(rowSize / width);
            readbackLayout.rowPitch = footprint.Footprint.RowPitch;
            readbackLayout.readbackSize = bytes;
        }
        if (readbackLayout.bytesPerPixel == 0u || readbackLayout.readbackSize == 0u)
            return { DX12ReadbackStatusCode::UnsupportedFormat, "ReadPixels could not build a DX12 readback layout" };

        const auto validation = ValidateDX12ReadbackRequest(srcDesc.Format, format, type);
        if (!validation.supported)
        {
            NLS_LOG_WARNING("ExecuteDX12ReadPixels: " + validation.reason);
            return { DX12ReadbackStatusCode::UnsupportedFormat, validation.reason };
        }

        if (m_impl == nullptr)
            m_impl = std::make_shared<Impl>();
        std::unique_lock<std::mutex> beginLock(m_impl->beginMutex);
        DX12ReadbackSlot* slot = nullptr;
        std::optional<DX12ReadbackInFlightClaim> inFlightClaim;
        for (auto& candidate : m_impl->slots)
        {
            if (candidate.readbackQuarantined)
                continue;
            inFlightClaim.emplace(candidate.readbackInFlight);
            if (inFlightClaim->Claimed())
            {
                slot = &candidate;
                break;
            }
            inFlightClaim.reset();
        }
        if (slot == nullptr || !inFlightClaim.has_value())
        {
            return {
                DX12ReadbackStatusCode::BackendFailure,
                "ReadPixels previous async readback has not been completed"
            };
        }

        const auto scratchPlan = BuildDX12ReadbackScratchResourcePlan(
            slot->readbackCapacity,
            readbackLayout.readbackSize);
        if (scratchPlan.needsNewResource || slot->readbackResource == nullptr)
        {
            D3D12_HEAP_PROPERTIES heapProperties{};
            heapProperties.Type = D3D12_HEAP_TYPE_READBACK;
            heapProperties.CreationNodeMask = 0;
            heapProperties.VisibleNodeMask = 0;

            D3D12_RESOURCE_DESC bufferDesc{};
            bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bufferDesc.Width = scratchPlan.committedCapacity;
            bufferDesc.Height = 1;
            bufferDesc.DepthOrArraySize = 1;
            bufferDesc.MipLevels = 1;
            bufferDesc.Format = DXGI_FORMAT_UNKNOWN;
            bufferDesc.SampleDesc.Count = 1;
            bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            bufferDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

            HRESULT hr = device->CreateCommittedResource(
                &heapProperties,
                D3D12_HEAP_FLAG_NONE,
                &bufferDesc,
                D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr,
                IID_PPV_ARGS(slot->readbackResource.ReleaseAndGetAddressOf()));
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "ReadPixels failed to create readback resource" };
            slot->readbackCapacity = scratchPlan.committedCapacity;
        }

        HRESULT hr = S_OK;
        if (slot->commandAllocator == nullptr)
        {
            hr = device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(slot->commandAllocator.GetAddressOf()));
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "ReadPixels failed to create command allocator" };
        }
        else
        {
            hr = slot->commandAllocator->Reset();
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "ReadPixels failed to reset command allocator" };
        }

        if (slot->commandList == nullptr)
        {
            hr = device->CreateCommandList(
                0,
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                slot->commandAllocator.Get(),
                nullptr,
                IID_PPV_ARGS(slot->commandList.GetAddressOf()));
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "ReadPixels failed to create command list" };
        }
        else
        {
            hr = slot->commandList->Reset(slot->commandAllocator.Get(), nullptr);
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "ReadPixels failed to reset command list" };
        }

        const auto sourceBarrierStates = BuildDX12ReadbackBarrierStates(texture->GetState());
        D3D12_RESOURCE_BARRIER toCopySourceBarrier{};
        toCopySourceBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toCopySourceBarrier.Transition.pResource = srcResource;
        toCopySourceBarrier.Transition.StateBefore =
            NLS::Render::NativeDX12CommandBuffer::ToD3D12ResourceState(sourceBarrierStates.beforeCopy);
        toCopySourceBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        toCopySourceBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        if (toCopySourceBarrier.Transition.StateBefore != toCopySourceBarrier.Transition.StateAfter)
            slot->commandList->ResourceBarrier(1, &toCopySourceBarrier);

        D3D12_TEXTURE_COPY_LOCATION srcLocation{};
        srcLocation.pResource = srcResource;
        srcLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        srcLocation.SubresourceIndex = subresource;

        D3D12_TEXTURE_COPY_LOCATION dstLocation{};
        dstLocation.pResource = slot->readbackResource.Get();
        dstLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dstLocation.PlacedFootprint.Offset = 0;
        dstLocation.PlacedFootprint.Footprint.Format = srcDesc.Format;
        dstLocation.PlacedFootprint.Footprint.Width = width;
        dstLocation.PlacedFootprint.Footprint.Height = height;
        dstLocation.PlacedFootprint.Footprint.Depth = 1;
        dstLocation.PlacedFootprint.Footprint.RowPitch = readbackLayout.rowPitch;

        D3D12_BOX sourceBox{};
        sourceBox.left = x;
        sourceBox.top = y;
        sourceBox.front = 0;
        sourceBox.right = x + width;
        sourceBox.bottom = y + height;
        sourceBox.back = 1;

        if (plane)
            dstLocation.PlacedFootprint = footprint;
        slot->commandList->CopyTextureRegion(&dstLocation, 0, 0, 0, &srcLocation, plane ? nullptr : &sourceBox);

        D3D12_RESOURCE_BARRIER toCommonBarrier{};
        toCommonBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toCommonBarrier.Transition.pResource = srcResource;
        toCommonBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        toCommonBarrier.Transition.StateAfter =
            NLS::Render::NativeDX12CommandBuffer::ToD3D12ResourceState(sourceBarrierStates.afterCopy);
        toCommonBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        if (toCommonBarrier.Transition.StateBefore != toCommonBarrier.Transition.StateAfter)
            slot->commandList->ResourceBarrier(1, &toCommonBarrier);

        hr = slot->commandList->Close();
        if (FAILED(hr))
            return { DX12ReadbackStatusCode::BackendFailure, "ReadPixels failed to close command list" };

        if (slot->fence == nullptr)
        {
            hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(slot->fence.GetAddressOf()));
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "ReadPixels failed to create fence" };
        }

        if (slot->fenceEvent == nullptr)
        {
            slot->fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            if (slot->fenceEvent == nullptr)
                return { DX12ReadbackStatusCode::BackendFailure, "ReadPixels failed to create fence event" };
        }

        const UINT64 fenceValue = ++slot->nextFenceValue;
        HRESULT executeDeviceStatus = S_OK;
        {
            ID3D12CommandList* commandLists[] = { slot->commandList.Get() };
            const auto submission = SubmitDX12CommandLists(
                graphicsQueue, commandLists, slot->fence.Get(), fenceValue, "DX12::ReadPixels");
            hr = submission.nativeStatus;
            if (!submission.Succeeded())
            {
                if (!submission.operation.mayHaveQueuedGpuWork)
                    return {DX12ReadbackStatusCode::BackendFailure, submission.operation.message};
                QuarantineDX12ReadbackSubmissionAfterExecute(
                    device,
                    texture,
                    nullptr,
                    slot->readbackResource,
                    slot->commandAllocator,
                    slot->commandList,
                    slot->fence,
                    hr);
                slot->readbackQuarantined = true;
                if (slot->readbackInFlight != nullptr)
                    slot->readbackInFlight->store(true);

                const HRESULT signalDeviceStatus = device->GetDeviceRemovedReason();
                if (FAILED(signalDeviceStatus))
                {
                    auto failure = BuildDX12DeviceRemovedReadbackFailure(
                        signalDeviceStatus,
                        "ReadPixels failed to signal fence");
                    failure.message += "; submitted readback resources were quarantined";
                    return failure;
                }
                return {
                    DX12ReadbackStatusCode::BackendFailure,
                    "ReadPixels failed to signal fence after ExecuteCommandLists; submitted readback resources were quarantined"
                };
            }

            executeDeviceStatus = device->GetDeviceRemovedReason();
        }

        DX12ReadbackPendingCopy pendingCopy;
        pendingCopy.device = device;
        pendingCopy.sourceTexture = texture;
        pendingCopy.readbackResource = slot->readbackResource;
        pendingCopy.commandAllocator = slot->commandAllocator;
        pendingCopy.commandList = slot->commandList;
        pendingCopy.fence = slot->fence;
        pendingCopy.inFlightFlag = slot->readbackInFlight;
        pendingCopy.fenceValue = fenceValue;
        pendingCopy.layout = readbackLayout;
        pendingCopy.validation = validation;
        pendingCopy.format = format;
        pendingCopy.packedDepth = texture->GetDesc().format == TextureFormat::Depth24Stencil8;
        pendingCopy.width = width;
        pendingCopy.height = height;
        pendingCopy.data = data;
        inFlightClaim->ReleaseToCompletionToken();

        auto completion = std::make_shared<DX12ReadbackCompletionToken>(std::move(pendingCopy));
        if (FAILED(executeDeviceStatus))
        {
            auto failure = BuildDX12DeviceRemovedReadbackFailure(
                executeDeviceStatus,
                "ReadPixels after ExecuteCommandLists");
            failure.completion = completion;
            return failure;
        }

        return {
            DX12ReadbackStatusCode::Success,
            {},
            std::move(completion)
        };
    }

    DX12ReadbackResult DX12ReadbackContext::BeginBuffer(
        ID3D12Device* device,
        ID3D12CommandQueue* graphicsQueue,
        const RHIBufferReadbackDesc& desc)
    {
        RetireCompletedDX12AbandonedReadbacks();
        if (device == nullptr)
            return { DX12ReadbackStatusCode::InvalidArgument, "BeginReadBuffer DX12 device is null" };
        if (graphicsQueue == nullptr)
            return { DX12ReadbackStatusCode::InvalidArgument, "BeginReadBuffer DX12 graphics queue is null" };
        if (desc.source == nullptr)
            return { DX12ReadbackStatusCode::InvalidArgument, "BeginReadBuffer source buffer is null" };
        if (desc.data == nullptr)
            return { DX12ReadbackStatusCode::InvalidArgument, "BeginReadBuffer destination data is null" };
        if (desc.size == 0u)
            return { DX12ReadbackStatusCode::InvalidArgument, "BeginReadBuffer size is zero" };
        const uint64_t sourceSize = desc.source->GetDesc().size;
        if (desc.sourceOffset > sourceSize || desc.size > sourceSize - desc.sourceOffset)
            return { DX12ReadbackStatusCode::InvalidArgument, "BeginReadBuffer range exceeds source buffer size" };

        const HRESULT preflightDeviceStatus = device->GetDeviceRemovedReason();
        if (FAILED(preflightDeviceStatus))
            return BuildDX12DeviceRemovedReadbackFailure(preflightDeviceStatus, "BeginReadBuffer preflight");

        auto srcHandle = desc.source->GetNativeBufferHandle();
        ID3D12Resource* srcResource = srcHandle.backend == NLS::Render::BackendType::DX12
            ? static_cast<ID3D12Resource*>(srcHandle.handle)
            : nullptr;
        if (srcResource == nullptr)
            return { DX12ReadbackStatusCode::InvalidArgument, "BeginReadBuffer source is not a valid DX12 buffer" };

        if (m_impl == nullptr)
            m_impl = std::make_shared<Impl>();
        std::unique_lock<std::mutex> beginLock(m_impl->beginMutex);
        DX12ReadbackSlot* slot = nullptr;
        std::optional<DX12ReadbackInFlightClaim> inFlightClaim;
        for (auto& candidate : m_impl->slots)
        {
            if (candidate.readbackQuarantined)
                continue;
            inFlightClaim.emplace(candidate.readbackInFlight);
            if (inFlightClaim->Claimed())
            {
                slot = &candidate;
                break;
            }
            inFlightClaim.reset();
        }
        if (slot == nullptr || !inFlightClaim.has_value())
        {
            return {
                DX12ReadbackStatusCode::BackendFailure,
                "BeginReadBuffer previous async readback has not been completed"
            };
        }

        const auto scratchPlan = BuildDX12ReadbackScratchResourcePlan(slot->readbackCapacity, desc.size);
        if (scratchPlan.needsNewResource || slot->readbackResource == nullptr)
        {
            D3D12_HEAP_PROPERTIES heapProperties{};
            heapProperties.Type = D3D12_HEAP_TYPE_READBACK;
            heapProperties.CreationNodeMask = 0;
            heapProperties.VisibleNodeMask = 0;

            D3D12_RESOURCE_DESC bufferDesc{};
            bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bufferDesc.Width = scratchPlan.committedCapacity;
            bufferDesc.Height = 1;
            bufferDesc.DepthOrArraySize = 1;
            bufferDesc.MipLevels = 1;
            bufferDesc.Format = DXGI_FORMAT_UNKNOWN;
            bufferDesc.SampleDesc.Count = 1;
            bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            bufferDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

            const HRESULT hr = device->CreateCommittedResource(
                &heapProperties,
                D3D12_HEAP_FLAG_NONE,
                &bufferDesc,
                D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr,
                IID_PPV_ARGS(slot->readbackResource.ReleaseAndGetAddressOf()));
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "BeginReadBuffer failed to create readback resource" };
            slot->readbackCapacity = scratchPlan.committedCapacity;
        }

        HRESULT hr = S_OK;
        if (slot->commandAllocator == nullptr)
        {
            hr = device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(slot->commandAllocator.GetAddressOf()));
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "BeginReadBuffer failed to create command allocator" };
        }
        else
        {
            hr = slot->commandAllocator->Reset();
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "BeginReadBuffer failed to reset command allocator" };
        }

        if (slot->commandList == nullptr)
        {
            hr = device->CreateCommandList(
                0,
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                slot->commandAllocator.Get(),
                nullptr,
                IID_PPV_ARGS(slot->commandList.GetAddressOf()));
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "BeginReadBuffer failed to create command list" };
        }
        else
        {
            hr = slot->commandList->Reset(slot->commandAllocator.Get(), nullptr);
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "BeginReadBuffer failed to reset command list" };
        }

        const ResourceState readbackSourceState = desc.sourceState != ResourceState::Unknown
            ? desc.sourceState
            : ResourceState::Unknown;
        const D3D12_RESOURCE_STATES sourceBefore =
            NLS::Render::NativeDX12CommandBuffer::ToD3D12ResourceState(readbackSourceState);
        if ((sourceBefore & D3D12_RESOURCE_STATE_COPY_SOURCE) == 0)
        {
            D3D12_RESOURCE_BARRIER toCopySourceBarrier{};
            toCopySourceBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            toCopySourceBarrier.Transition.pResource = srcResource;
            toCopySourceBarrier.Transition.StateBefore = sourceBefore;
            toCopySourceBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            toCopySourceBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            slot->commandList->ResourceBarrier(1, &toCopySourceBarrier);
        }

        slot->commandList->CopyBufferRegion(
            slot->readbackResource.Get(),
            0u,
            srcResource,
            desc.sourceOffset,
            desc.size);

        if ((sourceBefore & D3D12_RESOURCE_STATE_COPY_SOURCE) == 0)
        {
            D3D12_RESOURCE_BARRIER restoreSourceBarrier{};
            restoreSourceBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            restoreSourceBarrier.Transition.pResource = srcResource;
            restoreSourceBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            restoreSourceBarrier.Transition.StateAfter = sourceBefore;
            restoreSourceBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            slot->commandList->ResourceBarrier(1, &restoreSourceBarrier);
        }

        hr = slot->commandList->Close();
        if (FAILED(hr))
            return { DX12ReadbackStatusCode::BackendFailure, "BeginReadBuffer failed to close command list" };

        if (slot->fence == nullptr)
        {
            hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(slot->fence.GetAddressOf()));
            if (FAILED(hr))
                return { DX12ReadbackStatusCode::BackendFailure, "BeginReadBuffer failed to create fence" };
        }

        if (slot->fenceEvent == nullptr)
        {
            slot->fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            if (slot->fenceEvent == nullptr)
                return { DX12ReadbackStatusCode::BackendFailure, "BeginReadBuffer failed to create fence event" };
        }

        const UINT64 fenceValue = ++slot->nextFenceValue;
        HRESULT executeDeviceStatus = S_OK;
        {
            const auto operation = RhiCommandListExecutor::Get().RunBackendOperation(
                "DX12::BeginReadBuffer",
                [&]
                {
                    {
                        ScopedDX12QueueLock queueLock(graphicsQueue);
                        for (const auto& waitSemaphore : desc.waitSemaphores)
                        {
                            auto* nativeSemaphore =
                                dynamic_cast<NLS::Render::NativeDX12Semaphore*>(waitSemaphore.get());
                            if (nativeSemaphore == nullptr || nativeSemaphore->GetFence() == nullptr)
                                continue;
                            const HRESULT waitHr = graphicsQueue->Wait(
                                nativeSemaphore->GetFence(), nativeSemaphore->GetWaitValue());
                            if (FAILED(waitHr))
                                return RHIQueueOperationResult{RHIQueueOperationStatusCode::BackendFailure,
                                    "BeginReadBuffer failed to wait on producer semaphore hr=" + std::to_string(waitHr)};
                        }
                    }
                    ID3D12CommandList* commandLists[] = { slot->commandList.Get() };
                    const auto submission = SubmitDX12CommandLists(
                        graphicsQueue, commandLists, slot->fence.Get(), fenceValue, "DX12::BufferReadbackCopy");
                    hr = submission.nativeStatus;
                    executeDeviceStatus = device->GetDeviceRemovedReason();
                    return submission.operation;
                });
            if (!operation.Succeeded())
            {
                if (!operation.mayHaveQueuedGpuWork)
                    return {DX12ReadbackStatusCode::BackendFailure, operation.message};
                QuarantineDX12ReadbackSubmissionAfterExecute(
                    device,
                    nullptr,
                    desc.source,
                    slot->readbackResource,
                    slot->commandAllocator,
                    slot->commandList,
                    slot->fence,
                    hr);
                slot->readbackQuarantined = true;
                if (slot->readbackInFlight != nullptr)
                    slot->readbackInFlight->store(true);

                const HRESULT signalDeviceStatus = device->GetDeviceRemovedReason();
                if (FAILED(signalDeviceStatus))
                {
                    auto failure = BuildDX12DeviceRemovedReadbackFailure(
                        signalDeviceStatus,
                        "BeginReadBuffer failed to signal fence");
                    failure.message += "; submitted readback resources were quarantined";
                    return failure;
                }
                return {
                    DX12ReadbackStatusCode::BackendFailure,
                    "BeginReadBuffer failed to signal fence after ExecuteCommandLists; submitted readback resources were quarantined"
                };
            }
        }

        DX12BufferReadbackPendingCopy pendingCopy;
        pendingCopy.device = device;
        pendingCopy.sourceBuffer = desc.source;
        pendingCopy.readbackResource = slot->readbackResource;
        pendingCopy.commandAllocator = slot->commandAllocator;
        pendingCopy.commandList = slot->commandList;
        pendingCopy.fence = slot->fence;
        pendingCopy.inFlightFlag = slot->readbackInFlight;
        pendingCopy.fenceValue = fenceValue;
        pendingCopy.readbackSize = desc.size;
        pendingCopy.data = desc.data;
        inFlightClaim->ReleaseToCompletionToken();

        auto completion = std::make_shared<DX12BufferReadbackCompletionToken>(std::move(pendingCopy));
        if (FAILED(executeDeviceStatus))
        {
            auto failure = BuildDX12DeviceRemovedReadbackFailure(
                executeDeviceStatus,
                "BeginReadBuffer after ExecuteCommandLists");
            failure.completion = completion;
            return failure;
        }

        return {
            DX12ReadbackStatusCode::Success,
            {},
            std::move(completion)
        };
    }

    DX12ReadbackResult ExecuteDX12ReadPixels(
        ID3D12Device* device,
        ID3D12CommandQueue* graphicsQueue,
        const std::shared_ptr<RHITexture>& texture,
        uint32_t x,
        uint32_t y,
        uint32_t width,
        uint32_t height,
        NLS::Render::EPixelDataFormat format,
        NLS::Render::EPixelDataType type,
        void* data)
    {
        DX12ReadbackContext context;
        return context.Execute(
            device,
            graphicsQueue,
            texture,
            x,
            y,
            width,
            height,
            format,
            type,
            data);
    }
#endif
}
