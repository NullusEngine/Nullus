#pragma once

#include "UI/UIDef.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "Reflection/Macros.h"

#include <Math/Color.h>
#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <cstdint>
#include <string_view>
#include <vector>

#include "Rendering/UIVectorPath.generated.h"

namespace NLS::UI
{
    enum class UIVectorPathCommand : uint8_t
    {
        MoveTo,
        LineTo,
        QuadraticTo,
        CubicTo,
        Close
    };

    // One path command. `p0` is the destination for MoveTo/LineTo, the control point for QuadraticTo, the first
    // control point for CubicTo; `p1`/`p2` are unused unless the command names them.
    struct UIVectorPathSegment
    {
        UIVectorPathCommand command = UIVectorPathCommand::MoveTo;
        NLS::Maths::Vector2 p0 {};
        NLS::Maths::Vector2 p1 {};
        NLS::Maths::Vector2 p2 {};
    };

    // A painter-style path. It records commands and does not tessellate until Painter2D renders it, which keeps the
    // authored shape and the draw geometry separate in the same way a vector-image asset does.
    class NLS_UI_API UIVectorPath final
    {
    public:
        void Clear();
        void MoveTo(const NLS::Maths::Vector2 point);
        void LineTo(const NLS::Maths::Vector2 point);
        void QuadraticTo(const NLS::Maths::Vector2 control, const NLS::Maths::Vector2 end);
        void CubicTo(const NLS::Maths::Vector2 control1, const NLS::Maths::Vector2 control2,
            const NLS::Maths::Vector2 end);
        void Close();
        // Convenience for the common card/icon frame.
        void AddRectangle(const NLS::Maths::Rect& rect);

        [[nodiscard]] bool IsEmpty() const { return m_segments.empty(); }
        [[nodiscard]] const std::vector<UIVectorPathSegment>& GetSegments() const { return m_segments; }

    private:
        std::vector<UIVectorPathSegment> m_segments;
    };

    // Non-zero and even-odd are both recorded. The current tessellator fills each contour independently, so the rule
    // decides the winding used for a contour but does not yet bridge holes between contours.
    ENUM(NLS_UI_API UIVectorFillRule)
    {
        NonZero,
        EvenOdd
    };

    // Serializes the path as an absolute SVG-subset command string: `M x y`, `L x y`, `Q cx cy x y`,
    // `C c1x c1y c2x c2y x y`, `Z`. This is the form NXML attributes and VectorImage documents carry.
    NLS_UI_API std::string WriteVectorPathData(const UIVectorPath& path);

    // Parses the SVG path subset used by authored vector shapes: `M`/`L`/`H`/`V`/`Q`/`T`/`C`/`S`/`A`/`Z`,
    // absolute or relative, with implicit repeated coordinate sets (a pair after M continues as L, as in SVG).
    // Arcs are converted to cubic Beziers; the writer emits the canonical absolute M/L/Q/C/Z form.
    NLS_UI_API bool ParseVectorPathData(std::string_view text, UIVectorPath& path);

    struct UIVectorPaintOptions
    {
        NLS::Maths::Color fill { 0.0f, 0.0f, 0.0f, 0.0f };
        NLS::Maths::Color stroke { 0.0f, 0.0f, 0.0f, 0.0f };
        float strokeWidth = 0.0f;
        UIVectorFillRule fillRule = UIVectorFillRule::NonZero;
        // Local-to-surface mapping applied when the tessellated points are emitted.
        NLS::Maths::Vector2 offset { 0.0f, 0.0f };
        NLS::Maths::Vector2 scale { 1.0f, 1.0f };
        // Curve flattening tolerance in local units. Smaller values emit more segments.
        float tolerance = 0.25f;
        uint32_t clipIndex = UIClipIndexNone;
        uint64_t sortKey = 0u;
        // Multiplied into both fill and stroke alpha.
        float opacity = 1.0f;
    };

    class NLS_UI_API Painter2D final
    {
    public:
        // Tessellates the path into the snapshot's triangle stream. Returns the number of triangles emitted.
        //
        // Fill uses ear clipping per closed contour. Stroke is a round-joined, round-capped band built from one quad
        // per segment plus a small disc at each join/cap. An empty path, zero-size fill and zero-width stroke emit
        // nothing.
        static uint32_t Render(UIDrawSnapshot& snapshot, const UIVectorPath& path,
            const UIVectorPaintOptions& options);
    };
}
