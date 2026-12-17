#include "UI/Accessibility/VisualTreeAccessibilityUpdater.h"

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
void VisualTreeAccessibilityUpdater::MarkDirty()
{
    m_dirty = true;
}

bool VisualTreeAccessibilityUpdater::Update(UIElement& root)
{
    if (!m_dirty)
        return false;
    m_tree.Build(root);
    m_dirty = false;
    ++m_version;
    return true;
}

void VisualTreeAccessibilityUpdater::Clear()
{
    m_tree.Clear();
    m_focused = nullptr;
    m_dirty = true;
    ++m_version;
}
}
