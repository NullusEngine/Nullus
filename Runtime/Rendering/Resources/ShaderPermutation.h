#pragma once

#include <cstdint>

#include "Rendering/RenderDef.h"
#include "Rendering/ShaderCompiler/ShaderCompilationTypes.h"

namespace NLS::Render
{
    struct NLS_RENDER_API ShaderPermutationId
    {
        uint32_t value = 0u;

        [[nodiscard]] constexpr bool operator==(const ShaderPermutationId& other) const
        {
            return value == other.value;
        }

        [[nodiscard]] constexpr bool operator!=(const ShaderPermutationId& other) const
        {
            return !(*this == other);
        }
    };

    struct NLS_RENDER_API ShaderPermutationParameters
    {
        ShaderTargetPlatform targetPlatform = ShaderTargetPlatform::Unknown;
        ShaderPermutationId permutationId;
    };
}
