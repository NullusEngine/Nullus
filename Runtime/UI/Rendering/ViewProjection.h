#pragma once

#include "Math/Matrix4.h"
#include "Math/Vector2.h"
#include "Math/Vector3.h"
#include "UI/UIDef.h"

#include <optional>

namespace NLS::UI
{
// The mapping from a 3D viewport's space onto the UI surface.
//
// This is what a scene view's transform handles need and what NLS_UI cannot get from the renderer: the framework
// deliberately does not link NLS_Render, so the view and projection matrices arrive from the host that owns the
// camera. The host hands them over; everything after that -- projection, the perspective divide, the depth test that
// decides whether something is in front of the near plane -- happens here, against NLS_Math only.
//
// Why this belongs in the UI rather than in the scene view. A gizmo is a UI affordance: it is hit-tested against the
// pointer, it is drawn through the UI's snapshot, and it has to agree with the UI about where the pointer is. Putting
// the projection in the panel would make every 3D-over-UI surface -- a scene view, a viewport thumbnail, a
// material preview -- carry its own copy, and the copies would disagree about the near plane.
//
// Not a camera. It does not own a position, an orientation or a field of view; it owns a matrix the host already
// composed, which is what lets a host with its own camera type use this without converting anything.
struct NLS_UI_API ViewProjection
{
    // The matrix that takes a world-space point to clip space, including the perspective divide when applied. The host
    // supplies it already composed: this type does not multiply a view by a projection because it does not know which
    // convention that host uses for depth range or handedness.
    NLS::Maths::Matrix4 matrix{};

    // The surface the projection lands on, in pixels. A viewport that resized has to be re-stated, or a handle drawn
    // from a stale size lands somewhere the user is not pointing.
    NLS::Maths::Vector2 surfaceSize{ 0.0f, 0.0f };

    // Points closer than this in clip space are behind the near plane and are not drawn. A handle that projects to a
    // point behind the camera has no screen position -- dividing by its w would put it at the opposite side of the
    // screen -- so refusing it here is what stops the mirrored geometry that a naive divide produces.
    float nearClipW = 1e-4f;

    // Where a world point lands on the surface, or nothing when it is behind the near plane.
    //
    // Returns nothing rather than a point because there is no correct screen position for something behind the
    // camera, and callers that need one -- a line that crosses the near plane -- have to clip the segment rather than
    // place its endpoint.
    [[nodiscard]] std::optional<NLS::Maths::Vector2> Project(const NLS::Maths::Vector3& world) const;

    // Which way a world point is relative to the near plane: negative behind, positive in front. For a caller
    // deciding where to clip a segment that crosses it.
    [[nodiscard]] float GetClipW(const NLS::Maths::Vector3& world) const;

    // Whether the projection can be used at all: a matrix and a non-degenerate surface.
    [[nodiscard]] bool IsValid() const;
};

// Where a projected point lands on the surface, clamped into it.
//
// A gizmo handle partly outside the viewport still belongs to the viewport it is attached to: clamping is what lets a
// caller draw it against the edge instead of at a coordinate the host would clip away anyway. The distinction
// matters for hit testing -- an unclamped position outside the surface would accept a click the user never made.
[[nodiscard]] NLS_UI_API NLS::Maths::Vector2 ClampToSurface(
    const NLS::Maths::Vector2 surfacePoint,
    const NLS::Maths::Vector2 surfaceSize);

// How many screen pixels one world unit spans near a given world point.
//
// What a gizmo needs in order to keep its handles a constant size on screen: a handle drawn a fixed distance in
// world units shrinks as the camera moves away, and one drawn a fixed distance in pixels has to know the ratio to
// place its arms in world space. Returns zero for a degenerate or behind-the-near-plane point, which callers treat
// as "do not draw".
[[nodiscard]] NLS_UI_API float WorldUnitsToPixels(
    const ViewProjection& projection,
    const NLS::Maths::Vector3& worldAt,
    const NLS::Maths::Vector3& worldOffset);

} // namespace NLS::UI
