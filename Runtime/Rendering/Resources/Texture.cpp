#include "Rendering/Resources/Texture.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/Resources/TextureResourceUpdateUtils.h"

#include <algorithm>

using namespace NLS::Render;

namespace
{
	std::shared_ptr<NLS::Render::RHIDevice> TryGetExplicitDevice()
	{
		auto* driver = NLS::Render::TryGetLocatedDriver();
		if (driver == nullptr)
			return nullptr;
		return NLS::Render::DriverRendererAccess::GetExplicitDevice(*driver);
	}
}

Texture::Texture(TextureDimension dimension)
	: m_dimension(dimension)
{
	CreateRHITexture();
}

Texture::Texture(TextureDimension dimension, SkipInitialTextureTag)
	: m_dimension(dimension)
{
}

Texture::~Texture()
{
	ReleaseRHITexture();
}

void Texture::CreateRHITexture()
{
	if (m_explicitTexture != nullptr)
		return;

	auto device = TryGetExplicitDevice();
	if (device == nullptr)
		return;

	RHITextureDesc desc{};
	desc.extent.width = 1;
	desc.extent.height = 1;
	desc.extent.depth = 1;
	desc.dimension = m_dimension;
	desc.format = TextureFormat::RGBA8;
	desc.usage = TextureUsageFlags::Sampled;
	desc.debugName = "TextureResource";

	m_explicitTexture = device->CreateTexture(desc);
}

void Texture::ReleaseRHITexture()
{
	m_explicitTexture.reset();
	m_explicitTextureView.reset();
}

void Texture::SetRHITexture(std::shared_ptr<RHITexture> texture)
{
	ReleaseRHITexture();
	m_explicitTexture = std::move(texture);
	if (m_explicitTexture)
		m_dimension = m_explicitTexture->GetDesc().dimension;
}

std::shared_ptr<NLS::Render::RHITextureView> Texture::GetOrCreateExplicitTextureView(const std::string& debugName) const
{
	if (m_explicitTexture == nullptr)
		return nullptr;

	if (m_explicitTextureView != nullptr)
		return m_explicitTextureView;

	auto device = TryGetExplicitDevice();
	if (device == nullptr)
		return nullptr;

	RHITextureViewDesc textureViewDesc{};
	textureViewDesc.viewType = m_dimension == TextureDimension::TextureCube
		? TextureViewType::Cube
		: TextureViewType::Texture2D;
	textureViewDesc.format = m_explicitTexture->GetDesc().format;
	textureViewDesc.colorSpace = m_explicitTexture->GetDesc().colorSpace;
	textureViewDesc.subresourceRange.mipLevelCount = (std::max)(m_explicitTexture->GetDesc().mipLevels, 1u);
	textureViewDesc.subresourceRange.arrayLayerCount = GetTextureLayerCount(
		m_explicitTexture->GetDesc().dimension,
		m_explicitTexture->GetDesc().arrayLayers);
	textureViewDesc.debugName = debugName;

	m_explicitTextureView = device->CreateTextureView(m_explicitTexture, textureViewDesc);
	return m_explicitTextureView;
}

bool Texture::RecreateRHITextureIfNeeded(
    uint32_t width,
    uint32_t height,
    TextureFormat format,
    TextureFilter minFilter,
    TextureFilter magFilter,
    TextureWrap wrapS,
    TextureWrap wrapT,
    bool generateMimaps,
    const void* initialData,
    size_t initialDataSize)
{
	// Only handle formal RHI path
	if (m_explicitTexture == nullptr)
		return false;

	const auto& existingDesc = m_explicitTexture->GetDesc();
	bool recreateForUpload = false;
	if (CanUpdateRHITextureInPlace(existingDesc, width, height, format, initialData))
	{
		auto device = TryGetExplicitDevice();
		if (device == nullptr)
			return false;

		RHITextureUpdateDesc updateDesc{};
		updateDesc.texture = m_explicitTexture;
		updateDesc.data = initialData;
		updateDesc.dataSize = initialDataSize;
		updateDesc.extent = {
			static_cast<uint32_t>(width),
			static_cast<uint32_t>(height),
			1u
		};
		updateDesc.rowPitch = CalculateTextureRowPitch(format, static_cast<uint32_t>(width));
		updateDesc.slicePitch = CalculateTextureSlicePitch(
			format,
			static_cast<uint32_t>(width),
			static_cast<uint32_t>(height),
			1u);
		updateDesc.debugName = "TextureResourceInPlaceUpdate";

		const auto updated = device->UpdateTexture(updateDesc);
		if (updated.code != RHIUpdateStatusCode::Unsupported)
			return updated.Succeeded();
		// Backends without in-place updates still need to initialize a 1x1
		// placeholder from its source pixels. Replace it only after upload succeeds.
		recreateForUpload = true;
	}

	if (!recreateForUpload && !ShouldRecreateRHITexture(m_explicitTexture->GetDesc(), width, height, format, initialData))
	{
		return true;
	}

	// Need to recreate with correct dimensions
	auto device = TryGetExplicitDevice();
	if (device == nullptr)
		return false;

	// Create new texture with correct dimensions and data
	RHITextureDesc desc{};
	desc.extent.width = static_cast<uint16_t>(width);
	desc.extent.height = static_cast<uint16_t>(height);
	desc.extent.depth = 1;
	desc.dimension = m_dimension;
	desc.format = format;
	desc.colorSpace = TextureColorSpace::Linear;
	desc.usage = TextureUsageFlags::Sampled;
	desc.debugName = "TextureResource";

	// Note: mipmap generation would require a separate pass after creation
	// For now, create with 1 mip level

	std::shared_ptr<RHITexture> newTexture;
	if (initialData != nullptr && initialDataSize != 0u)
	{
		RHITextureUploadDesc uploadDesc{};
		uploadDesc.data = initialData;
		uploadDesc.dataSize = initialDataSize;
		uploadDesc.extent = desc.extent;
		uploadDesc.rowPitch = CalculateTextureRowPitch(format, static_cast<uint32_t>(width));
		uploadDesc.slicePitch = CalculateTextureSlicePitch(
			format,
			static_cast<uint32_t>(width),
			static_cast<uint32_t>(height),
			1u);
		uploadDesc.debugName = "TextureResourceInitialUpload";
		newTexture = device->CreateTexture(desc, uploadDesc);
	}
	else
	{
		newTexture = device->CreateTexture(desc);
	}
	if (newTexture == nullptr)
		return false;

	m_explicitTextureView.reset();
	m_explicitTexture = std::move(newTexture);
	return true;
}
