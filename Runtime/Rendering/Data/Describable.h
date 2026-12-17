#pragma once

#include <typeindex>
#include <any>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <utility>

#include "Rendering/Buffers/Framebuffer.h"
#include "Rendering/Entities/Camera.h"
namespace NLS::Render
{
/**
 * An object that can be described using additional data structures (descriptors)
 */
class Describable
{
public:
    /**
     * @brief Associates a value with its descriptor type.
     * @param p_descriptor Value to store. Each type can be added once.
     */
    template<typename T>
    void AddDescriptor(T&& p_descriptor);

    /**
     * Remove a descriptor
     */
    template<typename T>
    void RemoveDescriptor();

    /**
     * @brief Removes every descriptor from the object.
     */
    NLS_RENDER_API void ClearDescriptors();

    /**
     * Return true if the a descriptor matching the given type has been found
     */
    template<typename T>
    bool HasDescriptor() const;

    /**
     * Retrieve the descriptor matching the given type
     * @note Fails if the descriptor doesn't exist
     */
    template<typename T>
    const T& GetDescriptor() const;

    /**
     * Try retrieving the descriptor matching the given type
     * @param p_outDescriptor
     * @return true if the descriptor has been found
     */
    template<typename T>
    bool TryGetDescriptor(T& p_outDescriptor) const;

    /**
     * Retrieve a read-only descriptor without copying it.
     * @return Pointer to the descriptor, or nullptr when it is absent
     */
    template<typename T>
    const T* TryGetDescriptor() const;

    /**
     * Retrieve a mutable descriptor without copying it.
     * @return Pointer to the descriptor, or nullptr when it is absent
     */
    template<typename T>
    T* TryGetDescriptor();

private:
    // Most drawables have only an object descriptor. Additional types need stable references across insertions.
    std::any m_primary;
    std::optional<std::unordered_map<std::type_index, std::any>> m_additional;
};
} // namespace NLS::Render

#include "Rendering/Data/Describable.inl"
