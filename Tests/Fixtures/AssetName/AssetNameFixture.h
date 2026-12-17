#pragma once

#include "Assets/Asset.h"
#include "Reflection/Macros.h"

#if !defined(__REFLECTION_PARSER__)
    #include "Tests/Fixtures/AssetName/AssetNameFixture.generated.h"
#endif

namespace NLS::Tests
{
STRUCT(AssetNameFixtureAsset) : Core::Asset
{
    GENERATED_BODY()

    PROPERTY() int value = 7;
};
}
