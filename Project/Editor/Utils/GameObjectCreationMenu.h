#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace NLS::Engine
{
    class GameObject;
}

namespace NLS::Editor
{
    /**
    * Class exposing tools to generate an GameObject creation menu
    */
    class GameObjectCreationMenu
    {
    public:
        /**
        * Disabled constructor
        */
        GameObjectCreationMenu() = delete;

        struct Entry
        {
            std::string label;
            std::function<void()> execute;
        };

        static std::vector<Entry> Build(Engine::GameObject* parent = nullptr,
            std::optional<std::function<void()>> afterCreate = {});
    };
}
