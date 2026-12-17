#include "UI/Core/DisabledScope.h"

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
    namespace
    {
        // A count rather than a flag, so nesting behaves: an inner scope closing must not re-enable
        // what an outer scope is still disabling.
        uint32_t& DepthCounter()
        {
            static uint32_t depth = 0u;
            return depth;
        }

        // An element built while a scope is open is disabled at construction. That is how a builder
        // that knows nothing about scopes still honours one: the panel opens the scope around the
        // build, and the elements that come out already carry the state.
        bool& AutomaticFlag()
        {
            static bool automatic = true;
            return automatic;
        }
    } // namespace

    bool DisabledScope::IsActive()
    {
        return DepthCounter() > 0u;
    }

    uint32_t DisabledScope::Depth()
    {
        return DepthCounter();
    }

    void DisabledScope::Begin()
    {
        ++DepthCounter();
    }

    void DisabledScope::End()
    {
        if (DepthCounter() > 0u)
            --DepthCounter();
    }

    float DisabledScope::GetDimFactor()
    {
        // Dimmer, not invisible. The factor is the one place "how disabled looks" is decided; the
        // menu rows and the toolbars had each picked their own colour, which is how two controls end
        // up looking differently unavailable for the same reason.
        return 0.62f;
    }

    void DisabledScope::Apply(UIElement& element)
    {
        element.SetEnabled(false);
        for (const auto& child : element.GetChildren())
        {
            if (child)
                Apply(*child);
        }
    }

    bool IsElementEffectivelyEnabled(const UIElement& element)
    {
        if (!element.GetStyle().enabled)
            return false;
        const auto* parent = element.GetParent();
        return parent == nullptr || IsElementEffectivelyEnabled(*parent);
    }
}
