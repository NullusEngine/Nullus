#pragma once

#include "BaseDef.h"

#include <cstdint>

namespace NLS::Base
{
/**
 * @brief Category attached to every tracked allocation.
 * @note Kept in its own header so UnifiedMemory.h can name it without pulling in
 * AllocationTracker.h, which includes UnifiedMemory.h for its allocator templates.
 */
enum class AllocationCategory : uint8_t
{
    Unknown = 0u,
    Engine,
    Rendering,
    Physics,
    UI,
    Animation,
    Scripting,
    Profiler,
    Jobs,
    Count
};

/// @brief Human-readable name for a category, used by the profiler views.
[[nodiscard]] NLS_BASE_API const char* AllocationCategoryName(AllocationCategory category);
}
