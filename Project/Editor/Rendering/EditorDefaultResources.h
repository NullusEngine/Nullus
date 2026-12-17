#pragma once

#include "Rendering/Resources/Loaders/TextureLoader.h"
#include "Rendering/Resources/Texture2D.h"

namespace NLS::Editor
{
	inline NLS::Render::Texture2D* GetEditorDefaultWhiteTexture()
	{
		static NLS::Render::Texture2D* texture = []()
		{
			auto* created = NLS::Render::TextureLoader::CreatePixel(255, 255, 255, 255);
			if (created != nullptr)
				created->path = ":Editor/DefaultWhiteTexture";
			return created;
		}();
		return texture;
	}
}
