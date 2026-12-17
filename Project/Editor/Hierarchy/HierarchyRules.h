#pragma once

#include <string>

namespace NLS::Engine
{
    class GameObject;
}

namespace NLS::Editor
{
    // True when moving `object` under `newParent` would put a node inside its own subtree.
    //
    // A rule about the scene graph, not about any particular view: re-parenting arrives from a tree widget, from a
    // drag payload and eventually from scripts, and each of those has to refuse the same move. It lives in its own
    // header rather than beside the undo commands because it needs nothing but the parent chain -- which is what
    // lets it be checked without a scene, an undo service or a panel.
    //
    // A null newParent means the scene root, which is never inside the object's own subtree, so that case is false.
    [[nodiscard]] bool WouldCreateParentCycle(const Engine::GameObject& object,
        const Engine::GameObject* newParent);

    // True when this object or anything beneath it matches the filter, which is already lower-cased.
    //
    // A filtered tree keeps a matched row's ancestors: without them the match would have no path from the root and
    // would read as an orphan. Deciding per subtree is what makes that one walk rather than building rows and
    // discarding them afterwards.
    //
    // An empty filter matches everything, so a cleared box shows the whole scene rather than nothing.
    [[nodiscard]] bool SubtreeMatchesFilter(const Engine::GameObject& object, const std::string& lowerFilter);
}
