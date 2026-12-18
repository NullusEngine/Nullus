#include "UI/Controls/Shape.h"

#include "UI/Rendering/UIRenderDevice.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace NLS::UI
{
Shape::Shape(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Shape, std::move(name), nodeGuid)
{
}

namespace
{
    void AppendFan(
        std::vector<std::array<NLS::Maths::Vector2, 3>>& out,
        const std::vector<NLS::Maths::Vector2>& points)
    {
        if (points.size() < 3u)
            return;
        for (size_t index = 2u; index < points.size(); ++index)
            out.push_back({ points[0], points[index - 1u], points[index] });
    }
} // namespace

void Shape::TakeGeometryFrom(Shape& source)
{
    if (this == &source)
        return;

    const auto sameTriangle = [](const Triangle& left, const Triangle& right)
    {
        if (left.color.r != right.color.r || left.color.g != right.color.g || left.color.b != right.color.b || left.color.a != right.color.a)
            return false;
        for (size_t index = 0; index < left.points.size(); ++index)
        {
            if (left.points[index].x != right.points[index].x || left.points[index].y != right.points[index].y)
                return false;
        }
        return true;
    };
    const bool changed = !std::equal(m_triangles.begin(), m_triangles.end(), source.m_triangles.begin(), source.m_triangles.end(), sameTriangle);
    m_triangles = std::move(source.m_triangles);
    m_pickTest = std::move(source.m_pickTest);
    if (changed)
        MarkPaintDirty();
}

void Shape::SetLocalPickTest(PickTest test)
{
    m_pickTest = std::move(test);
}

bool Shape::AcceptsLocalPick(const NLS::Maths::Vector2 point) const
{
    return !m_pickTest || m_pickTest(point);
}

Shape& Shape::AddShapeTriangle(
    const NLS::Maths::Vector2& a,
    const NLS::Maths::Vector2& b,
    const NLS::Maths::Vector2& c,
    const NLS::Maths::Color& color)
{
    m_triangles.push_back({ { a, b, c }, color });
    MarkPaintDirty();
    return *this;
}

Shape& Shape::AddShapePolyline(
    const std::vector<NLS::Maths::Vector2>& points,
    const float width,
    const NLS::Maths::Color& color)
{
    if (width <= 0.0f || points.size() < 2u)
        return *this;

    // The half-width each side of the centre line. Computed rather than taken as a parameter because a caller
    // thinking in terms of a line's thickness should not have to halve it.
    const float half = width * 0.5f;

    // The offset direction of each segment, perpendicular to it. Kept per segment rather than per vertex because
    // a mitred join needs both segments' offsets, and averaging them is what keeps a corner closed.
    std::vector<NLS::Maths::Vector2> offsets;
    offsets.reserve(points.size() - 1u);

    for (size_t index = 1u; index < points.size(); ++index)
    {
        const NLS::Maths::Vector2 delta {
            points[index].x - points[index - 1u].x,
            points[index].y - points[index - 1u].y };

        const float length = std::sqrt(delta.x * delta.x + delta.y * delta.y);
        if (length <= 0.0f)
        {
            // A repeated point has no direction, so it contributes no segment. Skipping it rather than
            // offsetting by a zero vector avoids a degenerate quad whose winding is undefined.
            offsets.push_back({ 0.0f, 0.0f });
            continue;
        }

        offsets.push_back({ -delta.y / length * half, delta.x / length * half });
    }

    for (size_t index = 1u; index < points.size(); ++index)
    {
        const NLS::Maths::Vector2& offset = offsets[index - 1u];
        if (offset.x == 0.0f && offset.y == 0.0f)
            continue;

        const NLS::Maths::Vector2& from = points[index - 1u];
        const NLS::Maths::Vector2& to = points[index];

        // One quad per segment, as two triangles. The previous segment's offset and the next one's are both
        // applied at the shared vertex, which is the mitred join -- the corner is closed by the union of the two
        // quads rather than by a separate cap.
        const NLS::Maths::Vector2 quad[4] = {
            { from.x + offset.x, from.y + offset.y },
            { to.x + offset.x,   to.y + offset.y },
            { to.x - offset.x,   to.y - offset.y },
            { from.x - offset.x, from.y - offset.y },
        };

        m_triangles.push_back({ { quad[0], quad[1], quad[2] }, color });
        m_triangles.push_back({ { quad[0], quad[2], quad[3] }, color });
    }

    MarkPaintDirty();
    return *this;
}

Shape& Shape::AddShapeLine(
    const NLS::Maths::Vector2& from,
    const NLS::Maths::Vector2& to,
    const float width,
    const NLS::Maths::Color& color)
{
    // Two points and no join, so the polyline's machinery would be all setup and one iteration.
    std::vector<NLS::Maths::Vector2> points;
    points.push_back(from);
    points.push_back(to);
    return AddShapePolyline(points, width, color);
}

Shape& Shape::AddShapeBezier(
    const NLS::Maths::Vector2& start,
    const NLS::Maths::Vector2& controlA,
    const NLS::Maths::Vector2& controlB,
    const NLS::Maths::Vector2& end,
    const float width,
    const NLS::Maths::Color& color,
    const uint32_t segments)
{
    if (width <= 0.0f || segments < 2u)
        return *this;

    // Flattened first, then drawn as a polyline. The alternative -- drawing each segment with its own tangent
    // offset -- would put a notch at every join, because the offsets would be computed per segment and the
    // quads would not share a vertex.
    std::vector<NLS::Maths::Vector2> points;
    points.reserve(segments + 1u);

    for (uint32_t index = 0u; index <= segments; ++index)
    {
        const float t = static_cast<float>(index) / static_cast<float>(segments);
        const float u = 1.0f - t;

        // The cubic in Bernstein form. Written out rather than looped over the four terms because the weights
        // are what a reader checks, and a loop hides them.
        const float w0 = u * u * u;
        const float w1 = 3.0f * u * u * t;
        const float w2 = 3.0f * u * t * t;
        const float w3 = t * t * t;

        points.push_back({
            start.x * w0 + controlA.x * w1 + controlB.x * w2 + end.x * w3,
            start.y * w0 + controlA.y * w1 + controlB.y * w2 + end.y * w3 });
    }

    return AddShapePolyline(points, width, color);
}

Shape& Shape::AddShapePolygon(
    const std::vector<NLS::Maths::Vector2>& points,
    const NLS::Maths::Color& color)
{
    std::vector<std::array<NLS::Maths::Vector2, 3>> triangles;
    AppendFan(triangles, points);
    for (const auto& triangle : triangles)
        m_triangles.push_back({ triangle, color });

    if (!triangles.empty())
        MarkPaintDirty();
    return *this;
}

Shape& Shape::AddShapeCircle(
    const NLS::Maths::Vector2& center,
    const float radius,
    const NLS::Maths::Color& color,
    const uint32_t segments)
{
    if (radius <= 0.0f || segments < 3u)
        return *this;

    const float step = 6.283185307179586f / static_cast<float>(segments);
    std::vector<NLS::Maths::Vector2> points;
    points.reserve(segments);
    for (uint32_t index = 0u; index < segments; ++index)
    {
        const float angle = step * static_cast<float>(index);
        points.push_back({ center.x + radius * std::cos(angle),
            center.y + radius * std::sin(angle) });
    }
    return AddShapePolygon(points, color);
}

Shape& Shape::AddShapeRing(
    const NLS::Maths::Vector2& center,
    const float innerRadius,
    const float outerRadius,
    const float startAngle,
    const float sweepAngle,
    const NLS::Maths::Color& color,
    const uint32_t segments)
{
    // An inner radius at or past the outer one has no band to draw; emitting it would produce
    // inverted geometry that draws over itself.
    if (outerRadius <= 0.0f || innerRadius < 0.0f || innerRadius >= outerRadius ||
        segments < 2u || sweepAngle == 0.0f)
    {
        return *this;
    }

    const float step = sweepAngle / static_cast<float>(segments);
    for (uint32_t index = 0u; index < segments; ++index)
    {
        const float angle0 = startAngle + step * static_cast<float>(index);
        const float angle1 = angle0 + step;
        const NLS::Maths::Vector2 inner0 { center.x + innerRadius * std::cos(angle0),
            center.y + innerRadius * std::sin(angle0) };
        const NLS::Maths::Vector2 outer0 { center.x + outerRadius * std::cos(angle0),
            center.y + outerRadius * std::sin(angle0) };
        const NLS::Maths::Vector2 inner1 { center.x + innerRadius * std::cos(angle1),
            center.y + innerRadius * std::sin(angle1) };
        const NLS::Maths::Vector2 outer1 { center.x + outerRadius * std::cos(angle1),
            center.y + outerRadius * std::sin(angle1) };

        // The band between two angular samples is the quad inner0-outer0-outer1-inner1,
        // which has to be two triangles because the format draws triangles.
        m_triangles.push_back({ { inner0, outer0, outer1 }, color });
        m_triangles.push_back({ { inner0, outer1, inner1 }, color });
    }

    MarkPaintDirty();
    return *this;
}

void Shape::ClearShapes()
{
    if (m_triangles.empty())
        return;
    m_triangles.clear();
    MarkPaintDirty();
}

void Shape::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid() || m_triangles.empty())
        return;

    PaintTriangles(context, context.ToSurface(GetLayoutRect()), nullptr);
}

void Shape::PaintShadowLayer(UiPaintContext& context, const NLS::Maths::Rect& bounds, const NLS::Maths::Color& color) const
{
    if (m_triangles.empty())
        UIElement::PaintShadowLayer(context, bounds, color);
    else
        PaintTriangles(context, bounds, &color);
}

void Shape::PaintTriangles(UiPaintContext& context, const NLS::Maths::Rect& rect, const NLS::Maths::Color* shadow) const
{
    const auto& layout = GetLayoutRect();
    if (rect.width <= 0.0f || rect.height <= 0.0f || layout.width <= 0.0f || layout.height <= 0.0f)
        return;

    const float scaleX = rect.width / layout.width;
    const float scaleY = rect.height / layout.height;
    auto& snapshot = context.Snapshot();
    const auto clipIndex = context.GetClipIndex();
    const auto sortKey = static_cast<uint64_t>(context.GetDepth());
    const auto opacity = shadow ? shadow->a : GetStyle().opacity;
    constexpr uint32_t maxBatchSize = (std::min)(UIRenderDevice::MaxVerticesPerPage, UIRenderDevice::MaxIndicesPerPage);
    const auto firstBatch = snapshot.batches.size();
    for (const auto& triangle : m_triangles)
    {
        const auto& color = shadow ? *shadow : triangle.color;
        const float alpha = std::clamp(triangle.color.a * opacity, 0.0f, 1.0f);
        if (alpha <= 0.0f)
            continue;

        if (snapshot.batches.size() == firstBatch || snapshot.batches.back().vertexCount + 3u > maxBatchSize)
        {
            auto& batch = snapshot.batches.emplace_back();
            batch.firstVertex = static_cast<uint32_t>(snapshot.vertices.size());
            batch.firstIndex = static_cast<uint32_t>(snapshot.indices.size());
            batch.clipIndex = clipIndex;
            batch.sortKey = sortKey;
            batch.maskStackIndex = snapshot.currentMaskStackIndex;
        }

        auto& batch = snapshot.batches.back();
        for (const auto& point : triangle.points)
        {
            snapshot.vertices.push_back({{rect.x + point.x * scaleX, rect.y + point.y * scaleY}, {0.0f, 0.0f}, {color.r, color.g, color.b, alpha}});
            snapshot.indices.push_back(batch.vertexCount++);
        }
        batch.indexCount = batch.vertexCount;
    }

    snapshot.diagnostics.batchCount = static_cast<uint32_t>(snapshot.batches.size());
    snapshot.diagnostics.uploadedVertexBytes = snapshot.vertices.size() * sizeof(UIDrawVertex);
    snapshot.diagnostics.uploadedIndexBytes = snapshot.indices.size() * sizeof(uint32_t);
}
} // namespace NLS::UI
