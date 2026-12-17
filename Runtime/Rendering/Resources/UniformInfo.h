#pragma once

#include <string>
#include <any>
#include <cstdint>

#include "Rendering/Resources/UniformType.h"

namespace NLS::Render
{
	/**
	* Data structure containing information about a uniform
	*/
	struct UniformInfo
	{
		UniformType		type;
		std::string		name;
		int32_t			location;
		std::any		defaultValue;
	};
}
