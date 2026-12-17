#include "Rendering/Buffers/Framebuffer.h"
#include "Debug/Logger.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIDevice.h"

#include <utility>

namespace
{
	constexpr size_t kMaxRetiredFramebufferResourceSets = 16u;

	bool SameOptimizedColorClearValue(
		const NLS::Render::RHITextureDesc::OptimizedClearValue& left,
		const NLS::Render::RHITextureDesc::OptimizedClearValue& right)
	{
		return left.enabled == right.enabled &&
			left.color[0] == right.color[0] &&
			left.color[1] == right.color[1] &&
			left.color[2] == right.color[2] &&
			left.color[3] == right.color[3];
	}

		NLS::Render::RHITextureDesc CreateColorTextureDesc(
			uint32_t width,
			uint32_t height,
			NLS::Render::TextureColorSpace colorSpace,
        NLS::Render::TextureFormat colorFormat,
			const NLS::Render::RHITextureDesc::OptimizedClearValue& optimizedClearValue)
	{
		NLS::Render::RHITextureDesc desc{};
		desc.extent.width = width;
		desc.extent.height = height;
		desc.extent.depth = 1;
			desc.dimension = NLS::Render::TextureDimension::Texture2D;
            desc.format = colorFormat;
			desc.colorSpace = colorSpace;
		desc.usage = NLS::Render::TextureUsageFlags::Sampled | NLS::Render::TextureUsageFlags::ColorAttachment;
		desc.optimizedClearValue = optimizedClearValue;
		desc.debugName = "FramebufferColorTexture";
		return desc;
	}

	NLS::Render::RHITextureDesc CreateDepthTextureDesc(uint32_t width, uint32_t height)
	{
		NLS::Render::RHITextureDesc desc{};
		desc.extent.width = width;
		desc.extent.height = height;
		desc.extent.depth = 1;
		desc.dimension = NLS::Render::TextureDimension::Texture2D;
		desc.format = NLS::Render::TextureFormat::Depth24Stencil8;
		desc.usage = NLS::Render::TextureUsageFlags::DepthStencilAttachment | NLS::Render::TextureUsageFlags::Sampled;
		desc.optimizedClearValue = NLS::Render::RHITextureDesc::OptimizedClearValue::DepthStencil();
		desc.debugName = "FramebufferDepthTexture";
		return desc;
	}
}

bool NLS::Render::Framebuffer::RetiredResourceSet::HasResources() const
{
	return colorTexture != nullptr ||
		depthStencilTexture != nullptr ||
		colorView != nullptr ||
		depthStencilView != nullptr;
}

void NLS::Render::Framebuffer::RetiredResourceSet::Reset()
{
	colorView.reset();
	depthStencilView.reset();
	colorTexture.reset();
	depthStencilTexture.reset();
}

NLS::Render::Framebuffer::Framebuffer(
	uint16_t p_width,
	uint16_t p_height,
    NLS::Render::TextureColorSpace colorSpace,
    NLS::Render::TextureFormat colorFormat)
    : m_colorSpace(colorSpace)
    , m_colorFormat(colorFormat)
{
	if (p_width == 0u || p_height == 0u)
		return;

	auto& driver = NLS::Render::RequireLocatedDriver("Framebuffer constructor");
	auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(driver);
	if (device == nullptr)
	{
		NLS_LOG_WARNING("Framebuffer: Explicit RHI device not available");
		return;
	}

		m_explicitRenderTexture = device->CreateTexture(CreateColorTextureDesc(
			p_width,
			p_height,
			m_colorSpace,
        m_colorFormat,
			m_colorOptimizedClearValue));
	if (m_explicitRenderTexture == nullptr)
	{
		NLS_LOG_WARNING("Framebuffer: Failed to create color texture");
		return;
	}

	m_explicitDepthStencilTexture = device->CreateTexture(CreateDepthTextureDesc(p_width, p_height));
	if (m_explicitDepthStencilTexture == nullptr)
	{
		NLS_LOG_WARNING("Framebuffer: Failed to create depth texture");
		Release();
		return;
	}

	m_width = p_width;
	m_height = p_height;
}

NLS::Render::Framebuffer::~Framebuffer()
{
	Release();
}

void NLS::Render::Framebuffer::Release()
{
	std::scoped_lock lock(m_resourceMutex);
	ResetCurrentResources();
	for (auto& resourceSet : m_retiredResourceSets)
		resourceSet.Reset();
	m_retiredResourceSets.clear();
}

void NLS::Render::Framebuffer::ResetCurrentResources()
{
	m_explicitRenderTextureView.reset();
	m_explicitDepthStencilTextureView.reset();
	m_explicitRenderTexture.reset();
	m_explicitDepthStencilTexture.reset();
}

void NLS::Render::Framebuffer::RetireCurrentResources()
{
	RetiredResourceSet resourceSet;
	resourceSet.colorTexture = std::move(m_explicitRenderTexture);
	resourceSet.depthStencilTexture = std::move(m_explicitDepthStencilTexture);
	resourceSet.colorView = std::move(m_explicitRenderTextureView);
	resourceSet.depthStencilView = std::move(m_explicitDepthStencilTextureView);

	if (resourceSet.HasResources())
		m_retiredResourceSets.push_back(std::move(resourceSet));
}

void NLS::Render::Framebuffer::PruneRetiredResources()
{
	while (m_retiredResourceSets.size() > kMaxRetiredFramebufferResourceSets)
	{
		m_retiredResourceSets.front().Reset();
		m_retiredResourceSets.pop_front();
	}
}

void NLS::Render::Framebuffer::Resize(uint16_t p_width, uint16_t p_height, bool p_forceUpdate)
{
	std::scoped_lock lock(m_resourceMutex);
	ResizeLocked(p_width, p_height, p_forceUpdate);
}

void NLS::Render::Framebuffer::ResizeLocked(uint16_t p_width, uint16_t p_height, bool p_forceUpdate)
{
	if (!p_forceUpdate && p_width == m_width && p_height == m_height)
		return;

	if (p_width == 0u || p_height == 0u)
	{
		RetireCurrentResources();
		m_width = p_width;
		m_height = p_height;
		return;
	}

	auto& driver = NLS::Render::RequireLocatedDriver("Framebuffer::Resize");
	auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(driver);
	if (device == nullptr)
	{
		NLS_LOG_WARNING("Framebuffer::Resize: Explicit RHI device not available");
		return;
	}

		auto nextColorTexture = device->CreateTexture(CreateColorTextureDesc(
			p_width,
			p_height,
			m_colorSpace,
        m_colorFormat,
			m_colorOptimizedClearValue));
	if (nextColorTexture == nullptr)
	{
		NLS_LOG_WARNING("Framebuffer::Resize: Failed to recreate color texture");
		PruneRetiredResources();
		return;
	}

	auto nextDepthStencilTexture = device->CreateTexture(CreateDepthTextureDesc(p_width, p_height));
	if (nextDepthStencilTexture == nullptr)
	{
		NLS_LOG_WARNING("Framebuffer::Resize: Failed to recreate depth texture");
		PruneRetiredResources();
		return;
	}

	RetireCurrentResources();
	m_explicitRenderTexture = std::move(nextColorTexture);
	m_explicitDepthStencilTexture = std::move(nextDepthStencilTexture);
	m_width = p_width;
	m_height = p_height;
	PruneRetiredResources();
}

void NLS::Render::Framebuffer::SetOptimizedColorClearValue(float r, float g, float b, float a)
{
	std::scoped_lock lock(m_resourceMutex);
	const auto clearValue = NLS::Render::RHITextureDesc::OptimizedClearValue::Color(r, g, b, a);

	if (SameOptimizedColorClearValue(m_colorOptimizedClearValue, clearValue))
		return;

	m_colorOptimizedClearValue = clearValue;
	if (m_explicitRenderTexture != nullptr)
		ResizeLocked(m_width, m_height, true);
}

std::shared_ptr<NLS::Render::RHITexture> NLS::Render::Framebuffer::GetExplicitTextureHandle() const
{
	std::scoped_lock lock(m_resourceMutex);
	return m_explicitRenderTexture;
}

std::shared_ptr<NLS::Render::RHITexture> NLS::Render::Framebuffer::GetExplicitDepthStencilTextureHandle() const
{
	std::scoped_lock lock(m_resourceMutex);
	return m_explicitDepthStencilTexture;
}

NLS::Render::Framebuffer::ExplicitResourceSnapshot
NLS::Render::Framebuffer::CaptureExplicitResourceSnapshot(
	const std::string& colorViewDebugName,
	const std::string& depthStencilViewDebugName) const
{
	std::scoped_lock lock(m_resourceMutex);
	ExplicitResourceSnapshot snapshot;
	snapshot.colorTexture = m_explicitRenderTexture;
	snapshot.depthStencilTexture = m_explicitDepthStencilTexture;
	snapshot.colorView = GetOrCreateExplicitColorViewLocked(colorViewDebugName);
	snapshot.depthStencilView = GetOrCreateExplicitDepthStencilViewLocked(depthStencilViewDebugName);
	return snapshot;
}

std::shared_ptr<NLS::Render::RHITextureView> NLS::Render::Framebuffer::GetOrCreateExplicitColorView(const std::string& debugName) const
{
	std::scoped_lock lock(m_resourceMutex);
	return GetOrCreateExplicitColorViewLocked(debugName);
}

std::shared_ptr<NLS::Render::RHITextureView> NLS::Render::Framebuffer::GetOrCreateExplicitColorViewLocked(const std::string& debugName) const
{
	if (m_explicitRenderTexture == nullptr)
		return nullptr;

	if (m_explicitRenderTextureView != nullptr)
		return m_explicitRenderTextureView;

	auto& driver = NLS::Render::RequireLocatedDriver("Framebuffer::GetOrCreateExplicitColorView");
	auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(driver);
	if (device == nullptr)
		return nullptr;

		NLS::Render::RHITextureViewDesc viewDesc{};
		viewDesc.format = m_explicitRenderTexture->GetDesc().format;
		viewDesc.colorSpace = m_explicitRenderTexture->GetDesc().colorSpace;
	viewDesc.viewType = NLS::Render::TextureViewType::Texture2D;
	viewDesc.debugName = debugName.empty() ? "FramebufferColorView" : debugName;

	m_explicitRenderTextureView = device->CreateTextureView(m_explicitRenderTexture, viewDesc);
	return m_explicitRenderTextureView;
}

std::shared_ptr<NLS::Render::RHITextureView> NLS::Render::Framebuffer::GetOrCreateExplicitDepthStencilView(const std::string& debugName) const
{
	std::scoped_lock lock(m_resourceMutex);
	return GetOrCreateExplicitDepthStencilViewLocked(debugName);
}

std::shared_ptr<NLS::Render::RHITextureView> NLS::Render::Framebuffer::GetOrCreateExplicitDepthStencilViewLocked(const std::string& debugName) const
{
	if (m_explicitDepthStencilTexture == nullptr)
		return nullptr;

	if (m_explicitDepthStencilTextureView != nullptr)
		return m_explicitDepthStencilTextureView;

	auto& driver = NLS::Render::RequireLocatedDriver("Framebuffer::GetOrCreateExplicitDepthStencilView");
	auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(driver);
	if (device == nullptr)
		return nullptr;

	NLS::Render::RHITextureViewDesc viewDesc{};
	viewDesc.format = m_explicitDepthStencilTexture->GetDesc().format;
	viewDesc.viewType = NLS::Render::TextureViewType::Texture2D;
	viewDesc.debugName = debugName.empty() ? "FramebufferDepthView" : debugName;

	m_explicitDepthStencilTextureView = device->CreateTextureView(m_explicitDepthStencilTexture, viewDesc);
	return m_explicitDepthStencilTextureView;
}
