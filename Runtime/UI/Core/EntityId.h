#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <functional>
#include <string>

namespace NLS::UI
{
    // Stable identity for a window/control, split into an index and a generation. A stale handle can therefore be
    // detected without keeping a registry of raw pointers.
    struct EntityId
    {
        uint32_t index = 0u;
        uint32_t version = 0u;

        [[nodiscard]] constexpr bool IsValid() const { return index != 0u; }
        [[nodiscard]] constexpr uint64_t Encode() const { return (static_cast<uint64_t>(version) << 32u) | index; }

        [[nodiscard]] static EntityId Decode(const uint64_t value)
        {
            return { static_cast<uint32_t>(value & 0xffffffffu), static_cast<uint32_t>(value >> 32u) };
        }

        [[nodiscard]] static EntityId FromLegacy(const int instanceId)
        {
            return instanceId > 0 ? EntityId{ static_cast<uint32_t>(instanceId), 1u } : EntityId{};
        }

        [[nodiscard]] static EntityId Invalid() { return {}; }

        friend constexpr bool operator==(EntityId, EntityId) = default;
        friend constexpr bool operator<(EntityId left, EntityId right)
        {
            return left.Encode() < right.Encode();
        }
    };
}

namespace std
{
    template <>
    struct hash<NLS::UI::EntityId>
    {
        size_t operator()(const NLS::UI::EntityId id) const noexcept
        {
            return static_cast<size_t>(id.Encode());
        }
    };
}
