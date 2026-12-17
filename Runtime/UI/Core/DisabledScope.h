#pragma once

#include "UI/UIDef.h"
#include "UI/Layout/UICommon.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::UI
{
    class UIElement;

    // A scope that disables everything built inside it.
    //
    // Why this exists: an element already has a `enabled` style flag, and the hit test already
    // honours it -- a disabled element is not hit, and because the test returns null the whole
    // subtree beneath it is skipped. What was missing is a way to say "all of this, for now, is
    // unavailable" without walking every built element afterwards. The immediate-mode UI said it by
    // pushing a disabled scope around the calls; this is the retained-mode equivalent.
    //
    // The scope applies to elements created inside it, and it is inherited: an element built inside
    // a disabled scope is disabled, and so is its subtree, because the hit test never descends
    // through a refused parent. That inheritance is what makes one scope sufficient for one subtree
    // rather than one flag per element.
    //
    // Disabled is not hidden. A disabled control is still drawn, and is expected to be dimmer --
    // the user has to be able to see that the command exists and that it is unavailable, which an
    // invisible control cannot communicate.
    class NLS_UI_API DisabledScope
    {
    public:
        // Whether a disabled scope is open. An element consults this when it is created, so a
        // builder does not have to thread the state through its own parameters.
        [[nodiscard]] static bool IsActive();

        // How deep the stack is. A builder can assert that it balanced its scopes.
        [[nodiscard]] static uint32_t Depth();

        // Opens a disabled scope. Nesting is counted rather than idempotent, so an inner scope
        // closing does not re-enable the outer one's subtree.
        static void Begin();
        static void End();

        // The colour multiplier a disabled element should apply to its own colours.
        //
        // The scope cannot set the colour itself: an element's colour is chosen by its builder, and
        // the builder knows what it wants. This is the one thing the disabled state has to say that
        // the builder cannot derive, and keeping it here means "how disabled looks" is one decision
        // instead of one per builder -- the menu rows and the toolbars were already drifting apart.
        [[nodiscard]] static float GetDimFactor();

        // Applies a disabled scope to an element that has already been built.
        //
        // A host that receives a finished subtree -- from a builder it does not control -- uses this
        // instead of opening a scope, because the scope only affects elements created while it is
        // open. It disables the element and its descendants, which is what the scope would have
        // done had it been open during the build.
        static void Apply(UIElement& element);
    };

    // RAII guard. Prefer this over Begin/End.
    class NLS_UI_API DisabledScopeGuard
    {
    public:
        DisabledScopeGuard() { DisabledScope::Begin(); }
        ~DisabledScopeGuard() { DisabledScope::End(); }

        DisabledScopeGuard(const DisabledScopeGuard&) = delete;
        DisabledScopeGuard& operator=(const DisabledScopeGuard&) = delete;
    };

    // Whether the element, or any ancestor, is disabled.
    //
    // Different from `GetStyle().enabled`, which is only this element's own flag: a child of a
    // disabled parent is not hit even though its own flag is true, so a caller asking "can the user
    // reach this?" has to ask this instead.
    [[nodiscard]] NLS_UI_API bool IsElementEffectivelyEnabled(const UIElement& element);
}
