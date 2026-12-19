#pragma once

#include "Assets/Asset.h"
#include "Assets/AssetReference.h"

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

/// @brief Exercises distinct development and serialized identifiers on a reflected definition.
STRUCT(CurveBindingAsset)
    : Core::Asset
{
    GENERATED_BODY()

    PROPERTY()
    Core::AssetReference curve;
    PROPERTY(Tag("EditorOnly"))
    std::string editorNote;

    /// @brief Declares a structured route without an engine enum or a hand-written decoder.
    /// @return Binding type, extension and output identifiers.
    FUNCTION(Tag("AssetTypeDescriptor"))
    static Core::AssetTypeDescriptor DescribeBinding()
    {
        Core::AssetTypeDescriptor descriptor;
        descriptor.stableId = "test.cook:curve-binding";
        descriptor.sourceExtensions = {".curvebinding"};
        descriptor.artifactRoutes = {{Core::ArtifactType::Structured, "test.curve-binary", "test.curve-loader", true}};
        return descriptor;
    }
};
}
