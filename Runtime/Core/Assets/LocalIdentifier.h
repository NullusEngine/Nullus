#pragma once

#include "Guid.h"

#include <cstdint>
#include <string_view>

namespace NLS::Core
{
/// @brief Computes the stable positive file-local number shared by importers and object references.
/// @param guid Owning asset or object GUID.
/// @param key Optional sub-asset key in UTF-8.
/// @return An FNV-1a identifier with the sign bit clear, or zero for an invalid GUID.
inline int64_t MakeLocalIdentifierInFile(const NLS::Guid& guid, std::string_view key = {})
{
    if (!guid.IsValid())
        return 0;
    uint64_t hash = 1469598103934665603ull;
    const auto append = [&hash](uint8_t byte)
    {
        hash ^= byte;
        hash *= 1099511628211ull;
    };
    for (const auto byte : guid.GetBytes())
        append(byte);
    for (const auto ch : key)
        append(static_cast<uint8_t>(ch));
    hash &= 0x7fffffffffffffffull;
    return static_cast<int64_t>(hash == 0 ? 1 : hash);
}
} // namespace NLS::Core
