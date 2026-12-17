#include "Hierarchy/HierarchyRules.h"

#include "Engine/GameObject.h"

#include <algorithm>
#include <cctype>
#include <cstddef>

namespace NLS::Editor
{
    bool WouldCreateParentCycle(const Engine::GameObject& object, const Engine::GameObject* newParent)
    {
        if (newParent == nullptr)
            return false;

        // The new parent is inside the object's subtree exactly when walking up from it reaches the object. The
        // bound guards against a parent chain that already contains a loop: refusing a move is better than not
        // returning, and a real hierarchy cannot be thousands of levels deep.
        const Engine::GameObject* ancestor = newParent;
        for (size_t depth = 0u; ancestor != nullptr && depth < 4096u; ++depth)
        {
            if (ancestor == &object)
                return true;
            ancestor = ancestor->GetParent();
        }
        return false;
    }

    bool SubtreeMatchesFilter(const Engine::GameObject& object, const std::string& lowerFilter)
    {
        if (lowerFilter.empty())
            return true;

        std::string name = object.GetName();
        std::transform(name.begin(), name.end(), name.begin(),
            [](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
        if (name.find(lowerFilter) != std::string::npos)
            return true;

        for (const auto* child : object.GetChildren())
        {
            if (child != nullptr && SubtreeMatchesFilter(*child, lowerFilter))
                return true;
        }
        return false;
    }
}
