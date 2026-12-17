#pragma once

#include <map>
#include <string>
#include <string_view>
#include <optional>

#include "RenderDef.h"
#include "Rendering/RHI/RHITypes.h"

namespace NLS::Render
{
    NLS_RENDER_API std::string EscapeMaterialField(std::string_view value);
    NLS_RENDER_API std::string UnescapeMaterialField(std::string_view value);
    NLS_RENDER_API std::map<std::string, std::string> ParseMaterialKeyValueTail(std::string_view tail);
    NLS_RENDER_API std::string SerializeMaterialSampler(const SamplerDesc& sampler);
    NLS_RENDER_API std::optional<SamplerDesc> DeserializeMaterialSampler(std::string_view text);
}
