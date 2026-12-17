#include "Rendering/RHI/Backends/RHIDeviceFactory.h"

#if defined(_WIN32)
#include "Rendering/RHI/Backends/DX12/DX12ExplicitDeviceFactory.h"
#include "Rendering/RHI/Backends/DX12/DX12Resource.h"
#endif
#if defined(__APPLE__)
#include "Rendering/RHI/Backends/Metal/MetalExplicitDeviceFactory.h"
#endif
#if NLS_HAS_VULKAN
#include "Rendering/RHI/Backends/Vulkan/VulkanExplicitDeviceFactory.h"
#endif
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Utils/UploadContext/UploadContext.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Windowing/Window.h"
#include "Debug/Logger.h"

#include <string>

namespace NLS::Render
{
#if NLS_HAS_VULKAN
	namespace
	{
		// BackendUploadContext records copies/barriers and repacks padded source rows
		// into Vulkan's tightly packed buffer-image layout. Keep its device alive.
		class VulkanUploadBackend final : public NLS::Render::UploadBackend
		{
		public:
			explicit VulkanUploadBackend(std::shared_ptr<NLS::Render::RHIDevice> device)
				: m_device(std::move(device)) {}

			std::shared_ptr<NLS::Render::RHIBuffer> CreateStagingBuffer(
				const void* data, size_t size, std::string debugName) override
			{
				if (data == nullptr || size == 0u)
					return nullptr;
				NLS::Render::RHIBufferDesc desc;
				desc.size = size;
				desc.usage = NLS::Render::BufferUsageFlags::CopySrc;
				desc.memoryUsage = NLS::Render::MemoryUsage::CPUToGPU;
				desc.debugName = std::move(debugName);
				auto buffer = m_device->CreateBuffer(desc, {});
				if (buffer == nullptr || !buffer->GetNativeBufferHandle().IsValid())
					return nullptr;
				NLS::Render::RHIBufferUploadDesc upload;
				upload.data = data;
				upload.dataSize = size;
				return buffer->UpdateData(upload).Succeeded() ? buffer : nullptr;
			}

		private:
			std::shared_ptr<NLS::Render::RHIDevice> m_device;
		};
	}
#endif

	std::shared_ptr<NLS::Render::RHIDevice> CreateDX12Device(const NLS::Render::DriverSettings& settings);

	std::shared_ptr<NLS::Render::RHIDevice> CreateRhiDevice(const NLS::Render::DriverSettings& settings)
	{
		NLS_LOG_INFO(std::string("CreateRhiDevice: requested backend = ") + Render::ToString(settings.graphicsBackend));
		if (settings.graphicsBackend == NLS::Render::EGraphicsBackend::NONE)
		{
			NLS_LOG_WARNING("CreateRhiDevice: None backend requested; no runtime RHI device will be created.");
			return nullptr;
		}

		if (!Render::IsBackendEnabledForCurrentBuild(settings.graphicsBackend))
		{
			const auto restriction = Render::GetPhase1BackendSelectionRestrictionMessage(
				settings.graphicsBackend,
				"CreateRhiDevice");
			NLS_LOG_ERROR(
				restriction.has_value()
					? *restriction
					: std::string("CreateRhiDevice: ") +
						Render::ToString(settings.graphicsBackend) +
						" is gated unsupported in the current runtime validation matrix.");
			return nullptr;
		}

#if defined(_WIN32)
		if (settings.graphicsBackend == NLS::Render::EGraphicsBackend::DX12)
		{
			auto device = CreateDX12Device(settings);
			if (device == nullptr)
			{
				NLS_LOG_ERROR("CreateRhiDevice: DX12 device creation failed.");
			}
			return device;
		}
#endif

#if NLS_HAS_VULKAN
		if (settings.graphicsBackend == NLS::Render::EGraphicsBackend::VULKAN)
		{
			// The host supplies a generic Window; resolve its native handle only at the RHI boundary.
			void* nativeWindowHandle = settings.window != nullptr
				? settings.window->GetNativeWindowHandle() : nullptr;
			auto device = CreateVulkanRhiDevice(nullptr, nativeWindowHandle);
			if (device == nullptr)
				NLS_LOG_ERROR("CreateRhiDevice: Vulkan device creation failed.");
			return device;
		}
#endif

#if defined(__APPLE__)
		if (settings.graphicsBackend == NLS::Render::EGraphicsBackend::METAL)
		{
			auto device = CreateMetalRhiDevice(settings.debugMode);
			if (device == nullptr)
			{
				NLS_LOG_ERROR("CreateRhiDevice: Metal device creation failed.");
			}
			return device;
		}
#endif

		NLS_LOG_ERROR(
			std::string("CreateRhiDevice: selected backend is unavailable on this platform/build. Requested backend: ") +
			Render::ToString(settings.graphicsBackend));
		return nullptr;
	}

#if defined(_WIN32)
	std::shared_ptr<NLS::Render::RHIDevice> CreateDX12Device(const NLS::Render::DriverSettings& settings)
	{
		return CreateDX12RhiDevice(settings.debugMode);
	}
#endif

	std::shared_ptr<NLS::Render::UploadContext> CreateUploadContextForRhiDevice(
		const std::shared_ptr<NLS::Render::RHIDevice>& device)
	{
		if (device == nullptr)
			return NLS::Render::CreateDefaultUploadContext();

#if defined(_WIN32)
		const auto nativeInfo = device->GetNativeDeviceInfo();
		if (nativeInfo.backend == NLS::Render::NativeBackendType::DX12 && nativeInfo.device != nullptr)
		{
			auto backend = CreateDX12UploadBackend(static_cast<ID3D12Device*>(nativeInfo.device));
			if (backend != nullptr)
				return NLS::Render::CreateBackendUploadContext(std::move(backend));
		}
#endif

#if NLS_HAS_VULKAN
			if (device->IsBackendReady() &&
				device->GetNativeDeviceInfo().backend == NLS::Render::NativeBackendType::Vulkan)
				return NLS::Render::CreateBackendUploadContext(std::make_shared<VulkanUploadBackend>(device));
#endif

		return NLS::Render::CreateDefaultUploadContext();
	}
}
