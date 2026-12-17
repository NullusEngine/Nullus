#include "Time/Hash128.h"

#include <cstdio>
#include <cstring>

namespace NLS
{
std::optional<Hash128> Hash128::TryParse(const std::string_view text)
{
    if (text.size() != static_cast<size_t>(kHashStringLength))
        return std::nullopt;

    Hash128 value;
    for (size_t index = 0u; index < 16u; ++index)
    {
        const auto parseNibble = [](const char character) -> std::optional<uint8_t>
        {
            if (character >= '0' && character <= '9')
                return static_cast<uint8_t>(character - '0');
            if (character >= 'a' && character <= 'f')
                return static_cast<uint8_t>(character - 'a' + 10);
            if (character >= 'A' && character <= 'F')
                return static_cast<uint8_t>(character - 'A' + 10);
            return std::nullopt;
        };
        const auto high = parseNibble(text[index * 2u]);
        const auto low = parseNibble(text[index * 2u + 1u]);
        if (!high || !low)
            return std::nullopt;
        value.hashData.bytes[index] = static_cast<uint8_t>((*high << 4u) | *low);
    }
    return value;
}

Hash128::Hash128(const uint8_t* dataBytes, const size_t dataBytesLength)
{
    SetData(dataBytes, dataBytesLength);
}

void Hash128::SetData(const uint8_t* dataBytes, const size_t dataBytesLength)
{
    std::memset(hashData.bytes, 0, sizeof(hashData.bytes));
    if (dataBytes == nullptr || dataBytesLength == 0)
        return;
    const size_t count = dataBytesLength < 16u ? dataBytesLength : 16u;
    std::memcpy(hashData.bytes, dataBytes, count);
}

void Hash128::Reset()
{
    std::memset(hashData.bytes, 0, sizeof(hashData.bytes));
}

uint32_t Hash128::PackToUInt32() const
{
    // Every word contributes, so distinct 128-bit values are unlikely to fold to the same 32 bits.
    return hashData.u32[0] ^ hashData.u32[1] ^ hashData.u32[2] ^ hashData.u32[3];
}

uint64_t Hash128::PackToUInt64() const
{
    return hashData.u64[0] ^ hashData.u64[1];
}

std::string Hash128::ToString() const
{
    char buffer[kHashStringLength + 1];
    for (int index = 0; index < 16; ++index)
    {
        // Two lowercase hex digits per byte, giving the 32-character form.
        std::snprintf(buffer + index * 2, 3, "%02x", static_cast<unsigned>(hashData.bytes[index]));
    }
    buffer[kHashStringLength] = '\0';
    return std::string(buffer);
}
} // namespace NLS
