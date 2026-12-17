#pragma once

#include <memory>
#include <vector>

#include "Rendering/RHI/Core/RHIResource.h"

namespace NLS::Render
{
/**
 * Backend-neutral index-buffer wrapper over the formal RHI surface.
 */
class NLS_RENDER_API IndexBuffer
{
public:
    /**
     * Create the index buffer from a pointer to the first element and an element count.
     * @param p_data
     * @param p_elements
     */
    IndexBuffer(
        unsigned int* p_data,
        size_t p_elements,
        MemoryUsage memoryUsage = MemoryUsage::GPUOnly);

    /**
     * Create the index buffer from a vector.
     * @param p_data
     */
    explicit IndexBuffer(
        std::vector<uint32_t>& p_data,
        MemoryUsage memoryUsage = MemoryUsage::GPUOnly);

    /**
     * Destructor
     */
    ~IndexBuffer();

    const std::shared_ptr<RHIBuffer>& GetBufferHandle() const { return m_explicitBuffer; }
    const std::shared_ptr<RHIBuffer>& GetExplicitRHIBufferHandle() const { return GetBufferHandle(); }

private:
    std::shared_ptr<RHIBuffer> m_explicitBuffer;
};
} // namespace NLS::Render
