#include "UI/Rendering/UIVectorPath.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace NLS::UI
{
namespace
{
    constexpr float kEpsilon = 1e-6f;

    struct Contour
    {
        std::vector<NLS::Maths::Vector2> points;
        bool closed = false;
    };

    float DistanceSquared(const NLS::Maths::Vector2 a, const NLS::Maths::Vector2 b)
    {
        const auto dx = b.x - a.x;
        const auto dy = b.y - a.y;
        return dx * dx + dy * dy;
    }

    float Cross(const NLS::Maths::Vector2 a, const NLS::Maths::Vector2 b,
        const NLS::Maths::Vector2 c)
    {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    }

    // Distance from p to the segment [a,b], used as the flatness test for curves.
    float DistanceSquaredToSegment(const NLS::Maths::Vector2 p, const NLS::Maths::Vector2 a,
        const NLS::Maths::Vector2 b)
    {
        const auto ab = b - a;
        const float lengthSquared = ab.LengthSquared();
        if (lengthSquared <= kEpsilon)
            return DistanceSquared(p, a);
        const float t = std::clamp(NLS::Maths::Vector2::Dot(p - a, ab) / lengthSquared, 0.0f, 1.0f);
        return DistanceSquared(p, a + ab * t);
    }

    void FlattenQuadratic(const NLS::Maths::Vector2 p0, const NLS::Maths::Vector2 p1,
        const NLS::Maths::Vector2 p2, const float toleranceSquared, const int depth,
        std::vector<NLS::Maths::Vector2>& output)
    {
        if (depth >= 12 || DistanceSquaredToSegment(p1, p0, p2) <= toleranceSquared)
        {
            output.push_back(p2);
            return;
        }
        const auto p01 = (p0 + p1) * 0.5f;
        const auto p12 = (p1 + p2) * 0.5f;
        const auto p012 = (p01 + p12) * 0.5f;
        FlattenQuadratic(p0, p01, p012, toleranceSquared, depth + 1, output);
        FlattenQuadratic(p012, p12, p2, toleranceSquared, depth + 1, output);
    }

    void FlattenCubic(const NLS::Maths::Vector2 p0, const NLS::Maths::Vector2 p1,
        const NLS::Maths::Vector2 p2, const NLS::Maths::Vector2 p3,
        const float toleranceSquared, const int depth,
        std::vector<NLS::Maths::Vector2>& output)
    {
        if (depth >= 12 ||
            (DistanceSquaredToSegment(p1, p0, p3) <= toleranceSquared &&
                DistanceSquaredToSegment(p2, p0, p3) <= toleranceSquared))
        {
            output.push_back(p3);
            return;
        }
        const auto p01 = (p0 + p1) * 0.5f;
        const auto p12 = (p1 + p2) * 0.5f;
        const auto p23 = (p2 + p3) * 0.5f;
        const auto p012 = (p01 + p12) * 0.5f;
        const auto p123 = (p12 + p23) * 0.5f;
        const auto p0123 = (p012 + p123) * 0.5f;
        FlattenCubic(p0, p01, p012, p0123, toleranceSquared, depth + 1, output);
        FlattenCubic(p0123, p123, p23, p3, toleranceSquared, depth + 1, output);
    }

    std::vector<Contour> BuildContours(const UIVectorPath& path, const float tolerance)
    {
        std::vector<Contour> contours;
        Contour current;
        bool hasCurrent = false;
        NLS::Maths::Vector2 currentPoint {};

        const float toleranceSquared = std::max(tolerance, 0.01f) * std::max(tolerance, 0.01f);
        const auto finish = [&contours, &current, &hasCurrent](const bool closed)
        {
            if (hasCurrent && !current.points.empty())
            {
                current.closed = closed;
                contours.push_back(std::move(current));
            }
            current = {};
            hasCurrent = false;
        };

        for (const auto& segment : path.GetSegments())
        {
            switch (segment.command)
            {
            case UIVectorPathCommand::MoveTo:
                finish(false);
                current.points.push_back(segment.p0);
                currentPoint = segment.p0;
                hasCurrent = true;
                break;
            case UIVectorPathCommand::LineTo:
                if (!hasCurrent)
                {
                    current.points.push_back(currentPoint);
                    hasCurrent = true;
                }
                current.points.push_back(segment.p0);
                currentPoint = segment.p0;
                break;
            case UIVectorPathCommand::QuadraticTo:
                if (!hasCurrent)
                {
                    current.points.push_back(currentPoint);
                    hasCurrent = true;
                }
                FlattenQuadratic(currentPoint, segment.p0, segment.p1, toleranceSquared, 0, current.points);
                currentPoint = segment.p1;
                break;
            case UIVectorPathCommand::CubicTo:
                if (!hasCurrent)
                {
                    current.points.push_back(currentPoint);
                    hasCurrent = true;
                }
                FlattenCubic(currentPoint, segment.p0, segment.p1, segment.p2, toleranceSquared, 0,
                    current.points);
                currentPoint = segment.p2;
                break;
            case UIVectorPathCommand::Close:
                if (hasCurrent)
                    finish(true);
                break;
            }
        }
        if (hasCurrent)
            finish(false);
        return contours;
    }

    // Removes consecutive duplicates and, for a closed contour, the redundant closing point.
    std::vector<NLS::Maths::Vector2> RemoveDuplicates(const std::vector<NLS::Maths::Vector2>& points,
        const bool closed)
    {
        std::vector<NLS::Maths::Vector2> result;
        result.reserve(points.size());
        for (const auto& point : points)
        {
            if (result.empty() || DistanceSquared(result.back(), point) > kEpsilon)
                result.push_back(point);
        }
        if (closed && result.size() >= 2u && DistanceSquared(result.front(), result.back()) <= kEpsilon)
            result.pop_back();
        return result;
    }

    // Removes collinear points so a rectangle with subdivided edges does not confuse the ear test.
    std::vector<NLS::Maths::Vector2> RemoveCollinear(const std::vector<NLS::Maths::Vector2>& points)
    {
        std::vector<NLS::Maths::Vector2> result = points;
        bool removed = true;
        while (removed && result.size() >= 3u)
        {
            removed = false;
            for (size_t index = 0u; index < result.size(); ++index)
            {
                const auto previous = result[(index + result.size() - 1u) % result.size()];
                const auto current = result[index];
                const auto next = result[(index + 1u) % result.size()];
                if (std::abs(Cross(previous, current, next)) <= kEpsilon)
                {
                    result.erase(result.begin() + static_cast<std::ptrdiff_t>(index));
                    removed = true;
                    break;
                }
            }
        }
        return result;
    }

    float SignedArea(const std::vector<NLS::Maths::Vector2>& points)
    {
        float area = 0.0f;
        for (size_t index = 0u; index < points.size(); ++index)
        {
            const auto& current = points[index];
            const auto& next = points[(index + 1u) % points.size()];
            area += current.x * next.y - next.x * current.y;
        }
        return area * 0.5f;
    }

    bool PointInTriangle(const NLS::Maths::Vector2 p, const NLS::Maths::Vector2 a,
        const NLS::Maths::Vector2 b, const NLS::Maths::Vector2 c)
    {
        const float ab = Cross(a, b, p);
        const float bc = Cross(b, c, p);
        const float ca = Cross(c, a, p);
        return (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f) ||
            (ab <= 0.0f && bc <= 0.0f && ca <= 0.0f);
    }
}

void UIVectorPath::Clear()
{
    m_segments.clear();
}

void UIVectorPath::MoveTo(const NLS::Maths::Vector2 point)
{
    m_segments.push_back({ UIVectorPathCommand::MoveTo, point });
}

void UIVectorPath::LineTo(const NLS::Maths::Vector2 point)
{
    m_segments.push_back({ UIVectorPathCommand::LineTo, point });
}

void UIVectorPath::QuadraticTo(const NLS::Maths::Vector2 control, const NLS::Maths::Vector2 end)
{
    m_segments.push_back({ UIVectorPathCommand::QuadraticTo, control, end });
}

void UIVectorPath::CubicTo(const NLS::Maths::Vector2 control1,
    const NLS::Maths::Vector2 control2, const NLS::Maths::Vector2 end)
{
    m_segments.push_back({ UIVectorPathCommand::CubicTo, control1, control2, end });
}

void UIVectorPath::Close()
{
    m_segments.push_back({ UIVectorPathCommand::Close });
}

void UIVectorPath::AddRectangle(const NLS::Maths::Rect& rect)
{
    MoveTo({ rect.x, rect.y });
    LineTo({ rect.x + rect.width, rect.y });
    LineTo({ rect.x + rect.width, rect.y + rect.height });
    LineTo({ rect.x, rect.y + rect.height });
    Close();
}

namespace
{
    bool SkipSeparators(const std::string_view text, size_t& offset)
    {
        while (offset < text.size())
        {
            const char character = text[offset];
            if (character == ',' || std::isspace(static_cast<unsigned char>(character)))
            {
                ++offset;
                continue;
            }
            break;
        }
        return offset < text.size();
    }

    bool ReadNumber(const std::string_view text, size_t& offset, float& value)
    {
        if (!SkipSeparators(text, offset))
            return false;
        // libc++ has no floating-point std::from_chars; strtod reports how much it consumed,
        // which is what the incremental parser needs to advance the offset.
        const std::string remainder(text.substr(offset));
        char* end = nullptr;
        const double parsed = std::strtod(remainder.c_str(), &end);
        const std::size_t consumed = end == nullptr ? 0u : static_cast<std::size_t>(end - remainder.c_str());
        if (consumed == 0u || !std::isfinite(parsed))
            return false;
        value = static_cast<float>(parsed);
        offset += consumed;
        return true;
    }

    bool ReadFlag(const std::string_view text, size_t& offset, bool& value)
    {
        if (!SkipSeparators(text, offset) || offset >= text.size())
            return false;
        if (text[offset] != '0' && text[offset] != '1')
            return false;
        value = text[offset] == '1';
        ++offset;
        return true;
    }

    bool ReadPoint(const std::string_view text, size_t& offset, NLS::Maths::Vector2& point)
    {
        return ReadNumber(text, offset, point.x) && ReadNumber(text, offset, point.y);
    }

    void AppendNumber(std::string& output, const float value)
    {
        if (!output.empty())
            output.push_back(' ');
        char buffer[64];
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
        output.append(buffer, result.ptr);
    }

    void AppendPoint(std::string& output, const NLS::Maths::Vector2 point)
    {
        AppendNumber(output, point.x);
        AppendNumber(output, point.y);
    }

    // Converts one SVG endpoint-parameterised arc into cubic Beziers. The endpoint form is what a path string carries;
    // the painter only tessellates cubics, so this is the one place the arc centre parameterisation is needed.
    void AppendArc(UIVectorPath& path, const NLS::Maths::Vector2 from, float rx, float ry,
        const float rotationDegrees, const bool largeArc, const bool sweep,
        const NLS::Maths::Vector2 to)
    {
        if (rx == 0.0f || ry == 0.0f)
        {
            path.LineTo(to);
            return;
        }
        rx = std::abs(rx);
        ry = std::abs(ry);
        constexpr float pi = 3.14159265358979323846f;
        const float phi = rotationDegrees * pi / 180.0f;
        const float cosPhi = std::cos(phi);
        const float sinPhi = std::sin(phi);

        const float dx = (from.x - to.x) * 0.5f;
        const float dy = (from.y - to.y) * 0.5f;
        const float x1p = cosPhi * dx + sinPhi * dy;
        const float y1p = -sinPhi * dx + cosPhi * dy;

        float rx2 = rx * rx;
        float ry2 = ry * ry;
        const float x1p2 = x1p * x1p;
        const float y1p2 = y1p * y1p;
        const float lambda = x1p2 / rx2 + y1p2 / ry2;
        if (lambda > 1.0f)
        {
            const float scale = std::sqrt(lambda);
            rx *= scale;
            ry *= scale;
            rx2 = rx * rx;
            ry2 = ry * ry;
        }

        const float numerator = rx2 * ry2 - rx2 * y1p2 - ry2 * x1p2;
        const float denominator = rx2 * y1p2 + ry2 * x1p2;
        float coefficient = denominator > 0.0f
            ? std::sqrt((std::max)(0.0f, numerator / denominator))
            : 0.0f;
        if (largeArc == sweep)
            coefficient = -coefficient;

        const float cxp = coefficient * rx * y1p / ry;
        const float cyp = -coefficient * ry * x1p / rx;
        const float cx = cosPhi * cxp - sinPhi * cyp + (from.x + to.x) * 0.5f;
        const float cy = sinPhi * cxp + cosPhi * cyp + (from.y + to.y) * 0.5f;

        const float ux = (x1p - cxp) / rx;
        const float uy = (y1p - cyp) / ry;
        const float vx = (-x1p - cxp) / rx;
        const float vy = (-y1p - cyp) / ry;
        const float startAngle = std::atan2(uy, ux);
        float delta = std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
        if (!sweep && delta > 0.0f)
            delta -= 2.0f * pi;
        else if (sweep && delta < 0.0f)
            delta += 2.0f * pi;

        const int segments = (std::max)(1,
            static_cast<int>(std::ceil(std::abs(delta) / (pi * 0.5f))));
        const float step = delta / static_cast<float>(segments);
        const auto pointAt = [&](const float angle)
        {
            return NLS::Maths::Vector2 {
                cx + rx * cosPhi * std::cos(angle) - ry * sinPhi * std::sin(angle),
                cy + rx * sinPhi * std::cos(angle) + ry * cosPhi * std::sin(angle) };
        };
        const auto derivativeAt = [&](const float angle)
        {
            return NLS::Maths::Vector2 {
                -rx * cosPhi * std::sin(angle) - ry * sinPhi * std::cos(angle),
                -rx * sinPhi * std::sin(angle) + ry * cosPhi * std::cos(angle) };
        };

        for (int index = 0; index < segments; ++index)
        {
            const float a0 = startAngle + step * static_cast<float>(index);
            const float a1 = a0 + step;
            const auto p0 = pointAt(a0);
            const auto p1 = index == segments - 1 ? to : pointAt(a1);
            const float alpha = (4.0f / 3.0f) * std::tan(step * 0.25f);
            const auto c1 = p0 + derivativeAt(a0) * alpha;
            const auto c2 = p1 - derivativeAt(a1) * alpha;
            path.CubicTo(c1, c2, p1);
        }
    }
}

std::string WriteVectorPathData(const UIVectorPath& path)
{
    std::string output;
    for (const auto& segment : path.GetSegments())
    {
        switch (segment.command)
        {
        case UIVectorPathCommand::MoveTo:
            output += output.empty() ? "M" : " M";
            AppendPoint(output, segment.p0);
            break;
        case UIVectorPathCommand::LineTo:
            output += output.empty() ? "L" : " L";
            AppendPoint(output, segment.p0);
            break;
        case UIVectorPathCommand::QuadraticTo:
            output += output.empty() ? "Q" : " Q";
            AppendPoint(output, segment.p0);
            AppendPoint(output, segment.p1);
            break;
        case UIVectorPathCommand::CubicTo:
            output += output.empty() ? "C" : " C";
            AppendPoint(output, segment.p0);
            AppendPoint(output, segment.p1);
            AppendPoint(output, segment.p2);
            break;
        case UIVectorPathCommand::Close:
            output += output.empty() ? "Z" : " Z";
            break;
        }
    }
    return output;
}

bool ParseVectorPathData(const std::string_view text, UIVectorPath& path)
{
    UIVectorPath parsed;
    size_t offset = 0u;
    char command = '\0';
    bool relative = false;
    NLS::Maths::Vector2 current { 0.0f, 0.0f };
    NLS::Maths::Vector2 subpathStart { 0.0f, 0.0f };
    NLS::Maths::Vector2 lastCubicControl { 0.0f, 0.0f };
    NLS::Maths::Vector2 lastQuadControl { 0.0f, 0.0f };
    bool hasCubicControl = false;
    bool hasQuadControl = false;

    while (true)
    {
        if (!SkipSeparators(text, offset))
            break;
        const char currentCharacter = text[offset];
        if (std::isalpha(static_cast<unsigned char>(currentCharacter)))
        {
            relative = std::islower(static_cast<unsigned char>(currentCharacter)) != 0;
            command = static_cast<char>(std::toupper(static_cast<unsigned char>(currentCharacter)));
            if (command != 'M' && command != 'L' && command != 'H' && command != 'V' &&
                command != 'Q' && command != 'T' && command != 'C' && command != 'S' &&
                command != 'A' && command != 'Z')
            {
                return false;
            }
            ++offset;
            if (command == 'Z')
            {
                parsed.Close();
                current = subpathStart;
                hasCubicControl = false;
                hasQuadControl = false;
                command = '\0';
                continue;
            }
        }
        else if (command == '\0')
        {
            return false;
        }

        const auto readPoint = [&](NLS::Maths::Vector2& point)
        {
            if (!ReadPoint(text, offset, point))
                return false;
            if (relative)
                point = { point.x + current.x, point.y + current.y };
            return true;
        };

        if (command == 'M' || command == 'L')
        {
            NLS::Maths::Vector2 point;
            if (!readPoint(point))
                return false;
            if (command == 'M')
            {
                parsed.MoveTo(point);
                subpathStart = point;
                // Further coordinate pairs after a move are line-to commands, matching SVG.
                command = 'L';
            }
            else
            {
                parsed.LineTo(point);
            }
            current = point;
            hasCubicControl = false;
            hasQuadControl = false;
        }
        else if (command == 'H' || command == 'V')
        {
            float value = 0.0f;
            if (!ReadNumber(text, offset, value))
                return false;
            NLS::Maths::Vector2 point = current;
            if (command == 'H')
                point.x = relative ? current.x + value : value;
            else
                point.y = relative ? current.y + value : value;
            parsed.LineTo(point);
            current = point;
            hasCubicControl = false;
            hasQuadControl = false;
        }
        else if (command == 'Q')
        {
            NLS::Maths::Vector2 control;
            NLS::Maths::Vector2 end;
            if (!readPoint(control) || !readPoint(end))
                return false;
            parsed.QuadraticTo(control, end);
            lastQuadControl = control;
            hasQuadControl = true;
            hasCubicControl = false;
            current = end;
        }
        else if (command == 'T')
        {
            NLS::Maths::Vector2 end;
            if (!readPoint(end))
                return false;
            const NLS::Maths::Vector2 control = hasQuadControl
                ? NLS::Maths::Vector2 { current.x * 2.0f - lastQuadControl.x,
                    current.y * 2.0f - lastQuadControl.y }
                : current;
            parsed.QuadraticTo(control, end);
            lastQuadControl = control;
            hasQuadControl = true;
            hasCubicControl = false;
            current = end;
        }
        else if (command == 'C')
        {
            NLS::Maths::Vector2 control1;
            NLS::Maths::Vector2 control2;
            NLS::Maths::Vector2 end;
            if (!readPoint(control1) || !readPoint(control2) || !readPoint(end))
                return false;
            parsed.CubicTo(control1, control2, end);
            lastCubicControl = control2;
            hasCubicControl = true;
            hasQuadControl = false;
            current = end;
        }
        else if (command == 'S')
        {
            NLS::Maths::Vector2 control2;
            NLS::Maths::Vector2 end;
            if (!readPoint(control2) || !readPoint(end))
                return false;
            const NLS::Maths::Vector2 control1 = hasCubicControl
                ? NLS::Maths::Vector2 { current.x * 2.0f - lastCubicControl.x,
                    current.y * 2.0f - lastCubicControl.y }
                : current;
            parsed.CubicTo(control1, control2, end);
            lastCubicControl = control2;
            hasCubicControl = true;
            hasQuadControl = false;
            current = end;
        }
        else if (command == 'A')
        {
            float rx = 0.0f;
            float ry = 0.0f;
            float rotation = 0.0f;
            bool largeArc = false;
            bool sweep = false;
            NLS::Maths::Vector2 end;
            if (!ReadNumber(text, offset, rx) || !ReadNumber(text, offset, ry) ||
                !ReadNumber(text, offset, rotation) || !ReadFlag(text, offset, largeArc) ||
                !ReadFlag(text, offset, sweep) || !readPoint(end))
            {
                return false;
            }
            AppendArc(parsed, current, rx, ry, rotation, largeArc, sweep, end);
            current = end;
            hasCubicControl = false;
            hasQuadControl = false;
        }
        else
        {
            return false;
        }
    }
    path = std::move(parsed);
    return true;
}

uint32_t Painter2D::Render(UIDrawSnapshot& snapshot, const UIVectorPath& path,
    const UIVectorPaintOptions& options)
{
    const float opacity = std::clamp(options.opacity, 0.0f, 1.0f);
    if (path.IsEmpty() || opacity <= 0.0f)
        return 0u;

    const auto hasFill = options.fill.a * opacity > 0.0f;
    const auto hasStroke = options.strokeWidth > 0.0f && options.stroke.a * opacity > 0.0f;
    if (!hasFill && !hasStroke)
        return 0u;

    const std::array<float, 4> fillColor {
        options.fill.r, options.fill.g, options.fill.b, options.fill.a * opacity };
    const std::array<float, 4> strokeColor {
        options.stroke.r, options.stroke.g, options.stroke.b, options.stroke.a * opacity };

    const auto mapPoint = [&options](const NLS::Maths::Vector2 point)
    {
        return std::array<float, 2> {
            options.offset.x + point.x * options.scale.x,
            options.offset.y + point.y * options.scale.y };
    };

    const auto contours = BuildContours(path, options.tolerance);
    uint32_t triangles = 0u;

    const auto emitTriangle = [&](const NLS::Maths::Vector2 a, const NLS::Maths::Vector2 b,
        const NLS::Maths::Vector2 c)
    {
        snapshot.AddTriangle(mapPoint(a), mapPoint(b), mapPoint(c), fillColor,
            options.clipIndex, options.sortKey);
        ++triangles;
    };

    if (hasFill)
    {
        for (const auto& contour : contours)
        {
            // A fill closes an open subpath implicitly, so the duplicate-removal treats every contour as closed.
            auto points = RemoveDuplicates(contour.points, true);
            points = RemoveCollinear(points);
            if (points.size() < 3u)
                continue;

            // Ear clipping is written for a counter-clockwise polygon. `fillRule` is retained in the options for the
            // contour-bridging pass that even-odd will need; a single contour is solid either way.
            if (SignedArea(points) < 0.0f)
                std::reverse(points.begin(), points.end());

            std::vector<size_t> indices(points.size());
            for (size_t index = 0u; index < indices.size(); ++index)
                indices[index] = index;

            size_t guard = 0u;
            const size_t guardLimit = indices.size() * indices.size() + 1u;
            while (indices.size() > 3u && guard++ < guardLimit)
            {
                bool clipped = false;
                for (size_t cursor = 0u; cursor < indices.size(); ++cursor)
                {
                    const auto previous = indices[(cursor + indices.size() - 1u) % indices.size()];
                    const auto current = indices[cursor];
                    const auto next = indices[(cursor + 1u) % indices.size()];
                    if (Cross(points[previous], points[current], points[next]) <= kEpsilon)
                        continue;

                    bool containsPoint = false;
                    for (const auto test : indices)
                    {
                        if (test == previous || test == current || test == next)
                            continue;
                        if (PointInTriangle(points[test], points[previous], points[current], points[next]))
                        {
                            containsPoint = true;
                            break;
                        }
                    }
                    if (containsPoint)
                        continue;

                    emitTriangle(points[previous], points[current], points[next]);
                    indices.erase(indices.begin() + static_cast<std::ptrdiff_t>(cursor));
                    clipped = true;
                    break;
                }
                if (!clipped)
                    break;
            }

            // The remaining polygon is a triangle, or an ear-clipping fallback for a degenerate contour. Emitting a
            // fan from the first vertex at least keeps the intended silhouette rather than dropping the shape.
            for (size_t index = 2u; index < indices.size(); ++index)
                emitTriangle(points[indices[0]], points[indices[index - 1u]], points[indices[index]]);
        }
    }

    if (hasStroke)
    {
        const float halfWidth = options.strokeWidth * 0.5f;
        const auto emitDisc = [&](const NLS::Maths::Vector2 center)
        {
            constexpr uint32_t segments = 10u;
            std::vector<std::array<float, 2>> points;
            points.reserve(segments);
            for (uint32_t index = 0u; index < segments; ++index)
            {
                const float angle = 6.283185307f * static_cast<float>(index) / static_cast<float>(segments);
                points.push_back(mapPoint(center + NLS::Maths::Vector2 {
                    std::cos(angle) * halfWidth, std::sin(angle) * halfWidth }));
            }
            snapshot.AddTriangleFan(points, strokeColor, options.clipIndex, options.sortKey);
            triangles += segments - 2u;
        };

        for (const auto& contour : contours)
        {
            auto points = RemoveDuplicates(contour.points, contour.closed);
            if (points.empty())
                continue;
            if (points.size() == 1u)
            {
                emitDisc(points.front());
                continue;
            }

            const auto emitSegment = [&](const NLS::Maths::Vector2 a, const NLS::Maths::Vector2 b)
            {
                const auto direction = (b - a).Normalised();
                if (direction.LengthSquared() <= kEpsilon)
                    return;
                const auto normal = NLS::Maths::Vector2 { -direction.y * halfWidth, direction.x * halfWidth };
                const std::vector<std::array<float, 2>> quad {
                    mapPoint(a + normal), mapPoint(b + normal), mapPoint(b - normal), mapPoint(a - normal) };
                snapshot.AddTriangleFan(quad, strokeColor, options.clipIndex, options.sortKey);
                triangles += 2u;
            };

            for (size_t index = 1u; index < points.size(); ++index)
                emitSegment(points[index - 1u], points[index]);
            if (contour.closed)
                emitSegment(points.back(), points.front());

            // A disc at every vertex gives round joins and round caps without a separate join solver.
            for (const auto& point : points)
                emitDisc(point);
        }
    }

    return triangles;
}
}
