#pragma once

#include <memory>
#include <string>

#include "RenderDef.h"
#include "Rendering/RHI/RHITypes.h"

struct VkInstance_T;
struct VkPhysicalDevice_T;
struct VkDevice_T;
struct VkQueue_T;
struct VkSurfaceKHR_T;
struct VkSwapchainKHR_T;
struct VkBuffer_T;
struct VkImage_T;
struct VkImageView_T;
struct VkSampler_T;

namespace NLS::Render
{
	class RHIDevice;
}

namespace NLS::Render
{
	// Typed NativeHandle variants for Vulkan backend
	// These provide type safety by preventing implicit conversions between different handle types
	struct VulkanBufferHandle
	{
		VkBuffer_T* buffer = nullptr;
	};

	struct VulkanImageHandle
	{
		VkImage_T* image = nullptr;
	};

	struct VulkanImageViewHandle
	{
		VkImageView_T* imageView = nullptr;
	};

	struct VulkanSamplerHandle
	{
		VkSampler_T* sampler = nullptr;
	};

	NLS_RENDER_API std::shared_ptr<NLS::Render::RHIDevice> CreateNativeVulkanExplicitDevice(
		VkInstance_T* instance,
		VkPhysicalDevice_T* physicalDevice,
		VkDevice_T* device,
		VkQueue_T* graphicsQueue,
		VkSurfaceKHR_T* surface,
		VkSwapchainKHR_T* swapchain,
		uint32_t graphicsQueueFamilyIndex,
		const NLS::Render::RHIDeviceCapabilities& capabilities,
		const std::string& vendor,
		const std::string& hardware,
		bool dynamicRenderingEnabled = false);

	// Direct creation - creates Vulkan Tier A device without IRenderDevice
	//
	// Both handles are passed because a caller may still fill either: `platformWindow` is the legacy
	// used for WSI on Linux/macOS, `nativeWindowHandle` is the HWND used on Windows. Exactly one is
	// meaningful for a given platform; the other is null. Passing both keeps the caller platform
	// agnostic and lets the WSI helper pick the right VkSurfaceKHR constructor.
	NLS_RENDER_API std::shared_ptr<NLS::Render::RHIDevice> CreateVulkanRhiDevice(
		void* platformWindow, void* nativeWindowHandle = nullptr);

#if defined(NLS_ENABLE_TEST_HOOKS)
	NLS_RENDER_API uint64_t GetVulkanValidationErrorCountForTesting();
#endif
}
