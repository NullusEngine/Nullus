#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "Rendering/Data/ObjectDataLimits.h"

namespace NLS::Engine
{
/** @brief Allocates non-overlapping object data for one set of visible draw queues. */
class SceneObjectIndexAllocator
{
public:
    /** @brief Prepares a reservation bitmap sized for the expected draw count.
     * @param drawCount Number of draws before instancing or splitting.
     */
    explicit SceneObjectIndexAllocator(size_t drawCount)
        : m_limit(NLS::Render::GetMaxObjectDataCount())
    {
        m_words.reserve((drawCount + kWordBits - 1u) / kWordBits);
    }

    /** @brief Excludes a trusted object index from dynamic ranges before assignment starts.
     * @param index Stable object data index.
     */
    void Reserve(uint32_t index)
    {
        if (index >= m_limit)
            return;
        const auto word = index / kWordBits;
        if (word >= m_words.size())
            m_words.resize(word + 1u);
        m_words[word].reserved |= uint64_t{1} << (index % kWordBits);
    }

    /** @brief Assigns a stable slot to the first draw that requests it.
     * @param index Stable object data index.
     * @return Whether the index was reserved and still available.
     */
    [[nodiscard]] bool TryClaim(uint32_t index)
    {
        const auto word = index / kWordBits;
        if (word >= m_words.size())
            return false;
        auto& bits = m_words[word];
        const auto mask = uint64_t{1} << (index % kWordBits);
        if ((bits.reserved & mask) == 0u || (bits.claimed & mask) != 0u)
            return false;
        bits.claimed |= mask;
        return true;
    }

    /** @brief Finds a contiguous range outside all stable reservations.
     * @param count Number of consecutive object records.
     * @param index First element of the range on success.
     * @return Whether the complete range fits.
     */
    [[nodiscard]] bool TryAllocate(uint32_t count, uint32_t& index)
    {
        uint32_t last = 0u;
        while (NLS::Render::TryResolveObjectDataRangeEnd(m_next, count, last))
        {
            auto word = m_next / kWordBits;
            const auto lastWord = last / kWordBits;
            auto mask = ~uint64_t{0} << (m_next % kWordBits);
            auto conflict = m_limit;
            for (; word < m_words.size() && word <= lastWord; ++word)
            {
                const auto reserved = m_words[word].reserved & mask;
                if (reserved != 0u)
                {
                    conflict = word * kWordBits + static_cast<uint32_t>(std::countr_zero(reserved));
                    break;
                }
                mask = ~uint64_t{0};
            }
            if (conflict > last)
            {
                index = m_next;
                m_next = last + 1u;
                return true;
            }
            m_next = conflict + 1u;
        }
        return false;
    }

    /** @brief Keeps reservations when a failed in-place plan must split draws. */
    void ResetAssignments()
    {
        m_next = 0u;
        for (auto& bits : m_words)
            bits.claimed = 0u;
    }

private:
    static constexpr uint32_t kWordBits = 64u;
    struct Word
    {
        uint64_t reserved = 0u;
        uint64_t claimed = 0u;
    };

    const uint32_t m_limit;
    uint32_t m_next = 0u;
    std::vector<Word> m_words;
};
} // namespace NLS::Engine
