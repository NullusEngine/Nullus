#include "UI/Events/FocusController.h"

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
FocusController::FocusController() = default;
FocusController::~FocusController() = default;

bool FocusController::SetFocused(UIElement* element)
{
    if (element == m_focused)
        return false;
    if (element != nullptr)
    {
        const auto& style = element->GetStyle();
        if (!element->IsVisibleInHierarchy() || !style.enabled || !element->IsFocusable())
            return false;
    }

    if (m_focused != nullptr)
        m_focused->SetFocused(false);
    m_focused = element;
    if (m_focused != nullptr)
        m_focused->SetFocused(true);
    return true;
}

void FocusController::RebuildIfNeeded(UIElement& root)
{
    if (!m_ringValid)
    {
        m_ring.Rebuild(root);
        m_ringValid = true;
    }
}

bool FocusController::FocusNext(UIElement& root)
{
    m_ring.Rebuild(root);
    m_ringValid = true;
    return SetFocused(m_ring.GetNext(m_focused));
}

bool FocusController::FocusPrevious(UIElement& root)
{
    m_ring.Rebuild(root);
    m_ringValid = true;
    return SetFocused(m_ring.GetPrevious(m_focused));
}

void FocusController::Validate(UIElement& root)
{
    m_ring.Rebuild(root);
    m_ringValid = true;
    if (m_focused == nullptr)
        return;
    const auto& style = m_focused->GetStyle();
    if (!m_focused->IsVisibleInHierarchy() || !style.enabled || !m_focused->IsFocusable() || (m_focused->GetTabIndex() >= 0 && !m_ring.Contains(m_focused)))
        ClearFocus();
}
}
