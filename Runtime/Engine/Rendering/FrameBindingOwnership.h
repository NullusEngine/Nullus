#pragma once

#include <memory>
#include <utility>

#include <Rendering/RHI/Core/RHIBinding.h>

namespace NLS::Engine
{
/**
 * @brief Checks that updating a retired frame's uniform data cannot change a retained snapshot.
 * @param binding Binding set owned by the frame cache.
 * @param buffer Uniform buffer held by the binding and the caller.
 * @return True when the cache has exclusive access through all binding wrappers.
 */
inline bool CanUpdateFrameBinding(
    const std::shared_ptr<Render::RHIBindingSet>& binding,
    const std::shared_ptr<Render::RHIBuffer>& buffer)
{
    if (!binding || binding.use_count() != 1 || !buffer || buffer.use_count() != 2)
        return false;

    auto wrapped = binding->GetWrappedBindingSetShared();
    for (size_t depth = 0u; wrapped != nullptr; ++depth)
    {
        // The wrapper and this temporary are the only expected owners.
        if (depth >= 8u || wrapped.use_count() != 2)
            return false;
        auto next = wrapped->GetWrappedBindingSetShared();
        if (next.get() == wrapped.get())
            return false;
        wrapped = std::move(next);
    }
    return true;
}
} // namespace NLS::Engine
