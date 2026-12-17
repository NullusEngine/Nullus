#pragma once

#include "CoreDef.h"
#include "Assets/AssetResolver.h"

namespace NLS::Editor
{

/**
 * @brief Editor asset resolver: calculates state and imports on demand.
 */
class EditorAssetResolver : public NLS::Core::AssetResolver
{
public:
    /**
     * @brief Resolves an asset, importing it first when the context allows and state is not up to date.
     * @param guid Asset to resolve.
     * @param context Calculation context; importIfNeeded performs the import when set.
     * @return Classification after any import.
     */
    [[nodiscard]] NLS::Core::AssetState ResolveAsset(
        const NLS::Core::AssetId& guid, const NLS::Core::AssetStateContext& context) const override;
};

}
