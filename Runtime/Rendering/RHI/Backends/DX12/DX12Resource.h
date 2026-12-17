#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "RenderDef.h"
#include "Rendering/RHI/Core/RHIResource.h"

#if defined(_WIN32)
#include <wrl/client.h>
#endif

struct ID3D12CommandQueue;
struct ID3D12Device;
struct ID3D12Resource;

#if defined(_WIN32)
#include <d3d12.h>
#include <wrl/client.h>
#undef CreateSemaphore
#endif

namespace NLS::Render
{
	class UploadBackend;
}

namespace NLS::Render
{
#if defined(_WIN32)
		NLS_RENDER_API bool BeginDX12InitialBufferUploadBatch(
			ID3D12Device* device, ID3D12CommandQueue* queue, const std::vector<uint64_t>& bufferSizes,
			struct DX12InitialUploadCommandObjects* commandObjects);
	NLS_RENDER_API bool EndDX12InitialBufferUploadBatch();
	NLS_RENDER_API bool BeginDX12InitialTextureUploadBatch(ID3D12Device* device, ID3D12CommandQueue* queue);
	NLS_RENDER_API bool EndDX12InitialTextureUploadBatch();
	// Submitted initial-upload batches stay in flight so the caller can keep
	// decoding and recording the next batch instead of waiting on a fence after
	// every submission. WaitForDX12InitialUploads drains them and reports how
	// many batches failed.
	NLS_RENDER_API bool HasPendingDX12InitialUploads(ID3D12Device* device = nullptr);
	NLS_RENDER_API size_t GetPendingDX12InitialUploadStagingBytes(ID3D12Device* device = nullptr);
	NLS_RENDER_API size_t WaitForDX12InitialUploads(ID3D12Device* device = nullptr);
		struct DX12InitialUploadCommandObjects final
	{
		std::mutex mutex;
			Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
			Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
			std::mutex bufferHeapMutex;
			Microsoft::WRL::ComPtr<ID3D12Heap> currentBufferHeap;
			uint64_t currentBufferHeapOffset = 0u;
			uint64_t currentBufferHeapSize = 0u;
	};
#else
	struct DX12InitialUploadCommandObjects;
#endif

	class NativeDX12Buffer final : public NLS::Render::RHIBuffer
	{
	public:
		NativeDX12Buffer(
			ID3D12Device* device,
			ID3D12CommandQueue* graphicsQueue,
			DX12InitialUploadCommandObjects* initialUploadCommandObjects,
			const NLS::Render::RHIBufferDesc& desc,
			const NLS::Render::RHIBufferUploadDesc& uploadDesc);
		~NativeDX12Buffer() override;

		std::string_view GetDebugName() const override;
		const NLS::Render::RHIBufferDesc& GetDesc() const override;
		NLS::Render::ResourceState GetState() const override;
		void SetState(NLS::Render::ResourceState state);
		uint64_t GetGPUAddress() const override;
		NLS::Render::RHIUpdateResult UpdateData(
			const NLS::Render::RHIBufferUploadDesc& uploadDesc) override;
		NLS::Render::NativeHandle GetNativeBufferHandle() override;

	private:
		ID3D12Device* m_device = nullptr;
		ID3D12CommandQueue* m_graphicsQueue = nullptr;
		NLS::Render::RHIBufferDesc m_desc{};
		NLS::Render::ResourceState m_state = NLS::Render::ResourceState::Unknown;
		bool m_valid = false;
#if defined(_WIN32)
			Microsoft::WRL::ComPtr<ID3D12Resource> m_resource;
			Microsoft::WRL::ComPtr<ID3D12Heap> m_placementHeap;
		void* m_persistentlyMappedUploadData = nullptr;
#endif
	};

	class NativeDX12Texture final : public NLS::Render::RHITexture
	{
	public:
		NativeDX12Texture(
			ID3D12Device* device,
			const NLS::Render::RHITextureDesc& desc,
			const NLS::Render::RHITextureUploadDesc& uploadDesc);
		~NativeDX12Texture() override;

		std::string_view GetDebugName() const override;
		const NLS::Render::RHITextureDesc& GetDesc() const override;
		NLS::Render::ResourceState GetState() const override;
		void SetState(NLS::Render::ResourceState state);
		bool HasPartialStateDirty() const;
		void MarkPartialStateDirty();
		NLS::Render::NativeHandle GetNativeImageHandle() override;
#if defined(_WIN32)
		ID3D12Resource* GetResource() const;
		static DXGI_FORMAT ToDxgiFormat(NLS::Render::TextureFormat format);
#endif

	private:
		ID3D12Device* m_device = nullptr;
		NLS::Render::RHITextureDesc m_desc{};
		NLS::Render::ResourceState m_state = NLS::Render::ResourceState::Unknown;
		bool m_partialStateDirty = false;
#if defined(_WIN32)
		Microsoft::WRL::ComPtr<ID3D12Resource> m_resource;
#endif
	};

	class NativeDX12TextureView final : public NLS::Render::RHITextureView
	{
	public:
		NativeDX12TextureView(
			ID3D12Device* device,
			const std::shared_ptr<NLS::Render::RHITexture>& texture,
			const NLS::Render::RHITextureViewDesc& desc);
		~NativeDX12TextureView() override;

		std::string_view GetDebugName() const override;
		const NLS::Render::RHITextureViewDesc& GetDesc() const override;
		const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override;
		NLS::Render::NativeHandle GetNativeRenderTargetView() override;
		NLS::Render::NativeHandle GetNativeDepthStencilView() override;
		NLS::Render::NativeHandle GetNativeDepthStencilView(
			NLS::Render::RHIDepthStencilViewAccess access) override;
		NLS::Render::NativeHandle GetNativeShaderResourceView() override;
#if defined(_WIN32)
		D3D12_GPU_DESCRIPTOR_HANDLE GetGPUDescriptorHandle() const;
		ID3D12Resource* GetResource() const;
#endif

	private:
		ID3D12Device* m_device = nullptr;
		std::shared_ptr<NLS::Render::RHITexture> m_texture;
		NLS::Render::RHITextureViewDesc m_desc{};
#if defined(_WIN32)
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
		std::mutex m_readOnlyDepthStencilDsvMutex;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_readOnlyDepthStencilDsvHeap;
		D3D12_CPU_DESCRIPTOR_HANDLE m_srvHandle = {};
		D3D12_CPU_DESCRIPTOR_HANDLE m_rtvHandle = {};
		D3D12_CPU_DESCRIPTOR_HANDLE m_dsvHandle = {};
		D3D12_CPU_DESCRIPTOR_HANDLE m_readOnlyDepthStencilDsvHandle = {};
		bool m_hasSrv = false;
#endif
	};

	class NativeDX12Sampler final : public NLS::Render::RHISampler
	{
	public:
		NativeDX12Sampler(ID3D12Device* device, const NLS::Render::SamplerDesc& desc, const std::string& debugName);

		std::string_view GetDebugName() const override;
		const NLS::Render::SamplerDesc& GetDesc() const override;
		NLS::Render::NativeHandle GetNativeSamplerHandle() override;

	private:
		NLS::Render::SamplerDesc m_desc{};
		std::string m_debugName;
	};

	NLS_RENDER_API std::shared_ptr<NLS::Render::RHITexture> CreateNativeDX12Texture(
		ID3D12Device* device,
		ID3D12CommandQueue* graphicsQueue,
		DX12InitialUploadCommandObjects* initialUploadCommandObjects,
		const NLS::Render::RHITextureDesc& desc,
		const NLS::Render::RHITextureUploadDesc& uploadDesc);
	NLS_RENDER_API NLS::Render::RHIUpdateResult UpdateNativeDX12Texture(
		ID3D12Device* device,
		ID3D12CommandQueue* graphicsQueue,
		DX12InitialUploadCommandObjects* initialUploadCommandObjects,
		const NLS::Render::RHITextureUpdateDesc& desc);
	NLS_RENDER_API std::shared_ptr<NLS::Render::UploadBackend> CreateDX12UploadBackend(
		ID3D12Device* device);
}
