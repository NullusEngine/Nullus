#pragma once

#include "Rendering/Data/FrameDescriptor.h"
namespace NLS::Render
{
class IRenderer
{
public:
    virtual void BeginFrame(const FrameDescriptor& p_frameDescriptor) = 0;
    virtual void DrawFrame() = 0;
    virtual void EndFrame() = 0;
};
} // namespace NLS::Render