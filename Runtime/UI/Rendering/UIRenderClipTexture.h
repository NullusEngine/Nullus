#pragma once

#include "UI/UIDef.h"
#include "UI/Rendering/UIRenderCommandList.h"

#include <array>
#include <cstdint>
#include <vector>

namespace NLS::UI
{
    // CPU-side clip rect table. A renderer uploads the entries as a float texture and commands address a rect by
    // index, which keeps clip data out of the per-vertex stream and lets identical clips share one slot.
    class UIRenderClipTexture final
    {
    public:
        uint32_t Add(const UIClipRect& clip)
        {
            const std::array<float, 4> entry{ clip.left, clip.top, clip.right, clip.bottom };
            for (uint32_t index = 0u; index < static_cast<uint32_t>(m_entries.size()); ++index)
            {
                if (m_entries[index] == entry)
                    return index;
            }
            m_entries.push_back(entry);
            return static_cast<uint32_t>(m_entries.size() - 1u);
        }

        void Reset() { m_entries.clear(); }

        [[nodiscard]] std::size_t GetCount() const { return m_entries.size(); }
        [[nodiscard]] const std::vector<std::array<float, 4>>& GetEntries() const { return m_entries; }
        [[nodiscard]] const std::array<float, 4>* Get(const uint32_t index) const
        {
            return index < m_entries.size() ? &m_entries[index] : nullptr;
        }

    private:
        std::vector<std::array<float, 4>> m_entries;
    };
}