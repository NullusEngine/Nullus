#pragma once

#include <Rendering/RHI/Core/RHIPipeline.h>

namespace NLS::VFX
{
inline constexpr uint32_t kVfxShaderLayoutVersion = 12;

struct GpuBoundsShaders
{
    Render::RHIShaderModuleDesc reduce, finish;
};
struct GpuVisibilityShaders
{
    Render::RHIShaderModuleDesc cull, scan, scatter;
};
struct GpuEmitterShaders
{
    Render::RHIShaderModuleDesc beginSpawn, spawn, update, advanceSpawn, compact, finish, reset;
    Render::RHIShaderModuleDesc resetEvents, receiveEvents;
    GpuBoundsShaders bounds;
    std::vector<Render::RHIShaderModuleDesc> stages;
};

struct GpuSortShaders
{
    Render::RHIShaderModuleDesc initialize, step;
};

struct EmitterShaderPrograms
{
    GpuEmitterShaders simulation;
    Render::RHIShaderModuleDesc spriteVertex, spriteFragment;
    GpuSortShaders sort;
    GpuVisibilityShaders visibility;
};

struct PlatformShaderPrograms
{
    Render::NativeBackendType backend = Render::NativeBackendType::None;
    std::vector<EmitterShaderPrograms> emitters;
};
}
