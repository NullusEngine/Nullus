#include "Core/SceneViewTransformHandles.h"
#include "Core/SceneViewControlRegistry.h"

#include <UI/Controls/Shape.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace NLS::Editor
{
namespace
{
using namespace Maths;
using Kind = SceneHandleKind;
constexpr float kHandlePoints = 80.0f;
constexpr float kPickDistance = 5.0f;
constexpr float kEpsilon = 0.00001f;
constexpr float kTau = 2.0f * std::numbers::pi_v<float>;
const std::array axes{Vector3::Right, Vector3::Up, Vector3::Forward};
const std::array colors{Color{219.0f / 255.0f, 62.0f / 255.0f, 29.0f / 255.0f, 0.93f}, Color{154.0f / 255.0f, 243.0f / 255.0f, 72.0f / 255.0f, 0.93f}, Color{58.0f / 255.0f, 122.0f / 255.0f, 248.0f / 255.0f, 0.93f}};
const Color neutral{0.8f, 0.8f, 0.8f, 0.93f};
constexpr float kCameraViewThreshold = 0.6f;
constexpr float kCos25 = 0.906307787f;
constexpr float kCos15 = 0.965925826f;
constexpr float kCos170 = -0.984807753f;
constexpr float kCos175 = -0.996194698f;

float InverseLerp(float a, float b, float value)
{
    return std::clamp((value - a) / (b - a), 0.0f, 1.0f);
}

float CameraViewLerp(const float dot)
{
    return std::max(InverseLerp(kCos25, kCos15, dot), InverseLerp(kCos170, kCos175, dot));
}

float Dot(Vector2 a, Vector2 b) { return a.x * b.x + a.y * b.y; }
Vector2 Unit(Vector2 a) { return a * (1.0f / std::max(kEpsilon, std::hypot(a.x, a.y))); }
float Cross(Vector2 a, Vector2 b) { return a.x * b.y - a.y * b.x; }
float Snap(float value, float step) { return step > 0 ? std::round(value / step) * step : value; }

std::optional<Vector2> Project(const SceneHandleView& view, Vector3 world)
{
    const auto clip = view.viewProjection * Vector4{world.x, world.y, world.z, 1};
    if (!std::isfinite(clip.w) || clip.w <= kEpsilon || clip.z < -clip.w || clip.z > clip.w) return std::nullopt;
    const Vector2 point{(1 + clip.x / clip.w) * view.size.x * 0.5f, (1 - clip.y / clip.w) * view.size.y * 0.5f};
    return std::isfinite(point.x) && std::isfinite(point.y) ? std::optional(point) : std::nullopt;
}

std::vector<Vector2> Square(Vector2 center, float halfSide)
{
    return {center + Vector2{-halfSide, -halfSide}, center + Vector2{halfSide, -halfSide},
        center + Vector2{halfSide, halfSide}, center + Vector2{-halfSide, halfSide}};
}

std::vector<Vector2> ScalePolygon(std::span<const Vector2> polygon, const float factor)
{
    Vector2 center{};
    for (const auto point : polygon) center += point;
    if (!polygon.empty()) center = center / static_cast<float>(polygon.size());
    std::vector<Vector2> result;
    result.reserve(polygon.size());
    for (const auto point : polygon) result.push_back(center + (point - center) * factor);
    return result;
}

float SegmentDistance(Vector2 point, Vector2 a, Vector2 b)
{
    const auto delta = b - a;
    const float along = std::clamp(Dot(point - a, delta) / std::max(kEpsilon, Dot(delta, delta)), 0.0f, 1.0f);
    const auto offset = point - a - delta * along;
    return std::hypot(offset.x, offset.y);
}

bool InPolygon(std::span<const Vector2> polygon, Vector2 point);

std::vector<Vector2> ConvexHull(std::vector<Vector2> points)
{
    std::sort(points.begin(), points.end(), [](const Vector2 a, const Vector2 b)
    {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    points.erase(std::unique(points.begin(), points.end(), [](const Vector2 a, const Vector2 b)
    {
        return a.x == b.x && a.y == b.y;
    }), points.end());
    if (points.size() < 3u) return points;

    std::vector<Vector2> hull(points.size() * 2u);
    size_t count = 0u;
    for (const auto point : points)
    {
        while (count >= 2u && Cross(hull[count - 1u] - hull[count - 2u], point - hull[count - 1u]) <= kEpsilon)
            --count;
        hull[count++] = point;
    }
    const auto lowerCount = count;
    for (size_t index = points.size() - 1u; index > 0u; --index)
    {
        const auto point = points[index - 1u];
        while (count > lowerCount && Cross(hull[count - 1u] - hull[count - 2u], point - hull[count - 1u]) <= kEpsilon)
            --count;
        hull[count++] = point;
    }
    hull.resize(count - 1u);
    return hull;
}

float PolygonDistance(std::span<const Vector2> polygon, const Vector2 point)
{
    if (polygon.size() < 3) return std::numeric_limits<float>::infinity();
    if (InPolygon(polygon, point)) return 0.0f;
    float distance = std::numeric_limits<float>::infinity();
    for (size_t index = 0; index < polygon.size(); ++index)
        distance = std::min(distance, SegmentDistance(point, polygon[index], polygon[(index + 1) % polygon.size()]));
    return distance;
}

bool InPolygon(std::span<const Vector2> polygon, Vector2 point)
{
    if (polygon.size() < 3) return false;
    bool positive = false, negative = false;
    for (size_t index = 0; index < polygon.size(); ++index)
    {
        auto a = polygon[index], b = polygon[(index + 1) % polygon.size()];
        const float cross = Cross(b - a, point - a);
        positive |= cross > kEpsilon;
        negative |= cross < -kEpsilon;
    }
    return positive != negative;
}

std::optional<Vector3> Unproject(const SceneHandleDrag& drag, Vector2 pointer, float z)
{
    const auto coord = drag.inverseViewProjection * Vector4{2 * pointer.x / drag.view.size.x - 1,
        1 - 2 * pointer.y / drag.view.size.y, z, 1};
    if (std::abs(coord.w) <= kEpsilon) return std::nullopt;
    const Vector3 point{coord.x / coord.w, coord.y / coord.w, coord.z / coord.w};
    return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z) ? std::optional(point) : std::nullopt;
}

std::optional<Vector3> OnPlane(const SceneHandleDrag& drag, Vector2 pointer, Vector3 normal)
{
    const auto near = Unproject(drag, pointer, 0.0f), far = Unproject(drag, pointer, 0.5f);
    if (!near || !far) return std::nullopt;
    const auto direction = Vector3::Normalize(*far - *near);
    const float dot = Vector3::Dot(direction, normal);
    if (std::abs(dot) <= 0.05f) return std::nullopt;
    return *near + direction * (Vector3::Dot(drag.pivot - *near, normal) / dot);
}

std::optional<float> RingAngle(const SceneHandleDrag& drag, Vector2 pointer, Vector3 normal)
{
    const auto current = OnPlane(drag, pointer, normal);
    if (!current || !drag.startWorld)
        return std::nullopt;
    const auto from = Vector3::Normalize(*drag.startWorld - drag.pivot);
    const auto to = Vector3::Normalize(*current - drag.pivot);
    if (Vector3::Length(from) <= kEpsilon || Vector3::Length(to) <= kEpsilon) return std::nullopt;
    return std::atan2(Vector3::Dot(normal, Vector3::Cross(from, to)), Vector3::Dot(from, to));
}

std::optional<float> AxisCoordinate(const SceneHandleDrag& drag, Vector2 pointer)
{
    const auto forward = drag.view.cameraRotation * Vector3::Forward;
    const auto normal = Vector3::Normalize(forward - drag.axis * Vector3::Dot(forward, drag.axis));
    const auto world = OnPlane(drag, pointer, normal);
    if (world) return Vector3::Dot(*world - drag.pivot, drag.axis);
    const auto start = Project(drag.view, drag.pivot);
    const auto end = Project(drag.view, drag.pivot + drag.axis);
    if (!start || !end) return std::nullopt;
    const auto delta = *end - *start;
    const float pixels = std::hypot(delta.x, delta.y);
    if (pixels <= kEpsilon) return std::nullopt;
    return Dot(pointer - *start, delta) / pixels;
}

Quaternion AngleAxis(Vector3 axis, float radians)
{
    const auto vector = axis * std::sin(radians * 0.5f);
    return {vector.x, vector.y, vector.z, std::cos(radians * 0.5f)};
}

EGizmoOperation Operation(Kind kind)
{
    switch (kind)
    {
    case Kind::RotateAxis: case Kind::RotateScreen: case Kind::RotateFree: return EGizmoOperation::ROTATE;
    case Kind::ScaleAxis: case Kind::ScaleUniform: return EGizmoOperation::SCALE;
    default: return EGizmoOperation::TRANSLATE;
    }
}
}

std::optional<SceneHandleFrame> BuildSceneHandleFrame(const SceneHandleView& view, const Maths::Matrix4& model,
    const Maths::Quaternion& basis, EGizmoOperation operation, bool freeMove)
{
    if (view.size.x <= 0 || view.size.y <= 0 || operation == EGizmoOperation::VIEW || operation == EGizmoOperation::RECT)
        return std::nullopt;
    const Vector3 pivot{model.data[3], model.data[7], model.data[11]};
    const auto forward = view.cameraRotation * Vector3::Forward;
    const auto right = view.cameraRotation * Vector3::Right;
    const auto up = view.cameraRotation * Vector3::Up;
    if (Vector3::Dot(pivot - view.cameraPosition, forward) <= kEpsilon) return std::nullopt;
    const auto center = Project(view, pivot);
    const auto oneUp = Project(view, pivot + up);
    if (!center || !oneUp || std::abs(oneUp->y - center->y) <= kEpsilon) return std::nullopt;
    const float size = kHandlePoints / std::abs(oneUp->y - center->y);
    SceneHandleFrame frame{view, model, pivot, size, {}};
    const std::array local{basis * axes[0], basis * axes[1], basis * axes[2]};
    const auto toEye = view.orthographic ? -forward : Vector3::Normalize(view.cameraPosition - pivot);
    const auto viewVector = view.orthographic ? forward : -toEye;
    const bool combined = operation == EGizmoOperation::TRANSFORM;
    const auto project = [&](Vector3 offset) { return Project(view, pivot + offset * size); };

    const auto ring = [&](Kind kind, int axis, Vector3 normal, Vector3 u, float radius, Color color, bool half) {
        auto v = Vector3::Cross(normal, u);
        if (half)
        {
            const auto facing = toEye - normal * Vector3::Dot(toEye, normal);
            if (Vector3::Length(facing) > 0.01f) { u = Vector3::Normalize(facing); v = Vector3::Cross(normal, u); }
            else half = false;
        }
        SceneTransformHandle handle{kind, axis, normal, {}, {}, {}, color};
        for (int index = 0; index <= 60; ++index)
        {
            const float fraction = static_cast<float>(index) / 60.0f;
            const float angle = kTau * (half ? fraction * 0.5f - 0.25f : fraction);
            const auto point = project((u * std::cos(angle) + v * std::sin(angle)) * radius);
            if (!point) return;
            handle.stroke.push_back(*point);
        }
        frame.handles.push_back(std::move(handle));
    };
    if (operation == EGizmoOperation::ROTATE || combined)
    {
        const float radius = combined ? 1.27f : 1.0f;
        if (!combined)
        {
            auto inside = Square(*center, radius * kHandlePoints);
            frame.handles.push_back({Kind::RotateFree, 0, right, up, {}, std::move(inside), neutral});
        }
        for (int axis = 0; axis < 3; ++axis)
            ring(Kind::RotateAxis, axis, local[axis], local[(axis + 1) % 3], radius, colors[axis], true);
        if (!combined) ring(Kind::RotateScreen, 0, forward, right, 1.1f, neutral, false);
        if (!combined) return frame;
    }

    if (operation == EGizmoOperation::TRANSLATE || combined)
    {
        if (freeMove)
            frame.handles.push_back({Kind::MoveScreen, 0, right, up, {}, Square(*center, 6.0f), neutral});
        else for (int i = 0; i < 3; ++i)
        {
            const int j = (i + 1) % 3, normal = (i + 2) % 3;
            const float planeLerp = std::max(CameraViewLerp(Vector3::Dot(viewVector, local[i])),
                CameraViewLerp(Vector3::Dot(viewVector, local[j])));
            if (planeLerp > kCameraViewThreshold || std::abs(Vector3::Dot(toEye, local[normal])) < 0.12f) continue;
            const auto u = local[i] * (Vector3::Dot(toEye, local[i]) < 0 ? -1.0f : 1.0f);
            const auto v = local[j] * (Vector3::Dot(toEye, local[j]) < 0 ? -1.0f : 1.0f);
            const float inner = 0.0f, outer = 0.375f;
            SceneTransformHandle plane{Kind::MovePlane, normal, u, v, {}, {}, colors[normal]};
            for (const auto& offset : {u * inner + v * inner, u * outer + v * inner, u * outer + v * outer, u * inner + v * outer})
                if (const auto point = project(offset)) plane.cap.push_back(*point);
            if (plane.cap.size() == 4) frame.handles.push_back(std::move(plane));
        }
    }

    const auto axisHandles = [&](bool scale) {
        const float length = combined && scale ? 0.66f : 1.0f;
        for (int axis = 0; axis < 3; ++axis)
        {
            const float cameraLerp = CameraViewLerp(Vector3::Dot(viewVector, local[axis]));
            if (cameraLerp > kCameraViewThreshold) continue;
            const auto tip = project(local[axis] * length);
            const auto lineEnd = project(local[axis] * (length * 0.9f));
            const auto start = project(local[axis] * (combined && !scale ? 0.72f : 0.0f));
            if (!tip || !lineEnd || !start) continue;
            auto color = colors[axis];
            color.a *= (1.0f - cameraLerp);
            std::vector<Vector2> hullPoints;
            if (scale)
            {
                const float halfSize = length * 0.05f;
                hullPoints.reserve(8u);
                for (const float axisSign : {-1.0f, 1.0f})
                    for (const float uSign : {-1.0f, 1.0f})
                        for (const float vSign : {-1.0f, 1.0f})
                        {
                            const auto point = project(local[axis] * (length + axisSign * halfSize) +
                                local[(axis + 1) % 3] * (uSign * halfSize) +
                                local[(axis + 2) % 3] * (vSign * halfSize));
                            if (point) hullPoints.push_back(*point);
                        }
                if (hullPoints.size() < 4u) continue;
            }
            else
            {
                constexpr size_t coneSegments = 6u;
                const float coneSize = length * 0.2f;
                const float base = length - coneSize * 0.5f;
                const float apex = length + coneSize * 0.7f;
                const float radius = coneSize * 0.4f;
                hullPoints.reserve(coneSegments + 1u);
                const auto tipPoint = project(local[axis] * apex);
                if (!tipPoint) continue;
                hullPoints.push_back(*tipPoint);
                const auto u = local[(axis + 1) % 3], v = local[(axis + 2) % 3];
                for (size_t segment = 0u; segment < coneSegments; ++segment)
                {
                    const float angle = kTau * static_cast<float>(segment) / static_cast<float>(coneSegments);
                    const auto point = project(local[axis] * base +
                        (u * std::cos(angle) + v * std::sin(angle)) * radius);
                    if (point) hullPoints.push_back(*point);
                }
                if (hullPoints.size() < 4u) continue;
            }
            auto cap = ConvexHull(hullPoints);
            if (cap.size() < 3u) continue;
            SceneTransformHandle handle{scale ? Kind::ScaleAxis : Kind::MoveAxis, axis, local[axis], {},
                {*start, scale ? *tip : *lineEnd}, cap, color};
            handle.hitHull = std::move(cap);
            frame.handles.push_back(std::move(handle));
        }
    };
    if (operation == EGizmoOperation::TRANSLATE || combined) axisHandles(false);
    if (operation == EGizmoOperation::SCALE || combined)
    {
        axisHandles(true);
        if (!combined || !freeMove)
        {
            SceneTransformHandle uniform{Kind::ScaleUniform, 0, {}, {}, {}, Square(*center, 5.0f), neutral};
            const float halfSize = 5.0f * size / kHandlePoints;
            std::vector<Vector2> cubePoints;
            cubePoints.reserve(8u);
            for (const float x : {-1.0f, 1.0f})
                for (const float y : {-1.0f, 1.0f})
                    for (const float z : {-1.0f, 1.0f})
                        if (const auto point = Project(view, pivot + (local[0] * x + local[1] * y + local[2] * z) * halfSize))
                            cubePoints.push_back(*point);
            uniform.hitHull = ConvexHull(std::move(cubePoints));
            frame.handles.push_back(std::move(uniform));
        }
    }
    return frame;
}

std::optional<size_t> HitTestSceneHandles(const SceneHandleFrame& frame, Maths::Vector2 pointer)
{
    SceneViewControlRegistry controls;
    controls.Begin(0u);
    for (size_t index = 0; index < frame.handles.size(); ++index)
    {
        const auto& handle = frame.handles[index];
        if (handle.kind == Kind::RotateFree)
        {
            const auto center = Project(frame.view, frame.pivot);
            if (center && Dot(pointer - *center, pointer - *center) < kHandlePoints * kHandlePoints)
                controls.Register(index + 1u, kPickDistance, 0u);
            continue;
        }
        const auto& hitPolygon = handle.hitHull.empty() ? handle.cap : handle.hitHull;
        const bool capHit = InPolygon(hitPolygon, pointer);
        const float capDistance = PolygonDistance(hitPolygon, pointer);
        float strokeDistance = std::numeric_limits<float>::infinity();
        for (size_t i = 1; i < handle.stroke.size(); ++i)
            strokeDistance = std::min(strokeDistance, SegmentDistance(pointer, handle.stroke[i - 1], handle.stroke[i]));
        const float distance = std::min(capDistance, strokeDistance);
        if (distance <= kPickDistance)
            controls.Register(index + 1u, distance, capHit ? 2u : 1u);
    }
    const auto hit = controls.CommitHover();
    return hit ? std::optional<size_t>(*hit - 1u) : std::nullopt;
}

bool ShouldCancelSceneHandleDrag(const bool mouseDown, const bool mouseReleased, const bool releaseQueued, const bool vertexSnapReleaseQueued)
{
    return !mouseDown && !mouseReleased && !releaseQueued && !vertexSnapReleaseQueued;
}

bool ShouldCommitSceneHandleDrag(const bool mouseReleased, const bool releaseQueued, const bool vertexSnapReleaseQueued)
{
    return mouseReleased || releaseQueued || vertexSnapReleaseQueued;
}

SceneHandleDrag BeginSceneHandleDrag(const SceneHandleFrame& frame, size_t index, Maths::Vector2 pointer)
{
    const auto& handle = frame.handles[index];
    Vector2 tangent{};
    float nearest = std::numeric_limits<float>::max();
    for (size_t i = 1; i < handle.stroke.size(); ++i)
    {
        const float distance = SegmentDistance(pointer, handle.stroke[i - 1], handle.stroke[i]);
        if (distance < nearest) { tangent = Unit(handle.stroke[i] - handle.stroke[i - 1]); nearest = distance; }
    }
    if (handle.kind == Kind::ScaleUniform)
        tangent = Unit(Vector2{1.0f, -1.0f});
    SceneHandleDrag drag{frame.view, frame.model, Matrix4::Inverse(frame.view.viewProjection), frame.pivot,
        handle.kind, handle.index, handle.axis, handle.otherAxis, pointer, tangent, {}, frame.size, Operation(handle.kind)};
    if (handle.kind == Kind::RotateAxis || handle.kind == Kind::RotateScreen)
    {
        drag.startWorld = OnPlane(drag, pointer, handle.axis);
    }
    return drag;
}

std::optional<Maths::Matrix4> UpdateSceneHandleDrag(const SceneHandleDrag& drag, Maths::Vector2 pointer, float snap,
                                                    const SceneGrid* grid, const Maths::Vector3* move)
{
    const auto motion = [&](const Vector3& axis, int handleAxis, float distance)
    {
        if (!move && !grid)
            return Snap(distance, snap);
        const float step = move ? (*move)[handleAxis] : snap;
        return (grid ? *grid : SceneGrid{}).SnapMotion(drag.pivot, axis, distance, step, grid != nullptr);
    };
    if (!std::isfinite(pointer.x) || !std::isfinite(pointer.y)) return std::nullopt;
    const auto mouse = pointer - drag.start;
    if (mouse == Vector2{}) return drag.model;
    switch (drag.kind)
    {
    case Kind::MoveAxis:
    case Kind::ScaleAxis:
    {
        const auto start = AxisCoordinate(drag, drag.start), end = AxisCoordinate(drag, pointer);
        if (!start || !end) return std::nullopt;
        const float delta = *end - *start;
        if (drag.kind == Kind::MoveAxis)
            return Matrix4::Translation(drag.axis * motion(drag.axis, drag.index, delta)) * drag.model;
        Vector3 scale{1, 1, 1};
        const float multiplier = 1.0f + Snap(delta / drag.size, snap);
        scale[drag.index] = multiplier;
        return Matrix4::Scale(drag.model, scale);
    }
    case Kind::MovePlane:
    case Kind::MoveScreen:
    {
        const auto normal = Vector3::Cross(drag.axis, drag.otherAxis);
        const auto start = OnPlane(drag, drag.start, normal), end = OnPlane(drag, pointer, normal);
        if (!start || !end) return std::nullopt;
        const auto delta = *end - *start;
        const int first = drag.kind == Kind::MoveScreen ? 0 : (drag.index + 1) % 3;
        return Matrix4::Translation(drag.axis * motion(drag.axis, first, Vector3::Dot(delta, drag.axis)) + drag.otherAxis * motion(drag.otherAxis, (first + 1) % 3, Vector3::Dot(delta, drag.otherAxis))) * drag.model;
    }
    case Kind::ScaleUniform:
    {
        const float factor = 1.0f + Snap(Dot(mouse, drag.tangent) / kHandlePoints, snap);
        return Matrix4::Scale(drag.model, Vector3{factor, factor, factor});
    }
    case Kind::RotateAxis:
    case Kind::RotateScreen:
    case Kind::RotateFree:
    {
        auto axis = drag.axis;
        float angle;
        if (drag.kind == Kind::RotateFree)
        {
            axis = Vector3::Normalize(drag.axis * mouse.y - drag.otherAxis * mouse.x);
            angle = std::hypot(mouse.x, mouse.y) / kHandlePoints;
        }
        else
        {
            // An edge-on ring has no stable ray-plane intersection.
            angle = RingAngle(drag, pointer, axis).value_or(Dot(mouse, drag.tangent) / kHandlePoints);
        }
        if (snap > 0)
            angle = DegreesToRadians(Snap(angle * (360.0f / kTau), snap));
        return Matrix4::Translation(drag.pivot) * Matrix4::Rotation(AngleAxis(axis, angle)) *
            Matrix4::Translation(-drag.pivot) * drag.model;
    }
    }
    return std::nullopt;
}

Maths::Matrix4 SnapSceneHandleToVertex(const SceneHandleDrag& drag, Maths::Vector3 target)
{
    auto delta = target - drag.pivot;
    switch (drag.kind)
    {
    case Kind::MoveAxis:
        delta = drag.axis * Vector3::Dot(delta, drag.axis);
        break;
    case Kind::MovePlane:
        delta = drag.axis * Vector3::Dot(delta, drag.axis) + drag.otherAxis * Vector3::Dot(delta, drag.otherAxis);
        break;
    default: break;
    }
    return Matrix4::Translation(delta) * drag.model;
}

void DrawSceneHandles(UI::Shape& shape, const SceneHandleFrame& frame, std::optional<size_t> hovered, const SceneHandleDrag* active)
{
    for (size_t index = 0; index < frame.handles.size(); ++index)
    {
        const auto& handle = frame.handles[index];
        const bool highlighted = active ? handle.kind == active->kind && handle.index == active->index : hovered == index;
        if (handle.kind == Kind::RotateFree) continue;
        auto color = highlighted ? Color{1, 0.83f, 0.22f, 1} : handle.color;
        if (active && !highlighted) color.a *= 0.35f;
        const auto cap = highlighted ? ScalePolygon(handle.cap, 1.05f) : handle.cap;
        shape.AddShapePolyline(handle.stroke, highlighted ? 3.0f : 2.0f, color);
        if (handle.kind == Kind::MovePlane)
        {
            auto fill = color;
            fill.a *= 0.36f;
            shape.AddShapePolygon(cap, fill);
            auto outline = cap;
            outline.push_back(outline.front());
            shape.AddShapePolyline(outline, 1.3f, color);
        }
        else shape.AddShapePolygon(cap, color);
    }
}
}
