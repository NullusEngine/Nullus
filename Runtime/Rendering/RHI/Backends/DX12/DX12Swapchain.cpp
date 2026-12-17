#include "Rendering/RHI/Backends/DX12/DX12Swapchain.h"

#include "Rendering/RHI/Backends/DX12/DX12PresentPolicy.h"
#include "Rendering/RHI/Backends/DX12/DX12Synchronization.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <Debug/Logger.h>

#if defined(_WIN32)
#include <d3d12.h>
#include <dxgi1_6.h>
#endif

namespace NLS::Render
{
	namespace
	{
		constexpr uint32_t kDefaultDX12SwapchainImageCount = 3u;

		bool ShouldLogDx12FrameFlow()
		{
			return NLS::Render::GetThreadDiagnosticsSettings().dx12LogFrameFlow;
		}

#if defined(_WIN32)
		bool QueryDx12AllowTearingSupport(IDXGIFactory6* factory)
		{
			if (factory == nullptr)
				return false;

			BOOL allowTearing = FALSE;
			const HRESULT hr = factory->CheckFeatureSupport(
				DXGI_FEATURE_PRESENT_ALLOW_TEARING,
				&allowTearing,
				sizeof(allowTearing));
			return SUCCEEDED(hr) && allowTearing == TRUE;
		}

		UINT64 GetDx12StoredMessageCount(ID3D12Device* device)
		{
			if (device == nullptr)
				return 0;

			Microsoft::WRL::ComPtr<ID3D12InfoQueue> infoQueue;
			if (FAILED(device->QueryInterface(IID_PPV_ARGS(&infoQueue))) || infoQueue == nullptr)
				return 0;

			return infoQueue->GetNumStoredMessages();
		}

		void LogDx12DebugMessagesSince(
			ID3D12Device* device,
			const UINT64 firstMessage,
			const std::string& context)
		{
			if (device == nullptr)
				return;

			Microsoft::WRL::ComPtr<ID3D12InfoQueue> infoQueue;
			if (FAILED(device->QueryInterface(IID_PPV_ARGS(&infoQueue))) || infoQueue == nullptr)
				return;

			const UINT64 messageCount = infoQueue->GetNumStoredMessages();
			if (messageCount <= firstMessage)
				return;

			for (UINT64 messageIndex = firstMessage; messageIndex < messageCount; ++messageIndex)
			{
				SIZE_T messageSize = 0;
				if (FAILED(infoQueue->GetMessage(messageIndex, nullptr, &messageSize)) || messageSize == 0)
					continue;

				std::vector<char> messageBytes(messageSize);
				auto* message = reinterpret_cast<D3D12_MESSAGE*>(messageBytes.data());
				if (FAILED(infoQueue->GetMessage(messageIndex, message, &messageSize)))
					continue;

				NLS_LOG_ERROR(
					context +
					": D3D12 message id=" + std::to_string(message->ID) +
					" severity=" + std::to_string(static_cast<int>(message->Severity)) +
					" text=" + std::string(message->pDescription));
			}
		}

		NLS::Render::SwapchainDesc BuildResolvedDX12SwapchainDesc(
			NLS::Render::SwapchainDesc desc,
			bool allowTearing)
		{
			if (desc.imageCount == 0u)
				desc.imageCount = kDefaultDX12SwapchainImageCount;
			desc.allowTearing = allowTearing;
			return desc;
		}
#endif
	}

#if defined(_WIN32)
	NativeDX12BackbufferTexture::NativeDX12BackbufferTexture(
		Microsoft::WRL::ComPtr<ID3D12Resource> backbuffer,
		DXGI_FORMAT format,
		uint32_t width,
		uint32_t height)
		: m_backbuffer(backbuffer)
	{
		m_desc.extent.width = width;
		m_desc.extent.height = height;
		m_desc.extent.depth = 1;
		m_desc.dimension = NLS::Render::TextureDimension::Texture2D;
		m_desc.format = format == DXGI_FORMAT_R16G16B16A16_FLOAT
			? NLS::Render::TextureFormat::RGBA16F
			: NLS::Render::TextureFormat::RGBA8;
		m_desc.usage =
			NLS::Render::TextureUsageFlags::ColorAttachment |
			NLS::Render::TextureUsageFlags::Present;
		m_desc.debugName = "BackbufferTexture";
	}
#endif

	std::string_view NativeDX12BackbufferTexture::GetDebugName() const
	{
		return m_desc.debugName;
	}

	const NLS::Render::RHITextureDesc& NativeDX12BackbufferTexture::GetDesc() const
	{
		return m_desc;
	}

	NLS::Render::ResourceState NativeDX12BackbufferTexture::GetState() const
	{
		return NLS::Render::ResourceState::Present;
	}

	bool NativeDX12BackbufferTexture::RequiresExternalClearValueMessageFilter() const
	{
		return true;
	}

	NLS::Render::NativeHandle NativeDX12BackbufferTexture::GetNativeImageHandle()
	{
#if defined(_WIN32)
		return { NLS::Render::BackendType::DX12, static_cast<void*>(m_backbuffer.Get()) };
#else
		return { NLS::Render::BackendType::DX12, nullptr };
#endif
	}

#if defined(_WIN32)
	NativeDX12BackbufferView::NativeDX12BackbufferView(
		Microsoft::WRL::ComPtr<ID3D12Resource> backbuffer,
		D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle,
		DXGI_FORMAT format,
		uint32_t width,
		uint32_t height)
		: m_backbuffer(backbuffer)
		, m_rtvHandle(rtvHandle)
		, m_format(format)
	{
		m_texture = std::make_shared<NativeDX12BackbufferTexture>(backbuffer, format, width, height);
	}
#endif

	std::string_view NativeDX12BackbufferView::GetDebugName() const
	{
		return "BackbufferView";
	}

	const NLS::Render::RHITextureViewDesc& NativeDX12BackbufferView::GetDesc() const
	{
		return m_desc;
	}

	const std::shared_ptr<NLS::Render::RHITexture>& NativeDX12BackbufferView::GetTexture() const
	{
		return m_texture;
	}

	NLS::Render::NativeHandle NativeDX12BackbufferView::GetNativeRenderTargetView()
	{
#if defined(_WIN32)
		return { NLS::Render::BackendType::DX12, reinterpret_cast<void*>(m_rtvHandle.ptr) };
#else
		return { NLS::Render::BackendType::DX12, nullptr };
#endif
	}

	NLS::Render::NativeHandle NativeDX12BackbufferView::GetNativeDepthStencilView()
	{
		return { NLS::Render::BackendType::DX12, nullptr };
	}

	NLS::Render::NativeHandle NativeDX12BackbufferView::GetNativeShaderResourceView()
	{
		return { NLS::Render::BackendType::DX12, nullptr };
	}

#if defined(_WIN32)
	NativeDX12Swapchain::NativeDX12Swapchain(
		Microsoft::WRL::ComPtr<IDXGISwapChain3> swapchain,
		ID3D12Device* device,
		const NLS::Render::SwapchainDesc& desc)
		: m_swapchain(swapchain)
		, m_device(device)
		, m_desc(desc)
		, m_imageCount(desc.imageCount > 0 ? desc.imageCount : kDefaultDX12SwapchainImageCount)
	{
		NLS_LOG_INFO(
			"NativeDX12Swapchain created: swapchain=" +
			std::to_string(reinterpret_cast<uintptr_t>(m_swapchain.Get())) +
			" device=" +
			std::to_string(reinterpret_cast<uintptr_t>(device)) +
			" imageCount=" +
			std::to_string(m_imageCount));
		RecreateBackbufferViews();
		NLS_LOG_INFO("NativeDX12Swapchain created: flags=" + std::to_string(m_swapchainFlags));
		NLS_LOG_INFO("NativeDX12Swapchain created: backbufferViews.size=" + std::to_string(m_backbufferViews.size()));
	}

	std::shared_ptr<NLS::Render::RHISwapchain> CreateNativeDX12Swapchain(
		IDXGIFactory6* factory,
		ID3D12Device* device,
		ID3D12CommandQueue* graphicsQueue,
		const NLS::Render::SwapchainDesc& desc)
	{
		if (factory == nullptr || device == nullptr || graphicsQueue == nullptr || desc.nativeWindowHandle == nullptr)
		{
			NLS_LOG_ERROR(
				"CreateNativeDX12Swapchain failed: factory=" +
				std::to_string(reinterpret_cast<uintptr_t>(factory)) +
				" device=" +
				std::to_string(reinterpret_cast<uintptr_t>(device)) +
				" queue=" +
				std::to_string(reinterpret_cast<uintptr_t>(graphicsQueue)) +
				" window=" +
				std::to_string(reinterpret_cast<uintptr_t>(desc.nativeWindowHandle)));
			return nullptr;
		}

		Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain1;
		DXGI_SWAP_CHAIN_DESC1 swapChainDesc{};
		swapChainDesc.Width = desc.width;
		swapChainDesc.Height = desc.height;
		swapChainDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		swapChainDesc.SampleDesc.Count = 1;
		swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		swapChainDesc.BufferCount = desc.imageCount > 0 ? desc.imageCount : kDefaultDX12SwapchainImageCount;
		swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        const auto window = static_cast<HWND>(desc.nativeWindowHandle);
        const bool isChild = (GetWindowLongPtrW(window, GWL_STYLE) & WS_CHILD) != 0;
        // An owned top-level window is a popup (the editor's menus and dropdowns): it floats above
        // its owner and never owns a display mode, so asking for ALLOW_MODE_SWITCH only makes the
        // adapter reject the first CreateSwapChainForHwnd and costs a retry on every popup.
        const bool isOwnedPopup = !isChild && GetWindow(window, GW_OWNER) != nullptr;
        const bool allowTearing = QueryDx12AllowTearingSupport(factory);
        const auto create = [&](bool modeSwitch, bool tearing)
        {
            swapChainDesc.Flags = ResolveDX12SwapchainFlags(tearing, modeSwitch);
            swapChainDesc.Scaling = isChild ? DXGI_SCALING_STRETCH : DXGI_SCALING_NONE;
            HRESULT result = factory->CreateSwapChainForHwnd(graphicsQueue, window, &swapChainDesc, nullptr, nullptr, swapChain1.ReleaseAndGetAddressOf());
            if (FAILED(result) && swapChainDesc.Scaling == DXGI_SCALING_NONE)
            {
                swapChainDesc.Scaling = DXGI_SCALING_STRETCH;
                result = factory->CreateSwapChainForHwnd(graphicsQueue, window, &swapChainDesc, nullptr, nullptr, swapChain1.ReleaseAndGetAddressOf());
            }
            return result;
        };

        // Child surfaces never switch display modes. A rejected mode switch on a top-level
        // window does not imply that the same window rejects tearing.
        const auto tryMode = [&](bool modeSwitch)
        {
            const HRESULT result = create(modeSwitch, allowTearing);
            return FAILED(result) && allowTearing ? create(modeSwitch, false) : result;
        };
        // Only a decorated top-level window can own a display mode. Child surfaces and owned
        // popups ask for it first and are refused, which costs an extra CreateSwapChainForHwnd
        // plus the mode-switch warning in the log.
        const bool canOwnDisplayMode = !isChild && !isOwnedPopup;
        HRESULT hr = tryMode(canOwnDisplayMode);
        if (FAILED(hr) && canOwnDisplayMode)
        {
            hr = tryMode(false);
            if (SUCCEEDED(hr))
                NLS_LOG_WARNING("CreateNativeDX12Swapchain: exclusive display mode changes are unavailable for this window.");
        }

        if (FAILED(hr))
		{
			NLS_LOG_ERROR("CreateNativeDX12Swapchain: CreateSwapChainForHwnd failed with hr=" + std::to_string(hr));
			return nullptr;
		}

        const auto resolvedDesc = BuildResolvedDX12SwapchainDesc(desc, (swapChainDesc.Flags & kDxgiSwapChainFlagAllowTearing) != 0u);
        Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain3;
        swapChain1.As(&swapChain3);
		return std::make_shared<NativeDX12Swapchain>(swapChain3, device, resolvedDesc);
	}
#endif

	std::string_view NativeDX12Swapchain::GetDebugName() const
	{
		return "NativeDX12Swapchain";
	}

	const NLS::Render::SwapchainDesc& NativeDX12Swapchain::GetDesc() const
	{
		return m_desc;
	}

	uint32_t NativeDX12Swapchain::GetImageCount() const
	{
		return m_imageCount;
	}

	std::optional<NLS::Render::RHIAcquiredImage> NativeDX12Swapchain::AcquireNextImage(
		const std::shared_ptr<NLS::Render::RHISemaphore>& signalSemaphore,
		const std::shared_ptr<NLS::Render::RHIFence>& fence)
	{
		(void)fence;
#if defined(_WIN32)
		if (m_swapchain == nullptr)
			return std::nullopt;

		if (ShouldLogDx12FrameFlow())
		{
			NLS_LOG_INFO("NativeDX12Swapchain::AcquireNextImage: called");
		}

		const UINT currentIndex = m_swapchain->GetCurrentBackBufferIndex();
		if (ShouldLogDx12FrameFlow())
		{
			NLS_LOG_INFO(
				"NativeDX12Swapchain::AcquireNextImage: currentIndex=" +
				std::to_string(currentIndex) +
				" backbufferViews.size=" +
				std::to_string(m_backbufferViews.size()));
		}

		NLS::Render::RHIAcquiredImage image;
		image.imageIndex = currentIndex;
		image.imageView = GetBackbufferView(currentIndex);

		auto* nativeSemaphore = dynamic_cast<NativeDX12Semaphore*>(signalSemaphore.get());
		if (nativeSemaphore != nullptr && nativeSemaphore->GetFence() != nullptr)
		{
			if (!nativeSemaphore->SignalOnCpu())
			{
				NLS_LOG_ERROR("NativeDX12Swapchain::AcquireNextImage: failed to signal acquire semaphore");
			}
		}

		return image;
#else
		(void)signalSemaphore;
		return std::nullopt;
#endif
	}

	std::shared_ptr<NLS::Render::RHITextureView> NativeDX12Swapchain::GetBackbufferView(uint32_t index)
	{
#if defined(_WIN32)
		if (ShouldLogDx12FrameFlow())
		{
			NLS_LOG_INFO(
				"NativeDX12Swapchain::GetBackbufferView: index=" +
				std::to_string(index) +
				" backbufferViews.size=" +
				std::to_string(m_backbufferViews.size()) +
				" m_device=" +
				std::to_string(reinterpret_cast<uintptr_t>(m_device)) +
				" m_swapchain=" +
				std::to_string(reinterpret_cast<uintptr_t>(m_swapchain.Get())));
		}
		if (m_backbufferViews.empty() && m_device != nullptr && m_swapchain != nullptr)
		{
			if (ShouldLogDx12FrameFlow())
			{
				NLS_LOG_INFO("NativeDX12Swapchain::GetBackbufferView: calling RecreateBackbufferViews");
			}
			RecreateBackbufferViews();
			if (ShouldLogDx12FrameFlow())
			{
				NLS_LOG_INFO("NativeDX12Swapchain::GetBackbufferView: after RecreateBackbufferViews, size=" + std::to_string(m_backbufferViews.size()));
			}
		}
#endif

		if (index >= m_backbufferViews.size())
		{
			NLS_LOG_ERROR(
				"NativeDX12Swapchain::GetBackbufferView: index " +
				std::to_string(index) +
				" >= size " +
				std::to_string(m_backbufferViews.size()));
			return nullptr;
		}
		return m_backbufferViews[index];
	}

	bool NativeDX12Swapchain::SetExclusiveFullscreen(bool enabled, uint32_t refreshRateHz)
	{
	#if defined(_WIN32)
		if (m_swapchain == nullptr)
			return false;

		// A WARP device presents through the software rasterizer and has no display mode to own.
		// The request is refused for the same reason rather than attempting it and failing:
		// D3D12SwapChain.cpp "m_ExclusiveFullscreen = fullscreen && IsFullscreenAllowed() &&
		// !IsD3D12RunningOnWARP()".
		if (enabled)
		{
			// A software adapter has no display mode to own. IDXGIAdapter1 (not IDXGIAdapter) is
			// what reports the software flag, through DXGI_ADAPTER_DESC1.
			Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
			Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
			DXGI_ADAPTER_DESC1 adapterDesc{};
			if (m_device != nullptr &&
				SUCCEEDED(m_device->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) &&
				SUCCEEDED(dxgiDevice->GetAdapter(reinterpret_cast<IDXGIAdapter**>(adapter.GetAddressOf()))) &&
				SUCCEEDED(adapter->GetDesc1(&adapterDesc)) &&
				(adapterDesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u)
			{
				NLS_LOG_WARNING(
					"NativeDX12Swapchain::SetExclusiveFullscreen: the adapter is a software device, "
					"which cannot own the display mode; refusing the request.");
				return false;
			}
		}
		// ResizeTarget first: MSDN's guidance is that an application can resize the target
		// window without knowing the swap chain's display mode, so the mode is stated while the
		// swapchain is still windowed. Adjust does the same, in the same order
		// (D3D12SwapChain.cpp:506 then :509).
		DXGI_SWAP_CHAIN_DESC desc{};
		if (FAILED(m_swapchain->GetDesc(&desc)))
			return false;

		DXGI_MODE_DESC mode{};
		mode.Width = m_desc.width;
		mode.Height = m_desc.height;
		mode.RefreshRate.Numerator = refreshRateHz;
		mode.RefreshRate.Denominator = refreshRateHz != 0u ? 1u : 0u;
		mode.Format = desc.BufferDesc.Format;
		mode.ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER_UNSPECIFIED;
		mode.Scaling = DXGI_MODE_SCALING_UNSPECIFIED;

		if (FAILED(m_swapchain->ResizeTarget(&mode)))
		{
			NLS_LOG_ERROR(
				"NativeDX12Swapchain::SetExclusiveFullscreen: ResizeTarget failed for " +
				std::to_string(m_desc.width) + "x" + std::to_string(m_desc.height) +
				" @" + std::to_string(refreshRateHz) + "Hz");
			return false;
		}

		if (FAILED(m_swapchain->SetFullscreenState(enabled ? TRUE : FALSE, nullptr)))
		{
			NLS_LOG_ERROR(
				std::string("NativeDX12Swapchain::SetExclusiveFullscreen: SetFullscreenState failed; ") +
				(enabled ? "entering" : "leaving") + " exclusive fullscreen");
			return false;
		}

		// Re-calling ResizeTarget with a zeroed refresh rate is what MSDN
		// recommends, and then declines to do it because it forces the monitor's native rate
		// (case 975924). The same reasoning applies here, so the requested rate is kept.
		m_desc.exclusiveFullscreen = enabled;
		if (refreshRateHz != 0u)
			m_desc.refreshRateHz = refreshRateHz;
		return true;
	#else
		(void)enabled;
		(void)refreshRateHz;
		return false;
	#endif
	}

	bool NativeDX12Swapchain::Resize(uint32_t width, uint32_t height)
	{
		if (width == 0u || height == 0u)
			return false;

#if defined(_WIN32)
		if (m_swapchain != nullptr)
		{
			std::string backbufferReferenceCounts;
			for (size_t index = 0u; index < m_backbufferViews.size(); ++index)
			{
				const auto& view = m_backbufferViews[index];
				const long viewReferences = view.use_count();
				const long textureReferences = view != nullptr ? view->GetTexture().use_count() : 0;
				if (!backbufferReferenceCounts.empty())
					backbufferReferenceCounts += ",";
				backbufferReferenceCounts += std::to_string(index) + ":view=" +
					std::to_string(viewReferences) + ":texture=" + std::to_string(textureReferences);
			}
			ReleaseBackbufferViews();
			const HRESULT hr = m_swapchain->ResizeBuffers(
				m_imageCount,
				width,
				height,
				DXGI_FORMAT_R8G8B8A8_UNORM,
				m_swapchainFlags);
			if (FAILED(hr))
			{
				NLS_LOG_ERROR(
					"NativeDX12Swapchain::Resize: ResizeBuffers failed with hr=" +
					std::to_string(hr) +
					" requested=" +
					std::to_string(width) + "x" + std::to_string(height) +
					" flags=" + std::to_string(m_swapchainFlags) +
					" backbufferRefs={" + backbufferReferenceCounts + "}");
				RecreateBackbufferViews();
				return false;
			}
		}
#endif
		m_desc.width = width;
		m_desc.height = height;
		RecreateBackbufferViews();
		return true;
	}

	NLS::Render::NativeHandle NativeDX12Swapchain::GetNativeSwapchainHandle()
	{
#if defined(_WIN32)
		return { NLS::Render::BackendType::DX12, m_swapchain.Get() };
#else
		return {};
#endif
	}

	void NativeDX12Swapchain::ReleaseBackbufferViews()
	{
		m_backbufferViews.clear();
#if defined(_WIN32)
		m_rtvHeap.Reset();
#endif
	}

	void NativeDX12Swapchain::RecreateBackbufferViews()
	{
		ReleaseBackbufferViews();
#if defined(_WIN32)
		if (m_device == nullptr || m_swapchain == nullptr)
			return;

		DXGI_SWAP_CHAIN_DESC1 swapchainDesc{};
		if (FAILED(m_swapchain->GetDesc1(&swapchainDesc)))
		{
			NLS_LOG_ERROR("NativeDX12Swapchain::RecreateBackbufferViews: failed to query swapchain desc.");
			return;
		}
			// Creation can retry with fewer flags after an adapter rejects the requested configuration.
			// ResizeBuffers must use the flags of the live swapchain, not reconstruct the original request.
			m_swapchainFlags = swapchainDesc.Flags;

		const DXGI_FORMAT backbufferFormat = swapchainDesc.Format == DXGI_FORMAT_UNKNOWN
			? DXGI_FORMAT_R8G8B8A8_UNORM
			: swapchainDesc.Format;
		const uint32_t backbufferWidth = swapchainDesc.Width != 0 ? swapchainDesc.Width : m_desc.width;
		const uint32_t backbufferHeight = swapchainDesc.Height != 0 ? swapchainDesc.Height : m_desc.height;
		const uint32_t backbufferCount = swapchainDesc.BufferCount != 0 ? swapchainDesc.BufferCount : m_imageCount;

		m_imageCount = backbufferCount;
		m_desc.width = backbufferWidth;
		m_desc.height = backbufferHeight;
		m_desc.imageCount = backbufferCount;

		D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
		heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		heapDesc.NumDescriptors = backbufferCount;
		heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

		HRESULT hr = m_device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_rtvHeap));
		if (FAILED(hr))
		{
			NLS_LOG_ERROR("NativeDX12Swapchain::RecreateBackbufferViews: CreateDescriptorHeap failed with hr=" + std::to_string(hr));
			return;
		}

		D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
		const UINT rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

		for (uint32_t i = 0; i < backbufferCount; ++i)
		{
			Microsoft::WRL::ComPtr<ID3D12Resource> backbuffer;
			hr = m_swapchain->GetBuffer(i, IID_PPV_ARGS(&backbuffer));
			if (FAILED(hr) || backbuffer == nullptr)
			{
				NLS_LOG_ERROR(
					"NativeDX12Swapchain::RecreateBackbufferViews: GetBuffer failed for index=" +
					std::to_string(i) +
					" hr=" +
					std::to_string(hr));
				continue;
			}

			const UINT64 firstMessage = GetDx12StoredMessageCount(m_device);
			m_device->CreateRenderTargetView(backbuffer.Get(), nullptr, rtvHandle);
			LogDx12DebugMessagesSince(
				m_device,
				firstMessage,
				"NativeDX12Swapchain::RecreateBackbufferViews: CreateRenderTargetView index=" +
				std::to_string(i));

			auto view = std::make_shared<NativeDX12BackbufferView>(
				backbuffer,
				rtvHandle,
				backbufferFormat,
				backbufferWidth,
				backbufferHeight);
			m_backbufferViews.push_back(view);

			rtvHandle.ptr += rtvDescriptorSize;
		}
#endif
	}
}
