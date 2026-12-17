#pragma once

#include "Rendering/Buffers/ShaderStorageBuffer.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIDevice.h"

namespace
{
	std::shared_ptr<NLS::Render::RHIDevice> GetExplicitDeviceForSSBO()
	{
		auto& driver = NLS::Render::RequireLocatedDriver("ShaderStorageBuffer");
		return NLS::Render::DriverRendererAccess::GetExplicitDevice(driver);
	}
}

namespace NLS::Render
{
	template<typename T>
	inline void ShaderStorageBuffer::SendBlocks(T* p_data, size_t p_size)
	{
		if (p_data == nullptr || p_size == 0)
			return;

		auto device = GetExplicitDeviceForSSBO();
		if (device == nullptr)
			return;

		m_explicitBuffer.reset();

		NLS::Render::RHIBufferDesc desc;
		desc.size = p_size;
		desc.usage = NLS::Render::BufferUsageFlags::Storage;
		desc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
		desc.debugName = "ShaderStorageBuffer";

		NLS::Render::RHIBufferUploadDesc uploadDesc;
		uploadDesc.data = p_data;
		uploadDesc.dataSize = p_size;
		uploadDesc.debugName = "ShaderStorageBufferInitialUpload";
		m_explicitBuffer = device->CreateBuffer(desc, uploadDesc);
		m_currentSize = p_size;
	}
}
