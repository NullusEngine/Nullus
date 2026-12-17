#pragma once

#include "UI/Controls/Image.h"
#include "UI/Core/UIElement.h"
#include "UI/Rendering/UIVectorPath.h"
#include "UI/UIDef.h"
#include "Reflection/Macros.h"

#include <Math/Color.h>
#include <Math/Vector2.h>

#include <string>
#include <utility>

#include "Controls/VectorImage.generated.h"

namespace NLS::UI
{
    // A retained element that paints a Painter2D path.
    //
    // Path points are authored in a local view box. The view box is mapped onto the element's layout rect when the
    // path is painted, so the same icon can be authored once and drawn at any cell size. The element's own transform,
    // clip and opacity are applied by the normal paint traversal around OnPaint.
    //
    // The path, fill and stroke are stored in the scalar/string form NXML can carry: `path` is the absolute SVG-subset
    // command string, and the colours are `#RRGGBB[AA]` or `r,g,b[,a]` text. The C++ setters keep both forms in sync.
    CLASS(NLS_UI_API VectorImage final) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new VectorImage(std::move(name), nodeGuid);
        }

        explicit VectorImage(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~VectorImage() override = default;

        VectorImage(const VectorImage&) = delete;
        VectorImage& operator=(const VectorImage&) = delete;

        void SetPath(UIVectorPath path);
        [[nodiscard]] const UIVectorPath& GetPath() const { return m_path; }

        // Serialized absolute SVG-subset path. Setting it reparses the geometry; an invalid string clears the path.
        void SetPathData(std::string pathData);
        [[nodiscard]] const std::string& GetPathData() const { return m_pathData; }

        void SetFillColor(const NLS::Maths::Color color);
        [[nodiscard]] NLS::Maths::Color GetFillColor() const { return m_fill; }
        void SetFillColorText(std::string text);
        [[nodiscard]] const std::string& GetFillColorText() const { return m_fillColorText; }

        void SetStroke(const NLS::Maths::Color color, float width);
        [[nodiscard]] NLS::Maths::Color GetStrokeColor() const { return m_stroke; }
        void SetStrokeColorText(std::string text);
        [[nodiscard]] const std::string& GetStrokeColorText() const { return m_strokeColorText; }

        void SetStrokeWidth(float width);
        [[nodiscard]] float GetStrokeWidth() const { return m_strokeWidth; }

        void SetFillRule(UIVectorFillRule rule) { m_fillRule = rule; }
        [[nodiscard]] UIVectorFillRule GetFillRule() const { return m_fillRule; }

        // The authored coordinate extent. A zero axis means "do not scale that axis".
        void SetViewBox(const NLS::Maths::Vector2 viewBox);
        [[nodiscard]] NLS::Maths::Vector2 GetViewBox() const { return { m_viewBoxWidth, m_viewBoxHeight }; }
        void SetViewBoxWidth(float width);
        [[nodiscard]] float GetViewBoxWidth() const { return m_viewBoxWidth; }
        void SetViewBoxHeight(float height);
        [[nodiscard]] float GetViewBoxHeight() const { return m_viewBoxHeight; }

        // Curve flattening tolerance in view-box units.
        void SetTolerance(float tolerance);
        [[nodiscard]] float GetTolerance() const { return m_tolerance; }

        // How the view box maps into the element rect. Image defaults to ScaleToFit
        // (uniform scale, centred, aspect preserved), and a vector image there follows the same
        // scale mode: Stretch distorts per-axis, Contain letterboxes, Cover fills and crops.
        void SetScaleMode(EImageFit mode);
        [[nodiscard]] EImageFit GetScaleMode() const { return m_scaleMode; }

    protected:
        [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;
        void OnPaint(UiPaintContext& context) const override;

    private:
        PROPERTY(DisplayName("Path"), Getter(GetPathData), Setter(SetPathData))
        std::string m_pathData;

        PROPERTY(DisplayName("Fill Color"), Getter(GetFillColorText), Setter(SetFillColorText))
        std::string m_fillColorText { "#FFFFFFFF" };

        PROPERTY(DisplayName("Stroke Color"), Getter(GetStrokeColorText), Setter(SetStrokeColorText))
        std::string m_strokeColorText { "#00000000" };

        PROPERTY(DisplayName("Stroke Width"), Getter(GetStrokeWidth), Setter(SetStrokeWidth))
        float m_strokeWidth = 0.0f;

        PROPERTY(DisplayName("Fill Rule"), Getter(GetFillRule), Setter(SetFillRule))
        UIVectorFillRule m_fillRule = UIVectorFillRule::NonZero;

        PROPERTY(DisplayName("View Box Width"), Getter(GetViewBoxWidth), Setter(SetViewBoxWidth))
        float m_viewBoxWidth = 0.0f;

        PROPERTY(DisplayName("View Box Height"), Getter(GetViewBoxHeight), Setter(SetViewBoxHeight))
        float m_viewBoxHeight = 0.0f;

        PROPERTY(DisplayName("Tolerance"), Getter(GetTolerance), Setter(SetTolerance))
        float m_tolerance = 0.25f;

        PROPERTY(DisplayName("Scale Mode"), Getter(GetScaleMode), Setter(SetScaleMode))
        EImageFit m_scaleMode = EImageFit::Contain;

        UIVectorPath m_path;
        NLS::Maths::Color m_fill { 1.0f, 1.0f, 1.0f, 1.0f };
        NLS::Maths::Color m_stroke { 0.0f, 0.0f, 0.0f, 0.0f };
    };
}
