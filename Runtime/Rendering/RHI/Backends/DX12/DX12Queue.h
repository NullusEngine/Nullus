#pragma once

#include <string>
#include <string_view>

#include "Rendering/RHI/Core/RHISwapchain.h"

struct ID3D12CommandQueue;
struct ID3D12Device;

namespace NLS::Render
{
	class NativeDX12Queue final : public NLS::Render::RHIQueue
	{
	public:
		NativeDX12Queue(
			ID3D12Device* device,
			ID3D12CommandQueue* queue,
			NLS::Render::QueueType queueType,
			const std::string& debugName);
		~NativeDX12Queue() override;

		std::string_view GetDebugName() const override;
		NLS::Render::QueueType GetType() const override;
		void Submit(const NLS::Render::RHISubmitDesc& submitDesc) override;
		void Present(const NLS::Render::RHIPresentDesc& presentDesc) override;
		NLS::Render::RHIQueueOperationResult SubmitChecked(
			const NLS::Render::RHISubmitDesc& submitDesc) override;
		NLS::Render::RHIQueueOperationResult PresentChecked(
			const NLS::Render::RHIPresentDesc& presentDesc) override;

	private:
			NLS::Render::RHIQueueOperationResult SubmitOnSubmitLane(
				const NLS::Render::RHISubmitDesc& submitDesc);
			NLS::Render::RHIQueueOperationResult PresentOnSubmitLane(
				const NLS::Render::RHIPresentDesc& presentDesc);

		ID3D12Device* m_device = nullptr;
		ID3D12CommandQueue* m_queue = nullptr;
		NLS::Render::QueueType m_queueType = NLS::Render::QueueType::Graphics;
		std::string m_debugName;
	};
}
