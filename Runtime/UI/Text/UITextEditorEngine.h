#pragma once

#include "UI/Text/UITextEditor.h"

#include <functional>

namespace NLS::UI
{
    // The field-facing engine: it adds the focus and index notifications a control needs, while the buffer/caret logic
    // remains the shared UITextEditor implementation.
    class NLS_UI_API UITextEditorEngine final : public UITextEditor
    {
    public:
        using FocusChanged = std::function<void()>;
        using IndexChanged = std::function<void()>;

        UITextEditorEngine() = default;
        UITextEditorEngine(FocusChanged focusChanged, IndexChanged indexChanged);

        void SetCallbacks(FocusChanged focusChanged, IndexChanged indexChanged);
        void SetHasFocus(bool hasFocus);
        [[nodiscard]] bool HasFocus() const { return m_hasFocus; }

        [[nodiscard]] uint32_t GetCursorIndex() const { return GetCaret(); }
        [[nodiscard]] uint32_t GetSelectIndex() const { return GetSelectionAnchor(); }

    protected:
        void OnCursorIndexChange() override;
        void OnSelectIndexChange() override;

    private:
        FocusChanged m_focusChanged;
        IndexChanged m_indexChanged;
        bool m_hasFocus = false;
    };
}
