#include "Rendering/RHI/Backends/DX12/DX12Resource.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

#include "Assets/ArtifactLoadTelemetry.h"
#include <Debug/Logger.h>
#include "Rendering/RHI/Backends/DX12/DX12Command.h"
#include "Rendering/RHI/Backends/DX12/DX12DebugNameUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12FormatUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12QueueSynchronization.h"
#include "Rendering/RHI/Backends/DX12/DX12ReadbackUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12TextureUploadUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12TextureViewUtils.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Utils/UploadContext/UploadContext.h"
#include "Rendering/RHI/Utils/UploadContext/TextureUploadRegion.h"

#if defined(_WIN32)
#include <Windows.h>
#undef CreateSemaphore
#endif

namespace NLS::Render
{
#if defined(_WIN32)
	namespace
	{
			constexpr uint64_t kDX12InitialUploadFenceWaitTimeoutNanoseconds = 5'000'000'000ull;

			void RecordInitialUploadTelemetry(
				const NLS::Core::ArtifactLoadTelemetryStage stage,
				const std::chrono::steady_clock::time_point begin,
				const size_t byteCount)
			{
				if (!NLS::Core::IsArtifactLoadTelemetryEnabled())
					return;

				auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - begin);
				if (elapsed.count() == 0)
					elapsed = std::chrono::microseconds(1);
				NLS::Core::RecordArtifactLoadTelemetry({
					stage,
					elapsed,
					byteCount,
					{}
				});
			}

		enum class DX12DepthStencilViewAccess : uint8_t
		{
			ReadWrite,
			ReadOnlyDepthStencil
		};

		UINT64 AlignUp(UINT64 value, UINT64 alignment)
		{
			if (alignment == 0)
				return value;

			return (value + (alignment - 1u)) & ~(alignment - 1u);
		}

		std::wstring Utf8ToWideString(const std::string& value)
		{
			if (value.empty())
				return {};

			const int requiredChars = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
			if (requiredChars <= 1)
				return {};

			std::wstring wide(static_cast<size_t>(requiredChars), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, wide.data(), requiredChars);
			wide.resize(static_cast<size_t>(requiredChars - 1));
			return wide;
		}

		void SetDx12ObjectName(ID3D12Object* object, const std::string& debugName)
		{
			if (object == nullptr || debugName.empty())
				return;

			const std::wstring wideName = Utf8ToWideString(debugName);
			if (wideName.empty())
				return;

			object->SetName(wideName.c_str());
		}

		bool IsDepthStencilFormatWithStencil(const NLS::Render::TextureFormat format)
		{
			return format == NLS::Render::TextureFormat::Depth24Stencil8;
		}

		bool WaitForDX12FenceValue(
			ID3D12Fence* fence,
			UINT64 fenceValue,
			const std::string& context)
		{
			if (fence == nullptr || fenceValue == 0u)
			{
				NLS_LOG_ERROR(context + ": invalid fence wait request");
				return false;
			}
			const auto completedValue = fence->GetCompletedValue();
			if (completedValue == (std::numeric_limits<uint64_t>::max)())
			{
				NLS_LOG_ERROR(context + ": device lost while waiting for upload fence");
				return false;
			}
			if (completedValue >= fenceValue)
				return true;

			HANDLE fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
			if (fenceEvent == nullptr)
			{
				NLS_LOG_ERROR(context + ": failed to create fence event");
				return false;
			}

			const HRESULT setEventResult = fence->SetEventOnCompletion(fenceValue, fenceEvent);
			if (FAILED(setEventResult))
			{
				CloseHandle(fenceEvent);
				NLS_LOG_ERROR(
					context +
					": failed to set fence completion event hr=" +
					std::to_string(setEventResult) +
					" value=" +
					std::to_string(fenceValue));
				return false;
			}

			const DWORD waitTimeoutMs =
				NLS::Render::ConvertDX12WaitTimeoutNanosecondsToMilliseconds(
					kDX12InitialUploadFenceWaitTimeoutNanoseconds);
			const DWORD waitResult = WaitForSingleObject(fenceEvent, waitTimeoutMs);
			CloseHandle(fenceEvent);
			if (waitResult != WAIT_OBJECT_0)
			{
				NLS_LOG_ERROR(
					context +
					": timed out waiting for fence value=" +
					std::to_string(fenceValue) +
					" completed=" +
					std::to_string(fence->GetCompletedValue()));
				return false;
			}
			const auto completedAfterWait = fence->GetCompletedValue();
			return completedAfterWait != (std::numeric_limits<uint64_t>::max)() &&
				completedAfterWait >= fenceValue;
		}

		struct DX12InitialUploadQuarantinedSubmission
		{
			Microsoft::WRL::ComPtr<ID3D12Device> device;
			Microsoft::WRL::ComPtr<ID3D12Heap> heap;
			Microsoft::WRL::ComPtr<ID3D12Resource> targetResource;
			Microsoft::WRL::ComPtr<ID3D12Resource> uploadBuffer;
			Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
			Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
			Microsoft::WRL::ComPtr<ID3D12Fence> fence;
			HRESULT signalResult = S_OK;
			HRESULT deviceStatus = S_OK;
			std::string debugName;
		};

		std::mutex& DX12InitialUploadQuarantineMutex()
		{
			static auto* mutex = new std::mutex;
			return *mutex;
		}

		std::vector<DX12InitialUploadQuarantinedSubmission>& DX12InitialUploadQuarantine()
		{
			static auto* submissions = new std::vector<DX12InitialUploadQuarantinedSubmission>;
			return *submissions;
		}

			void QuarantineDX12InitialUploadSubmissionAfterExecute(
			ID3D12Device* device,
			ID3D12Resource* targetResource,
			const Microsoft::WRL::ComPtr<ID3D12Resource>& uploadBuffer,
			const Microsoft::WRL::ComPtr<ID3D12CommandAllocator>& commandAllocator,
			const Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>& commandList,
			const Microsoft::WRL::ComPtr<ID3D12Fence>& fence,
			HRESULT signalResult,
			const std::string& debugName,
			ID3D12Heap* heap = nullptr)
		{
			DX12InitialUploadQuarantinedSubmission submission;
			submission.device = device;
			submission.heap = heap;
			if (targetResource != nullptr)
			{
				targetResource->AddRef();
				submission.targetResource.Attach(targetResource);
			}

				submission.uploadBuffer = uploadBuffer;
			submission.commandAllocator = commandAllocator;
			submission.commandList = commandList;
			submission.fence = fence;
			submission.signalResult = signalResult;
			submission.deviceStatus = device != nullptr ? device->GetDeviceRemovedReason() : S_OK;
			const HRESULT deviceStatus = submission.deviceStatus;
			submission.debugName = debugName;

			std::lock_guard<std::mutex> lock(DX12InitialUploadQuarantineMutex());
			DX12InitialUploadQuarantine().push_back(std::move(submission));
			NLS::Render::MarkLocatedDriverUnsafeGpuWorkQuarantined(
				"DX12 initial upload queued GPU work without a reliable fence; quarantined submitted resources \"" +
				debugName +
				"\" hr=" +
				std::to_string(signalResult));
			if (FAILED(deviceStatus))
			{
				NLS::Render::MarkLocatedDriverDeviceLost(
					"DX12 initial upload detected device lost after ExecuteCommandLists; quarantined submitted resources \"" +
					debugName +
					"\" hr=" +
					std::to_string(deviceStatus));
			}
		}

		// A submitted initial-upload batch retains every backend object the GPU
		// still reads from. Keeping it queued lets the caller record the next
		// batch during the previous batch's fence interval instead of stalling
		// the main thread once per batch.
		struct DX12PendingInitialUpload final
		{
			Microsoft::WRL::ComPtr<ID3D12Device> device;
			Microsoft::WRL::ComPtr<ID3D12Heap> heap;
			Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
			Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
			std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> staging;
			std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> targets;
			Microsoft::WRL::ComPtr<ID3D12Fence> fence;
			size_t stagingBytes = 0u;
			std::string debugName;
		};

		struct DX12PendingDeviceUploads
		{
			std::mutex mutex;
			std::deque<DX12PendingInitialUpload> uploads;
			size_t stagingBytes = 0u;
			size_t failureCount = 0u;
		};

		struct DX12PendingUploadRegistry
		{
			std::mutex mutex;
			std::map<ID3D12Device*, std::shared_ptr<DX12PendingDeviceUploads>> devices;
		};

		DX12PendingUploadRegistry& PendingUploadRegistry()
		{
			// Normal device shutdown drains these owners before backend teardown.
			// Unconfirmed work must survive thread exit and process DLL detach.
			static auto* registry = new DX12PendingUploadRegistry;
			return *registry;
		}

		std::vector<std::shared_ptr<DX12PendingDeviceUploads>> FindPendingDeviceUploads(ID3D12Device* device)
		{
			auto& registry = PendingUploadRegistry();
			std::lock_guard lock(registry.mutex);
			std::vector<std::shared_ptr<DX12PendingDeviceUploads>> states;
			for (const auto& [key, state] : registry.devices)
			{
				if (device == nullptr || key == device)
					states.push_back(state);
			}
			return states;
		}

		void PrunePendingDeviceUploads()
		{
			auto& registry = PendingUploadRegistry();
			std::lock_guard lock(registry.mutex);
			for (auto it = registry.devices.begin(); it != registry.devices.end();)
			{
				const auto state = it->second;
				std::lock_guard stateLock(state->mutex);
				if (state->uploads.empty() && state->failureCount == 0u)
					it = registry.devices.erase(it);
				else
					++it;
			}
		}

		// Bound the staging memory a startup prewarm can keep alive. Exceeding
		// the window drains the oldest submission, which restores the old
		// synchronous behavior without losing the overlap for smaller batches.
		constexpr size_t kMaxPendingInitialUploadStagingBytes = 256u * 1024u * 1024u;

		bool WaitForPendingInitialUpload(DX12PendingInitialUpload pending)
		{
			const auto waitBegin = std::chrono::steady_clock::now();
			const bool completed = WaitForDX12FenceValue(
				pending.fence.Get(), 1u, pending.debugName);
			RecordInitialUploadTelemetry(
				NLS::Core::ArtifactLoadTelemetryStage::GpuUploadFenceWait,
				waitBegin,
				pending.stagingBytes);
			if (completed)
				return true;

			for (size_t index = 0u; index < pending.staging.size(); ++index)
			{
				QuarantineDX12InitialUploadSubmissionAfterExecute(
					pending.device.Get(),
					index < pending.targets.size() ? pending.targets[index].Get() : nullptr,
					pending.staging[index],
					pending.allocator,
					pending.commandList,
					pending.fence,
					S_OK,
					pending.debugName,
					pending.heap.Get());
			}
			return false;
		}

		void QueuePendingInitialUpload(DX12PendingInitialUpload pending)
		{
			std::shared_ptr<DX12PendingDeviceUploads> state;
			std::unique_lock<std::mutex> stateLock;
			{
				auto& registry = PendingUploadRegistry();
				std::lock_guard lock(registry.mutex);
				auto& entry = registry.devices[pending.device.Get()];
				if (entry == nullptr)
					entry = std::make_shared<DX12PendingDeviceUploads>();
				state = entry;
				stateLock = std::unique_lock(state->mutex);
			}
			state->stagingBytes += pending.stagingBytes;
			state->uploads.push_back(std::move(pending));

			while (!state->uploads.empty() &&
				state->stagingBytes > kMaxPendingInitialUploadStagingBytes)
			{
				auto oldest = std::move(state->uploads.front());
				state->uploads.pop_front();
				state->stagingBytes -= oldest.stagingBytes;
				if (!WaitForPendingInitialUpload(std::move(oldest)))
					++state->failureCount;
			}
		}

				struct DX12InitialBufferUploadBatch final
				{
					ID3D12Device* device = nullptr;
					ID3D12CommandQueue* queue = nullptr;
					Microsoft::WRL::ComPtr<ID3D12Heap> heap;
					UINT64 heapSize = 0u;
					UINT64 heapOffset = 0u;
				Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
				Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
				std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> staging;
				std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> targets;
				size_t stagingBytes = 0u;
                size_t stagingCapacity = 0u;
                bool failed = false;
                Microsoft::WRL::ComPtr<ID3D12Resource> mappedStaging;
                void* mappedBytes = nullptr;

                ~DX12InitialBufferUploadBatch()
                {
                    FinishWrites();
                }

                void FinishWrites()
                {
                    if (!mappedStaging)
                        return;
                    const D3D12_RANGE written{0u, stagingBytes};
                    mappedStaging->Unmap(0u, &written);
                    mappedStaging.Reset();
                    mappedBytes = nullptr;
                }

                Microsoft::WRL::ComPtr<ID3D12Resource> TakeCompletedStaging()
                {
                    for (const auto& state : FindPendingDeviceUploads(device))
                    {
                        std::unique_lock lock(state->mutex);
                        auto best = state->uploads.end();
                        for (auto it = state->uploads.begin(); it != state->uploads.end(); ++it)
                        {
                            // Only placed buffer batches have a heap and a single staging resource for all targets.
                            if (!it->heap || it->stagingBytes < stagingCapacity)
                                continue;
                            if (best != state->uploads.end() && it->stagingBytes >= best->stagingBytes)
                                continue;

                            // Each submission signals a fresh fence once. Device removal returns UINT64_MAX.
                            if (it->fence->GetCompletedValue() == 1u)
                                best = it;
                        }
                        if (best != state->uploads.end())
                        {
                            state->stagingBytes -= best->stagingBytes;
                            auto completed = std::move(*best);
                            state->uploads.erase(best);
                            lock.unlock();
                            // The same fence protects the staging bytes and the command allocator.
                            if (completed.allocator && completed.commandList && SUCCEEDED(completed.allocator->Reset()) && SUCCEEDED(completed.commandList->Reset(completed.allocator.Get(), nullptr)))
                            {
                                allocator = std::move(completed.allocator);
                                commandList = std::move(completed.commandList);
                            }
                            return std::move(completed.staging.front());
                        }
                    }
                    return {};
                }

                bool Record(ID3D12Resource* target, const Microsoft::WRL::ComPtr<ID3D12Resource>& upload,
                            const size_t uploadOffset, const NLS::Render::DX12InitialUploadRequest& request)
                {
						constexpr size_t kMaxBuffers = 256u;
					constexpr size_t kMaxStagingBytes = 32u * 1024u * 1024u;
					if (failed || target == nullptr || staging.size() >= kMaxBuffers ||
						request.dataSize > kMaxStagingBytes - stagingBytes)
					{
						failed = true;
						return false;
					}
					if (commandList == nullptr)
					{
						if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
							IID_PPV_ARGS(allocator.GetAddressOf()))) ||
							FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
								allocator.Get(), nullptr, IID_PPV_ARGS(commandList.GetAddressOf()))))
						{
							failed = true;
							return false;
						}
					}

						D3D12_RESOURCE_BARRIER barrier{};
						if (heap != nullptr)
						{
							barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
							barrier.Aliasing.pResourceAfter = target;
							commandList->ResourceBarrier(1u, &barrier);
						}
						barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
					barrier.Transition.pResource = target;
					barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
					barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
					barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
					commandList->ResourceBarrier(1u, &barrier);
                    commandList->CopyBufferRegion(target, request.destinationOffset, upload.Get(), uploadOffset, request.dataSize);
                    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
					barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
					commandList->ResourceBarrier(1u, &barrier);
					staging.push_back(upload);
					targets.emplace_back(target);
					stagingBytes += request.dataSize;
					return true;
				}
			};

			thread_local std::unique_ptr<DX12InitialBufferUploadBatch> g_initialBufferUploadBatch;

			struct DX12InitialTextureUploadBatch final
			{
				ID3D12Device* device = nullptr;
				ID3D12CommandQueue* queue = nullptr;
				Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
				Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
				std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> staging;
				std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> targets;
				size_t stagingBytes = 0u;
				bool failed = false;

				bool Record(
					ID3D12Resource* target,
					const Microsoft::WRL::ComPtr<ID3D12Resource>& upload,
					const std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT>& layouts,
					const size_t uploadBytes,
					const D3D12_RESOURCE_STATES beforeState,
					const D3D12_RESOURCE_STATES finalState)
				{
					constexpr size_t kMaxTextures = 16u;
					constexpr size_t kMaxStagingBytes = 128u * 1024u * 1024u;
					if (failed || target == nullptr || upload == nullptr || layouts.empty() ||
						staging.size() >= kMaxTextures || uploadBytes > kMaxStagingBytes - stagingBytes)
					{
						failed = true;
						return false;
					}
					if (commandList == nullptr &&
						(FAILED(device->CreateCommandAllocator(
							D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.GetAddressOf()))) ||
						FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
							allocator.Get(), nullptr, IID_PPV_ARGS(commandList.GetAddressOf())))))
					{
						failed = true;
						return false;
					}
					if (beforeState != D3D12_RESOURCE_STATE_COPY_DEST)
					{
						D3D12_RESOURCE_BARRIER barrier{};
						barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
						barrier.Transition.pResource = target;
						barrier.Transition.StateBefore = beforeState;
						barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
						barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
						commandList->ResourceBarrier(1u, &barrier);
					}
					for (UINT subresource = 0u; subresource < layouts.size(); ++subresource)
					{
						D3D12_TEXTURE_COPY_LOCATION source{};
						source.pResource = upload.Get();
						source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
						source.PlacedFootprint = layouts[subresource];
						D3D12_TEXTURE_COPY_LOCATION destination{};
						destination.pResource = target;
						destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
						destination.SubresourceIndex = subresource;
						commandList->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
					}
					if (finalState != D3D12_RESOURCE_STATE_COPY_DEST)
					{
						D3D12_RESOURCE_BARRIER barrier{};
						barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
						barrier.Transition.pResource = target;
						barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
						barrier.Transition.StateAfter = finalState;
						barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
						commandList->ResourceBarrier(1u, &barrier);
					}
					staging.push_back(upload);
					targets.emplace_back(target);
					stagingBytes += uploadBytes;
					return true;
				}
			};

			thread_local std::unique_ptr<DX12InitialTextureUploadBatch> g_initialTextureUploadBatch;

			NLS::Render::ResourceState ResolveUploadedTextureState(const NLS::Render::RHITextureDesc& desc)
		{
			using NLS::Render::ResourceState;
			using NLS::Render::TextureUsageFlags;

			if (NLS::Render::HasTextureUsage(desc.usage, TextureUsageFlags::Sampled))
				return ResourceState::ShaderRead;
			if (NLS::Render::HasTextureUsage(desc.usage, TextureUsageFlags::Storage))
				return ResourceState::ShaderWrite;
			if (NLS::Render::HasTextureUsage(desc.usage, TextureUsageFlags::ColorAttachment))
				return ResourceState::RenderTarget;
			if (NLS::Render::HasTextureUsage(desc.usage, TextureUsageFlags::DepthStencilAttachment))
				return ResourceState::DepthWrite;
			if (NLS::Render::HasTextureUsage(desc.usage, TextureUsageFlags::CopySrc))
				return ResourceState::CopySrc;
			if (NLS::Render::HasTextureUsage(desc.usage, TextureUsageFlags::CopyDst))
				return ResourceState::CopyDst;
			if (NLS::Render::HasTextureUsage(desc.usage, TextureUsageFlags::Present))
				return ResourceState::Present;
			return ResourceState::Unknown;
		}

		class DX12InitialUploadContext final
		{
		public:
			DX12InitialUploadContext(
				ID3D12Device* device,
				ID3D12CommandQueue* graphicsQueue,
				DX12InitialUploadCommandObjects* commandObjects)
				: m_device(device)
				, m_graphicsQueue(graphicsQueue)
				, m_commandObjects(commandObjects)
			{
			}

			bool UploadBuffer(
				ID3D12Resource* bufferResource,
				const NLS::Render::DX12InitialUploadRequest& uploadRequest,
				const std::string& debugName) const;

			bool UploadTexture(
				ID3D12Resource* textureResource,
				const NLS::Render::RHITextureDesc& desc,
				const NLS::Render::DX12InitialUploadRequest& uploadRequest,
				const std::string& debugName,
				NLS::Render::ResourceState beforeState,
				NLS::Render::ResourceState& outFinalState) const;

			bool UploadTextureRegion(
				ID3D12Resource* textureResource,
				const NativeDX12Texture& nativeTexture,
				const NLS::Render::RHITextureUpdateDesc& update,
				const std::string& debugName,
				NLS::Render::ResourceState& outFinalState) const;

		private:
			bool AcquireCommandObjects(
				Microsoft::WRL::ComPtr<ID3D12CommandAllocator>& commandAllocator,
				Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>& commandList,
				std::unique_lock<std::mutex>& commandObjectsLock) const;
			void DiscardReusableCommandObjects() const;

			ID3D12Device* m_device = nullptr;
			ID3D12CommandQueue* m_graphicsQueue = nullptr;
			DX12InitialUploadCommandObjects* m_commandObjects = nullptr;
		};

		bool DX12InitialUploadContext::AcquireCommandObjects(
				Microsoft::WRL::ComPtr<ID3D12CommandAllocator>& commandAllocator,
				Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>& commandList,
				std::unique_lock<std::mutex>& commandObjectsLock) const
			{
				if (m_device == nullptr)
					return false;

				if (m_commandObjects != nullptr)
				{
					commandObjectsLock = std::unique_lock<std::mutex>(m_commandObjects->mutex);
					if (m_commandObjects->allocator != nullptr && m_commandObjects->commandList != nullptr)
					{
						const HRESULT allocatorReset = m_commandObjects->allocator->Reset();
						const HRESULT listReset = SUCCEEDED(allocatorReset)
							? m_commandObjects->commandList->Reset(m_commandObjects->allocator.Get(), nullptr)
							: allocatorReset;
						if (SUCCEEDED(allocatorReset) && SUCCEEDED(listReset))
						{
							commandAllocator = m_commandObjects->allocator;
							commandList = m_commandObjects->commandList;
							return true;
						}
						m_commandObjects->commandList.Reset();
						m_commandObjects->allocator.Reset();
					}
				}

				HRESULT hr = m_device->CreateCommandAllocator(
					D3D12_COMMAND_LIST_TYPE_DIRECT,
					IID_PPV_ARGS(commandAllocator.GetAddressOf()));
				if (FAILED(hr))
					return false;
				hr = m_device->CreateCommandList(
					0,
					D3D12_COMMAND_LIST_TYPE_DIRECT,
					commandAllocator.Get(),
					nullptr,
					IID_PPV_ARGS(commandList.GetAddressOf()));
				if (FAILED(hr))
					return false;

				SetDx12ObjectName(commandAllocator.Get(), "DX12InitialUploadAllocator");
				SetDx12ObjectName(commandList.Get(), "DX12InitialUploadCommandList");
				if (m_commandObjects != nullptr)
				{
					m_commandObjects->allocator = commandAllocator;
					m_commandObjects->commandList = commandList;
				}
				return true;
			}

	bool DX12InitialUploadContext::UploadTextureRegion(
		ID3D12Resource* textureResource,
		const NativeDX12Texture& nativeTexture,
		const NLS::Render::RHITextureUpdateDesc& update,
		const std::string& debugName,
		NLS::Render::ResourceState& outFinalState) const
	{
		const auto& textureDesc = nativeTexture.GetDesc();
		if (m_device == nullptr ||
			m_graphicsQueue == nullptr ||
			textureResource == nullptr ||
			update.data == nullptr ||
			update.dataSize == 0u ||
			update.extent.width == 0u ||
            update.extent.height == 0u)
		{
			return false;
		}

        NLS::Render::TextureUploadRegionLayout layout;
        std::string layoutError;
        if (!NLS::Render::ValidateTextureUploadRegion(textureDesc, update.mipLevel,
            update.arrayLayer, {static_cast<int32_t>(update.x), static_cast<int32_t>(update.y),
                static_cast<int32_t>(update.z)}, update.extent,
            update.rowPitch, update.slicePitch, update.dataSize, layout, layoutError))
			return false;
        const size_t sourceRowPitch = layout.rowPitch;
        const size_t sourceSlicePitch = layout.slicePitch;

		const UINT nativeRowPitch = static_cast<UINT>(AlignUp(
			sourceRowPitch,
			D3D12_TEXTURE_DATA_PITCH_ALIGNMENT));
        const UINT64 nativeSlicePitch = AlignUp(static_cast<UINT64>(nativeRowPitch) * layout.rows,
            D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        const UINT64 uploadBufferSize = nativeSlicePitch * update.extent.depth;
		D3D12_HEAP_PROPERTIES uploadHeapProperties{};
		uploadHeapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
		uploadHeapProperties.CreationNodeMask = 1;
		uploadHeapProperties.VisibleNodeMask = 1;
		D3D12_RESOURCE_DESC uploadBufferDesc{};
		uploadBufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		uploadBufferDesc.Width = uploadBufferSize;
		uploadBufferDesc.Height = 1;
		uploadBufferDesc.DepthOrArraySize = 1;
		uploadBufferDesc.MipLevels = 1;
		uploadBufferDesc.Format = DXGI_FORMAT_UNKNOWN;
		uploadBufferDesc.SampleDesc.Count = 1;
		uploadBufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

		Microsoft::WRL::ComPtr<ID3D12Resource> uploadBuffer;
		HRESULT hr = m_device->CreateCommittedResource(
			&uploadHeapProperties,
			D3D12_HEAP_FLAG_NONE,
			&uploadBufferDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(&uploadBuffer));
		if (FAILED(hr))
			return false;
		SetDx12ObjectName(uploadBuffer.Get(), debugName + "RegionUploadBuffer");

		uint8_t* uploadBase = nullptr;
		D3D12_RANGE readRange{};
		hr = uploadBuffer->Map(0, &readRange, reinterpret_cast<void**>(&uploadBase));
		if (FAILED(hr) || uploadBase == nullptr)
			return false;
		const auto* sourceBytes = static_cast<const uint8_t*>(update.data);
        for (uint32_t z = 0u; z < update.extent.depth; ++z)
        for (uint32_t row = 0u; row < layout.rows; ++row)
		{
			std::memcpy(
                uploadBase + z * nativeSlicePitch + static_cast<size_t>(row) * nativeRowPitch,
                sourceBytes + z * sourceSlicePitch + static_cast<size_t>(row) * sourceRowPitch,
                layout.rowBytes);
		}
		uploadBuffer->Unmap(0, nullptr);

		Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
		std::unique_lock<std::mutex> commandObjectsLock;
		if (!AcquireCommandObjects(commandAllocator, commandList, commandObjectsLock))
			return false;

		const auto beforeState = nativeTexture.GetState();
		const auto beforeDxState = beforeState == NLS::Render::ResourceState::Unknown
			? D3D12_RESOURCE_STATE_COMMON
			: NativeDX12CommandBuffer::ToD3D12ResourceState(beforeState);
		if (beforeDxState != D3D12_RESOURCE_STATE_COPY_DEST)
		{
			D3D12_RESOURCE_BARRIER barrier{};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = textureResource;
			barrier.Transition.StateBefore = beforeDxState;
			barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			commandList->ResourceBarrier(1u, &barrier);
		}

		D3D12_TEXTURE_COPY_LOCATION sourceLocation{};
		sourceLocation.pResource = uploadBuffer.Get();
		sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		sourceLocation.PlacedFootprint.Offset = 0u;
		sourceLocation.PlacedFootprint.Footprint.Format =
			NLS::Render::ToDXGIFormat(textureDesc.format);
        const auto physical = NLS::Render::GetDX12TextureCopyFootprintExtent(textureDesc.format, update.extent);
        sourceLocation.PlacedFootprint.Footprint.Width = physical.width;
        sourceLocation.PlacedFootprint.Footprint.Height = physical.height;
        sourceLocation.PlacedFootprint.Footprint.Depth = 1u;
		sourceLocation.PlacedFootprint.Footprint.RowPitch = nativeRowPitch;
		D3D12_TEXTURE_COPY_LOCATION destinationLocation{};
		destinationLocation.pResource = textureResource;
		destinationLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        destinationLocation.SubresourceIndex = update.arrayLayer * textureDesc.mipLevels + update.mipLevel;
        for (uint32_t z = 0; z < update.extent.depth; ++z)
        {
            sourceLocation.PlacedFootprint.Offset = z * nativeSlicePitch;
            commandList->CopyTextureRegion(
                &destinationLocation,
                update.x,
                update.y,
                update.z + z,
                &sourceLocation,
                nullptr);
        }

		outFinalState = textureDesc.usage != NLS::Render::TextureUsageFlags::None
			? ResolveUploadedTextureState(textureDesc)
			: beforeState;
		const auto finalDxState = outFinalState == NLS::Render::ResourceState::Unknown
			? D3D12_RESOURCE_STATE_COMMON
			: NativeDX12CommandBuffer::ToD3D12ResourceState(outFinalState);
		if (finalDxState != D3D12_RESOURCE_STATE_COPY_DEST)
		{
			D3D12_RESOURCE_BARRIER barrier{};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = textureResource;
			barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
			barrier.Transition.StateAfter = finalDxState;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			commandList->ResourceBarrier(1u, &barrier);
		}
		if (FAILED(commandList->Close()))
		{
			DiscardReusableCommandObjects();
			return false;
		}

		Microsoft::WRL::ComPtr<ID3D12Fence> fence;
		if (FAILED(m_device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
			return false;
			ID3D12CommandList* commandLists[] = { commandList.Get() };
			const auto submission = NLS::Render::SubmitDX12CommandLists(
				m_graphicsQueue, commandLists, fence.Get(), 1u, "UploadTextureRegion " + debugName);
			if (!submission.Succeeded())
			{
				if (submission.operation.mayHaveQueuedGpuWork)
				{
					QuarantineDX12InitialUploadSubmissionAfterExecute(
						m_device, textureResource, uploadBuffer, commandAllocator,
						commandList, fence, submission.nativeStatus, debugName);
				}
				DiscardReusableCommandObjects();
				NLS_LOG_ERROR(submission.operation.message);
				return false;
		}
			if (!WaitForDX12FenceValue(fence.Get(), 1u, "UploadTextureRegion \"" + debugName + "\""))
			{
				QuarantineDX12InitialUploadSubmissionAfterExecute(
					m_device, textureResource, uploadBuffer, commandAllocator, commandList,
					fence, S_OK, debugName);
				DiscardReusableCommandObjects();
				return false;
			}
			return true;
	}

		void DX12InitialUploadContext::DiscardReusableCommandObjects() const
			{
				if (m_commandObjects == nullptr)
					return;
				m_commandObjects->commandList.Reset();
				m_commandObjects->allocator.Reset();
			}

	bool HasBufferUsageFlag(
		const NLS::Render::BufferUsageFlags usage,
		const NLS::Render::BufferUsageFlags flag)
	{
		return (static_cast<uint32_t>(usage) & static_cast<uint32_t>(flag)) != 0u;
	}

	bool IsValidUploadHeapBufferUsage(const NLS::Render::BufferUsageFlags usage)
	{
		constexpr auto allowed =
			static_cast<uint32_t>(NLS::Render::BufferUsageFlags::CopySrc) |
			static_cast<uint32_t>(NLS::Render::BufferUsageFlags::Vertex) |
			static_cast<uint32_t>(NLS::Render::BufferUsageFlags::Index) |
				static_cast<uint32_t>(NLS::Render::BufferUsageFlags::Indirect) |
			static_cast<uint32_t>(NLS::Render::BufferUsageFlags::Uniform) |
			static_cast<uint32_t>(NLS::Render::BufferUsageFlags::ShaderRead);
		const auto bits = static_cast<uint32_t>(usage);
		return bits != 0u && (bits & ~allowed) == 0u;
	}

	bool IsValidReadbackHeapBufferUsage(const NLS::Render::BufferUsageFlags usage)
	{
		return usage == NLS::Render::BufferUsageFlags::CopyDst;
	}

		class DX12UploadBackend final : public NLS::Render::UploadBackend
		{
		public:
            uint32_t TextureRowAlignment() const override { return D3D12_TEXTURE_DATA_PITCH_ALIGNMENT; }
            uint32_t TextureSliceAlignment() const override { return D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT; }
			explicit DX12UploadBackend(ID3D12Device* device)
				: m_device(device)
			{
			}

			std::shared_ptr<NLS::Render::RHIBuffer> CreateStagingBuffer(
				const void* data,
				size_t size,
				std::string debugName) override
			{
				if (m_device == nullptr || data == nullptr || size == 0u)
					return nullptr;

				NLS::Render::RHIBufferDesc desc;
				desc.size = size;
				desc.usage = NLS::Render::BufferUsageFlags::CopySrc;
				desc.memoryUsage = NLS::Render::MemoryUsage::CPUToGPU;
				desc.debugName = debugName.empty() ? "DX12UploadStagingBuffer" : std::move(debugName);

				NLS::Render::RHIBufferUploadDesc uploadDesc;
				uploadDesc.data = data;
				uploadDesc.dataSize = size;
				uploadDesc.destinationOffset = 0u;
				uploadDesc.debugName = desc.debugName;
                auto buffer = std::make_shared<NativeDX12Buffer>(
                    m_device,
                    nullptr,
                    nullptr,
                    desc,
                    uploadDesc);
                return buffer->GetNativeBufferHandle().IsValid() ? buffer : nullptr;
            }

		private:
			ID3D12Device* m_device = nullptr;
		};

		bool DX12InitialUploadContext::UploadTexture(
			ID3D12Resource* textureResource,
			const NLS::Render::RHITextureDesc& desc,
			const NLS::Render::DX12InitialUploadRequest& uploadRequest,
			const std::string& debugName,
			const NLS::Render::ResourceState beforeState,
			NLS::Render::ResourceState& outFinalState) const
		{
			if (m_device == nullptr ||
				m_graphicsQueue == nullptr ||
				textureResource == nullptr ||
				uploadRequest.resourceKind != NLS::Render::DX12InitialUploadResourceKind::Texture ||
				(uploadRequest.data == nullptr && uploadRequest.textureSubresources.empty()))
			{
				return false;
			}

			const auto beforeDxState = NativeDX12CommandBuffer::ToD3D12ResourceState(beforeState);
			const auto& uploadPlan = uploadRequest.texturePlan;
			if (uploadPlan.subresources.empty() || uploadPlan.totalBytes == 0)
			{
				NLS_LOG_ERROR("UploadInitialTextureData: no upload plan for texture \"" + debugName + "\"");
				return false;
			}

			const UINT subresourceCount = static_cast<UINT>(uploadPlan.subresources.size());
			if (!uploadRequest.textureSubresources.empty() &&
				uploadRequest.textureSubresources.size() != uploadPlan.subresources.size())
			{
				NLS_LOG_ERROR("UploadInitialTextureData: texture subresource span count does not match upload plan for texture \"" + debugName + "\"");
				return false;
			}

			const auto prepareBegin = std::chrono::steady_clock::now();
			std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts(subresourceCount);
			std::vector<UINT> rowCounts(subresourceCount);
			std::vector<UINT64> rowSizes(subresourceCount);
			UINT64 uploadBufferSize = 0;

			const D3D12_RESOURCE_DESC textureDesc = textureResource->GetDesc();
			m_device->GetCopyableFootprints(
				&textureDesc,
				0,
				subresourceCount,
				0,
				layouts.data(),
				rowCounts.data(),
				rowSizes.data(),
				&uploadBufferSize);

			if (uploadBufferSize == 0)
			{
				NLS_LOG_ERROR("UploadInitialTextureData: GetCopyableFootprints returned zero upload size for texture \"" + debugName + "\"");
				return false;
			}

			D3D12_HEAP_PROPERTIES uploadHeapProperties{};
			uploadHeapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
			uploadHeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
			uploadHeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
			uploadHeapProperties.CreationNodeMask = 1;
			uploadHeapProperties.VisibleNodeMask = 1;

			D3D12_RESOURCE_DESC uploadBufferDesc{};
			uploadBufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			uploadBufferDesc.Width = uploadBufferSize;
			uploadBufferDesc.Height = 1;
			uploadBufferDesc.DepthOrArraySize = 1;
			uploadBufferDesc.MipLevels = 1;
			uploadBufferDesc.Format = DXGI_FORMAT_UNKNOWN;
			uploadBufferDesc.SampleDesc.Count = 1;
			uploadBufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			uploadBufferDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

			Microsoft::WRL::ComPtr<ID3D12Resource> uploadBuffer;
			HRESULT hr = m_device->CreateCommittedResource(
				&uploadHeapProperties,
				D3D12_HEAP_FLAG_NONE,
				&uploadBufferDesc,
				D3D12_RESOURCE_STATE_GENERIC_READ,
				nullptr,
				IID_PPV_ARGS(&uploadBuffer));
			if (FAILED(hr))
			{
				NLS_LOG_ERROR("UploadInitialTextureData: failed to create upload buffer for texture \"" + debugName + "\" hr=" + std::to_string(hr));
				return false;
			}

			SetDx12ObjectName(uploadBuffer.Get(), debugName + "UploadBuffer");
			RecordInitialUploadTelemetry(
				NLS::Core::ArtifactLoadTelemetryStage::GpuUploadPrepare,
				prepareBegin,
				static_cast<size_t>(uploadBufferSize));

			const auto cpuCopyBegin = std::chrono::steady_clock::now();
			auto* uploadBase = static_cast<uint8_t*>(nullptr);
			D3D12_RANGE readRange{};
			hr = uploadBuffer->Map(0, &readRange, reinterpret_cast<void**>(&uploadBase));
			if (FAILED(hr) || uploadBase == nullptr)
			{
				NLS_LOG_ERROR("UploadInitialTextureData: failed to map upload buffer for texture \"" + debugName + "\" hr=" + std::to_string(hr));
				return false;
			}

			const auto* sourceBytes = static_cast<const uint8_t*>(uploadRequest.data);
			for (UINT subresourceIndex = 0; subresourceIndex < subresourceCount; ++subresourceIndex)
			{
				const auto& subresource = uploadPlan.subresources[subresourceIndex];
				const auto& layout = layouts[subresourceIndex];
				const size_t dstRowPitch = static_cast<size_t>(layout.Footprint.RowPitch);
				const size_t rowByteCount = static_cast<size_t>(rowSizes[subresourceIndex]);
				const uint32_t depthSlices = (std::max)(subresource.depth, 1u);
				const uint32_t rowsPerDepthSlice = (std::max)(rowCounts[subresourceIndex], 1u);
				const size_t srcDepthSlicePitch = subresource.slicePitch / depthSlices;
				const size_t dstSlicePitch = dstRowPitch * static_cast<size_t>(rowsPerDepthSlice);
				const uint8_t* srcSubresource = nullptr;
				size_t srcSubresourceSize = 0u;
				if (!uploadRequest.textureSubresources.empty())
				{
					const auto& sourceSpan = uploadRequest.textureSubresources[subresourceIndex];
					srcSubresource = static_cast<const uint8_t*>(sourceSpan.data);
					srcSubresourceSize = sourceSpan.dataSize;
				}
				else if (sourceBytes != nullptr && subresource.dataOffset <= uploadRequest.dataSize)
				{
					srcSubresource = sourceBytes + subresource.dataOffset;
					srcSubresourceSize = uploadRequest.dataSize - subresource.dataOffset;
				}
				if (srcSubresource == nullptr || srcSubresourceSize < subresource.slicePitch)
				{
					uploadBuffer->Unmap(0, nullptr);
					NLS_LOG_ERROR("UploadInitialTextureData: texture subresource data is smaller than required for texture \"" + debugName + "\"");
					return false;
				}
				auto* dstSubresource = uploadBase + static_cast<size_t>(layout.Offset);

				for (uint32_t depthSlice = 0; depthSlice < depthSlices; ++depthSlice)
				{
					const auto* srcSlice = srcSubresource + static_cast<size_t>(depthSlice) * srcDepthSlicePitch;
					auto* dstSlice = dstSubresource + static_cast<size_t>(depthSlice) * dstSlicePitch;
					for (UINT row = 0; row < rowsPerDepthSlice; ++row)
					{
						const auto rowCopyResult = NLS::Render::CopyDX12TextureUploadRow(
							desc.format,
							srcSlice + static_cast<size_t>(row) * subresource.rowPitch,
							subresource.rowPitch,
							dstSlice + static_cast<size_t>(row) * dstRowPitch,
							rowByteCount,
							subresource.width);
						if (!rowCopyResult.succeeded)
						{
							uploadBuffer->Unmap(0, nullptr);
							NLS_LOG_ERROR("UploadInitialTextureData: failed to copy upload row for texture \"" + debugName + "\"");
							return false;
						}
					}
				}
			}

				uploadBuffer->Unmap(0, nullptr);
				RecordInitialUploadTelemetry(
					NLS::Core::ArtifactLoadTelemetryStage::GpuUploadCpuCopy,
					cpuCopyBegin,
					static_cast<size_t>(uploadBufferSize));
				if (g_initialTextureUploadBatch != nullptr &&
					g_initialTextureUploadBatch->device == m_device &&
					g_initialTextureUploadBatch->queue == m_graphicsQueue)
				{
					outFinalState = ResolveUploadedTextureState(desc);
					const D3D12_RESOURCE_STATES finalState =
						outFinalState == NLS::Render::ResourceState::Unknown
						? D3D12_RESOURCE_STATE_COMMON
						: NativeDX12CommandBuffer::ToD3D12ResourceState(outFinalState);
					return g_initialTextureUploadBatch->Record(
						textureResource, uploadBuffer, layouts,
						static_cast<size_t>(uploadBufferSize), beforeDxState, finalState);
				}

					const auto commandSetupBegin = std::chrono::steady_clock::now();
				Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
				Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
				std::unique_lock<std::mutex> commandObjectsLock;
				if (!AcquireCommandObjects(commandAllocator, commandList, commandObjectsLock))
				{
					NLS_LOG_ERROR("UploadInitialTextureData: failed to acquire command objects for texture \"" + debugName + "\"");
					return false;
				}

			if (beforeDxState != D3D12_RESOURCE_STATE_COPY_DEST)
			{
				D3D12_RESOURCE_BARRIER barrier{};
				barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
				barrier.Transition.pResource = textureResource;
				barrier.Transition.StateBefore = beforeDxState;
				barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
				barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
				commandList->ResourceBarrier(1u, &barrier);
			}
			for (UINT subresourceIndex = 0; subresourceIndex < subresourceCount; ++subresourceIndex)
			{
				D3D12_TEXTURE_COPY_LOCATION srcLocation{};
				srcLocation.pResource = uploadBuffer.Get();
				srcLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
				srcLocation.PlacedFootprint = layouts[subresourceIndex];

				D3D12_TEXTURE_COPY_LOCATION dstLocation{};
				dstLocation.pResource = textureResource;
				dstLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
				dstLocation.SubresourceIndex = subresourceIndex;

				commandList->CopyTextureRegion(&dstLocation, 0, 0, 0, &srcLocation, nullptr);
			}

			outFinalState = ResolveUploadedTextureState(desc);
			const D3D12_RESOURCE_STATES finalDxState =
				outFinalState == NLS::Render::ResourceState::Unknown
				? D3D12_RESOURCE_STATE_COMMON
				: NativeDX12CommandBuffer::ToD3D12ResourceState(outFinalState);

			if (finalDxState != D3D12_RESOURCE_STATE_COPY_DEST)
			{
				D3D12_RESOURCE_BARRIER barrier{};
				barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
				barrier.Transition.pResource = textureResource;
				barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
				barrier.Transition.StateAfter = finalDxState;
				barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
				commandList->ResourceBarrier(1, &barrier);
			}

			hr = commandList->Close();
				if (FAILED(hr))
				{
					DiscardReusableCommandObjects();
					NLS_LOG_ERROR("UploadInitialTextureData: failed to close command list for texture \"" + debugName + "\" hr=" + std::to_string(hr));
				return false;
			}

			Microsoft::WRL::ComPtr<ID3D12Fence> fence;
			hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
					if (FAILED(hr))
					{
				NLS_LOG_ERROR("UploadInitialTextureData: failed to create fence for texture \"" + debugName + "\" hr=" + std::to_string(hr));
				return false;
			}
			SetDx12ObjectName(fence.Get(), debugName + "UploadFence");
			const UINT64 fenceValue = 1u;
			RecordInitialUploadTelemetry(
				NLS::Core::ArtifactLoadTelemetryStage::GpuUploadCommandSetup,
				commandSetupBegin,
				static_cast<size_t>(uploadBufferSize));

			const auto submitBegin = std::chrono::steady_clock::now();
			{
				ID3D12CommandList* commandLists[] = { commandList.Get() };
				const auto submission = NLS::Render::SubmitDX12CommandLists(
					m_graphicsQueue, commandLists, fence.Get(), fenceValue, "UploadInitialTextureData " + debugName);
				hr = submission.nativeStatus;
				if (!submission.Succeeded())
				{
					DiscardReusableCommandObjects();
					NLS_LOG_ERROR(submission.operation.message);
					if (!submission.operation.mayHaveQueuedGpuWork)
						return false;
					QuarantineDX12InitialUploadSubmissionAfterExecute(
						m_device,
						textureResource,
						uploadBuffer,
						commandAllocator,
						commandList,
						fence,
						hr,
						debugName);
					const HRESULT deviceStatus = m_device->GetDeviceRemovedReason();
					NLS_LOG_ERROR(
						"UploadInitialTextureData: failed to signal fence for texture \"" +
						debugName +
						"\" after ExecuteCommandLists; quarantined submitted upload resources hr=" +
						std::to_string(hr) +
						" deviceStatus=" +
						std::to_string(deviceStatus));
					return false;
				}
			}
			RecordInitialUploadTelemetry(
				NLS::Core::ArtifactLoadTelemetryStage::GpuUploadSubmit,
				submitBegin,
				static_cast<size_t>(uploadBufferSize));

			const auto fenceWaitBegin = std::chrono::steady_clock::now();
				if (!WaitForDX12FenceValue(
				fence.Get(),
				fenceValue,
				"UploadInitialTextureData \"" + debugName + "\""))
			{
				QuarantineDX12InitialUploadSubmissionAfterExecute(
					m_device,
					textureResource,
					uploadBuffer,
					commandAllocator,
					commandList,
					fence,
						S_OK,
						debugName);
					DiscardReusableCommandObjects();
				NLS_LOG_ERROR(
					"UploadInitialTextureData: failed to wait for upload fence for texture \"" +
					debugName +
					"\" after ExecuteCommandLists; quarantined submitted upload resources");
				return false;
			}
			RecordInitialUploadTelemetry(
				NLS::Core::ArtifactLoadTelemetryStage::GpuUploadFenceWait,
				fenceWaitBegin,
				static_cast<size_t>(uploadBufferSize));
			return true;
		}

		bool DX12InitialUploadContext::UploadBuffer(
			ID3D12Resource* bufferResource,
			const NLS::Render::DX12InitialUploadRequest& uploadRequest,
			const std::string& debugName) const
		{
			if (m_device == nullptr ||
				m_graphicsQueue == nullptr ||
				bufferResource == nullptr ||
				uploadRequest.resourceKind != NLS::Render::DX12InitialUploadResourceKind::Buffer ||
				uploadRequest.data == nullptr ||
				uploadRequest.dataSize == 0u)
			{
				return false;
			}
            const auto prepareBegin = std::chrono::steady_clock::now();
            auto* batch = g_initialBufferUploadBatch.get();
            if (batch != nullptr && (batch->device != m_device || batch->queue != m_graphicsQueue))
                batch = nullptr;

            const bool sharedStaging = batch != nullptr && batch->stagingCapacity != 0u;
            const size_t uploadOffset = sharedStaging ? batch->stagingBytes : 0u;
            if (sharedStaging && uploadRequest.dataSize > batch->stagingCapacity - uploadOffset)
            {
                batch->failed = true;
                return false;
            }

            Microsoft::WRL::ComPtr<ID3D12Resource> uploadBuffer;
            if (sharedStaging)
            {
                // Keep a reference per target so a failed submission can quarantine each pair.
                uploadBuffer = batch->staging.empty() ? batch->TakeCompletedStaging() : batch->staging.front();
            }
            if (!uploadBuffer)
            {
                D3D12_HEAP_PROPERTIES uploadHeapProps{};
                uploadHeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
                uploadHeapProps.CreationNodeMask = 1;
                uploadHeapProps.VisibleNodeMask = 1;

                D3D12_RESOURCE_DESC uploadDesc{};
                uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                uploadDesc.Width = sharedStaging ? batch->stagingCapacity : uploadRequest.dataSize;
                uploadDesc.Height = 1;
                uploadDesc.DepthOrArraySize = 1;
                uploadDesc.MipLevels = 1;
                uploadDesc.Format = DXGI_FORMAT_UNKNOWN;
                uploadDesc.SampleDesc.Count = 1;
                uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                uploadDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

                const HRESULT uploadCreateResult = m_device->CreateCommittedResource(
                    &uploadHeapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &uploadDesc,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    IID_PPV_ARGS(uploadBuffer.GetAddressOf()));
                if (FAILED(uploadCreateResult))
                {
                    NLS_LOG_ERROR("UploadInitialBufferData: failed to create upload buffer for \"" + debugName + "\" hr=" + std::to_string(uploadCreateResult));
                    return false;
                }

                SetDx12ObjectName(uploadBuffer.Get(), debugName + "UploadBuffer");
            }
            RecordInitialUploadTelemetry(
                NLS::Core::ArtifactLoadTelemetryStage::GpuUploadPrepare,
                prepareBegin,
                uploadRequest.dataSize);

            const auto cpuCopyBegin = std::chrono::steady_clock::now();
            void* mappedData = sharedStaging ? batch->mappedBytes : nullptr;
            if (!mappedData)
            {
                const D3D12_RANGE readRange{};
                const HRESULT mapResult = uploadBuffer->Map(0, &readRange, &mappedData);
                if (FAILED(mapResult) || mappedData == nullptr)
                {
                    if (batch)
                        batch->failed = true;
                    NLS_LOG_ERROR("UploadInitialBufferData: failed to map upload buffer for \"" + debugName + "\" hr=" + std::to_string(mapResult));
                    return false;
                }
                if (sharedStaging)
                {
                    batch->mappedBytes = mappedData;
                    batch->mappedStaging = uploadBuffer;
                }
            }
            std::memcpy(static_cast<uint8_t*>(mappedData) + uploadOffset, uploadRequest.data, uploadRequest.dataSize);
            if (!sharedStaging)
            {
                const D3D12_RANGE writeRange{0u, uploadRequest.dataSize};
                uploadBuffer->Unmap(0, &writeRange);
            }
            RecordInitialUploadTelemetry(
                NLS::Core::ArtifactLoadTelemetryStage::GpuUploadCpuCopy,
                cpuCopyBegin,
                uploadRequest.dataSize);
            if (batch != nullptr)
                return batch->Record(bufferResource, uploadBuffer, uploadOffset, uploadRequest);

            const auto commandSetupBegin = std::chrono::steady_clock::now();
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
            std::unique_lock<std::mutex> commandObjectsLock;
            if (!AcquireCommandObjects(commandAllocator, commandList, commandObjectsLock))
            {
                NLS_LOG_ERROR("UploadInitialBufferData: failed to acquire upload command objects for \"" + debugName + "\"");
                return false;
				}

			D3D12_RESOURCE_BARRIER toCopyDestBarrier{};
			toCopyDestBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			toCopyDestBarrier.Transition.pResource = bufferResource;
			toCopyDestBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
			toCopyDestBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
			toCopyDestBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			commandList->ResourceBarrier(1, &toCopyDestBarrier);

			commandList->CopyBufferRegion(
				bufferResource,
				uploadRequest.destinationOffset,
				uploadBuffer.Get(),
				0,
				uploadRequest.dataSize);

			D3D12_RESOURCE_BARRIER toCommonBarrier{};
			toCommonBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			toCommonBarrier.Transition.pResource = bufferResource;
			toCommonBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
			toCommonBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
			toCommonBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			commandList->ResourceBarrier(1, &toCommonBarrier);

			const HRESULT closeResult = commandList->Close();
				if (FAILED(closeResult))
				{
					DiscardReusableCommandObjects();
					NLS_LOG_ERROR("UploadInitialBufferData: failed to close upload command list for \"" + debugName + "\" hr=" + std::to_string(closeResult));
				return false;
			}

			Microsoft::WRL::ComPtr<ID3D12Fence> fence;
			const HRESULT fenceResult = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf()));
			if (FAILED(fenceResult))
			{
				NLS_LOG_ERROR("UploadInitialBufferData: failed to create upload fence for \"" + debugName + "\" hr=" + std::to_string(fenceResult));
				return false;
			}
			SetDx12ObjectName(fence.Get(), debugName + "UploadFence");
			const UINT64 fenceValue = 1u;
			RecordInitialUploadTelemetry(
				NLS::Core::ArtifactLoadTelemetryStage::GpuUploadCommandSetup,
				commandSetupBegin,
				uploadRequest.dataSize);

			const auto submitBegin = std::chrono::steady_clock::now();
			{
				ID3D12CommandList* commandLists[] = { commandList.Get() };
				const auto submission = NLS::Render::SubmitDX12CommandLists(
					m_graphicsQueue, commandLists, fence.Get(), fenceValue, "UploadInitialBufferData " + debugName);
				const HRESULT signalResult = submission.nativeStatus;
				if (!submission.Succeeded())
				{
					DiscardReusableCommandObjects();
					NLS_LOG_ERROR(submission.operation.message);
					if (!submission.operation.mayHaveQueuedGpuWork)
						return false;
					QuarantineDX12InitialUploadSubmissionAfterExecute(
						m_device,
						bufferResource,
						uploadBuffer,
						commandAllocator,
						commandList,
						fence,
						signalResult,
						debugName);
					const HRESULT deviceStatus = m_device->GetDeviceRemovedReason();
					NLS_LOG_ERROR(
						"UploadInitialBufferData: failed to signal upload fence for \"" +
						debugName +
						"\" after ExecuteCommandLists; quarantined submitted upload resources hr=" +
						std::to_string(signalResult) +
						" deviceStatus=" +
						std::to_string(deviceStatus));
					return false;
				}
			}
			RecordInitialUploadTelemetry(
				NLS::Core::ArtifactLoadTelemetryStage::GpuUploadSubmit,
				submitBegin,
				uploadRequest.dataSize);

			const auto fenceWaitBegin = std::chrono::steady_clock::now();
			if (!WaitForDX12FenceValue(
				fence.Get(),
				fenceValue,
				"UploadInitialBufferData \"" + debugName + "\""))
			{
				QuarantineDX12InitialUploadSubmissionAfterExecute(
					m_device,
					bufferResource,
					uploadBuffer,
					commandAllocator,
					commandList,
					fence,
						S_OK,
						debugName);
					DiscardReusableCommandObjects();
				NLS_LOG_ERROR(
					"UploadInitialBufferData: failed to wait for upload fence for \"" +
					debugName +
					"\" after ExecuteCommandLists; quarantined submitted upload resources");
				return false;
			}
			RecordInitialUploadTelemetry(
				NLS::Core::ArtifactLoadTelemetryStage::GpuUploadFenceWait,
				fenceWaitBegin,
				uploadRequest.dataSize);
			return true;
		}
		}
#endif

#if defined(_WIN32)
		bool BeginDX12InitialBufferUploadBatch(
			ID3D12Device* device, ID3D12CommandQueue* queue, const std::vector<uint64_t>& bufferSizes,
			DX12InitialUploadCommandObjects* commandObjects)
		{
			constexpr UINT64 kMaxStagingBytes = 32u * 1024u * 1024u;
				if (device == nullptr || queue == nullptr || g_initialBufferUploadBatch != nullptr ||
						bufferSizes.size() > 256u)
				return false;
			auto batch = std::make_unique<DX12InitialBufferUploadBatch>();
			batch->device = device;
			batch->queue = queue;
			if (!bufferSizes.empty())
			{
				UINT64 uploadBytes = 0u;
				for (const auto size : bufferSizes)
				{
					if (size == 0u || size > kMaxStagingBytes - uploadBytes)
						return false;
					uploadBytes += size;
					batch->heapSize += AlignUp(size, D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
				}
                batch->stagingCapacity = static_cast<size_t>(uploadBytes);
                batch->staging.reserve(bufferSizes.size());
                batch->targets.reserve(bufferSizes.size());
                auto createHeap = [&](const UINT64 size, Microsoft::WRL::ComPtr<ID3D12Heap>& heap)
				{
					D3D12_HEAP_DESC desc{};
					desc.SizeInBytes = size;
					desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
					desc.Properties.CreationNodeMask = 1u;
					desc.Properties.VisibleNodeMask = 1u;
					desc.Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
					desc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
					return SUCCEEDED(device->CreateHeap(&desc, IID_PPV_ARGS(heap.GetAddressOf())));
				};
				if (commandObjects != nullptr)
				{
					std::lock_guard<std::mutex> lock(commandObjects->bufferHeapMutex);
					if (commandObjects->currentBufferHeap == nullptr ||
						batch->heapSize > commandObjects->currentBufferHeapSize - commandObjects->currentBufferHeapOffset)
					{
						Microsoft::WRL::ComPtr<ID3D12Heap> nextHeap;
						if (!createHeap(std::max<UINT64>(64u * 1024u * 1024u, batch->heapSize), nextHeap))
							return false;
						commandObjects->currentBufferHeap = std::move(nextHeap);
						commandObjects->currentBufferHeapOffset = 0u;
						commandObjects->currentBufferHeapSize =
							std::max<UINT64>(64u * 1024u * 1024u, batch->heapSize);
					}
					batch->heap = commandObjects->currentBufferHeap;
					batch->heapOffset = commandObjects->currentBufferHeapOffset;
					commandObjects->currentBufferHeapOffset += batch->heapSize;
					batch->heapSize = commandObjects->currentBufferHeapOffset;
				}
				else if (!createHeap(batch->heapSize, batch->heap))
				{
					return false;
				}
			}
			g_initialBufferUploadBatch = std::move(batch);
			return true;
	}

	bool EndDX12InitialBufferUploadBatch()
	{
		auto batch = std::move(g_initialBufferUploadBatch);
        if (!batch || batch->failed)
            return false;
        batch->FinishWrites();
        if (batch->staging.empty())
            return true;
        if (FAILED(batch->commandList->Close()))
            return false;
		Microsoft::WRL::ComPtr<ID3D12Fence> fence;
		if (FAILED(batch->device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
			return false;

		auto quarantine = [&](HRESULT signalResult)
		{
			for (size_t i = 0u; i < batch->staging.size(); ++i)
			{
				QuarantineDX12InitialUploadSubmissionAfterExecute(
					batch->device, batch->targets[i].Get(), batch->staging[i],
					batch->allocator, batch->commandList, fence, signalResult, "StartupMeshBufferBatch", batch->heap.Get());
			}
		};
		const auto submitBegin = std::chrono::steady_clock::now();
		{
			ID3D12CommandList* lists[] = {batch->commandList.Get()};
			const auto submission = NLS::Render::SubmitDX12CommandLists(
				batch->queue, lists, fence.Get(), 1u, "StartupMeshBufferBatch");
			if (!submission.Succeeded())
			{
				if (submission.operation.mayHaveQueuedGpuWork)
					quarantine(submission.nativeStatus);
				NLS_LOG_ERROR(submission.operation.message);
				return false;
			}
		}
		RecordInitialUploadTelemetry(
			NLS::Core::ArtifactLoadTelemetryStage::GpuUploadSubmit,
			submitBegin, batch->stagingBytes);
		DX12PendingInitialUpload pending;
		pending.device = batch->device;
		pending.heap = std::move(batch->heap);
		pending.allocator = std::move(batch->allocator);
		pending.commandList = std::move(batch->commandList);
		pending.staging = std::move(batch->staging);
		pending.targets = std::move(batch->targets);
		pending.fence = std::move(fence);
        pending.stagingBytes = pending.heap ? pending.staging.front()->GetDesc().Width : batch->stagingBytes;
        pending.debugName = "StartupMeshBufferBatch";
		QueuePendingInitialUpload(std::move(pending));
		return true;
	}

	bool BeginDX12InitialTextureUploadBatch(ID3D12Device* device, ID3D12CommandQueue* queue)
	{
		if (device == nullptr || queue == nullptr || g_initialTextureUploadBatch != nullptr)
			return false;
		g_initialTextureUploadBatch = std::make_unique<DX12InitialTextureUploadBatch>();
		g_initialTextureUploadBatch->device = device;
		g_initialTextureUploadBatch->queue = queue;
		return true;
	}

	bool EndDX12InitialTextureUploadBatch()
	{
		auto batch = std::move(g_initialTextureUploadBatch);
		if (!batch || batch->failed)
			return false;
		if (batch->staging.empty())
			return true;
		if (FAILED(batch->commandList->Close()))
			return false;
		Microsoft::WRL::ComPtr<ID3D12Fence> fence;
		if (FAILED(batch->device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
			return false;

		const auto quarantine = [&](const HRESULT signalResult)
		{
			for (size_t i = 0u; i < batch->staging.size(); ++i)
			{
				QuarantineDX12InitialUploadSubmissionAfterExecute(
					batch->device, batch->targets[i].Get(), batch->staging[i],
					batch->allocator, batch->commandList, fence, signalResult,
					"StartupTextureBatch");
			}
		};
		const auto submitBegin = std::chrono::steady_clock::now();
		{
			ID3D12CommandList* lists[] = {batch->commandList.Get()};
			const auto submission = NLS::Render::SubmitDX12CommandLists(
				batch->queue, lists, fence.Get(), 1u, "StartupTextureBatch");
			if (!submission.Succeeded())
			{
				if (submission.operation.mayHaveQueuedGpuWork)
					quarantine(submission.nativeStatus);
				NLS_LOG_ERROR(submission.operation.message);
				return false;
			}
		}
		RecordInitialUploadTelemetry(
			NLS::Core::ArtifactLoadTelemetryStage::GpuUploadSubmit,
			submitBegin, batch->stagingBytes);
		DX12PendingInitialUpload pending;
		pending.device = batch->device;
		pending.allocator = std::move(batch->allocator);
		pending.commandList = std::move(batch->commandList);
		pending.staging = std::move(batch->staging);
		pending.targets = std::move(batch->targets);
		pending.fence = std::move(fence);
		pending.stagingBytes = batch->stagingBytes;
		pending.debugName = "StartupTextureBatch";
		QueuePendingInitialUpload(std::move(pending));
		return true;
	}

	bool HasPendingDX12InitialUploads(ID3D12Device* device)
	{
		for (const auto& state : FindPendingDeviceUploads(device))
		{
			std::lock_guard lock(state->mutex);
			if (!state->uploads.empty())
				return true;
		}
		return false;
	}

	size_t GetPendingDX12InitialUploadStagingBytes(ID3D12Device* device)
	{
		size_t bytes = 0u;
		for (const auto& state : FindPendingDeviceUploads(device))
		{
			std::lock_guard lock(state->mutex);
			bytes += state->stagingBytes;
		}
		return bytes;
	}

	size_t WaitForDX12InitialUploads(ID3D12Device* device)
	{
		size_t failureCount = 0u;
		for (const auto& state : FindPendingDeviceUploads(device))
		{
			std::lock_guard lock(state->mutex);
			while (!state->uploads.empty())
			{
				auto pending = std::move(state->uploads.front());
				state->uploads.pop_front();
				state->stagingBytes -= pending.stagingBytes;
				if (!WaitForPendingInitialUpload(std::move(pending)))
					++state->failureCount;
			}
			failureCount += state->failureCount;
			state->failureCount = 0u;
		}
		PrunePendingDeviceUploads();
		return failureCount;
	}
#endif

	NativeDX12Buffer::NativeDX12Buffer(
		ID3D12Device* device,
		ID3D12CommandQueue* graphicsQueue,
		DX12InitialUploadCommandObjects* initialUploadCommandObjects,
		const NLS::Render::RHIBufferDesc& desc,
		const NLS::Render::RHIBufferUploadDesc& uploadDesc)
		: m_device(device)
		, m_graphicsQueue(graphicsQueue)
		, m_desc(desc)
	{
#if defined(_WIN32)
		if (device == nullptr)
			return;
		if (desc.size == 0u)
		{
			NLS_LOG_ERROR("NativeDX12Buffer: refused zero-sized buffer \"" + desc.debugName + "\"");
			return;
		}

		D3D12_HEAP_PROPERTIES heapProps{};
		heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
		heapProps.CreationNodeMask = 1;
		heapProps.VisibleNodeMask = 1;

		D3D12_RESOURCE_DESC resourceDesc{};
		resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		resourceDesc.Height = 1;
		resourceDesc.DepthOrArraySize = 1;
		resourceDesc.MipLevels = 1;
		resourceDesc.Format = DXGI_FORMAT_UNKNOWN;
		resourceDesc.SampleDesc.Count = 1;
		resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		resourceDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

		D3D12_HEAP_TYPE heapType = D3D12_HEAP_TYPE_DEFAULT;
		if (HasBufferUsageFlag(desc.usage, NLS::Render::BufferUsageFlags::Uniform))
			heapType = D3D12_HEAP_TYPE_UPLOAD;
		else if (desc.memoryUsage == NLS::Render::MemoryUsage::CPUToGPU)
			heapType = D3D12_HEAP_TYPE_UPLOAD;
		else if (desc.memoryUsage == NLS::Render::MemoryUsage::GPUToCPU)
			heapType = D3D12_HEAP_TYPE_READBACK;
		if (heapType == D3D12_HEAP_TYPE_UPLOAD)
			m_desc.memoryUsage = NLS::Render::MemoryUsage::CPUToGPU;
		else if (heapType == D3D12_HEAP_TYPE_READBACK)
			m_desc.memoryUsage = NLS::Render::MemoryUsage::GPUToCPU;
		if (heapType == D3D12_HEAP_TYPE_UPLOAD && !IsValidUploadHeapBufferUsage(desc.usage))
		{
			NLS_LOG_ERROR("NativeDX12Buffer: upload heap buffer usage is not supported for \"" + desc.debugName + "\"");
			return;
		}
		if (heapType == D3D12_HEAP_TYPE_READBACK && !IsValidReadbackHeapBufferUsage(desc.usage))
		{
			NLS_LOG_ERROR("NativeDX12Buffer: readback heap buffers only support CopyDst usage for \"" + desc.debugName + "\"");
			return;
		}

		const bool isUniformBuffer =
			HasBufferUsageFlag(desc.usage, NLS::Render::BufferUsageFlags::Uniform);
		const UINT64 resourceSize = isUniformBuffer
			? AlignUp(static_cast<UINT64>(desc.size), D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT)
			: static_cast<UINT64>(desc.size);
		resourceDesc.Width = resourceSize;
		const bool isStorageBuffer =
			HasBufferUsageFlag(desc.usage, NLS::Render::BufferUsageFlags::Storage);
		if (isStorageBuffer && heapType == D3D12_HEAP_TYPE_DEFAULT)
			resourceDesc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		const bool hasInitialData = uploadDesc.HasData();
		if (hasInitialData && uploadDesc.destinationOffset + uploadDesc.dataSize > desc.size)
		{
			NLS_LOG_ERROR("NativeDX12Buffer: initial upload exceeds buffer size for \"" + desc.debugName + "\"");
			return;
		}
		if (heapType == D3D12_HEAP_TYPE_UPLOAD && isStorageBuffer)
		{
			NLS_LOG_ERROR("NativeDX12Buffer: CPUToGPU storage buffers are not supported for \"" + desc.debugName + "\"");
			return;
		}
		const bool needsDefaultHeapUpload = hasInitialData && heapType == D3D12_HEAP_TYPE_DEFAULT;

		heapProps.Type = heapType;
		const D3D12_RESOURCE_STATES initialState =
			heapType == D3D12_HEAP_TYPE_UPLOAD
				? D3D12_RESOURCE_STATE_GENERIC_READ
				: heapType == D3D12_HEAP_TYPE_READBACK
					? D3D12_RESOURCE_STATE_COPY_DEST
					: D3D12_RESOURCE_STATE_COMMON;

			const bool useBatchHeap = needsDefaultHeapUpload &&
				g_initialBufferUploadBatch != nullptr &&
				g_initialBufferUploadBatch->device == device &&
				g_initialBufferUploadBatch->queue == m_graphicsQueue &&
				g_initialBufferUploadBatch->heap != nullptr;
			HRESULT createResourceResult = E_FAIL;
			if (useBatchHeap)
			{
				auto& batch = *g_initialBufferUploadBatch;
				const auto allocation = device->GetResourceAllocationInfo(0u, 1u, &resourceDesc);
				const UINT64 offset = AlignUp(batch.heapOffset, allocation.Alignment);
				if (batch.failed || allocation.Alignment == 0u ||
					offset > batch.heapSize || allocation.SizeInBytes > batch.heapSize - offset)
				{
					batch.failed = true;
					return;
				}
				createResourceResult = device->CreatePlacedResource(
					batch.heap.Get(), offset, &resourceDesc, initialState,
					nullptr, IID_PPV_ARGS(&m_resource));
				if (SUCCEEDED(createResourceResult))
				{
					batch.heapOffset = offset + allocation.SizeInBytes;
					m_placementHeap = batch.heap;
				}
				else
					batch.failed = true;
			}
			else
			{
				createResourceResult = device->CreateCommittedResource(
					&heapProps, D3D12_HEAP_FLAG_NONE, &resourceDesc,
					initialState, nullptr, IID_PPV_ARGS(&m_resource));
			}
		if (FAILED(createResourceResult) || m_resource == nullptr)
			return;

		SetDx12ObjectName(m_resource.Get(), NLS::Render::BuildDX12BufferDebugLabel(desc));

		if (heapType == D3D12_HEAP_TYPE_UPLOAD)
		{
			D3D12_RANGE readRange{};
			readRange.Begin = 0;
			readRange.End = 0;
			const HRESULT mapResult = m_resource->Map(0, &readRange, &m_persistentlyMappedUploadData);
			if (FAILED(mapResult) || m_persistentlyMappedUploadData == nullptr)
			{
				NLS_LOG_ERROR(
					"NativeDX12Buffer: failed to persistently map upload buffer \"" +
					desc.debugName + "\" hr=" + std::to_string(mapResult));
				m_resource.Reset();
				return;
			}

			if (hasInitialData)
			{
				std::memcpy(
					static_cast<uint8_t*>(m_persistentlyMappedUploadData) + uploadDesc.destinationOffset,
					uploadDesc.data,
					uploadDesc.dataSize);
			}
		}

		else if (needsDefaultHeapUpload && m_graphicsQueue != nullptr)
		{
			const auto uploadRequest = NLS::Render::BuildDX12InitialBufferUploadRequest(desc, uploadDesc);
			const std::string bufferName = desc.debugName.empty() ? "BufferResource" : desc.debugName;
			DX12InitialUploadContext uploadContext(
				device,
				m_graphicsQueue,
				initialUploadCommandObjects);
			if (!uploadContext.UploadBuffer(m_resource.Get(), uploadRequest, bufferName))
				return;
		}

		if (heapType == D3D12_HEAP_TYPE_UPLOAD)
			m_state = NLS::Render::ResourceState::GenericRead;
		else if (heapType == D3D12_HEAP_TYPE_READBACK)
			m_state = NLS::Render::ResourceState::CopyDst;
		else
			m_state = NLS::Render::ResourceState::Unknown;
		m_valid = m_resource != nullptr;
#endif
	}

	NativeDX12Buffer::~NativeDX12Buffer()
	{
#if defined(_WIN32)
		if (m_resource != nullptr && m_persistentlyMappedUploadData != nullptr)
		{
			m_resource->Unmap(0, nullptr);
			m_persistentlyMappedUploadData = nullptr;
		}
		if (m_resource != nullptr)
			m_resource.Reset();
#endif
	}

	std::string_view NativeDX12Buffer::GetDebugName() const { return m_desc.debugName; }
	const NLS::Render::RHIBufferDesc& NativeDX12Buffer::GetDesc() const { return m_desc; }
	NLS::Render::ResourceState NativeDX12Buffer::GetState() const { return m_state; }
	void NativeDX12Buffer::SetState(NLS::Render::ResourceState state) { m_state = state; }

	uint64_t NativeDX12Buffer::GetGPUAddress() const
	{
#if defined(_WIN32)
		if (m_resource == nullptr)
			return 0;
		return m_resource->GetGPUVirtualAddress();
#else
		return 0;
#endif
	}

	NLS::Render::RHIUpdateResult NativeDX12Buffer::UpdateData(
		const NLS::Render::RHIBufferUploadDesc& uploadDesc)
	{
#if defined(_WIN32)
		if (m_resource == nullptr || uploadDesc.data == nullptr || uploadDesc.dataSize == 0u)
		{
			return {
				NLS::Render::RHIUpdateStatusCode::InvalidArgument,
				"NativeDX12Buffer::UpdateData requires a valid buffer and non-empty upload data"
			};
		}
		if (uploadDesc.destinationOffset + uploadDesc.dataSize > m_desc.size)
		{
			return {
				NLS::Render::RHIUpdateStatusCode::InvalidArgument,
				"NativeDX12Buffer::UpdateData upload exceeds destination buffer size"
			};
		}
		if (m_desc.memoryUsage != NLS::Render::MemoryUsage::CPUToGPU &&
			!HasBufferUsageFlag(m_desc.usage, NLS::Render::BufferUsageFlags::Uniform))
		{
			return {
				NLS::Render::RHIUpdateStatusCode::Unsupported,
				"NativeDX12Buffer::UpdateData only supports CPU-to-GPU/upload heap buffers"
			};
		}

		if (m_persistentlyMappedUploadData == nullptr)
		{
			return {
				NLS::Render::RHIUpdateStatusCode::BackendFailure,
				"NativeDX12Buffer::UpdateData destination buffer is not persistently mapped"
			};
		}

		std::memcpy(
			static_cast<uint8_t*>(m_persistentlyMappedUploadData) + uploadDesc.destinationOffset,
			uploadDesc.data,
			uploadDesc.dataSize);
		return { NLS::Render::RHIUpdateStatusCode::Success, {} };
#else
		(void)uploadDesc;
		return { NLS::Render::RHIUpdateStatusCode::Unsupported, "DX12 buffer updates are only supported on Windows" };
#endif
	}

	NLS::Render::NativeHandle NativeDX12Buffer::GetNativeBufferHandle()
	{
#if defined(_WIN32)
		if (!m_valid)
			return {};
		return { NLS::Render::BackendType::DX12, static_cast<void*>(m_resource.Get()) };
#else
		return {};
#endif
	}

	NativeDX12Texture::NativeDX12Texture(
		ID3D12Device* device,
		const NLS::Render::RHITextureDesc& desc,
		const NLS::Render::RHITextureUploadDesc& uploadDesc)
		: m_device(device)
		, m_desc(desc)
	{
#if defined(_WIN32)
		if (desc.memoryUsage != NLS::Render::MemoryUsage::GPUOnly)
		{
			NLS_LOG_ERROR("NativeDX12Texture: textures only support GPUOnly memory usage for \"" + desc.debugName + "\"");
			return;
		}
		if (device == nullptr)
			return;
		if (desc.extent.width == 0u || desc.extent.height == 0u || desc.extent.depth == 0u)
		{
			NLS_LOG_ERROR(
				"NativeDX12Texture: refused zero-sized texture \"" + desc.debugName +
				"\" size=" + std::to_string(desc.extent.width) +
				"x" + std::to_string(desc.extent.height) +
				"x" + std::to_string(desc.extent.depth));
			return;
		}

		const bool isDepthTexture =
			NLS::Render::HasTextureUsage(desc.usage, NLS::Render::TextureUsageFlags::DepthStencilAttachment);
		const bool isColorAttachment =
			NLS::Render::HasTextureUsage(desc.usage, NLS::Render::TextureUsageFlags::ColorAttachment);
		const auto layerCount = static_cast<UINT16>(
			NLS::Render::GetTextureLayerCount(desc.dimension, desc.arrayLayers));

		D3D12_RESOURCE_DIMENSION dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		if (desc.dimension == NLS::Render::TextureDimension::Texture1D)
			dimension = D3D12_RESOURCE_DIMENSION_TEXTURE1D;
		else if (desc.dimension == NLS::Render::TextureDimension::Texture3D)
			dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
		else if (desc.dimension == NLS::Render::TextureDimension::TextureCube)
			dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;

		D3D12_RESOURCE_DESC resourceDesc{};
		resourceDesc.Dimension = dimension;
		resourceDesc.Width = desc.extent.width;
		resourceDesc.Height = desc.dimension == NLS::Render::TextureDimension::Texture1D ? 1u : desc.extent.height;
		resourceDesc.DepthOrArraySize = desc.dimension == NLS::Render::TextureDimension::Texture3D
			? static_cast<UINT16>((std::max)(desc.extent.depth, 1u))
			: layerCount;
		resourceDesc.MipLevels = desc.mipLevels;
		resourceDesc.Format = NLS::Render::ToDX12ResourceFormat(desc.format, desc.colorSpace);
		resourceDesc.SampleDesc.Count = desc.sampleCount;
		resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		resourceDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

		if (isDepthTexture)
			resourceDesc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
		if (isColorAttachment)
			resourceDesc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
		if (static_cast<uint32_t>(desc.usage) & static_cast<uint32_t>(NLS::Render::TextureUsageFlags::Storage))
			resourceDesc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

		const D3D12_HEAP_PROPERTIES heapProperties{
			D3D12_HEAP_TYPE_DEFAULT,
			D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
			D3D12_MEMORY_POOL_UNKNOWN,
			1,
			1
		};

		// Textures are always created in COMMON and explicitly transitioned by the
		// first upload or by the frame graph. Creating a resource directly in
		// COPY_DEST leaves GPU-based validation validating later draws against the
		// creation layout whenever a command list does not repeat the transition.
		const D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_COMMON;

		D3D12_CLEAR_VALUE clearValue{};
		clearValue.Format = NLS::Render::ToDX12OptimizedClearFormat(desc.format, desc.colorSpace);
		if (isDepthTexture)
		{
			clearValue.DepthStencil = {
				desc.optimizedClearValue.depth,
				static_cast<UINT8>(desc.optimizedClearValue.stencil)
			};
		}
		else if (isColorAttachment)
		{
			clearValue.Color[0] = desc.optimizedClearValue.color[0];
			clearValue.Color[1] = desc.optimizedClearValue.color[1];
			clearValue.Color[2] = desc.optimizedClearValue.color[2];
			clearValue.Color[3] = desc.optimizedClearValue.color[3];
		}

		const bool hasClearValue = desc.optimizedClearValue.enabled && (isDepthTexture || isColorAttachment);
		device->CreateCommittedResource(
			&heapProperties,
			D3D12_HEAP_FLAG_NONE,
			&resourceDesc,
			initialState,
			hasClearValue ? &clearValue : nullptr,
			IID_PPV_ARGS(&m_resource));

		if (m_resource != nullptr)
		{
			SetDx12ObjectName(m_resource.Get(), NLS::Render::BuildDX12TextureDebugLabel(desc));
			m_state = NLS::Render::ResourceState::Unknown;
		}
#endif
	}

	NativeDX12Texture::~NativeDX12Texture()
	{
#if defined(_WIN32)
		if (m_resource != nullptr)
			m_resource.Reset();
#endif
	}

	std::string_view NativeDX12Texture::GetDebugName() const { return m_desc.debugName; }
	const NLS::Render::RHITextureDesc& NativeDX12Texture::GetDesc() const { return m_desc; }
	NLS::Render::ResourceState NativeDX12Texture::GetState() const { return m_state; }
	void NativeDX12Texture::SetState(NLS::Render::ResourceState state)
	{
		m_state = state;
		m_partialStateDirty = false;
	}
	bool NativeDX12Texture::HasPartialStateDirty() const { return m_partialStateDirty; }
	void NativeDX12Texture::MarkPartialStateDirty() { m_partialStateDirty = true; }

	NLS::Render::NativeHandle NativeDX12Texture::GetNativeImageHandle()
	{
#if defined(_WIN32)
		return { NLS::Render::BackendType::DX12, static_cast<void*>(m_resource.Get()) };
#else
		return {};
#endif
	}

#if defined(_WIN32)
	ID3D12Resource* NativeDX12Texture::GetResource() const
	{
		return m_resource.Get();
	}

	DXGI_FORMAT NativeDX12Texture::ToDxgiFormat(NLS::Render::TextureFormat format)
	{
		const DXGI_FORMAT dxgiFormat = NLS::Render::ToDXGIFormat(format);
		return dxgiFormat != DXGI_FORMAT_UNKNOWN ? dxgiFormat : DXGI_FORMAT_R8G8B8A8_UNORM;
	}
#endif

	NativeDX12TextureView::NativeDX12TextureView(
		ID3D12Device* device,
		const std::shared_ptr<NLS::Render::RHITexture>& texture,
		const NLS::Render::RHITextureViewDesc& desc)
		: m_device(device)
		, m_texture(texture)
		, m_desc(desc)
	{
#if defined(_WIN32)
		if (device == nullptr || texture == nullptr)
			return;

		auto* nativeTexture = dynamic_cast<NativeDX12Texture*>(texture.get());
		if (nativeTexture == nullptr)
			return;

		ID3D12Resource* resource = nativeTexture->GetResource();
		if (resource == nullptr)
			return;

		const auto descriptors = NLS::Render::BuildDX12TextureViewDescriptorSet(texture->GetDesc(), desc);
		if (descriptors.hasRtv)
		{
			D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{};
			rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
			rtvHeapDesc.NumDescriptors = 1;
			rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
			if (SUCCEEDED(device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&m_rtvHeap))))
			{
				SetDx12ObjectName(
					m_rtvHeap.Get(),
					NLS::Render::BuildDX12TextureViewDebugLabel(desc, texture->GetDebugName()) + " RTVHeap");
				m_rtvHandle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
				device->CreateRenderTargetView(resource, &descriptors.rtvDesc, m_rtvHandle);
			}
		}

		if (descriptors.hasDsv)
		{
			D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc{};
			dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
			dsvHeapDesc.NumDescriptors = 1;
			dsvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
			if (SUCCEEDED(device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&m_dsvHeap))))
			{
				SetDx12ObjectName(
					m_dsvHeap.Get(),
					NLS::Render::BuildDX12TextureViewDebugLabel(desc, texture->GetDebugName()) + " DSVHeap");
				m_dsvHandle = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
				device->CreateDepthStencilView(resource, &descriptors.dsvDesc, m_dsvHandle);
			}
		}
#endif
	}

	NativeDX12TextureView::~NativeDX12TextureView()
	{
#if defined(_WIN32)
		m_srvHeap.Reset();
		m_rtvHeap.Reset();
		m_dsvHeap.Reset();
		m_readOnlyDepthStencilDsvHeap.Reset();
#endif
	}

	std::string_view NativeDX12TextureView::GetDebugName() const { return m_desc.debugName; }
	const NLS::Render::RHITextureViewDesc& NativeDX12TextureView::GetDesc() const { return m_desc; }
	const std::shared_ptr<NLS::Render::RHITexture>& NativeDX12TextureView::GetTexture() const { return m_texture; }
	NLS::Render::NativeHandle NativeDX12TextureView::GetNativeRenderTargetView() { return { NLS::Render::BackendType::DX12, reinterpret_cast<void*>(m_rtvHandle.ptr) }; }
	NLS::Render::NativeHandle NativeDX12TextureView::GetNativeDepthStencilView() { return { NLS::Render::BackendType::DX12, reinterpret_cast<void*>(m_dsvHandle.ptr) }; }
	NLS::Render::NativeHandle NativeDX12TextureView::GetNativeDepthStencilView(
		const NLS::Render::RHIDepthStencilViewAccess access)
	{
#if defined(_WIN32)
		if (access == NLS::Render::RHIDepthStencilViewAccess::ReadWrite)
			return GetNativeDepthStencilView();
		if (access != NLS::Render::RHIDepthStencilViewAccess::ReadOnlyDepthStencil)
			return {};

		if (m_device == nullptr || m_texture == nullptr)
			return {};

		auto* nativeTexture = dynamic_cast<NativeDX12Texture*>(m_texture.get());
		ID3D12Resource* resource = nativeTexture != nullptr ? nativeTexture->GetResource() : nullptr;
		if (resource == nullptr)
			return {};

		// Parallel Translate workers can first consume this view in different passes.
		std::lock_guard lock(m_readOnlyDepthStencilDsvMutex);
		if (m_readOnlyDepthStencilDsvHeap == nullptr)
		{
			const auto descriptors = NLS::Render::BuildDX12TextureViewDescriptorSet(
				m_texture->GetDesc(),
				m_desc,
				true);
			if (!descriptors.hasDsv)
				return {};

			D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc{};
			dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
			dsvHeapDesc.NumDescriptors = 1;
			dsvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
			Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
			if (FAILED(m_device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(heap.GetAddressOf()))))
				return {};

			SetDx12ObjectName(
				heap.Get(),
				NLS::Render::BuildDX12TextureViewDebugLabel(m_desc, m_texture->GetDebugName()) +
					" ReadOnlyDSVHeap");
			const auto handle = heap->GetCPUDescriptorHandleForHeapStart();
			m_device->CreateDepthStencilView(resource, &descriptors.dsvDesc, handle);
			m_readOnlyDepthStencilDsvHeap = std::move(heap);
			m_readOnlyDepthStencilDsvHandle = handle;
		}
		 
		return { NLS::Render::BackendType::DX12, reinterpret_cast<void*>(m_readOnlyDepthStencilDsvHandle.ptr) };
#else
		(void)access;
		return {};
#endif
	}

	NLS::Render::NativeHandle NativeDX12TextureView::GetNativeShaderResourceView()
	{
#if defined(_WIN32)
        const auto handle = GetGPUDescriptorHandle();
        return handle.ptr ? NLS::Render::NativeHandle{NLS::Render::BackendType::DX12, reinterpret_cast<void*>(handle.ptr)} : NLS::Render::NativeHandle{};
#else
        return {};
#endif
    }

#if defined(_WIN32)
    D3D12_GPU_DESCRIPTOR_HANDLE NativeDX12TextureView::GetGPUDescriptorHandle() const
    {
        // Binding sets write directly into their shared heap. Only standalone handles need a private heap.
        std::lock_guard lock(m_srvMutex);
        if (m_srvHeap)
            return m_srvHeap->GetGPUDescriptorHandleForHeapStart();
        auto* resource = GetResource();
        if (!m_device || !resource)
            return {};
        const auto descriptors = NLS::Render::BuildDX12TextureViewDescriptorSet(m_texture->GetDesc(), m_desc);
        if (!descriptors.hasSrv)
            return {};
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heapDesc.NumDescriptors = 1u;
        heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(m_device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_srvHeap))))
            return {};
        SetDx12ObjectName(m_srvHeap.Get(), NLS::Render::BuildDX12TextureViewDebugLabel(m_desc, m_texture->GetDebugName()) + " SRVHeap");
        m_device->CreateShaderResourceView(resource, &descriptors.srvDesc, m_srvHeap->GetCPUDescriptorHandleForHeapStart());
        return m_srvHeap->GetGPUDescriptorHandleForHeapStart();
    }

	ID3D12Resource* NativeDX12TextureView::GetResource() const
	{
		auto* nativeTexture = dynamic_cast<NativeDX12Texture*>(m_texture.get());
		return nativeTexture ? nativeTexture->GetResource() : nullptr;
	}
#endif

	NativeDX12Sampler::NativeDX12Sampler(ID3D12Device*, const NLS::Render::SamplerDesc& desc, const std::string& debugName)
		: m_desc(desc)
		, m_debugName(debugName)
	{
	}

	std::string_view NativeDX12Sampler::GetDebugName() const { return m_debugName; }
	const NLS::Render::SamplerDesc& NativeDX12Sampler::GetDesc() const { return m_desc; }
	NLS::Render::NativeHandle NativeDX12Sampler::GetNativeSamplerHandle() { return { NLS::Render::BackendType::DX12, nullptr }; }

	std::shared_ptr<NLS::Render::RHITexture> CreateNativeDX12Texture(
		ID3D12Device* device,
		ID3D12CommandQueue* graphicsQueue,
		DX12InitialUploadCommandObjects* initialUploadCommandObjects,
		const NLS::Render::RHITextureDesc& desc,
		const NLS::Render::RHITextureUploadDesc& uploadDesc)
	{
#if defined(_WIN32)
		if (device == nullptr)
			return nullptr;

			const auto resourceCreateBegin = std::chrono::steady_clock::now();
			auto texture = std::make_shared<NativeDX12Texture>(device, desc, uploadDesc);
			if (texture == nullptr)
				return nullptr;
		if (!texture->GetNativeImageHandle().IsValid())
		{
			NLS_LOG_ERROR("CreateNativeDX12Texture: texture resource creation failed for \"" + desc.debugName + "\"");
			return nullptr;
		}

		const bool needsInitialUpload =
			uploadDesc.HasData() &&
			!NLS::Render::IsDepthStencilFormat(desc.format);

		if (needsInitialUpload)
		{
			auto* resource = texture->GetResource();
			if (resource == nullptr)
			{
				NLS_LOG_ERROR("CreateNativeDX12Texture: texture resource creation failed for \"" + desc.debugName + "\"");
				return nullptr;
			}
			RecordInitialUploadTelemetry(
				NLS::Core::ArtifactLoadTelemetryStage::GpuResourceCreate,
				resourceCreateBegin,
				uploadDesc.dataSize);

			NLS::Render::ResourceState finalState = NLS::Render::ResourceState::Unknown;
			const std::string textureName = desc.debugName.empty() ? "TextureResource" : desc.debugName;
				const auto uploadPlanBegin = std::chrono::steady_clock::now();
				const auto uploadRequest = NLS::Render::BuildDX12InitialTextureUploadRequest(desc, uploadDesc);
				RecordInitialUploadTelemetry(
					NLS::Core::ArtifactLoadTelemetryStage::GpuUploadPlanBuild,
					uploadPlanBegin,
					uploadRequest.dataSize);
			if (uploadRequest.dataSize < uploadRequest.texturePlan.totalBytes)
			{
				NLS_LOG_ERROR("CreateNativeDX12Texture: initial upload data is smaller than required for \"" + textureName + "\"");
				return nullptr;
			}
			DX12InitialUploadContext uploadContext(
				device,
				graphicsQueue,
				initialUploadCommandObjects);
			if (!uploadContext.UploadTexture(resource, desc, uploadRequest, textureName, texture->GetState(), finalState))
			{
				NLS_LOG_ERROR("CreateNativeDX12Texture: initial upload failed for \"" + textureName + "\"");
				return nullptr;
			}

			texture->SetState(finalState);
		}

		return texture;
#else
		(void)device;
		(void)graphicsQueue;
		(void)initialUploadCommandObjects;
		(void)desc;
		(void)uploadDesc;
		return nullptr;
#endif
	}

	NLS::Render::RHIUpdateResult UpdateNativeDX12Texture(
		ID3D12Device* device,
		ID3D12CommandQueue* graphicsQueue,
		DX12InitialUploadCommandObjects* initialUploadCommandObjects,
		const NLS::Render::RHITextureUpdateDesc& desc)
	{
#if defined(_WIN32)
		if (device == nullptr || graphicsQueue == nullptr)
		{
			return {
				NLS::Render::RHIUpdateStatusCode::InvalidArgument,
				"DX12 texture update requires a valid device and graphics queue"
			};
		}
		if (desc.texture == nullptr || desc.data == nullptr || desc.dataSize == 0u)
		{
			return {
				NLS::Render::RHIUpdateStatusCode::InvalidArgument,
				"DX12 texture update requires a texture, data pointer, and non-zero data size"
			};
		}
		const auto& textureDesc = desc.texture->GetDesc();
		const bool fullTextureUpdate =
			desc.x == 0u && desc.y == 0u && desc.z == 0u &&
			desc.mipLevel == 0u && desc.arrayLayer == 0u &&
			desc.extent.width == textureDesc.extent.width &&
			desc.extent.height == textureDesc.extent.height &&
			(std::max)(desc.extent.depth, 1u) == (std::max)(textureDesc.extent.depth, 1u);
        if (!fullTextureUpdate && (NLS::Render::IsTextureFormatCompressed(textureDesc.format) || textureDesc.format == NLS::Render::TextureFormat::RGB8))
			return {
				NLS::Render::RHIUpdateStatusCode::Unsupported,
				"DX12 texture region updates do not support compressed textures"
			};

		auto* nativeTexture = dynamic_cast<NativeDX12Texture*>(desc.texture.get());
		ID3D12Resource* resource = nativeTexture != nullptr ? nativeTexture->GetResource() : nullptr;
		if (resource == nullptr)
		{
			return {
				NLS::Render::RHIUpdateStatusCode::InvalidArgument,
				"DX12 texture update target is not a native DX12 texture"
			};
		}

		if (NLS::Render::IsDepthStencilFormat(textureDesc.format))
		{
			return {
				NLS::Render::RHIUpdateStatusCode::Unsupported,
				"DX12 texture update does not support depth/stencil textures"
			};
		}

        const auto uploadRequest = fullTextureUpdate
            ? NLS::Render::BuildDX12InitialTextureUploadRequest(textureDesc, desc.data)
            : NLS::Render::DX12InitialUploadRequest{};
        const auto& subresources = uploadRequest.texturePlan.subresources;
        const bool tightlyPackedSingleSubresource = subresources.size() == 1u &&
            (desc.rowPitch == 0u || desc.rowPitch == subresources.front().rowPitch) &&
            (desc.slicePitch == 0u || desc.slicePitch ==
                subresources.front().slicePitch / (std::max)(subresources.front().depth, 1u));
        // Preserve deferred batch submission for tightly packed whole-texture updates.
        // The region path still handles custom source pitches and individual subresources.
        if (!fullTextureUpdate || (!NLS::Render::IsTextureFormatCompressed(textureDesc.format) &&
            textureDesc.format != NLS::Render::TextureFormat::RGB8 && !tightlyPackedSingleSubresource))
		{
			NLS::Render::ResourceState finalState = textureDesc.usage != NLS::Render::TextureUsageFlags::None
				? ResolveUploadedTextureState(textureDesc)
				: nativeTexture->GetState();
			DX12InitialUploadContext uploadContext(
				device,
				graphicsQueue,
				initialUploadCommandObjects);
			if (!uploadContext.UploadTextureRegion(
				resource,
				*nativeTexture,
				desc,
				desc.debugName.empty() ? std::string(desc.texture->GetDebugName()) : desc.debugName,
				finalState))
			{
				return {
					NLS::Render::RHIUpdateStatusCode::BackendFailure,
					"DX12 texture region upload failed"
				};
			}
			nativeTexture->SetState(finalState);
			return { NLS::Render::RHIUpdateStatusCode::Success, {} };
		}

		if (uploadRequest.dataSize == 0u || uploadRequest.dataSize > desc.dataSize)
		{
			return {
				NLS::Render::RHIUpdateStatusCode::InvalidArgument,
				"DX12 texture update data size is smaller than the required upload size"
			};
		}

		NLS::Render::ResourceState finalState = textureDesc.usage != NLS::Render::TextureUsageFlags::None
			? ResolveUploadedTextureState(textureDesc)
			: desc.texture->GetState();
		const std::string textureName = desc.debugName.empty()
			? std::string(desc.texture->GetDebugName())
			: desc.debugName;
		DX12InitialUploadContext uploadContext(
			device,
			graphicsQueue,
			initialUploadCommandObjects);
		if (!uploadContext.UploadTexture(resource, textureDesc, uploadRequest, textureName, nativeTexture->GetState(), finalState))
		{
			return {
				NLS::Render::RHIUpdateStatusCode::BackendFailure,
				"DX12 texture update upload failed"
			};
		}

		nativeTexture->SetState(finalState);
		return { NLS::Render::RHIUpdateStatusCode::Success, {} };
#else
		(void)device;
		(void)graphicsQueue;
		(void)initialUploadCommandObjects;
		(void)desc;
		return {
			NLS::Render::RHIUpdateStatusCode::Unsupported,
			"DX12 texture update is only available on Windows"
		};
#endif
	}

	std::shared_ptr<NLS::Render::UploadBackend> CreateDX12UploadBackend(ID3D12Device* device)
	{
#if defined(_WIN32)
		if (device == nullptr)
			return nullptr;
		return std::make_shared<DX12UploadBackend>(device);
#else
		(void)device;
		return nullptr;
#endif
	}

}
