#pragma once

#include "UI/UIDef.h"
#include "UI/Accessibility/UIAccessibilityTree.h"

namespace NLS::UI
{
    class UIElement;

    // Owns the accessibility snapshot and only rebuilds it when the tree or focus changed. A platform bridge reads the
    // tree on its own schedule; the updater is the boundary between the live UI tree and that snapshot.
    class NLS_UI_API VisualTreeAccessibilityUpdater final
    {
    public:
        void MarkDirty();
        bool Update(UIElement& root);
        void Clear();

        void SetFocused(UIElement* focused) { m_focused = focused; MarkDirty(); }
        [[nodiscard]] UIElement* GetFocused() const { return m_focused; }

        [[nodiscard]] const UIAccessibilityTree& GetTree() const { return m_tree; }
        [[nodiscard]] uint32_t GetVersion() const { return m_version; }
        [[nodiscard]] bool IsDirty() const { return m_dirty; }

    private:
        UIAccessibilityTree m_tree;
        UIElement* m_focused = nullptr;
        uint32_t m_version = 0u;
        bool m_dirty = true;
    };
}
