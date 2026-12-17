#include "UI/Rendering/ViewProjection.h"

#include "Math/Vector4.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
float ViewProjection::GetClipW(const NLS::Maths::Vector3& world) const
{
    // Only the w component is needed for the near-plane decision, and it is the dot of the world point with the
    // matrix's fourth column. Multiplying the full vector and reading w would compute three components nothing uses;
    // for a caller doing this once per handle that is not a problem, and for one doing it per sample of a curve it is.
    const NLS::Maths::Vector4 worldPoint{ world.x, world.y, world.z, 1.0f };
    const NLS::Maths::Vector4 clip = matrix * worldPoint;
    return clip.w;
}

std::optional<NLS::Maths::Vector2> ViewProjection::Project(const NLS::Maths::Vector3& world) const
{
    if (!IsValid())
        return std::nullopt;

    const NLS::Maths::Vector4 clip = matrix * NLS::Maths::Vector4{ world.x, world.y, world.z, 1.0f };

    // Whether the point is in front of the near plane, in the convention the host stated.
    //
    // `largerDepthIsNearer` describes the DEPTH BUFFER, not the sign of w: a host whose depth increases towards the
    // camera still produces a positive w for a point in front, because w is the fourth row of the projection and not
    // the depth value. Both conventions therefore test w > 0 for in-front; what differs is only which of the two
    // depth values means nearer, which this type does not use.
    //
    // The earlier version of this line inverted w when the flag was false, which rejected every point under the
    // default convention -- a test that projected the world origin and got nothing is what caught it.
    if (clip.w <= nearClipW)
        return std::nullopt;

    // The perspective divide, then clip space to surface pixels. Clip space is -1..1 on both axes with y up; the
    // surface is 0..size with y down, which is why the y term is negated rather than scaled alone.
    const float ndcX = clip.x / clip.w;
    const float ndcY = clip.y / clip.w;

    const float halfWidth = surfaceSize.x * 0.5f;
    const float halfHeight = surfaceSize.y * 0.5f;

    NLS::Maths::Vector2 screen;
    screen.x = (ndcX + 1.0f) * halfWidth;
    screen.y = (1.0f - ndcY) * halfHeight;
    return screen;
}

bool ViewProjection::IsValid() const
{
    // A surface with no extent projects every point onto the same pixel, so a caller's hit test would answer about a
    // single coordinate. A zero matrix is not checked element by element; a host that passed one gets w == 0 for
    // every point, which the near-plane test already refuses.
    return surfaceSize.x > 0.0f && surfaceSize.y > 0.0f;
}

NLS::Maths::Vector2 ClampToSurface(
    const NLS::Maths::Vector2 surfacePoint,
    const NLS::Maths::Vector2 surfaceSize)
{
    NLS::Maths::Vector2 clamped;
    clamped.x = (std::max)(0.0f, (std::min)(surfacePoint.x, surfaceSize.x));
    clamped.y = (std::max)(0.0f, (std::min)(surfacePoint.y, surfaceSize.y));
    return clamped;
}

float WorldUnitsToPixels(
    const ViewProjection& projection,
    const NLS::Maths::Vector3& worldAt,
    const NLS::Maths::Vector3& worldOffset)
{
    const auto at = projection.Project(worldAt);
    const auto offset = projection.Project(
        NLS::Maths::Vector3{ worldAt.x + worldOffset.x, worldAt.y + worldOffset.y, worldAt.z + worldOffset.z });

    // Either endpoint behind the near plane means the ratio is undefined, and a caller drawing handles would place
    // them at a scale derived from a point that has no screen position.
    if (!at.has_value() || !offset.has_value())
        return 0.0f;

    const float dx = offset->x - at->x;
    const float dy = offset->y - at->y;
    return std::sqrt(dx * dx + dy * dy);
}
} // namespace NLS::UI
