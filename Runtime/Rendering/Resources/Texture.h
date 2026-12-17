#pragma once

#include <memory>
#include <string>
#include <stdint.h>

#include "Object/Object.h"
#include "Reflection/Macros.h"
#include "Rendering/RHI/Core/RHIEnums.h"
#include "Resources/Texture.generated.h"
#include "RenderDef.h"

namespace NLS::Render
{
	class RHITexture;
	class RHITextureView;
}

namespace NLS::Render
{
	/**
	* Backend-neutral texture wrapper over the formal RHI surface.
	*/
	CLASS(NLS_RENDER_API Texture) : public NLS::NamedObject
	{
	public:
		GENERATED_BODY()

		explicit Texture(TextureDimension dimension = TextureDimension::Texture2D);
		~Texture();

		Texture(const Texture&) = delete;
		Texture& operator=(const Texture&) = delete;
		Texture(Texture&&) = delete;
		Texture& operator=(Texture&&) = delete;

		void CreateRHITexture();
		void ReleaseRHITexture();
		void SetRHITexture(std::shared_ptr<RHITexture> texture);

		const std::shared_ptr<RHITexture>& GetTextureHandle() const { return m_explicitTexture; }
		const std::shared_ptr<RHITexture>& GetExplicitRHITextureHandle() const { return GetTextureHandle(); }
		std::shared_ptr<RHITextureView> GetOrCreateExplicitTextureView(const std::string& debugName = {}) const;

	protected:
		struct SkipInitialTextureTag {};

		Texture(TextureDimension dimension, SkipInitialTextureTag);

		bool RecreateRHITextureIfNeeded(
		    uint32_t width,
		    uint32_t height,
		    TextureFormat format,
		    TextureFilter minFilter,
		    TextureFilter magFilter,
		    TextureWrap wrapS,
		    TextureWrap wrapT,
		    bool generateMimaps,
		    const void* initialData,
		    size_t initialDataSize);

		TextureDimension m_dimension = TextureDimension::Texture2D;
		std::shared_ptr<RHITexture> m_explicitTexture;
		mutable std::shared_ptr<RHITextureView> m_explicitTextureView;
	};
}
