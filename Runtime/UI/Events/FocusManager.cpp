#include "UI/Events/FocusManager.h"
#include "UI/Core/UIControlPolicy.h"

namespace NLS::UI
{
namespace
{
bool CanFocus(const UIElement& element)
{
    if (!AcceptsFocus(element))
        return false;
    for (auto* node = &element; node; node = node->GetParent())
        if (!node->IsVisible() || !node->GetStyle().enabled)
            return false;
    return true;
}
} // namespace

FocusManager::FocusManager() = default;
FocusManager::~FocusManager() = default;

bool FocusManager::SetFocus(UIElement* const element)
{
    if (element == GetFocused())
        return false;
    if (element)
    {
        if (!CanFocus(*element))
            return false;

        UIElement* root = element;
        while (root->GetParent())
            root = root->GetParent();
        if (m_router.GetRoot() != root)
        {
            m_router.ClearFocus();
            m_router.SetRoot(root);
        }
    }
    m_router.Focus(element);
    return true;
}

bool FocusManager::FocusNext(UIElement& root)
{
    Validate(root);
    const auto* before = GetFocused();
    return m_router.Navigate(UIFocusDirection::Next) && before != GetFocused();
}

bool FocusManager::FocusPrevious(UIElement& root)
{
    Validate(root);
    const auto* before = GetFocused();
    return m_router.Navigate(UIFocusDirection::Previous) && before != GetFocused();
}

void FocusManager::Validate(UIElement& root)
{
    auto* focused = GetFocused();
    if (m_router.GetRoot() != &root || (focused && !root.ContainsElement(focused)))
        m_router.SetRoot(&root);
    if (auto* current = GetFocused(); current && !CanFocus(*current))
        m_router.ClearFocus();
}
} // namespace NLS::UI
