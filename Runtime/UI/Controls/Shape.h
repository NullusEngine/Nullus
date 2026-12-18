#pragma once

#include "Reflection/Macros.h"
#include "UI/Core/UIElement.h"

#include <array>
#include <functional>
#include <vector>

#include "Controls/Shape.generated.h"

namespace NLS::UI
{
// Geometry in element-local coordinates. Only Shape holds the tessellated primitives.
CLASS(NLS_UI_API Shape final, ElementType("Shape")) : public UIElement
{
public:
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new Shape(std::move(name), nodeGuid);
    }

    explicit Shape(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

    Shape& AddShapeTriangle(const NLS::Maths::Vector2& a, const NLS::Maths::Vector2& b,
        const NLS::Maths::Vector2& c, const NLS::Maths::Color& color);
    Shape& AddShapePolyline(const std::vector<NLS::Maths::Vector2>& points, float width,
        const NLS::Maths::Color& color);
    Shape& AddShapeLine(const NLS::Maths::Vector2& from, const NLS::Maths::Vector2& to,
        float width, const NLS::Maths::Color& color);
    Shape& AddShapeBezier(const NLS::Maths::Vector2& start, const NLS::Maths::Vector2& controlA,
        const NLS::Maths::Vector2& controlB, const NLS::Maths::Vector2& end,
        float width, const NLS::Maths::Color& color, uint32_t segments = 16u);
    // The polygon must be convex and its points consistently wound.
    Shape& AddShapePolygon(const std::vector<NLS::Maths::Vector2>& points, const NLS::Maths::Color& color);
    Shape& AddShapeCircle(const NLS::Maths::Vector2& center, float radius,
        const NLS::Maths::Color& color, uint32_t segments = 16u);
    Shape& AddShapeRing(const NLS::Maths::Vector2& center, float innerRadius, float outerRadius,
        float startAngle, float sweepAngle, const NLS::Maths::Color& color, uint32_t segments = 16u);
    void ClearShapes();
    void TakeGeometryFrom(Shape& source);
    using PickTest = std::function<bool(NLS::Maths::Vector2)>;
    void SetLocalPickTest(PickTest test);
    [[nodiscard]] bool HasShapes() const { return !m_triangles.empty(); }
    [[nodiscard]] size_t GetShapePrimitiveCount() const { return m_triangles.size(); }

protected:
    void OnPaint(UiPaintContext& context) const override;
    void PaintShadowLayer(UiPaintContext & context, const NLS::Maths::Rect& bounds, const NLS::Maths::Color& color) const override;
    bool AcceptsLocalPick(NLS::Maths::Vector2 point) const override;

private:
    /**
     * @brief Emits the retained triangles at the requested bounds.
     * @param context Current surface, depth and clipping state.
     * @param bounds Destination of the shape in surface coordinates.
     * @param shadow Optional shadow color in place of the source colors.
     */
    void PaintTriangles(UiPaintContext & context, const NLS::Maths::Rect& bounds, const NLS::Maths::Color* shadow) const;

    struct Triangle
    {
        std::array<NLS::Maths::Vector2, 3> points;
        NLS::Maths::Color color;
    };
    std::vector<Triangle> m_triangles;
    PickTest m_pickTest;
};
} // namespace NLS::UI
