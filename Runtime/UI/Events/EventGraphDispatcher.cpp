#include "UI/Events/EventGraphDispatcher.h"

#include "UI/Core/UIElement.h"

#include <vector>

namespace NLS::UI
{
bool EventGraphDispatcher::Dispatch(UIElement& root, EventBase& event, UIElement* target)
{
    if (target == nullptr)
        target = event.GetTarget();
    if (target == nullptr)
        return true;

    std::vector<UIElement*> targetToRoot;
    for (UIElement* current = target; current != nullptr; current = current->GetParent())
    {
        targetToRoot.push_back(current);
        if (current == &root)
            break;
    }
    if (targetToRoot.empty())
        return true;

    event.SetTarget(target);

    const auto run = [&event](UIElement* element, const bool capture)
    {
        if (event.IsPropagationStopped())
            return;
        element->InvokeEventCallbacks(event, capture);
    };

    // Capture runs from the root down to the target's parent.
    for (size_t index = targetToRoot.size() - 1; index > 0u; --index)
    {
        run(targetToRoot[index], true);
        if (event.IsPropagationStopped())
            return !event.IsDefaultPrevented();
    }

    // Target phase.
    run(target, false);
    if (event.IsPropagationStopped())
        return !event.IsDefaultPrevented();

    // Bubble runs from the target's parent back to the root.
    for (size_t index = 1u; index < targetToRoot.size(); ++index)
    {
        run(targetToRoot[index], false);
        if (event.IsPropagationStopped())
            break;
    }
    return !event.IsDefaultPrevented();
}
}
