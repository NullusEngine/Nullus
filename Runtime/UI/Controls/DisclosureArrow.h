#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/DisclosureArrow.generated.h"

#include <array>
#include <cstdint>
#include <string>

namespace NLS::UI
{
class UiPaintContext;
struct UIDrawSnapshot;

/// @brief Direction of a disclosure triangle relative to its control.
enum class DisclosureArrowDirection : std::uint8_t
{
    Right,
    Down,
    Up,
    Left
};

// Draws a filled disclosure triangle inside the supplied element-local rectangle.
NLS_UI_API void DrawDisclosureArrow(
    UiPaintContext& context,
    const NLS::Maths::Rect& bounds,
    DisclosureArrowDirection direction,
    const NLS::Maths::Color& color);

/**
 * @brief Draws a disclosure triangle in a snapshot with explicit clipping and paint order.
 * @param snapshot Destination draw list.
 * @param bounds Surface rectangle containing the triangle.
 * @param direction Direction to point.
 * @param color Final RGBA tint.
 * @param clipIndex Clip in the destination snapshot.
 * @param sortKey Paint order within the snapshot.
 */
NLS_UI_API void DrawDisclosureArrow(UIDrawSnapshot& snapshot,
                                    const NLS::Maths::Rect& bounds,
                                    DisclosureArrowDirection direction,
                                    const std::array<float, 4>& color,
                                    uint32_t clipIndex,
                                    uint64_t sortKey);

// A small, non-interactive retained element for disclosure/menu arrows. Its parent owns the hit target.
CLASS(NLS_UI_API DisclosureArrow final, ElementType("DisclosureArrow")) : public UIElement
{
public:
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new DisclosureArrow(std::move(name), nodeGuid);
    }

    DisclosureArrow(std::string name, NLS::Guid nodeGuid);

    explicit DisclosureArrow(
        std::string name = {},
        DisclosureArrowDirection direction = DisclosureArrowDirection::Right);

    [[nodiscard]] DisclosureArrowDirection GetDirection() const { return m_direction; }
    /**
     * @brief Updates the triangle when a retained foldout changes state.
     * @param direction Direction to paint.
     */
    void SetDirection(DisclosureArrowDirection direction)
    {
        if (m_direction == direction)
            return;
        m_direction = direction;
        MarkPaintDirtyForElement();
    }

    void SetArrowColor(NLS::Maths::Color color) { SetColor(color); }

protected:
    void OnPaint(UiPaintContext& context) const override;

private:
    DisclosureArrowDirection m_direction;
};
}
