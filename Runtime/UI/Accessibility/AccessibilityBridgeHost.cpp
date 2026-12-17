#include "UI/Accessibility/AccessibilityBridgeHost.h"

namespace NLS::UI
{
bool AccessibilityBridgeHost::Sync(UIElement& root, UIElement* focused)
{
    const bool focusChanged = focused != m_lastFocused;
    if (focusChanged)
    {
        m_updater.SetFocused(focused);
        m_lastFocused = focused;
        if (m_bridge)
            m_bridge->OnFocusChanged(focused);
    }

    const bool rebuilt = m_updater.Update(root);
    if (rebuilt && m_bridge)
        m_bridge->OnTreeUpdated(m_updater.GetTree());
    return rebuilt;
}
}
