#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include "Rendering/RHI/Backends/DX12/DX12Access.h"
#include "Rendering/RHI/Backends/DX12/DX12PipelineLayoutUtils.h"
#include "Rendering/RHI/Core/RHIPipeline.h"

struct ID3D12Device;
struct ID3D12PipelineState;
struct ID3D12RootSignature;

#if defined(_WIN32)
#include <d3d12.h>
#include <wrl/client.h>
#undef CreateSemaphore
#endif

namespace NLS::Render
{
	class NativeDX12PipelineLayout final
		: public NLS::Render::RHIPipelineLayout
		, public IDX12PipelineLayoutAccess
	{
	public:
		explicit NativeDX12PipelineLayout(ID3D12Device* device, NLS::Render::RHIPipelineLayoutDesc desc);
		~NativeDX12PipelineLayout() override;

		std::string_view GetDebugName() const override;
		const NLS::Render::RHIPipelineLayoutDesc& GetDesc() const override;
		bool IsValid() const;
#if defined(_WIN32)
		ID3D12RootSignature* GetRootSignature() const override;
#endif
		const std::vector<NLS::Render::DX12DescriptorTableDesc>& GetDescriptorTables() const override;
		uint32_t GetPushConstantRootParameterOffset() const override;
		const std::vector<NLS::Render::DX12PushConstantRootParameterDesc>& GetPushConstantRootParameters() const override;

	private:
		ID3D12Device* m_device = nullptr;
		NLS::Render::RHIPipelineLayoutDesc m_desc;
#if defined(_WIN32)
		Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSignature;
#endif
		std::vector<NLS::Render::DX12DescriptorTableDesc> m_descriptorTables;
		uint32_t m_pushConstantRootParameterOffset = 0u;
		std::vector<NLS::Render::DX12PushConstantRootParameterDesc> m_pushConstantRootParameters;
	};

	class NativeDX12ShaderModule final : public NLS::Render::RHIShaderModule
	{
	public:
		explicit NativeDX12ShaderModule(NLS::Render::RHIShaderModuleDesc desc);

		std::string_view GetDebugName() const override;
		const NLS::Render::RHIShaderModuleDesc& GetDesc() const override;

	private:
		NLS::Render::RHIShaderModuleDesc m_desc;
	};

	class NativeDX12GraphicsPipeline final
		: public NLS::Render::RHIGraphicsPipeline
		, public IDX12GraphicsPipelineAccess
	{
	public:
		explicit NativeDX12GraphicsPipeline(ID3D12Device* device, NLS::Render::RHIGraphicsPipelineDesc desc);
		~NativeDX12GraphicsPipeline() override;

		std::string_view GetDebugName() const override;
		const NLS::Render::RHIGraphicsPipelineDesc& GetDesc() const override;
		bool IsValid() const;
#if defined(_WIN32)
		ID3D12PipelineState* GetPipelineState() const override;
		ID3D12RootSignature* GetRootSignature() const override;
#endif

	private:
		void CreateDefaultRootSignature();
		void CreatePipelineState();

		ID3D12Device* m_device = nullptr;
		NLS::Render::RHIGraphicsPipelineDesc m_desc;
#if defined(_WIN32)
		ID3D12RootSignature* m_rootSignature = nullptr;
		ID3D12PipelineState* m_pipelineState = nullptr;
#endif
	};

	class NativeDX12ComputePipeline final : public NLS::Render::RHIComputePipeline
		, public IDX12ComputePipelineAccess
	{
	public:
		explicit NativeDX12ComputePipeline(ID3D12Device* device, NLS::Render::RHIComputePipelineDesc desc);
		~NativeDX12ComputePipeline() override;

		std::string_view GetDebugName() const override;
		const NLS::Render::RHIComputePipelineDesc& GetDesc() const override;
		bool IsValid() const;
#if defined(_WIN32)
		ID3D12PipelineState* GetPipelineState() const override;
		ID3D12RootSignature* GetRootSignature() const override;
#endif

	private:
		void CreatePipelineState();

		ID3D12Device* m_device = nullptr;
		NLS::Render::RHIComputePipelineDesc m_desc;
#if defined(_WIN32)
		ID3D12RootSignature* m_rootSignature = nullptr;
		ID3D12PipelineState* m_pipelineState = nullptr;
#endif
	};
}
