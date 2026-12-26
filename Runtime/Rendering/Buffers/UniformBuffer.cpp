#include "Rendering/Buffers/UniformBuffer.h"
#include "Debug/Assertion.h"
#include "Debug/Logger.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIDevice.h"

#include <cstring>

namespace NLS::Render
{
namespace
{
	thread_local ScopedUniformBufferSnapshotBatch* g_snapshotBatch = nullptr;
	constexpr uint64_t kSnapshotPageSize = 64u * 1024u;
	constexpr uint64_t kSnapshotAlignment = 256u;
	constexpr size_t kUniformBufferAlignment = 16u;

	size_t AlignUniformBufferSize(const size_t size)
	{
		return (size + kUniformBufferAlignment - 1u) / kUniformBufferAlignment * kUniformBufferAlignment;
	}

	void UpdateShadowData(std::vector<uint8_t>& shadowData, size_t bufferSize, const void* data, uint32_t size, size_t offset)
	{
		if (data == nullptr || size == 0)
			return;

		NLS_ASSERT(offset + size <= bufferSize, "UniformBuffer shadow update exceeds allocated range.");
		if (shadowData.size() < bufferSize)
			shadowData.resize(bufferSize, 0u);

		std::memcpy(shadowData.data() + offset, data, size);
	}

	std::shared_ptr<NLS::Render::RHIDevice> TryGetExplicitDevice()
	{
		auto* driver = NLS::Render::TryGetLocatedDriver();
		if (driver == nullptr)
			return nullptr;
		return NLS::Render::DriverRendererAccess::GetExplicitDevice(*driver);
	}
}

ScopedUniformBufferSnapshotBatch::ScopedUniformBufferSnapshotBatch()
    : m_previous(g_snapshotBatch), m_device(TryGetExplicitDevice())
{
    g_snapshotBatch = this;
}

ScopedUniformBufferSnapshotBatch::~ScopedUniformBufferSnapshotBatch()
{
    g_snapshotBatch = m_previous;
}

ExplicitUniformBufferSnapshot ScopedUniformBufferSnapshotBatch::Allocate(
    const std::shared_ptr<RHIDevice>& device,
    const std::vector<uint8_t>& data,
    const std::string& debugName)
{
    if (m_failed || device == nullptr || device != m_device || data.empty() || data.size() > kSnapshotPageSize)
        return {};

    const auto allocationSize = (static_cast<uint64_t>(data.size()) + kSnapshotAlignment - 1u) &
        ~(kSnapshotAlignment - 1u);
    bool createdBuffer = false;
    if (m_page == nullptr || allocationSize > kSnapshotPageSize - m_cursor)
    {
        RHIBufferDesc desc;
        desc.size = kSnapshotPageSize;
        desc.usage = BufferUsageFlags::Uniform;
        desc.memoryUsage = MemoryUsage::CPUToGPU;
        desc.debugName = "ImmutableUniformSnapshotPage";
        m_page = device->CreateBuffer(desc);
        m_cursor = 0u;
        createdBuffer = true;
        if (m_page == nullptr)
        {
            m_failed = true;
            return {};
        }
    }

    RHIBufferUploadDesc uploadDesc;
    uploadDesc.data = data.data();
    uploadDesc.dataSize = data.size();
    uploadDesc.destinationOffset = m_cursor;
    uploadDesc.debugName = debugName;
    if (!m_page->UpdateData(uploadDesc).Succeeded())
    {
        m_failed = true;
        m_page.reset();
        return {};
    }

    ExplicitUniformBufferSnapshot snapshot{ m_page, m_cursor, createdBuffer };
    m_cursor += allocationSize;
    return snapshot;
}

UniformBuffer::UniformBuffer(
    size_t p_size,
    uint32_t p_bindingPoint,
    uint32_t p_offset,
    EAccessSpecifier p_accessSpecifier)
{
    (void)p_bindingPoint;
    (void)p_offset;
    (void)p_accessSpecifier;
    m_size = p_size;
    m_shadowData.resize(m_size, 0u);
    NLS::Render::RHIBufferDesc desc;
    desc.size = AlignUniformBufferSize(p_size);
    desc.usage = NLS::Render::BufferUsageFlags::Uniform;
    desc.memoryUsage = NLS::Render::MemoryUsage::CPUToGPU;
    desc.debugName = "UniformBuffer";

    auto device = TryGetExplicitDevice();
    if (device != nullptr)
    {
        m_explicitBuffer = device->CreateBuffer(desc);
    }
}

UniformBuffer::~UniformBuffer()
{
    m_explicitBuffer.reset();
}

void UniformBuffer::_SetSubData(const void* p_data, uint32_t size, size_t p_offset)
{
    UpdateShadowData(m_shadowData, m_size, p_data, size, p_offset);
    // Note: m_explicitBuffer updates would need proper GPU upload mechanism (staging buffer)
}

void UniformBuffer::_SetSubData(const void* p_data, uint32_t size, std::reference_wrapper<size_t> p_offsetInOut)
{
    size_t dataSize = size;
    UpdateShadowData(m_shadowData, m_size, p_data, static_cast<uint32_t>(dataSize), p_offsetInOut.get());
    p_offsetInOut.get() += dataSize;
}

void UniformBuffer::SetRawData(const void* p_data, uint32_t size, size_t p_offset)
{
    _SetSubData(p_data, size, p_offset);
}

ExplicitUniformBufferSnapshot UniformBuffer::CreateExplicitSnapshot(const std::string& debugName) const
{
    if (g_snapshotBatch != nullptr)
    {
        auto snapshot = g_snapshotBatch->Allocate(TryGetExplicitDevice(), m_shadowData, debugName);
        if (snapshot.buffer != nullptr)
            return snapshot;
    }
    auto buffer = CreateExplicitSnapshotBuffer(debugName);
    const bool createdBuffer = buffer != nullptr;
    return { std::move(buffer), 0u, createdBuffer };
}

std::shared_ptr<NLS::Render::RHIBuffer> UniformBuffer::CreateExplicitSnapshotBuffer(const std::string& debugName) const
{
    if (m_size == 0)
        return nullptr;

    NLS::Render::RHIBufferDesc desc;
    desc.size = AlignUniformBufferSize(m_size);
    desc.usage = NLS::Render::BufferUsageFlags::Uniform;
    desc.memoryUsage = NLS::Render::MemoryUsage::CPUToGPU;
    desc.debugName = debugName.empty() ? "UniformBufferSnapshot" : debugName;

    auto device = TryGetExplicitDevice();
    if (device != nullptr)
    {
        if (m_shadowData.empty())
            return device->CreateBuffer(desc);

        NLS::Render::RHIBufferUploadDesc uploadDesc;
        uploadDesc.data = m_shadowData.data();
        uploadDesc.dataSize = m_shadowData.size();
        uploadDesc.debugName = desc.debugName + "InitialUpload";
        return device->CreateBuffer(desc, uploadDesc);
    }
    return nullptr;
}

}
