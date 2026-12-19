#include <Engine/ECS/ECSAssets.h>
#include "Assets/AssetImportWorkerPool.h"
#include <atomic>
#include <cstdlib>
#include <ctime>
#include "Core/Filesystem/FileSystem.h"
#include <Engine/Assets/PhysicsAssetCompiler.h>
#include "Assets/AssetPipelineVersions.h"
#include "Assets/AssetReference.h"
#include "Assets/AssetResolver.h"
#include "Assets/EditorAssetResolver.h"
#include "Assets/AssetImportManager.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetThumbnailService.h"
#include "Assets/EditorAssetDatabase.h"
#include "Assets/SourceAssetScanner.h"
#include <Core/Inputs/InputSerialization.h>
#include <AnimationCompiler/AnimationSourceCompiler.h>
#include <Cook/PluginImporterAdapter.h>
#include <Cook/CookTypes.h>
#include <Core/Modules/ExtensionRequests.h>
#include "Rendering/Assets/DistanceFieldArtifact.h"
#include "Rendering/Assets/DistanceFieldBuildService.h"
#include "Project/Editor/Assets/DistanceFieldBuildService.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactDatabasePatch.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetTypeRegistry.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Assets/ImporterRegistry.h"
#include "Assets/SerializedFile.h"
#include "Assets/ArtifactReader.h"
#include "Engine/Assets/AssetLoadService.h"
#include "Assets/AssetPath.h"
#include "Assets/EditorAssetPath.h"
#include "Assets/ImporterTypeRegistry.h"
#include "Assets/ImporterConfigSettings.h"
#include "Assets/AssetImporterSettings.h"
#include "Assets/ModelTextureReferenceResolver.h"
#include "Assets/PreviewRenderableSnapshot.h"
#include "Assets/ResidentPrefabPreviewRegistry.h"
#include "Assets/TextureEncoding/DirectXTexTextureEncoder.h"
#include "Guid.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Engine/Serialize/ObjectGraphDocument.h"
#include "Engine/Serialize/PersistentManager.h"
#include "UI/Documents/UIDocument.h"
#include "UI/Documents/UIDocumentResourceResolver.h"
#include "UI/Text/UILocalizationTable.h"
#include "UI/Styling/UIStyleSheet.h"
#include "Profiling/PerformanceStageStats.h"
#include "Profiling/Profiler.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Assets/MaterialAsset.h"
#include "MaterialCompiler/MaterialShaderCompiler.h"
#include "MaterialCompiler/MaterialGraph.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Assets/SpriteArtifact.h"
#include "Assets/SpriteSheet.h"
#include "Rendering/Assets/TextureBuildSettings.h"
#include "Rendering/Assets/TextureEncoder.h"
#include "Rendering/Assets/TextureFormatResolver.h"
#include "Rendering/Assets/TextureMipGenerator.h"
#include "Rendering/Resources/ShaderReflectionMerge.h"
#include "Rendering/Resources/SpirvShaderReflection.h"
#include "Rendering/Resources/ParticleMaterialInterface.h"
#include "Rendering/Resources/MaterialSerialization.h"
#include "Rendering/Resources/ShaderType.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"
#include "Rendering/ShaderLab/ShaderLabParser.h"
#include "Rendering/ShaderLab/ShaderLabVariant.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <mutex>
#include <map>
#include <tuple>
#include <type_traits>
#include <sstream>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_set>
#include "Core/Filesystem/FileSystemQuery.h"

namespace NLS::Editor
{
namespace
{
constexpr const char* kStandardPbrShaderAssetPath = "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader";
constexpr const char* kShaderCompilerToolchainDependencyName = "shader-compiler-toolchain";

std::optional<NLS::Core::SerializedFilePayloadText> ReadValidatedPrefabPayload(
    const std::filesystem::path& artifactPath,
    const NLS::Core::ImportedArtifact& prefabArtifact,
    const NLS::Core::AssetId& assetId,
    const std::string& subAssetKey)
{
    // Preferred: the snapshot read boundary in AssetLoadService validates
    // container hash, loader/codec identity, platform and dependency
    // existence before handing over the container.
    if (NLS::Core::ServiceLocator::Contains<NLS::Engine::AssetLoadService>())
    {
        auto& service = NLS::Core::ServiceLocator::Get<NLS::Engine::AssetLoadService>();
        NLS::Engine::AssetLoadError error;
        if (auto loaded = service.LoadArtifact(
                {assetId, subAssetKey}, error, NLS::Core::ArtifactType::Prefab, prefabArtifact.loaderId, prefabArtifact.codecId))
        {
            NLS::Core::SerializedFilePayloadText text;
            text.metadata = loaded->container.metadata;
            text.payload.assign(
                reinterpret_cast<const char*>(loaded->container.payload.data()), loaded->container.payload.size());
            return text;
        }
    }

    // Fallback for standalone Facade use without a published snapshot: a
    // whole-file read pinned to the manifest's content hash. Placeholder
    // hashes (hand-written manifests) skip the whole-file check; the
    // container's internal payload hash is still verified.
    const auto& recordedHash = prefabArtifact.contentHash;
    const bool hashIsReal = recordedHash.size() == 71 && recordedHash.starts_with("sha256:") && std::all_of(recordedHash.begin() + 7, recordedHash.end(), [](char c)
                                                                                                            { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); });
    NLS::Core::ArtifactReadOptions options;
    options.expectedType = NLS::Core::ArtifactType::Prefab;
    options.expectedLoaderId = prefabArtifact.loaderId;
    options.expectedCodecId = prefabArtifact.codecId;
    options.requireRuntimeAuthorization = false;
    std::string error;
    const auto container = NLS::Core::ReadArtifactFile(
        artifactPath, options, &error, hashIsReal ? std::string_view(recordedHash) : std::string_view{});
    if (!container.has_value())
        return std::nullopt;

    NLS::Core::SerializedFilePayloadText text;
    text.metadata = container->metadata;
    text.payload.assign(
        reinterpret_cast<const char*>(container->payload.data()), container->payload.size());
    return text;
}

std::optional<NLS::Engine::PrefabArtifact> LoadPrefabArtifactFromPayload(
    const NLS::Core::SerializedFilePayloadText& payload,
    NLS::Core::AssetId assetId,
    const NLS::Core::ArtifactManifest& manifest,
    const std::string& subAssetKey,
    std::vector<NLS::Engine::PrefabResolvedAsset> resolvedAssets,
    NLS::Engine::PrefabImportOptions options,
    bool generatedModelPrefab)
{
    const auto validationProof = NLS::Engine::FindPrefabValidationProofFingerprint(
        payload.metadata.dependencies,
        subAssetKey);
    options.trustedGraphValidationFingerprint = validationProof;
    options.trustedGraphValidationResolvedAssets = NLS::Engine::BuildPrefabValidationResolvedAssetsFromManifest(manifest);

    auto importResult = NLS::Engine::ImportPrefabArtifact(
        payload.payload,
        assetId,
        std::move(resolvedAssets),
        std::move(options));
    if (importResult.diagnostics.HasErrors())
        return std::nullopt;

    auto prefab = std::move(importResult.artifact);
    prefab.generatedModelPrefab = generatedModelPrefab;
    return prefab;
}

#if defined(NLS_ENABLE_TEST_HOOKS)
size_t& FullSourceRefreshCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

size_t& LastKnownSourceRefreshAssetCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

size_t& PersistedManifestLoadCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

size_t& ArtifactManifestCurrentCheckCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

size_t& SourceFileContentHashReadCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

size_t& PrefabArtifactLoadCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}
#endif

void LogTargetedRefreshTiming(
    const char* phase,
    const std::chrono::steady_clock::time_point begin,
    const size_t itemCount = 0u)
{
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin).count();
    std::ostringstream message;
    message << "[AssetDatabase] Targeted refresh " << phase << " took " << elapsedMs << " ms";
    if (itemCount != 0u)
        message << " for " << itemCount << " items";
    NLS_LOG_INFO(message.str());
}

std::string ToLower(std::string value)
{
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const unsigned char character)
        {
            return static_cast<char>(std::tolower(character));
        });
    return value;
}

bool CaseInsensitiveMatch(const std::string& lhs, const std::string& rhs)
{
    return ToLower(lhs) == ToLower(rhs);
}

std::vector<std::string> SplitList(const std::string& text)
{
    std::vector<std::string> values;
    std::stringstream stream(text);
    std::string value;
    while (std::getline(stream, value, ';'))
    {
        if (!value.empty())
            values.push_back(value);
    }

    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
    return values;
}

std::string JoinList(std::vector<std::string> values)
{
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());

    std::string joined;
    for (const auto& value : values)
    {
        if (value.empty())
            continue;
        if (!joined.empty())
            joined.push_back(';');
        joined += value;
    }
    return joined;
}

std::string FileStamp(const std::filesystem::path& path)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error)
        return {};

    error.clear();
    const auto writeTime = std::filesystem::last_write_time(path, error);
    if (error)
        return {};

    const auto writeTimeTicks = static_cast<std::intmax_t>(writeTime.time_since_epoch().count());
    return std::to_string(size) + ":" + std::to_string(writeTimeTicks);
}

std::string SourceFileContentHash(const std::filesystem::path& path)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    ++SourceFileContentHashReadCountForTestingStorage();
#endif

    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream)
        return {};

    const auto endPosition = stream.tellg();
    if (endPosition == std::streampos(-1))
        return {};
    const auto fileSize = static_cast<std::streamoff>(endPosition);
    if (fileSize < 0 || static_cast<uintmax_t>(fileSize) > static_cast<uintmax_t>((std::numeric_limits<size_t>::max)()) || static_cast<uintmax_t>(fileSize) > static_cast<uintmax_t>((std::numeric_limits<std::streamsize>::max)()))
    {
        return {};
    }

    std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
    stream.seekg(0, std::ios::beg);
    if (!stream)
        return {};
    if (!bytes.empty())
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (stream.gcount() != static_cast<std::streamsize>(bytes.size()))
        return {};
    return NLS::Core::ComputeSerializedFilePayloadHash(bytes);
}

std::string AssetMetaStamp(
    const std::filesystem::path& metaPath,
    const NLS::Core::AssetMeta& meta)
{
    if (meta.assetType == NLS::Core::AssetType::ModelScene)
        return NLS::Core::ComputeModelImportSettingsFingerprint(meta);
    auto stamp = FileStamp(metaPath);
    if (!stamp.empty())
        return stamp;
    return "guid:" + meta.id.ToString();
}

std::string ParentEditorAssetPath(const std::string& assetPath)
{
    return NormalizeEditorAssetPath(std::filesystem::path(assetPath).parent_path());
}

bool IsProjectOverrideAllowedForReadOnlyAlias(const std::string& editorAssetPath)
{
    return editorAssetPath.rfind("Assets/Engine/Shaders/", 0u) == 0u;
}

bool IsDependencyKindAssetReference(const NLS::Core::AssetDependencyKind kind)
{
    return NLS::Core::IsAssetDependencyReferenceKind(kind);
}

bool IsStampDependencyKind(const NLS::Core::AssetDependencyKind kind)
{
    using NLS::Core::AssetDependencyKind;
    return kind == AssetDependencyKind::SourceFileHash || kind == AssetDependencyKind::PathToGuidMapping;
}

std::vector<NLS::Core::AssetDependencyRecord> BuildNativeAssetManifestDependencies(
    std::string editorAssetPath,
    std::string editorMetaPath,
    const std::filesystem::path& absolutePath,
    const std::filesystem::path& metaPath,
    const NLS::Core::AssetMeta& meta,
    const std::string& editorTarget = "editor",
    std::string sourceContentHash = {})
{
    if (sourceContentHash.empty())
        sourceContentHash = SourceFileContentHash(absolutePath);

    editorAssetPath = NormalizeEditorAssetPath(std::move(editorAssetPath));
    editorMetaPath = NormalizeEditorAssetPath(std::move(editorMetaPath));
    std::vector<NLS::Core::AssetDependencyRecord> result{
        {NLS::Core::AssetDependencyKind::SourceFileHash,
         std::move(editorAssetPath),
         std::move(sourceContentHash)},
        {NLS::Core::AssetDependencyKind::PathToGuidMapping,
         std::move(editorMetaPath),
         AssetMetaStamp(metaPath, meta)},
        {NLS::Core::AssetDependencyKind::ImporterVersion,
         meta.importerId,
         std::to_string(meta.importerVersion)},
        {NLS::Core::AssetDependencyKind::BuildTarget,
         editorTarget,
         editorTarget}};
    if (NLS::Core::ServiceLocator::Contains<NLS::Core::PluginContentRoots>())
        for (const auto& root : NLS::Core::ServiceLocator::Get<NLS::Core::PluginContentRoots>().roots)
        {
            const auto relative = absolutePath.lexically_relative(root.physicalPath);
            if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
                continue;
            for (const auto& input : root.importInputs)
                result.push_back({NLS::Core::AssetDependencyKind::SourceFileHash, input.generic_string(), SourceFileContentHash(input)});
        }
    return result;
}

template<typename Dependencies>
void AddNativeAssetManifestDependencies(
    Dependencies& dependencies,
    std::string editorAssetPath,
    std::string editorMetaPath,
    const std::filesystem::path& absolutePath,
    const std::filesystem::path& metaPath,
    const NLS::Core::AssetMeta& meta,
    const std::string& editorTarget = "editor",
    std::string sourceContentHash = {})
{
    for (auto dependency : BuildNativeAssetManifestDependencies(
             std::move(editorAssetPath),
             std::move(editorMetaPath),
             absolutePath,
             metaPath,
             meta,
             editorTarget,
             std::move(sourceContentHash)))
    {
        const auto exists = std::any_of(
            dependencies.begin(),
            dependencies.end(),
            [&dependency](const NLS::Core::AssetDependencyRecord& existing)
            {
                return existing.kind == dependency.kind && existing.value == dependency.value && existing.hashOrVersion == dependency.hashOrVersion;
            });
        if (!exists)
            dependencies.push_back(std::move(dependency));
    }
}

NLS::Core::AssetDependencyRecord BuildShaderCompilerToolchainDependency()
{
    return {
        NLS::Core::AssetDependencyKind::PostprocessorVersion,
        kShaderCompilerToolchainDependencyName,
        NLS::Render::BuildShaderCompilerToolchainDependencyFingerprint()};
}

bool HasDependency(
    const NLS::Core::ArtifactManifest& manifest,
    const NLS::Core::AssetDependencyKind kind,
    const std::string_view value,
    const std::string_view hashOrVersion)
{
    return std::any_of(
        manifest.dependencies.begin(),
        manifest.dependencies.end(),
        [kind, value, hashOrVersion](const NLS::Core::AssetDependencyRecord& dependency)
        {
            return dependency.kind == kind && dependency.value == value && dependency.hashOrVersion == hashOrVersion;
        });
}

uint32_t SerializedFileSchemaVersionForSnapshotType(
    const NLS::Core::ArtifactType artifactType)
{
    switch (artifactType)
    {
        case NLS::Core::ArtifactType::Mesh:
            return 3u;
        case NLS::Core::ArtifactType::Texture:
            return 4u;
        case NLS::Core::ArtifactType::Material:
        case NLS::Core::ArtifactType::Prefab:
        case NLS::Core::ArtifactType::Shader:
        case NLS::Core::ArtifactType::Scene:
        case NLS::Core::ArtifactType::Audio:
        case NLS::Core::ArtifactType::Skeleton:
        case NLS::Core::ArtifactType::Skin:
        case NLS::Core::ArtifactType::AnimationClip:
        case NLS::Core::ArtifactType::MorphTarget:
        case NLS::Core::ArtifactType::Model:
        case NLS::Core::ArtifactType::Unknown:
        case NLS::Core::ArtifactType::Count:
            return 1u;
    }
    return 1u;
}

std::string ReadSubAssetDisplayNameFromArtifact(
    const std::string& artifactPath,
    const NLS::Core::ArtifactType artifactType)
{
    if (artifactPath.empty())
        return {};

    const auto prefix = NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
        artifactPath,
        artifactType,
        SerializedFileSchemaVersionForSnapshotType(artifactType),
        0u,
        64u * 1024u);
    if (!prefix.has_value())
        return {};
    return prefix->metadata.displayName;
}

bool SubAssetKeyNeedsDisplayNameProbe(const std::string& subAssetKey)
{
    const auto separator = subAssetKey.find(':');
    auto name = separator == std::string::npos || separator + 1u >= subAssetKey.size() ? subAssetKey : subAssetKey.substr(separator + 1u);
    const auto slash = name.find_last_of("/\\");
    if (slash != std::string::npos && slash + 1u < name.size())
        name = name.substr(slash + 1u);
    return name.empty() || std::all_of(name.begin(), name.end(), [](const unsigned char ch)
                                       { return std::isdigit(ch) != 0; });
}

std::string ReadSubAssetDisplayNameForSnapshot(
    const NLS::Core::ImportedArtifact& artifact)
{
    if (!artifact.displayName.empty())
        return artifact.displayName;
    if (!SubAssetKeyNeedsDisplayNameProbe(artifact.subAssetKey))
        return {};
    return ReadSubAssetDisplayNameFromArtifact(artifact.artifactPath, artifact.artifactType);
}

bool ParseModelTextureMappingDependencyValue(
    const std::string& value,
    std::string& query,
    std::string& mode);

std::vector<const NLS::Core::ImportedArtifact*> FindTextureArtifactsForMapping(
    const NLS::Core::ArtifactManifest& manifest,
    const std::string& targetPlatform)
{
    std::vector<const NLS::Core::ImportedArtifact*> matches;
    for (const auto& artifact : manifest.subAssets)
    {
        if (artifact.artifactType != NLS::Core::ArtifactType::Texture)
            continue;
        if (artifact.targetPlatform == targetPlatform)
            matches.insert(matches.begin(), &artifact);
        else
            matches.push_back(&artifact);
    }
    return matches;
}

bool ShouldPublishKnownCurrentManifestSnapshotForAssetType(
    const NLS::Core::AssetType assetType)
{
    const auto* descriptor = NLS::Core::FindAssetTypeDescriptor(assetType);
    return descriptor != nullptr && descriptor->Has(NLS::Core::AssetTypeCapability::Compile) && descriptor->Has(NLS::Core::AssetTypeCapability::RuntimeLoad);
}

bool HasCurrentPhysicsCookingDependency(const NLS::Core::ArtifactManifest& manifest, NLS::Core::AssetType type)
{
    if (type != NLS::Core::AssetType::PhysicsMaterial && type != NLS::Core::AssetType::CollisionMesh && type != NLS::Core::AssetType::PhysicsShape)
        return true;
    return std::any_of(manifest.dependencies.begin(), manifest.dependencies.end(), [](const auto& dependency)
                       { return dependency.kind == NLS::Core::AssetDependencyKind::PostprocessorVersion && dependency.value == "nullus-physics-cooking" && dependency.hashOrVersion == NLS::Engine::PhysicsCookingFingerprint(); });
}
bool HasCurrentExternalTextureBuildPipelineDependency(
    const NLS::Core::ArtifactManifest& manifest,
    const NLS::Core::AssetType assetType)
{
    const bool requiresCurrentTexturePipeline = assetType == NLS::Core::AssetType::Texture;
    if (!requiresCurrentTexturePipeline && assetType != NLS::Core::AssetType::ModelScene)
        return true;

    const bool hasTextureArtifact = std::any_of(
        manifest.subAssets.begin(),
        manifest.subAssets.end(),
        [](const NLS::Core::ImportedArtifact& artifact)
        {
            return artifact.artifactType == NLS::Core::ArtifactType::Texture;
        });
    const bool hasProjectTextureMappingDependency = std::any_of(
        manifest.dependencies.begin(),
        manifest.dependencies.end(),
        [](const NLS::Core::AssetDependencyRecord& dependency)
        {
            if (dependency.kind != NLS::Core::AssetDependencyKind::PathToGuidMapping)
                return false;

            std::string query;
            std::string mode;
            return ParseModelTextureMappingDependencyValue(dependency.value, query, mode);
        });
    if (!requiresCurrentTexturePipeline && !hasTextureArtifact && !hasProjectTextureMappingDependency)
        return true;

    return HasDependency(
        manifest,
        NLS::Core::AssetDependencyKind::PostprocessorVersion,
        NLS::Core::kExternalTextureBuildPipelineDependencyName,
        std::to_string(NLS::Core::kExternalTextureBuildPipelineVersion));
}

bool ParseModelTextureMappingDependencyValue(
    const std::string& value,
    std::string& query,
    std::string& mode)
{
    constexpr std::string_view prefix = "project|";
    if (value.rfind(prefix.data(), 0u) != 0u)
        return false;

    const auto payload = value.substr(prefix.size());
    const auto separator = payload.rfind('|');
    if (separator == std::string::npos)
        return false;

    query = payload.substr(0u, separator);
    mode = payload.substr(separator + 1u);
    return !query.empty() && (mode == "source-path" || mode == "name-search");
}

std::filesystem::path ResolvePhysicalArtifactFileInsideRoot(
    const std::filesystem::path& artifactRoot,
    const std::filesystem::path& rawPath)
{
    if (artifactRoot.empty() || rawPath.empty())
        return {};
    if (!NLS::Core::IsArtifactStorageFileName(rawPath.filename().generic_string()))
        return {};

    auto relativePath = rawPath.lexically_normal();
    if (relativePath.is_absolute() || relativePath.has_root_name() || relativePath.has_root_directory())
        return {};
    const auto libraryIt = std::find(relativePath.begin(), relativePath.end(), std::filesystem::path("Library"));
    if (libraryIt != relativePath.end())
    {
        std::filesystem::path libraryRelative;
        for (auto it = libraryIt; it != relativePath.end(); ++it)
            libraryRelative /= *it;
        relativePath = std::move(libraryRelative);
    }

    const auto startsWithLibrary = !relativePath.empty() && *relativePath.begin() == std::filesystem::path("Library");
    const auto artifactsPrefix = std::filesystem::path("Library") / "Artifacts";
    std::filesystem::path candidate;
    auto prefixIt = artifactsPrefix.begin();
    auto pathIt = relativePath.begin();
    for (; prefixIt != artifactsPrefix.end() && pathIt != relativePath.end() && *prefixIt == *pathIt; ++prefixIt, ++pathIt)
    {
    }
    if (prefixIt == artifactsPrefix.end())
    {
        std::filesystem::path artifactRelative;
        for (; pathIt != relativePath.end(); ++pathIt)
            artifactRelative /= *pathIt;
        candidate = NLS::Core::NormalizeAssetPath(artifactRoot / artifactRelative);
    }
    else if (relativePath.parent_path().empty())
    {
        candidate = NLS::Core::NormalizeAssetPath(artifactRoot / relativePath);
    }
    else if (!startsWithLibrary && NLS::Core::IsContentStorageArtifactPath(relativePath.generic_string()))
    {
        auto pathIt = relativePath.begin();
        if (pathIt != relativePath.end() && *pathIt == std::filesystem::path("Artifacts"))
            ++pathIt;

        std::filesystem::path artifactRelative;
        for (; pathIt != relativePath.end(); ++pathIt)
            artifactRelative /= *pathIt;

        candidate = NLS::Core::NormalizeAssetPath(artifactRoot / artifactRelative);
    }
    else
    {
        return {};
    }
    if (candidate.empty() || !IsPhysicalRegularFileInsideEditorAssetRoot(candidate, artifactRoot))
    {
        return {};
    }
    return candidate;
}

bool HasCurrentShaderCompilerToolchainDependency(
    const NLS::Core::ArtifactManifest& manifest,
    const NLS::Core::AssetType assetType)
{
    if (assetType != NLS::Core::AssetType::Shader && assetType != NLS::Core::AssetType::ShaderGraph && assetType != NLS::Core::AssetType::VfxSystem)
        return true;

    const auto dependency = BuildShaderCompilerToolchainDependency();
    return HasDependency(
        manifest,
        dependency.kind,
        dependency.value,
        dependency.hashOrVersion);
}

std::filesystem::path ResolvePhysicalArtifactFileFromLibraryPath(
    const EditorAssetRoot& root,
    const std::filesystem::path& rawPath)
{
    const auto artifactRoot = GetEditorAssetRootLibraryPath(root) / "Artifacts";
    auto artifactPath = ResolvePhysicalArtifactFileInsideRoot(artifactRoot, rawPath);
    if (!artifactPath.empty() || rawPath.is_absolute())
        return artifactPath;

    return ResolvePhysicalArtifactFileInsideRoot(
        artifactRoot,
        GetEditorAssetRootLibraryPath(root).parent_path() / rawPath);
}

std::filesystem::path ResolveManifestStampDependencyPath(
    const std::vector<EditorAssetRoot>& roots,
    const NLS::Core::SourceAssetRecord& record,
    const std::string& dependencyValue,
    const bool preferEditorAssetPath)
{
    const auto* root = FindEditorAssetRootForAbsolutePath(roots, record.absolutePath);
    if (!root)
        return {};

    const auto rootRelativePath = ResolveEditorManifestDependencyPath(root->path, dependencyValue);
    std::error_code rootRelativeError;
    if (rootRelativePath.has_value() && NLS::Core::FilesystemQuery::IsRegularFile(*rootRelativePath).value && IsPathInsideEditorAssetRoot(*rootRelativePath, root->path) && IsPhysicalPathInsideEditorAssetRoot(*rootRelativePath, root->path))
    {
        return *rootRelativePath;
    }

    if (preferEditorAssetPath)
    {
        auto dependencyPath = ResolveEditorAssetPath(roots, dependencyValue);
        if (!dependencyPath.empty())
            return dependencyPath;

        const auto primaryMetaPath = NormalizeEditorAssetPath(ToEditorAssetPath(roots, record.metaPath));
        if (record.readOnly && root->readOnly && !primaryMetaPath.empty() && NormalizeEditorAssetPath(dependencyValue) == primaryMetaPath)
        {
            std::error_code statusError;
            const auto metaStatus = std::filesystem::symlink_status(record.metaPath, statusError);
            if (statusError)
                return {};
            if (metaStatus.type() == std::filesystem::file_type::not_found)
                return record.metaPath;
            // `!is_regular_file(...) || statusError` collapses into `.value`: both a non-match and a failed query
            // make it false. statusError was already checked and cleared above, so nothing stale rides along.
            if (!NLS::Core::FilesystemQuery::IsRegularFile(record.metaPath).value || !IsPathInsideEditorAssetRoot(record.metaPath, root->path) || !IsPhysicalPathInsideEditorAssetRoot(record.metaPath, root->path))
            {
                return {};
            }
            return record.metaPath;
        }
    }

    if (!preferEditorAssetPath)
    {
        auto dependencyPath = ResolveEditorAssetPath(roots, dependencyValue);
        if (!dependencyPath.empty())
            return dependencyPath;
    }

    return {};
}

bool HasErrors(const NLS::Core::AssetDiagnostics& diagnostics)
{
    return std::any_of(
        diagnostics.begin(),
        diagnostics.end(),
        [](const NLS::Core::AssetDiagnostic& diagnostic)
        {
            return diagnostic.severity == NLS::Core::AssetDiagnosticSeverity::Error;
        });
}

std::vector<uint8_t> ReadBinaryFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream)
        return {};

    const auto endPosition = stream.tellg();
    if (endPosition == std::streampos(-1))
        return {};
    const auto fileSize = static_cast<std::streamoff>(endPosition);
    if (fileSize < 0 || static_cast<uintmax_t>(fileSize) > static_cast<uintmax_t>((std::numeric_limits<size_t>::max)()) || static_cast<uintmax_t>(fileSize) > static_cast<uintmax_t>((std::numeric_limits<std::streamsize>::max)()))
    {
        return {};
    }

    std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
    stream.seekg(0, std::ios::beg);
    if (!stream)
        return {};
    if (!bytes.empty())
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (stream.gcount() != static_cast<std::streamsize>(bytes.size()))
        return {};
    return bytes;
}

NLS::Cook::CookOptions EditorCookOptions(
    const EditorAssetRoot& root,
    const NLS::Core::AssetMeta& meta,
    const std::filesystem::path& artifactRoot,
    const std::filesystem::path& stagingRoot,
    const std::filesystem::path& databasePath,
    const bool force = false)
{
    NLS::Cook::CookOptions options;
    options.projectRoot = root.path.parent_path();
    options.assetsRoot = root.path;
    if (root.readOnly && root.identityNamespace.starts_with("nullus-engine-asset:") && !root.libraryPath.empty())
    {
        options.projectRoot = root.libraryPath.parent_path();
        options.assetsRoot = options.projectRoot / "Assets";
    }
    options.artifactRoot = artifactRoot;
    options.stagingRoot = stagingRoot;
    options.artifactDatabasePath = databasePath;
    options.force = force;
    options.target.artifactPlatform = NLS::Core::ResolveArtifactTargetPlatform(meta.assetType);
#if defined(__APPLE__)
    options.target.platform = "macos";
#elif !defined(_WIN32)
    options.target.platform = "linux";
#endif
#if defined(_M_ARM64) || defined(__aarch64__)
    options.target.architecture = "arm64";
#endif
    options.target.graphicsBackend = "editor";
    options.target.shaderTarget = "editor";
    return options;
}

// Standalone texture assets carry no material-channel metadata, so the
// intended usage has to come from the conventional file-name suffix that model
// exporters emit. Without this every standalone texture is treated as default
// color, which silently encodes normal maps as sRGB BC1 instead of BC5.
bool IsSingleEditorAssetName(const std::string& name)
{
    if (name.empty())
        return false;

    const auto path = std::filesystem::path(name);
    if (path.is_absolute() || path.has_parent_path() || path.filename().generic_string() != name)
        return false;

    for (const auto& part : path)
    {
        if (part == "." || part == "..")
            return false;
    }
    return true;
}

struct SearchFilter
{
    std::string name;
    std::string type;
    std::string label;
};

SearchFilter ParseSearchFilter(const std::string& filter)
{
    SearchFilter parsed;
    std::stringstream stream(filter);
    std::string token;
    while (stream >> token)
    {
        const auto colon = token.find(':');
        if (colon == std::string::npos)
        {
            parsed.name = ToLower(token);
            continue;
        }

        const auto key = ToLower(token.substr(0u, colon));
        const auto value = ToLower(token.substr(colon + 1u));
        if (key == "name")
            parsed.name = value;
        else if (key == "type")
            parsed.type = value;
        else if (key == "label")
            parsed.label = value;
    }
    return parsed;
}

bool IsPathInSearchFolders(
    const std::string& assetPath,
    const std::vector<std::string>& searchInFolders)
{
    if (searchInFolders.empty())
        return true;

    for (const auto& folder : searchInFolders)
    {
        const auto normalizedFolder = NormalizeEditorAssetPath(folder);
        if (assetPath == normalizedFolder || assetPath.find(normalizedFolder + "/") == 0u)
            return true;
    }
    return false;
}

bool ContainsLower(std::string value, const std::string& needle)
{
    return ToLower(std::move(value)).find(needle) != std::string::npos;
}

std::string ToArtifactTypeKey(const NLS::Core::ArtifactType type)
{
    const auto name = NLS::Core::ArtifactSchemaName(type);
    return name[0] == '\0' ? "asset" : name;
}

bool IsContentStorageArtifact(const NLS::Core::ImportedArtifact& artifact)
{
    return NLS::Core::IsContentStorageArtifactPath(artifact.artifactPath);
}

NLS::Core::ArtifactManifest FilterContentStorageArtifacts(
    NLS::Core::ArtifactManifest manifest)
{
    manifest.subAssets.erase(
        std::remove_if(
            manifest.subAssets.begin(),
            manifest.subAssets.end(),
            [](const NLS::Core::ImportedArtifact& artifact)
            {
                return !IsContentStorageArtifact(artifact);
            }),
        manifest.subAssets.end());
    return manifest;
}

} // namespace

NLS::Core::ArtifactWriteResult WriteTransientArtifacts(
    const std::filesystem::path& projectRoot, const NLS::Core::ArtifactWriteRequest& request)
{
    const auto artifactRoot = std::filesystem::absolute(projectRoot / "Library" / "Artifacts").lexically_normal();
    const auto stagingRoot = std::filesystem::absolute(projectRoot / "Library" / "Staging" / ("transient-" + NLS::Guid::New().ToString())).lexically_normal();
    std::lock_guard publishLock(NLS::Core::ArtifactDatabasePathMutex(artifactRoot));
    return NLS::Core::ArtifactWriter(stagingRoot, artifactRoot).WriteAndCommit(request, nullptr);
}

std::shared_ptr<const EditorAssetSnapshotIndex> BuildValidatedEditorAssetSnapshotIndex(
    std::vector<EditorAssetSnapshot> assets)
{
    auto snapshotIndex = std::make_shared<EditorAssetSnapshotIndex>();
    snapshotIndex->assets.reserve(assets.size());
    snapshotIndex->assetIndexByCanonicalSourcePath.reserve(assets.size());

    std::vector<std::string> canonicalPaths;
    canonicalPaths.reserve(assets.size());
    std::unordered_map<std::string, size_t> canonicalPathCounts;
    canonicalPathCounts.reserve(assets.size());
    for (const auto& snapshot : assets)
    {
        const auto canonicalPath = NormalizeEditorProjectAssetPath(snapshot.sourceAssetPath);
        canonicalPaths.push_back(canonicalPath);
        if (!canonicalPath.empty())
            ++canonicalPathCounts[canonicalPath];
    }

    bool rejectedSource = false;
    const auto rejectSource = [&](std::string code, std::string context, std::string message)
    {
        rejectedSource = true;
        if (snapshotIndex->diagnostic.code.empty())
        {
            snapshotIndex->diagnostic = {
                std::move(code),
                std::move(context),
                std::move(message)};
        }
    };

    for (size_t inputIndex = 0u; inputIndex < assets.size(); ++inputIndex)
    {
        auto& snapshot = assets[inputIndex];
        const auto& canonicalPath = canonicalPaths[inputIndex];
        if (canonicalPath.empty())
        {
            rejectSource(
                "asset-snapshot-invalid-source-path",
                snapshot.sourceAssetPath,
                "Snapshot source path is not a canonical Assets path.");
            continue;
        }

        if (!snapshot.assetId.IsValid())
        {
            rejectSource(
                "asset-snapshot-invalid-asset-id",
                canonicalPath,
                "Snapshot source asset has an invalid authoritative AssetId.");
            continue;
        }

        std::unordered_set<std::string> subAssetKeys;
        subAssetKeys.reserve(snapshot.subAssets.size());
        bool invalidSubAsset = false;
        for (const auto& subAsset : snapshot.subAssets)
        {
            if (subAsset.subAssetKey.empty())
            {
                rejectSource(
                    "asset-snapshot-empty-sub-asset-key",
                    canonicalPath,
                    "Snapshot source contains a sub-asset with an empty key.");
                invalidSubAsset = true;
                break;
            }
            if (!subAssetKeys.emplace(subAsset.subAssetKey).second)
            {
                rejectSource(
                    "asset-snapshot-duplicate-sub-asset-key",
                    canonicalPath + "#" + subAsset.subAssetKey,
                    "Snapshot source contains a duplicate sub-asset key.");
                invalidSubAsset = true;
                break;
            }
        }
        if (invalidSubAsset)
            continue;

        if (canonicalPathCounts[canonicalPath] > 1u)
        {
            rejectSource(
                "asset-snapshot-duplicate-source-path",
                canonicalPath,
                "Snapshot index contains a duplicate canonical source path.");
            continue;
        }

        snapshot.sourceAssetPath = canonicalPath;
        snapshotIndex->assetIndexByCanonicalSourcePath.emplace(
            canonicalPath,
            snapshotIndex->assets.size());
        snapshotIndex->assets.push_back(std::move(snapshot));
    }

    if (rejectedSource && snapshotIndex->assets.empty())
        snapshotIndex->status = EditorAssetSnapshotStatus::Error;

    return snapshotIndex;
}

namespace AssetDatabase
{
namespace
{
using ImportedSources = NLS::Core::ImportedAssetDB::Publication;

struct PendingImportedPrefabPreviewRegistration
{
    std::filesystem::path projectRoot;
    NLS::Core::AssetId assetId;
    std::string sourceAssetPath;
    std::string prefabSubAssetKey;
    std::string artifactPath;
};

struct State
{
    std::recursive_mutex operationMutex;
    std::vector<EditorAssetRoot> roots;
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor;
    ImportMode importMode = ImportMode::Eager;
    std::shared_ptr<ResidentPrefabPreviewRegistry> previewRegistry;
    std::shared_ptr<const NLS::Core::SourceAssetDBRefreshResult> sources = std::make_shared<const NLS::Core::SourceAssetDBRefreshResult>();
    NLS::Core::AssetDiagnostics diagnostics;
    std::mutex diagnosticsMutex;
    std::shared_ptr<const EditorSourceAliases> sourceAliases = std::make_shared<const EditorSourceAliases>();
    std::shared_ptr<ImportedSources> importedAssets;
    std::shared_ptr<const AssetDatabasePublishedState> publishedState;
    std::shared_ptr<const uint8_t> currentStateIdentity = std::make_shared<const uint8_t>(0u);
    std::shared_ptr<const uint8_t> publishedStateIdentity;
    std::recursive_mutex manifestMutex;
    NLS::Core::AssetImportManager imports;
};

using Mount = std::tuple<std::filesystem::path, bool, std::filesystem::path, std::filesystem::path, std::string>;
using Key = std::pair<AssetDatabaseAccessMode, std::vector<Mount>>;

struct Registry
{
    Registry()
    {
        (void)NLS::Engine::PersistentManager::Acquire();
        (void)NLS::Core::ImporterRegistry::Instance();
    }

    std::mutex mutex;
    std::map<Key, std::shared_ptr<State>> databases;
    std::map<Key, std::map<std::pair<Core::AssetId, std::string>, GeneratedPrefabState>> generatedPrefabs;
    std::shared_ptr<State> current;
    std::mutex scannerMutex;
    std::shared_ptr<NLS::Core::SourceAssetScanner> scanner;
};

Registry& GetRegistry()
{
    static Registry state;
    return state;
}

Key MakeKey(std::span<const EditorAssetRoot> roots, AssetDatabaseAccessMode mode)
{
    Key key;
    key.first = mode;
    key.second.reserve(roots.size());
    for (const auto& root : roots)
    {
        if (root.path.empty())
            continue;
        auto path = NLS::Core::NormalizeAssetPath(root.path);
        if (path.empty() || path == path.root_path())
            continue;
        auto library = root.libraryPath.empty() ? path / "Library" : NLS::Core::NormalizeAssetPath(root.libraryPath);
        key.second.emplace_back(std::move(path), root.readOnly, NormalizeEditorAssetPath(root.mountPath), std::move(library), root.identityNamespace);
    }
    return key;
}

std::shared_ptr<State> FindState(AssetRoots roots, AssetDatabaseAccessMode mode, bool create = true)
{
    auto& registry = GetRegistry();
    const std::lock_guard lock(registry.mutex);
    if (!roots)
        return mode == AssetDatabaseAccessMode::Editor ? registry.current : nullptr;

    auto key = MakeKey(*roots, mode);
    const auto found = registry.databases.find(key);
    if (found != registry.databases.end())
        return found->second;
    if (!create)
        return nullptr;

    auto state = std::make_shared<State>();
    state->mode = mode;
    state->roots.reserve(key.second.size());
    for (const auto& root : *roots)
    {
        if (root.path.empty())
            continue;
        auto mount = root;
        mount.path = NLS::Core::NormalizeAssetPath(mount.path);
        if (mount.path.empty() || mount.path == mount.path.root_path())
            continue;
        mount.mountPath = NormalizeEditorAssetPath(mount.mountPath);
        if (!mount.libraryPath.empty())
            mount.libraryPath = NLS::Core::NormalizeAssetPath(mount.libraryPath);
        state->roots.push_back(std::move(mount));
    }
    state->importedAssets = std::make_shared<ImportedSources>();
    registry.databases.emplace(std::move(key), state);
    return state;
}

// A parallel batch shares the coordinator's lock across all of its workers.
thread_local std::unique_lock<std::recursive_mutex>* currentOperationLock = nullptr;

template<typename Operation>
auto WithState(AssetRoots roots, AssetDatabaseAccessMode mode, Operation&& operation, bool parallelBatch = false)
{
    using Result = std::invoke_result_t<Operation, State&>;
    const auto project = FindState(roots, mode);
    if (!project)
    {
        if constexpr (std::is_void_v<Result>)
            return;
        else
            return Result{};
    }
    std::unique_lock lock(project->operationMutex);
    struct RestoreOperation
    {
        std::unique_lock<std::recursive_mutex>* previous;
        ~RestoreOperation() { currentOperationLock = previous; }
    } restore{currentOperationLock};
    currentOperationLock = parallelBatch ? nullptr : &lock;
    return operation(*project);
}

void ReportImportProgress(State& dbState, ImportProgressTracker& tracker, ImportJobId job, ImportPhase phase, double progress, std::string message)
{
    auto* lock = currentOperationLock;
    if (!lock || lock->mutex() != &dbState.operationMutex || !lock->owns_lock())
    {
        tracker.ReportProgress(job, phase, progress, std::move(message));
        return;
    }

    // A subscriber can join an import on another thread for this same project.
    struct Relock
    {
        std::unique_lock<std::recursive_mutex>& lock;
        ~Relock() { lock.lock(); }
    };
    lock->unlock();
    const Relock relock{*lock};
    tracker.ReportProgress(job, phase, progress, std::move(message));
}

std::shared_ptr<NLS::Core::SourceAssetScanner> GetScanner()
{
    auto& state = GetRegistry();
    const std::lock_guard lock(state.scannerMutex);
    if (!state.scanner)
        state.scanner = std::make_shared<NLS::Core::SourceAssetScanner>();
    return state.scanner;
}

bool Refresh(State& dbState);
bool RefreshKnownSourceAssets(State& dbState, std::span<const std::filesystem::path> absoluteAssetPaths);
bool ImportAsset(State& dbState, const std::string& assetPath);
bool ImportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker);
bool ImportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker, size_t batchTotalAssets);
bool ReimportAsset(State& dbState, const std::string& assetPath);
bool ReimportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker);
bool ReimportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker, size_t batchTotalAssets);
bool ReimportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker, ImportJobId existingJob);
bool ReimportAssetFromCurrentDatabase(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker, size_t batchTotalAssets);
bool ImportAssetFromCurrentDatabase(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker, size_t batchTotalAssets);
bool ImportAssetsFromCurrentDatabase(State& dbState, std::span<const std::string> assetPaths, ImportProgressTracker& progressTracker, bool forceReimport, size_t batchTotalAssets);
void BeginArtifactDatabaseFlushBatch(State& dbState);
bool EndArtifactDatabaseFlushBatch(State& dbState);
bool PrepareAssetImport(State& dbState, const std::string& assetPath, PreparedAssetImport& prepared);
bool CommitPreparedAssetImport(State& dbState, PreparedAssetImport& prepared);
bool AbortPreparedAssetImport(State& dbState, PreparedAssetImport& prepared);
void StartAssetEditing(State& dbState);
bool StopAssetEditing(State& dbState);
std::string AssetPathToGUIDImpl(auto& dbState, const std::string& assetPath);
std::string GUIDToAssetPathImpl(auto& dbState, const std::string& guid);
std::optional<AssetDatabaseRecord> LoadMainAssetAtPathImpl(auto& dbState, const std::string& assetPath);
std::vector<AssetDatabaseRecord> LoadAllAssetsAtPathImpl(auto& dbState, const std::string& assetPath);
std::optional<AssetDatabaseRecord> LoadSubAssetAtPath(State& dbState, const std::string& assetPath, const std::string& subAssetKey);
std::filesystem::path ResolveArtifactPathAtPathImpl(auto& dbState, const std::string& assetPath, const std::string& subAssetKey);
std::optional<NLS::Engine::PrefabArtifact> LoadPrefabArtifactAtPath(State& dbState, const std::string& assetPath, const std::string& subAssetKey);
bool MoveAsset(State& dbState, const std::string& sourceAssetPath, const std::string& destinationAssetPath);
bool RenameAsset(State& dbState, const std::string& assetPath, const std::string& newName);
bool CopyAsset(State& dbState, const std::string& sourceAssetPath, const std::string& destinationAssetPath);
bool DeleteAsset(State& dbState, const std::string& assetPath);
std::string CreateFolder(State& dbState, const std::string& parentFolder, const std::string& folderName);
bool IsValidFolder(State& dbState, const std::string& assetPath);
std::string GenerateUniqueAssetPath(State& dbState, const std::string& desiredAssetPath);
void AddArtifactManifest(State& dbState, NLS::Core::ArtifactManifest manifest);
std::optional<NLS::Core::ArtifactManifest> PublishDistanceFieldArtifactPatch(State& dbState, const std::string& assetPath, const std::string& expectedSourceIdentity, const std::string& expectedImportSettings, const std::map<std::string, std::string>& expectedDistanceFieldSettings, const std::vector<NLS::Core::ArtifactPayload>& payloads, const std::vector<std::string>& removedSubAssets, const NLS::Core::IArtifactWriteCancellation* cancellation = nullptr);
std::optional<NLS::Core::ArtifactManifest> GetArtifactManifestForAssetPath(auto& dbState, const std::string& assetPath);
struct RefreshInputs
{
    std::unordered_map<std::filesystem::path, std::string> sourceHashes;
    std::unordered_map<std::filesystem::path, NLS::Core::ImportedAssetDB> catalogs;
};
bool IsArtifactManifestCurrentForAssetPathImpl(State& dbState, const std::string& assetPath, bool startupCacheValidatedArtifacts = false, const RefreshInputs* refreshInputs = nullptr);
bool IsReadOnlyAssetPath(State& dbState, const std::string& assetPath);
bool IsArtifactManifestKnownCurrentForAssetPathImpl(auto& dbState, const std::string& assetPath);
std::shared_ptr<const AssetDatabasePublishedState> GetPublishedState(State& dbState);
std::optional<std::string> TryGetRootRelativeAssetPath(auto& dbState, const std::string& ownerAssetPath, const std::filesystem::path& path);
std::optional<std::string> TryGetCompilerRelativeAssetPath(auto& dbState, const std::string& ownerAssetPath, const std::filesystem::path& path);
std::vector<std::string> GetDependencies(State& dbState, const std::string& assetPath, bool recursive);
std::vector<std::string> FindAssets(State& dbState, const std::string& filter, const std::vector<std::string>& searchInFolders);
bool SetLabels(State& dbState, const std::string& assetPath, std::vector<std::string> labels);
std::vector<std::string> GetLabels(State& dbState, const std::string& assetPath);
std::vector<std::string> GetAllLabels(State& dbState);
bool SetAssetPackNameAndVariant(State& dbState, const std::string& assetPath, std::string packName, std::string packVariant);
std::optional<AssetPackMetadata> GetAssetPackNameAndVariant(State& dbState, const std::string& assetPath);
std::optional<std::string> TryGetEditorAssetPath(State& dbState, const std::filesystem::path& path);
std::vector<NLS::Engine::AssetPackBuildInput> GetAssetPackBuildInputs(State& dbState);
bool CreateAsset(State& dbState, const AssetObjectRecord& asset, const std::string& assetPath);
bool CreateTextAsset(State& dbState, const std::string& contents, const std::string& assetPath, NLS::Core::AssetId assetId = {});
bool AddObjectToAsset(State& dbState, const AssetObjectRecord& asset, const std::string& assetPath);
bool ExtractAsset(State& dbState, const AssetDatabaseRecord& asset, const std::string& destinationAssetPath);
bool Contains(State& dbState, const AssetDatabaseRecord& asset);
bool IsMainAsset(State& dbState, const AssetDatabaseRecord& asset);
bool IsSubAsset(State& dbState, const AssetDatabaseRecord& asset);
bool IsForeignAsset(State& dbState, const AssetDatabaseRecord& asset);
bool IsNativeAsset(State& dbState, const AssetDatabaseRecord& asset);
std::filesystem::path GetArtifactRootForAssetPathForTesting(State& dbState, const std::string& assetPath);
size_t GetQueuedImportCount(State& dbState);
size_t GetCompletedImportCount(State& dbState);
std::filesystem::path ResolveAssetPath(auto& dbState, const std::string& assetPath);
std::string ToEditorAssetPath(auto& dbState, const std::filesystem::path& absolutePath);
const NLS::Core::SourceAssetRecord* FindRecordByEditorAssetPath(auto& dbState, const std::string& assetPath);
NLS::Core::AssetId ParseAssetId(const std::string& guid);
std::optional<NLS::Core::AssetMeta> LoadMetaForPath(auto& dbState, const std::string& assetPath, bool* synthetic = nullptr);
bool SaveMetaForPath(State& dbState, const std::string& assetPath, NLS::Core::AssetMeta meta);
bool RefreshSourceDatabase(State& dbState, std::span<const std::filesystem::path> paths = {});
bool RefreshSingle(State& dbState, const std::string& assetPath, ImportProgressTracker* progressTracker = nullptr, ImportJobId existingJob = {}, bool refreshDatabase = true, bool force = false);
bool RefreshSingleInternal(State& dbState, const std::string& assetPath, ImportProgressTracker* progressTracker, ImportJobId existingJob, bool refreshDatabase, bool force, std::unordered_set<NLS::Core::AssetId>& dependencyStack);
std::filesystem::path ResolveArtifactPathForRecord(auto& dbState, const NLS::Core::SourceAssetRecord& record, const std::string& artifactPath);
std::filesystem::path GetArtifactRootForAssetPath(auto& dbState, const std::filesystem::path& absolutePath);
std::filesystem::path GetArtifactStagingRootForAssetPath(auto& dbState, const std::filesystem::path& absolutePath);
std::filesystem::path GetArtifactDatabasePathForAssetPath(auto& dbState, const std::filesystem::path& absolutePath);
void LoadPersistedArtifactManifests(State& dbState);
std::optional<NLS::Core::ArtifactManifest> LoadPersistedArtifactManifestForRecord(State& dbState, const NLS::Core::SourceAssetRecord& record);
void ValidateImportedSources(State& dbState, RefreshInputs& inputs);
bool IsArtifactManifestCurrentForAssetPathUncachedImpl(auto& dbState, const std::string& assetPath, bool startupCacheValidatedArtifacts, const RefreshInputs* refreshInputs = nullptr);
std::optional<std::string> ComputeModelTextureMappingDependencyFingerprint(auto& dbState, const std::string& dependencyValue, const std::string& targetPlatform);
ObjectReferencePickerAssetSnapshot BuildObjectReferencePickerAssetSnapshot(const std::string& assetPath, const NLS::Core::ArtifactManifest& manifest);
void PublishCurrentStateLocked(State& dbState);
bool SaveArtifactManifestForAssetPath(State& dbState, const std::filesystem::path& absolutePath, const NLS::Core::ArtifactManifest& manifest, bool deferFlush = false);
bool SaveArtifactDatabaseManifest(State& dbState, const NLS::Core::ArtifactManifest& manifest, bool deferFlush = false);
bool FlushPublications(State& dbState);
void PublishArtifactManifestToMemory(State& dbState, NLS::Core::ArtifactManifest manifest, bool markKnownCurrent = false);
std::string MakeSubAssetKey(const AssetObjectRecord& asset);
bool IsWritableAssetPath(State& dbState, const std::filesystem::path& absolutePath);
bool IsMutableAssetRecord(State& dbState, const std::string& assetPath);
void RebuildPathIndexes(State& dbState);
std::string EditorPathForId(auto& dbState, NLS::Core::AssetId id);
void AddDiagnostic(State& dbState, NLS::Core::AssetDiagnosticSeverity severity, std::string code, std::filesystem::path path, std::string message);
NLS::Core::AssetDiagnostics SnapshotDiagnostics(State& dbState);
void RecordImportActivity(State& dbState, const std::string& assetPath, bool succeeded, std::chrono::steady_clock::duration duration);
bool TryCookViaWorker(State& dbState, const NLS::Cook::CookOptions& options, const std::filesystem::path& absolutePath, const NLS::Core::AssetMeta& meta, NLS::Core::ImportedAssetDB& workingDatabase, ImportProgressTracker* progressTracker, const ImportJobId& job, NLS::Cook::CookSummary& summary);
const ImportedSources& PublishedSources(auto& dbState);
ImportedSources& MutablePublishedSources(State& dbState);
bool RejectRuntimeEditorApi(State& dbState, std::string apiName);
bool IsEditorMode(auto& dbState);
bool ImportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker* progressTracker, size_t batchTotalAssets = 1u, bool refreshDatabase = true);
bool ReimportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker* progressTracker, ImportJobId existingJob = {}, size_t batchTotalAssets = 1u, bool refreshDatabase = true);

bool Refresh(State& dbState)
{
    dbState.diagnostics.clear();
    if (!FlushPublications(dbState))
        return false;
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.Refresh");

    if (dbState.roots.empty())
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-root-missing",
                      {},
                      "Asset database needs at least one source root.");
        return false;
    }

    if (RefreshSourceDatabase(dbState))
        return true;

    {
        std::lock_guard manifestLock(dbState.manifestMutex);
        dbState.importedAssets = std::make_shared<ImportedSources>();
        PublishCurrentStateLocked(dbState);
    }
    (void)GetPublishedState(dbState);
    return false;
}

bool RefreshKnownSourceAssets(State& dbState, std::span<const std::filesystem::path> absoluteAssetPaths)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    LastKnownSourceRefreshAssetCountForTestingStorage() = absoluteAssetPaths.size();
#endif
    const auto refreshBegin = std::chrono::steady_clock::now();
    dbState.diagnostics.clear();
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.RefreshKnownSourceAssets");

    if (dbState.roots.empty())
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-root-missing",
                      {},
                      "Asset database needs at least one source root.");
        return false;
    }

    if (absoluteAssetPaths.empty())
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-known-source-assets-empty",
                      {},
                      "Known-source refresh needs at least one source asset path.");
        return false;
    }

    size_t sourceAssetPathCount = 0u;
    for (const auto& path : absoluteAssetPaths)
    {
        const auto normalizedPath = NLS::Core::NormalizeAssetPath(path);
        if (normalizedPath.empty() || NLS::Core::IsMetaFilePath(normalizedPath))
            continue;

        ++sourceAssetPathCount;
        if (FindEditorAssetRootForAbsolutePath(dbState.roots, normalizedPath) == nullptr)
        {
            AddDiagnostic(dbState,
                          NLS::Core::AssetDiagnosticSeverity::Error,
                          "assetdatabase-known-source-outside-root",
                          normalizedPath,
                          "Known-source refresh received an asset path outside the mounted source roots.");
            return false;
        }
    }
    if (sourceAssetPathCount == 0u)
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-known-source-assets-no-valid-sources",
                      {},
                      "Known-source refresh did not receive any valid source asset paths.");
        return false;
    }

    {
        std::lock_guard manifestLock(dbState.manifestMutex);
        dbState.importedAssets = std::make_shared<ImportedSources>();
        PublishCurrentStateLocked(dbState);
    }
    LogTargetedRefreshTiming("cache reset", refreshBegin);
    const auto flushBegin = std::chrono::steady_clock::now();
    if (!FlushPublications(dbState))
        return false;
    LogTargetedRefreshTiming("artifact database flush", flushBegin);

    const auto internalBegin = std::chrono::steady_clock::now();
    const bool refreshed = RefreshSourceDatabase(dbState, absoluteAssetPaths);
    LogTargetedRefreshTiming("source registration", internalBegin, absoluteAssetPaths.size());
    LogTargetedRefreshTiming("total", refreshBegin, absoluteAssetPaths.size());
    return refreshed;
}

bool ImportAsset(State& dbState, const std::string& assetPath)
{
    return ImportAsset(dbState, assetPath, nullptr);
}

bool ImportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker)
{
    return ImportAsset(dbState, assetPath, &progressTracker);
}

bool ImportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker, const size_t batchTotalAssets)
{
    return ImportAsset(dbState, assetPath, &progressTracker, batchTotalAssets);
}

bool ReimportAsset(State& dbState, const std::string& assetPath)
{
    return ReimportAsset(dbState, assetPath, nullptr);
}

bool ReimportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker)
{
    return ReimportAsset(dbState, assetPath, &progressTracker);
}

bool ReimportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker, const size_t batchTotalAssets)
{
    return ReimportAsset(dbState, assetPath, &progressTracker, {}, batchTotalAssets);
}

bool ReimportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker, const ImportJobId existingJob)
{
    return ReimportAsset(dbState, assetPath, &progressTracker, existingJob);
}

bool ReimportAssetFromCurrentDatabase(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker, const size_t batchTotalAssets)
{
    return ReimportAsset(dbState, assetPath, &progressTracker, {}, batchTotalAssets, false);
}

bool ImportAssetFromCurrentDatabase(State& dbState, const std::string& assetPath, ImportProgressTracker& progressTracker, const size_t batchTotalAssets)
{
    return ImportAsset(dbState, assetPath, &progressTracker, batchTotalAssets, false);
}

bool ImportAssetsFromCurrentDatabase(State& dbState, const std::span<const std::string> assetPaths, ImportProgressTracker& progressTracker, const bool forceReimport, const size_t batchTotalAssets)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.ImportAssetsFromCurrentDatabase");

    using Manager = NLS::Core::AssetImportManager;
    Manager::Operations operations;
    operations.categorize = [&](const std::string& assetPath)
    {
        const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
        const auto type = record ? record->assetTypeId : NLS::Core::InferAssetTypeId(assetPath);
        const auto* descriptor = NLS::Core::FindAssetTypeDescriptor(type.View());
        const bool script = descriptor && descriptor->category == NLS::Core::AssetCategory::RuntimeCode;
        return Manager::Category{script, NLS::Cook::AssetCompiler::GetCookPriority(type, assetPath)};
    };
    operations.isCurrent = [&]
    {
        return AssetDatabase::IsSourceVersionCurrent(dbState.roots, dbState.sources->refreshVersion);
    };
    operations.refresh = [&]
    { return RefreshSourceDatabase(dbState); };
    operations.beginBatch = [&]
    { BeginArtifactDatabaseFlushBatch(dbState); };
    operations.importOne = [&](const std::string& assetPath)
    {
        return forceReimport ? ReimportAssetFromCurrentDatabase(dbState, assetPath, progressTracker, batchTotalAssets) : ImportAssetFromCurrentDatabase(dbState, assetPath, progressTracker, batchTotalAssets);
    };
    operations.endBatch = [&]
    { return EndArtifactDatabaseFlushBatch(dbState); };
    const auto result = Manager::Run(assetPaths, operations);
    if (result == Manager::Result::CatalogConflict)
    {
        AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-import-snapshot-changed", {}, "The source catalog changed repeatedly during the import pass.");
    }
    return result == Manager::Result::Succeeded;
}

bool ImportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker* progressTracker, const size_t batchTotalAssets, const bool refreshDatabase)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.ImportAsset");

    if (dbState.imports.Postpone(NormalizeEditorAssetPath(assetPath), false))
        return true;

    ImportJobId job;
    if (progressTracker)
    {
        job = progressTracker->BeginJob({}, NormalizeEditorAssetPath(assetPath), "editor", batchTotalAssets);
        progressTracker->ReportProgress(
            job,
            ImportPhase::Queued,
            0.01,
            "Preparing import");
    }

    const auto importBegin = std::chrono::steady_clock::now();
    const auto ok = RefreshSingle(dbState, assetPath, progressTracker, job, refreshDatabase);
    if (progressTracker && job.IsValid())
    {
        const auto current = progressTracker->GetCurrentEvent(job);
        if (current.has_value() && current->terminalStatus == ImportJobTerminalStatus::None)
        {
            const auto token = progressTracker->GetCancellationToken(job);
            progressTracker->FinishJob(
                job,
                ok ? ImportJobTerminalStatus::Succeeded : token && token->get().IsCancellationRequested() ? ImportJobTerminalStatus::Cancelled :
                                                                                                            ImportJobTerminalStatus::Failed,
                SnapshotDiagnostics(dbState));
        }
    }
    RecordImportActivity(dbState, assetPath, ok, std::chrono::steady_clock::now() - importBegin);
    if (ok)
        dbState.imports.RecordCompletion();
    return ok;
}

void BeginArtifactDatabaseFlushBatch(State& dbState)
{
    if (!IsEditorMode(dbState))
    {
        RejectRuntimeEditorApi(dbState, "AssetDatabase.BeginArtifactDatabaseFlushBatch");
        return;
    }

    dbState.imports.BeginBatch();
}

bool EndArtifactDatabaseFlushBatch(State& dbState)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.EndArtifactDatabaseFlushBatch");

    if (!dbState.imports.EndBatch())
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-artifactdb-flush-batch-unbalanced",
                      {},
                      "No matching ordinary artifact database flush batch is open.");
        return false;
    }

    return FlushPublications(dbState);
}

bool PrepareAssetImport(State& dbState, const std::string& assetPath, PreparedAssetImport& prepared)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.PrepareAssetImport");

    if (prepared.prepared)
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-prepare-already-prepared",
                      assetPath,
                      "Asset import was already prepared; commit or abort it first.");
        return false;
    }

    const auto absolutePath = ResolveAssetPath(dbState, assetPath);
    if (absolutePath.empty())
        return false;
    const auto databasePath = GetArtifactDatabasePathForAssetPath(dbState, absolutePath);
    if (databasePath.empty())
        return false;

    prepared = {assetPath, true, dbState.imports.Prepare()};
    if (!RefreshSingle(dbState, assetPath))
    {
        AbortPreparedAssetImport(dbState, prepared);
        return false;
    }
    dbState.imports.RecordCompletion();
    return true;
}

bool CommitPreparedAssetImport(State& dbState, PreparedAssetImport& prepared)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.CommitPreparedAssetImport");

    if (!prepared.prepared || !dbState.imports.FinishPrepared(prepared.id, true))
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-prepare-unbalanced",
                      prepared.assetPath,
                      "Prepared asset import cannot be committed from this batch state.");
        return false;
    }

    prepared = {};
    return FlushPublications(dbState);
}

bool AbortPreparedAssetImport(State& dbState, PreparedAssetImport& prepared)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.AbortPreparedAssetImport");

    if (!prepared.prepared || !dbState.imports.FinishPrepared(prepared.id, false))
        return false;
    prepared = {};
    return true;
}

void RegisterPrefabPreview(State& dbState, PendingImportedPrefabPreviewRegistration registration)
{
    if (!dbState.previewRegistry)
    {
        AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Warning, "assetdatabase-preview-registry-missing", registration.sourceAssetPath, "No resident prefab preview registry is attached to the project.");
        return;
    }
    if (const auto prefab = LoadPrefabArtifactAtPath(dbState, registration.sourceAssetPath, registration.prefabSubAssetKey))
    {
        (void)dbState.previewRegistry->RegisterImportedPrefabSnapshot(
            registration.projectRoot, registration.assetId, registration.sourceAssetPath, registration.prefabSubAssetKey, registration.artifactPath, std::make_shared<PreviewRenderableSnapshot>(BuildPreviewRenderableSnapshot(*prefab)));
        return;
    }
    (void)dbState.previewRegistry->RegisterImportedPrefabThumbnailContinuation(
        registration.projectRoot, registration.assetId, registration.sourceAssetPath, registration.prefabSubAssetKey, registration.artifactPath);
}

bool ReimportAsset(State& dbState, const std::string& assetPath, ImportProgressTracker* progressTracker, const ImportJobId existingJob, const size_t batchTotalAssets, const bool refreshDatabase)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.ReimportAsset");

    if (!existingJob.IsValid() && dbState.imports.Postpone(NormalizeEditorAssetPath(assetPath), true))
        return true;

    ImportJobId job = existingJob;
    const bool ownsProgressJob = !job.IsValid();
    if (progressTracker)
    {
        if (!job.IsValid())
            job = progressTracker->BeginJob({}, NormalizeEditorAssetPath(assetPath), "editor", batchTotalAssets);
        if (ownsProgressJob)
        {
            progressTracker->ReportProgress(
                job,
                ImportPhase::Queued,
                0.01,
                "Preparing reimport");
        }
    }

    if (progressTracker && job.IsValid() && refreshDatabase)
    {
        const double refreshProgress = ownsProgressJob ? 0.02 : 0.045;
        progressTracker->ReportProgress(job, ImportPhase::Queued, refreshProgress, "Refreshing asset database");
    }
    if (refreshDatabase && !Refresh(dbState))
    {
        if (progressTracker && job.IsValid())
            progressTracker->FinishJob(job, ImportJobTerminalStatus::Failed, SnapshotDiagnostics(dbState));
        return false;
    }

    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
    {
        if (progressTracker && job.IsValid())
            progressTracker->FinishJob(job, ImportJobTerminalStatus::Failed, SnapshotDiagnostics(dbState));
        return false;
    }

    if (progressTracker && job.IsValid())
    {
        const double stagingProgress = ownsProgressJob ? 0.04 : 0.048;
        progressTracker->ReportProgress(job, ImportPhase::Queued, stagingProgress, "Preparing artifact staging");
    }
    const auto importBegin = std::chrono::steady_clock::now();
    const auto ok = RefreshSingle(dbState, assetPath, progressTracker, job, false, true);
    if (progressTracker && job.IsValid())
    {
        const auto current = progressTracker->GetCurrentEvent(job);
        if (current.has_value() && current->terminalStatus == ImportJobTerminalStatus::None)
        {
            const auto token = progressTracker->GetCancellationToken(job);
            progressTracker->FinishJob(
                job,
                ok ? ImportJobTerminalStatus::Succeeded : token && token->get().IsCancellationRequested() ? ImportJobTerminalStatus::Cancelled :
                                                                                                            ImportJobTerminalStatus::Failed,
                SnapshotDiagnostics(dbState));
        }
    }
    RecordImportActivity(dbState, assetPath, ok, std::chrono::steady_clock::now() - importBegin);
    if (ok)
        dbState.imports.RecordCompletion();
    return ok;
}

void StartAssetEditing(State& dbState)
{
    if (!IsEditorMode(dbState))
    {
        RejectRuntimeEditorApi(dbState, "AssetDatabase.StartAssetEditing");
        return;
    }

    dbState.imports.StartEditing();
}

bool StopAssetEditing(State& dbState)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.StopAssetEditing");

    if (!dbState.imports.StopEditing())
    {
        AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-edit-unbalanced", {}, "No matching asset editing interval is open.");
        return false;
    }
    if (dbState.imports.IsEditing())
        return true;

    const auto queued = dbState.imports.TakeDeferredImports();
    BeginArtifactDatabaseFlushBatch(dbState);
    const bool refreshed = queued.empty() || RefreshSourceDatabase(dbState);
    bool ok = refreshed;
    if (refreshed)
    {
        for (const auto& item : queued)
        {
            const bool imported = RefreshSingle(dbState, item.path, nullptr, {}, false, item.force);
            if (imported)
                dbState.imports.RecordCompletion();
            ok = imported && ok;
        }
    }
    return EndArtifactDatabaseFlushBatch(dbState) && ok;
}

std::string AssetPathToGUIDImpl(auto& dbState, const std::string& assetPath)
{
    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    return record ? record->id.ToString() : std::string{};
}

std::string GUIDToAssetPathImpl(auto& dbState, const std::string& guid)
{
    return EditorPathForId(dbState, ParseAssetId(guid));
}

std::string EditorPathForId(auto& dbState, NLS::Core::AssetId id)
{
    if (!IsEditorMode(dbState) || !id.IsValid())
        return {};
    const auto* record = dbState.sources->FindById(id);
    if (!record)
        return {};
    auto path = ToEditorAssetPath(dbState, record->absolutePath);
    const auto found = dbState.sourceAliases->find(path);
    if (found == dbState.sourceAliases->end() || found->second != record->absolutePath)
        return {};
    return path;
}

std::optional<AssetDatabaseRecord> LoadMainAssetAtPathImpl(auto& dbState, const std::string& assetPath)
{
    if (!IsEditorMode(dbState))
        return std::nullopt;

    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return std::nullopt;

    AssetDatabaseRecord result;
    result.assetId = record->id;
    result.assetPath = ToEditorAssetPath(dbState, record->absolutePath);
    result.mainAsset = true;

    const auto& manifests = PublishedSources(dbState);
    const auto manifest = manifests.find(record->id);
    if (manifest != manifests.end())
    {
        if (const auto* artifact = manifest->second.manifest.FindPrimaryArtifact())
        {
            if (!IsContentStorageArtifact(*artifact))
            {
                result.artifactType = NLS::Core::ArtifactType::Unknown;
                return result;
            }
            result.subAssetKey = artifact->subAssetKey;
            result.artifactPath = ResolveArtifactPathForRecord(dbState, *record, artifact->artifactPath).string();
            if (result.artifactPath.empty())
                result.artifactPath = artifact->artifactPath;
            result.artifactType = artifact->artifactType;
            result.displayName = artifact->displayName;
            return result;
        }
    }

    result.artifactType = NLS::Core::ArtifactType::Unknown;
    return result;
}

std::vector<AssetDatabaseRecord> LoadAllAssetsAtPathImpl(auto& dbState, const std::string& assetPath)
{
    std::vector<AssetDatabaseRecord> results;
    if (!IsEditorMode(dbState))
        return results;

    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return results;

    const auto path = ToEditorAssetPath(dbState, record->absolutePath);
    const auto& manifests = PublishedSources(dbState);
    const auto manifest = manifests.find(record->id);
    if (manifest == manifests.end())
    {
        AssetDatabaseRecord assetRecord;
        assetRecord.assetId = record->id;
        assetRecord.assetPath = path;
        assetRecord.artifactType = NLS::Core::ArtifactType::Unknown;
        assetRecord.mainAsset = true;
        results.push_back(std::move(assetRecord));
        return results;
    }

    results.reserve(manifest->second.manifest.subAssets.size());
    for (const auto& artifact : manifest->second.manifest.subAssets)
    {
        if (!IsContentStorageArtifact(artifact))
            continue;

        results.push_back({record->id,
                           path,
                           artifact.subAssetKey,
                           ResolveArtifactPathForRecord(dbState, *record, artifact.artifactPath).string(),
                           artifact.artifactType,
                           artifact.displayName,
                           artifact.subAssetKey == manifest->second.manifest.primarySubAssetKey});
        if (results.back().artifactPath.empty())
            results.back().artifactPath = artifact.artifactPath;
    }
    return results;
}

std::optional<AssetDatabaseRecord> LoadSubAssetAtPath(State& dbState, const std::string& assetPath, const std::string& subAssetKey)
{
    if (!IsEditorMode(dbState))
        return std::nullopt;

    const auto allAssets = LoadAllAssetsAtPathImpl(dbState, assetPath);
    const auto found = std::find_if(
        allAssets.begin(),
        allAssets.end(),
        [&subAssetKey](const AssetDatabaseRecord& record)
        {
            if (record.subAssetKey == subAssetKey)
                return true;

            // Keep authored/runtime references written before the artifact type
            // was renamed from ui-document to visual-tree-asset resolvable.
            constexpr std::string_view legacyPrefix = "ui-document:";
            if (record.artifactType == NLS::Core::ArtifactType::VisualTreeAsset && subAssetKey.rfind(legacyPrefix, 0u) == 0u)
            {
                const auto suffix = subAssetKey.substr(legacyPrefix.size());
                const auto separator = record.subAssetKey.find(':');
                return separator != std::string::npos && record.subAssetKey.substr(separator + 1u) == suffix;
            }
            return false;
        });
    if (found == allAssets.end())
        return std::nullopt;
    return *found;
}

std::filesystem::path ResolveArtifactPathAtPathImpl(auto& dbState, const std::string& assetPath, const std::string& subAssetKey)
{
    if (!IsEditorMode(dbState))
        return {};

    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return {};

    const auto& sources = PublishedSources(dbState);
    const auto found = sources.find(record->id);
    std::optional<NLS::Core::ArtifactManifest> persisted;
    const auto* manifest = found != sources.end() ? &found->second.manifest : nullptr;
    if (!manifest || !manifest->sourceAssetId.IsValid())
    {
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(dbState)>, State>)
            persisted = LoadPersistedArtifactManifestForRecord(dbState, *record);
        if (!persisted)
            return {};
        manifest = &*persisted;
    }
    const auto* artifact = subAssetKey.empty() ? manifest->FindPrimaryArtifact() : manifest->FindSubAsset(subAssetKey);
    if (artifact == nullptr)
        return {};

    return ResolveArtifactPathForRecord(dbState, *record, artifact->artifactPath);
}

std::optional<NLS::Engine::PrefabArtifact> LoadPrefabArtifactAtPath(State& dbState, const std::string& assetPath, const std::string& subAssetKey)
{
    NLS::Base::PerformanceStageScope loadScope(
        NLS::Base::PerformanceStageDomain::Prefab,
        "LoadPrefabArtifact",
        NLS::Base::PerformanceStageThread::Main);

#if defined(NLS_ENABLE_TEST_HOOKS)
    ++PrefabArtifactLoadCountForTestingStorage();
#endif
    if (!IsEditorMode(dbState))
        return std::nullopt;

    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return std::nullopt;

    NLS::Core::ArtifactManifest manifestCopy;
    NLS::Core::ImportedArtifact prefabArtifactCopy;
    {
        std::lock_guard manifestLock(dbState.manifestMutex);
        const auto& manifests = PublishedSources(dbState);
        const auto foundManifest = manifests.find(record->id);
        if (foundManifest == manifests.end())
            return std::nullopt;

        const auto* prefabArtifact = foundManifest->second.manifest.FindSubAsset(subAssetKey);
        if (!prefabArtifact || prefabArtifact->artifactType != NLS::Core::ArtifactType::Prefab)
            return std::nullopt;

        manifestCopy = foundManifest->second.manifest;
        prefabArtifactCopy = *prefabArtifact;
    }

    const auto artifactPath = ResolveArtifactPathForRecord(dbState, *record, prefabArtifactCopy.artifactPath);
    if (artifactPath.empty())
        return std::nullopt;

    const auto prefabPayload = ReadValidatedPrefabPayload(artifactPath, prefabArtifactCopy, record->id, subAssetKey);
    if (!prefabPayload.has_value())
        return std::nullopt;

    std::vector<NLS::Engine::PrefabResolvedAsset> resolvedAssets;
    for (const auto& artifact : manifestCopy.subAssets)
    {
        if (artifact.artifactType == NLS::Core::ArtifactType::Prefab)
            continue;

        auto expectedType = NLS::Engine::PrefabResolvedAssetTypeForArtifactType(artifact.artifactType);

        if (!expectedType.empty())
        {
            auto resolvedArtifactPath = ResolveArtifactPathForRecord(dbState, *record, artifact.artifactPath);
            if (resolvedArtifactPath.empty())
                resolvedArtifactPath = std::filesystem::path(artifact.artifactPath).lexically_normal();

            resolvedAssets.push_back({artifact.sourceAssetId,
                                      std::move(expectedType),
                                      artifact.subAssetKey,
                                      resolvedArtifactPath.generic_string()});
        }
    }

    return LoadPrefabArtifactFromPayload(
        *prefabPayload,
        record->id,
        manifestCopy,
        subAssetKey,
        std::move(resolvedAssets),
        NLS::Engine::PrefabImportOptions{
            .trustResolvedAssets = record->assetType == NLS::Core::AssetType::ModelScene,
            .trustGraphValidation = record->assetType == NLS::Core::AssetType::ModelScene},
        record->assetType == NLS::Core::AssetType::ModelScene);
}

bool MoveAsset(State& dbState, const std::string& sourceAssetPath, const std::string& destinationAssetPath)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.MoveAsset");

    const auto source = ResolveAssetPath(dbState, sourceAssetPath);
    const auto destination = ResolveAssetPath(dbState, destinationAssetPath);
    if (source.empty() || destination.empty() || !NLS::Core::FilesystemQuery::Exists(source).value || NLS::Core::FilesystemQuery::Exists(destination).value || !IsMutableAssetRecord(dbState, sourceAssetPath) || !IsWritableAssetPath(dbState, destination))
    {
        return false;
    }

    std::error_code error;
    std::string directoryDiagnostics;
    if (!destination.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(destination.parent_path().string(), &directoryDiagnostics))

        return false;

    std::filesystem::rename(source, destination, error);
    if (error)
        return false;

    const auto sourceMeta = NLS::Core::GetAssetMetaPath(source);
    if (NLS::Core::FilesystemQuery::Exists(sourceMeta).value)
    {
        std::filesystem::rename(
            sourceMeta,
            NLS::Core::GetAssetMetaPath(destination),
            error);
        if (error)
            return false;
    }

    return Refresh(dbState);
}

bool RenameAsset(State& dbState, const std::string& assetPath, const std::string& newName)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.RenameAsset");

    if (!IsSingleEditorAssetName(newName))
        return false;

    const auto source = std::filesystem::path(assetPath);
    const auto destination = std::filesystem::path(ParentEditorAssetPath(assetPath)) / std::filesystem::path(newName);
    return MoveAsset(dbState, source.generic_string(), destination.generic_string());
}

bool CopyAsset(State& dbState, const std::string& sourceAssetPath, const std::string& destinationAssetPath)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.CopyAsset");

    const auto source = ResolveAssetPath(dbState, sourceAssetPath);
    const auto destination = ResolveAssetPath(dbState, destinationAssetPath);
    if (source.empty() || destination.empty() || !NLS::Core::FilesystemQuery::Exists(source).value || NLS::Core::FilesystemQuery::Exists(destination).value || !IsMutableAssetRecord(dbState, sourceAssetPath) || !IsWritableAssetPath(dbState, destination))
    {
        return false;
    }

    std::error_code error;
    std::string directoryDiagnostics2;
    if (!destination.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(destination.parent_path().string(), &directoryDiagnostics2))

        return false;

    std::filesystem::copy_file(source, destination, std::filesystem::copy_options::none, error);
    if (error)
        return false;

    auto meta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(source))
                    .value_or(NLS::Core::AssetMeta::CreateForAsset(destination));
    meta.id = NLS::Core::AssetId::New();
    meta.assetType = NLS::Core::InferAssetType(destination);
    meta.importerId = NLS::Core::InferImporterId(meta.assetType);
    if (!meta.Save(NLS::Core::GetAssetMetaPath(destination)))
        return false;

    return Refresh(dbState);
}

bool DeleteAsset(State& dbState, const std::string& assetPath)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.DeleteAsset");

    const auto absolutePath = ResolveAssetPath(dbState, assetPath);
    if (absolutePath.empty())
        return false;
    if (!IsMutableAssetRecord(dbState, assetPath))
        return false;
    if (!NLS::Core::FilesystemQuery::Exists(absolutePath).value)
        return false;

    std::error_code error;
    std::filesystem::remove_all(absolutePath, error);
    if (error)
        return false;

    const auto metaPath = NLS::Core::GetAssetMetaPath(absolutePath);
    if (NLS::Core::FilesystemQuery::Exists(metaPath).value)
    {
        std::filesystem::remove(metaPath, error);
        if (error)
            return false;
    }

    return Refresh(dbState);
}

std::string CreateFolder(State& dbState, const std::string& parentFolder, const std::string& folderName)
{
    if (!IsEditorMode(dbState))
    {
        RejectRuntimeEditorApi(dbState, "AssetDatabase.CreateFolder");
        return {};
    }

    const auto normalizedParentFolder = NormalizeEditorAssetPath(parentFolder);
    auto parentPath = ResolveAssetPath(dbState, normalizedParentFolder);
    if (parentPath.empty())
    {
        for (const auto& root : dbState.roots)
        {
            if (!root.mountPath.empty() && NormalizeEditorAssetPath(root.mountPath) == normalizedParentFolder)
            {
                parentPath = root.path;
                break;
            }
        }
    }
    if (parentPath.empty())
        return {};
    if (!IsWritableAssetPath(dbState, parentPath))
    {
        const auto* parentRoot = FindEditorAssetRootForAbsolutePath(dbState.roots, parentPath);
        if (parentRoot == nullptr || parentRoot->readOnly || parentPath != parentRoot->path)
            return {};
    }

    if (!IsSingleEditorAssetName(folderName))
        return {};

    auto folderPath = NLS::Core::NormalizeAssetPath(parentPath / folderName);
    const auto absoluteFolderPath = ResolveAssetPath(dbState, ToEditorAssetPath(dbState, folderPath));
    if (absoluteFolderPath.empty())
        return {};

    if (!NLS::Core::GetFileSystem().CreatePath(absoluteFolderPath.string(), nullptr))
        return {};
    return ToEditorAssetPath(dbState, absoluteFolderPath);
}

bool IsValidFolder(State& dbState, const std::string& assetPath)
{
    if (!IsEditorMode(dbState))
        return false;

    const auto absolutePath = ResolveAssetPath(dbState, assetPath);
    if (absolutePath.empty())
        return false;
    return NLS::Core::FilesystemQuery::Exists(absolutePath).value && NLS::Core::FilesystemQuery::IsDirectory(absolutePath).value;
}

std::string GenerateUniqueAssetPath(State& dbState, const std::string& desiredAssetPath)
{
    if (!IsEditorMode(dbState))
        return {};

    const auto desired = std::filesystem::path(NormalizeEditorAssetPath(desiredAssetPath));
    const auto desiredAbsolute = ResolveAssetPath(dbState, desired.generic_string());
    if (desiredAbsolute.empty())
        return {};
    if (!NLS::Core::FilesystemQuery::Exists(desiredAbsolute).value)
        return desired.generic_string();

    const auto parent = desired.parent_path();
    const auto stem = desired.stem().string();
    const auto extension = desired.extension().string();
    for (size_t index = 1u; index < 100000u; ++index)
    {
        const auto candidate = parent / (stem + " " + std::to_string(index) + extension);
        if (!NLS::Core::FilesystemQuery::Exists(ResolveAssetPath(dbState, candidate.generic_string())).value)
            return candidate.generic_string();
    }
    return {};
}

void AddArtifactManifest(State& dbState, NLS::Core::ArtifactManifest manifest)
{
    if (!IsEditorMode(dbState))
        return;

    manifest = FilterContentStorageArtifacts(std::move(manifest));
    const bool hasPublicationInputs = std::any_of(
        manifest.dependencies.begin(),
        manifest.dependencies.end(),
        [](const auto& dependency)
        {
            return dependency.kind == NLS::Core::AssetDependencyKind::SourceFileHash || dependency.kind == NLS::Core::AssetDependencyKind::PathToGuidMapping || dependency.kind == NLS::Core::AssetDependencyKind::BuildTarget || dependency.kind == NLS::Core::AssetDependencyKind::ImporterVersion;
        });
    if (SaveArtifactDatabaseManifest(dbState, manifest) || hasPublicationInputs)
        return;

    // Dependency-only registrations have no source revision to validate. They
    // are still legitimate editor index inputs, so persist them directly after
    // the validated publication path declined the incomplete request.
    const auto editorPath = EditorPathForId(dbState, manifest.sourceAssetId);
    if (editorPath.empty())
        return;
    const auto absolutePath = ResolveAssetPath(dbState, editorPath);
    const auto databasePath = GetArtifactDatabasePathForAssetPath(dbState, absolutePath);
    if (databasePath.empty())
        return;
    std::string error;
    {
        const std::lock_guard databaseLock(NLS::Core::ArtifactDatabasePathMutex(databasePath));
        if (!NLS::Core::WriteArtifactDatabaseManifest(
                databasePath, manifest, editorPath, NLS::Core::ArtifactRecordStatus::UpToDate, nullptr, &error))
        {
            AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-manifest-write", absolutePath, std::move(error));
            return;
        }
    }
    const std::lock_guard manifestLock(dbState.manifestMutex);
    MutablePublishedSources(dbState)[manifest.sourceAssetId] = {std::move(manifest)};
    PublishCurrentStateLocked(dbState);
}

std::optional<NLS::Core::ArtifactManifest> PublishDistanceFieldArtifactPatch(State& dbState, const std::string& assetPath, const std::string& expectedSourceIdentity, const std::string& expectedImportSettings, const std::map<std::string, std::string>& expectedSettings, const std::vector<NLS::Core::ArtifactPayload>& payloads, const std::vector<std::string>& removedSubAssets, const NLS::Core::IArtifactWriteCancellation* cancellation)
{
    namespace ca = NLS::Core;
    namespace df = NLS::Render;
    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record || !IsEditorMode(dbState) || !NLS::Core::FilesystemQuery::IsRegularFile(record->absolutePath).value)
        return {};
    const auto artifactRoot = GetArtifactRootForAssetPath(dbState, record->absolutePath);
    const auto databasePath = GetArtifactDatabasePathForAssetPath(dbState, record->absolutePath);
    if (artifactRoot.empty() || databasePath.empty())
        return {};
    std::lock_guard publishLock(NLS::Core::ArtifactDatabasePathMutex(artifactRoot));
    std::unique_lock databaseLock(NLS::Core::ArtifactDatabasePathMutex(databasePath));
    auto previous = ca::ReadArtifactDatabaseManifest(databasePath, record->id, "editor");
    if (!previous || df::DistanceFieldSourceManifestIdentity(*previous) != expectedSourceIdentity)
        return {};
    const auto root = expectedSettings.find("__DF_PROJECT_ROOT");
    auto expected = df::ReadDistanceFieldBuildSettings(expectedSettings);
    if (const auto enabled = expectedSettings.find("__DF_PROJECT_ENABLED"); enabled != expectedSettings.end())
        expected.projectEnabled = enabled->second == "true";
    const auto fieldType = [](ca::ArtifactType type)
    { return type == ca::ArtifactType::MeshDistanceField || type == ca::ArtifactType::MeshDistanceFieldSource; };
    for (const auto& payload : payloads)
        if (!fieldType(payload.artifactType))
            return {};
    for (const auto& key : removedSubAssets)
        if (const auto* entry = previous->FindSubAsset(key); entry && !fieldType(entry->artifactType))
            return {};
    std::optional<std::string> sourceHash;
    if (std::any_of(payloads.begin(), payloads.end(), [](const auto& payload)
                    { return payload.artifactType == ca::ArtifactType::MeshDistanceFieldSource; }))
    {
        const auto source = NormalizeEditorAssetPath(assetPath);
        const auto dependency = std::find_if(previous->dependencies.begin(), previous->dependencies.end(), [&](const auto& candidate)
                                             { return candidate.kind == ca::AssetDependencyKind::SourceFileHash && NormalizeEditorAssetPath(candidate.value) == source; });
        if (dependency == previous->dependencies.end() || dependency->hashOrVersion.empty())
            return {};
        sourceHash = dependency->hashOrVersion;
    }
    const auto validateInputs = [&](std::string& error)
    {
        if (cancellation && cancellation->IsCancellationRequested())
        {
            error = "Distance field publication was cancelled before commit.";
            return false;
        }
        if (sourceHash && (sourceHash->starts_with("fnv1a64:") ? SourceFileContentHash(record->absolutePath) : ca::BuildArtifactStorageFileNameFromFile(record->absolutePath)) != *sourceHash)
        {
            error = "Distance field source changed before its metadata was committed.";
            return false;
        }
        const auto meta = ca::AssetMeta::Load(ca::GetAssetMetaPath(record->absolutePath));
        if (!meta || ca::ComputeModelImportSettingsFingerprint(*meta) != expectedImportSettings)
        {
            error = "Model import settings changed before distance field commit.";
            return false;
        }
        const auto current = df::ReadDistanceFieldBuildSettings(meta->settings,
                                                                root == expectedSettings.end() ? std::filesystem::path{} : std::filesystem::path(root->second));
        if (current.Enabled() != expected.Enabled() || current.resolutionScale != expected.resolutionScale || current.twoSided != expected.twoSided)
        {
            error = "Distance field settings changed before commit.";
            return false;
        }
        return true;
    };
    std::string validationError;
    if (!validateInputs(validationError))
        return {};
    ca::ArtifactWriteRequest request;
    request.sourceAssetId = previous->sourceAssetId;
    request.importerId = previous->importerId;
    request.importerVersion = previous->importerVersion;
    request.targetPlatform = previous->targetPlatform;
    request.primarySubAssetKey = previous->primarySubAssetKey;
    request.dependencies = previous->dependencies;
    request.artifacts = payloads;
    const auto metaPath = NormalizeEditorAssetPath(ToEditorAssetPath(dbState, ca::GetAssetMetaPath(record->absolutePath)));
    const bool keepImportStamp = expectedSettings.contains("__DF_KEEP_IMPORT_STAMP");
    for (auto& dependency : request.dependencies)
        if (!keepImportStamp && dependency.kind == ca::AssetDependencyKind::PathToGuidMapping && NormalizeEditorAssetPath(dependency.value) == metaPath)
            dependency.hashOrVersion = expectedImportSettings;
    ca::ArtifactWriter writer(GetArtifactStagingRootForAssetPath(dbState, record->absolutePath) / "DistanceFields", artifactRoot);
    auto written = writer.WriteIncrementalAndCommit(request, *previous, removedSubAssets, cancellation);
    if (!written.committed)
    {
        {
            std::lock_guard diagnosticLock(dbState.diagnosticsMutex);
            dbState.diagnostics.insert(dbState.diagnostics.end(), written.diagnostics.begin(), written.diagnostics.end());
        }
        return {};
    }
    std::string writeError;
    if (!ca::WriteArtifactDatabaseManifest(databasePath, written.manifest, assetPath, ca::ArtifactRecordStatus::UpToDate, &*previous, &writeError, validateInputs))
    {
        AddDiagnostic(dbState, ca::AssetDiagnosticSeverity::Error, "distance-field-database-patch-failed", databasePath, std::move(writeError));
        return {};
    }
    databaseLock.unlock();
    // A DF-only update must not hash source textures or re-evaluate the model
    // importer's freshness. Its immutable base geometry did not change.
    df::RegisterDistanceFieldManifest(written.manifest, artifactRoot);
    {
        std::lock_guard manifestLock(dbState.manifestMutex);
        MutablePublishedSources(dbState)[written.manifest.sourceAssetId] = {written.manifest};
        PublishCurrentStateLocked(dbState);
    }
    return written.manifest;
}

std::optional<NLS::Core::ArtifactManifest> GetArtifactManifestForAssetPath(auto& dbState, const std::string& assetPath)
{
    if (!IsEditorMode(dbState))
        return std::nullopt;

    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return std::nullopt;

    {
        const auto& manifests = PublishedSources(dbState);
        const auto manifest = manifests.find(record->id);
        if (manifest != manifests.end())
        {
            if constexpr (std::is_same_v<std::remove_cvref_t<decltype(dbState)>, State>)
                NLS::Render::RegisterDistanceFieldManifest(manifest->second.manifest,
                                                           GetArtifactRootForAssetPath(dbState, record->absolutePath));
            return manifest->second.manifest;
        }
    }

    if constexpr (std::is_same_v<std::remove_cvref_t<decltype(dbState)>, State>)
        return LoadPersistedArtifactManifestForRecord(dbState, *record);
    return std::nullopt;
}

std::optional<std::string> ComputeModelTextureMappingDependencyFingerprint(auto& dbState, const std::string& dependencyValue, const std::string& targetPlatform)
{
    std::string query;
    std::string mode;
    if (!ParseModelTextureMappingDependencyValue(dependencyValue, query, mode))
        return std::nullopt;

    std::vector<ModelTextureAssetCandidate> candidates;
    std::unordered_set<NLS::Core::AssetId> seenAssets;
    for (const auto& [editorPath, physicalPath] : *dbState.sourceAliases)
    {
        const auto* candidateRecord = dbState.sources->FindByPath(physicalPath);
        if (!candidateRecord)
            continue;
        const auto assetId = candidateRecord->id;
        if (!assetId.IsValid() || seenAssets.contains(assetId))
            continue;

        if (mode == "source-path")
        {
            if (!CaseInsensitiveMatch(editorPath, query))
                continue;
        }
        else if (mode == "name-search")
        {
            const auto path = std::filesystem::path(editorPath);
            if (!CaseInsensitiveMatch(path.filename().generic_string(), query) && !CaseInsensitiveMatch(path.stem().generic_string(), query))
            {
                continue;
            }
        }

        ModelTextureAssetCandidate candidate;
        candidate.assetId = assetId;
        candidate.editorPath = editorPath;
        candidate.displayName = std::filesystem::path(editorPath).stem().generic_string();
        candidate.assetType = NLS::Core::AssetType::Texture;
        candidate.imported = false;
        candidate.rootIndex = 0u;
        candidate.nameQuery = mode == "name-search" ? query : std::string{};

        std::optional<NLS::Core::ArtifactManifest> manifest;
        {
            const auto& manifests = PublishedSources(dbState);
            const auto found = manifests.find(assetId);
            if (found != manifests.end())
                manifest = found->second.manifest;
        }
        if (!manifest.has_value())
        {
            const auto* record = FindRecordByEditorAssetPath(dbState, editorPath);
            if (!record || record->id != assetId)
                continue;

            for (const auto& root : dbState.roots)
            {
                NLS::Core::ImportedAssetDB database;
                if (!database.Load(GetEditorAssetRootLibraryPath(root) / "ArtifactDB"))
                    continue;
                manifest = database.BuildManifestForSource(assetId, targetPlatform);
                if (manifest.has_value())
                    break;
            }
        }
        if (manifest.has_value())
        {
            const auto textureArtifacts = FindTextureArtifactsForMapping(*manifest, targetPlatform);
            if (!textureArtifacts.empty())
            {
                const auto* textureArtifact = textureArtifacts.front();
                candidate.subAssetKey = textureArtifact->subAssetKey;
                candidate.artifactPath = textureArtifact->artifactPath;
                candidate.displayName = textureArtifact->displayName.empty() ? candidate.displayName : textureArtifact->displayName;
                candidate.imported = true;
                candidate.artifactHashOrVersion = textureArtifact->contentHash;
            }
        }
        candidates.push_back(std::move(candidate));
        seenAssets.insert(assetId);
    }

    return BuildModelTextureMappingFingerprint(candidates);
}

bool IsArtifactManifestCurrentForAssetPathImpl(State& dbState, const std::string& assetPath, const bool startupCacheValidatedArtifacts, const RefreshInputs* refreshInputs)
{
    const bool current = IsArtifactManifestCurrentForAssetPathUncachedImpl(dbState,
                                                                           assetPath,
                                                                           startupCacheValidatedArtifacts,
                                                                           refreshInputs);
    const auto* source = FindRecordByEditorAssetPath(dbState, assetPath);
    if (source && ShouldPublishKnownCurrentManifestSnapshotForAssetType(source->assetType))
    {
        const std::lock_guard lock(dbState.manifestMutex);
        const auto status = current ? NLS::Core::ArtifactRecordStatus::UpToDate : NLS::Core::ArtifactRecordStatus::Stale;
        const auto& sources = PublishedSources(dbState);
        const auto found = sources.find(source->id);
        if (found != sources.end() && found->second.status != status)
        {
            MutablePublishedSources(dbState).at(source->id).status = status;
            PublishCurrentStateLocked(dbState);
        }
    }
    return current;
}

bool IsReadOnlyAssetPath(State& dbState, const std::string& assetPath)
{
    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    return record != nullptr && record->readOnly;
}

NLS::Core::AssetStateContext EditorStateContext(auto& dbState, const NLS::Core::SourceAssetRecord& source)
{
    using namespace NLS::Core;
    AssetStateContext context;
    context.sourceRecords = &dbState.sources->records;
    context.resolvePath = [&dbState](std::string_view path)
    {
        return FindRecordByEditorAssetPath(dbState, std::string(path));
    };
    context.publishedManifest = [&dbState](const AssetId& id) -> const ArtifactManifest*
    {
        const auto& manifests = PublishedSources(dbState);
        const auto found = manifests.find(id);
        return found == manifests.end() ? nullptr : &found->second.manifest;
    };
    context.configureSource = [&dbState](const SourceAssetRecord& record, AssetStateContext& inputs)
    {
        inputs.buildTarget = NLS::Core::ResolveArtifactTargetPlatform(record.assetType);
        inputs.expectedImporterId = record.importerId;
        inputs.expectedImporterVersion = record.importerVersion;
        inputs.assetName = ToEditorAssetPath(dbState, record.absolutePath);
        inputs.expectedPostprocessorVersions = {
            {kExternalTextureBuildPipelineDependencyName, std::to_string(kExternalTextureBuildPipelineVersion)},
            {"nullus-reflection-json", std::to_string(AssetDefinitionSerializer::EncodingRevision)}};
        const auto* descriptor = FindAssetTypeDescriptor(record.assetTypeId.View());
        const auto* entry = descriptor ? ImporterRegistry::Instance().SelectImporter(*descriptor, record.absolutePath) : nullptr;
        if (!entry)
            return;
        inputs.dependsOnBuildTarget = entry->hasDependencyOnTargetPlatform;
        inputs.expectedImporterVersion = (std::max)(record.importerVersion, entry->importerVersion);
        if (!entry->importerId.empty())
            inputs.expectedImporterId = entry->importerId;
        inputs.expectedPostprocessorVersions["nullus-cook"] = entry->revision;
        if (entry->usesShaderToolchain)
            inputs.expectedPostprocessorVersions["shader-compiler-toolchain"] = NLS::Render::BuildShaderCompilerToolchainDependencyFingerprint();
        if (record.assetType == AssetType::PhysicsMaterial || record.assetType == AssetType::CollisionMesh || record.assetType == AssetType::PhysicsShape)
            inputs.expectedPostprocessorVersions["nullus-physics-cooking"] = NLS::Engine::PhysicsCookingFingerprint();
        const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, record.absolutePath);
        const auto meta = LoadMetaForPath(dbState, inputs.assetName);
        if (root && meta)
        {
            const auto options = EditorCookOptions(*root, *meta, GetArtifactRootForAssetPath(dbState, record.absolutePath), GetArtifactStagingRootForAssetPath(dbState, record.absolutePath), GetArtifactDatabasePathForAssetPath(dbState, record.absolutePath));
            inputs.expectedImporterVersion = (std::max)(*inputs.expectedImporterVersion, meta->importerVersion);
            if (entry->usesShaderTarget)
                inputs.expectedPostprocessorVersions["nullus-cook-shader-target"] = options.target.shaderTarget;
            inputs.expectedPostprocessorVersions["nullus-cook-texture-max"] = std::to_string(options.maxTextureSize);
        }
    };
    context.configureSource(source, context);
    return context;
}

bool IsArtifactManifestCurrentForAssetPathUncachedImpl(auto& dbState, const std::string& assetPath, const bool startupCacheValidatedArtifacts, const RefreshInputs* refreshInputs)
{
    NLS_PROFILE_NAMED_SCOPE("AssetDatabase::CheckManifest");
#if defined(NLS_ENABLE_TEST_HOOKS)
    ++ArtifactManifestCurrentCheckCountForTestingStorage();
#endif
    if (!IsEditorMode(dbState))
        return false;

    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return false;

    // A dependency lookup can publish new rows while this check still borrows the old manifest.
    const auto published = dbState.importedAssets;
    const auto& manifests = published ? *published : PublishedSources(dbState);
    const auto found = manifests.find(record->id);
    std::optional<NLS::Core::ArtifactManifest> persisted;
    if (found == manifests.end() || !found->second.manifest.sourceAssetId.IsValid())
    {
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(dbState)>, State>)
            persisted = LoadPersistedArtifactManifestForRecord(dbState, *record);
        if (!persisted)
            return false;
    }
    const auto& manifest = persisted ? *persisted : found->second.manifest;
    if (!manifest.HasCompleteArtifactDependencies())
        return false;
    const auto currentPath = ToEditorAssetPath(dbState, record->absolutePath);
    if (!manifest.sourcePath.empty())
    {
        const auto sourcePath = NormalizeEditorAssetPath(manifest.sourcePath);
        if (sourcePath != currentPath && TryGetCompilerRelativeAssetPath(dbState, currentPath, record->absolutePath) != sourcePath)
            return false;
    }

    auto meta = LoadMetaForPath(dbState, assetPath);
    if (!meta.has_value())
        return false;
    meta->importerVersion = std::max(meta->importerVersion, record->importerVersion);

    if (manifest.importerId.starts_with("plugin:"))
    {
        const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, record->absolutePath);
        if (!root)
            return false;
        NLS::Core::ImportedAssetDB snapshot;
        snapshot.UpsertManifest(manifest, ToEditorAssetPath(dbState, record->absolutePath), NLS::Core::ArtifactRecordStatus::UpToDate);
        for (const auto& dependency : manifest.dependencies)
            if (dependency.kind == NLS::Core::AssetDependencyKind::ImportedArtifact)
                if (const auto imported = GetArtifactManifestForAssetPath(dbState, GUIDToAssetPathImpl(dbState, dependency.value)))
                    snapshot.UpsertManifest(*imported, GUIDToAssetPathImpl(dbState, dependency.value), NLS::Core::ArtifactRecordStatus::UpToDate);
        const auto options = EditorCookOptions(*root, *meta, GetArtifactRootForAssetPath(dbState, record->absolutePath), GetArtifactStagingRootForAssetPath(dbState, record->absolutePath), GetArtifactDatabasePathForAssetPath(dbState, record->absolutePath));
        const auto current = NLS::Cook::TryCookPluginAsset(options, record->absolutePath, *meta, snapshot, true);
        return current && current->succeeded && current->skipped;
    }

    const auto expectedTargetPlatform = NLS::Core::ResolveArtifactTargetPlatform(meta->assetType);
    if (const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, record->absolutePath))
    {
        const auto options = EditorCookOptions(*root, *meta, GetArtifactRootForAssetPath(dbState, record->absolutePath), GetArtifactStagingRootForAssetPath(dbState, record->absolutePath), GetArtifactDatabasePathForAssetPath(dbState, record->absolutePath));
        const NLS::Core::ImportedAssetDB* catalog = nullptr;
        if (refreshInputs && !persisted)
        {
            const auto entry = refreshInputs->catalogs.find(options.artifactDatabasePath.lexically_normal());
            if (entry != refreshInputs->catalogs.end())
                catalog = &entry->second;
        }
        if (const auto current = NLS::Cook::AssetCompiler::AreCookedInputsCurrent(
                options, record->absolutePath, *meta, manifest, catalog, false, true, refreshInputs ? &refreshInputs->sourceHashes : nullptr))
        {
            if (!*current || startupCacheValidatedArtifacts)
                return *current;
            for (const auto& artifact : manifest.subAssets)
            {
                const auto path = ResolvePhysicalArtifactFileInsideRoot(options.artifactRoot, artifact.artifactPath);
                if (path.empty())
                    return false;
                if (record->assetType == NLS::Core::AssetType::ModelScene && artifact.artifactType == NLS::Core::ArtifactType::Material && artifact.contentHash != "sha256:" + NLS::Core::BuildArtifactStorageFileNameFromFile(path))
                    return false;
            }
            return true;
        }
    }

    if (manifest.importerId != meta->importerId || manifest.importerVersion != meta->importerVersion || manifest.targetPlatform != expectedTargetPlatform || !HasCurrentPhysicsCookingDependency(manifest, meta->assetType) || !HasCurrentExternalTextureBuildPipelineDependency(manifest, meta->assetType) || !NLS::Core::HasCurrentSpriteCompilerDependency(manifest, *meta) || !HasCurrentShaderCompilerToolchainDependency(manifest, meta->assetType))
    {
        return false;
    }

    if (!startupCacheValidatedArtifacts)
    {
        for (const auto& artifact : manifest.subAssets)
        {
            const auto artifactPath = ResolveArtifactPathForRecord(dbState, *record, artifact.artifactPath);
            if (artifactPath.empty() || !NLS::Core::FilesystemQuery::IsRegularFile(artifactPath).value)
                return false;
        }
    }

    if (dbState.sources->ok)
    {
        const auto context = EditorStateContext(dbState, *record);
        if (NLS::Core::ImporterAssetResolver{}.ResolveAsset(record->id, context).kind == NLS::Core::AssetStateKind::UpToDate)
            return true;
    }

    const auto normalizedAssetPath = NormalizeEditorAssetPath(ToEditorAssetPath(dbState, record->absolutePath));
    const auto normalizedMetaPath = NormalizeEditorAssetPath(
        ToEditorAssetPath(dbState, NLS::Core::GetAssetMetaPath(record->absolutePath)));

    bool checkedAsset = false;
    bool checkedMeta = false;
    for (const auto& dependency : manifest.dependencies)
    {
        if (!IsStampDependencyKind(dependency.kind))
            continue;

        const auto normalizedValue = NormalizeEditorAssetPath(dependency.value);
        const auto checksPrimaryAsset = dependency.kind == NLS::Core::AssetDependencyKind::SourceFileHash && normalizedValue == normalizedAssetPath;
        const auto checksPrimaryMeta = dependency.kind == NLS::Core::AssetDependencyKind::PathToGuidMapping && normalizedValue == normalizedMetaPath;

        if (dependency.kind == NLS::Core::AssetDependencyKind::PathToGuidMapping)
        {
            const auto mappingFingerprint = ComputeModelTextureMappingDependencyFingerprint(dbState,
                                                                                            dependency.value,
                                                                                            manifest.targetPlatform);
            if (mappingFingerprint.has_value())
            {
                if (*mappingFingerprint != dependency.hashOrVersion)
                    return false;
                continue;
            }
        }

        const auto dependencyPath = ResolveManifestStampDependencyPath(
            dbState.roots,
            *record,
            dependency.value,
            checksPrimaryAsset || checksPrimaryMeta);
        if (dependencyPath.empty())
            return false;

        const auto currentStamp = checksPrimaryMeta ? (meta->assetType == NLS::Core::AssetType::ModelScene && !dependency.hashOrVersion.starts_with("model-import:") ? FileStamp(dependencyPath) : AssetMetaStamp(dependencyPath, *meta)) : SourceFileContentHash(dependencyPath);
        if (currentStamp != dependency.hashOrVersion)
            return false;

        if (checksPrimaryAsset)
        {
            checkedAsset = true;
        }
        else if (checksPrimaryMeta)
        {
            checkedMeta = true;
        }
    }

    const bool checkedImporterVersion = HasDependency(
        manifest,
        NLS::Core::AssetDependencyKind::ImporterVersion,
        meta->importerId,
        std::to_string(meta->importerVersion));
    const bool checkedBuildTarget = HasDependency(
        manifest,
        NLS::Core::AssetDependencyKind::BuildTarget,
        expectedTargetPlatform,
        expectedTargetPlatform);

    return checkedAsset && checkedMeta && checkedImporterVersion && checkedBuildTarget;
}

void ResolveOnDemand(State& dbState, const std::string& assetPath)
{
    if (dbState.importMode != ImportMode::OnDemand || !IsEditorMode(dbState) || dbState.imports.DefersPublication())
        return;
    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record || !NLS::Cook::AssetCompiler::IsSupportedAssetType(record->assetTypeId, record->absolutePath))
        return;
    const auto id = record->id;
    const auto path = record->absolutePath;
    const auto canonical = ToEditorAssetPath(dbState, path);
    auto context = EditorStateContext(dbState, *record);
    const auto published = context.publishedManifest;
    const bool fresh = IsArtifactManifestCurrentForAssetPathImpl(dbState, canonical);
    if (!fresh)
    {
        context.publishedManifest = [id, published](const auto& source)
        { return source == id ? nullptr : published(source); };
    }
    context.importIfNeeded = [&](const NLS::Core::AssetId& requested)
    {
        if (requested != id || !RefreshSourceDatabase(dbState, std::span(&path, 1u)))
            return false;
        const auto* updated = dbState.sources->FindById(id);
        if (!updated || updated->absolutePath != path || !ImportAsset(dbState, canonical, nullptr, 1u, false))
            return false;
        context.sourceRecords = &dbState.sources->records;
        context.publishedManifest = published;
        context.configureSource(*updated, context);
        return true;
    };
    const auto state = EditorAssetResolver{}.ResolveAsset(id, context);
    if (state.kind == NLS::Core::AssetStateKind::Circular)
        AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-dependency-cycle", path, "Circular import dependency.");
}

bool IsArtifactManifestKnownCurrentForAssetPathImpl(auto& dbState, const std::string& assetPath)
{
    const auto* source = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!source)
        return false;
    const auto& sources = PublishedSources(dbState);
    const auto found = sources.find(source->id);
    return found != sources.end() && found->second.status == NLS::Core::ArtifactRecordStatus::UpToDate;
}

std::shared_ptr<const AssetDatabasePublishedState> GetPublishedState(State& dbState)
{
    for (;;)
    {
        std::shared_ptr<AssetDatabasePublishedState> candidate;
        std::shared_ptr<const uint8_t> generation;
        std::shared_ptr<const AssetDatabasePublishedState> previous;
        {
            const std::lock_guard lock(dbState.manifestMutex);
            previous = dbState.publishedState;
            generation = dbState.currentStateIdentity;
            if (previous && dbState.publishedStateIdentity == generation)
                return previous;
            candidate = std::make_shared<AssetDatabasePublishedState>();
            candidate->roots = dbState.roots;
            candidate->sources = dbState.sources;
            candidate->sourceAliases = dbState.sourceAliases;
            candidate->importedAssets = dbState.importedAssets;
        }
        candidate->diagnostics = SnapshotDiagnostics(dbState);
        const bool unchanged = previous && previous->sources->ok == candidate->sources->ok && previous->sources->records == candidate->sources->records && *previous->sourceAliases == *candidate->sourceAliases && *previous->importedAssets == *candidate->importedAssets && previous->diagnostics == candidate->diagnostics;
        if (!unchanged)
        {
            std::vector<EditorAssetSnapshot> snapshots;
            snapshots.reserve(candidate->importedAssets->size());
            for (const auto& [id, source] : *candidate->importedAssets)
            {
                if (source.status != NLS::Core::ArtifactRecordStatus::UpToDate || source.manifest.subAssets.empty())
                    continue;
                const auto path = EditorPathForId(*candidate, id);
                if (!path.empty())
                    snapshots.push_back(BuildObjectReferencePickerAssetSnapshot(path, source.manifest));
            }
            std::sort(snapshots.begin(), snapshots.end(), [](const auto& a, const auto& b)
                      { return a.sourceAssetPath < b.sourceAssetPath; });
            candidate->snapshotIndex = BuildValidatedEditorAssetSnapshotIndex(std::move(snapshots));
            if (previous && *previous->snapshotIndex == *candidate->snapshotIndex)
                candidate->snapshotIndex = previous->snapshotIndex;
        }
        const std::lock_guard lock(dbState.manifestMutex);
        if (dbState.currentStateIdentity != generation)
            continue;
        if (dbState.publishedStateIdentity != generation)
        {
            if (!unchanged)
                dbState.publishedState = std::move(candidate);
            dbState.publishedStateIdentity = std::move(generation);
        }
        return dbState.publishedState;
    }
}

void PublishCurrentStateLocked(State& dbState)
{
    dbState.currentStateIdentity = std::make_shared<const uint8_t>(0u);
}

ObjectReferencePickerAssetSnapshot BuildObjectReferencePickerAssetSnapshot(const std::string& assetPath, const NLS::Core::ArtifactManifest& manifest)
{
    const auto normalized = NormalizeEditorAssetPath(assetPath);
    ObjectReferencePickerAssetSnapshot snapshot;
    snapshot.sourceAssetPath = normalized;
    snapshot.assetId = manifest.sourceAssetId;
    snapshot.subAssets.reserve(manifest.subAssets.size());
    for (const auto& artifact : manifest.subAssets)
    {
        snapshot.subAssets.push_back({artifact.subAssetKey,
                                      artifact.artifactPath,
                                      artifact.artifactType,
                                      ReadSubAssetDisplayNameForSnapshot(artifact)});
    }
    return snapshot;
}

std::optional<std::string> TryGetRootRelativeAssetPath(auto& dbState, const std::string& ownerAssetPath, const std::filesystem::path& path)
{
    if (!IsEditorMode(dbState) || path.empty())
        return std::nullopt;

    const auto* ownerRecord = FindRecordByEditorAssetPath(dbState, ownerAssetPath);
    if (!ownerRecord)
        return std::nullopt;

    const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, ownerRecord->absolutePath);
    if (!root)
        return std::nullopt;

    const auto absolutePath = path.is_absolute() ? NLS::Core::NormalizeAssetPath(path) : ResolveAssetPath(dbState, NormalizeEditorAssetPath(path));
    if (absolutePath.empty() || FindEditorAssetRootForAbsolutePath(dbState.roots, absolutePath) != root || !IsPathInsideEditorAssetRoot(absolutePath, root->path) || !IsPhysicalPathInsideEditorAssetRoot(absolutePath, root->path))
    {
        return std::nullopt;
    }

    return NormalizeEditorAssetPath(absolutePath.lexically_relative(root->path));
}

std::optional<std::string> TryGetCompilerRelativeAssetPath(auto& dbState, const std::string& ownerAssetPath, const std::filesystem::path& path)
{
    const auto relative = TryGetRootRelativeAssetPath(dbState, ownerAssetPath, path);
    const auto* owner = FindRecordByEditorAssetPath(dbState, ownerAssetPath);
    const auto* root = owner ? FindEditorAssetRootForAbsolutePath(dbState.roots, owner->absolutePath) : nullptr;
    if (!relative || !root)
        return std::nullopt;

    // EditorCookOptions uses the mounted source root's parent as projectRoot.
    return NormalizeEditorAssetPath(root->path.filename() / *relative);
}

std::vector<std::string> GetDependencies(State& dbState, const std::string& assetPath, const bool recursive)
{
    std::vector<std::string> results;
    if (!IsEditorMode(dbState))
        return results;

    std::unordered_set<NLS::Core::AssetId> visited;
    std::vector<NLS::Core::AssetId> frontier;

    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return results;
    frontier.push_back(record->id);
    visited.insert(record->id);

    while (!frontier.empty())
    {
        const auto current = frontier.back();
        frontier.pop_back();

        std::optional<NLS::Core::ArtifactManifest> manifest;
        {
            std::lock_guard manifestLock(dbState.manifestMutex);
            const auto& manifests = PublishedSources(dbState);
            const auto found = manifests.find(current);
            if (found != manifests.end())
                manifest = found->second.manifest;
        }
        if (!manifest.has_value())
        {
            const auto record = dbState.sources->FindById(current);
            if (record != nullptr)
                manifest = LoadPersistedArtifactManifestForRecord(dbState, *record);
        }
        if (!manifest.has_value())
            continue;

        for (const auto& dependency : manifest->dependencies)
        {
            if (!IsDependencyKindAssetReference(dependency.kind))
                continue;

            const auto dependencyId = ParseAssetId(dependency.value);
            if (!dependencyId.IsValid())
                continue;

            const auto path = EditorPathForId(dbState, dependencyId);
            if (!path.empty() && std::find(results.begin(), results.end(), path) == results.end())
                results.push_back(path);

            if (recursive && visited.insert(dependencyId).second)
                frontier.push_back(dependencyId);
        }
    }

    std::sort(results.begin(), results.end());
    return results;
}

std::vector<std::string> FindAssets(State& dbState, const std::string& filter, const std::vector<std::string>& searchInFolders)
{
    const auto parsed = ParseSearchFilter(filter);
    std::vector<std::string> results;
    if (!IsEditorMode(dbState))
        return results;

    for (const auto& sourceEntry : dbState.sources->records)
    {
        const auto& record = sourceEntry.record;
        const auto editorAssetPath = ToEditorAssetPath(dbState, record.absolutePath);
        if (!IsPathInSearchFolders(editorAssetPath, searchInFolders))
            continue;

        if (!parsed.name.empty() && !ContainsLower(std::filesystem::path(editorAssetPath).stem().string(), parsed.name))
        {
            continue;
        }

        if (!parsed.type.empty() && record.assetTypeId.View() != parsed.type)
            continue;

        if (!parsed.label.empty())
        {
            const auto labels = GetLabels(dbState, editorAssetPath);
            const auto hasLabel = std::any_of(
                labels.begin(),
                labels.end(),
                [&parsed](const std::string& label)
                {
                    return ToLower(label) == parsed.label;
                });
            if (!hasLabel)
                continue;
        }

        results.push_back(editorAssetPath);
    }

    std::sort(results.begin(), results.end());
    return results;
}

bool SetLabels(State& dbState, const std::string& assetPath, std::vector<std::string> labels)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.SetLabels");

    auto meta = LoadMetaForPath(dbState, assetPath);
    if (!meta.has_value())
        return false;

    meta->settings["LABELS"] = JoinList(std::move(labels));
    return SaveMetaForPath(dbState, assetPath, *meta);
}

std::vector<std::string> GetLabels(State& dbState, const std::string& assetPath)
{
    if (!IsEditorMode(dbState))
        return {};

    const auto meta = LoadMetaForPath(dbState, assetPath);
    if (!meta.has_value())
        return {};

    const auto found = meta->settings.find("LABELS");
    if (found == meta->settings.end())
        return {};
    return SplitList(found->second);
}

std::vector<std::string> GetAllLabels(State& dbState)
{
    std::vector<std::string> labels;
    if (!IsEditorMode(dbState))
        return labels;

    for (const auto& sourceEntry : dbState.sources->records)
    {
        const auto& record = sourceEntry.record;
        auto recordLabels = GetLabels(dbState, ToEditorAssetPath(dbState, record.absolutePath));
        labels.insert(labels.end(), recordLabels.begin(), recordLabels.end());
    }

    std::sort(labels.begin(), labels.end());
    labels.erase(std::unique(labels.begin(), labels.end()), labels.end());
    return labels;
}

bool SetAssetPackNameAndVariant(State& dbState, const std::string& assetPath, std::string packName, std::string packVariant)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.SetAssetPackNameAndVariant");

    auto meta = LoadMetaForPath(dbState, assetPath);
    if (!meta.has_value())
        return false;

    meta->settings["ASSET_PACK_NAME"] = std::move(packName);
    meta->settings["ASSET_PACK_VARIANT"] = std::move(packVariant);
    return SaveMetaForPath(dbState, assetPath, *meta);
}

std::optional<AssetPackMetadata> GetAssetPackNameAndVariant(State& dbState, const std::string& assetPath)
{
    if (!IsEditorMode(dbState))
        return std::nullopt;

    const auto meta = LoadMetaForPath(dbState, assetPath);
    if (!meta.has_value())
        return std::nullopt;

    AssetPackMetadata info;
    if (const auto name = meta->settings.find("ASSET_PACK_NAME"); name != meta->settings.end())
        info.name = name->second;
    if (const auto variant = meta->settings.find("ASSET_PACK_VARIANT"); variant != meta->settings.end())
        info.variant = variant->second;

    if (info.name.empty() && info.variant.empty())
        return std::nullopt;
    return info;
}

std::optional<std::string> TryGetEditorAssetPath(State& dbState, const std::filesystem::path& path)
{
    if (!IsEditorMode(dbState) || path.empty())
        return std::nullopt;

    if (path.is_absolute())
    {
        const auto normalized = NLS::Core::NormalizeAssetPath(path);
        const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, normalized);
        if (!root || !IsPhysicalPathInsideEditorAssetRoot(normalized, root->path))
            return std::nullopt;

        const auto editorPath = ToEditorAssetPath(dbState, normalized);
        if (editorPath.empty())
            return std::nullopt;
        return NormalizeEditorAssetPath(editorPath);
    }

    auto normalized = NormalizeEditorAssetPath(path);
    if (normalized.empty())
        return std::nullopt;

    if (!ResolveAssetPath(dbState, normalized).empty())
        return normalized;

    return std::nullopt;
}

std::vector<NLS::Engine::AssetPackBuildInput> GetAssetPackBuildInputs(State& dbState)
{
    std::vector<NLS::Engine::AssetPackBuildInput> inputs;
    if (!IsEditorMode(dbState))
        return inputs;

    std::lock_guard manifestLock(dbState.manifestMutex);
    for (const auto& sourceEntry : dbState.sources->records)
    {
        const auto& record = sourceEntry.record;
        const auto bundle = GetAssetPackNameAndVariant(dbState, ToEditorAssetPath(dbState, record.absolutePath));
        if (!bundle.has_value() || bundle->name.empty())
            continue;

        const auto& manifests = PublishedSources(dbState);
        const auto manifest = manifests.find(record.id);
        if (manifest == manifests.end() || manifest->second.manifest.primarySubAssetKey.empty())
            continue;

        inputs.push_back({bundle->name,
                          bundle->variant,
                          {record.id, manifest->second.manifest.primarySubAssetKey}});
    }

    std::sort(
        inputs.begin(),
        inputs.end(),
        [](const auto& lhs, const auto& rhs)
        {
            if (lhs.packName != rhs.packName)
                return lhs.packName < rhs.packName;
            if (lhs.packVariant != rhs.packVariant)
                return lhs.packVariant < rhs.packVariant;
            return lhs.root.assetId.ToString() < rhs.root.assetId.ToString();
        });
    return inputs;
}

void PublishSuppliedThumbnail(State& dbState,
                              const std::string& assetPath,
                              const std::string& subAssetKey,
                              const std::shared_ptr<const AssetThumbnailComposedImage>& image)
{
    if (!image)
        return;
    auto store = [&dbState, assetPath, subAssetKey, image]
    {
        const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, ResolveAssetPath(dbState, assetPath));
        if (root == nullptr)
            return;
        AssetThumbnailRequestBuildContext context;
        context.assetDatabaseSnapshot = GetPublishedState(dbState);
        if (!context.assetDatabaseSnapshot)
            return;
        const auto record = subAssetKey.empty() ? NLS::Editor::AssetDatabase::LoadMainAssetAtPath(*context.assetDatabaseSnapshot, assetPath) : LoadSubAssetAtPath(dbState, assetPath, subAssetKey);
        if (!record.has_value())
            return;

        AssetBrowserItem item;
        item.assetId = record->assetId;
        item.sourceAssetPath = record->assetPath;
        item.projectRelativePath = subAssetKey.empty() ? record->assetPath : record->assetPath + "::" + subAssetKey;
        item.kind = subAssetKey.empty() ? AssetBrowserItemKind::SourceAsset : AssetBrowserItemKind::GeneratedSubAsset;
        item.artifactType = record->artifactType;
        item.type = AssetBrowserItemTypeForArtifact(record->artifactType, record->assetPath);
        item.subAssetKey = record->subAssetKey;
        item.artifactPath = record->artifactPath;
        const auto request = BuildAssetThumbnailRequestForItem(GetEditorAssetRootLibraryPath(*root).parent_path(), item, 128u, context);
        if (!request || !StoreSuppliedAssetThumbnail(*request, *image))
            AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Warning, "assetdatabase-supplied-preview-failed", assetPath, "Could not store the supplied thumbnail.");
    };
    if (dbState.imports.DefersPublication())
        dbState.imports.AfterPublication(std::move(store));
    else
        store();
}

bool CreateAsset(State& dbState, const AssetObjectRecord& asset, const std::string& assetPath)
{
    using namespace NLS::Core;
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.CreateAsset");

    const auto path = ResolveAssetPath(dbState, assetPath);
    if (path.empty() || FilesystemQuery::Exists(path).value || !IsWritableAssetPath(dbState, path))
        return false;

    const auto* descriptor = FindAssetTypeDescriptor(path);
    if (!descriptor || std::none_of(descriptor->artifactRoutes.begin(), descriptor->artifactRoutes.end(), [&](const auto& route)
                                    { return route.artifactType == asset.artifactType && (asset.loaderId.empty() || route.loaderId == asset.loaderId); }))
    {
        AddDiagnostic(dbState, AssetDiagnosticSeverity::Error, "assetdatabase-create-type-mismatch", path, "No importer route matches the destination and object type.");
        return false;
    }

    const auto metaPath = GetAssetMetaPath(path);
    const bool hasMeta = FilesystemQuery::Exists(metaPath).value;
    const auto previous = hasMeta ? AssetMeta::Load(metaPath) : std::nullopt;
    if (hasMeta && (!previous || !previous->id.IsValid() || previous->assetTypeId != descriptor->Id()))
        return false;
    if (previous && dbState.sources->FindById(previous->id))
        return false;

    std::vector<uint8_t> bytes(asset.serializedPayload.begin(), asset.serializedPayload.end());
    if (asset.artifactType == ArtifactType::Material)
    {
        SerializedFileMetadata metadata;
        metadata.artifactType = asset.artifactType;
        metadata.schemaName = ArtifactSchemaName(asset.artifactType);
        metadata.schemaVersion = ArtifactSchemaVersion(asset.artifactType);
        metadata.subAssetKey = MakeSubAssetKey(asset);
        metadata.displayName = asset.name;
        metadata.importerId = descriptor->importerId;
        metadata.importerVersion = descriptor->importerVersion;
        metadata.targetPlatform = "editor";
        bytes = WriteSerializedFile(std::move(metadata), bytes);
    }
    if (bytes.empty() || !GetFileSystem().CreatePath(path.parent_path().string(), nullptr))
        return false;
    const auto* mount = FindEditorAssetRootForAbsolutePath(dbState.roots, path);
    if (!mount)
        return false;
    const auto staging = GetEditorAssetRootLibraryPath(*mount) / "ArtifactStaging";
    if (!GetFileSystem().CreatePath(staging.string(), nullptr))
        return false;
    const auto temporary = staging / NLS::Guid::New().ToString();
    std::ofstream output(temporary, std::ios::binary);
    if (!output)
        return false;
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    std::error_code error;
    const bool created = output && std::filesystem::copy_file(temporary, path, std::filesystem::copy_options::none, error);
    GetFileSystem().Delete(temporary.string(), false);
    if (!created)
        return false;

    const auto hash = ComputeSerializedFilePayloadHash(bytes);
    const bool registered = RefreshSourceDatabase(dbState, std::span(&path, 1u));
    const auto meta = AssetMeta::Load(metaPath);
    const auto rollback = [&dbState, path, metaPath, hash, meta, hasMeta]
    {
        if (ComputeSerializedFilePayloadHash(ReadBinaryFile(path)) != hash)
            return;
        if (!GetFileSystem().Delete(path.string(), false))
            return;
        if (!hasMeta && meta && AssetMeta::Load(metaPath) == meta)
            GetFileSystem().Delete(metaPath.string(), false);
        auto diagnostics = std::move(dbState.diagnostics);
        RefreshSourceDatabase(dbState, std::span(&path, 1u));
        dbState.diagnostics.insert(dbState.diagnostics.end(), diagnostics.begin(), diagnostics.end());
    };
    const auto* source = registered ? dbState.sources->FindByPath(path) : nullptr;
    if (!source || !meta || source->id != meta->id || (previous && previous->id != source->id))
    {
        rollback();
        return false;
    }

    const auto key = GetArtifactDatabasePathForAssetPath(dbState, path).lexically_normal().generic_string();
    PreparedAssetImport prepared{assetPath, true, dbState.imports.Prepare()};
    if (!RefreshSingle(dbState, assetPath, nullptr, {}, false) || !dbState.imports.OnRollback(key, rollback))
    {
        AbortPreparedAssetImport(dbState, prepared);
        rollback();
        return false;
    }
    dbState.imports.RecordCompletion();
    if (!CommitPreparedAssetImport(dbState, prepared))
        return false;
    PublishSuppliedThumbnail(dbState, assetPath, {}, asset.thumbnail);
    return true;
}

bool CreateTextAsset(State& dbState, const std::string& contents, const std::string& assetPath, NLS::Core::AssetId assetId)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.CreateTextAsset");

    const auto absolutePath = ResolveAssetPath(dbState, assetPath);
    if (absolutePath.empty())
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-create-text-invalid-path",
                      assetPath,
                      "Text asset path cannot be resolved inside a mounted asset root.");
        return false;
    }
    if (NLS::Core::FilesystemQuery::Exists(absolutePath).value)
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-create-text-already-exists",
                      absolutePath,
                      "Text asset destination already exists.");
        return false;
    }
    if (!IsWritableAssetPath(dbState, absolutePath))
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-create-text-read-only-path",
                      absolutePath,
                      "Text asset destination is outside a writable asset root: " + absolutePath.generic_string());
        return false;
    }

    std::error_code error;
    std::string directoryDiagnostics3;
    if (!absolutePath.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(absolutePath.parent_path().string(), &directoryDiagnostics3))

    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-create-text-directory-failed",
                      absolutePath.parent_path(),
                      error.message());
        return false;
    }

    std::ofstream output(absolutePath, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-create-text-open-failed",
                      absolutePath,
                      "Text asset destination could not be opened for writing.");
        return false;
    }
    output << contents;
    output.close();
    if (!output)
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-create-text-write-failed",
                      absolutePath,
                      "Text asset contents could not be written.");
        return false;
    }

    auto meta = NLS::Core::AssetMeta::CreateForAsset(absolutePath);
    if (assetId.IsValid())
        meta.id = assetId;
    if (!meta.Save(NLS::Core::GetAssetMetaPath(absolutePath)))
    {
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-create-text-meta-write-failed",
                      NLS::Core::GetAssetMetaPath(absolutePath),
                      "Text asset metadata could not be written.");
        return false;
    }

    return Refresh(dbState);
}

bool AddObjectToAsset(State& dbState, const AssetObjectRecord& asset, const std::string& assetPath)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.AddObjectToAsset");

    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return false;

    const auto artifactRoot = GetArtifactRootForAssetPath(dbState, record->absolutePath);
    if (artifactRoot.empty())
        return false;
    std::unique_lock publishLock(NLS::Core::ArtifactDatabasePathMutex(artifactRoot));
    std::optional<NLS::Core::ArtifactManifest> current;
    const auto databasePath = GetArtifactDatabasePathForAssetPath(dbState, record->absolutePath);
    const auto databaseKey = databasePath.lexically_normal().generic_string();
    for (auto& staged : dbState.imports.PendingManifests(databaseKey))
    {
        if (staged.sourceAssetId == record->id && staged.targetPlatform == "editor")
        {
            current = std::move(staged);
            break;
        }
    }
    if (!current)
        current = GetArtifactManifestForAssetPath(dbState, assetPath);
    auto manifest = current.value_or(NLS::Core::ArtifactManifest{});
    if (!manifest.sourceAssetId.IsValid())
    {
        manifest.sourceAssetId = record->id;
        manifest.importerId = record->importerId;
        manifest.importerVersion = record->importerVersion;
        manifest.targetPlatform = "editor";
    }

    const auto subAssetKey = MakeSubAssetKey(asset);
    if (manifest.FindSubAsset(subAssetKey))
        return false;

    if (manifest.primarySubAssetKey.empty())
        manifest.primarySubAssetKey = subAssetKey;

    NLS::Core::ArtifactWriteRequest writeRequest;
    writeRequest.sourceAssetId = record->id;
    writeRequest.importerId = manifest.importerId.empty() ? record->importerId : manifest.importerId;
    writeRequest.importerVersion = manifest.importerVersion;
    writeRequest.targetPlatform = "editor";
    writeRequest.primarySubAssetKey = manifest.primarySubAssetKey;
    writeRequest.dependencies = manifest.dependencies;
    auto meta = NLS::Core::AssetMeta::Load(record->metaPath);
    if (!meta.has_value())
        return false;
    meta->importerVersion = std::max(meta->importerVersion, record->importerVersion);
    if (!current)
        AddNativeAssetManifestDependencies(
            writeRequest.dependencies,
            ToEditorAssetPath(dbState, record->absolutePath),
            ToEditorAssetPath(dbState, record->metaPath),
            record->absolutePath,
            record->metaPath,
            *meta);
    for (const auto& existing : manifest.subAssets)
    {
        if (!existing.dependencies)
        {
            AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "artifact-dependencies-unknown", record->absolutePath, "Reimport the source before adding a sub-asset.");
            return false;
        }
        const auto resolvedPath = ResolveArtifactPathForRecord(dbState, *record, existing.artifactPath);
        std::vector<uint8_t> payload;
        if (resolvedPath.empty() || (payload = ReadBinaryFile(resolvedPath)).empty())
            return false;
        writeRequest.artifacts.push_back({existing.subAssetKey,
                                          existing.artifactType,
                                          existing.loaderId,
                                          existing.displayName,
                                          ToArtifactTypeKey(existing.artifactType),
                                          std::move(payload)});
        writeRequest.artifacts.back().dependencies = *existing.dependencies;
        writeRequest.artifacts.back().codecId = existing.codecId;
    }
    writeRequest.artifacts.push_back({subAssetKey,
                                      asset.artifactType,
                                      asset.loaderId.empty() ? ToArtifactTypeKey(asset.artifactType) : asset.loaderId,
                                      asset.name,
                                      ToArtifactTypeKey(asset.artifactType),
                                      std::vector<uint8_t>(asset.serializedPayload.begin(), asset.serializedPayload.end())});

    NLS::Core::ArtifactWriter writer(
        GetArtifactStagingRootForAssetPath(dbState, record->absolutePath),
        artifactRoot);
    const auto writeResult = writer.WriteAndCommit(writeRequest, &manifest);
    if (!writeResult.committed || HasErrors(writeResult.diagnostics))
        return false;

    if (!SaveArtifactManifestForAssetPath(dbState, record->absolutePath, writeResult.manifest))
        return false;
    publishLock.unlock();
    PublishSuppliedThumbnail(dbState, assetPath, subAssetKey, asset.thumbnail);
    return true;
}

bool ExtractAsset(State& dbState, const AssetDatabaseRecord& asset, const std::string& destinationAssetPath)
{
    if (!IsEditorMode(dbState))
        return RejectRuntimeEditorApi(dbState, "AssetDatabase.ExtractAsset");
    if (asset.mainAsset || asset.subAssetKey.empty())
        return false;

    using namespace NLS::Core;
    const auto* record = FindRecordByEditorAssetPath(dbState, asset.assetPath);
    if (!record || record->id != asset.assetId || !IsMutableAssetRecord(dbState, asset.assetPath))
        return false;
    const auto original = record->absolutePath;
    const auto destination = ResolveAssetPath(dbState, destinationAssetPath);
    if (destination.empty() || FilesystemQuery::Exists(destination).value || !IsWritableAssetPath(dbState, destination))
        return false;

    const auto database = GetArtifactDatabasePathForAssetPath(dbState, original).lexically_normal();
    if (database.empty() || database != GetArtifactDatabasePathForAssetPath(dbState, destination).lexically_normal())
    {
        AddDiagnostic(dbState, AssetDiagnosticSeverity::Error, "assetdatabase-extract-cross-catalog", destination, "Extracting a sub-asset requires a shared artifact database.");
        return false;
    }

    auto source = GetArtifactManifestForAssetPath(dbState, asset.assetPath);
    for (auto& pending : dbState.imports.PendingManifests(database.generic_string()))
    {
        if (pending.sourceAssetId == asset.assetId && pending.targetPlatform == "editor")
            source = std::move(pending);
    }
    if (!source || source->primarySubAssetKey == asset.subAssetKey)
        return false;
    const auto* artifact = source->FindSubAsset(asset.subAssetKey);
    if (!artifact || artifact->artifactType != asset.artifactType || artifact->contentHash.empty())
        return false;
    const auto path = ResolveArtifactPathForRecord(dbState, *record, artifact->artifactPath);
    ArtifactReadOptions options;
    options.expectedType = artifact->artifactType;
    options.expectedLoaderId = artifact->loaderId;
    options.expectedCodecId = artifact->codecId;
    options.requireRuntimeAuthorization = false;
    std::string diagnostic;
    const auto file = ReadArtifactFileChunked(path, options, &diagnostic, artifact->contentHash);
    if (!file || file->metadata.sourceAssetId != asset.assetId || file->metadata.subAssetKey != asset.subAssetKey)
    {
        AddDiagnostic(dbState, AssetDiagnosticSeverity::Error, "assetdatabase-extract-invalid-artifact", path, diagnostic.empty() ? "The sub-asset identity changed." : diagnostic);
        return false;
    }

    AssetObjectRecord object;
    object.name = artifact->displayName.empty() ? asset.subAssetKey.substr(asset.subAssetKey.find(':') + 1u) : artifact->displayName;
    object.artifactType = artifact->artifactType;
    object.loaderId = artifact->loaderId;
    object.serializedPayload.assign(file->payload.begin(), file->payload.end());
    if (object.artifactType == ArtifactType::Material)
    {
        NLS::Render::MaterialAsset material;
        if (NLS::Render::DecodeMaterialArtifact(file->payload, asset.assetId, material, diagnostic))
            object.serializedPayload = NLS::Render::SerializeMaterialAsset(material);
    }

    std::erase_if(source->subAssets, [&](const ImportedArtifact& item)
                  { return item.subAssetKey == asset.subAssetKey; });
    PreparedAssetImport prepared{destinationAssetPath, true, dbState.imports.Prepare()};
    if (!CreateAsset(dbState, object, destinationAssetPath) || !SaveArtifactManifestForAssetPath(dbState, original, *source))
    {
        AbortPreparedAssetImport(dbState, prepared);
        return false;
    }
    return CommitPreparedAssetImport(dbState, prepared);
}

bool Contains(State& dbState, const AssetDatabaseRecord& asset)
{
    if (!IsEditorMode(dbState))
        return false;

    std::lock_guard manifestLock(dbState.manifestMutex);
    const auto path = NormalizeEditorAssetPath(asset.assetPath);
    const auto* sourceRecord = FindRecordByEditorAssetPath(dbState, path);
    if (!sourceRecord || sourceRecord->id != asset.assetId)
        return false;

    if (asset.subAssetKey.empty())
        return true;

    const auto& manifests = PublishedSources(dbState);
    const auto foundManifest = manifests.find(asset.assetId);
    return foundManifest != manifests.end() && foundManifest->second.manifest.FindSubAsset(asset.subAssetKey) != nullptr;
}

bool IsMainAsset(State& dbState, const AssetDatabaseRecord& asset)
{
    return Contains(dbState, asset) && asset.mainAsset;
}

bool IsSubAsset(State& dbState, const AssetDatabaseRecord& asset)
{
    return Contains(dbState, asset) && !asset.mainAsset && !asset.subAssetKey.empty();
}

bool IsForeignAsset(State& dbState, const AssetDatabaseRecord& asset)
{
    return !Contains(dbState, asset);
}

bool IsNativeAsset(State& dbState, const AssetDatabaseRecord& asset)
{
    return Contains(dbState, asset);
}

std::filesystem::path GetArtifactRootForAssetPathForTesting(State& dbState, const std::string& assetPath)
{
    if (!IsEditorMode(dbState))
        return {};

    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return {};
    return GetArtifactRootForAssetPath(dbState, record->absolutePath);
}

size_t GetQueuedImportCount(State& dbState)
{
    return dbState.imports.QueuedCount();
}

size_t GetCompletedImportCount(State& dbState)
{
    return dbState.imports.CompletedCount();
}

std::filesystem::path ResolveAssetPath(auto& dbState, const std::string& assetPath)
{
    if (!IsEditorMode(dbState))
        return {};
    return ResolveEditorAssetPath(dbState.roots, assetPath);
}

std::string ToEditorAssetPath(auto& dbState, const std::filesystem::path& absolutePath)
{
    return NLS::Editor::ToEditorAssetPath(dbState.roots, absolutePath);
}

const NLS::Core::SourceAssetRecord* FindRecordByEditorAssetPath(auto& dbState, const std::string& assetPath)
{
    if (!IsEditorMode(dbState))
        return nullptr;

    const auto found = dbState.sourceAliases->find(NormalizeEditorAssetPath(assetPath));
    return found == dbState.sourceAliases->end() ? nullptr : dbState.sources->FindByPath(found->second);
}

NLS::Core::AssetId ParseAssetId(const std::string& guid)
{
    const auto parsed = NLS::Guid::TryParse(guid);
    if (!parsed.has_value())
        return {};
    return NLS::Core::AssetId(*parsed);
}

std::optional<NLS::Core::AssetMeta> LoadMetaForPath(auto& dbState, const std::string& assetPath, bool* synthetic)
{
    if (synthetic)
        *synthetic = false;
    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return std::nullopt;
    auto meta = NLS::Core::AssetMeta::Load(record->metaPath);
    if (meta.has_value())
        return meta;
    if (!record->readOnly)
        return std::nullopt;

    std::error_code error;
    if (const auto metaExists = NLS::Core::FilesystemQuery::Exists(record->metaPath);
        metaExists.value || (!metaExists.Ok() && metaExists.error != NLS::Core::kFileSystemErrorNotFound))
        return std::nullopt;

    NLS::Core::AssetMeta readOnlyMeta;
    readOnlyMeta.id = record->id;
    readOnlyMeta.importerId = record->importerId;
    readOnlyMeta.importerVersion = record->importerVersion;
    readOnlyMeta.assetType = record->assetType;
    readOnlyMeta.assetTypeId = record->assetTypeId;
    if (synthetic)
        *synthetic = true;
    return readOnlyMeta;
}

bool SaveMetaForPath(State& dbState, const std::string& assetPath, NLS::Core::AssetMeta meta)
{
    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record)
        return false;
    if (record->readOnly || !IsWritableAssetPath(dbState, record->absolutePath))
        return false;
    return meta.Save(record->metaPath);
}

bool RefreshSourceDatabase(State& dbState, std::span<const std::filesystem::path> paths)
{
    NLS_PROFILE_NAMED_SCOPE("AssetDatabase::RefreshSourceDatabase");
#if defined(NLS_ENABLE_TEST_HOOKS)
    if (paths.empty())
        ++FullSourceRefreshCountForTestingStorage();
#endif
    auto refreshed = AssetDatabase::RefreshSources(dbState.roots, paths);
    dbState.diagnostics = std::move(refreshed.diagnostics);
    if (!refreshed.ok)
        return false;

    if (!paths.empty())
        refreshed.SelectRefreshedPaths(*dbState.sources, paths);
    {
        std::lock_guard manifestLock(dbState.manifestMutex);
        dbState.sources = std::make_shared<const NLS::Core::SourceAssetDBRefreshResult>(std::move(refreshed));
        RebuildPathIndexes(dbState);
        PublishCurrentStateLocked(dbState);
    }
    if (paths.empty())
        LoadPersistedArtifactManifests(dbState);
    return !HasErrors(dbState.diagnostics);
}

bool RefreshSingle(State& dbState, const std::string& assetPath, ImportProgressTracker* progressTracker, const ImportJobId job, const bool refreshDatabase, const bool force)
{
    std::unordered_set<NLS::Core::AssetId> dependencyStack;
    return RefreshSingleInternal(dbState, assetPath, progressTracker, job, refreshDatabase, force, dependencyStack);
}

bool TryCookViaWorker(State& dbState, const NLS::Cook::CookOptions& options, const std::filesystem::path& absolutePath, const NLS::Core::AssetMeta& meta, NLS::Core::ImportedAssetDB& workingDatabase, ImportProgressTracker* progressTracker, const ImportJobId& job, NLS::Cook::CookSummary& summary)
{
    auto& pool = GetAssetImportWorkerPool();
    if (!pool.Available())
        return false;

    AssetImportWorkerRequest request;
    request.projectRoot = options.projectRoot.generic_string();
    request.assetsRoot = options.assetsRoot.generic_string();
    request.engineAssetsRoot = options.engineAssetsRoot.generic_string();
    request.artifactRoot = options.artifactRoot.generic_string();
    request.stagingRoot = options.stagingRoot.generic_string();
    request.databasePath = options.artifactDatabasePath.lexically_normal().generic_string();
    if (!dbState.roots.empty() && dbState.sources->FindById(meta.id))
        request.sourceDatabasePath = (GetEditorAssetRootLibraryPath(dbState.roots.front()) / "SourceAssetDB").generic_string();
    request.pendingManifests = dbState.imports.PendingManifests(request.databasePath);
    std::erase_if(request.pendingManifests, [](const auto& item)
                  { return !item.FindPrimaryArtifact(); });
    request.sourcePath = absolutePath.generic_string();
    request.metaPath = NLS::Core::GetAssetMetaPath(absolutePath).generic_string();
    request.targetPlatform = options.target.platform;
    request.targetArchitecture = options.target.architecture;
    request.targetGraphicsBackend = options.target.graphicsBackend;
    request.targetArtifactPlatform = options.target.artifactPlatform;
    request.targetShaderTarget = options.target.shaderTarget;
    request.targetTextureFormatPolicy = options.target.textureFormatPolicy;
    request.targetMaxTextureSize = options.target.maxTextureSize;
    request.maxTextureSize = options.maxTextureSize;
    request.force = options.force;
    request.modelContinuation = summary.pending.revision;
    for (const auto& id : summary.pending.sources)
    {
        const auto platform = NLS::Core::ResolveArtifactTargetPlatform(NLS::Core::AssetType::Texture, options.target.artifactPlatform);
        auto prepared = workingDatabase.BuildManifestForSource(id, platform);
        if (!prepared || !prepared->FindPrimaryArtifact())
        {
            summary.AddDiagnostic(NLS::Cook::CookSeverity::Error, "model-dependency-not-ready", "No prepared artifact for " + id.ToString(), absolutePath.generic_string());
            ++summary.failed;
            return true;
        }
        request.pendingManifests.push_back(std::move(*prepared));
    }

    std::optional<ImportCancellationTokenHandle> cancelToken;
    const std::atomic_bool* cancelFlag = nullptr;
    if (progressTracker && job.IsValid())
    {
        cancelToken = progressTracker->GetCancellationToken(job);
        if (cancelToken)
            cancelFlag = cancelToken->get().CancellationFlag();
    }

    const auto workerResult = pool.Submit(
        request,
        [&](const std::string& stage, const std::string& message)
        {
            if (!progressTracker || !job.IsValid())
                return;
            if (stage == "InputsCaptured")
                ReportImportProgress(dbState, *progressTracker, job, ImportPhase::SourceParse, 0.2, "Compiling captured asset inputs");
            else if (stage == "BeforeArtifactWrite")
                ReportImportProgress(dbState, *progressTracker, job, ImportPhase::ArtifactWrite, 0.8, "Writing asset artifact");
            else if (stage == "AfterArtifactWrite")
                ReportImportProgress(dbState, *progressTracker, job, ImportPhase::Commit, 0.9, "Publishing asset manifest");
            else if (!message.empty())
                ReportImportProgress(dbState, *progressTracker, job, ImportPhase::SourceParse, 0.2, message);
        },
        cancelFlag);
    if (workerResult.status == AssetImportWorkerResult::Status::Unavailable)
    {
        return false;
    }

    summary = {};
    summary.total = 1u;
    if (workerResult.status == AssetImportWorkerResult::Status::Dependencies)
    {
        summary.pending.revision = workerResult.revision;
        summary.pending.sources = workerResult.requiredSources;
        return true;
    }
    summary.cooked = workerResult.cooked;
    summary.skipped = workerResult.skipped;
    summary.failed = workerResult.failed;
    for (const auto& diagnostic : workerResult.diagnostics)
    {
        summary.diagnostics.push_back({diagnostic.severity == 2 ? NLS::Cook::CookSeverity::Error : diagnostic.severity == 1 ? NLS::Cook::CookSeverity::Warning :
                                                                                                                              NLS::Cook::CookSeverity::Info,
                                       diagnostic.code,
                                       diagnostic.message,
                                       diagnostic.path});
    }

    const auto makeOutcome = [&](const bool succeeded)
    {
        NLS::Cook::CookAssetOutcome outcome;
        outcome.assetPath = absolutePath.generic_string();
        outcome.inputMeta = meta;
        outcome.metaIsFile = true;
        outcome.succeeded = succeeded;
        outcome.skipped = succeeded && summary.cooked == 0u && summary.skipped > 0u;
        outcome.sourceContentHash = workerResult.sourceContentHash;
        outcome.metaContentHash = workerResult.metaContentHash;
        return outcome;
    };

    if (workerResult.status == AssetImportWorkerResult::Status::Crashed)
    {
        summary.failed = 1u;
        const auto path = ToEditorAssetPath(dbState, absolutePath);
        const auto previous = workingDatabase.BuildManifestForSource(meta.id, options.target.artifactPlatform);
        if (!previous || !previous->FindPrimaryArtifact())
        {
            NLS::Core::ArtifactManifest fallback;
            fallback.sourceAssetId = meta.id;
            fallback.sourcePath = path;
            fallback.importerId = "default";
            fallback.targetPlatform = options.target.artifactPlatform;
            PublishArtifactManifestToMemory(dbState, std::move(fallback));
        }
        summary.diagnostics.push_back({NLS::Cook::CookSeverity::Error,
                                       "assetdatabase-import-worker-crashed",
                                       workerResult.error,
                                       path});
        summary.assets.push_back(makeOutcome(false));
        return true;
    }
    if (workerResult.status != AssetImportWorkerResult::Status::Succeeded)
    {
        if (workerResult.status == AssetImportWorkerResult::Status::Failed && summary.failed == 0u)
            ++summary.failed;
        if (!workerResult.error.empty())
        {
            summary.diagnostics.push_back({NLS::Cook::CookSeverity::Error,
                                           workerResult.status == AssetImportWorkerResult::Status::Cancelled ? "assetdatabase-import-cancelled" : "assetdatabase-import-worker-failed",
                                           workerResult.error,
                                           absolutePath.generic_string()});
        }
        summary.assets.push_back(makeOutcome(false));
        return true;
    }

    const auto parent = std::find_if(workerResult.manifests.begin(), workerResult.manifests.end(), [&](const auto& item)
                                     { return item.sourceAssetId == meta.id && item.targetPlatform == options.target.artifactPlatform && item.importerId == meta.importerId && item.FindPrimaryArtifact(); });
    if (parent == workerResult.manifests.end())
    {
        summary.failed = 1u;
        summary.diagnostics.push_back({NLS::Cook::CookSeverity::Error, "assetdatabase-import-worker-invalid", "Worker result is missing the requested source and platform.", absolutePath.generic_string()});
        summary.assets.push_back(makeOutcome(false));
        return true;
    }
    for (const auto& changed : workerResult.manifests)
        workingDatabase.UpsertManifest(changed, changed.sourcePath, NLS::Core::ArtifactRecordStatus::UpToDate);

    auto outcome = makeOutcome(true);
    outcome.subAssetKey = parent->primarySubAssetKey;
    summary.assets.push_back(std::move(outcome));
    return true;
}

bool RefreshSingleInternal(State& dbState, const std::string& assetPath, ImportProgressTracker* progressTracker, const ImportJobId job, const bool refreshDatabase, const bool force, std::unordered_set<NLS::Core::AssetId>& dependencyStack)
{
    if (!IsEditorMode(dbState))
        return false;

    const auto absolutePath = ResolveAssetPath(dbState, assetPath);
    if (absolutePath.empty() || !NLS::Core::FilesystemQuery::IsRegularFile(absolutePath).value)
        return false;
    if (refreshDatabase && !Refresh(dbState))
        return false;

    const auto cancellation = progressTracker && job.IsValid() ? progressTracker->GetCancellationToken(job) : std::optional<ImportCancellationTokenHandle>{};
    const auto cancelled = [&]
    {
        return cancellation && cancellation->get().IsCancellationRequested();
    };
    if (progressTracker && job.IsValid())
        ReportImportProgress(dbState, *progressTracker, job, ImportPhase::SourceParse, 0.1, "Compiling asset");
    if (cancelled())
        return false;

    bool syntheticMeta = false;
    const auto meta = LoadMetaForPath(dbState, assetPath, &syntheticMeta);
    const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, absolutePath);
    if (!meta || !root)
        return false;
    if (!dependencyStack.insert(meta->id).second)
    {
        AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-dependency-cycle", absolutePath, "Asset import dependency cycle detected while refreshing the dependency closure.");
        return false;
    }
    struct DependencyStackGuard final
    {
        std::unordered_set<NLS::Core::AssetId>& stack;
        NLS::Core::AssetId id;
        ~DependencyStackGuard() { stack.erase(id); }
    } dependencyGuard{dependencyStack, meta->id};

    auto options = EditorCookOptions(*root, *meta, GetArtifactRootForAssetPath(dbState, absolutePath), GetArtifactStagingRootForAssetPath(dbState, absolutePath), GetArtifactDatabasePathForAssetPath(dbState, absolutePath), force);
    if (cancellation)
        options.cancel = cancellation->get().CancellationFlag();
    const auto databaseKey = options.artifactDatabasePath.lexically_normal().generic_string();
    NLS::Cook::CookSummary summary;
    std::optional<NLS::Core::ArtifactManifest> manifest;
    std::vector<std::pair<NLS::Core::ArtifactManifest, NLS::Core::AssetType>> committedDependencies;
    // Imports cook against a private ImportedAssetDB snapshot without holding
    // the project database lock, so independent assets can compile in parallel.
    // The publish lock is taken only around each artifact-write window (see
    // the stage callbacks below), and the commit at the end merges this
    // import's manifests onto the latest database under the database lock.
    std::unique_lock<std::mutex> publishLock;
    NLS::Core::ImportedAssetDB workingDatabase;
    {
        std::unique_lock databaseLock(NLS::Core::ArtifactDatabasePathMutex(options.artifactDatabasePath));
        if (NLS::Core::FilesystemQuery::Exists(options.artifactDatabasePath / "data.mdb").value && !workingDatabase.Load(options.artifactDatabasePath))
        {
            AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-artifactdb-read-failed", options.artifactDatabasePath, workingDatabase.GetLastError());
            return false;
        }
    }
    for (const auto& pending : dbState.imports.PendingManifests(databaseKey))
        workingDatabase.UpsertManifest(pending, pending.sourcePath, NLS::Core::ArtifactRecordStatus::UpToDate);

    if (progressTracker && job.IsValid())
    {
        options.assetProgress = [&](const std::filesystem::path&, NLS::Cook::CookAssetStage stage)
        {
            // Never invoke subscribers while holding the publish lock: they may
            // import other assets reentrantly. Snapshot changes no longer abort
            // the cook; the commit merges onto the latest database and its
            // validator re-checks source/meta revisions before publishing.
            if (stage == NLS::Cook::CookAssetStage::AfterArtifactWrite && publishLock.owns_lock())
                publishLock.unlock();
            switch (stage)
            {
                case NLS::Cook::CookAssetStage::InputsCaptured:
                    ReportImportProgress(dbState, *progressTracker, job, ImportPhase::SourceParse, 0.2, "Compiling captured asset inputs");
                    break;
                case NLS::Cook::CookAssetStage::BeforeArtifactWrite:
                    ReportImportProgress(dbState, *progressTracker, job, ImportPhase::ArtifactWrite, 0.8, "Writing asset artifact");
                    publishLock = std::unique_lock<std::mutex>(NLS::Core::ArtifactDatabasePathMutex(options.artifactRoot));
                    break;
                case NLS::Cook::CookAssetStage::AfterArtifactWrite:
                    ReportImportProgress(dbState, *progressTracker, job, ImportPhase::Commit, 0.9, "Publishing asset manifest");
                    break;
            }
        };
    }
    const auto* descriptor = NLS::Core::FindAssetTypeDescriptor(meta->assetTypeId.View());
    const auto* importer = descriptor ? NLS::Core::ImporterRegistry::Instance().SelectImporter(*descriptor, absolutePath) : nullptr;
    const bool isolated = importer && importer->requiresWorkerIsolation && importer->importerId == meta->importerId && !syntheticMeta;
    const bool handledByWorker = isolated && TryCookViaWorker(dbState, options, absolutePath, *meta, workingDatabase, progressTracker, job, summary);
    if (!handledByWorker)
        summary = NLS::Cook::AssetCompiler::CookAsset(options, absolutePath, *meta, workingDatabase, !syntheticMeta);
    if ((!summary.pending.sources.empty() || (summary.Succeeded() && !summary.assets.empty() && !summary.assets.front().subAssetKey.empty())) && !cancelled())
    {
        std::vector<std::pair<std::filesystem::path, NLS::Cook::CookAssetOutcome>> publicationInputs;
        std::vector<NLS::Cook::CookOptions> publicationOptions;
        std::unordered_set<NLS::Core::AssetId> cookedDependencies;
        std::function<bool(const NLS::Core::ArtifactManifest&)> cookDependencies;
        cookDependencies = [&](const NLS::Core::ArtifactManifest& dependencyManifest)
        {
            for (const auto& dependency : dependencyManifest.dependencies)
            {
                if (!IsDependencyKindAssetReference(dependency.kind))
                    continue;
                const auto dependencyId = ParseAssetId(dependency.value);
                if (!dependencyId.IsValid() || (cookedDependencies.contains(dependencyId) && !dependencyStack.contains(dependencyId)))
                    continue;
                cookedDependencies.insert(dependencyId);
                if (!dependencyStack.insert(dependencyId).second)
                {
                    AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-dependency-cycle", absolutePath, "Asset import dependency cycle detected at " + dependencyId.ToString());
                    return false;
                }
                struct NestedDependencyStackGuard final
                {
                    std::unordered_set<NLS::Core::AssetId>& stack;
                    NLS::Core::AssetId id;
                    ~NestedDependencyStackGuard() { stack.erase(id); }
                } nestedDependencyGuard{dependencyStack, dependencyId};
                const auto dependencyPath = GUIDToAssetPathImpl(dbState, dependencyId.ToString());
                if (dependencyPath.empty())
                {
                    // Embedded model textures are cooked into the working
                    // snapshot under deterministic GUIDs and have no source
                    // asset; accept them when already present there.
                    bool alreadyCooked = false;
                    for (const auto* record : workingDatabase.FindBySource(dependencyId))
                    {
                        if (record != nullptr && record->status == NLS::Core::ArtifactRecordStatus::UpToDate && !record->artifactPath.empty())
                        {
                            alreadyCooked = true;
                            break;
                        }
                    }
                    if (alreadyCooked)
                        continue;
                    AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-dependency-missing", absolutePath, "The imported asset dependency has no source path: " + dependencyId.ToString() + " (kind=" + std::to_string(static_cast<int>(dependency.kind)) + ", subAsset=" + dependency.hashOrVersion + ", mappedPath=" + GUIDToAssetPathImpl(dbState, dependencyId.ToString()) + ")");
                    return false;
                }
                const auto dependencyAbsolutePath = ResolveAssetPath(dbState, dependencyPath);
                bool dependencySyntheticMeta = false;
                const auto dependencyMeta = LoadMetaForPath(dbState, dependencyPath, &dependencySyntheticMeta);
                if (!dependencyMeta || dependencyAbsolutePath.empty())
                {
                    AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-dependency-missing", dependencyAbsolutePath, "The imported asset dependency source or metadata is unavailable: " + dependencyPath);
                    return false;
                }
                // A forced request rebuilds its selected asset. Dependencies
                // still use the shared compiler's freshness checks, except
                // when a cached artifact is damaged and must be repaired.
                // Dependencies are cooked with their own standalone options
                // (per-type target platform) rather than the parent's: copying
                // the parent options made texture dependencies miss their
                // standalone-platform manifests and recook every referenced
                // texture as editor-platform RGBA8 on each model import.
                NLS::Cook::CookOptions dependencyOptions;
                const auto* dependencyRoot = FindEditorAssetRootForAbsolutePath(dbState.roots, dependencyAbsolutePath);
                if (dependencyRoot)
                {
                    dependencyOptions = EditorCookOptions(
                        *dependencyRoot, *dependencyMeta, GetArtifactRootForAssetPath(dbState, dependencyAbsolutePath), GetArtifactStagingRootForAssetPath(dbState, dependencyAbsolutePath), GetArtifactDatabasePathForAssetPath(dbState, dependencyAbsolutePath), false);
                    dependencyOptions.cancel = options.cancel;
                    dependencyOptions.progress = options.progress;
                    dependencyOptions.assetProgress = options.assetProgress;
                }
                else
                {
                    dependencyOptions = options;
                    dependencyOptions.force = false;
                }
                // A dependency in a mounted library must share the parent transaction's
                // content root so its portable artifact path resolves inside the worker.
                if (!summary.pending.sources.empty() && dependencyOptions.artifactDatabasePath != options.artifactDatabasePath)
                {
                    dependencyOptions.artifactRoot = options.artifactRoot;
                    dependencyOptions.stagingRoot = options.stagingRoot;
                    dependencyOptions.artifactDatabasePath = options.artifactDatabasePath;
                }
                if (options.force)
                {
                    const auto cached = workingDatabase.BuildManifestForSource(
                        dependencyId, dependencyOptions.target.artifactPlatform);
                    const auto* dependencyRecord = FindRecordByEditorAssetPath(dbState, dependencyPath);
                    if (cached && dependencyRecord)
                    {
                        dependencyOptions.force = std::any_of(
                            cached->subAssets.begin(), cached->subAssets.end(), [&](const auto& artifact)
                            {
                                    const auto path = ResolveArtifactPathForRecord(dbState, *dependencyRecord, artifact.artifactPath);
                                    const auto hash = NLS::Core::BuildArtifactStorageFileNameFromFile(path);
                                    return hash.empty() || artifact.contentHash != "sha256:" + hash; });
                    }
                }
                const auto dependencySummary = NLS::Cook::AssetCompiler::CookAsset(
                    dependencyOptions, dependencyAbsolutePath, *dependencyMeta, workingDatabase, !dependencySyntheticMeta);
                for (const auto& diagnostic : dependencySummary.diagnostics)
                    summary.diagnostics.push_back(diagnostic);
                summary.cooked += dependencySummary.cooked;
                summary.skipped += dependencySummary.skipped;
                summary.unsupported += dependencySummary.unsupported;
                summary.failed += dependencySummary.failed;
                for (const auto& outcome : dependencySummary.assets)
                {
                    summary.assets.push_back(outcome);
                    if (outcome.succeeded)
                    {
                        publicationInputs.emplace_back(dependencyAbsolutePath, outcome);
                        publicationOptions.push_back(dependencyOptions);
                    }
                }
                if (!dependencySummary.Succeeded())
                    return false;
                const auto childManifest = workingDatabase.BuildManifestForSource(
                    dependencyMeta->id, dependencyOptions.target.artifactPlatform);
                if (childManifest && !cookDependencies(*childManifest))
                    return false;
            }
            return true;
        };
        if (!summary.pending.sources.empty())
        {
            NLS::Core::ArtifactManifest inputs;
            for (const auto& id : summary.pending.sources)
                NLS::Core::AddAssetReferenceDependency(inputs.dependencies, id, "texture:main");
            if (!cookDependencies(inputs) || cancelled())
                return false;

            auto dependencies = std::move(summary);
            summary = {};
            summary.pending = std::move(dependencies.pending);
            if (!TryCookViaWorker(dbState, options, absolutePath, *meta, workingDatabase, progressTracker, job, summary) || !summary.Succeeded() || summary.assets.empty() || cancelled())
            {
                for (const auto& diagnostic : summary.diagnostics)
                    AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, diagnostic.code, absolutePath, diagnostic.message);
                return false;
            }
            summary.cooked += dependencies.cooked;
            summary.skipped += dependencies.skipped;
            summary.diagnostics.insert(summary.diagnostics.end(), dependencies.diagnostics.begin(), dependencies.diagnostics.end());
            summary.assets.insert(summary.assets.end(), dependencies.assets.begin(), dependencies.assets.end());
        }
        publicationInputs.insert(publicationInputs.begin(), {absolutePath, summary.assets.front()});
        publicationOptions.insert(publicationOptions.begin(), options);
        if (summary.assets.front().skipped && !workingDatabase.IsSnapshotCurrent(options.artifactDatabasePath))
        {
            AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-artifactdb-conflict", options.artifactDatabasePath, "ArtifactDB changed while the cached import was checked; retry the import.");
            return false;
        }
        manifest = workingDatabase.BuildManifestForSource(meta->id, options.target.artifactPlatform);
        if (!manifest || !manifest->FindPrimaryArtifact())
            return false;

        if (!cookDependencies(*manifest))
            return false;

        // The closure cooks dependencies after the parent, so a changed
        // dependency source (recooked above) leaves the parent manifest
        // referencing the previous dependency hash. Recook the parent
        // against the updated snapshot so publication validates.
        if (!NLS::Cook::AssetCompiler::AreArtifactBuildInputsCurrent(*manifest, workingDatabase))
        {
            if (meta->assetType == NLS::Core::AssetType::ModelScene && handledByWorker)
            {
                AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "model-dependency-changed", absolutePath, "Model dependencies changed before publication. Retry import.");
                return false;
            }
            auto recookSummary = NLS::Cook::AssetCompiler::CookAsset(
                options, absolutePath, *meta, workingDatabase, !syntheticMeta);
            if (!recookSummary.Succeeded() || recookSummary.assets.empty())
                return false;
            for (const auto& diagnostic : recookSummary.diagnostics)
                summary.diagnostics.push_back(diagnostic);
            auto recookedManifest = workingDatabase.BuildManifestForSource(
                meta->id, options.target.artifactPlatform);
            if (!recookedManifest || !recookedManifest->FindPrimaryArtifact())
                return false;
            manifest = std::move(recookedManifest);
            publicationInputs[0].second = recookSummary.assets.front();
            if (!summary.assets.empty())
                summary.assets[0] = recookSummary.assets.front();
            if (!cookDependencies(*manifest))
                return false;
        }

        std::vector<NLS::Core::AssetImportManager::Publication> changes;
        for (size_t i = 0; i < publicationInputs.size(); ++i)
        {
            const auto& [source, outcome] = publicationInputs[i];
            if (!outcome.succeeded || outcome.subAssetKey.empty())
                continue;
            const auto& target = publicationOptions[i].target.artifactPlatform;
            auto changed = workingDatabase.BuildManifestForSource(outcome.inputMeta.id, target);
            if (!changed)
                return false;
            changed->sourcePath = ToEditorAssetPath(dbState, source);
            // A parent can cook a missing child before the child's own probe reports a cache hit.
            auto& publication = changes.emplace_back(NLS::Core::AssetImportManager::Publication{
                source, std::move(*changed), outcome, publicationOptions[i], summary.cooked != 0u});
            if (!publication.write || outcome.inputMeta.assetType != NLS::Core::AssetType::ModelScene)
                continue;

            for (const auto& input : publication.manifest.dependencies)
            {
                if (input.kind != NLS::Core::AssetDependencyKind::ArtifactBuildInput)
                    continue;
                const auto reference = NLS::Core::AssetReference::Parse(input.value);
                const auto id = ParseAssetId(reference.guid);
                const auto texturePlatform = NLS::Core::ResolveArtifactTargetPlatform(NLS::Core::AssetType::Texture, target);
                const auto* record = workingDatabase.Find(id, reference.subAssetKey, texturePlatform);
                if (!record || record->importerId != "embedded-texture")
                    continue;
                auto generated = workingDatabase.BuildManifestForSource(id, texturePlatform);
                if (!generated || record->contentHash != input.hashOrVersion)
                    return false;
                publication.generated.push_back(std::move(*generated));
            }
        }
        const bool hasGenerated = std::any_of(changes.begin(), changes.end(), [](const auto& publication)
                                              { return !publication.generated.empty(); });
        if (dbState.imports.DefersPublication() || hasGenerated)
        {
            if (!dbState.imports.Stage(databaseKey, workingDatabase.SnapshotRevision(), std::move(changes)))
            {
                AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-artifactdb-conflict", options.artifactDatabasePath, "The catalog changed during deferred publication.");
                return false;
            }
            if (!dbState.imports.DefersPublication() && !FlushPublications(dbState))
                return false;
        }
        else if (summary.cooked)
        {
            const std::lock_guard databaseLock(NLS::Core::ArtifactDatabasePathMutex(options.artifactDatabasePath));
            NLS::Core::ImportedAssetDB latest;
            if (NLS::Core::FilesystemQuery::Exists(options.artifactDatabasePath / "data.mdb").value && !latest.Load(options.artifactDatabasePath))
            {
                AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-artifactdb-read-failed", options.artifactDatabasePath, latest.GetLastError());
                return false;
            }
            std::vector<std::optional<NLS::Core::ArtifactManifest>> previous;
            previous.reserve(changes.size());
            for (const auto& change : changes)
            {
                previous.push_back(latest.BuildManifestForSource(change.manifest.sourceAssetId, change.manifest.targetPlatform));
                latest.UpsertManifest(change.manifest, change.manifest.sourcePath, NLS::Core::ArtifactRecordStatus::UpToDate);
            }

            bool validationFailed = false;
            const auto validate = [&](std::string& error)
            {
                if (cancelled())
                {
                    error = "Asset import was cancelled before ArtifactDB commit.";
                    return false;
                }
                for (const auto& change : changes)
                {
                    if (!NLS::Cook::AssetCompiler::ValidatePublicationInputs(
                            *change.validationOptions, change.source, change.outcome, latest, error))
                    {
                        validationFailed = true;
                        return false;
                    }
                }
                return true;
            };

            std::unordered_set<std::string> written;
            for (size_t i = 0; i < changes.size(); ++i)
            {
                auto& change = changes[i];
                if (!written.insert(change.manifest.sourceAssetId.ToString() + "|" + change.manifest.targetPlatform).second)
                    continue;
                std::string error;
                if (!NLS::Core::WriteArtifactDatabaseManifest(
                        options.artifactDatabasePath, change.manifest, change.manifest.sourcePath, NLS::Core::ArtifactRecordStatus::UpToDate, previous[i] ? &*previous[i] : nullptr, &error, validate))
                {
                    const bool conflict = error.find("before incremental commit") != std::string::npos;
                    const auto code = cancelled()      ? "assetdatabase-import-cancelled" :
                                      validationFailed ? "assetdatabase-import-stale" :
                                      conflict         ? "assetdatabase-artifactdb-conflict" :
                                                         "assetdatabase-artifactdb-save-failed";
                    AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, code, options.artifactDatabasePath, std::move(error));
                    return false;
                }
            }
            for (auto& change : changes)
            {
                if (change.source != absolutePath)
                    committedDependencies.emplace_back(std::move(change.manifest), change.outcome.inputMeta.assetType);
            }
        }
    }

    for (const auto& diagnostic : summary.diagnostics)
    {
        const auto severity = diagnostic.severity == NLS::Cook::CookSeverity::Error ? NLS::Core::AssetDiagnosticSeverity::Error : diagnostic.severity == NLS::Cook::CookSeverity::Warning ? NLS::Core::AssetDiagnosticSeverity::Warning :
                                                                                                                                                                                            NLS::Core::AssetDiagnosticSeverity::Info;
        AddDiagnostic(dbState, severity, diagnostic.code, absolutePath, diagnostic.message);
    }
    if (!summary.Succeeded() || cancelled())
        return false;

    if (!manifest)
        return true;

    const auto publishedSubAssetKey = manifest->primarySubAssetKey;
    const bool deferPublication = dbState.imports.DefersPublication();
    if (!deferPublication)
    {
        for (auto& [dependencyManifest, type] : committedDependencies)
            PublishArtifactManifestToMemory(dbState, std::move(dependencyManifest), ShouldPublishKnownCurrentManifestSnapshotForAssetType(type));
        PublishArtifactManifestToMemory(dbState, std::move(*manifest), summary.cooked != 0u && ShouldPublishKnownCurrentManifestSnapshotForAssetType(meta->assetType));
    }
    if (summary.cooked != 0u && meta->assetType == NLS::Core::AssetType::ModelScene)
    {
        std::filesystem::path artifactPath;
        if (deferPublication)
        {
            const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
            const auto* artifact = manifest->FindSubAsset(publishedSubAssetKey);
            if (record && artifact)
                artifactPath = ResolveArtifactPathForRecord(dbState, *record, artifact->artifactPath);
        }
        else
            artifactPath = ResolveArtifactPathAtPathImpl(dbState, assetPath, publishedSubAssetKey);
        PendingImportedPrefabPreviewRegistration preview{
            GetEditorAssetRootLibraryPath(*root).parent_path(), meta->id, ToEditorAssetPath(dbState, absolutePath), publishedSubAssetKey, artifactPath.generic_string()};
        if (deferPublication)
        {
            dbState.imports.AfterPublication([&dbState, preview = std::move(preview)]() mutable
                                             { RegisterPrefabPreview(dbState, std::move(preview)); });
        }
        else
            RegisterPrefabPreview(dbState, std::move(preview));
    }
    return true;
}

std::filesystem::path ResolveArtifactPathForRecord(auto& dbState, const NLS::Core::SourceAssetRecord& record, const std::string& artifactPath)
{
    if (artifactPath.empty())
        return {};
    const auto path = std::filesystem::path(artifactPath).lexically_normal();
    if (!NLS::Core::IsArtifactStorageFileName(path.filename().generic_string()))
        return {};

    if (artifactPath == ToEditorAssetPath(dbState, record.absolutePath))
        return record.absolutePath;

    const auto artifactRoot = GetArtifactRootForAssetPath(dbState, record.absolutePath);
    if (artifactRoot.empty())
        return {};

    std::vector<std::filesystem::path> candidates;
    if (path.is_absolute())
    {
        candidates.push_back(NLS::Core::NormalizeAssetPath(path));
    }
    else
    {
        candidates.push_back(NLS::Core::NormalizeAssetPath(artifactRoot / path));
        if (NLS::Core::IsContentStorageArtifactPath(artifactPath))
            candidates.push_back(NLS::Core::NormalizeAssetPath(artifactRoot / path.parent_path().filename() / path.filename()));
        if (const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, record.absolutePath))
        {
            const auto projectRelative = NLS::Core::NormalizeAssetPath(GetEditorAssetRootLibraryPath(*root).parent_path() / path);
            if (std::find(candidates.begin(), candidates.end(), projectRelative) == candidates.end())
                candidates.push_back(projectRelative);
        }
    }

    for (const auto& candidate : candidates)
    {
        if (IsPhysicalRegularFileInsideEditorAssetRoot(candidate, artifactRoot))
        {
            return candidate;
        }
    }

    return {};
}

std::filesystem::path GetArtifactRootForAssetPath(auto& dbState, const std::filesystem::path& absolutePath)
{
    const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, absolutePath);
    if (!root)
        return {};
    return GetEditorAssetRootLibraryPath(*root) / "Artifacts";
}

// Staging only needs a directory that is unique per asset and stable across runs: everything
// written under it is temporary, and the committed path is assembled separately. The full
// 36-character guid spent path budget that the content-addressed artifact name (a 64-character
// SHA-256) needs -- a deep project root then pushed the staged write past Win32 MAX_PATH, where
// std::ofstream cannot open it and the only symptom was a bare open failure. Dropping the
// dashes and truncating keeps the same per-asset identity in 16 characters.
namespace
{
std::string ShortArtifactStagingKey(std::string guidText)
{
    guidText.erase(std::remove(guidText.begin(), guidText.end(), '-'), guidText.end());
    if (guidText.size() > 16u)
        guidText.resize(16u);
    return guidText;
}
} // namespace

std::filesystem::path GetArtifactStagingRootForAssetPath(auto& dbState, const std::filesystem::path& absolutePath)
{
    const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, absolutePath);
    if (!root)
        return {};
    const auto assetPath = ToEditorAssetPath(dbState, absolutePath);
    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    if (!record || !record->id.IsValid())
        return {};
    // Staging only needs a directory that is unique per asset and stable across runs, because
    // everything written under it is temporary and the committed path is built separately.
    // The full 36-character guid spent path budget that the content-addressed artifact name
    // (a 64-character SHA-256) needs: a deep project root then pushes the staged write past
    // Win32 MAX_PATH and std::ofstream cannot open it. The guid hash keeps the same identity
    // in 16 characters.
    return GetEditorAssetRootLibraryPath(*root) / "ArtifactStaging" / ShortArtifactStagingKey(record->id.ToString());
}

std::filesystem::path GetArtifactDatabasePathForAssetPath(auto& dbState, const std::filesystem::path& absolutePath)
{
    const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, absolutePath);
    if (!root)
        return {};
    return GetEditorAssetRootLibraryPath(*root) / "ArtifactDB";
}

void LoadPersistedArtifactManifests(State& dbState)
{
    NLS_PROFILE_NAMED_SCOPE("AssetDatabase::LoadPersistedArtifactManifests");
#if defined(NLS_ENABLE_TEST_HOOKS)
    ++PersistedManifestLoadCountForTestingStorage();
#endif
    auto loadedManifests = std::make_shared<ImportedSources>();
    RefreshInputs inputs;
    for (const auto& sourceEntry : dbState.sources->records)
    {
        const auto& record = sourceEntry.record;
        const auto* descriptor = record.assetTypeId.Empty() ? NLS::Core::FindAssetTypeDescriptor(record.assetType) : NLS::Core::FindAssetTypeDescriptor(std::string_view(record.assetTypeId.value));
        if (descriptor == nullptr || !descriptor->Has(NLS::Core::AssetTypeCapability::Compile) || !descriptor->Has(NLS::Core::AssetTypeCapability::RuntimeLoad))
        {
            continue;
        }

        const auto databasePath = GetArtifactDatabasePathForAssetPath(dbState, record.absolutePath);
        if (databasePath.empty())
            continue;

        auto [databaseIt, inserted] = inputs.catalogs.try_emplace(databasePath.lexically_normal());
        if (inserted && !NLS::Core::FilesystemQuery::Exists(databasePath).value)
            continue;
        if (inserted && !databaseIt->second.Load(databasePath))
        {
            auto message = std::string("ArtifactDB could not be read; reimport source assets.");
            if (!databaseIt->second.GetLastError().empty())
                message += " " + databaseIt->second.GetLastError();
            AddDiagnostic(dbState,
                          NLS::Core::AssetDiagnosticSeverity::Warning,
                          "assetdatabase-artifactdb-read-failed",
                          databasePath,
                          std::move(message));
            continue;
        }

        auto manifest = databaseIt->second.BuildManifestForSource(
            record.id,
            NLS::Core::ResolveArtifactTargetPlatform(record.assetType));
        if (!manifest.has_value())
            continue;

        if (manifest->sourceAssetId != record.id)
        {
            AddDiagnostic(dbState,
                          NLS::Core::AssetDiagnosticSeverity::Warning,
                          "assetdatabase-artifact-manifest-source-mismatch",
                          databasePath,
                          "ArtifactDB record belongs to a different source asset id.");
            continue;
        }

        const auto originalSubAssetCount = manifest->subAssets.size();
        auto filteredManifest = FilterContentStorageArtifacts(std::move(*manifest));
        if (filteredManifest.subAssets.size() != originalSubAssetCount)
        {
            AddDiagnostic(dbState,
                          NLS::Core::AssetDiagnosticSeverity::Warning,
                          "assetdatabase-artifact-manifest-invalid-payload-path",
                          databasePath,
                          "ArtifactDB contains a non-content-addressed payload path; reimport the source asset.");
            continue;
        }

        (*loadedManifests)[filteredManifest.sourceAssetId].manifest = std::move(filteredManifest);
    }

    {
        std::lock_guard manifestLock(dbState.manifestMutex);
        dbState.importedAssets = std::move(loadedManifests);
        PublishCurrentStateLocked(dbState);
    }

    ValidateImportedSources(dbState, inputs);
}

std::optional<NLS::Core::ArtifactManifest> LoadPersistedArtifactManifestForRecord(State& dbState, const NLS::Core::SourceAssetRecord& record)
{
    const auto databasePath = GetArtifactDatabasePathForAssetPath(dbState, record.absolutePath);
    if (databasePath.empty() || !NLS::Core::FilesystemQuery::Exists(databasePath).value)
        return std::nullopt;

    std::optional<NLS::Core::ArtifactManifest> manifest;
    {
        const std::lock_guard databaseLock(NLS::Core::ArtifactDatabasePathMutex(databasePath));
        manifest = NLS::Core::ReadArtifactDatabaseManifest(
            databasePath, record.id, NLS::Core::ResolveArtifactTargetPlatform(record.assetType));
    }
    if (!manifest || manifest->sourceAssetId != record.id)
        return std::nullopt;
    const auto count = manifest->subAssets.size();
    auto filtered = FilterContentStorageArtifacts(std::move(*manifest));
    if (filtered.subAssets.size() != count)
        return std::nullopt;
    NLS::Render::RegisterDistanceFieldManifest(filtered, GetArtifactRootForAssetPath(dbState, record.absolutePath));
    const std::lock_guard manifestLock(dbState.manifestMutex);
    MutablePublishedSources(dbState)[record.id] = {filtered};
    PublishCurrentStateLocked(dbState);
    return filtered;
}

void ValidateImportedSources(State& dbState, RefreshInputs& inputs)
{
    NLS_PROFILE_NAMED_SCOPE("AssetDatabase::ValidateImportedSources");
    std::vector<std::string> candidates;
    {
        std::lock_guard manifestLock(dbState.manifestMutex);
        const auto& manifests = PublishedSources(dbState);
        candidates.reserve(manifests.size());
        for (const auto& [sourceId, _] : manifests)
        {
            const auto* record = dbState.sources->FindById(sourceId);
            if (record == nullptr || !ShouldPublishKnownCurrentManifestSnapshotForAssetType(record->assetType))
            {
                continue;
            }

            const auto path = EditorPathForId(dbState, sourceId);
            if (!path.empty())
                candidates.push_back(path);
        }
    }

    // Only this pass runs directly against a committed scanner snapshot. Later queries must recheck the files.
    inputs.sourceHashes.reserve(dbState.sources->records.size());
    for (const auto& source : dbState.sources->records)
        inputs.sourceHashes.emplace(source.record.absolutePath.lexically_normal(), source.assetHash);
    for (const auto& candidate : candidates)
        IsArtifactManifestCurrentForAssetPathImpl(dbState, candidate, false, &inputs);
}

bool SaveArtifactManifestForAssetPath(State& dbState, const std::filesystem::path& absolutePath, const NLS::Core::ArtifactManifest& manifest, const bool deferFlush)
{
    const auto databasePath = GetArtifactDatabasePathForAssetPath(dbState, absolutePath);
    if (databasePath.empty())
        return false;

    auto sourcePath = ToEditorAssetPath(dbState, absolutePath);
    if (sourcePath.empty())
        return false;

    const auto metaPath = NLS::Core::GetAssetMetaPath(absolutePath);
    bool syntheticMeta = false;
    const auto meta = LoadMetaForPath(dbState, sourcePath, &syntheticMeta);
    NLS::Cook::CookAssetOutcome input;
    input.assetPath = sourcePath;
    input.sourceContentHash = NLS::Core::BuildArtifactStorageFileNameFromFile(absolutePath);
    input.metaContentHash = syntheticMeta ? std::string{} : NLS::Core::BuildArtifactStorageFileNameFromFile(metaPath);
    input.metaIsFile = !syntheticMeta;
    if (!meta || meta->id != manifest.sourceAssetId || input.sourceContentHash.empty() || (!syntheticMeta && input.metaContentHash.empty()))
    {
        AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-import-stale", absolutePath, "Asset source or metadata is unavailable or does not match the manifest.");
        return false;
    }
    input.inputMeta = *meta;
    input.succeeded = true;
    input.subAssetKey = manifest.primarySubAssetKey;
    const auto normalizedSource = NormalizeEditorAssetPath(sourcePath);
    const auto normalizedMeta = NormalizeEditorAssetPath(ToEditorAssetPath(dbState, metaPath));
    for (const auto& dependency : manifest.dependencies)
    {
        const auto dependencyPath = NormalizeEditorAssetPath(dependency.value);
        if (dependency.kind == NLS::Core::AssetDependencyKind::SourceFileHash && dependencyPath == normalizedSource)
        {
            const auto actual = dependency.hashOrVersion.starts_with("fnv1a64:") ? SourceFileContentHash(absolutePath) : input.sourceContentHash;
            if (actual != dependency.hashOrVersion)
            {
                AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-import-stale", absolutePath, "Asset source changed before its manifest was staged.");
                return false;
            }
        }
        if (dependency.kind == NLS::Core::AssetDependencyKind::SourceFileHash && dependencyPath == normalizedMeta && dependency.hashOrVersion != input.metaContentHash)
        {
            AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-import-stale", metaPath, "Asset metadata changed before its manifest was staged.");
            return false;
        }
        if (dependency.kind == NLS::Core::AssetDependencyKind::PathToGuidMapping && dependencyPath == normalizedMeta && dependency.hashOrVersion != AssetMetaStamp(metaPath, *meta))
        {
            AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-import-stale", metaPath, "Asset metadata changed before its manifest was staged.");
            return false;
        }
    }

    const auto databaseKey = databasePath.lexically_normal().generic_string();
    auto indexedManifest = manifest;
    indexedManifest.sourcePath = sourcePath;
    if (const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, absolutePath))
    {
        const auto base = GetEditorAssetRootLibraryPath(*root).parent_path();
        for (auto& artifact : indexedManifest.subAssets)
        {
            const auto path = NLS::Core::NormalizeAssetPath(artifact.artifactPath);
            if (path.is_absolute() && IsPathInsideEditorAssetRoot(path, base))
                artifact.artifactPath = path.lexically_relative(base).generic_string();
        }
    }
    auto revision = dbState.imports.PendingRevision(databaseKey);
    if (!revision)
    {
        const std::lock_guard databaseLock(NLS::Core::ArtifactDatabasePathMutex(databasePath));
        NLS::Core::ImportedAssetDB database;
        if (NLS::Core::FilesystemQuery::Exists(databasePath / "data.mdb").value && !database.Load(databasePath))
        {
            AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, "assetdatabase-artifactdb-read-failed", databasePath, database.GetLastError());
            return false;
        }
        revision = database.SnapshotRevision();
    }
    std::vector<NLS::Core::AssetImportManager::Publication> changes;
    changes.push_back({absolutePath, std::move(indexedManifest), std::move(input), std::nullopt, true});
    if (!dbState.imports.Stage(databaseKey, *revision, std::move(changes)))
        return false;
    return deferFlush || FlushPublications(dbState);
}

bool SaveArtifactDatabaseManifest(State& dbState, const NLS::Core::ArtifactManifest& manifest, const bool deferFlush)
{
    const auto editorPath = EditorPathForId(dbState, manifest.sourceAssetId);
    if (editorPath.empty())
        return false;
    const auto absolutePath = ResolveAssetPath(dbState, editorPath);
    if (absolutePath.empty())
        return false;

    return SaveArtifactManifestForAssetPath(dbState, absolutePath, manifest, deferFlush);
}

void PublishArtifactManifestToMemory(State& dbState, NLS::Core::ArtifactManifest manifest, const bool markKnownCurrent)
{
    const auto assetPath = GUIDToAssetPathImpl(dbState, manifest.sourceAssetId.ToString());
    std::optional<DistanceFieldBuildRequest> details;
    if (!markKnownCurrent && !assetPath.empty() && manifest.FindSubAsset(NLS::Render::DistanceFieldSourceKey) && DistanceFieldBuildService::CanSchedule())
    {
        const bool missing = std::any_of(manifest.subAssets.begin(), manifest.subAssets.end(), [&](const auto& artifact)
                                         { return artifact.artifactType == NLS::Core::ArtifactType::MeshDistanceField && artifact.loaderId == "mesh-distance-field" && (!manifest.FindSubAsset(artifact.subAssetKey + ":mip0") || !manifest.FindSubAsset(artifact.subAssetKey + ":mip1")); });
        const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, ResolveAssetPath(dbState, assetPath));
        if (missing && root && root->mountPath.generic_string() == "Assets" && !DistanceFieldBuildService::IsBuilding(GetEditorAssetRootLibraryPath(*root).parent_path(), assetPath))
        {
            details.emplace();
            details->projectRoot = GetEditorAssetRootLibraryPath(*root).parent_path();
            details->assetPath = assetPath;
            details->sourceIdentityHint = NLS::Render::DistanceFieldSourceManifestIdentity(manifest);
        }
    }
    if (!assetPath.empty())
        NLS::Render::RegisterDistanceFieldManifest(manifest,
                                                   GetArtifactRootForAssetPath(dbState, ResolveAssetPath(dbState, assetPath)));
    {
        std::lock_guard manifestLock(dbState.manifestMutex);
        const auto status = markKnownCurrent ? NLS::Core::ArtifactRecordStatus::UpToDate : NLS::Core::ArtifactRecordStatus::Unknown;
        MutablePublishedSources(dbState)[manifest.sourceAssetId] = {std::move(manifest), status};
        PublishCurrentStateLocked(dbState);
    }
    if (!markKnownCurrent && !assetPath.empty() && !dbState.imports.DefersPublication())
        IsArtifactManifestCurrentForAssetPathImpl(dbState, assetPath);
    if (details)
        DistanceFieldBuildService::Queue(std::move(*details));
}

bool FlushPublications(State& dbState)
{
    if (dbState.imports.DefersPublication())
        return true;

    using Status = NLS::Core::ArtifactDatabaseSaveStatus;
    bool ok = true;
    auto batches = dbState.imports.TakeBatches();
    for (auto& [key, batch] : batches)
    {
        const std::filesystem::path path(key);
        std::unique_lock databaseLock(NLS::Core::ArtifactDatabasePathMutex(path));
        NLS::Core::ImportedAssetDB database;
        auto status = Status::Succeeded;
        std::string error;
        if (NLS::Core::FilesystemQuery::Exists(path / "data.mdb").value && !database.Load(path))
        {
            status = Status::StorageError;
            error = database.GetLastError();
        }
        else if (database.SnapshotRevision() != batch.revision)
        {
            status = Status::Conflict;
            error = "ArtifactDB changed during the batch.";
        }

        std::vector<NLS::Core::ArtifactManifest> writes;
        for (const auto& input : batch.sources)
        {
            if (input.write)
            {
                database.UpsertManifest(input.manifest, input.manifest.sourcePath, NLS::Core::ArtifactRecordStatus::UpToDate);
                writes.push_back(input.manifest);
                for (const auto& generated : input.generated)
                {
                    database.UpsertManifest(generated, generated.sourcePath, NLS::Core::ArtifactRecordStatus::UpToDate);
                    writes.push_back(generated);
                }
            }
        }
        const auto validate = [&](std::string& reason)
        {
            for (const auto& input : batch.sources)
            {
                const auto* root = FindEditorAssetRootForAbsolutePath(dbState.roots, input.source);
                const auto meta = input.outcome.metaIsFile ? NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(input.source)) :
                                                             std::optional<NLS::Core::AssetMeta>(input.outcome.inputMeta);
                if (!root || !meta || (!input.outcome.metaIsFile && !root->readOnly))
                {
                    reason = "Asset source or metadata is unavailable before ArtifactDB commit: " + input.source.generic_string();
                    return false;
                }
                auto options = input.validationOptions ? *input.validationOptions :
                                                         EditorCookOptions(*root, *meta, GetArtifactRootForAssetPath(dbState, input.source), GetArtifactStagingRootForAssetPath(dbState, input.source), path);
                if (!input.validationOptions)
                    options.target.artifactPlatform = input.manifest.targetPlatform;
                if (options.target.artifactPlatform != input.manifest.targetPlatform || !NLS::Cook::AssetCompiler::ValidatePublicationInputs(options, input.source, input.outcome, database, reason))
                    return false;
            }
            return true;
        };
        if (status == Status::Succeeded)
        {
            if (!writes.empty())
            {
                if (!database.SaveSourcesIfUnchanged(path, writes, validate))
                {
                    status = database.GetLastSaveStatus();
                    error = database.GetLastError();
                }
            }
            else if (!validate(error))
                status = Status::ValidationFailed;
            else if (!database.IsSnapshotCurrent(path))
            {
                status = Status::Conflict;
                error = "ArtifactDB changed during input validation.";
            }
        }
        databaseLock.unlock();
        if (status != Status::Succeeded)
        {
            const auto code = status == Status::Conflict         ? "assetdatabase-artifactdb-conflict" :
                              status == Status::ValidationFailed ? "assetdatabase-import-stale" :
                                                                   "assetdatabase-artifactdb-save-failed";
            AddDiagnostic(dbState, NLS::Core::AssetDiagnosticSeverity::Error, code, path, "ArtifactDB could not be saved. " + error);
            for (auto it = batch.rollback.rbegin(); it != batch.rollback.rend(); ++it)
                (*it)();
            ok = false;
            continue;
        }
        for (auto& item : batch.sources)
        {
            const bool current = item.validationOptions && item.write && ShouldPublishKnownCurrentManifestSnapshotForAssetType(item.outcome.inputMeta.assetType);
            PublishArtifactManifestToMemory(dbState, std::move(item.manifest), current);
        }
    }
    dbState.imports.FinishPublication(ok);
    return ok;
}

std::string MakeSubAssetKey(const AssetObjectRecord& asset)
{
    return ToArtifactTypeKey(asset.artifactType) + ":" + asset.name;
}

bool IsWritableAssetPath(State& dbState, const std::filesystem::path& absolutePath)
{
    if (absolutePath.empty())
        return false;
    return IsEditorAssetPathWritable(dbState.roots, absolutePath);
}

bool IsMutableAssetRecord(State& dbState, const std::string& assetPath)
{
    const auto* record = FindRecordByEditorAssetPath(dbState, assetPath);
    return record && !record->readOnly && IsWritableAssetPath(dbState, record->absolutePath);
}

void RebuildPathIndexes(State& dbState)
{
    auto aliases = std::make_shared<EditorSourceAliases>();
    aliases->reserve(dbState.sources->records.size());
    for (const auto& entry : dbState.sources->records)
    {
        const auto& record = entry.record;
        const auto alias = ToEditorAssetPath(dbState, record.absolutePath);
        if (alias.empty())
            continue;

        const auto [existing, inserted] = aliases->try_emplace(alias, record.absolutePath);
        if (inserted)
            continue;

        const auto* previous = dbState.sources->FindByPath(existing->second);
        if (previous && previous->readOnly && record.readOnly)
            continue;
        if (previous && previous->readOnly != record.readOnly && IsProjectOverrideAllowedForReadOnlyAlias(alias))
        {
            if (!record.readOnly)
                existing->second = record.absolutePath;
            continue;
        }
        AddDiagnostic(dbState,
                      NLS::Core::AssetDiagnosticSeverity::Error,
                      "assetdatabase-editor-path-alias",
                      record.absolutePath,
                      "Multiple mounted asset roots produced the same editor asset path.");
    }
    dbState.sourceAliases = std::move(aliases);
}

void AddDiagnostic(State& dbState, const NLS::Core::AssetDiagnosticSeverity severity, std::string code, std::filesystem::path path, std::string message)
{
    std::lock_guard lock(dbState.diagnosticsMutex);
    dbState.diagnostics.push_back({severity,
                                   std::move(code),
                                   {},
                                   std::move(path),
                                   std::move(message)});
}

NLS::Core::AssetDiagnostics SnapshotDiagnostics(State& dbState)
{
    std::lock_guard lock(dbState.diagnosticsMutex);
    return dbState.diagnostics;
}

void RecordImportActivity(State& dbState, const std::string& assetPath, const bool succeeded, const std::chrono::steady_clock::duration duration)
{
    const EditorAssetRoot* targetRoot = nullptr;
    for (const auto& root : dbState.roots)
    {
        if (!root.readOnly)
        {
            targetRoot = &root;
            break;
        }
    }
    if (!targetRoot)
        return;

    static std::mutex activityMutex;
    std::lock_guard lock(activityMutex);

    const auto activityPath = GetEditorAssetRootLibraryPath(*targetRoot) / "Editor" / "import-activity.jsonl";
    std::error_code error;
    if (!activityPath.parent_path().empty())
    {
        std::string diagnostics;
        if (!NLS::Core::GetFileSystem().CreatePath(activityPath.parent_path().string(), &diagnostics))
            return;
    }
    if (std::filesystem::exists(activityPath, error) && std::filesystem::file_size(activityPath, error) > 10u * 1024u * 1024u)
    {
        std::filesystem::rename(activityPath, activityPath.string() + ".1", error);
        error.clear();
    }

    const auto now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char timestamp[32] = {};
    std::strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%SZ", &utc);

    std::string escapedPath;
    escapedPath.reserve(assetPath.size());
    for (const char character : assetPath)
    {
        if (character == '"' || character == '\\')
            escapedPath.push_back('\\');
        escapedPath.push_back(character);
    }
    const auto line = "{\"ts\":\"" + std::string(timestamp) + "\",\"asset\":\"" + escapedPath + "\",\"ok\":" + (succeeded ? "true" : "false") + ",\"ms\":" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(duration).count()) + ",\"diagnostics\":" + std::to_string(SnapshotDiagnostics(dbState).size()) + "}\n";

    std::ofstream output(activityPath, std::ios::binary | std::ios::app);
    if (output)
        output << line;
}

bool RejectRuntimeEditorApi(State& dbState, std::string apiName)
{
    AddDiagnostic(dbState,
                  NLS::Core::AssetDiagnosticSeverity::Error,
                  "assetdatabase-editor-api-unavailable-at-runtime",
                  {},
                  std::move(apiName));
    return false;
}

bool IsEditorMode(auto& dbState)
{
    if constexpr (!std::is_same_v<std::remove_cvref_t<decltype(dbState)>, State>)
        return true;
    else
        return dbState.mode == AssetDatabaseAccessMode::Editor;
}

const ImportedSources& PublishedSources(auto& dbState)
{
    static const ImportedSources kEmptyManifests;
    return dbState.importedAssets ? *dbState.importedAssets : kEmptyManifests;
}

ImportedSources& MutablePublishedSources(State& dbState)
{
    if (!dbState.importedAssets)
    {
        dbState.importedAssets = std::make_shared<ImportedSources>();
    }
    else if (dbState.importedAssets.use_count() != 1)
    {
        dbState.importedAssets = std::make_shared<ImportedSources>(*dbState.importedAssets);
    }
    return *dbState.importedAssets;
}

} // namespace

NLS::Cook::CookOptions MakeEditorCookOptions(
    const EditorAssetRoot& root,
    const NLS::Core::AssetMeta& meta,
    const std::filesystem::path& artifactRoot,
    const std::filesystem::path& stagingRoot,
    const std::filesystem::path& databasePath,
    const bool force)
{
    return EditorCookOptions(root, meta, artifactRoot, stagingRoot, databasePath, force);
}

bool IsSourceVersionCurrent(std::span<const EditorAssetRoot> roots, uint64_t version)
{
    if (roots.empty())
        return false;
    const auto directory = GetEditorAssetRootLibraryPath(roots.front()) / "SourceAssetDB";
    return GetScanner()->IsCurrent(directory, version);
}

std::unordered_map<std::filesystem::path, std::string> ReadCurrentSourceHashes(
    const EditorAssetRoot& root,
    std::span<const std::filesystem::path> paths)
{
    return GetScanner()->ReadCurrentHashes(GetEditorAssetRootLibraryPath(root) / "SourceAssetDB", paths);
}

NLS::Core::SourceAssetDBRefreshResult RefreshSources(
    std::span<const EditorAssetRoot> roots,
    std::span<const std::filesystem::path> paths)
{
    if (roots.empty())
        return {};
    const auto directory = GetEditorAssetRootLibraryPath(roots.front()) / "SourceAssetDB";

    std::vector<NLS::Core::SourceAssetRoot> mounts;
    mounts.reserve(roots.size());
    for (const auto& root : roots)
        mounts.push_back({root.path, root.readOnly, root.identityNamespace});
    return GetScanner()->RefreshAndWait(directory, mounts, paths);
}

void RegisterGeneratedPrefab(std::span<const EditorAssetRoot> roots, GeneratedPrefabState state)
{
    const auto key = MakeKey(roots, AssetDatabaseAccessMode::Editor);
    if (key.second.empty() || !state.sourceAssetId.IsValid() || state.subAssetKey.empty())
        return;
    state.generatedReadOnly = state.editPolicy == GeneratedPrefabEditPolicy::ReadOnlyGenerated;
    const auto identity = std::make_pair(state.sourceAssetId, state.subAssetKey);
    auto& registry = GetRegistry();
    const std::lock_guard lock(registry.mutex);
    registry.generatedPrefabs[key].insert_or_assign(identity, std::move(state));
}

std::optional<GeneratedPrefabState> FindGeneratedPrefabState(
    std::span<const EditorAssetRoot> roots, Core::AssetId sourceAssetId, const std::string& subAssetKey)
{
    auto& registry = GetRegistry();
    const std::lock_guard lock(registry.mutex);
    const auto& projects = registry.generatedPrefabs;
    const auto project = projects.find(MakeKey(roots, AssetDatabaseAccessMode::Editor));
    if (project == projects.end())
        return std::nullopt;
    const auto found = project->second.find({sourceAssetId, subAssetKey});
    if (found == project->second.end())
        return std::nullopt;
    return found->second;
}

size_t GetGeneratedPrefabStateCount(std::span<const EditorAssetRoot> roots)
{
    auto& registry = GetRegistry();
    const std::lock_guard lock(registry.mutex);
    const auto& projects = registry.generatedPrefabs;
    const auto project = projects.find(MakeKey(roots, AssetDatabaseAccessMode::Editor));
    return project == projects.end() ? 0u : project->second.size();
}

bool Initialize(std::span<const EditorAssetRoot> roots)
{
    NLS_PROFILE_NAMED_SCOPE("AssetDatabase::Initialize");
    auto project = FindState(roots, AssetDatabaseAccessMode::Editor);
    const std::lock_guard projectLock(project->operationMutex);
    if (!Refresh(*project))
        return false;
    auto& registry = GetRegistry();
    const std::lock_guard lock(registry.mutex);
    const auto found = registry.databases.find(MakeKey(roots, AssetDatabaseAccessMode::Editor));
    if (found == registry.databases.end() || found->second != project)
        return false;
    registry.current = std::move(project);
    return true;
}

bool Close(std::span<const EditorAssetRoot> roots, AssetDatabaseAccessMode mode)
{
    const auto project = FindState(roots, mode, false);
    const auto key = MakeKey(roots, mode);
    auto& registry = GetRegistry();
    std::unique_lock<std::recursive_mutex> projectLock;
    if (project)
    {
        projectLock = std::unique_lock(project->operationMutex);
        if (project->imports.DefersPublication())
            return false;
    }
    const std::lock_guard lock(registry.mutex);
    const auto found = registry.databases.find(key);
    if (found != registry.databases.end() && found->second != project)
        return false;
    if (registry.current == project)
        registry.current.reset();
    registry.databases.erase(key);
    registry.generatedPrefabs.erase(key);
    return true;
}

void Shutdown()
{
    auto& registry = GetRegistry();
    std::map<Key, std::shared_ptr<State>> retired;
    {
        const std::lock_guard lock(registry.mutex);
        registry.current.reset();
        retired.swap(registry.databases);
        registry.generatedPrefabs.clear();
    }
    const std::lock_guard lock(registry.scannerMutex);
    registry.scanner.reset();
}

void SetImportMode(ImportMode mode, AssetRoots roots)
{
    WithState(roots, AssetDatabaseAccessMode::Editor, [mode](State& db)
              { db.importMode = mode; });
}

ImportMode GetImportMode(AssetRoots roots)
{
    return WithState(roots, AssetDatabaseAccessMode::Editor, [](const State& db)
                     { return db.importMode; });
}

bool IsInitialized(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    const auto project = FindState(roots, mode, false);
    if (!project)
        return false;
    const std::lock_guard lock(project->operationMutex);
    return project->sources->ok;
}

const NLS::Core::ArtifactManifest* FindPublishedManifest(
    const AssetDatabasePublishedState& state,
    const std::string& assetPath,
    NLS::Core::AssetId assetId)
{
    if (!state.importedAssets)
        return nullptr;
    if (state.sourceAliases && state.sources)
    {
        const auto alias = state.sourceAliases->find(NormalizeEditorAssetPath(assetPath));
        if (alias != state.sourceAliases->end())
        {
            if (const auto* source = state.sources->FindByPath(alias->second))
                assetId = source->id;
        }
    }
    if (state.snapshotIndex)
    {
        const auto& index = *state.snapshotIndex;
        const auto found = index.assetIndexByCanonicalSourcePath.find(NormalizeEditorProjectAssetPath(assetPath));
        if (found != index.assetIndexByCanonicalSourcePath.end() && found->second < index.assets.size())
            assetId = index.assets[found->second].assetId;
    }
    const auto manifest = state.importedAssets->find(assetId);
    if (manifest == state.importedAssets->end())
        return nullptr;
    return &manifest->second.manifest;
}

std::optional<NLS::Core::ArtifactManifest> GetPublishedManifest(
    const AssetDatabasePublishedState& state,
    const std::string& assetPath,
    NLS::Core::AssetId assetId)
{
    if (const auto* manifest = FindPublishedManifest(state, assetPath, assetId))
        return *manifest;
    return std::nullopt;
}

std::optional<NLS::Engine::PrefabArtifact> LoadPrefabArtifactByAssetId(
    const NLS::Core::AssetId assetId,
    const std::string& subAssetKey,
    std::span<const EditorAssetRoot> roots,
    const NLS::Core::ImportedAssetDB::Publication* manifests)
{
    NLS::Base::PerformanceStageScope loadScope(
        NLS::Base::PerformanceStageDomain::Prefab,
        "LoadPrefabArtifact",
        NLS::Base::PerformanceStageThread::Main);

    if (!assetId.IsValid() || subAssetKey.empty())
        return std::nullopt;

    NLS::Core::ArtifactManifest manifestCopy;
    NLS::Core::ImportedArtifact prefabArtifactCopy;
    if (manifests)
    {
        const auto found = manifests->find(assetId);
        if (found != manifests->end())
            manifestCopy = found->second.manifest;
    }

    if (!manifests && !manifestCopy.sourceAssetId.IsValid())
    {
        for (const auto& root : roots)
        {
            const auto databasePath = GetEditorAssetRootLibraryPath(root) / "ArtifactDB";
            const std::lock_guard databaseLock(NLS::Core::ArtifactDatabasePathMutex(databasePath));
            auto persistedManifest = NLS::Core::ReadArtifactDatabaseManifest(databasePath, assetId, "editor");
            if (persistedManifest.has_value() && persistedManifest->sourceAssetId == assetId)
            {
                manifestCopy = FilterContentStorageArtifacts(std::move(*persistedManifest));
                break;
            }
        }
    }

    if (!manifestCopy.sourceAssetId.IsValid())
        return std::nullopt;

    const auto* prefabArtifact = manifestCopy.FindSubAsset(subAssetKey);
    if (!prefabArtifact || prefabArtifact->artifactType != NLS::Core::ArtifactType::Prefab)
        return std::nullopt;
    prefabArtifactCopy = *prefabArtifact;

    std::filesystem::path artifactPath;
    const auto rawPath = std::filesystem::path(prefabArtifactCopy.artifactPath).lexically_normal();
    if (rawPath.empty())
        return std::nullopt;
    for (const auto& root : roots)
    {
        artifactPath = ResolvePhysicalArtifactFileFromLibraryPath(root, rawPath);
        if (!artifactPath.empty())
            break;
    }

    if (artifactPath.empty())
        return std::nullopt;

    const auto prefabPayload = ReadValidatedPrefabPayload(artifactPath, prefabArtifactCopy, assetId, subAssetKey);
    if (!prefabPayload.has_value())
        return std::nullopt;

    std::vector<NLS::Engine::PrefabResolvedAsset> resolvedAssets;
    for (const auto& artifact : manifestCopy.subAssets)
    {
        if (artifact.artifactType == NLS::Core::ArtifactType::Prefab)
            continue;

        auto expectedType = NLS::Engine::PrefabResolvedAssetTypeForArtifactType(artifact.artifactType);
        if (!expectedType.empty())
        {
            auto resolvedArtifactPath = std::filesystem::path(artifact.artifactPath).lexically_normal();
            for (const auto& root : roots)
            {
                const auto candidate = ResolvePhysicalArtifactFileFromLibraryPath(root, resolvedArtifactPath);
                if (!candidate.empty())
                {
                    resolvedArtifactPath = candidate;
                    break;
                }
            }

            resolvedAssets.push_back({artifact.sourceAssetId,
                                      std::move(expectedType),
                                      artifact.subAssetKey,
                                      resolvedArtifactPath.generic_string()});
        }
    }

    const bool generatedModelPrefab = manifestCopy.importerId == "scene-model";
    return LoadPrefabArtifactFromPayload(
        *prefabPayload,
        assetId,
        manifestCopy,
        subAssetKey,
        std::move(resolvedAssets),
        NLS::Engine::PrefabImportOptions{
            .trustResolvedAssets = generatedModelPrefab,
            .trustGraphValidation = generatedModelPrefab},
        generatedModelPrefab);
}

void SetResidentPrefabPreviewRegistry(
    std::shared_ptr<ResidentPrefabPreviewRegistry> registry,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    WithState(roots, mode, [&](State& db)
              { db.previewRegistry = std::move(registry); });
}

bool Refresh(AssetRoots roots, AssetDatabaseAccessMode mode, NLS::Core::AssetDiagnostics* diagnostics)
{
    const auto project = FindState(roots, mode);
    if (!project)
    {
        if (diagnostics)
            diagnostics->clear();
        return false;
    }
    const std::lock_guard lock(project->operationMutex);
    auto& db = *project;
    const bool success = Refresh(db);
    if (diagnostics)
        *diagnostics = SnapshotDiagnostics(db);
    return success;
}

bool RefreshKnownSourceAssets(
    std::span<const std::filesystem::path> absoluteAssetPaths,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return RefreshKnownSourceAssets(db, absoluteAssetPaths); });
}

bool ImportAsset(
    const std::string& assetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode,
    NLS::Core::AssetDiagnostics* diagnostics)
{
    const auto project = FindState(roots, mode);
    if (!project)
    {
        if (diagnostics)
            diagnostics->clear();
        return false;
    }
    const std::lock_guard lock(project->operationMutex);
    auto& db = *project;
    const bool success = ImportAsset(db, assetPath);
    if (diagnostics)
        *diagnostics = SnapshotDiagnostics(db);
    return success;
}

bool ImportAsset(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return ImportAsset(db, assetPath, progressTracker); });
}

bool ImportAsset(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    size_t batchTotalAssets,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return ImportAsset(db, assetPath, progressTracker, batchTotalAssets); });
}

bool ReimportAsset(const std::string& assetPath, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return ReimportAsset(db, assetPath); });
}

bool ReimportAsset(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return ReimportAsset(db, assetPath, progressTracker); });
}

bool ReimportAsset(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    size_t batchTotalAssets,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return ReimportAsset(db, assetPath, progressTracker, batchTotalAssets); });
}

bool ReimportAsset(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    ImportJobId existingJob,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return ReimportAsset(db, assetPath, progressTracker, existingJob); });
}

bool ReimportAssetFromCurrentDatabase(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    size_t batchTotalAssets,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return ReimportAssetFromCurrentDatabase(db, assetPath, progressTracker, batchTotalAssets); });
}

bool ImportAssetFromCurrentDatabase(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    size_t batchTotalAssets,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return ImportAssetFromCurrentDatabase(db, assetPath, progressTracker, batchTotalAssets); });
}

bool ImportAssetsFromCurrentDatabase(
    std::span<const std::string> assetPaths,
    ImportProgressTracker& progressTracker,
    bool forceReimport,
    size_t batchTotalAssets,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return ImportAssetsFromCurrentDatabase(db, assetPaths, progressTracker, forceReimport, batchTotalAssets); },
                     true);
}

void BeginArtifactDatabaseFlushBatch(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    WithState(roots, mode, [](State& db)
              { BeginArtifactDatabaseFlushBatch(db); });
}

bool EndArtifactDatabaseFlushBatch(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [](State& db)
                     { return EndArtifactDatabaseFlushBatch(db); });
}

bool PrepareAssetImport(
    const std::string& assetPath,
    PreparedAssetImport& prepared,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return PrepareAssetImport(db, assetPath, prepared); });
}

bool CommitPreparedAssetImport(PreparedAssetImport& prepared, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return CommitPreparedAssetImport(db, prepared); });
}

bool AbortPreparedAssetImport(PreparedAssetImport& prepared, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return AbortPreparedAssetImport(db, prepared); });
}

void StartAssetEditing(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    WithState(roots, mode, [](State& db)
              { StartAssetEditing(db); });
}

bool StopAssetEditing(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [](State& db)
                     { return StopAssetEditing(db); });
}

std::string AssetPathToGUID(const std::string& assetPath, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return AssetPathToGUIDImpl(db, assetPath); });
}

std::string AssetPathToGUID(const AssetDatabasePublishedState& publication, const std::string& assetPath)
{
    return AssetPathToGUIDImpl(publication, assetPath);
}

std::string GUIDToAssetPath(const std::string& guid, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return GUIDToAssetPathImpl(db, guid); });
}

std::string GUIDToAssetPath(const AssetDatabasePublishedState& publication, const std::string& guid)
{
    return GUIDToAssetPathImpl(publication, guid);
}

std::optional<AssetDatabaseRecord> LoadMainAssetAtPath(
    const std::string& assetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     {
                         ResolveOnDemand(db, assetPath);
                         return LoadMainAssetAtPathImpl(db, assetPath); });
}

std::optional<AssetDatabaseRecord> LoadMainAssetAtPath(
    const AssetDatabasePublishedState& publication,
    const std::string& assetPath)
{
    return LoadMainAssetAtPathImpl(publication, assetPath);
}

std::vector<AssetDatabaseRecord> LoadAllAssetsAtPath(
    const std::string& assetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     {
                         ResolveOnDemand(db, assetPath);
                         return LoadAllAssetsAtPathImpl(db, assetPath); });
}

std::vector<AssetDatabaseRecord> LoadAllAssetsAtPath(
    const AssetDatabasePublishedState& publication,
    const std::string& assetPath)
{
    return LoadAllAssetsAtPathImpl(publication, assetPath);
}

std::optional<AssetDatabaseRecord> LoadSubAssetAtPath(
    const std::string& assetPath,
    const std::string& subAssetKey,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     {
                         ResolveOnDemand(db, assetPath);
                         return LoadSubAssetAtPath(db, assetPath, subAssetKey); });
}

std::filesystem::path ResolveArtifactPathAtPath(
    const std::string& assetPath,
    const std::string& subAssetKey,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     {
                         ResolveOnDemand(db, assetPath);
                         return ResolveArtifactPathAtPathImpl(db, assetPath, subAssetKey); });
}

std::filesystem::path ResolveArtifactPathAtPath(
    const AssetDatabasePublishedState& publication,
    const std::string& assetPath,
    const std::string& subAssetKey)
{
    return ResolveArtifactPathAtPathImpl(publication, assetPath, subAssetKey);
}

std::optional<NLS::Engine::PrefabArtifact> LoadPrefabArtifactAtPath(
    const std::string& assetPath,
    const std::string& subAssetKey,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     {
                         ResolveOnDemand(db, assetPath);
                         return LoadPrefabArtifactAtPath(db, assetPath, subAssetKey); });
}

bool MoveAsset(
    const std::string& sourceAssetPath,
    const std::string& destinationAssetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return MoveAsset(db, sourceAssetPath, destinationAssetPath); });
}

bool RenameAsset(
    const std::string& assetPath,
    const std::string& newName,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return RenameAsset(db, assetPath, newName); });
}

bool CopyAsset(
    const std::string& sourceAssetPath,
    const std::string& destinationAssetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return CopyAsset(db, sourceAssetPath, destinationAssetPath); });
}

bool DeleteAsset(const std::string& assetPath, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return DeleteAsset(db, assetPath); });
}

std::string CreateFolder(
    const std::string& parentFolder,
    const std::string& folderName,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return CreateFolder(db, parentFolder, folderName); });
}

bool IsValidFolder(const std::string& assetPath, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return IsValidFolder(db, assetPath); });
}

std::string GenerateUniqueAssetPath(
    const std::string& desiredAssetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return GenerateUniqueAssetPath(db, desiredAssetPath); });
}

void AddArtifactManifest(NLS::Core::ArtifactManifest manifest, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    WithState(roots, mode, [&](State& db)
              { AddArtifactManifest(db, std::move(manifest)); });
}

std::optional<NLS::Core::ArtifactManifest> PublishDistanceFieldArtifactPatch(
    const std::string& assetPath,
    const std::string& expectedSourceIdentity,
    const std::string& expectedImportSettings,
    const std::map<std::string, std::string>& expectedDistanceFieldSettings,
    const std::vector<NLS::Core::ArtifactPayload>& payloads,
    const std::vector<std::string>& removedSubAssets,
    const NLS::Core::IArtifactWriteCancellation* cancellation,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return PublishDistanceFieldArtifactPatch(db, assetPath, expectedSourceIdentity, expectedImportSettings, expectedDistanceFieldSettings, payloads, removedSubAssets, cancellation); });
}

std::optional<NLS::Core::ArtifactManifest> GetArtifactManifestForAssetPath(
    const std::string& assetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return GetArtifactManifestForAssetPath(db, assetPath); });
}

std::optional<NLS::Core::ArtifactManifest> GetResolvedArtifactManifestForAssetPath(
    const std::string& assetPath, AssetRoots roots)
{
    const auto resolve = [&](State& db) -> std::optional<NLS::Core::ArtifactManifest>
    {
        auto manifest = GetArtifactManifestForAssetPath(db, assetPath);
        if (!manifest)
            return std::nullopt;

        const auto* record = FindRecordByEditorAssetPath(db, assetPath);
        if (!record || manifest->sourceAssetId != record->id)
            return std::nullopt;

        const auto artifactRoot = GetArtifactRootForAssetPath(db, record->absolutePath);
        for (auto& artifact : manifest->subAssets)
        {
            const auto path = ResolvePhysicalArtifactFileInsideRoot(artifactRoot, artifact.artifactPath);
            if (path.empty())
                return std::nullopt;
            artifact.artifactPath = path.generic_string();
        }
        return manifest;
    };
    return WithState(roots, AssetDatabaseAccessMode::Editor, resolve);
}

bool IsArtifactManifestCurrentForAssetPath(
    const std::string& assetPath,
    bool startupCacheValidatedArtifacts,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return IsArtifactManifestCurrentForAssetPathImpl(db, assetPath, startupCacheValidatedArtifacts); });
}

bool IsArtifactManifestCurrentForAssetPath(
    const AssetDatabasePublishedState& publication,
    const std::string& assetPath,
    bool startupCacheValidatedArtifacts)
{
    return IsArtifactManifestCurrentForAssetPathUncachedImpl(publication, assetPath, startupCacheValidatedArtifacts);
}

bool IsReadOnlyAssetPath(const std::string& assetPath, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return IsReadOnlyAssetPath(db, assetPath); });
}

bool IsArtifactManifestKnownCurrentForAssetPath(
    const std::string& assetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return IsArtifactManifestKnownCurrentForAssetPathImpl(db, assetPath); });
}

bool IsArtifactManifestKnownCurrentForAssetPath(
    const AssetDatabasePublishedState& publication,
    const std::string& assetPath)
{
    return IsArtifactManifestKnownCurrentForAssetPathImpl(publication, assetPath);
}

std::shared_ptr<const AssetDatabasePublishedState> GetPublishedState(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [](State& db)
                     { return GetPublishedState(db); });
}

std::optional<std::string> TryGetRootRelativeAssetPath(
    const std::string& ownerAssetPath,
    const std::filesystem::path& path,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return TryGetRootRelativeAssetPath(db, ownerAssetPath, path); });
}

std::optional<std::string> TryGetCompilerRelativeAssetPath(
    const std::string& ownerAssetPath,
    const std::filesystem::path& path,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return TryGetCompilerRelativeAssetPath(db, ownerAssetPath, path); });
}

std::vector<std::string> GetDependencies(
    const std::string& assetPath,
    bool recursive,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return GetDependencies(db, assetPath, recursive); });
}

std::vector<std::string> FindAssets(
    const std::string& filter,
    const std::vector<std::string>& searchInFolders,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return FindAssets(db, filter, searchInFolders); });
}

bool SetLabels(
    const std::string& assetPath,
    std::vector<std::string> labels,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return SetLabels(db, assetPath, std::move(labels)); });
}

std::vector<std::string> GetLabels(const std::string& assetPath, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return GetLabels(db, assetPath); });
}

std::vector<std::string> GetAllLabels(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [](State& db)
                     { return GetAllLabels(db); });
}

bool SetAssetPackNameAndVariant(
    const std::string& assetPath,
    std::string packName,
    std::string packVariant,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return SetAssetPackNameAndVariant(db, assetPath, std::move(packName), std::move(packVariant)); });
}

std::optional<AssetPackMetadata> GetAssetPackNameAndVariant(
    const std::string& assetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return GetAssetPackNameAndVariant(db, assetPath); });
}

std::optional<std::string> TryGetEditorAssetPath(
    const std::filesystem::path& path,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return TryGetEditorAssetPath(db, path); });
}

std::vector<NLS::Engine::AssetPackBuildInput> GetAssetPackBuildInputs(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [](State& db)
                     { return GetAssetPackBuildInputs(db); });
}

bool CreateAsset(
    const AssetObjectRecord& asset,
    const std::string& assetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return CreateAsset(db, asset, assetPath); });
}

bool CreateTextAsset(
    const std::string& contents,
    const std::string& assetPath,
    NLS::Core::AssetId assetId,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return CreateTextAsset(db, contents, assetPath, assetId); });
}

bool AddObjectToAsset(
    const AssetObjectRecord& asset,
    const std::string& assetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return AddObjectToAsset(db, asset, assetPath); });
}

bool ExtractAsset(
    const AssetDatabaseRecord& asset,
    const std::string& destinationAssetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return ExtractAsset(db, asset, destinationAssetPath); });
}

bool Contains(const AssetDatabaseRecord& asset, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return Contains(db, asset); });
}

bool IsMainAsset(const AssetDatabaseRecord& asset, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return IsMainAsset(db, asset); });
}

bool IsSubAsset(const AssetDatabaseRecord& asset, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return IsSubAsset(db, asset); });
}

bool IsForeignAsset(const AssetDatabaseRecord& asset, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return IsForeignAsset(db, asset); });
}

bool IsNativeAsset(const AssetDatabaseRecord& asset, AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return IsNativeAsset(db, asset); });
}

std::filesystem::path GetArtifactRootForAssetPathForTesting(
    const std::string& assetPath,
    AssetRoots roots,
    AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [&](State& db)
                     { return GetArtifactRootForAssetPathForTesting(db, assetPath); });
}

size_t GetQueuedImportCount(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [](State& db)
                     { return GetQueuedImportCount(db); });
}

size_t GetCompletedImportCount(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [](State& db)
                     { return GetCompletedImportCount(db); });
}

NLS::Core::AssetDiagnostics GetDiagnostics(AssetRoots roots, AssetDatabaseAccessMode mode)
{
    return WithState(roots, mode, [](State& db)
                     { return SnapshotDiagnostics(db); });
}
} // namespace AssetDatabase
#if defined(NLS_ENABLE_TEST_HOOKS)
void ResetAssetDatabaseFullSourceRefreshCountForTesting()
{
    FullSourceRefreshCountForTestingStorage() = 0u;
}

size_t GetAssetDatabaseFullSourceRefreshCountForTesting()
{
    return FullSourceRefreshCountForTestingStorage();
}

void ResetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting()
{
    LastKnownSourceRefreshAssetCountForTestingStorage() = 0u;
}

size_t GetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting()
{
    return LastKnownSourceRefreshAssetCountForTestingStorage();
}

void ResetAssetDatabasePersistedManifestLoadCountForTesting()
{
    PersistedManifestLoadCountForTestingStorage() = 0u;
}

size_t GetAssetDatabasePersistedManifestLoadCountForTesting()
{
    return PersistedManifestLoadCountForTestingStorage();
}

void ResetAssetDatabaseArtifactManifestCurrentCheckCountForTesting()
{
    ArtifactManifestCurrentCheckCountForTestingStorage() = 0u;
}

size_t GetAssetDatabaseArtifactManifestCurrentCheckCountForTesting()
{
    return ArtifactManifestCurrentCheckCountForTestingStorage();
}

void ResetAssetDatabaseSourceFileContentHashReadCountForTesting()
{
    SourceFileContentHashReadCountForTestingStorage() = 0u;
}

size_t GetAssetDatabaseSourceFileContentHashReadCountForTesting()
{
    return SourceFileContentHashReadCountForTestingStorage();
}

void ResetAssetDatabasePrefabArtifactLoadCountForTesting()
{
    PrefabArtifactLoadCountForTestingStorage() = 0u;
}

size_t GetAssetDatabasePrefabArtifactLoadCountForTesting()
{
    return PrefabArtifactLoadCountForTestingStorage();
}
#endif
} // namespace NLS::Editor
