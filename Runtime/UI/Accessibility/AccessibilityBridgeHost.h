#pragma once

#include "UI/UIDef.h"
#include "UI/Accessibility/VisualTreeAccessibilityUpdater.h"

namespace NLS::UI
{
    class UIElement;

    // Platform-facing accessibility sink. A host implements this over its native accessibility API; the bridge host owns
    // the snapshot and calls the sink only when something actually changed.
    class NLS_UI_API IAccessibilityBridge
    {
    public:
        virtual ~IAccessibilityBridge() = default;
        virtual void OnTreeUpdated(const UIAccessibilityTree& tree) = 0;
        virtual void OnFocusChanged(UIElement* focused) = 0;
    };

    class NLS_UI_API AccessibilityBridgeHost final
    {
    public:
        void SetBridge(IAccessibilityBridge* bridge) { m_bridge = bridge; }
        [[nodiscard]] IAccessibilityBridge* GetBridge() const { return m_bridge; }

        // Updates focus and the snapshot, then forwards only the parts that changed. Returns true when the tree was
        // rebuilt.
        bool Sync(UIElement& root, UIElement* focused);

        [[nodiscard]] const VisualTreeAccessibilityUpdater& GetUpdater() const { return m_updater; }
        [[nodiscard]] VisualTreeAccessibilityUpdater& GetUpdater() { return m_updater; }

    private:
        VisualTreeAccessibilityUpdater m_updater;
        IAccessibilityBridge* m_bridge = nullptr;
        UIElement* m_lastFocused = nullptr;
    };
}
