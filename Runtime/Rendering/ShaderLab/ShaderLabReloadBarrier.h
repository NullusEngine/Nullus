#pragma once

#include <shared_mutex>

namespace NLS::Render
{
    inline std::shared_mutex& GetShaderLabReloadBarrier()
    {
        static std::shared_mutex barrier;
        return barrier;
    }
}
