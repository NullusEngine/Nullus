#pragma once

#include <cstddef>
#include <stdint.h>
#include <memory>
#include <string>

#include "Rendering/Assets/TextureArtifact.h"
#include "Reflection/Macros.h"
#include "RenderDef.h"
#include "Rendering/Settings/ETextureFilteringMode.h"
#include "Rendering/Resources/Texture.h"
#include "Resources/Texture2D.generated.h"

namespace NLS
{
    class Image;
}

namespace NLS::Render
{
	namespace Loaders { class TextureLoader; }

	CLASS(NLS_RENDER_API Texture2D) : public Texture
	{
		friend class TextureLoader;

	public:
		GENERATED_BODY()

		~Texture2D() = default;
		Texture2D(const Texture2D&) = delete;
		Texture2D& operator=(const Texture2D&) = delete;
		Texture2D(Texture2D&&) = delete;
		Texture2D& operator=(Texture2D&&) = delete;

	private:
		Texture2D() = default;
		struct SkipInitialTextureTag {};

		explicit Texture2D(SkipInitialTextureTag)
			: Texture(TextureDimension::Texture2D, Texture::SkipInitialTextureTag {})
		{
		}

		void SetTextureResource(const Image*);
		bool SetRgba8TextureResource(const void* pixels, size_t pixelBytes, uint32_t width, uint32_t height);
		bool SetTextureResource(const NLS::Render::TextureArtifactData& artifact);
		void ReloadFrom(const Texture2D& source);

	public:
		static std::unique_ptr<Texture2D> WrapExternal(
			const std::shared_ptr<NLS::Render::RHITexture>& textureResource,
			uint32_t width,
			uint32_t height);
		void WrapExternalInPlace(
			const std::shared_ptr<NLS::Render::RHITexture>& textureResource,
			uint32_t width,
			uint32_t height);

		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t bitsPerPixel = 0;
		ETextureFilteringMode firstFilter = ETextureFilteringMode::NEAREST;
		ETextureFilteringMode secondFilter = ETextureFilteringMode::NEAREST;
		std::string path;
		bool isMimapped = false;
	};
}
