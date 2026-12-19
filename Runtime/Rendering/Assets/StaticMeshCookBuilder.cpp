#include "Rendering/Assets/StaticMeshCookBuilder.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"

#include "Assets/SerializedFile.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <limits>
#include <locale>
#include <system_error>

#if defined(_WIN32)
#include <Windows.h>
#endif

namespace NLS::Render
{
namespace
{
constexpr uint32_t kStaticMeshArtifactSchemaVersion = 3u;
constexpr const char* kStaticMeshCookIdentityDependency = "static-mesh-lod-build-identity";

std::string MeshContentIdentity(const MeshArtifactData& mesh)
{
    const auto bytes = SerializeMeshArtifactPayload(mesh);
    return bytes.empty() ? std::string("empty") : NLS::Core::BuildArtifactStorageFileName(bytes.data(), bytes.size());
}

std::vector<uint8_t> ReadFileBytes(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input)
        return {};

    const auto size = input.tellg();
    if (size <= 0)
        return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    input.seekg(0, std::ios::beg);
    input.read(reinterpret_cast<char*>(bytes.data()), size);
    return input ? bytes : std::vector<uint8_t> {};
}

bool HasMatchingBuildIdentity(
    const NLS::Core::SerializedFileMetadata& metadata,
    const std::string& expectedIdentity)
{
    return std::any_of(
        metadata.dependencies.begin(),
        metadata.dependencies.end(),
        [&expectedIdentity](const NLS::Core::AssetDependencyRecord& dependency)
        {
            return dependency.kind == NLS::Core::AssetDependencyKind::RuntimeComponentCapability &&
                dependency.value == kStaticMeshCookIdentityDependency &&
                dependency.hashOrVersion == expectedIdentity;
        });
}

std::optional<MeshArtifactData> ReadCookedLOD0(
    const std::vector<uint8_t>& bytes,
    const std::string& expectedIdentity)
{
    const auto container = NLS::Core::ReadSerializedFileView(
        bytes,
        NLS::Core::ArtifactType::Mesh,
        kStaticMeshArtifactSchemaVersion,
        NLS::Core::SerializedFilePayloadValidation::VerifyHash);
    if (!container.has_value() ||
        !HasMatchingBuildIdentity(container->metadata, expectedIdentity))
    {
        return {};
    }
    auto bundle = DeserializeMeshArtifactBundle(bytes);
    if (!bundle || bundle->lodResources.empty())
        return {};
    return std::move(bundle->lodResources.front().mesh);
}

bool ReplaceFileAtomically(
    const std::filesystem::path& source,
    const std::filesystem::path& destination)
{
#if defined(_WIN32)
    return MoveFileExW(
        source.c_str(),
        destination.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code error;
    std::filesystem::rename(source, destination, error);
    return !error;
#endif
}

bool WriteFileAtomically(
    const std::filesystem::path& path,
    const std::vector<uint8_t>& bytes)
{
    std::error_code error;
std::string directoryDiagnostics;
    if (!path.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(path.parent_path().string(), &directoryDiagnostics))

        return false;

    auto temporaryPath = path;
    temporaryPath += ".tmp-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    {
        std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
        if (!output)
            return false;
        output.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
        output.flush();
        if (!output)
        {
            output.close();
            (void)NLS::Core::GetFileSystem().Delete(temporaryPath.string(), /*recurse=*/false);
            return false;
        }
    }

    if (ReplaceFileAtomically(temporaryPath, path))
        return true;

    (void)NLS::Core::GetFileSystem().Delete(temporaryPath.string(), /*recurse=*/false);
    return false;
}

std::vector<uint8_t> BuildStoredCookArtifact(
    const StaticMeshCookRequest& request,
    const MeshArtifactBundle& bundle,
    const std::string& buildIdentity)
{
    std::vector<uint8_t> payload;
    if (bundle.lodResources.size() == 1u)
    {
        payload = SerializeMeshArtifactPayload(bundle.lodResources.front().mesh);
    }
    else
    {
        payload = SerializeMeshArtifactBundle(bundle);
    }
    if (payload.empty())
        return {};

    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Mesh;
    metadata.schemaName = "mesh";
    metadata.schemaVersion = kStaticMeshArtifactSchemaVersion;
    metadata.importerId = request.importerId;
    metadata.importerVersion = request.importerVersion;
    metadata.targetPlatform = request.targetPlatform;
    metadata.dependencies = {
        {NLS::Core::AssetDependencyKind::SourceAssetGuid,
         request.sourceAssetIdentity,
         request.sourceContentHash},
        {NLS::Core::AssetDependencyKind::SourceFileHash,
         request.sourceAssetIdentity,
         request.sourceContentHash},
        {NLS::Core::AssetDependencyKind::BuildTarget,
         request.targetPlatform,
         request.targetPlatform},
        {NLS::Core::AssetDependencyKind::ImporterVersion,
         request.importerId,
         std::to_string(request.importerVersion)},
        {NLS::Core::AssetDependencyKind::PostprocessorVersion,
         "static-mesh-lod-builder",
         std::to_string(request.postprocessorVersion)},
        {NLS::Core::AssetDependencyKind::RuntimeComponentCapability,
         kStaticMeshCookIdentityDependency,
         buildIdentity},
        {NLS::Core::AssetDependencyKind::RuntimeComponentCapability,
         request.reducerId,
         std::to_string(request.reducerVersion)}};
    if (request.sourceContentHash.empty())
        std::erase_if(metadata.dependencies, [](const auto& dependency)
                      { return dependency.kind == NLS::Core::AssetDependencyKind::SourceFileHash || dependency.kind == NLS::Core::AssetDependencyKind::SourceAssetGuid; });
    return NLS::Core::WriteSerializedFile(std::move(metadata), payload);
}
}

std::string BuildStaticMeshCookIdentity(
    const StaticMeshCookRequest& request,
    const StaticMeshLODSettingsRegistry& settings)
{
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream.precision(std::numeric_limits<float>::max_digits10);
    stream
        << "sourceAsset=" << request.sourceAssetIdentity
        << "|sourceHash=" << request.sourceContentHash
        << "|lod0=" << MeshContentIdentity(request.importedLOD0)
        << "|lodGroup=" << request.sourceAsset.lodGroup
        << "|minLOD=" << request.sourceAsset.minLOD
        << "|maxLOD=" << request.sourceAsset.maxLOD
        << "|autoScreen=" << (request.sourceAsset.autoComputeLODScreenSize ? 1u : 0u)
        << "|sourceModels=" << request.sourceAsset.sourceModels.size();
    for (size_t index = 0u; index < request.sourceAsset.sourceModels.size(); ++index)
    {
        const auto& sourceModel = request.sourceAsset.sourceModels[index];
        stream
            << "|lod" << index << ".kind=" << static_cast<uint32_t>(sourceModel.sourceKind)
            << "|lod" << index << ".screen=" << sourceModel.screenSize
            << "|lod" << index << ".mesh=" << MeshContentIdentity(sourceModel.mesh);
    }
    if (const auto* preset = settings.Find(request.sourceAsset.lodGroup))
    {
        stream
            << "|preset.count=" << preset->numLODs
            << "|preset.percent=" << preset->lodPercentTriangles
            << "|preset.error=" << preset->pixelError;
    }
    stream
        << "|importer=" << request.importerId << ':' << request.importerVersion
        << "|post=" << request.postprocessorVersion
        << "|reducer=" << request.reducerId << ':' << request.reducerVersion
        << "|schema=" << kStaticMeshArtifactSchemaVersion
        << "|target=" << request.targetPlatform;
    return stream.str();
}

StaticMeshCookResult BuildStaticMeshCookArtifact(
    const StaticMeshCookRequest& request,
    const StaticMeshLODSettingsRegistry& settings)
{
    StaticMeshCookResult result;
    result.buildIdentity = BuildStaticMeshCookIdentity(request, settings);
    if (request.requireOutputFile && request.outputPath.empty())
    {
        result.diagnostics.push_back("static-mesh-cook-output-path-missing");
        return result;
    }

    if (!request.outputPath.empty() && NLS::Core::FilesystemQuery::IsRegularFile(request.outputPath).value)
    {
        auto cachedBytes = ReadFileBytes(request.outputPath);
        if (auto mesh = ReadCookedLOD0(cachedBytes, result.buildIdentity))
        {
            result.cookedLOD0 = std::move(*mesh);
            result.success = true;
            result.cacheHit = true;
            result.artifactBytes = std::move(cachedBytes);
            return result;
        }
    }

    auto build = BuildStaticMeshLODArtifact(
        request.sourceAsset,
        request.importedLOD0,
        settings);
    if (!build.success)
    {
        result.diagnostics = build.diagnostics;
        return result;
    }

    result.artifactBytes = BuildStoredCookArtifact(
        request,
        build.bundle,
        result.buildIdentity);
    if (result.artifactBytes.empty())
    {
        result.diagnostics.push_back("static-mesh-cook-serialization-failed");
        return result;
    }
    if (!request.outputPath.empty() && !WriteFileAtomically(request.outputPath, result.artifactBytes))
    {
        if (request.requireOutputFile)
        {
            result.artifactBytes.clear();
            result.diagnostics.push_back("static-mesh-cook-publish-failed");
            return result;
        }
        result.diagnostics.push_back("static-mesh-lod-cache-write-failed");
    }

    result.cookedLOD0 = std::move(build.bundle.lodResources.front().mesh);
    result.success = true;
    return result;
}
}
