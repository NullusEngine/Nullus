#include "Rendering/Resources/Loaders/TextureLoader.h"

#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Resources/Texture2D.h"
#include "Rendering/Resources/TextureCube.h"
#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/ArtifactManifest.h"

#include <Debug/Logger.h>
#include <Image.h>
#include <Profiling/PerformanceStageStats.h>
#include <array>
#include <chrono>
#include <filesystem>
#include <limits>
#include <optional>
#include <algorithm>
#include <vector>

namespace
{
bool ShouldTryLoadTextureArtifact(const std::string& path)
{
	return !NLS::Core::TryMakePortableContentArtifactPath(path).empty();
}

std::chrono::microseconds NonZeroElapsedMicros(
	const std::chrono::steady_clock::time_point begin,
	const std::chrono::steady_clock::time_point end)
{
	auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(end - begin);
	if (elapsed.count() == 0)
		elapsed = std::chrono::microseconds(1);
	return elapsed;
}

size_t TextureArtifactPixelByteCount(const NLS::Render::TextureArtifactData& artifact)
{
	size_t byteCount = 0u;
	for (const auto& mip : artifact.mips)
		byteCount += mip.PixelSize();
	return byteCount;
}

bool IsTexture2DArtifact(const NLS::Render::TextureArtifactData& artifact)
{
	return artifact.dimension == NLS::Render::TextureDimension::Texture2D && artifact.arrayLayers == 1u;
}
}

namespace NLS::Render
{
Texture2D* TextureLoader::Create(const std::string& p_filepath, ETextureFilteringMode p_firstFilter, ETextureFilteringMode p_secondFilter, bool p_generateMipmap)
{
	bool shouldTryLoadArtifact = false;
	{
		NLS::Base::PerformanceStageScope probeScope(
			NLS::Base::PerformanceStageDomain::Prefab,
			"PrewarmTextureArtifactProbe",
			NLS::Base::PerformanceStageThread::Main);
		shouldTryLoadArtifact = ShouldTryLoadTextureArtifact(p_filepath);
	}
	if (!shouldTryLoadArtifact)
		return nullptr;

	std::optional<NLS::Render::TextureArtifactData> artifact;
	{
		NLS::Base::PerformanceStageScope artifactLoadScope(
			NLS::Base::PerformanceStageDomain::Prefab,
			"PrewarmTextureArtifactLoad",
			NLS::Base::PerformanceStageThread::Main);
		artifact = NLS::Render::LoadTextureArtifact(p_filepath);
	}
	if (artifact && IsTexture2DArtifact(*artifact))
	{
		NLS::Base::PerformanceStageScope gpuCreateScope(
			NLS::Base::PerformanceStageDomain::Prefab,
			"PrewarmTextureGpuCreate",
			NLS::Base::PerformanceStageThread::Main);
		Texture2D* texture = new Texture2D(Texture2D::SkipInitialTextureTag {});
		texture->firstFilter = p_firstFilter;
		texture->secondFilter = p_secondFilter;
		texture->isMimapped = artifact->mips.size() > 1u || p_generateMipmap;
		if (!texture->SetTextureResource(*artifact))
		{
			if (NLS::Render::IsTextureFormatCompressed(artifact->format))
			{
				NLS_LOG_WARNING(
					"TextureLoader: unsupported compressed texture artifact \"" +
					p_filepath +
					"\" for current runtime backend");
			}
			delete texture;
			return nullptr;
		}
		texture->path = p_filepath;
		return texture;
	}

	return nullptr;
}

Texture2D* TextureLoader::CreateFromImageFile(const std::string& p_filepath, ETextureFilteringMode p_firstFilter, ETextureFilteringMode p_secondFilter, bool p_generateMipmap)
{
	Image image(p_filepath, true);
	if (image.GetData() == nullptr)
		return nullptr;

	Texture2D* texture = CreateFromImage(&image, p_firstFilter, p_secondFilter, p_generateMipmap);
	if (texture)
	{
		texture->path = p_filepath;
	}

	return texture;
}

TextureCube* TextureLoader::CreateCubeMap(const std::vector<std::string>& filePaths)
{
	(void)filePaths;
	return nullptr;
}

std::shared_ptr<TextureCube> TextureLoader::CreateCubeFromArtifact(
	const TextureArtifactData& artifact, std::string* error)
{
	const auto fail = [error](const char* message) -> std::shared_ptr<TextureCube>
	{
		if (error) *error = message;
		return {};
	};
	if (artifact.dimension != TextureDimension::TextureCube || artifact.arrayLayers != 6u ||
		artifact.width == 0u || artifact.height != artifact.width || artifact.depth != 1u || artifact.mips.empty() ||
		artifact.mips.size() != artifact.subresources.size())
		return fail("Texture artifact is not a complete cubemap.");

	uint32_t mipLevels = 0u;
	for (const auto& subresource : artifact.subresources)
	{
		if (subresource.level >= 32u || subresource.arrayLayer >= 6u)
			return fail("Cubemap subresource index is invalid.");
		mipLevels = (std::max)(mipLevels, subresource.level + 1u);
	}
	if (artifact.subresources.size() != static_cast<size_t>(mipLevels) * 6u)
		return fail("Cubemap must contain every face at each mip level.");

	RHITextureUploadDesc upload;
	upload.extent = {artifact.width, artifact.height, 1u};
	upload.subresources.resize(artifact.subresources.size());
	for (size_t index = 0; index < artifact.subresources.size(); ++index)
	{
		const auto& subresource = artifact.subresources[index];
		const auto& mip = artifact.mips[index];
		const auto slot = static_cast<size_t>(subresource.arrayLayer) * mipLevels + subresource.level;
		const auto expectedWidth = (std::max)(1u, artifact.width >> subresource.level);
		const auto expectedHeight = (std::max)(1u, artifact.height >> subresource.level);
		if (upload.subresources[slot].data != nullptr || !mip.HasPixels() ||
			mip.level != subresource.level || mip.width != expectedWidth || mip.height != expectedHeight ||
			mip.width != subresource.width || mip.height != subresource.height || subresource.depth != 1u ||
			mip.rowPitch != subresource.rowPitch || mip.slicePitch != subresource.slicePitch ||
			mip.PixelSize() != mip.slicePitch ||
			(subresource.face != TextureArtifactCubeFace::None &&
			 static_cast<uint32_t>(subresource.face) != subresource.arrayLayer + 1u) ||
			mip.PixelSize() > (std::numeric_limits<size_t>::max)() - upload.dataSize)
			return fail("Cubemap contains a duplicate or invalid subresource.");
		upload.subresources[slot] = {mip.PixelData(), mip.PixelSize()};
		upload.dataSize += mip.PixelSize();
	}

	auto cube = std::make_shared<TextureCube>();
	auto* driver = TryGetLocatedDriver();
	const auto device = driver ? DriverRendererAccess::GetExplicitDevice(*driver) : nullptr;
	if (device)
	{
		if (IsTextureFormatCompressed(artifact.format))
		{
			const auto& capability = device->GetCapabilities().GetTextureFormatCapability(artifact.format);
			if (!capability.sampled || !capability.upload ||
				(artifact.colorSpace == TextureArtifactColorSpace::Srgb && !capability.supportsSrgbView))
				return fail("Cubemap format is unsupported by the current device.");
		}
		RHITextureDesc desc;
		desc.dimension = TextureDimension::TextureCube;
		desc.arrayLayers = 6u;
		desc.extent = upload.extent;
		desc.format = artifact.format;
		desc.colorSpace = artifact.colorSpace == TextureArtifactColorSpace::Srgb
			? TextureColorSpace::SRGB : TextureColorSpace::Linear;
		desc.mipLevels = mipLevels;
		desc.usage = TextureUsageFlags::Sampled;
		desc.debugName = "TextureCubeArtifact";
		auto texture = device->CreateTexture(desc, upload);
		if (!texture)
			return fail("Cubemap GPU resource could not be created.");
		cube->SetRHITexture(std::move(texture));
	}
	if (error) error->clear();
	return cube;
}

Texture2D* TextureLoader::CreatePixel(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
	std::array<uint8_t, 4> colorData = { r, g, b, a };

	Image image(1, 1, 4);
	image.SetData(colorData.data());

	return CreateFromImage(
		&image,
		ETextureFilteringMode::NEAREST,
		ETextureFilteringMode::NEAREST,
		false
	);
}

Texture2D* TextureLoader::CreateFromMemory(uint8_t* p_data, uint32_t p_width, uint32_t p_height, ETextureFilteringMode p_firstFilter, ETextureFilteringMode p_secondFilter, bool p_generateMipmap)
{
	Image image(p_width, p_height, 4);
	image.SetData(p_data);

	return CreateFromImage(&image, p_firstFilter, p_secondFilter, p_generateMipmap);
}

Texture2D* TextureLoader::CreateFromRgba8Memory(
	const void* p_data,
	const size_t p_dataSize,
	const uint32_t p_width,
	const uint32_t p_height,
	const ETextureFilteringMode p_firstFilter,
	const ETextureFilteringMode p_secondFilter,
	const bool p_generateMipmap)
{
	Texture2D* texture = new Texture2D(Texture2D::SkipInitialTextureTag {});
	texture->isMimapped = p_generateMipmap;
	texture->firstFilter = p_firstFilter;
	texture->secondFilter = p_secondFilter;
	if (!texture->SetRgba8TextureResource(p_data, p_dataSize, p_width, p_height))
	{
		delete texture;
		return nullptr;
	}
	return texture;
}

Texture2D* TextureLoader::CreateFromImage(const Image* image, ETextureFilteringMode p_firstFilter, ETextureFilteringMode p_secondFilter, bool p_generateMipmap)
{
	Texture2D* texture = new Texture2D();

	texture->isMimapped = p_generateMipmap;
	texture->firstFilter = p_firstFilter;
	texture->secondFilter = p_secondFilter;
	texture->SetTextureResource(image);

	return texture;
}

Texture2D* TextureLoader::CreateFromArtifact(
	const NLS::Render::TextureArtifactData& artifact,
	ETextureFilteringMode p_firstFilter,
	ETextureFilteringMode p_secondFilter,
	bool p_generateMipmap)
{
	if (!IsTexture2DArtifact(artifact))
		return nullptr;
	const auto begin = std::chrono::steady_clock::now();
	Texture2D* texture = new Texture2D(Texture2D::SkipInitialTextureTag {});
	texture->firstFilter = p_firstFilter;
	texture->secondFilter = p_secondFilter;
	texture->isMimapped = artifact.mips.size() > 1u || p_generateMipmap;
	if (!texture->SetTextureResource(artifact))
	{
		delete texture;
		NLS::Core::RecordArtifactLoadTelemetry({
			NLS::Core::ArtifactLoadTelemetryStage::RuntimeResourceCreation,
			NonZeroElapsedMicros(begin, std::chrono::steady_clock::now()),
			TextureArtifactPixelByteCount(artifact),
			{}
		});
		return nullptr;
	}

	NLS::Core::RecordArtifactLoadTelemetry({
		NLS::Core::ArtifactLoadTelemetryStage::RuntimeResourceCreation,
		NonZeroElapsedMicros(begin, std::chrono::steady_clock::now()),
		TextureArtifactPixelByteCount(artifact),
		{}
	});
	return texture;
}

Texture2D* TextureLoader::CreateFromRHIArtifact(
	std::shared_ptr<NLS::Render::RHITexture> textureResource,
	const NLS::Render::TextureArtifactData& artifact,
	const uint32_t mipCount,
	const NLS::Render::ETextureFilteringMode firstFilter,
	const NLS::Render::ETextureFilteringMode secondFilter,
	const bool generateMipmap)
{
	if (textureResource == nullptr || !IsTexture2DArtifact(artifact))
		return nullptr;

	Texture2D* texture = new Texture2D(Texture2D::SkipInitialTextureTag {});
	texture->firstFilter = firstFilter;
	texture->secondFilter = secondFilter;
	texture->isMimapped = mipCount > 1u || generateMipmap;
	texture->width = artifact.width;
	texture->height = artifact.height;
	texture->bitsPerPixel = NLS::Render::GetTextureFormatBytesPerPixel(artifact.format);
	texture->SetRHITexture(std::move(textureResource));
	return texture;
}

void TextureLoader::Reload(Texture2D* p_texture, const std::string& p_filePath, ETextureFilteringMode p_firstFilter, ETextureFilteringMode p_secondFilter, bool p_generateMipmap)
{
	if (!p_texture)
	{
		return;
	}

	Texture2D* newTexture = Create(p_filePath, p_firstFilter, p_secondFilter, p_generateMipmap);

	if (newTexture)
	{
		p_texture->ReloadFrom(*newTexture);
		delete newTexture;
	}
}

bool TextureLoader::Destroy(Texture2D*& p_textureInstance)
{
	if (p_textureInstance)
	{
		delete p_textureInstance;
		p_textureInstance = nullptr;
		return true;
	}

	return false;
}
}
