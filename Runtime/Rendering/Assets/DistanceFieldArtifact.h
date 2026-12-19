#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include "Assets/ArtifactManifest.h"
#include "Rendering/DistanceField/DistanceFieldTypes.h"

namespace NLS::Render
{
    NLS_RENDER_API std::string DistanceFieldSubAssetKey(const std::string& meshKey, uint32_t mip = MipCount);
    NLS_RENDER_API std::vector<uint8_t> SerializeDistanceFieldArtifact(const MeshDistanceFieldArtifact& asset);
    NLS_RENDER_API std::vector<uint8_t> SerializeDistanceFieldMip(const DistanceFieldMip& mip);
    NLS_RENDER_API std::vector<uint8_t> SerializeDistanceFieldArtifactPayload(const MeshDistanceFieldArtifact& asset);
    NLS_RENDER_API std::vector<uint8_t> SerializeDistanceFieldMipPayload(const DistanceFieldMip& mip);
    NLS_RENDER_API std::optional<MeshDistanceFieldArtifact> DeserializeDistanceFieldArtifact(std::span<const uint8_t> bytes);
    NLS_RENDER_API std::optional<MeshDistanceFieldArtifact> DeserializeDistanceFieldArtifactPayload(std::span<const uint8_t> bytes);
    NLS_RENDER_API std::optional<DistanceFieldMip> DeserializeDistanceFieldMip(std::span<const uint8_t> bytes);
    NLS_RENDER_API std::shared_ptr<MeshDistanceFieldArtifact> LoadDistanceFieldArtifact(const std::filesystem::path& path);
    NLS_RENDER_API std::optional<DistanceFieldMip> LoadDistanceFieldMip(const std::filesystem::path& path);

    /// @brief Section and instance bindings published with a source mesh.
    inline constexpr const char* DistanceFieldSectionsDependency = "model-distance-field-sections-v2";

    struct MeshDistanceFieldSource
    {
        std::string mainPath;
        std::array<std::string, MipCount> mipPaths;
        std::string contentHash;
        std::string groupMainPath;
        std::array<std::string, MipCount> groupMipPaths;
        std::vector<std::string> groupMembers;
        /// An empty value excludes this node from the field.
        std::unordered_map<std::string, std::string> instancePaths;
        bool operator==(const MeshDistanceFieldSource&) const = default;
    };

    NLS_RENDER_API void RegisterDistanceFieldManifest(const NLS::Core::ArtifactManifest& manifest,
        const std::filesystem::path& artifactRoot = {});
    NLS_RENDER_API std::optional<MeshDistanceFieldSource> FindMeshDistanceFieldSource(const std::string& meshArtifactPath);
    // Immutable metadata stays valid when a manifest is replaced or removed.
    NLS_RENDER_API std::shared_ptr<const MeshDistanceFieldSource> FindMeshDistanceFieldSourceSnapshot(const std::string& meshArtifactPath);
    NLS_RENDER_API uint64_t GetDistanceFieldSourceRevision();
    NLS_RENDER_API bool HasDistanceFieldSources();
}
