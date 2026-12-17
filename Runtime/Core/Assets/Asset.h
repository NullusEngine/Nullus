#pragma once

#include "Assets/AssetTypeRegistry.h"
#include "CoreDef.h"
#include "Object/Object.h"
#include "Serialize/ObjectArchive.h"
#include "Reflection/Macros.h"
#include "Reflection/RuntimeMetaProperties.h"

#include <utility>

#if !defined(__REFLECTION_PARSER__)
#include "Assets/Asset.generated.h"
#endif

namespace NLS::Core
{
CLASS(NLS_CORE_API Asset) : public NLS::NamedObject
{
public:
    GENERATED_BODY()

    using ReflectionBase = Asset;

    virtual ~Asset() = default;

    /// <summary>
    /// The single authored name for every reflected asset. Keeping this field
    /// on the common asset base makes it part of the generated field chain, so
    /// default and specialized serializers persist the same key without each
    /// asset declaring a duplicate member.
    /// </summary>
    PROPERTY() std::string name;

    const std::string& GetName() const override { return name; }
    void SetName(std::string value) override { name = std::move(value); }

    // Object transfer is independent of the selected archive format. Derived
    // assets override this only when reflected field traversal is insufficient.
    virtual void Transfer(ObjectArchive& archive);

protected:
    Asset() = default;
    static AssetTypeDescriptor DescribeBuiltinType(AssetType type, uint32_t schemaVersion);
};

template<AssetType Type, uint32_t SchemaVersion = 1u, bool StructuredPayload = false>
class BuiltinAsset : public Asset
{
public:
    static constexpr uint32_t DefinitionSchemaVersion = SchemaVersion;

    FUNCTION(Inherit, Tag("AssetTypeDescriptor"))
    static AssetTypeDescriptor DescribeAssetType()
    {
        auto descriptor = DescribeBuiltinType(Type, SchemaVersion);
        if constexpr (StructuredPayload)
            for (auto& route : descriptor.artifactRoutes)
                route.structuredPayload = true;
        return descriptor;
    }
};
}
