#pragma once

#include "UI/Core/UIElement.h"
#include "UI/UIDef.h"
#include "Reflection/Macros.h"

#include "Math/Rect.h"

#include <string>
#include <utility>

#include "Controls/Mask.generated.h"

namespace NLS::UI
{
    // How the stencil shape is formed: Mask offers the border-radius SDF shape or a
    // texture whose alpha cuts the stencil. Nullus paints the SDF form as a stencil shape and
    // the image form as a textured stencil write the renderer discards by texel alpha.
    ENUM(NLS_UI_API EMaskType)
    {
        Sdf,
        ImageAlpha
    };
    // A stencil mask.
    //
    // The element opens a stencil mask scope before its children paint and closes it after them. The mask shape is the
    // element's own surface rectangle, rounded by the current style's corner radii. The element emits a stencil clear
    // (once per top-level stencil scope) and a shape draw; the renderer's mask pipelines disable colour writes for
    // both, so they only populate the stencil buffer.
    //
    // `showMaskGraphic` controls whether the element's own background is painted inside the stencil shape. It does
    // not affect the mask outline or the children.
    CLASS(NLS_UI_API Mask final) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new Mask(std::move(name), nodeGuid);
        }

        explicit Mask(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~Mask() override = default;

        Mask(const Mask&) = delete;
        Mask& operator=(const Mask&) = delete;

        void SetShowMaskGraphic(bool show);
        [[nodiscard]] bool GetShowMaskGraphic() const { return m_showMaskGraphic; }

        void SetInverted(bool inverted);
        [[nodiscard]] bool IsInverted() const { return m_inverted; }

        void SetMaskType(EMaskType type);
        [[nodiscard]] EMaskType GetMaskType() const { return m_maskType; }

        // The image-alpha template texture. Generation 0 is normalised to the registration the
        // renderer substitutes for unversioned ids, matching Image's texture handling.
        void SetMaskImage(uint64_t textureId, uint32_t generation);
        void SetMaskImageTextureId(uint64_t textureId);
        [[nodiscard]] uint64_t GetMaskImageTextureId() const { return m_maskImageTextureId; }
        [[nodiscard]] uint32_t GetMaskImageGeneration() const { return m_maskImageGeneration; }

    protected:
        [[nodiscard]] bool PaintsBackground() const override;
        [[nodiscard]] bool ClipsChildren() const override { return true; }
        uint32_t OnPaintChildrenBegin(UiPaintContext& context, const NLS::Maths::Rect& surfaceRect) const override;
        void OnPaintChildrenEnd(UiPaintContext& context, const NLS::Maths::Rect& surfaceRect,
            uint32_t token) const override;

    private:
        PROPERTY(DisplayName("Show Mask Graphic"), Getter(GetShowMaskGraphic), Setter(SetShowMaskGraphic))
        bool m_showMaskGraphic = false;

        PROPERTY(DisplayName("Inverted"), Getter(IsInverted), Setter(SetInverted))
        bool m_inverted = false;

        PROPERTY(DisplayName("Mask Type"), Getter(GetMaskType), Setter(SetMaskType))
        EMaskType m_maskType = EMaskType::Sdf;

        PROPERTY(DisplayName("Mask Image"), Getter(GetMaskImageTextureId), Setter(SetMaskImageTextureId))
        uint64_t m_maskImageTextureId = 0u;
        uint32_t m_maskImageGeneration = 0u;
    };
}
