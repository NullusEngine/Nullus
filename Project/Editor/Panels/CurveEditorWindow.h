#pragma once

#include "UI/Controls/CurveControl.h"
#include "UI/Panels/Panel.h"

#include <cstdint>
#include <functional>
#include <string>

namespace NLS::Editor
{
    // The animation-curve editor window: a CurveEditor canvas with preset and wrap controls in
    // the toolbar and the selected key's numeric fields below. It edits a working CurveData and
    // reports every change through the callback OpenCurve installed, so the owner of the curve
    // (the Inspector's property commit) stays the only writer of the underlying value.
    class CurveEditorWindow final : public UI::Panel
    {
    public:
        /**
         * @brief Creates the curve editor window.
         * @param title Visible tab title.
         * @param opened Initial visibility.
         */
        CurveEditorWindow(const std::string& title, bool opened);
        ~CurveEditorWindow() override = default;

        /**
         * @brief Binds the window to a curve and resets keyboard selection and view framing.
         * @param title Session title shown by the host (usually the property path).
         * @param curve The curve to edit.
         * @param onChanged Called with the whole curve after every edit.
         */
        void OpenCurve(std::string title, UI::CurveData curve,
            std::function<void(const UI::CurveData& curve)> onChanged);

        [[nodiscard]] const UI::CurveData& GetCurve() const { return m_curve; }
        [[nodiscard]] const std::string& GetSessionTitle() const { return m_title; }

        std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

    private:
        void NotifyChanged();
        void ApplyPreset(int32_t index);
        void AddKeyAtMidpoint();
        void RemoveSelectedKey();

        std::string m_title;
        bool m_bound = false;
        UI::CurveData m_curve;
        std::function<void(const UI::CurveData& curve)> m_onChanged;
        int32_t m_selectedKey = -1;
        bool m_snap = false;
        bool m_resetViewport = false;
    };
}
