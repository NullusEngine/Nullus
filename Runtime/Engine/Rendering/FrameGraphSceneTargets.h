#pragma once

#include "Rendering/FrameGraph/ExternalResourceBridge.h"

namespace NLS::Engine
{
    inline NLS::Render::FrameGraphTexture::Desc MakeSceneColorTargetDesc(uint16_t width, uint16_t height)
    {
        return NLS::Render::MakeSceneColorTargetDesc(width, height);
    }

    inline NLS::Render::FrameGraphTexture::Desc MakeSceneDepthTargetDesc(uint16_t width, uint16_t height)
    {
        return NLS::Render::MakeSceneDepthTargetDesc(width, height);
    }
}
