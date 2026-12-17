#pragma once

#include "UI/Layout/UICommon.h"

#include <memory>
#include <utility>
#include <vector>

namespace NLS::UI
{
/** @brief Recycles style storage during one panel rebuild without retaining controls or listeners. */
class PanelStylePool final
{
public:
    using Storage = std::vector<std::unique_ptr<UIStyle>>;

    /**
     * @brief Binds a panel's spare styles to this thread until the rebuild ends.
     * @param spare Storage from the last rebuild, or null if there is no previous surface.
     */
    explicit PanelStylePool(Storage* spare)
        : m_previous(s_current)
    {
        if (spare)
        {
            m_spare = std::move(*spare);
            // Recycling runs inside element destructors and must never allocate.
            m_spare.reserve(kMaxStyles);
        }
        s_current = this;
    }

    /** @brief Restores the outer panel when builds are nested. */
    ~PanelStylePool() { s_current = m_previous; }

    PanelStylePool(const PanelStylePool&) = delete;
    PanelStylePool& operator=(const PanelStylePool&) = delete;

    /**
     * @brief Transfers the remaining storage back to its panel.
     * @return Styles available to the next rebuild.
     */
    [[nodiscard]] Storage TakeSpare() { return std::move(m_spare); }

    /**
     * @brief Returns a fully initialized style with exclusive ownership.
     * @param source Style to copy, or null for the authored defaults.
     * @return A new or recycled style.
     */
    [[nodiscard]] static std::unique_ptr<UIStyle> Acquire(const UIStyle* source)
    {
        if (!s_current || s_current->m_spare.empty())
            return source ? std::make_unique<UIStyle>(*source) : std::make_unique<UIStyle>();

        auto& spare = s_current->m_spare;
        auto style = std::move(spare.back());
        spare.pop_back();
        static const UIStyle defaults{};
        *style = source ? *source : defaults;
        return style;
    }

    /**
     * @brief Keeps a discarded style only while a panel is rebuilding and has capacity.
     * @param style Owned style of the retiring element.
     */
    static void Recycle(std::unique_ptr<UIStyle>& style) noexcept
    {
        if (!style || !s_current)
            return;
        auto& spare = s_current->m_spare;
        if (spare.size() < kMaxStyles && spare.size() < spare.capacity())
            spare.push_back(std::move(style));
    }

private:
    static constexpr size_t kMaxStyles = 192u;
    static inline thread_local PanelStylePool* s_current = nullptr;
    Storage m_spare;
    PanelStylePool* m_previous;
};
} // namespace NLS::UI
