#include "Assets/EditorAssetResolver.h"

namespace NLS::Editor
{

NLS::Core::AssetState EditorAssetResolver::ResolveAsset(
    const NLS::Core::AssetId& guid, const NLS::Core::AssetStateContext& context) const
{
    auto state = CalculateAssetState(guid, context);
    if (state.kind == NLS::Core::AssetStateKind::NoMatch && context.importIfNeeded &&
        context.importIfNeeded(guid))
    {
        state = CalculateAssetState(guid, context);
    }
    return state;
}

}
