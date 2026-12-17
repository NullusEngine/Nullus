#include "UI/Controls/ToolbarSearchField.h"

#include "UI/Controls/ControlGeometry.h"
#include "UI/Rendering/UiPaintContext.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace NLS::UI
{
namespace
{
    // A thin diagonal bar at 45 degrees, as a convex fan of four points.
    void AddDiagonalBar(
        UIDrawSnapshot& snapshot,
        const NLS::Maths::Vector2& from, const NLS::Maths::Vector2& to, const float halfWidth,
        const std::array<float, 4>& color, const uint32_t clipIndex, const uint64_t sortKey)
    {
        const float length = std::sqrt((to.x - from.x) * (to.x - from.x) + (to.y - from.y) * (to.y - from.y));
        if (length <= 0.0f)
            return;
        const float nx = -(to.y - from.y) / length * halfWidth;
        const float ny = (to.x - from.x) / length * halfWidth;
        snapshot.AddTriangleFan(
            {
                { from.x + nx, from.y + ny },
                { to.x + nx, to.y + ny },
                { to.x - nx, to.y - ny },
                { from.x - nx, from.y - ny },
            },
            color, clipIndex, sortKey);
    }
}

ToolbarSearchField::ToolbarSearchField(std::string name, const NLS::Guid nodeGuid)
    : TextField(UIElementType::ToolbarSearchField, std::move(name), nodeGuid)
{
    TextFieldOptions options;
    options.placeholder = "Search";
    TextField::Synchronize({}, options);
}

void ToolbarSearchField::OnPaint(UiPaintContext& context) const
{
    TextField::OnPaint(context);
    if (!context.IsValid())
        return;

    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    const auto& style = GetStyle();
    const float opacity = (std::clamp)(style.opacity, 0.0f, 1.0f);
    const std::array<float, 4> glyphColour{
        style.color.r, style.color.g, style.color.b, style.color.a * opacity * 0.7f };
    const auto clipIndex = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth()) + 2u;
    const float centreY = rect.y + rect.height * 0.5f;
    auto& snapshot = context.Snapshot();

    // The magnifier: a ring with a short handle toward the bottom-right.
    const NLS::Maths::Vector2 lensCentre{ rect.x + 11.0f, centreY - 1.0f };
    constexpr float kPi = 3.14159265358979323846f;
    snapshot.AddRing({ lensCentre.x, lensCentre.y }, 3.2f, 4.4f, 0.0f, kPi * 2.0f, glyphColour, 24u, clipIndex, depth);
    AddDiagonalBar(
        snapshot,
        { lensCentre.x + 2.6f, lensCentre.y + 2.6f },
        { lensCentre.x + 6.2f, lensCentre.y + 6.2f },
        0.9f, glyphColour, clipIndex, depth);

    // The clear affordance appears only while there is text to clear.
    if (!GetEditBuffer().empty())
    {
        const float centreX = rect.x + rect.width - 11.0f;
        AddDiagonalBar(
            snapshot,
            { centreX - 3.5f, centreY - 3.5f }, { centreX + 3.5f, centreY + 3.5f },
            0.9f, glyphColour, clipIndex, depth);
        AddDiagonalBar(
            snapshot,
            { centreX - 3.5f, centreY + 3.5f }, { centreX + 3.5f, centreY - 3.5f },
            0.9f, glyphColour, clipIndex, depth);
    }
}

void ToolbarSearchField::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::PointerDown && !GetEditBuffer().empty())
    {
        const float localX = event.position.x - GetSurfaceOrigin(*this).x;
        if (localX >= GetLayoutRect().width - 20.0f)
        {
            if (!IsEditing())
                (void)BeginEdit(false);
            (void)SelectAll();
            (void)DeleteBackward();
            event.requestPointerCapture = true;
            event.consumed = true;
            return;
        }
    }
    TextField::OnDefaultAction(event);
}
}
