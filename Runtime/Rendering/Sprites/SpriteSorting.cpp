#include "SpriteSorting.h"
#include <Rendering/Entities/Camera.h>

namespace NLS::Render
{
SpriteSortKey BuildSpriteSortKey(const SpriteSortNode& leaf,const SpriteSortingScopesPtr& scopes,const Camera& camera)
{
    if(!scopes||scopes->empty())return {leaf.layer,leaf.order,leaf.depth,leaf.stableId};
    const auto node=[&](const SpriteSortingScope& group)
    {
        return SpriteSortNode{group.layer,group.order,camera.GetTransparencySortDistance(
            {group.worldPosition[0],group.worldPosition[1],group.worldPosition[2]}),group.stableId};
    };
    const auto root=node(scopes->front());SpriteSortKey key{root.layer,root.order,root.depth,root.stableId};
    auto members=std::make_shared<std::vector<SpriteSortNode>>();members->reserve(scopes->size());
    for(size_t i=1;i<scopes->size();++i)
    {auto child=node((*scopes)[i]);child.depth=node((*scopes)[i-1]).depth;members->push_back(child);}
    // Distance within a Sorting Group is shared with that group's origin.
    auto internal=leaf;internal.depth=node(scopes->back()).depth;members->push_back(internal);
    key.members=std::move(members);return key;
}
}
