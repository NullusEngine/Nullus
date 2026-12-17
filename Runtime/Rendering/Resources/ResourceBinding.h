#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Rendering/RHI/RHITypes.h"
#include "Rendering/Resources/ShaderReflection.h"
#include "RenderDef.h"

namespace NLS::Render
{
	class RHITexture;
	class RHIBuffer;
}

namespace NLS::Render
{
	struct NLS_RENDER_API ResourceBindingDesc
	{
		std::string name;
		ShaderResourceKind kind = ShaderResourceKind::Value;
		UniformType type = UniformType::UNIFORM_FLOAT;
		uint32_t bindingSpace = 0;
		uint32_t bindingIndex = 0;
	};

	struct NLS_RENDER_API ResourceBindingLayout
	{
		std::vector<ResourceBindingDesc> bindings;
	};

	struct NLS_RENDER_API ResourceBindingEntry
	{
		std::string name;
		ShaderResourceKind kind = ShaderResourceKind::Value;
		uint32_t bindingSpace = 0;
		uint32_t bindingIndex = 0;
		std::shared_ptr<RHITexture> textureHandle;
		std::shared_ptr<RHIBuffer> bufferHandle;
		SamplerDesc sampler{};
		bool hasSampler = false;
	};
}
