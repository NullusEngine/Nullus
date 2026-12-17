#include "UI/Core/IdentityScope.h"
#include "Containers/Vector.h"

#include <vector>

namespace NLS::UI
{
    namespace
    {
        // SplitMix64's finalizer. Any 64-bit mix would do; this one is the standard choice because
        // it is cheap and its avalanche is good enough that nearby seeds do not produce nearby
        // identities -- which matters here, because the common seeds are consecutive row indices.
        uint64_t Mix(uint64_t value)
        {
            value += 0x9e3779b97f4a7c15ull;
            value = (value ^ (value >> 30u)) * 0xbf58476d1ce4e5b9ull;
            value = (value ^ (value >> 27u)) * 0x94d049bb133111ebull;
            return value ^ (value >> 31u);
        }

        // FNV-1a over the bytes of a string, then mixed. A string scope is how a document id and a
        // property path arrive; FNV is enough because the input is not adversarial.
        uint64_t HashString(const std::string_view text)
        {
            uint64_t hash = 0xcbf29ce484222325ull;
            for (const auto character : text)
            {
                hash ^= static_cast<uint64_t>(static_cast<unsigned char>(character));
                hash *= 0x100000001b3ull;
            }
            return Mix(hash);
        }

        // The stack of open scope seeds.
        //
        // A free function with a static, rather than a member, because the scope is process-wide by
        // nature: an element built anywhere while a scope is open inherits it, and that is the point
        // -- a helper three calls deep does not take a scope parameter.
        NLS::Vector<uint64_t, NLS::Base::AllocationCategory::UI>& ScopeStack()
        {
            static NLS::Vector<uint64_t, NLS::Base::AllocationCategory::UI> stack;
            return stack;
        }

        bool& AutomaticFlag()
        {
            static bool automatic = true;
            return automatic;
        }

        void Push(const uint64_t seed)
        {
            auto& stack = ScopeStack();
            // The new seed combines with the enclosing one, so a nested scope differs from the
            // outer alone. Without this, two nested scopes under the same parent that happened to
            // hash alike would collide.
            const uint64_t parent = stack.empty() ? 0ull : stack.back();
            stack.push_back(Mix(parent ^ seed));
        }
    } // namespace

    uint64_t IdentityScope::Current()
    {
        const auto& stack = ScopeStack();
        return stack.empty() ? 0ull : stack.back();
    }

    uint64_t IdentityScope::Combine(const uint64_t identity)
    {
        const uint64_t scope = Current();
        if (scope == 0ull)
            return identity;
        // The identity is mixed with the scope rather than added to it: adding would make scope and
        // identity trade places -- scope 5 with identity 7 and scope 7 with identity 5 would collide.
        return Mix(identity ^ scope);
    }

    uint64_t IdentityScope::CombineName(const std::string_view name)
    {
        return Combine(HashString(name));
    }

    void IdentityScope::Begin(const std::string_view key)
    {
        Push(HashString(key));
    }

    void IdentityScope::Begin(const void* key)
    {
        Push(Mix(reinterpret_cast<uintptr_t>(key)));
    }

    void IdentityScope::Begin(const uint64_t key)
    {
        Push(Mix(key));
    }

    void IdentityScope::End()
    {
        auto& stack = ScopeStack();
        if (!stack.empty())
            stack.pop_back();
    }

    uint32_t IdentityScope::Depth()
    {
        return static_cast<uint32_t>(ScopeStack().size());
    }

    void SetIdentityScopeAutomatic(const bool automatic)
    {
        AutomaticFlag() = automatic;
    }

    bool IsIdentityScopeAutomatic()
    {
        return AutomaticFlag();
    }
}
