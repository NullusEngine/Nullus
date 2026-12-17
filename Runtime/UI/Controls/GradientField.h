#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Controls/GradientControl.h"
#include "UI/Core/UIElement.h"

#include "Controls/GradientField.generated.h"

#include <functional>

namespace NLS::UI
{
    // What a gradient field is told to show. `linearColorSpace` converts the evaluated stops to
    // display gamma the way the colour picker does, so a linear-space gradient previews with the
    // same brightness it will be picked at.
    struct GradientFieldOptions
    {
        GradientData gradient;
        bool mixed = false;
        bool linearColorSpace = false;
        ControlOptions control{};
    };

    // A gradient preview bar that opens the gradient editor on activation. The bar is painted
    // from the same EvaluateGradient answer the editor previews with, sampled densely enough to
    // read as continuous, for the same reason the colour field's swatch is not a flat colour.
    CLASS(NLS_UI_API GradientField final, ElementType("GradientField")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new GradientField(std::move(name), nodeGuid);
        }

        explicit GradientField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~GradientField() override = default;

        GradientField(const GradientField&) = delete;
        GradientField& operator=(const GradientField&) = delete;

        void Synchronize(const GradientFieldOptions& options);
        [[nodiscard]] const GradientFieldOptions& GetOptions() const { return m_options; }

        // The preview was activated at `anchor` (surface coordinates). The host opens its
        // gradient editor bound to the property, anchored there the way a popup is.
        std::function<void(Maths::Vector2 anchor)> OnOpenEditor;

    protected:
        void OnPaint(UiPaintContext& context) const override;
        [[nodiscard]] Maths::Vector2 MeasureContent(Maths::Vector2 availableContentSize) const override;
        void OnDefaultAction(UIEvent& event) override;

    private:
        GradientFieldOptions m_options{};
    };
}
