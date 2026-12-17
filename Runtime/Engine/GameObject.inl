#pragma once

#include "GameObject.h"
#include "Components/TransformComponent.h"

#include <type_traits>

namespace NLS::Engine
{
    template<typename T>
    T* GameObject::AddComponent(const std::function<void(Component*)>& func)
    {
        static_assert(std::is_base_of_v<Component, T>, "T must derive from Component");

        auto component = std::make_unique<T>();
        auto* typedComponent = component.get();

        if (!typedComponent)
            return nullptr;

        if (func)
            func(static_cast<Component*>(typedComponent));

        m_vComponents.push_back(std::move(component));
        MarkComponentsChanged();
        if constexpr (!std::is_same_v<T, TransformComponent>)
        {
            typedComponent->CreateBy(this);
        }
        ComponentAddedEvent.Invoke(typedComponent);

        return typedComponent;
    }

    template<typename T>
    T* GameObject::GetComponent(bool includeSubType) const
    {
        static_assert(std::is_base_of_v<Component, T>, "T must derive from Component");

        auto* component = GetComponent(NLS_TYPEOF(T), includeSubType);
        return component ? static_cast<T*>(component) : nullptr;
    }
}

