#pragma once

#include <memory>

#include "RenderDef.h"

namespace NLS::Render
{
    class RHIDevice;
}

namespace NLS::Render
{
    // Creates the explicit Metal backend used by scene, compute, UI-overlay, and presentation paths.
    NLS_RENDER_API std::shared_ptr<NLS::Render::RHIDevice> CreateMetalRhiDevice(bool debugMode = false);
}
