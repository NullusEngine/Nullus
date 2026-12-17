#pragma once

#include <Json/json.hpp>

#include <cstddef>
#include <string>
#include <utility>

namespace NLS::Tests
{
// Test model sources often describe the semantic part of a glTF document
// (materials, texture URIs, and node names) while omitting geometry.  That is
// useful for a parser unit test, but it makes an integration test fail before
// it reaches the behavior under test.  Normalize only those complete JSON
// model documents that have meshes; malformed documents and metadata-only
// sources are returned byte-for-byte unchanged.
inline std::string NormalizeModelGltfFixture(std::string source)
{
    const auto document = nlohmann::json::parse(source, nullptr, false);
    if (document.is_discarded() || !document.is_object())
        return source;

    auto normalized = document;
    const bool hasModelMetadata = normalized.contains("materials") ||
        normalized.contains("textures") || normalized.contains("images") ||
        normalized.contains("buffers");
    if (!normalized.contains("meshes") || !normalized.at("meshes").is_array())
    {
        if (!hasModelMetadata)
            return source;
        normalized["meshes"] = nlohmann::json::array();
    }
    if (normalized["meshes"].empty() && !hasModelMetadata)
        return source;

    if (normalized["meshes"].empty())
    {
        normalized["meshes"].push_back({
            {"name", "FixtureMesh"},
            {"primitives", nlohmann::json::array({
                {{"attributes", nlohmann::json::object()}}
            })}
        });
    }

    bool hasMissingGeometry =
        !normalized.contains("buffers") ||
        !normalized.contains("bufferViews") ||
        !normalized.contains("accessors");
    for (auto& mesh : normalized["meshes"])
    {
        if (!mesh.is_object() || !mesh.contains("primitives") || !mesh["primitives"].is_array())
            continue;
        for (auto& primitive : mesh["primitives"])
        {
            if (!primitive.is_object())
                continue;
            if (!primitive.contains("attributes") || !primitive["attributes"].is_object() ||
                !primitive["attributes"].contains("POSITION"))
            {
                hasMissingGeometry = true;
            }
        }
    }

    if (hasMissingGeometry)
    {
        // Three float positions followed by three uint16 indices.  The data
        // URI is deliberately tiny and deterministic so fixture source hashes
        // remain stable across test runs.
        if (!normalized.contains("buffers") || !normalized["buffers"].is_array())
            normalized["buffers"] = nlohmann::json::array();
        if (!normalized.contains("bufferViews") || !normalized["bufferViews"].is_array())
            normalized["bufferViews"] = nlohmann::json::array();
        if (!normalized.contains("accessors") || !normalized["accessors"].is_array())
            normalized["accessors"] = nlohmann::json::array();

        const auto bufferIndex = normalized["buffers"].size();
        normalized["buffers"].push_back({
            {"uri", "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIA"},
            {"byteLength", 42}
        });
        const auto positionViewIndex = normalized["bufferViews"].size();
        normalized["bufferViews"].push_back({
            {"buffer", bufferIndex}, {"byteOffset", 0}, {"byteLength", 36}, {"target", 34962}
        });
        const auto indexViewIndex = normalized["bufferViews"].size();
        normalized["bufferViews"].push_back({
            {"buffer", bufferIndex}, {"byteOffset", 36}, {"byteLength", 6}, {"target", 34963}
        });
        const auto positionAccessorIndex = normalized["accessors"].size();
        normalized["accessors"].push_back({
            {"bufferView", positionViewIndex}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}
        });
        const auto indexAccessorIndex = normalized["accessors"].size();
        normalized["accessors"].push_back({
            {"bufferView", indexViewIndex}, {"componentType", 5123}, {"count", 3}, {"type", "SCALAR"}
        });

        for (auto& mesh : normalized["meshes"])
        {
            if (!mesh.is_object() || !mesh.contains("primitives") || !mesh["primitives"].is_array())
                continue;
            for (auto& primitive : mesh["primitives"])
            {
                if (!primitive.is_object())
                    continue;
                if (!primitive.contains("attributes") || !primitive["attributes"].is_object())
                    primitive["attributes"] = nlohmann::json::object();
                primitive["attributes"]["POSITION"] = positionAccessorIndex;
                primitive["indices"] = indexAccessorIndex;
            }
        }
    }

    if (!normalized.contains("nodes") || !normalized["nodes"].is_array() || normalized["nodes"].empty())
    {
        normalized["nodes"] = nlohmann::json::array();
        for (std::size_t meshIndex = 0; meshIndex < normalized["meshes"].size(); ++meshIndex)
        {
            const auto name = normalized["meshes"][meshIndex].value(
                "name", "Mesh" + std::to_string(meshIndex));
            normalized["nodes"].push_back({
                {"name", name},
                {"mesh", meshIndex}
            });
        }
    }

    if (!normalized.contains("scenes") || !normalized["scenes"].is_array() || normalized["scenes"].empty())
    {
        nlohmann::json nodeIndices = nlohmann::json::array();
        for (std::size_t nodeIndex = 0; nodeIndex < normalized["nodes"].size(); ++nodeIndex)
            nodeIndices.push_back(nodeIndex);
        nlohmann::json scene = nlohmann::json::object();
        scene["nodes"] = std::move(nodeIndices);
        normalized["scenes"] = nlohmann::json::array({std::move(scene)});
    }
    if (!normalized.contains("scene") || !normalized["scene"].is_number_unsigned())
        normalized["scene"] = 0;

    return normalized.dump(2);
}
}
