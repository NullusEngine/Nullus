#pragma once

#include <cstdint>
#include "RenderDef.h"
#include "Reflection/Macros.h"
namespace NLS::Render
{
	/**
	* Light types
	*/
	ENUM(NLS_RENDER_API ELightType) : uint8_t
	{
		POINT,
		DIRECTIONAL,
		SPOT,
		AMBIENT_BOX,
		AMBIENT_SPHERE
	};
}
