#pragma once

#include "CoreDef.h"
#include "Assets/AssetMatcher.h"

namespace NLS::Core
{

/**
 * @brief Judges whether cooked artifacts are still current.
 *
 * Each process chooses its import policy while sharing the same state calculation.
 */
class NLS_CORE_API AssetResolver
{
public:
    virtual ~AssetResolver() = default;

    /**
     * @brief Resolves an asset, importing first when the subclass allows it.
     * @param guid Asset to resolve.
     * @param context Calculation context.
     * @return Classification after any import the subclass performs.
     */
    [[nodiscard]] virtual AssetState ResolveAsset(const AssetId& guid, const AssetStateContext& context) const = 0;

    /**
     * @brief Calculates asset state without importing anything.
     * @param guid Asset to classify.
     * @param context Calculation context.
     * @return Classification with target hash.
     */
    [[nodiscard]] AssetState CalculateAssetState(const AssetId& guid, const AssetStateContext& context) const;
};

/// @brief Evaluates importer dependencies without recursively starting an import.
class NLS_CORE_API ImporterAssetResolver final : public AssetResolver
{
public:
    /// @brief Resolves a dependency using only the committed catalog and manifest state.
    /// @param guid Source identity.
    /// @param context Snapshot and expected inputs. Import callbacks are never invoked.
    /// @return The matching state or the version that needs to be built.
    [[nodiscard]] AssetState ResolveAsset(const AssetId& guid, const AssetStateContext& context) const override;
};
}
