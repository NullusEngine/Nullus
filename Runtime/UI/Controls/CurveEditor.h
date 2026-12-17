#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Controls/CurveControl.h"
#include "UI/Core/UIElement.h"

#include "Controls/CurveEditor.generated.h"

#include <cstdint>
#include <functional>

namespace NLS::UI
{
    // What a curve editor is told to show and allow. `curve` is the working copy the host owns;
    // every edit is reported back through OnCurveChanged rather than writing into a document.
    struct CurveEditorOptions
    {
        CurveData curve;
        // The channel the graph draws and edits. Curves carry up to four; an editor shows one at
        // a time, as every other curve surface in the editor does.
        int32_t channel = 0;
        // Whether keys can be dragged and added. A field preview sets this false and is a picture.
        bool interactive = true;
        bool showGrid = true;
        // Keys and tangent handles. A preview hides them so it reads as the curve alone.
        bool showKeys = true;
        // Frame the curve's own range. Turned off once the user zooms or pans, so a host that
        // re-synchronizes every frame does not keep resetting the view under the pointer.
        bool fitToCurve = true;
        // An explicit viewport to open with, used when `viewportSpecified` is set.
        CurveViewport viewport{};
        bool viewportSpecified = false;
        // One-shot: fit on the next Synchronize regardless of the user's current view. A host
        // opening a different asset in the same editor asks for this instead of keeping the
        // previous asset's framing.
        bool resetViewport = false;
        // Snap steps in curve units; zero disables snapping on that axis.
        float snapTime = 0.0f;
        float snapValue = 0.0f;
        // A tangent drag sets both handles to the same slope until the user breaks them apart.
        // There is deliberately no per-key broken state yet: linked is the only mode the editor
        // offers, which matches how most authored curves are shaped.
        bool linkTangents = true;
        ControlOptions control{};
    };

    // An interactive animation-curve graph: the curve, its keys and the selected key's tangent
    // handles. Dragging a key moves it (clamped by its neighbours), dragging a handle sets the
    // tangent slope, a double-click adds a key on the curve, Alt-click removes one, and the wheel
    // zooms about the viewport centre. The same element at a small size with interaction off is
    // what a curve field's preview shows, so the preview and the editor can never disagree about
    // what the curve looks like.
    CLASS(NLS_UI_API CurveEditor final, ElementType("CurveEditor")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new CurveEditor(std::move(name), nodeGuid);
        }

        explicit CurveEditor(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~CurveEditor() override = default;

        CurveEditor(const CurveEditor&) = delete;
        CurveEditor& operator=(const CurveEditor&) = delete;

        void Synchronize(const CurveEditorOptions& options);
        [[nodiscard]] const CurveEditorOptions& GetOptions() const { return m_options; }
        [[nodiscard]] const CurveData& GetCurve() const { return m_options.curve; }
        [[nodiscard]] const CurveViewport& GetViewport() const { return m_viewport; }
        [[nodiscard]] int32_t GetSelectedKey() const { return m_state.selected.empty() ? -1 : static_cast<int32_t>(m_state.selected.front()); }

        // Sets the selection without reporting it, for a host syncing a selection it already owns.
        void SetSelectedKey(int32_t index);

        // Reports every edit (drag move, tangent, add, remove) with the curve after the edit, so a
        // host can commit continuously the way a colour channel does.
        std::function<void(const CurveData& curve)> OnCurveChanged;
        std::function<void(int32_t keyIndex)> OnSelectionChanged;

    protected:
        void OnPaint(UiPaintContext& context) const override;
        [[nodiscard]] bool PaintsBackground() const override { return false; }
        [[nodiscard]] Maths::Vector2 MeasureContent(Maths::Vector2 availableContentSize) const override;
        void OnDefaultAction(UIEvent& event) override;
        bool HandleWheel(double delta) override;

    private:
        void FitViewport();
        [[nodiscard]] int32_t HitKey(Maths::Vector2 localPoint) const;
        // 0 = none, 1 = in handle, 2 = out handle of the selected key.
        [[nodiscard]] int32_t HitTangentHandle(Maths::Vector2 localPoint) const;
        [[nodiscard]] Maths::Vector2 KeyPoint(int32_t index) const;
        [[nodiscard]] Maths::Vector2 TangentHandlePoint(int32_t index, int32_t which) const;
        void SelectKey(int32_t index);
        void NotifyCurveChanged();

        CurveEditorOptions m_options{};
        CurveViewport m_viewport{};
        bool m_hasUserViewport = false;
        CurveState m_state{};

        bool m_draggingKey = false;
        // 0 = none, 1 = in tangent, 2 = out tangent.
        int32_t m_draggingTangent = 0;
        bool m_panning = false;
        // Box selection in progress (left-drag on empty space; Alt+drag pans instead).
        bool m_boxSelecting = false;
        Maths::Vector2 m_boxAnchor{};
        Maths::Vector2 m_boxCurrent{};
        double m_dragStartTime = 0.0;
        float m_dragStartValue = 0.0f;
        double m_keyStartTime = 0.0;
        float m_keyStartValue = 0.0f;
        Maths::Vector2 m_lastPoint{};
    };
}
