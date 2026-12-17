#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIElement.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace NLS::UI
{
    // A scope that gives the elements built inside it a distinct identity namespace.
    //
    // Why this exists: an element's identity is what a routed click reports, so two elements with
    // the same identity are indistinguishable -- and every element starts at zero. A function that
    // builds a subtree and is called twice therefore produces two subtrees whose elements collide,
    // even though each call named its elements. The immediate-mode UI solved this with an ID stack:
    // push a scope, and everything inside gets a different identity. This is the retained-mode
    // equivalent, and it is needed for exactly the same reason -- a builder is reused.
    //
    // The scope multiplies its seed into every identity assigned inside it, and nests: two scopes
    // in sequence differ, and a scope inside a scope differs from either alone. That is what makes
    // `Scope(rows).Build(rowA)` and `Scope(rows).Build(rowB)` produce different identities while
    // both may name their elements `##label`.
    //
    // Use the RAII guard below rather than calling Begin/End by hand: an unbalanced pair leaves the
    // scope open past the builder's stack frame, and every later element would inherit its seed.
    class NLS_UI_API IdentityScope
    {
    public:
        // The scope that is currently open. Nested scopes replace it while they are open and
        // restore it when they close, so the value returned here is the innermost scope.
        [[nodiscard]] static uint64_t Current();

        // Combines a caller's identity with the open scope.
        //
        // Public because a host that assigns identities itself -- a list of rows, a grid of cells --
        // needs the same combination the automatic path applies. A host that skipped it would
        // produce identities that ignore the scope it is drawing inside.
        [[nodiscard]] static uint64_t Combine(uint64_t identity);

        // Combines a name with the open scope. This is what an element uses at construction: the
        // name is the caller's own identity for the element, and the scope is what tells two calls
        // of the same builder apart.
        [[nodiscard]] static uint64_t CombineName(std::string_view name);

        // Opens a scope from a string: a document id, a property path, an entity id.
        static void Begin(std::string_view key);
        // Opens a scope from a pointer: an owner object. Pointer scopes exist because the address is
        // what distinguishes two instances of the same panel, and hashing it keeps the two apart
        // without inventing a name for each.
        static void Begin(const void* key);
        // Opens a scope from an integer, for a caller that already has one -- a row index, a hash.
        static void Begin(uint64_t key);

        static void End();

        // How deep the stack currently is. A check can assert a builder balanced its scopes.
        [[nodiscard]] static uint32_t Depth();
    };

    // Whether elements built inside a scope should adopt the scope automatically.
    //
    // On by default: an element created while a scope is open takes the scope's seed, which is what
    // makes a reused builder produce distinct identities without the builder having to pass anything
    // down. A host that assigns identities explicitly turns this off for the frame it does so, because
    // an explicit assignment is meant to be exact -- `Combine` is the call for "combine with the scope".
    NLS_UI_API void SetIdentityScopeAutomatic(bool automatic);
    [[nodiscard]] NLS_UI_API bool IsIdentityScopeAutomatic();

    // RAII guard. Prefer this over Begin/End.
    class IdentityScopeGuard
    {
    public:
        explicit IdentityScopeGuard(std::string_view key) { IdentityScope::Begin(key); }
        explicit IdentityScopeGuard(const void* key) { IdentityScope::Begin(key); }
        explicit IdentityScopeGuard(uint64_t key) { IdentityScope::Begin(key); }
        ~IdentityScopeGuard() { IdentityScope::End(); }

        IdentityScopeGuard(const IdentityScopeGuard&) = delete;
        IdentityScopeGuard& operator=(const IdentityScopeGuard&) = delete;
    };
}
