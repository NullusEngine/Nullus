#include "Assets/AssetResolver.h"

#include "Assets/AssetMatcher.h"

namespace NLS::Core
{

AssetState ImporterAssetResolver::ResolveAsset(const AssetId& guid, const AssetStateContext& context) const
{
    return CalculateAssetState(guid, context);
}

AssetState AssetResolver::CalculateAssetState(const AssetId& guid, const AssetStateContext& context) const
{
    AssetMatcher matcher(context);
    std::vector<AssetId> dependencyStack;
    return matcher.MatchAsset(guid, dependencyStack);
}

}
