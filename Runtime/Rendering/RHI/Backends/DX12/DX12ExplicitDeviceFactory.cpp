#include "Rendering/RHI/Backends/DX12/DX12ExplicitDeviceFactory.h"
#include "Rendering/RHI/Backends/DX12/DX12Command.h"
#include "Rendering/RHI/Backends/DX12/DX12Descriptor.h"
#include "Rendering/RHI/Backends/DX12/DX12Device.h"
#include "Rendering/RHI/Backends/DX12/DX12Pipeline.h"
#include "Rendering/RHI/Backends/DX12/DX12Queue.h"
#include "Rendering/RHI/Backends/DX12/DX12ReadbackUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12Resource.h"
#include "Rendering/RHI/Backends/DX12/DX12Swapchain.h"
#include "Rendering/RHI/Backends/DX12/DX12Synchronization.h"

#include <array>
#include <cstdlib>
#include <memory>
#include <string>

#include <Debug/Logger.h>
#include "Profiling/Profiler.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"

#if defined(_WIN32)
#include <dxgi1_6.h>
#undef CreateSemaphore  // Windows macro conflicts with RHIDevice::CreateSemaphore
#include <d3d12.h>
#include <wrl/client.h>
#endif

namespace NLS::Render
{
#if defined(_WIN32)
	using Microsoft::WRL::ComPtr;
#endif

		namespace
		{
			constexpr uint32_t kDx12ShaderVisibleResourceDescriptorCapacity = 65536u;
			constexpr uint32_t kDx12ShaderVisibleSamplerDescriptorCapacity = 2048u;

			bool IsInitialUploadCommandReuseDisabled()
			{
				const char* value = std::getenv("NLS_DX12_DISABLE_INITIAL_UPLOAD_COMMAND_REUSE");
				return value != nullptr && value[0] != '\0' && std::string_view(value) != "0";
			}

#if defined(_WIN32)
        class NativeDX12TimestampQuery final : public NLS::Render::RHITimestampQuery
        {
        public:
            NativeDX12TimestampQuery(ID3D12Device* device, ID3D12CommandQueue* queue,
                std::shared_ptr<NLS::Render::RHIBuffer> results) : m_results(std::move(results))
            {
                D3D12_QUERY_HEAP_DESC desc{};
                desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; desc.Count = 2;
                if (device) device->CreateQueryHeap(&desc, IID_PPV_ARGS(&m_heap));
                if (queue) queue->GetTimestampFrequency(&m_frequency);
            }
            std::string_view GetDebugName() const override { return "GpuTimestampQuery"; }
            NLS::Render::NativeHandle GetNativeQueryHandle() const override
            {
                NLS::Render::NativeHandle result;
                result.backend = NLS::Render::BackendType::DX12; result.handle = m_heap.Get();
                return result;
            }
            uint64_t Frequency() const override { return m_frequency; }
            const std::shared_ptr<NLS::Render::RHIBuffer>& Results() const override { return m_results; }
        private:
            ComPtr<ID3D12QueryHeap> m_heap;
            UINT64 m_frequency = 0;
            std::shared_ptr<NLS::Render::RHIBuffer> m_results;
        };
#endif
        class NativeDX12Adapter final : public NLS::Render::RHIAdapter
		{
		public:
			NativeDX12Adapter(const std::string& vendor, const std::string& hardware)
				: m_vendor(vendor)
				, m_hardware(hardware)
			{
			}

			std::string_view GetDebugName() const override { return "NativeDX12Adapter"; }
			NLS::Render::NativeBackendType GetBackendType() const override { return NLS::Render::NativeBackendType::DX12; }
			std::string_view GetVendor() const override { return m_vendor; }
			std::string_view GetHardware() const override { return m_hardware; }

		private:
			std::string m_vendor;
			std::string m_hardware;
		};

		class NativeDX12ExplicitDevice final : public NLS::Render::RHIDevice
		{
		public:
			using NLS::Render::RHIDevice::CreateBuffer;
			using NLS::Render::RHIDevice::CreateTexture;

			NativeDX12ExplicitDevice(
				ID3D12Device* device,
				ID3D12CommandQueue* graphicsQueue,
				ID3D12CommandQueue* computeQueue,
				IDXGIFactory6* factory,
				IDXGIAdapter1* adapter,
				const NLS::Render::RHIDeviceCapabilities& capabilities,
				const std::string& vendor,
				const std::string& hardware)
				: m_device(device)
				, m_graphicsQueue(graphicsQueue)
				, m_computeQueue(computeQueue)
				, m_factory(factory)
					, m_adapter(adapter)
					, m_capabilities(capabilities)
					, m_rhiAdapter(std::make_shared<NativeDX12Adapter>(vendor, hardware))
					, m_initialUploadCommandObjects(
						IsInitialUploadCommandReuseDisabled()
							? nullptr
							: std::make_unique<DX12InitialUploadCommandObjects>())
					, m_resourceHeapAllocator(std::make_shared<DX12ShaderVisibleDescriptorHeapAllocator>(
					device,
					graphicsQueue,
					D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
					kDx12ShaderVisibleResourceDescriptorCapacity,
					"DX12ResourceHeapAllocator"))
				, m_samplerHeapAllocator(std::make_shared<DX12ShaderVisibleDescriptorHeapAllocator>(
					device,
					graphicsQueue,
					D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,
					kDx12ShaderVisibleSamplerDescriptorCapacity,
					"DX12SamplerHeapAllocator"))
				, m_samplerDescriptorTableCache(std::make_shared<DX12SamplerDescriptorTableCache>(
					m_samplerHeapAllocator))
				{
					if (m_initialUploadCommandObjects == nullptr)
						NLS_LOG_INFO("DX12 initial upload command allocator/list reuse disabled by environment");
				}

			~NativeDX12ExplicitDevice()
			{
					(void)WaitForDX12InitialUploads(m_device.Get());
					if (m_gpuProfilerInitialized)
						NLS::Base::Profiler::ClearGpuContext(m_device.Get());
					m_initialUploadCommandObjects.reset();
					m_samplerDescriptorTableCache.reset();
				m_samplerHeapAllocator.reset();
				m_resourceHeapAllocator.reset();
			}

			std::string_view GetDebugName() const override { return "NativeDX12ExplicitDevice"; }
			const std::shared_ptr<NLS::Render::RHIAdapter>& GetAdapter() const override { return m_rhiAdapter; }
			const NLS::Render::RHIDeviceCapabilities& GetCapabilities() const override { return m_capabilities; }
			NLS::Render::NativeRenderDeviceInfo GetNativeDeviceInfo() const override
			{
				NLS::Render::NativeRenderDeviceInfo info{};
				info.backend = NLS::Render::NativeBackendType::DX12;
#if defined(_WIN32)
				info.device = m_device.Get();
				info.graphicsQueue = m_graphicsQueue.Get();
				info.swapchain = m_swapchain.Get();
				info.nativeWindowHandle = m_nativeWindowHandle;
#endif
				return info;
			}
			bool IsBackendReady() const override { return m_device != nullptr; }

			std::shared_ptr<NLS::Render::RHIQueue> GetQueue(NLS::Render::QueueType queueType) override
			{
				const bool useDedicatedComputeQueue =
					queueType == NLS::Render::QueueType::Compute &&
					m_computeQueue != nullptr &&
					m_capabilities.GetFeature(NLS::Render::RHIDeviceFeature::DedicatedComputeQueue).supported;
				if (queueType == NLS::Render::QueueType::Compute && !useDedicatedComputeQueue)
				{
					if (m_queues[static_cast<size_t>(NLS::Render::QueueType::Graphics)] == nullptr)
					{
						m_queues[static_cast<size_t>(NLS::Render::QueueType::Graphics)] =
							std::make_shared<NativeDX12Queue>(
								m_device.Get(),
								m_graphicsQueue.Get(),
								NLS::Render::QueueType::Graphics,
								"GraphicsQueue");
					}
					m_queues[static_cast<size_t>(queueType)] =
						m_queues[static_cast<size_t>(NLS::Render::QueueType::Graphics)];
					return m_queues[static_cast<size_t>(queueType)];
				}

				const auto queueIndex = static_cast<size_t>(queueType);
				if (m_queues[queueIndex] == nullptr)
				{
					ID3D12CommandQueue* nativeQueue = m_graphicsQueue.Get();
					std::string debugName = "GraphicsQueue";
					NLS::Render::QueueType resolvedQueueType = NLS::Render::QueueType::Graphics;
					if (useDedicatedComputeQueue)
					{
						nativeQueue = m_computeQueue.Get();
						debugName = "ComputeQueue";
						resolvedQueueType = NLS::Render::QueueType::Compute;
					}
					m_queues[queueIndex] = std::make_shared<NativeDX12Queue>(
						m_device.Get(),
						nativeQueue,
						resolvedQueueType,
						debugName);
					InitializeTimelineGpuProfilerIfNeeded();
				}
				return m_queues[queueIndex];
			}

			std::shared_ptr<NLS::Render::RHISwapchain> CreateSwapchain(const NLS::Render::SwapchainDesc& desc) override
			{
#if defined(_WIN32)
				auto swapchain = CreateNativeDX12Swapchain(
					m_factory.Get(),
					m_device.Get(),
					m_graphicsQueue.Get(),
					desc);
				if (swapchain != nullptr)
				{
					m_nativeWindowHandle = desc.nativeWindowHandle;
					const auto swapchainHandle = swapchain->GetNativeSwapchainHandle();
					m_swapchain = swapchainHandle.backend == NLS::Render::BackendType::DX12
						? static_cast<IDXGISwapChain3*>(swapchainHandle.handle)
						: nullptr;
				}
				return swapchain;
#else
				return nullptr;
#endif
			}

			std::shared_ptr<NLS::Render::RHIBuffer> CreateBuffer(
					const NLS::Render::RHIBufferDesc& desc,
					const NLS::Render::RHIBufferUploadDesc& uploadDesc) override;
			bool BeginInitialBufferUploadBatch(const std::vector<uint64_t>& bufferSizes = {}) override
			{
				return BeginDX12InitialBufferUploadBatch(
					m_device.Get(), m_graphicsQueue.Get(), bufferSizes, m_initialUploadCommandObjects.get());
			}
			bool EndInitialBufferUploadBatch() override
			{
				return EndDX12InitialBufferUploadBatch();
			}
			bool BeginInitialTextureUploadBatch() override
			{
				return BeginDX12InitialTextureUploadBatch(m_device.Get(), m_graphicsQueue.Get());
			}
			bool EndInitialTextureUploadBatch() override
			{
				return EndDX12InitialTextureUploadBatch();
			}
			bool HasPendingInitialUploads() override
			{
					return HasPendingDX12InitialUploads(m_device.Get());
			}
			size_t WaitForInitialUploads() override
			{
					return WaitForDX12InitialUploads(m_device.Get());
			}
			std::shared_ptr<NLS::Render::RHITexture> CreateTexture(
				const NLS::Render::RHITextureDesc& desc,
				const NLS::Render::RHITextureUploadDesc& uploadDesc) override;
			std::shared_ptr<NLS::Render::RHITextureView> CreateTextureView(const std::shared_ptr<NLS::Render::RHITexture>& texture, const NLS::Render::RHITextureViewDesc& desc) override;
			std::shared_ptr<NLS::Render::RHISampler> CreateSampler(const NLS::Render::SamplerDesc& desc, std::string debugName) override;
			std::shared_ptr<NLS::Render::RHIBindingLayout> CreateBindingLayout(const NLS::Render::RHIBindingLayoutDesc& desc) override;
			std::shared_ptr<NLS::Render::RHIBindingSet> CreateBindingSet(const NLS::Render::RHIBindingSetDesc& desc) override;
			std::shared_ptr<NLS::Render::RHIPipelineLayout> CreatePipelineLayout(const NLS::Render::RHIPipelineLayoutDesc& desc) override;
			std::shared_ptr<NLS::Render::RHIShaderModule> CreateShaderModule(const NLS::Render::RHIShaderModuleDesc& desc) override;
			std::shared_ptr<NLS::Render::RHIGraphicsPipeline> CreateGraphicsPipeline(const NLS::Render::RHIGraphicsPipelineDesc& desc) override;
			std::shared_ptr<NLS::Render::RHIComputePipeline> CreateComputePipeline(const NLS::Render::RHIComputePipelineDesc& desc) override;
			std::shared_ptr<NLS::Render::RHICommandPool> CreateCommandPool(NLS::Render::QueueType queueType, std::string debugName) override
			{
#if defined(_WIN32)
				InitializeTimelineGpuProfilerIfNeeded();
				const bool useDedicatedComputeQueue =
					queueType == NLS::Render::QueueType::Compute &&
					m_computeQueue != nullptr &&
					m_capabilities.GetFeature(NLS::Render::RHIDeviceFeature::DedicatedComputeQueue).supported;
				ID3D12CommandQueue* nativeQueue = useDedicatedComputeQueue
					? m_computeQueue.Get()
					: m_graphicsQueue.Get();
				const D3D12_COMMAND_LIST_TYPE commandListType = useDedicatedComputeQueue
					? D3D12_COMMAND_LIST_TYPE_COMPUTE
					: D3D12_COMMAND_LIST_TYPE_DIRECT;
                return std::make_shared<NativeDX12CommandPool>(
                    m_device.Get(),
                    nativeQueue,
                    queueType,
                    commandListType,
                    useDedicatedComputeQueue ? m_computeTimings : m_graphicsTimings,
                    debugName.empty() ? "CommandPool" : debugName);
#else
				return nullptr;
#endif
			}
			std::shared_ptr<NLS::Render::RHIFence> CreateFence(std::string debugName) override
			{
#if defined(_WIN32)
				return std::make_shared<NativeDX12Fence>(m_device.Get(), debugName.empty() ? "Fence" : debugName);
#else
				return nullptr;
#endif
			}
			std::shared_ptr<NLS::Render::RHISemaphore> CreateSemaphore(std::string debugName) override
			{
#if defined(_WIN32)
				return std::make_shared<NativeDX12Semaphore>(m_device.Get(), debugName.empty() ? "Semaphore" : debugName);
#else
				return nullptr;
#endif
			}
			NLS::Render::RHIUpdateResult UpdateTexture(const NLS::Render::RHITextureUpdateDesc& desc) override
			{
#if defined(_WIN32)
				return UpdateNativeDX12Texture(
					m_device.Get(),
					m_graphicsQueue.Get(),
					m_initialUploadCommandObjects.get(),
					desc);
#else
				(void)desc;
				return {
					NLS::Render::RHIUpdateStatusCode::Unsupported,
					"DX12 texture update is only available on Windows"
				};
#endif
			}

            std::shared_ptr<NLS::Render::RHITimestampQuery> CreateTimestampQuery() override
            {
#if defined(_WIN32)
                NLS::Render::RHIBufferDesc desc;
                desc.size = 16; desc.usage = NLS::Render::BufferUsageFlags::CopyDst | NLS::Render::BufferUsageFlags::CopySrc;
                desc.debugName = "GpuTimestampResults";
                auto buffer = CreateBuffer(desc, {});
                if (!buffer) return {};
                auto query = std::make_shared<NativeDX12TimestampQuery>(m_device.Get(), m_graphicsQueue.Get(), std::move(buffer));
                return query->Frequency() && query->GetNativeQueryHandle().handle ? query : nullptr;
#else
                return {};
#endif
            }
            // Readback support
            std::shared_ptr<NLS::Render::UploadBackend> CreateUploadBackend() override
            {
#if defined(_WIN32)
                return CreateDX12UploadBackend(m_device.Get());
#else
                return {};
#endif
            }
			void ReadPixels(
			    const std::shared_ptr<NLS::Render::RHITexture>& texture,
			    uint32_t x,
			    uint32_t y,
			    uint32_t width,
			    uint32_t height,
			    NLS::Render::EPixelDataFormat format,
			    NLS::Render::EPixelDataType type,
			    void* data) override;
			NLS::Render::RHIReadbackResult ReadPixelsChecked(
			    const std::shared_ptr<NLS::Render::RHITexture>& texture,
			    uint32_t x,
			    uint32_t y,
			    uint32_t width,
			    uint32_t height,
			    NLS::Render::EPixelDataFormat format,
			    NLS::Render::EPixelDataType type,
			    void* data) override;
			NLS::Render::RHIReadbackResult BeginReadPixels(
			    const std::shared_ptr<NLS::Render::RHITexture>& texture,
			    uint32_t x,
			    uint32_t y,
			    uint32_t width,
			    uint32_t height,
			    NLS::Render::EPixelDataFormat format,
			    NLS::Render::EPixelDataType type,
			    void* data) override;
			NLS::Render::RHIReadbackResult BeginReadBuffer(
				const NLS::Render::RHIBufferReadbackDesc& desc) override;

		private:
			void InitializeTimelineGpuProfilerIfNeeded()
			{
#if defined(_WIN32)
				if (m_gpuProfilerInitialized || m_device == nullptr || m_graphicsQueue == nullptr)
					return;

				NLS::Base::ProfilerGpuContextEvent event;
				event.nativeDevice = m_device.Get();
				event.nativeCommandQueues.push_back(m_graphicsQueue.Get());
				if (m_computeQueue != nullptr)
					event.nativeCommandQueues.push_back(m_computeQueue.Get());
				event.frameLatency = 2u;
				NLS::Base::Profiler::InitializeGpuContext(event);
				m_gpuProfilerInitialized = true;
#endif
			}

			Microsoft::WRL::ComPtr<ID3D12Device> m_device;
			Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_graphicsQueue;
			Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_computeQueue;
            using QueueTimings = NativeDX12CommandBuffer::ResolvedGpuQueueState;
            std::shared_ptr<QueueTimings> m_graphicsTimings = std::make_shared<QueueTimings>();
            std::shared_ptr<QueueTimings> m_computeTimings = std::make_shared<QueueTimings>();
            Microsoft::WRL::ComPtr<IDXGIFactory6> m_factory;
			Microsoft::WRL::ComPtr<IDXGIAdapter1> m_adapter;
			Microsoft::WRL::ComPtr<IDXGISwapChain3> m_swapchain;
			void* m_nativeWindowHandle = nullptr;
				NLS::Render::RHIDeviceCapabilities m_capabilities{};
				std::shared_ptr<NLS::Render::RHIAdapter> m_rhiAdapter;
				std::array<std::shared_ptr<NLS::Render::RHIQueue>, 3> m_queues{};
				std::unique_ptr<DX12InitialUploadCommandObjects> m_initialUploadCommandObjects;
				std::shared_ptr<DX12ShaderVisibleDescriptorHeapAllocator> m_resourceHeapAllocator;
			std::shared_ptr<DX12ShaderVisibleDescriptorHeapAllocator> m_samplerHeapAllocator;
			std::shared_ptr<DX12SamplerDescriptorTableCache> m_samplerDescriptorTableCache;
			NLS::Render::DX12ReadbackContext m_pixelReadbackContext;
			NLS::Render::DX12ReadbackContext m_bufferReadbackContext;
			bool m_gpuProfilerInitialized = false;
		};

		// NativeDX12ExplicitDevice method implementations
		std::shared_ptr<NLS::Render::RHIBuffer> NativeDX12ExplicitDevice::CreateBuffer(
			const NLS::Render::RHIBufferDesc& desc,
			const NLS::Render::RHIBufferUploadDesc& uploadDesc)
		{
			if (m_device == nullptr)
				return nullptr;
				auto buffer = std::make_shared<NativeDX12Buffer>(
					m_device.Get(),
					m_graphicsQueue.Get(),
					m_initialUploadCommandObjects.get(),
					desc,
					uploadDesc);
			return buffer->GetNativeBufferHandle().IsValid() ? buffer : nullptr;
		}

		std::shared_ptr<NLS::Render::RHITexture> NativeDX12ExplicitDevice::CreateTexture(
			const NLS::Render::RHITextureDesc& desc,
			const NLS::Render::RHITextureUploadDesc& uploadDesc)
		{
#if defined(_WIN32)
				return CreateNativeDX12Texture(
					m_device.Get(),
					m_graphicsQueue.Get(),
					m_initialUploadCommandObjects.get(),
					desc,
					uploadDesc);
#else
			(void)desc;
			(void)uploadDesc;
			return nullptr;
#endif
		}

		std::shared_ptr<NLS::Render::RHITextureView> NativeDX12ExplicitDevice::CreateTextureView(const std::shared_ptr<NLS::Render::RHITexture>& texture, const NLS::Render::RHITextureViewDesc& desc)
		{
			if (texture == nullptr)
				return nullptr;
			return std::make_shared<NativeDX12TextureView>(m_device.Get(), texture, desc);
		}

		std::shared_ptr<NLS::Render::RHISampler> NativeDX12ExplicitDevice::CreateSampler(const NLS::Render::SamplerDesc& desc, std::string debugName)
		{
#if defined(_WIN32)
			if (m_device == nullptr)
				return nullptr;
			return std::make_shared<NativeDX12Sampler>(m_device.Get(), desc, debugName.empty() ? "Sampler" : debugName);
#else
			return nullptr;
#endif
		}

		std::shared_ptr<NLS::Render::RHIBindingLayout> NativeDX12ExplicitDevice::CreateBindingLayout(const NLS::Render::RHIBindingLayoutDesc& desc)
		{
			return std::make_shared<NativeDX12BindingLayout>(desc);
		}

		std::shared_ptr<NLS::Render::RHIBindingSet> NativeDX12ExplicitDevice::CreateBindingSet(const NLS::Render::RHIBindingSetDesc& desc)
		{
#if defined(_WIN32)
			auto bindingSet = std::make_shared<NativeDX12BindingSet>(
				m_device.Get(),
				desc,
				m_resourceHeapAllocator,
				m_samplerHeapAllocator,
				m_samplerDescriptorTableCache);
			return bindingSet->IsValid() ? bindingSet : nullptr;
#else
			return nullptr;
#endif
		}

		std::shared_ptr<NLS::Render::RHIPipelineLayout> NativeDX12ExplicitDevice::CreatePipelineLayout(const NLS::Render::RHIPipelineLayoutDesc& desc)
		{
			auto layout = std::make_shared<NativeDX12PipelineLayout>(m_device.Get(), desc);
			return layout->IsValid() ? layout : nullptr;
		}

		std::shared_ptr<NLS::Render::RHIShaderModule> NativeDX12ExplicitDevice::CreateShaderModule(const NLS::Render::RHIShaderModuleDesc& desc)
		{
			return std::make_shared<NativeDX12ShaderModule>(desc);
		}

		std::shared_ptr<NLS::Render::RHIGraphicsPipeline> NativeDX12ExplicitDevice::CreateGraphicsPipeline(const NLS::Render::RHIGraphicsPipelineDesc& desc)
		{
			auto pipeline = std::make_shared<NativeDX12GraphicsPipeline>(m_device.Get(), desc);
			return pipeline->IsValid() ? pipeline : nullptr;
		}

		std::shared_ptr<NLS::Render::RHIComputePipeline> NativeDX12ExplicitDevice::CreateComputePipeline(const NLS::Render::RHIComputePipelineDesc& desc)
		{
			auto pipeline = std::make_shared<NativeDX12ComputePipeline>(m_device.Get(), desc);
			return pipeline->IsValid() ? pipeline : nullptr;
		}

		void NativeDX12ExplicitDevice::ReadPixels(
		    const std::shared_ptr<NLS::Render::RHITexture>& texture,
		    uint32_t x,
		    uint32_t y,
		    uint32_t width,
		    uint32_t height,
		    NLS::Render::EPixelDataFormat format,
		    NLS::Render::EPixelDataType type,
		    void* data)
		{
			const auto result = ReadPixelsChecked(texture, x, y, width, height, format, type, data);
			if (!result.Succeeded())
				NLS_LOG_WARNING("NativeDX12ExplicitDevice::ReadPixels failed: " + result.message);
		}

		NLS::Render::RHIReadbackResult NativeDX12ExplicitDevice::ReadPixelsChecked(
		    const std::shared_ptr<NLS::Render::RHITexture>& texture,
		    uint32_t x,
		    uint32_t y,
		    uint32_t width,
		    uint32_t height,
		    NLS::Render::EPixelDataFormat format,
		    NLS::Render::EPixelDataType type,
		    void* data)
		{
			auto result = BeginReadPixels(texture, x, y, width, height, format, type, data);
			if (!result.Succeeded() || result.completion == nullptr)
				return result;

			const auto completionStatus = result.completion->Wait();
			switch (completionStatus.code)
			{
			case NLS::Render::RHICompletionStatusCode::Success:
				result.code = NLS::Render::RHIReadbackStatusCode::Success;
				result.message = completionStatus.message;
				return result;
			case NLS::Render::RHICompletionStatusCode::DeviceLost:
				result.code = NLS::Render::RHIReadbackStatusCode::DeviceLost;
				result.message = completionStatus.message;
				return result;
			case NLS::Render::RHICompletionStatusCode::Failed:
				result.code = NLS::Render::RHIReadbackStatusCode::BackendFailure;
				result.message = completionStatus.message;
				return result;
			case NLS::Render::RHICompletionStatusCode::Pending:
			default:
				result.code = NLS::Render::RHIReadbackStatusCode::BackendFailure;
				result.message = completionStatus.message.empty()
					? "ReadPixels completion did not finish"
					: completionStatus.message;
				return result;
			}
		}

		NLS::Render::RHIReadbackResult NativeDX12ExplicitDevice::BeginReadPixels(
		    const std::shared_ptr<NLS::Render::RHITexture>& texture,
		    uint32_t x,
		    uint32_t y,
		    uint32_t width,
		    uint32_t height,
		    NLS::Render::EPixelDataFormat format,
		    NLS::Render::EPixelDataType type,
		    void* data)
		{
#if defined(_WIN32)
			const auto result = m_pixelReadbackContext.Begin(
				m_device.Get(),
				m_graphicsQueue.Get(),
				texture,
				x,
				y,
				width,
				height,
				format,
				type,
				data);
			switch (result.code)
			{
			case NLS::Render::DX12ReadbackStatusCode::Success:
				return { NLS::Render::RHIReadbackStatusCode::Success, result.message, result.completion };
			case NLS::Render::DX12ReadbackStatusCode::UnsupportedFormat:
				return { NLS::Render::RHIReadbackStatusCode::UnsupportedFormat, result.message, result.completion };
			case NLS::Render::DX12ReadbackStatusCode::DeviceLost:
				return { NLS::Render::RHIReadbackStatusCode::DeviceLost, result.message, result.completion };
			case NLS::Render::DX12ReadbackStatusCode::BackendFailure:
				return { NLS::Render::RHIReadbackStatusCode::BackendFailure, result.message, result.completion };
			case NLS::Render::DX12ReadbackStatusCode::InvalidArgument:
			default:
				return { NLS::Render::RHIReadbackStatusCode::InvalidArgument, result.message, result.completion };
			}
#else
			(void)texture;
			(void)x;
			(void)y;
			(void)width;
			(void)height;
			(void)format;
			(void)type;
			(void)data;
			return {
				NLS::Render::RHIReadbackStatusCode::UnsupportedFormat,
				"DX12 ReadPixels is only available on Windows"
			};
#endif
		}

		NLS::Render::RHIReadbackResult NativeDX12ExplicitDevice::BeginReadBuffer(
			const NLS::Render::RHIBufferReadbackDesc& desc)
		{
#if defined(_WIN32)
			const auto result = m_bufferReadbackContext.BeginBuffer(
				m_device.Get(),
				m_graphicsQueue.Get(),
				desc);
			switch (result.code)
			{
			case NLS::Render::DX12ReadbackStatusCode::Success:
				return { NLS::Render::RHIReadbackStatusCode::Success, result.message, result.completion };
			case NLS::Render::DX12ReadbackStatusCode::UnsupportedFormat:
				return { NLS::Render::RHIReadbackStatusCode::UnsupportedFormat, result.message, result.completion };
			case NLS::Render::DX12ReadbackStatusCode::DeviceLost:
				return { NLS::Render::RHIReadbackStatusCode::DeviceLost, result.message, result.completion };
			case NLS::Render::DX12ReadbackStatusCode::BackendFailure:
				return { NLS::Render::RHIReadbackStatusCode::BackendFailure, result.message, result.completion };
			case NLS::Render::DX12ReadbackStatusCode::InvalidArgument:
			default:
				return { NLS::Render::RHIReadbackStatusCode::InvalidArgument, result.message, result.completion };
			}
#else
			(void)desc;
			return {
				NLS::Render::RHIReadbackStatusCode::BackendFailure,
				"DX12 BeginReadBuffer is only available on Windows"
			};
#endif
		}
	}


	std::shared_ptr<NLS::Render::RHIDevice> CreateNativeDX12ExplicitDevice(
		ID3D12Device* device,
		ID3D12CommandQueue* graphicsQueue,
		ID3D12CommandQueue* computeQueue,
		IDXGIFactory6* factory,
		IDXGIAdapter1* adapter,
		const NLS::Render::RHIDeviceCapabilities& capabilities,
		const std::string& vendor,
		const std::string& hardware)
	{
		return std::make_shared<NativeDX12ExplicitDevice>(
			device,
			graphicsQueue,
			computeQueue,
			factory,
			adapter,
			capabilities,
			vendor,
			hardware);
	}

	std::shared_ptr<NLS::Render::RHIDevice> CreateDX12RhiDevice(bool debugMode)
	{
		const DX12DeviceResources resources = CreateDX12DeviceResources(debugMode);
		if (!resources.IsValid())
		{
			if (!resources.creationDiagnostics.empty())
			{
				NLS_LOG_ERROR(
					"CreateDX12RhiDevice: DX12 backend creation failed: " +
					resources.creationDiagnostics);
			}
			return nullptr;
		}

#if defined(_WIN32)
		return CreateNativeDX12ExplicitDevice(
			resources.device.Get(),
			resources.graphicsQueue.Get(),
			resources.computeQueue.Get(),
			resources.factory.Get(),
			resources.adapter.Get(),
			resources.capabilities,
			resources.vendor,
			resources.hardware);
#else
		return nullptr;
#endif
	}
}
