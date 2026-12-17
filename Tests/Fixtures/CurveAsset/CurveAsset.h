#pragma once

#include "Assets/Asset.h"

#include <cstdint>

#if !defined(__REFLECTION_PARSER__)
    #include "Tests/Fixtures/CurveAsset/CurveAsset.generated.h"
#endif

namespace NLS::Tests
{
STRUCT(CurveAsset) : Core::Asset
{
    GENERATED_BODY()

    PROPERTY() uint32_t channels = 1u;

    FUNCTION(Tag("AssetTypeDescriptor"))
    static Core::AssetTypeDescriptor DescribeCurveAsset()
    {
        Core::AssetTypeDescriptor descriptor;
        descriptor.stableId = "test.cook:curve";
        descriptor.sourceExtensions = {".curveasset"};
        return descriptor;
    }
};
}
