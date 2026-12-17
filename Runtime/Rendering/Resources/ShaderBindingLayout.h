#pragma once
#include <memory>
#include "ShaderBindingLayoutUtils.h"

namespace NLS::Render
{
// Physical layout for one compiled pass/variant/target. Backend descriptors
// remain the existing RHI types and register-space mapping.
struct ShaderBindingLayout
{
    ShaderTargetPlatform target = ShaderTargetPlatform::Unknown;
    uint64_t keywordHash = 0;
    std::shared_ptr<const ShaderReflection> reflection;
    std::vector<RHIBindingLayoutDesc> sets;
    std::vector<ShaderParameterGroupContract> groups;
};
}
