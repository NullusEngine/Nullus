#pragma once

#include "Components/Component.h"
#include <Assets/SpriteSortingLayers.h>
#include <string>
#include "Components/SortingGroupComponent.generated.h"

namespace NLS::Engine
{
CLASS(NLS_ENGINE_API SortingGroupComponent, Scriptable, ComponentMenu("Rendering/Sorting Group"), Tag("DisallowMultipleComponent")) : public Component
{
public:
    GENERATED_BODY()
    FUNCTION(Scriptable) std::string GetSortingLayer() const { return sortingLayer; }
    FUNCTION(Scriptable) void SetSortingLayer(std::string value);
    FUNCTION(Scriptable) int GetOrderInLayer() const { return orderInLayer; }
    FUNCTION(Scriptable) void SetOrderInLayer(int value);
    FUNCTION(Scriptable) bool GetSortAtRoot() const { return sortAtRoot; }
    FUNCTION(Scriptable) void SetSortAtRoot(bool value);
    void OnEnable() override { Changed(); }
    void OnDisable() override { Changed(); }
    void OnDestroy() override { Changed(); }
private:
    void Changed();
    PROPERTY(DisplayName("Sorting Layer"), Getter(GetSortingLayer), Setter(SetSortingLayer))
    std::string sortingLayer=Core::SpriteSortingLayers::DefaultId;
    PROPERTY(DisplayName("Order in Layer"), Getter(GetOrderInLayer), Setter(SetOrderInLayer))
    int orderInLayer=0;
    PROPERTY(DisplayName("Sort At Root"), Getter(GetSortAtRoot), Setter(SetSortAtRoot))
    bool sortAtRoot=false;
};
}
