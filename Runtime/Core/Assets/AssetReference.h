#pragma once
#include "Assets/AssetId.h"
#include "Containers/Vector.h"
#include "Reflection/Macros.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#if !defined(__REFLECTION_PARSER__)
#include "Assets/AssetReference.generated.h"
#endif

namespace NLS::meta
{
class Variant;
}

namespace NLS::Core
{
struct AssetDependencyRecord;

STRUCT(NLS_CORE_API AssetReference)
{
    GENERATED_BODY()

    PROPERTY() std::string guid;
    PROPERTY() std::string subAssetKey;
    PROPERTY() std::string path;

    // Native object graphs use this to map a local identifier to a sub-asset key.
    int64_t localId = 0;

    [[nodiscard]] bool Empty() const { return guid.empty() && path.empty(); }
    [[nodiscard]] std::string Key() const { return (guid.empty() ? path : guid) + "#" + subAssetKey; }
    [[nodiscard]] static AssetReference Parse(std::string_view value);
    friend bool operator==(const AssetReference&, const AssetReference&) = default;
};

// Default discovery for typed references and strings marked PROPERTY(AssetReference).
NLS_CORE_API void CollectAssetReferences(const meta::Variant& value, std::vector<AssetReference>& references);

// Publish a runtime edge. Supply a content hash when the compiler reads the
// dependency's artifact bytes and therefore also needs a build input.
NLS_CORE_API void AddAssetReferenceDependency(std::vector<AssetDependencyRecord>& dependencies,
    AssetId asset, std::string_view subAssetKey, std::string_view buildHash = {}, int64_t localId = 0);
NLS_CORE_API void AddAssetReferenceDependency(NLS::Vector<AssetDependencyRecord, NLS::Base::AllocationCategory::Engine>& dependencies,
    AssetId asset, std::string_view subAssetKey, std::string_view buildHash = {}, int64_t localId = 0);
}
