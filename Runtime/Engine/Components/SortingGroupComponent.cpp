#include "SortingGroupComponent.h"
#include "GameObject.h"

namespace NLS::Engine
{
void SortingGroupComponent::Changed()
{
    MarkHierarchyRenderStateChanged();
}
void SortingGroupComponent::SetSortingLayer(std::string value)
{
    if(value.empty())value=Core::SpriteSortingLayers::DefaultId;
    if(sortingLayer!=value){sortingLayer=std::move(value);Changed();}
}
void SortingGroupComponent::SetOrderInLayer(int value)
{if(orderInLayer!=value){orderInLayer=value;Changed();}}
void SortingGroupComponent::SetSortAtRoot(bool value)
{if(sortAtRoot!=value){sortAtRoot=value;Changed();}}
}
