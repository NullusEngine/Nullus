#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Controls/CurveControl.h"
#include "UI/Core/UIElement.h"

#include "Controls/CurveField.generated.h"

#include <functional>

namespace NLS::UI
{
    class CurveEditor;

    // What a curve field is told to show: the curve to preview and the usual control state. The
    // single-channel curve a property carries is what the preview draws.
    struct CurveFieldOptions
    {
        CurveData curve;
        bool mixed = false;
        ControlOptions control{};
    };

    // A curve preview that opens the curve editor: the field itself only paints (through a
    // non-interactive CurveEditor child, so preview and editor always agree) and reports the
    // click. Editing happens in the editor window the host opens from OnOpenEditor, because the
    // window is where the key inspector and presets live -- a field-sized editor could not hold
    // them, and a second editing surface would drift from the first.
    CLASS(NLS_UI_API CurveField final, ElementType("CurveField")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new CurveField(std::move(name), nodeGuid);
        }

        explicit CurveField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~CurveField() override = default;

        CurveField(const CurveField&) = delete;
        CurveField& operator=(const CurveField&) = delete;

        void Synchronize(const CurveFieldOptions& options);
        [[nodiscard]] const CurveFieldOptions& GetOptions() const { return m_options; }

        // The preview was activated. The host opens its curve editor bound to the property.
        std::function<void()> OnOpenEditor;

    private:
        void ResolvePreview();
        void RebuildPreview();

        CurveFieldOptions m_options{};
        CurveEditor* m_preview = nullptr;
    };
}
