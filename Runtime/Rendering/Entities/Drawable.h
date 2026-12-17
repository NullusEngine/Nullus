#pragma once

#include <cstdint>

#include "Rendering/Resources/Mesh.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Data/Describable.h"

namespace NLS::Render
{
	/**
	* Drawable entity
	*/
	struct NLS_RENDER_API Drawable : public Describable
	{
        using Mesh = Mesh;
        using Material = Material;

		Mesh* mesh = nullptr;
		Material* material = nullptr;
		StateMask stateMask;
		EPrimitiveMode primitiveMode = EPrimitiveMode::TRIANGLES;
		uint32_t instanceCount = 0u;
		uint32_t vertexStart = 0u;
		uint32_t vertexCount = 0u;
	};
}
