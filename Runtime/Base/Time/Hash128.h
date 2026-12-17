#pragma once
#include "BaseDef.h"
#include "Reflection/Macros.h"
#if !defined(__REFLECTION_PARSER__) && !defined(NLS_INPUT_NO_REFLECTION)
#include "Time/Hash128.generated.h"
#endif

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace NLS
{
/// Length of the hex string a Hash128 renders to.
enum : int
{
    kHashStringLength = 32,
};

/**
 * A 128-bit hash VALUE, not a hasher.
 *
 * This type stores and compares a value that something else computed; it performs no hashing of its own.
 *
 * A dedicated type is required rather than a string because two of its states cannot be expressed by a
 * string at all:
 *
 *  - all-zero means INVALID and IsValid() is how callers test it, while an empty string is also a
 *    legitimate "no value recorded". Storing a hash in a string therefore merges "invalid" with "absent",
 *    and a caller that then hashes the empty string obtains a plausible-looking hash of nothing.
 *  - ordering is defined as u64[0] first, then u64[1]. Byte-lexicographic comparison produces a
 *    different order, so a container keyed on the hash would iterate differently.
 *
 * The union is load-bearing: serialisation reads the 16 bytes while comparison reads the two 64-bit
 * words, and a wrapper exposing only one view would force a copy at one of those call sites.
 */
CLASS(NLS_BASE_API Hash128)
{
public:
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    // Kept as a native value type with a dedicated serialized-property node;
    // this spelling is also the canonical editor text representation.
    static std::optional<Hash128> TryParse(std::string_view text);

    union
    {
        uint8_t bytes[16];
        /// Reading u64/u32 yields different values on big- and little-endian hosts; the bytes view is the
        /// portable one for serialisation.
        uint64_t u64[2];
        uint32_t u32[4];
    } hashData{};

    /// The all-zero value, which is the INVALID state rather than a hash of anything.
    Hash128() = default;

    /// From already-computed bytes: only the first 16 are used, and fewer leaves the rest zero.
    Hash128(const uint8_t* dataBytes, size_t dataBytesLength);

    [[nodiscard]] const uint8_t* Data() const { return hashData.bytes; }
    [[nodiscard]] uint8_t* Data() { return hashData.bytes; }

    void SetData(const uint8_t* dataBytes, size_t dataBytesLength);
    void Reset();

    /// All-zero means invalid; see the type comment for why this cannot be a string.
    [[nodiscard]] bool IsValid() const { return hashData.u64[0] != 0 || hashData.u64[1] != 0; }

    /// A 32-bit fold, for colour visualisation or coarse bucketing. Explicitly less discriminating than
    /// the full value.
    [[nodiscard]] uint32_t PackToUInt32() const;
    [[nodiscard]] uint64_t PackToUInt64() const;

    static Hash128 GetHash(const Hash128& hash) { return hash; }

    friend bool operator==(const Hash128& lhs, const Hash128& rhs)
    {
        return lhs.hashData.u64[0] == rhs.hashData.u64[0] &&
            lhs.hashData.u64[1] == rhs.hashData.u64[1];
    }
    friend bool operator!=(const Hash128& lhs, const Hash128& rhs) { return !(lhs == rhs); }

    /// Ordered by the low word first, then the high word. Container iteration order depends on this, so
    /// the comparison must not be replaced by a byte-lexicographic one.
    friend bool operator<(const Hash128& lhs, const Hash128& rhs)
    {
        if (lhs.hashData.u64[0] != rhs.hashData.u64[0])
            return lhs.hashData.u64[0] < rhs.hashData.u64[0];
        return lhs.hashData.u64[1] < rhs.hashData.u64[1];
    }
    friend bool operator>(const Hash128& lhs, const Hash128& rhs) { return rhs < lhs; }
    friend bool operator<=(const Hash128& lhs, const Hash128& rhs) { return !(rhs < lhs); }
    friend bool operator>=(const Hash128& lhs, const Hash128& rhs) { return !(lhs < rhs); }

    Hash128& operator=(const Hash128& rhs) = default;

    /// 32 lowercase hex characters, so a caller holding a hash can print it without pulling in a hashing
    /// module.
    [[nodiscard]] std::string ToString() const;
};
} // namespace NLS

template <>
struct std::hash<NLS::Hash128>
{
    size_t operator()(const NLS::Hash128& value) const noexcept
    {
        // All four words are mixed. Folding to a single word would discard 96 bits and make two distinct
        // 128-bit values collide trivially in a hash table.
        uint64_t mixed = value.hashData.u64[0] ^ (value.hashData.u64[1] << 1);
        mixed ^= mixed >> 33;
        mixed *= 0xff51afd7ed558ccdULL;
        mixed ^= mixed >> 33;
        return static_cast<size_t>(mixed);
    }
};
