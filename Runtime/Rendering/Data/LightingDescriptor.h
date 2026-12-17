#pragma once

#include <functional>
#include <vector>

#include "Rendering/Entities/Light.h"
#include "RenderDef.h"

namespace NLS::Render
{
    using LightSet = std::vector<std::reference_wrapper<const NLS::Render::Light>>;

    struct LightingDescriptor
    {
        LightSet lights;
    };
}
