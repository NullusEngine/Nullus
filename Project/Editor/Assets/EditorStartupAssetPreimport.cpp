#include "Assets/EditorStartupAssetPreimport.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"

#include "Assets/AssetDatabase.h"
#include "Assets/ArtifactDatabasePatch.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/EditorAssetDatabase.h"
#include "Assets/EditorAssetPath.h"
#include "Assets/AssetPipelineVersions.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/ImporterRegistry.h"
#include "Assets/ImportedAssetDB.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Cook/CookTypes.h"
#include "Debug/Logger.h"
#include "Guid.h"
#include "Profiling/Profiler.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <sys/stat.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <future>
#include <functional>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace NLS::Editor
{
namespace
{
constexpr const char* kProjectStandardPbrShaderPath = "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader";
// Older indexes could certify an owner after only its build inputs were republished.
constexpr const char* kStartupAssetPreimportStampVersion = "12";
constexpr const char* kStartupAssetPreimportStampPath = "Library/Editor/StartupAssetPreimport.stamp";
constexpr std::array<uint8_t, 8u> kStartupAssetPreimportBinaryMagic {
    'N', 'L', 'S', 'S', 'P', 'I', 'D', 'X'};
constexpr uint32_t kStartupAssetPreimportBinarySchemaVersion = 4u;
constexpr uint64_t kMaxStartupAssetPreimportIndexEntryCount = 4u * 1024u * 1024u;
constexpr uint32_t kMaxStartupAssetPreimportIndexStringSize = 16u * 1024u * 1024u;

struct PreparedPrefabCachePreflightSummary
{
    size_t attemptedCount = 0u;
    size_t preparedCount = 0u;
};

struct StartupAssetPreimportSourceEntry
{
    std::string rootMount;
    std::string relativePath;
    std::string stamp;
    std::string contentHash;
    std::string fingerprint;
    // Per-asset import key (INC-01): FNV-1a over the asset's own content
    // hash, its .meta settings hash, the importer/build-target component for
    // its asset type, and the content hashes of its manifest dependencies.
    // This entry is current iff this hash still matches the recomputed one;
    // there is no global stamp deciding freshness for every asset at once.
    std::string inputHash;
    std::filesystem::path absolutePath;
};

struct StartupAssetPreimportArtifactEntry
{
    std::string relativePath;
    std::string stamp;
    std::string contentHash;
    std::string fingerprint;
};

struct StartupAssetPreimportDependencyEntry
{
    std::string ownerAssetPath;
    std::string relativePath;
    std::string stamp;
    std::string contentHash;
    std::string fingerprint;
};

struct StartupAssetPreimportDirectoryEntry
{
    std::string rootMount;
    std::string relativePath;
    std::string stamp;
    std::filesystem::path absolutePath;
};

struct StartupAssetPreimportIndex
{
    std::string projectRoot;
    // Soft signal only: a changed ArtifactDB means another writer may have
    // touched manifests, so startup re-asks the façade per asset whether its
    // manifest is still current. It never invalidates source/artifact caches.
    std::string artifactDatabaseStamp;
    std::vector<StartupAssetPreimportSourceEntry> sources;
    std::vector<StartupAssetPreimportDirectoryEntry> sourceDirectories;
    std::vector<StartupAssetPreimportDependencyEntry> dependencies;
    std::vector<StartupAssetPreimportArtifactEntry> artifacts;
    // Editor asset paths whose import failed but whose source is unchanged;
    // retained as negative-cache entries so later launches skip them.
    std::vector<std::string> failedSources;
    bool loadedFromLegacyText = false;
};

struct StartupAssetPreimportCacheAnalysis
{
    bool cacheHit = false;
    std::optional<std::vector<std::filesystem::path>> changedSourcePaths;
    std::vector<std::filesystem::path> targetedRefreshSourceAssetPaths;
    std::vector<std::string> candidatePreimportAssetPaths;
    std::vector<std::filesystem::path> currentSourceAssetPaths;
    std::vector<StartupAssetPreimportSourceEntry> currentSources;
    std::vector<StartupAssetPreimportDependencyEntry> currentDependencies;
    std::optional<StartupAssetPreimportIndex> loadedIndex;
    bool patchLoadedIndexOnCacheHit = false;
    bool startupCacheValidatedArtifactPayloads = false;
    bool startupCacheValidatedManifestFreshness = false;
    StartupAssetPreimportCacheValidationProfile profile;
};

struct StartupFileMetadata
{
    std::string stamp;
    std::string fingerprint;
    std::string fastStamp;
};

enum class StartupArtifactCacheValidationFailure
{
    None,
    MetadataUnavailable,
    ContentMismatch
};

struct StartupArtifactCacheValidationResult
{
    StartupArtifactCacheValidationFailure failure = StartupArtifactCacheValidationFailure::None;
    bool needsIndexPatch = false;
    std::string stamp;
    std::string fastStamp;
};

bool WriteStartupAssetPreimportIndex(
    const std::filesystem::path& stampPath,
    const StartupAssetPreimportIndex& index);

bool WriteLegacyStartupAssetPreimportIndex(
    const std::filesystem::path& stampPath,
    const StartupAssetPreimportIndex& index);

size_t& StartupAssetPreimportIndexLoadCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

size_t& StartupAssetPreimportSourceEnumerationCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

std::atomic_size_t& StartupAssetPreimportContentHashReadCountForTestingStorage()
{
    static std::atomic_size_t count {0u};
    return count;
}

std::atomic_size_t& StartupAssetPreimportFileMetadataQueryCountForTestingStorage()
{
    static std::atomic_size_t count {0u};
    return count;
}

size_t& StartupAssetPreimportFastFileMetadataQueryCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

size_t& StartupAssetPreimportShardWriteCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

size_t& StartupAssetPreimportFullIndexRebuildCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

size_t& StartupAssetPreimportPatchedIndexWriteCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

size_t& StartupAssetPreimportImporterFingerprintComputeCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

template<typename Function>
void ParallelForStartupCacheItems(const size_t itemCount, Function&& function)
{
    if (itemCount < 2u)
    {
        for (size_t index = 0u; index < itemCount; ++index)
            function(index);
        return;
    }

    constexpr size_t kMaxStartupCacheMetadataWorkers = 8u;
    const auto hardwareConcurrency = static_cast<size_t>(std::thread::hardware_concurrency());
    const auto maximumWorkerCount = hardwareConcurrency == 0u
        ? kMaxStartupCacheMetadataWorkers
        : std::clamp(hardwareConcurrency, size_t {1u}, kMaxStartupCacheMetadataWorkers);
    const auto workerCount = std::min(itemCount, maximumWorkerCount);
    if (workerCount == 1u)
    {
        for (size_t index = 0; index < itemCount; ++index)
            function(index);
        return;
    }
    std::atomic<size_t> nextIndex {0u};
    std::vector<std::thread> workers;
    workers.reserve(workerCount);
    for (size_t workerIndex = 0u; workerIndex < workerCount; ++workerIndex)
    {
        workers.emplace_back([&, workerIndex]()
        {
            NLS_PROFILE_REGISTER_THREAD("Asset Metadata Worker " + std::to_string(workerIndex));
            while (true)
            {
                const auto index = nextIndex.fetch_add(1u, std::memory_order_relaxed);
                if (index >= itemCount)
                    return;
                function(index);
            }
        });
    }
    for (auto& worker : workers)
        worker.join();
}

std::optional<StartupFileMetadata> FileMetadataForStartupCache(const std::filesystem::path& path)
{
    ++StartupAssetPreimportFileMetadataQueryCountForTestingStorage();
#if defined(_WIN32)
    const HANDLE handle = CreateFileW(
        path.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return std::nullopt;

    FILE_BASIC_INFO basicInfo {};
    if (!GetFileInformationByHandleEx(handle, FileBasicInfo, &basicInfo, sizeof(basicInfo)))
    {
        CloseHandle(handle);
        return std::nullopt;
    }

    LARGE_INTEGER fileSize {};
    if (!GetFileSizeEx(handle, &fileSize))
    {
        CloseHandle(handle);
        return std::nullopt;
    }

    FILE_ID_INFO fileId {};
    if (!GetFileInformationByHandleEx(handle, FileIdInfo, &fileId, sizeof(fileId)))
    {
        CloseHandle(handle);
        const auto stamp =
            std::to_string(fileSize.QuadPart) + ":" +
            std::to_string(basicInfo.LastWriteTime.QuadPart) + ":" +
            std::to_string(basicInfo.ChangeTime.QuadPart);
        return StartupFileMetadata {
            stamp,
            {},
            "fast:" + stamp
        };
    }

    CloseHandle(handle);

    const auto stamp =
        std::to_string(fileSize.QuadPart) + ":" +
        std::to_string(basicInfo.LastWriteTime.QuadPart) + ":" +
        std::to_string(basicInfo.ChangeTime.QuadPart);

    std::ostringstream fingerprint;
    fingerprint << "win:"
        << std::hex << fileId.VolumeSerialNumber << ':';
    for (const auto byte : fileId.FileId.Identifier)
    {
        fingerprint << std::setw(2) << std::setfill('0')
            << static_cast<unsigned int>(byte);
    }
    fingerprint << std::dec
        << ':' << fileSize.QuadPart
        << ':' << basicInfo.LastWriteTime.QuadPart
        << ':' << basicInfo.ChangeTime.QuadPart;
    return StartupFileMetadata {
        stamp,
        fingerprint.str(),
        "fast:" + stamp
    };
#else
    struct stat fileStat {};
    if (stat(path.string().c_str(), &fileStat) != 0)
        return std::nullopt;

#if defined(__APPLE__)
    const auto writeSeconds = static_cast<int64_t>(fileStat.st_mtimespec.tv_sec);
    const auto writeNanoseconds = static_cast<int64_t>(fileStat.st_mtimespec.tv_nsec);
    const auto changeSeconds = static_cast<int64_t>(fileStat.st_ctimespec.tv_sec);
    const auto changeNanoseconds = static_cast<int64_t>(fileStat.st_ctimespec.tv_nsec);
#else
    const auto writeSeconds = static_cast<int64_t>(fileStat.st_mtim.tv_sec);
    const auto writeNanoseconds = static_cast<int64_t>(fileStat.st_mtim.tv_nsec);
    const auto changeSeconds = static_cast<int64_t>(fileStat.st_ctim.tv_sec);
    const auto changeNanoseconds = static_cast<int64_t>(fileStat.st_ctim.tv_nsec);
#endif

    std::ostringstream stamp;
    stamp << static_cast<int64_t>(fileStat.st_size)
        << ':' << writeSeconds
        << ':' << writeNanoseconds
        << ':' << changeSeconds
        << ':' << changeNanoseconds;

    std::ostringstream fingerprint;
    fingerprint << "posix:"
        << static_cast<uint64_t>(fileStat.st_dev)
        << ':' << static_cast<uint64_t>(fileStat.st_ino)
        << ':' << static_cast<int64_t>(fileStat.st_size)
        << ':' << writeSeconds
        << ':' << writeNanoseconds
        << ':' << changeSeconds
        << ':' << changeNanoseconds;
    const auto stampText = stamp.str();
    return StartupFileMetadata {stampText, fingerprint.str(), "fast:" + stampText};
#endif
}

std::string FileStampForStartupCache(const std::filesystem::path& path)
{
#if defined(_WIN32)
    const HANDLE handle = CreateFileW(
        path.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};

    FILE_BASIC_INFO basicInfo {};
    if (!GetFileInformationByHandleEx(handle, FileBasicInfo, &basicInfo, sizeof(basicInfo)))
    {
        CloseHandle(handle);
        return {};
    }

    LARGE_INTEGER fileSize {};
    if (!GetFileSizeEx(handle, &fileSize))
    {
        CloseHandle(handle);
        return {};
    }

    CloseHandle(handle);

    return std::to_string(fileSize.QuadPart) + ":" +
        std::to_string(basicInfo.LastWriteTime.QuadPart) + ":" +
        std::to_string(basicInfo.ChangeTime.QuadPart);
#else
    struct stat fileStat {};
    if (stat(path.string().c_str(), &fileStat) != 0)
        return {};

#if defined(__APPLE__)
    const auto writeSeconds = static_cast<int64_t>(fileStat.st_mtimespec.tv_sec);
    const auto writeNanoseconds = static_cast<int64_t>(fileStat.st_mtimespec.tv_nsec);
    const auto changeSeconds = static_cast<int64_t>(fileStat.st_ctimespec.tv_sec);
    const auto changeNanoseconds = static_cast<int64_t>(fileStat.st_ctimespec.tv_nsec);
#else
    const auto writeSeconds = static_cast<int64_t>(fileStat.st_mtim.tv_sec);
    const auto writeNanoseconds = static_cast<int64_t>(fileStat.st_mtim.tv_nsec);
    const auto changeSeconds = static_cast<int64_t>(fileStat.st_ctim.tv_sec);
    const auto changeNanoseconds = static_cast<int64_t>(fileStat.st_ctim.tv_nsec);
#endif

    std::ostringstream stamp;
    stamp << static_cast<int64_t>(fileStat.st_size)
        << ':' << writeSeconds
        << ':' << writeNanoseconds
        << ':' << changeSeconds
        << ':' << changeNanoseconds;
    return stamp.str();
#endif
}

std::optional<bool> FastFileMetadataStampMatchesStartupCache(
    const std::filesystem::path& path,
    const std::string& expectedStamp)
{
    constexpr std::string_view kFastStampPrefix = "fast:";
    if (expectedStamp.rfind(kFastStampPrefix, 0u) != 0u)
        return false;

#if defined(_WIN32)
    const HANDLE handle = CreateFileW(
        path.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return std::nullopt;

    FILE_BASIC_INFO basicInfo {};
    if (!GetFileInformationByHandleEx(handle, FileBasicInfo, &basicInfo, sizeof(basicInfo)))
    {
        CloseHandle(handle);
        return std::nullopt;
    }

    LARGE_INTEGER fileSize {};
    if (!GetFileSizeEx(handle, &fileSize))
    {
        CloseHandle(handle);
        return std::nullopt;
    }
    CloseHandle(handle);

    const auto fastStamp =
        std::string(kFastStampPrefix) +
        std::to_string(fileSize.QuadPart) + ":" +
        std::to_string(basicInfo.LastWriteTime.QuadPart) + ":" +
        std::to_string(basicInfo.ChangeTime.QuadPart);
    return expectedStamp == fastStamp;
#else
    struct stat fileStat {};
    if (stat(path.string().c_str(), &fileStat) != 0)
        return std::nullopt;

#if defined(__APPLE__)
    const auto writeSeconds = static_cast<int64_t>(fileStat.st_mtimespec.tv_sec);
    const auto writeNanoseconds = static_cast<int64_t>(fileStat.st_mtimespec.tv_nsec);
    const auto changeSeconds = static_cast<int64_t>(fileStat.st_ctimespec.tv_sec);
    const auto changeNanoseconds = static_cast<int64_t>(fileStat.st_ctimespec.tv_nsec);
#else
    const auto writeSeconds = static_cast<int64_t>(fileStat.st_mtim.tv_sec);
    const auto writeNanoseconds = static_cast<int64_t>(fileStat.st_mtim.tv_nsec);
    const auto changeSeconds = static_cast<int64_t>(fileStat.st_ctim.tv_sec);
    const auto changeNanoseconds = static_cast<int64_t>(fileStat.st_ctim.tv_nsec);
#endif

    const auto fastStamp =
        std::string(kFastStampPrefix) +
        std::to_string(static_cast<int64_t>(fileStat.st_size)) + ":" +
        std::to_string(writeSeconds) + ":" +
        std::to_string(writeNanoseconds) + ":" +
        std::to_string(changeSeconds) + ":" +
        std::to_string(changeNanoseconds);
    return expectedStamp == fastStamp;
#endif
}

std::string FastFileMetadataStampForStartupCache(const std::filesystem::path& path)
{
    ++StartupAssetPreimportFastFileMetadataQueryCountForTestingStorage();
#if defined(_WIN32)
    const HANDLE handle = CreateFileW(
        path.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};

    FILE_BASIC_INFO basicInfo {};
    if (!GetFileInformationByHandleEx(handle, FileBasicInfo, &basicInfo, sizeof(basicInfo)))
    {
        CloseHandle(handle);
        return {};
    }

    LARGE_INTEGER fileSize {};
    if (!GetFileSizeEx(handle, &fileSize))
    {
        CloseHandle(handle);
        return {};
    }
    CloseHandle(handle);

    return "fast:" +
        std::to_string(fileSize.QuadPart) + ":" +
        std::to_string(basicInfo.LastWriteTime.QuadPart) + ":" +
        std::to_string(basicInfo.ChangeTime.QuadPart);
#else
    struct stat fileStat {};
    if (stat(path.string().c_str(), &fileStat) != 0)
        return {};

#if defined(__APPLE__)
    const auto writeSeconds = static_cast<int64_t>(fileStat.st_mtimespec.tv_sec);
    const auto writeNanoseconds = static_cast<int64_t>(fileStat.st_mtimespec.tv_nsec);
    const auto changeSeconds = static_cast<int64_t>(fileStat.st_ctimespec.tv_sec);
    const auto changeNanoseconds = static_cast<int64_t>(fileStat.st_ctimespec.tv_nsec);
#else
    const auto writeSeconds = static_cast<int64_t>(fileStat.st_mtim.tv_sec);
    const auto writeNanoseconds = static_cast<int64_t>(fileStat.st_mtim.tv_nsec);
    const auto changeSeconds = static_cast<int64_t>(fileStat.st_ctim.tv_sec);
    const auto changeNanoseconds = static_cast<int64_t>(fileStat.st_ctim.tv_nsec);
#endif
    return "fast:" +
        std::to_string(static_cast<int64_t>(fileStat.st_size)) + ":" +
        std::to_string(writeSeconds) + ":" +
        std::to_string(writeNanoseconds) + ":" +
        std::to_string(changeSeconds) + ":" +
        std::to_string(changeNanoseconds);
#endif
}

std::string FileContentHashForStartupCache(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return {};
    ++StartupAssetPreimportContentHashReadCountForTestingStorage();

    uint64_t hash = 1469598103934665603ull;
    std::array<char, 64u * 1024u> buffer {};
    while (stream)
    {
        stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto byteCount = stream.gcount();
        for (std::streamsize byteIndex = 0; byteIndex < byteCount; ++byteIndex)
        {
            hash ^= static_cast<uint8_t>(buffer[static_cast<size_t>(byteIndex)]);
            hash *= 1099511628211ull;
        }
    }
    if (stream.bad())
        return {};
    return "fnv1a64:" + std::to_string(hash);
}

bool ArtifactPayloadContentMatchesStartupCache(
    const std::filesystem::path& path,
    const std::string& expectedContentHash)
{
    constexpr std::string_view kSha256Prefix = "sha256:";
    if (expectedContentHash.rfind(kSha256Prefix, 0u) != 0u)
        return false;

    ++StartupAssetPreimportContentHashReadCountForTestingStorage();
    const auto storageFileName = NLS::Core::BuildArtifactStorageFileNameFromFile(path);
    return !storageFileName.empty() &&
        expectedContentHash == std::string(kSha256Prefix) + storageFileName;
}

std::string ResolveStartupContentHash(
    const std::filesystem::path& path,
    const std::string& currentFingerprint,
    const std::string& previousFingerprint,
    const std::string& previousContentHash)
{
    if (!currentFingerprint.empty() &&
        currentFingerprint == previousFingerprint &&
        !previousContentHash.empty())
    {
        return previousContentHash;
    }
    return FileContentHashForStartupCache(path);
}

std::string DirectoryStampForStartupCache(const std::filesystem::path& path)
{
    const auto metadata = FileMetadataForStartupCache(path);
    if (!metadata.has_value())
        return {};
    return metadata->fingerprint.empty() ? metadata->stamp : metadata->fingerprint;
}

std::string FormatStartupDuration(const std::chrono::steady_clock::duration duration)
{
    return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(duration).count()) + " ms";
}

void LogStartupTiming(
    std::string_view phase,
    const std::chrono::steady_clock::time_point begin,
    const size_t itemCount = 0u)
{
    std::ostringstream message;
    message << "[StartupAssetPreimport] " << phase
        << " took " << FormatStartupDuration(std::chrono::steady_clock::now() - begin);
    if (itemCount > 0u)
        message << " for " << itemCount << " items";
    NLS_LOG_INFO(message.str());
}

void LogStartupCacheValidationProfile(const StartupAssetPreimportCacheValidationProfile& profile)
{
    std::ostringstream message;
    message << "[StartupAssetPreimport] Cache validation profile:"
        << " sources=" << profile.sourceEntryCount
        << " sourceDirs=" << profile.sourceDirectoryEntryCount
        << " dependencies=" << profile.dependencyEntryCount
        << " artifacts=" << profile.artifactEntryCount
        << " trackedFiles=" << profile.trackedFileEntryCount
        << " metadataQueries=" << profile.fileMetadataQueryCount
        << " contentReads=" << profile.contentHashReadCount
        << " importerFingerprints=" << profile.importerFingerprintComputeCount
        << " elapsedMs=" << profile.elapsedMilliseconds;
    if (!profile.missReason.empty())
        message << " missReason=" << profile.missReason;
    NLS_LOG_INFO(message.str());
}

void LogStartupIndexPatchSkipped(std::string_view reason)
{
    NLS_LOG_INFO(std::string("[StartupAssetPreimport] Startup asset cache index patch skipped: ") + std::string(reason));
}

std::filesystem::path GetStartupAssetPreimportStampPath(const std::filesystem::path& projectRoot)
{
    return NLS::Core::NormalizeAssetPath(projectRoot) / kStartupAssetPreimportStampPath;
}

const std::array<NLS::Core::AssetType, 12u>& StartupPreimportAssetTypes()
{
    // UI documents, styles and localization tables are ordinary project assets
    // with importers of their own. Leaving them out of this list meant a .ui file
    // received its .meta but never an artifact manifest, so the Inspector object
    // picker had no candidates and the runtime had nothing to load.
    static constexpr std::array<NLS::Core::AssetType, 12u> kStartupPreimportAssetTypes = {
        NLS::Core::AssetType::ModelScene,
        NLS::Core::AssetType::Prefab,
        NLS::Core::AssetType::Material,
        NLS::Core::AssetType::Texture,
        NLS::Core::AssetType::Shader,
        NLS::Core::AssetType::VisualTreeAsset,
        NLS::Core::AssetType::UIStyleSheet,
        NLS::Core::AssetType::LocalizationTable,
        NLS::Core::AssetType::AnimationClip,
        NLS::Core::AssetType::BlendSpace,
        NLS::Core::AssetType::BoneMask,
        NLS::Core::AssetType::AnimationGraph
    };
    return kStartupPreimportAssetTypes;
}

bool IsStartupPreimportAssetType(const NLS::Core::AssetType assetType)
{
    const auto& assetTypes = StartupPreimportAssetTypes();
    return std::find(assetTypes.begin(), assetTypes.end(), assetType) != assetTypes.end();
}

std::string StartupCompilerRevisions(NLS::Core::AssetType type, const std::filesystem::path& path)
{
    const auto* descriptor = NLS::Core::FindAssetTypeDescriptor(type);
    if (!descriptor || !descriptor->Has(NLS::Core::AssetTypeCapability::SharedCompiler))
        return {};
    const auto* importer = NLS::Core::ImporterRegistry::Instance().SelectImporter(*descriptor, path);
    if (!importer)
        return {};
    return ";cook=" + importer->revision + ";reflection=" + std::to_string(NLS::Core::AssetDefinitionSerializer::EncodingRevision);
}

// The importer-side component of one asset's input key. Only the inputs
// that affect this asset type are included, so bumping (say) the texture
// postprocessor invalidates texture keys and nothing else.
std::string StartupImporterComponentForAssetType(const NLS::Core::AssetType assetType)
{
    std::ostringstream stream;
    stream << "importer=" << NLS::Core::GetCurrentImporterVersion(assetType)
           << ";target=" << NLS::Core::ResolveArtifactTargetPlatform(assetType);
    if (assetType == NLS::Core::AssetType::Texture)
    {
        stream << ";texturePostprocessor=" << NLS::Core::kExternalTextureBuildPipelineDependencyName
            << ':' << NLS::Core::kExternalTextureBuildPipelineVersion;
    }
    if (assetType == NLS::Core::AssetType::Shader)
    {
        stream << ";shaderToolchain="
            << NLS::Render::BuildShaderCompilerToolchainDependencyFingerprint();
    }
    return stream.str();
}

std::string ToStartupEditorAssetPath(const StartupAssetPreimportSourceEntry& source)
{
    auto path = std::filesystem::path(source.rootMount) / source.relativePath;
    return NormalizeEditorAssetPath(path);
}

std::string StartupSourceEntryKey(
    const std::string_view rootMount,
    const std::string_view relativePath)
{
    std::string key(rootMount);
    key.push_back('|');
    key.append(relativePath);
    return key;
}

bool ShouldIgnoreStartupSourceTimestampOnlyChange(
    const std::string_view rootMount,
    const std::string_view relativePath)
{
    return NormalizeEditorAssetPath(std::filesystem::path(rootMount) / std::filesystem::path(relativePath)) ==
        kProjectStandardPbrShaderPath;
}

std::filesystem::path ResolveStartupRootMountedPath(
    const std::vector<EditorAssetRoot>& roots,
    const std::string& rootMount,
    const std::string& relativePath)
{
    const auto normalizedRootMount = NormalizeEditorAssetPath(rootMount);
    const auto normalizedRelativePath = relativePath.empty()
        ? std::string {}
        : NormalizeEditorAssetPath(relativePath);
    for (const auto& root : roots)
    {
        if (NormalizeEditorAssetPath(root.mountPath) != normalizedRootMount)
            continue;

        std::error_code error;
        if (NLS::Core::FilesystemQuery::IsRegularFile(root.path).value)
        {
            if (normalizedRelativePath.empty() ||
                normalizedRelativePath == NormalizeEditorAssetPath(root.path.filename()))
            {
                const auto normalizedPath = NLS::Core::NormalizeAssetPath(root.path);
                if (normalizedPath.empty())
                    return {};
                return normalizedPath;
            }
            // Several roots can share one mount path (the ShaderLab entries are one
            // example: each mounts at Assets/Engine/Shaders/ShaderLab but points at a
            // different single shader file). A file root that does not match this
            // relative path must not end the search, or the sibling root that does
            // match never gets a chance to resolve it.
            continue;
        }

        const auto normalizedPath = NLS::Core::NormalizeAssetPath(root.path / normalizedRelativePath);
        if (normalizedPath.empty())
            return {};
        return normalizedPath;
    }
    return {};
}

bool IsStartupPreimportSourcePath(const std::filesystem::path& editorAssetPath)
{
    auto normalized = NormalizeEditorAssetPath(editorAssetPath);
    constexpr std::string_view kMetaSuffix = ".meta";
    if (normalized.size() > kMetaSuffix.size() &&
        normalized.compare(normalized.size() - kMetaSuffix.size(), kMetaSuffix.size(), kMetaSuffix) == 0)
    {
        normalized.resize(normalized.size() - kMetaSuffix.size());
    }
    return IsStartupPreimportAssetType(NLS::Core::InferAssetType(normalized));
}

bool IsStartupMetaPath(const std::string& assetPath)
{
    constexpr std::string_view kMetaSuffix = ".meta";
    return assetPath.size() > kMetaSuffix.size() &&
        assetPath.compare(assetPath.size() - kMetaSuffix.size(), kMetaSuffix.size(), kMetaSuffix) == 0;
}

std::vector<EditorAssetRoot> MakeStartupSourceRoots(const std::filesystem::path& projectRoot);

std::filesystem::path NormalizeStartupPreimportCandidatePath(const std::filesystem::path& path)
{
    return std::filesystem::path(NormalizeEditorAssetPath(path)).lexically_normal();
}

bool StartupPathIsOrContainsPath(
    const std::filesystem::path& changedPath,
    const std::filesystem::path& candidatePath)
{
    const auto changed = NormalizeStartupPreimportCandidatePath(changedPath);
    const auto candidate = NormalizeStartupPreimportCandidatePath(candidatePath);
    if (changed.empty())
        return true;
    if (changed == candidate)
        return true;

    const auto relative = candidate.lexically_relative(changed);
    if (relative.empty() || relative.is_absolute())
        return false;
    for (const auto& part : relative)
    {
        if (part == "..")
            return false;
    }
    return true;
}

std::vector<std::string> BuildStartupPreimportCandidateAssetPaths(
    const StartupAssetPreimportIndex& index,
    const std::vector<std::filesystem::path>& changedPaths,
    const bool includeDependencyOwners)
{
    std::vector<std::string> candidates;
    for (const auto& changedPath : changedPaths)
    {
        auto normalizedChangedPath = NormalizeEditorAssetPath(changedPath);
        if (IsStartupMetaPath(normalizedChangedPath))
            normalizedChangedPath.resize(normalizedChangedPath.size() - 5u);
        if (IsStartupPreimportAssetType(NLS::Core::InferAssetType(normalizedChangedPath)))
            candidates.push_back(normalizedChangedPath);

        if (!includeDependencyOwners)
            continue;

        for (const auto& dependency : index.dependencies)
        {
            if (StartupPathIsOrContainsPath(changedPath, dependency.relativePath))
                candidates.push_back(NormalizeEditorAssetPath(dependency.ownerAssetPath));
        }
    }

    candidates.erase(
        std::remove_if(
            candidates.begin(),
            candidates.end(),
            [](const std::string& assetPath)
            {
                return assetPath.empty() ||
                    !IsStartupPreimportAssetType(NLS::Core::InferAssetType(assetPath));
            }),
        candidates.end());
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
    return candidates;
}

std::vector<std::filesystem::path> ResolveStartupChangedSourceAssetPaths(
    const std::filesystem::path& projectRoot,
    const std::vector<std::filesystem::path>& changedPaths)
{
    std::vector<std::filesystem::path> absolutePaths;
    const auto roots = MakeStartupSourceRoots(projectRoot);
    for (const auto& changedPath : changedPaths)
    {
        auto normalizedChangedPath = NormalizeEditorAssetPath(changedPath);
        if (IsStartupMetaPath(normalizedChangedPath))
            normalizedChangedPath.resize(normalizedChangedPath.size() - 5u);
        if (!IsStartupPreimportAssetType(NLS::Core::InferAssetType(normalizedChangedPath)))
            continue;

        std::filesystem::path fallbackPath;
        for (const auto& root : roots)
        {
            const auto mountPath = NormalizeEditorAssetPath(root.mountPath);
            std::string relativePath;
            std::error_code error;
            if (NLS::Core::FilesystemQuery::IsRegularFile(root.path).value)
            {
                const auto rootEditorPath = NormalizeEditorAssetPath(
                    std::filesystem::path(mountPath) / root.path.filename());
                if (rootEditorPath != normalizedChangedPath)
                    continue;
                relativePath = NormalizeEditorAssetPath(root.path.filename());
            }
            else
            {
                const auto mountPrefix = mountPath + "/";
                if (normalizedChangedPath.rfind(mountPrefix, 0u) != 0u)
                    continue;
                relativePath = NormalizeEditorAssetPath(normalizedChangedPath.substr(mountPrefix.size()));
            }

            const auto absolutePath = ResolveStartupRootMountedPath(roots, mountPath, relativePath);
            if (absolutePath.empty())
                continue;

            if (fallbackPath.empty())
                fallbackPath = absolutePath;

            error.clear();
            if (NLS::Core::FilesystemQuery::IsRegularFile(absolutePath).value)
            {
                absolutePaths.push_back(absolutePath);
                fallbackPath.clear();
                break;
            }
        }

        if (!fallbackPath.empty())
        {
            absolutePaths.push_back(fallbackPath);
        }
    }

    std::sort(absolutePaths.begin(), absolutePaths.end());
    absolutePaths.erase(std::unique(absolutePaths.begin(), absolutePaths.end()), absolutePaths.end());
    return absolutePaths;
}

std::vector<EditorAssetRoot> MakeStartupSourceRoots(const std::filesystem::path& projectRoot)
{
    std::vector<EditorAssetRoot> startupRoots;
    startupRoots.push_back({
        projectRoot / "Assets",
        false,
        "Assets",
        projectRoot / "Library"
    });

    const auto roots = MakeProjectEditorAssetRoots(projectRoot);
    for (const auto& root : roots)
    {
        if (NormalizeEditorAssetPath(root.mountPath) == "Assets/Engine/Shaders")
        {
            startupRoots.push_back({
                root.path / "ShaderLab" / "StandardPBR.shader",
                true,
                root.mountPath / "ShaderLab",
                root.libraryPath
            });
            if (NLS::Core::FilesystemQuery::IsRegularFile(root.path / "ShaderLab" / "SpriteUnlit.shader").value)
                startupRoots.push_back({
                    root.path / "ShaderLab" / "SpriteUnlit.shader",
                    true,
                    root.mountPath / "ShaderLab",
                    root.libraryPath
                });
        }
    }
    return startupRoots;
}

void AddStartupDirectoryEntry(
    std::vector<StartupAssetPreimportDirectoryEntry>& directories,
    const EditorAssetRoot& root,
    const std::filesystem::path& directory)
{
    const auto stamp = DirectoryStampForStartupCache(directory);
    if (stamp.empty())
        return;

    auto relativePath = directory.lexically_relative(root.path);
    if (relativePath.empty() || relativePath == ".")
        relativePath.clear();
    directories.push_back({
        NormalizeEditorAssetPath(root.mountPath),
        NormalizeEditorAssetPath(relativePath),
        stamp,
        directory
    });
}

void CollectStartupSourceEntriesForRoot(
    std::vector<StartupAssetPreimportSourceEntry>& sources,
    std::vector<StartupAssetPreimportDirectoryEntry>* sourceDirectories,
    const EditorAssetRoot& root,
    const std::unordered_map<std::string, StartupAssetPreimportSourceEntry>* previousByKey)
{
    std::error_code error;
    if (!NLS::Core::FilesystemQuery::Exists(root.path).value)
        return;

    std::vector<std::filesystem::path> paths;
    if (NLS::Core::FilesystemQuery::IsRegularFile(root.path).value)
    {
        paths.push_back(root.path);
    }
    else
    {
        if (sourceDirectories)
            AddStartupDirectoryEntry(*sourceDirectories, root, root.path);
#if defined(NLS_ENABLE_TEST_HOOKS)
        ++StartupAssetPreimportSourceEnumerationCountForTestingStorage();
#endif
        error.clear();
        for (std::filesystem::recursive_directory_iterator iterator(
                 root.path,
                 std::filesystem::directory_options::skip_permission_denied,
                 error);
             !error && iterator != std::filesystem::recursive_directory_iterator();
             iterator.increment(error))
        {
            const auto& entry = *iterator;
            if (entry.is_regular_file(error))
                paths.push_back(entry.path());
            else if (sourceDirectories && entry.is_directory(error))
                AddStartupDirectoryEntry(*sourceDirectories, root, entry.path());
            error.clear();
        }
    }

    const auto mountPath = NormalizeEditorAssetPath(root.mountPath);
    const auto first = sources.size();
    for (auto& path : paths)
    {
        auto relativePath = path.lexically_relative(root.path);
        if (relativePath.empty() || relativePath == ".")
            relativePath = path.filename();
        auto relativeEditorPath = NormalizeEditorAssetPath(relativePath);
        const auto editorAssetPath = NormalizeEditorAssetPath(std::filesystem::path(mountPath) / relativeEditorPath);
        if (IsStartupPreimportSourcePath(editorAssetPath))
            sources.push_back({mountPath, std::move(relativeEditorPath), {}, {}, {}, {}, std::move(path)});
    }

    ParallelForStartupCacheItems(sources.size() - first, [&](const size_t index)
                                 {
        auto& source = sources[first + index];
        const auto metadata = FileMetadataForStartupCache(source.absolutePath);
        if (!metadata)
            return;
        source.stamp = metadata->stamp;
        source.fingerprint = metadata->fingerprint;
        if (previousByKey)
        {
            const auto previous = previousByKey->find(StartupSourceEntryKey(source.rootMount, source.relativePath));
            if (previous != previousByKey->end())
            {
                source.contentHash = ResolveStartupContentHash(
                    source.absolutePath, source.fingerprint, previous->second.fingerprint, previous->second.contentHash);
                return;
            }
        }
        source.contentHash = FileContentHashForStartupCache(source.absolutePath); });
    sources.erase(std::remove_if(sources.begin() + first, sources.end(), [](const auto& source)
                                 { return source.contentHash.empty(); }),
                  sources.end());
}

struct StartupSourceCollection
{
    std::vector<StartupAssetPreimportSourceEntry> sources;
    std::vector<StartupAssetPreimportDirectoryEntry> sourceDirectories;
};

std::optional<StartupSourceCollection> CollectStartupSourceEntries(
    const std::filesystem::path& projectRoot,
    const std::unordered_map<std::string, StartupAssetPreimportSourceEntry>* previousByKey = nullptr)
{
    const auto normalizedProjectRoot = NLS::Core::NormalizeAssetPath(projectRoot);
    if (normalizedProjectRoot.empty() || normalizedProjectRoot == normalizedProjectRoot.root_path())
        return std::nullopt;

    StartupSourceCollection collection;
    for (const auto& root : MakeStartupSourceRoots(normalizedProjectRoot))
        CollectStartupSourceEntriesForRoot(collection.sources, &collection.sourceDirectories, root, previousByKey);

    std::sort(
        collection.sources.begin(),
        collection.sources.end(),
        [](const auto& lhs, const auto& rhs)
        {
            return std::tie(lhs.rootMount, lhs.relativePath, lhs.stamp, lhs.contentHash) <
                std::tie(rhs.rootMount, rhs.relativePath, rhs.stamp, rhs.contentHash);
        });
    std::sort(
        collection.sourceDirectories.begin(),
        collection.sourceDirectories.end(),
        [](const auto& lhs, const auto& rhs)
        {
            return std::tie(lhs.rootMount, lhs.relativePath, lhs.stamp) <
                std::tie(rhs.rootMount, rhs.relativePath, rhs.stamp);
        });
    return collection;
}

bool StartupSourceDirectoriesMatchIndex(
    const std::vector<EditorAssetRoot>& roots,
    const StartupAssetPreimportIndex& index)
{
    if (index.sourceDirectories.empty())
        return false;

    for (const auto& directory : index.sourceDirectories)
    {
        const auto absolutePath = ResolveStartupRootMountedPath(roots, directory.rootMount, directory.relativePath);
        if (absolutePath.empty())
            return false;
        const auto stamp = DirectoryStampForStartupCache(absolutePath);
        if (stamp.empty() || stamp != directory.stamp)
            return false;
    }
    return true;
}

std::optional<StartupSourceCollection> TryCollectStartupSourceEntriesFromIndex(
    const std::filesystem::path& projectRoot,
    const StartupAssetPreimportIndex& index,
    const std::unordered_map<std::string, StartupAssetPreimportSourceEntry>& previousByKey)
{
    const auto roots = MakeStartupSourceRoots(projectRoot);
    if (!StartupSourceDirectoriesMatchIndex(roots, index))
        return std::nullopt;

    StartupSourceCollection collection;
    collection.sourceDirectories = index.sourceDirectories;
    collection.sources.reserve(index.sources.size());
    std::vector<std::filesystem::path> sourcePaths(index.sources.size());
    for (size_t sourceIndex = 0u; sourceIndex < index.sources.size(); ++sourceIndex)
    {
        const auto& previousSource = index.sources[sourceIndex];
        const auto rootMount = NormalizeEditorAssetPath(previousSource.rootMount);
        const auto relativePath = NormalizeEditorAssetPath(previousSource.relativePath);
        const auto absolutePath = ResolveStartupRootMountedPath(roots, rootMount, relativePath);
        if (absolutePath.empty())
            return std::nullopt;
        sourcePaths[sourceIndex] = absolutePath;
    }

    std::vector<std::string> currentStamps(index.sources.size());
    ParallelForStartupCacheItems(
        index.sources.size(),
        [&](const size_t sourceIndex)
        {
            currentStamps[sourceIndex] = FileStampForStartupCache(sourcePaths[sourceIndex]);
        });

    std::vector<StartupAssetPreimportSourceEntry> currentSources(index.sources.size());
    std::atomic<bool> sourceCollectionFailed {false};
    ParallelForStartupCacheItems(
        index.sources.size(),
        [&](const size_t sourceIndex)
        {
            const auto& previousSource = index.sources[sourceIndex];
            const auto rootMount = NormalizeEditorAssetPath(previousSource.rootMount);
            const auto relativePath = NormalizeEditorAssetPath(previousSource.relativePath);
            const auto& absolutePath = sourcePaths[sourceIndex];

            const auto& currentStamp = currentStamps[sourceIndex];
            if (currentStamp.empty())
            {
                sourceCollectionFailed.store(true, std::memory_order_relaxed);
                return;
            }

            const auto previous = previousByKey.find(StartupSourceEntryKey(rootMount, relativePath));
            if (previous != previousByKey.end() &&
                previous->second.stamp == currentStamp &&
                !previous->second.contentHash.empty())
            {
                currentSources[sourceIndex] = {
                    rootMount,
                    relativePath,
                    previous->second.stamp,
                    previous->second.contentHash,
                    previous->second.fingerprint,
                    {},
                    absolutePath
                };
                return;
            }

            const auto metadata = FileMetadataForStartupCache(absolutePath);
            if (!metadata.has_value())
            {
                sourceCollectionFailed.store(true, std::memory_order_relaxed);
                return;
            }

            const auto contentHash = ResolveStartupContentHash(
                absolutePath,
                metadata->fingerprint,
                previous != previousByKey.end() ? previous->second.fingerprint : std::string {},
                previous != previousByKey.end() ? previous->second.contentHash : std::string {});
            if (contentHash.empty())
            {
                sourceCollectionFailed.store(true, std::memory_order_relaxed);
                return;
            }

            if (previous != previousByKey.end() &&
                previous->second.stamp != metadata->stamp &&
                ShouldIgnoreStartupSourceTimestampOnlyChange(rootMount, relativePath) &&
                contentHash == previous->second.contentHash)
            {
                currentSources[sourceIndex] = {
                    rootMount,
                    relativePath,
                    previous->second.stamp,
                    previous->second.contentHash,
                    previous->second.fingerprint,
                    {},
                    absolutePath
                };
                return;
            }

            currentSources[sourceIndex] = {
                rootMount,
                relativePath,
                metadata->stamp,
                contentHash,
                metadata->fingerprint,
                {},
                absolutePath
            };
        });
    if (sourceCollectionFailed.load(std::memory_order_relaxed))
        return std::nullopt;
    collection.sources = std::move(currentSources);

    std::sort(
        collection.sources.begin(),
        collection.sources.end(),
        [](const auto& lhs, const auto& rhs)
        {
            return std::tie(lhs.rootMount, lhs.relativePath, lhs.stamp, lhs.contentHash) <
                std::tie(rhs.rootMount, rhs.relativePath, rhs.stamp, rhs.contentHash);
        });
    return collection;
}

std::filesystem::path ResolveStartupArtifactPath(
    const std::filesystem::path& projectRoot,
    const std::string& artifactPath)
{
    const auto path = NLS::Core::NormalizeAssetPath(artifactPath);
    if (path.empty())
        return {};

    const auto artifactRoot = NLS::Core::NormalizeAssetPath(projectRoot / "Library" / "Artifacts");
    if (artifactRoot.empty())
        return {};
    if (!path.is_absolute())
        return {};

    const auto relative = path.lexically_relative(artifactRoot);
    if (relative.empty() || relative.is_absolute())
        return {};
    for (const auto& part : relative)
    {
        if (part == "..")
            return {};
    }
    return path;
}

bool SourceEntriesEqual(
    const std::vector<StartupAssetPreimportSourceEntry>& lhs,
    const std::vector<StartupAssetPreimportSourceEntry>& rhs)
{
    if (lhs.size() != rhs.size())
        return false;
    for (size_t index = 0u; index < lhs.size(); ++index)
    {
        if (lhs[index].rootMount != rhs[index].rootMount ||
            lhs[index].relativePath != rhs[index].relativePath ||
            lhs[index].stamp != rhs[index].stamp ||
            lhs[index].contentHash != rhs[index].contentHash)
        {
            return false;
        }
    }
    return true;
}

std::string SourceEntryKey(const StartupAssetPreimportSourceEntry& source)
{
    return StartupSourceEntryKey(source.rootMount, source.relativePath);
}

bool SourceEntryMetadataEqual(
    const StartupAssetPreimportSourceEntry& lhs,
    const StartupAssetPreimportSourceEntry& rhs)
{
    return lhs.rootMount == rhs.rootMount &&
        lhs.relativePath == rhs.relativePath &&
        lhs.stamp == rhs.stamp &&
        lhs.contentHash == rhs.contentHash;
}

bool SourceEntryContentEqual(
    const StartupAssetPreimportSourceEntry& lhs,
    const StartupAssetPreimportSourceEntry& rhs)
{
    return lhs.rootMount == rhs.rootMount &&
        lhs.relativePath == rhs.relativePath &&
        !lhs.contentHash.empty() &&
        lhs.contentHash == rhs.contentHash;
}

void SortStartupArtifactEntries(std::vector<StartupAssetPreimportArtifactEntry>& artifacts)
{
    std::sort(
        artifacts.begin(),
        artifacts.end(),
        [](const auto& lhs, const auto& rhs)
        {
            return std::tie(lhs.relativePath, lhs.stamp, lhs.contentHash) <
                std::tie(rhs.relativePath, rhs.stamp, rhs.contentHash);
        });
}

void SortStartupDependencyEntries(std::vector<StartupAssetPreimportDependencyEntry>& dependencies)
{
    std::sort(
        dependencies.begin(),
        dependencies.end(),
        [](const auto& lhs, const auto& rhs)
        {
            return std::tie(lhs.ownerAssetPath, lhs.relativePath, lhs.stamp, lhs.contentHash) <
                std::tie(rhs.ownerAssetPath, rhs.relativePath, rhs.stamp, rhs.contentHash);
        });
}

std::filesystem::path ResolveStartupDependencyPath(
    const std::filesystem::path& projectRoot,
    const std::vector<EditorAssetRoot>& roots,
    const std::string& dependencyPath)
{
    const auto normalized = std::filesystem::path(NormalizeEditorAssetPath(dependencyPath));
    if (normalized.empty() || normalized.is_absolute())
        return {};
    for (const auto& part : normalized)
    {
        if (part == "..")
            return {};
    }
    // Shader include dependencies use logical asset paths, including read-only
    // mounts such as Assets/Engine/Shaders. They need the same resolution as
    // their owning shader, otherwise an engine include update leaves old bytecode current.
    if (const auto mounted = ResolveEditorAssetPath(roots, normalized.generic_string()); !mounted.empty())
        return mounted;
    return NLS::Core::NormalizeAssetPath(projectRoot / normalized);
}

std::vector<StartupAssetPreimportDependencyEntry> CollectStartupDependencyEntriesFromIndex(
    const std::filesystem::path& projectRoot,
    const StartupAssetPreimportIndex& index)
{
    std::vector<StartupAssetPreimportDependencyEntry> dependencies;
    dependencies.reserve(index.dependencies.size());
    const auto roots = MakeProjectEditorAssetRoots(projectRoot);
    std::vector<std::filesystem::path> dependencyPaths(index.dependencies.size());
    for (size_t dependencyIndex = 0u; dependencyIndex < index.dependencies.size(); ++dependencyIndex)
    {
        dependencyPaths[dependencyIndex] = ResolveStartupDependencyPath(
            projectRoot,
            roots,
            index.dependencies[dependencyIndex].relativePath);
    }

    std::vector<std::string> currentStamps(index.dependencies.size());
    ParallelForStartupCacheItems(
        index.dependencies.size(),
        [&](const size_t dependencyIndex)
        {
            currentStamps[dependencyIndex] = FileStampForStartupCache(dependencyPaths[dependencyIndex]);
        });

    for (size_t dependencyIndex = 0u; dependencyIndex < index.dependencies.size(); ++dependencyIndex)
    {
        const auto& dependency = index.dependencies[dependencyIndex];
        const auto& absolutePath = dependencyPaths[dependencyIndex];
        const auto& currentStamp = currentStamps[dependencyIndex];
        if (currentStamp == dependency.stamp)
        {
            dependencies.push_back({
                dependency.ownerAssetPath,
                NormalizeEditorAssetPath(dependency.relativePath),
                dependency.stamp,
                dependency.contentHash,
                dependency.fingerprint
            });
            continue;
        }

        const auto metadata = FileMetadataForStartupCache(absolutePath);
        if (!metadata.has_value())
            continue;

        // A changed stamp (including timestamp-only touches) resolves the
        // real content hash: owners are invalidated by content, below, not
        // by metadata noise.
        const auto contentHash = ResolveStartupContentHash(
            absolutePath,
            metadata->fingerprint,
            dependency.fingerprint,
            dependency.contentHash);
        if (contentHash.empty())
            continue;
        dependencies.push_back({
            dependency.ownerAssetPath,
            NormalizeEditorAssetPath(dependency.relativePath),
            metadata->stamp,
            contentHash,
            metadata->fingerprint
        });
    }
    SortStartupDependencyEntries(dependencies);
    return dependencies;
}

struct StartupDependencyCandidate
{
    std::string ownerAssetPath;
    std::string relativePath;
    std::filesystem::path absolutePath;
};

void AppendStartupDependencyCandidates(
    std::vector<StartupDependencyCandidate>& candidates,
    const std::filesystem::path& projectRoot,
    const std::vector<EditorAssetRoot>& roots,
    const std::string& ownerAssetPath,
    const NLS::Core::ArtifactManifest& manifest)
{
    for (const auto& dependency : manifest.dependencies)
    {
        if (dependency.kind != NLS::Core::AssetDependencyKind::SourceFileHash)
            continue;

        const auto relativePath = NormalizeEditorAssetPath(dependency.value);
        if (relativePath.empty() || relativePath == NormalizeEditorAssetPath(ownerAssetPath))
            continue;

        const auto absolutePath = ResolveStartupDependencyPath(projectRoot, roots, relativePath);
        candidates.push_back({
            NormalizeEditorAssetPath(ownerAssetPath),
            relativePath,
            absolutePath
        });
    }
}

// Computes the per-asset input key for every source entry from data already
// collected for the index (own content hashes, sibling .meta content hashes,
// dependency content hashes) plus the importer component for the asset type.
// No file reads happen here, so cache validation stays on its fast path.
void AssignStartupSourceInputHashes(
    std::vector<StartupAssetPreimportSourceEntry>& sources,
    const std::vector<StartupAssetPreimportDependencyEntry>& dependencies)
{
    std::unordered_map<std::string, std::string> contentHashBySourceKey;
    contentHashBySourceKey.reserve(sources.size());
    for (const auto& source : sources)
        contentHashBySourceKey.emplace(StartupSourceEntryKey(source.rootMount, source.relativePath), source.contentHash);

    std::unordered_map<std::string, std::string> dependencyPartByOwner;
    for (const auto& dependency : dependencies)
    {
        auto& part = dependencyPartByOwner[NormalizeEditorAssetPath(dependency.ownerAssetPath)];
        part += NormalizeEditorAssetPath(dependency.relativePath);
        part.push_back('=');
        part += dependency.contentHash;
        part.push_back(';');
    }

    constexpr std::string_view kMetaSuffix = ".meta";
    for (auto& source : sources)
    {
        const auto editorAssetPath = ToStartupEditorAssetPath(source);
        const bool isMeta = editorAssetPath.size() > kMetaSuffix.size() &&
            std::string_view(editorAssetPath).substr(editorAssetPath.size() - kMetaSuffix.size()) == kMetaSuffix;
        const auto assetPath = isMeta
            ? editorAssetPath.substr(0u, editorAssetPath.size() - kMetaSuffix.size())
            : editorAssetPath;
        const auto assetType = NLS::Core::InferAssetType(assetPath);

        std::string settingsHash;
        if (!isMeta)
        {
            const auto metaKey = StartupSourceEntryKey(source.rootMount, source.relativePath + ".meta");
            if (const auto found = contentHashBySourceKey.find(metaKey); found != contentHashBySourceKey.end())
                settingsHash = found->second;
        }

        std::string dependencyPart;
        if (const auto found = dependencyPartByOwner.find(assetPath); found != dependencyPartByOwner.end())
            dependencyPart = found->second;

        std::string canonical = "startup-asset-input-v1;type=";
        canonical += std::to_string(static_cast<uint32_t>(assetType));
        canonical += ";content=";
        canonical += source.contentHash;
        canonical += ";settings=";
        canonical += settingsHash;
        canonical += ";importer=";
        canonical += StartupImporterComponentForAssetType(assetType);
        canonical += StartupCompilerRevisions(assetType, assetPath);
        canonical += ";deps=";
        canonical += dependencyPart;

        uint64_t hash = 1469598103934665603ull;
        for (const char character : canonical)
        {
            hash ^= static_cast<uint8_t>(character);
            hash *= 1099511628211ull;
        }
        source.inputHash = "input-fnv1a64:" + std::to_string(hash);
    }
}

// A targeted source refresh can omit unchanged owners. Inspect the committed
// catalog after publication so a new texture hash is visible to its consumers.
std::optional<std::vector<std::string>> StaleStartupBuildInputOwners(const std::filesystem::path& projectRoot)
{
    NLS::Core::ImportedAssetDB catalog;
    const auto path = NLS::Core::ArtifactDatabasePathForProject(projectRoot);
    if (!catalog.Load(path))
        return std::nullopt;

    std::unordered_set<NLS::Core::AssetId> visited;
    std::vector<std::string> stale;
    for (const auto& record : catalog.GetRecords())
    {
        if (visited.contains(record.sourceAssetId) || record.sourcePath.empty())
            continue;
        const auto type = NLS::Core::InferAssetType(record.sourcePath);
        if (!IsStartupPreimportAssetType(type) || record.targetPlatform != NLS::Core::ResolveArtifactTargetPlatform(type))
            continue;
        visited.insert(record.sourceAssetId);
        const auto manifest = catalog.BuildManifestForSource(record.sourceAssetId, record.targetPlatform);
        if (!manifest || NLS::Cook::AssetCompiler::AreArtifactBuildInputsCurrent(*manifest, catalog))
            continue;
        const auto sourcePath = NormalizeEditorAssetPath(record.sourcePath);
        if (sourcePath.starts_with("Assets/") && NLS::Core::FilesystemQuery::IsRegularFile(projectRoot / sourcePath).value)
            stale.push_back(sourcePath);
    }
    return stale;
}

std::optional<StartupAssetPreimportIndex> BuildStartupAssetPreimportIndex(
    const std::filesystem::path& projectRoot,
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    const StartupAssetPreimportIndex* previousIndex = nullptr,
    const std::unordered_set<std::string>* failedSourcePaths = nullptr,
    std::vector<std::string>* staleOwners = nullptr)
{
    NLS_PROFILE_NAMED_SCOPE("AssetPreimport::BuildIndex");
    const auto normalizedProjectRoot = NLS::Core::NormalizeAssetPath(projectRoot);
    if (normalizedProjectRoot.empty() || normalizedProjectRoot == normalizedProjectRoot.root_path())
        return std::nullopt;

    auto outdated = StaleStartupBuildInputOwners(normalizedProjectRoot);
    if (!outdated)
        return std::nullopt;
    if (failedSourcePaths)
        std::erase_if(*outdated, [&](const auto& path)
                      { return failedSourcePaths->contains(path); });
    if (!outdated->empty())
    {
        if (staleOwners)
            *staleOwners = std::move(*outdated);
        return std::nullopt;
    }

    std::unordered_map<std::string, StartupAssetPreimportSourceEntry> previousSourcesByKey;
    if (previousIndex != nullptr)
    {
        previousSourcesByKey.reserve(previousIndex->sources.size());
        for (const auto& source : previousIndex->sources)
            previousSourcesByKey.emplace(SourceEntryKey(source), source);
    }

    auto sources = CollectStartupSourceEntries(
        normalizedProjectRoot,
        previousIndex != nullptr ? &previousSourcesByKey : nullptr);
    if (!sources.has_value())
        return std::nullopt;

    StartupAssetPreimportIndex index;
    index.projectRoot = normalizedProjectRoot.generic_string();
    index.artifactDatabaseStamp = NLS::Core::ArtifactDatabaseDataFileStamp(
        NLS::Core::ArtifactDatabasePathForProject(normalizedProjectRoot));
    index.sources = std::move(sources->sources);
    index.sourceDirectories = std::move(sources->sourceDirectories);
    if (failedSourcePaths != nullptr && !failedSourcePaths->empty())
    {
        index.failedSources.assign(failedSourcePaths->begin(), failedSourcePaths->end());
        std::sort(index.failedSources.begin(), index.failedSources.end());
    }
    // Failed sources stay in the index as negative-cache entries: their
    // source stamps let the next analysis recognize them as unchanged and
    // skip re-importing (and re-failing) them until the source or importer
    // actually changes. They appear in failedSources above and intentionally
    // have no artifact entries below.
    struct ArtifactMetadataCandidate
    {
        std::filesystem::path absolutePath;
        std::string relativePath;
        std::string contentHash;
    };
    std::vector<ArtifactMetadataCandidate> artifactCandidates;
    std::vector<StartupDependencyCandidate> dependencyCandidates;
    const auto dependencyRoots = MakeProjectEditorAssetRoots(normalizedProjectRoot);
    for (const auto& source : index.sources)
    {
        const auto assetPath = ToStartupEditorAssetPath(source);
        if (!IsStartupPreimportAssetType(NLS::Core::InferAssetType(assetPath)))
            continue;
        if (NLS::Editor::AssetDatabase::AssetPathToGUID(assetPath, databaseRoots).empty())
            continue;

        const auto manifest = NLS::Editor::AssetDatabase::GetResolvedArtifactManifestForAssetPath(assetPath, databaseRoots);
        if (!manifest.has_value())
        {
            if (failedSourcePaths != nullptr && failedSourcePaths->contains(assetPath))
                continue;
            return std::nullopt;
        }
        if (!NLS::Cook::AssetCompiler::ArePublishedCookRevisionsCurrent(*manifest, source.absolutePath))
            return std::nullopt;
        AppendStartupDependencyCandidates(
            dependencyCandidates,
            normalizedProjectRoot,
            dependencyRoots,
            assetPath,
            *manifest);

        for (const auto& artifact : manifest->subAssets)
        {
            const std::filesystem::path absoluteArtifactPath(artifact.artifactPath);
            if (absoluteArtifactPath.empty() ||
                artifact.contentHash.empty())
            {
                return std::nullopt;
            }

            artifactCandidates.push_back({
                absoluteArtifactPath,
                NLS::Core::NormalizeAssetPath(absoluteArtifactPath).generic_string(),
                artifact.contentHash
            });
        }
    }

    std::unordered_map<std::string, const StartupAssetPreimportDependencyEntry*> previousDependencies;
    if (previousIndex)
    {
        previousDependencies.reserve(previousIndex->dependencies.size());
        for (const auto& dependency : previousIndex->dependencies)
            previousDependencies.emplace(dependency.relativePath, &dependency);
    }
    std::vector<std::optional<StartupFileMetadata>> dependencyMetadata(dependencyCandidates.size());
    std::vector<std::string> dependencyContentHashes(dependencyCandidates.size());
    ParallelForStartupCacheItems(
        dependencyCandidates.size(),
        [&](const size_t dependencyIndex)
        {
            const auto& candidate = dependencyCandidates[dependencyIndex];
            dependencyMetadata[dependencyIndex] = FileMetadataForStartupCache(candidate.absolutePath);
            const auto& metadata = dependencyMetadata[dependencyIndex];
            if (!metadata)
                return;
            const auto previous = previousDependencies.find(candidate.relativePath);
            if (previous == previousDependencies.end())
                dependencyContentHashes[dependencyIndex] = FileContentHashForStartupCache(candidate.absolutePath);
            else
                dependencyContentHashes[dependencyIndex] = ResolveStartupContentHash(
                    candidate.absolutePath, metadata->fingerprint, previous->second->fingerprint, previous->second->contentHash);
        });
    index.dependencies.reserve(dependencyCandidates.size());
    for (size_t dependencyIndex = 0u; dependencyIndex < dependencyCandidates.size(); ++dependencyIndex)
    {
        const auto& metadata = dependencyMetadata[dependencyIndex];
        const auto& contentHash = dependencyContentHashes[dependencyIndex];
        if (!metadata.has_value() || contentHash.empty())
            continue;

        const auto& candidate = dependencyCandidates[dependencyIndex];
        index.dependencies.push_back({
            candidate.ownerAssetPath,
            candidate.relativePath,
            metadata->stamp,
            contentHash,
            metadata->fingerprint
        });
    }

    std::vector<std::string> artifactFastStamps(artifactCandidates.size());
    ParallelForStartupCacheItems(
        artifactCandidates.size(),
        [&](const size_t artifactIndex)
        {
            artifactFastStamps[artifactIndex] = FastFileMetadataStampForStartupCache(
                artifactCandidates[artifactIndex].absolutePath);
        });
    index.artifacts.reserve(artifactCandidates.size());
    for (size_t artifactIndex = 0u; artifactIndex < artifactCandidates.size(); ++artifactIndex)
    {
        const auto& candidate = artifactCandidates[artifactIndex];
        const auto& fastStamp = artifactFastStamps[artifactIndex];
        constexpr std::string_view kFastStampPrefix = "fast:";
        if (fastStamp.rfind(kFastStampPrefix, 0u) != 0u)
            return std::nullopt;

        index.artifacts.push_back({
            candidate.relativePath,
            fastStamp.substr(kFastStampPrefix.size()),
            candidate.contentHash,
            fastStamp
        });
    }

    SortStartupDependencyEntries(index.dependencies);
    index.dependencies.erase(
        std::unique(
            index.dependencies.begin(),
            index.dependencies.end(),
            [](const auto& lhs, const auto& rhs)
            {
                return lhs.ownerAssetPath == rhs.ownerAssetPath &&
                    lhs.relativePath == rhs.relativePath &&
                    lhs.stamp == rhs.stamp &&
                    lhs.contentHash == rhs.contentHash;
            }),
        index.dependencies.end());
    SortStartupArtifactEntries(index.artifacts);
    AssignStartupSourceInputHashes(index.sources, index.dependencies);
    return index;
}

bool TryPatchStartupAssetPreimportIndexForEmptyPlan(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& stampPath,
    const StartupAssetPreimportCacheAnalysis& cacheAnalysis)
{
    if (!cacheAnalysis.loadedIndex.has_value())
    {
        LogStartupIndexPatchSkipped("no-loaded-index");
        return false;
    }
    if (!cacheAnalysis.changedSourcePaths.has_value())
    {
        LogStartupIndexPatchSkipped("no-changed-source-list");
        return false;
    }
    const bool artifactDatabaseStampOnly =
        cacheAnalysis.profile.missReason == "artifact-database-stamp-mismatch";
    if (!artifactDatabaseStampOnly && cacheAnalysis.changedSourcePaths->empty())
    {
        LogStartupIndexPatchSkipped("empty-changed-source-list");
        return false;
    }
    if (!artifactDatabaseStampOnly &&
        cacheAnalysis.profile.missReason != "source-mismatch" &&
        cacheAnalysis.profile.missReason != "input-hash-mismatch")
    {
        LogStartupIndexPatchSkipped("miss-reason-" + cacheAnalysis.profile.missReason);
        return false;
    }

    // Cache analysis has already validated source layout, source content,
    // per-asset input keys, dependencies and artifact payloads. When the
    // facade planned no imports, patching only refreshes stamps/keys in the
    // index; do not re-read files here.
    if (cacheAnalysis.currentSources.empty())
    {
        LogStartupIndexPatchSkipped("no-validated-current-sources");
        return false;
    }
    if (cacheAnalysis.currentSources.size() != cacheAnalysis.loadedIndex->sources.size())
    {
        LogStartupIndexPatchSkipped("validated-source-count-mismatch");
        return false;
    }

    std::unordered_map<std::string, const StartupAssetPreimportSourceEntry*> previousByKey;
    previousByKey.reserve(cacheAnalysis.loadedIndex->sources.size());
    for (const auto& source : cacheAnalysis.loadedIndex->sources)
        previousByKey.emplace(SourceEntryKey(source), &source);

    for (const auto& currentSource : cacheAnalysis.currentSources)
    {
        const auto previous = previousByKey.find(SourceEntryKey(currentSource));
        if (previous == previousByKey.end())
        {
            LogStartupIndexPatchSkipped("validated-source-not-indexed");
            return false;
        }
        if (currentSource.contentHash.empty())
        {
            LogStartupIndexPatchSkipped("validated-source-content-unavailable");
            return false;
        }
        if (!previous->second->contentHash.empty() &&
            previous->second->contentHash != currentSource.contentHash)
        {
            // Genuine content changes must go through import + full rebuild,
            // never an in-place patch that would mark them current.
            LogStartupIndexPatchSkipped("validated-source-content-mismatch");
            return false;
        }
    }

    StartupAssetPreimportIndex patchedIndex = *cacheAnalysis.loadedIndex;
    patchedIndex.artifactDatabaseStamp = NLS::Core::ArtifactDatabaseDataFileStamp(
        NLS::Core::ArtifactDatabasePathForProject(projectRoot));
    patchedIndex.sources = cacheAnalysis.currentSources;
    std::sort(
        patchedIndex.sources.begin(),
        patchedIndex.sources.end(),
        [](const auto& lhs, const auto& rhs)
        {
            return std::tie(lhs.rootMount, lhs.relativePath, lhs.stamp, lhs.contentHash) <
                std::tie(rhs.rootMount, rhs.relativePath, rhs.stamp, rhs.contentHash);
        });
    if (!cacheAnalysis.currentDependencies.empty() || !patchedIndex.dependencies.empty())
        patchedIndex.dependencies = cacheAnalysis.currentDependencies;

    // A failed source whose input key changed is no longer a negative-cache
    // entry; drop it so the next analysis replans it normally.
    if (!patchedIndex.failedSources.empty())
    {
        std::vector<std::string> retainedFailedSources;
        retainedFailedSources.reserve(patchedIndex.failedSources.size());
        for (const auto& failedSource : patchedIndex.failedSources)
        {
            const auto normalizedFailed = NormalizeEditorAssetPath(failedSource);
            bool inputChanged = true;
            for (const auto& previousSource : cacheAnalysis.loadedIndex->sources)
            {
                if (ToStartupEditorAssetPath(previousSource) != normalizedFailed)
                    continue;
                for (const auto& currentSource : cacheAnalysis.currentSources)
                {
                    if (ToStartupEditorAssetPath(currentSource) == normalizedFailed)
                    {
                        inputChanged = currentSource.inputHash != previousSource.inputHash;
                        break;
                    }
                }
                break;
            }
            if (!inputChanged)
                retainedFailedSources.push_back(failedSource);
        }
        patchedIndex.failedSources = std::move(retainedFailedSources);
    }

    if (!WriteStartupAssetPreimportIndex(stampPath, patchedIndex))
    {
        LogStartupIndexPatchSkipped("write-failed");
        return false;
    }

    ++StartupAssetPreimportPatchedIndexWriteCountForTestingStorage();
    return true;
}

void AppendStartupIndexUInt32(std::vector<uint8_t>& bytes, const uint32_t value)
{
    for (size_t byteIndex = 0u; byteIndex < sizeof(value); ++byteIndex)
        bytes.push_back(static_cast<uint8_t>((value >> (byteIndex * 8u)) & 0xffu));
}

void AppendStartupIndexUInt64(std::vector<uint8_t>& bytes, const uint64_t value)
{
    for (size_t byteIndex = 0u; byteIndex < sizeof(value); ++byteIndex)
        bytes.push_back(static_cast<uint8_t>((value >> (byteIndex * 8u)) & 0xffu));
}

bool AppendStartupIndexString(std::vector<uint8_t>& bytes, const std::string_view value)
{
    if (value.size() > kMaxStartupAssetPreimportIndexStringSize)
        return false;

    AppendStartupIndexUInt32(bytes, static_cast<uint32_t>(value.size()));
    bytes.insert(bytes.end(), value.begin(), value.end());
    return true;
}

class StartupIndexBinaryReader final
{
public:
    explicit StartupIndexBinaryReader(const std::vector<uint8_t>& bytes)
        : m_bytes(bytes)
    {
    }

    bool Skip(const size_t size)
    {
        if (size > m_bytes.size() - m_offset)
            return false;
        m_offset += size;
        return true;
    }

    bool ReadUInt32(uint32_t& value)
    {
        if (sizeof(value) > m_bytes.size() - m_offset)
            return false;

        value = 0u;
        for (size_t byteIndex = 0u; byteIndex < sizeof(value); ++byteIndex)
            value |= static_cast<uint32_t>(m_bytes[m_offset + byteIndex]) << (byteIndex * 8u);
        m_offset += sizeof(value);
        return true;
    }

    bool ReadUInt64(uint64_t& value)
    {
        if (sizeof(value) > m_bytes.size() - m_offset)
            return false;

        value = 0u;
        for (size_t byteIndex = 0u; byteIndex < sizeof(value); ++byteIndex)
            value |= static_cast<uint64_t>(m_bytes[m_offset + byteIndex]) << (byteIndex * 8u);
        m_offset += sizeof(value);
        return true;
    }

    bool ReadString(std::string& value)
    {
        uint32_t size = 0u;
        if (!ReadUInt32(size) ||
            size > kMaxStartupAssetPreimportIndexStringSize ||
            size > m_bytes.size() - m_offset)
        {
            return false;
        }

        value.assign(
            reinterpret_cast<const char*>(m_bytes.data() + m_offset),
            static_cast<size_t>(size));
        m_offset += size;
        return true;
    }

    bool IsAtEnd() const
    {
        return m_offset == m_bytes.size();
    }

private:
    const std::vector<uint8_t>& m_bytes;
    size_t m_offset = 0u;
};

bool IsStartupAssetPreimportBinaryIndex(const std::vector<uint8_t>& bytes)
{
    return bytes.size() >= kStartupAssetPreimportBinaryMagic.size() &&
        std::equal(
            kStartupAssetPreimportBinaryMagic.begin(),
            kStartupAssetPreimportBinaryMagic.end(),
            bytes.begin());
}

bool ReadStartupIndexEntryCount(StartupIndexBinaryReader& reader, size_t& count)
{
    uint64_t storedCount = 0u;
    if (!reader.ReadUInt64(storedCount) ||
        storedCount > kMaxStartupAssetPreimportIndexEntryCount ||
        storedCount > std::numeric_limits<size_t>::max())
    {
        return false;
    }

    count = static_cast<size_t>(storedCount);
    return true;
}

std::optional<std::vector<uint8_t>> SerializeStartupAssetPreimportIndex(
    const StartupAssetPreimportIndex& index)
{
    if (index.sources.size() > kMaxStartupAssetPreimportIndexEntryCount ||
        index.sourceDirectories.size() > kMaxStartupAssetPreimportIndexEntryCount ||
        index.dependencies.size() > kMaxStartupAssetPreimportIndexEntryCount ||
        index.artifacts.size() > kMaxStartupAssetPreimportIndexEntryCount ||
        index.failedSources.size() > kMaxStartupAssetPreimportIndexEntryCount)
    {
        return std::nullopt;
    }

    std::vector<uint8_t> bytes;
    bytes.reserve(256u);
    bytes.insert(
        bytes.end(),
        kStartupAssetPreimportBinaryMagic.begin(),
        kStartupAssetPreimportBinaryMagic.end());
    AppendStartupIndexUInt32(bytes, kStartupAssetPreimportBinarySchemaVersion);
    if (!AppendStartupIndexString(bytes, kStartupAssetPreimportStampVersion) ||
        !AppendStartupIndexString(bytes, index.projectRoot) ||
        !AppendStartupIndexString(bytes, index.artifactDatabaseStamp))
    {
        return std::nullopt;
    }

    AppendStartupIndexUInt64(bytes, index.sources.size());
    AppendStartupIndexUInt64(bytes, index.sourceDirectories.size());
    AppendStartupIndexUInt64(bytes, index.dependencies.size());
    AppendStartupIndexUInt64(bytes, index.artifacts.size());
    AppendStartupIndexUInt64(bytes, index.failedSources.size());
    for (const auto& source : index.sources)
    {
        if (!AppendStartupIndexString(bytes, source.rootMount) ||
            !AppendStartupIndexString(bytes, source.relativePath) ||
            !AppendStartupIndexString(bytes, source.stamp) ||
            !AppendStartupIndexString(bytes, source.contentHash) ||
            !AppendStartupIndexString(bytes, source.fingerprint) ||
            !AppendStartupIndexString(bytes, source.inputHash))
        {
            return std::nullopt;
        }
    }
    for (const auto& directory : index.sourceDirectories)
    {
        if (!AppendStartupIndexString(bytes, directory.rootMount) ||
            !AppendStartupIndexString(bytes, directory.relativePath) ||
            !AppendStartupIndexString(bytes, directory.stamp))
        {
            return std::nullopt;
        }
    }
    for (const auto& dependency : index.dependencies)
    {
        if (!AppendStartupIndexString(bytes, dependency.ownerAssetPath) ||
            !AppendStartupIndexString(bytes, dependency.relativePath) ||
            !AppendStartupIndexString(bytes, dependency.stamp) ||
            !AppendStartupIndexString(bytes, dependency.contentHash) ||
            !AppendStartupIndexString(bytes, dependency.fingerprint))
        {
            return std::nullopt;
        }
    }
    for (const auto& artifact : index.artifacts)
    {
        if (!AppendStartupIndexString(bytes, artifact.relativePath) ||
            !AppendStartupIndexString(bytes, artifact.stamp) ||
            !AppendStartupIndexString(bytes, artifact.contentHash) ||
            !AppendStartupIndexString(bytes, artifact.fingerprint))
        {
            return std::nullopt;
        }
    }
    for (const auto& failedSource : index.failedSources)
    {
        if (!AppendStartupIndexString(bytes, failedSource))
            return std::nullopt;
    }
    return bytes;
}

std::optional<StartupAssetPreimportIndex> LoadBinaryStartupAssetPreimportIndex(
    const std::vector<uint8_t>& bytes,
    const std::string* expectedProjectRoot)
{
    if (!IsStartupAssetPreimportBinaryIndex(bytes))
        return std::nullopt;

    StartupIndexBinaryReader reader(bytes);
    if (!reader.Skip(kStartupAssetPreimportBinaryMagic.size()))
        return std::nullopt;

    uint32_t schemaVersion = 0u;
    std::string stampVersion;
    StartupAssetPreimportIndex index;
    if (!reader.ReadUInt32(schemaVersion) ||
        schemaVersion != kStartupAssetPreimportBinarySchemaVersion ||
        !reader.ReadString(stampVersion) ||
        stampVersion != kStartupAssetPreimportStampVersion ||
        !reader.ReadString(index.projectRoot) ||
        !reader.ReadString(index.artifactDatabaseStamp))
    {
        return std::nullopt;
    }

    if (expectedProjectRoot != nullptr && index.projectRoot != *expectedProjectRoot)
        return index;

    size_t sourceCount = 0u;
    size_t sourceDirectoryCount = 0u;
    size_t dependencyCount = 0u;
    size_t artifactCount = 0u;
    size_t failedSourceCount = 0u;
    if (!ReadStartupIndexEntryCount(reader, sourceCount) ||
        !ReadStartupIndexEntryCount(reader, sourceDirectoryCount) ||
        !ReadStartupIndexEntryCount(reader, dependencyCount) ||
        !ReadStartupIndexEntryCount(reader, artifactCount) ||
        !ReadStartupIndexEntryCount(reader, failedSourceCount))
    {
        return std::nullopt;
    }

    index.sources.reserve(sourceCount);
    index.sourceDirectories.reserve(sourceDirectoryCount);
    index.dependencies.reserve(dependencyCount);
    index.artifacts.reserve(artifactCount);
    index.failedSources.reserve(failedSourceCount);
    for (size_t sourceIndex = 0u; sourceIndex < sourceCount; ++sourceIndex)
    {
        StartupAssetPreimportSourceEntry source;
        if (!reader.ReadString(source.rootMount) ||
            !reader.ReadString(source.relativePath) ||
            !reader.ReadString(source.stamp) ||
            !reader.ReadString(source.contentHash) ||
            !reader.ReadString(source.fingerprint) ||
            !reader.ReadString(source.inputHash))
        {
            return std::nullopt;
        }
        index.sources.push_back(std::move(source));
    }
    for (size_t directoryIndex = 0u; directoryIndex < sourceDirectoryCount; ++directoryIndex)
    {
        StartupAssetPreimportDirectoryEntry directory;
        if (!reader.ReadString(directory.rootMount) ||
            !reader.ReadString(directory.relativePath) ||
            !reader.ReadString(directory.stamp))
        {
            return std::nullopt;
        }
        index.sourceDirectories.push_back(std::move(directory));
    }
    for (size_t dependencyIndex = 0u; dependencyIndex < dependencyCount; ++dependencyIndex)
    {
        StartupAssetPreimportDependencyEntry dependency;
        if (!reader.ReadString(dependency.ownerAssetPath) ||
            !reader.ReadString(dependency.relativePath) ||
            !reader.ReadString(dependency.stamp) ||
            !reader.ReadString(dependency.contentHash) ||
            !reader.ReadString(dependency.fingerprint))
        {
            return std::nullopt;
        }
        index.dependencies.push_back(std::move(dependency));
    }
    for (size_t artifactIndex = 0u; artifactIndex < artifactCount; ++artifactIndex)
    {
        StartupAssetPreimportArtifactEntry artifact;
        if (!reader.ReadString(artifact.relativePath) ||
            !reader.ReadString(artifact.stamp) ||
            !reader.ReadString(artifact.contentHash) ||
            !reader.ReadString(artifact.fingerprint))
        {
            return std::nullopt;
        }
        index.artifacts.push_back(std::move(artifact));
    }
    for (size_t failedIndex = 0u; failedIndex < failedSourceCount; ++failedIndex)
    {
        std::string failedSource;
        if (!reader.ReadString(failedSource))
            return std::nullopt;
        index.failedSources.push_back(std::move(failedSource));
    }
    if (!reader.IsAtEnd() ||
        index.projectRoot.empty())
    {
        return std::nullopt;
    }

    std::sort(
        index.sourceDirectories.begin(),
        index.sourceDirectories.end(),
        [](const auto& lhs, const auto& rhs)
        {
            return std::tie(lhs.rootMount, lhs.relativePath, lhs.stamp) <
                std::tie(rhs.rootMount, rhs.relativePath, rhs.stamp);
        });
    SortStartupDependencyEntries(index.dependencies);
    SortStartupArtifactEntries(index.artifacts);
    return index;
}

std::optional<StartupAssetPreimportIndex> LoadLegacyStartupAssetPreimportIndex(
    const std::filesystem::path& stampPath,
    const std::string* expectedProjectRoot = nullptr)
{
    std::ifstream input(stampPath, std::ios::binary);
    if (!input)
        return std::nullopt;

    StartupAssetPreimportIndex index;
    index.loadedFromLegacyText = true;
    bool sawVersion = false;
    bool sawEnd = false;
    std::optional<size_t> expectedSourceCount;
    std::optional<size_t> expectedSourceDirectoryCount;
    std::optional<size_t> expectedDependencyCount;
    std::optional<size_t> expectedArtifactCount;
    std::string line;
    while (std::getline(input, line))
    {
        std::istringstream stream(line);
        std::string key;
        stream >> key;
        if (key == "version")
        {
            std::string version;
            stream >> std::quoted(version);
            if (version != kStartupAssetPreimportStampVersion)
                return std::nullopt;
            sawVersion = true;
        }
        else if (key == "projectRoot")
        {
            stream >> std::quoted(index.projectRoot);
            if (stream.fail())
                return std::nullopt;
            if (sawVersion &&
                expectedProjectRoot != nullptr &&
                index.projectRoot != *expectedProjectRoot)
            {
                return index;
            }
        }
        else if (key == "artifactDb")
        {
            stream >> std::quoted(index.artifactDatabaseStamp);
            if (stream.fail())
                return std::nullopt;
        }
        else if (key == "sourceCount")
        {
            size_t count = 0u;
            stream >> count;
            if (stream.fail() || count > kMaxStartupAssetPreimportIndexEntryCount)
                return std::nullopt;
            expectedSourceCount = count;
            index.sources.reserve(count);
        }
        else if (key == "dependencyCount")
        {
            size_t count = 0u;
            stream >> count;
            if (stream.fail() || count > kMaxStartupAssetPreimportIndexEntryCount)
                return std::nullopt;
            expectedDependencyCount = count;
            index.dependencies.reserve(count);
        }
        else if (key == "sourceDirectoryCount")
        {
            size_t count = 0u;
            stream >> count;
            if (stream.fail() || count > kMaxStartupAssetPreimportIndexEntryCount)
                return std::nullopt;
            expectedSourceDirectoryCount = count;
            index.sourceDirectories.reserve(count);
        }
        else if (key == "artifactCount")
        {
            size_t count = 0u;
            stream >> count;
            if (stream.fail() || count > kMaxStartupAssetPreimportIndexEntryCount)
                return std::nullopt;
            expectedArtifactCount = count;
            index.artifacts.reserve(count);
        }
        else if (key == "source")
        {
            StartupAssetPreimportSourceEntry source;
            stream >> std::quoted(source.rootMount)
                >> std::quoted(source.relativePath)
                >> std::quoted(source.stamp)
                >> std::quoted(source.contentHash)
                >> std::quoted(source.fingerprint)
                >> std::quoted(source.inputHash);
            if (stream.fail())
                return std::nullopt;
            index.sources.push_back(std::move(source));
        }
        else if (key == "sourceDirectory")
        {
            StartupAssetPreimportDirectoryEntry directory;
            stream >> std::quoted(directory.rootMount)
                >> std::quoted(directory.relativePath)
                >> std::quoted(directory.stamp);
            if (stream.fail())
                return std::nullopt;
            index.sourceDirectories.push_back(std::move(directory));
        }
        else if (key == "dependency")
        {
            StartupAssetPreimportDependencyEntry dependency;
            stream >> std::quoted(dependency.ownerAssetPath)
                >> std::quoted(dependency.relativePath)
                >> std::quoted(dependency.stamp)
                >> std::quoted(dependency.contentHash)
                >> std::quoted(dependency.fingerprint);
            if (stream.fail())
                return std::nullopt;
            index.dependencies.push_back(std::move(dependency));
        }
        else if (key == "artifact")
        {
            StartupAssetPreimportArtifactEntry artifact;
            stream >> std::quoted(artifact.relativePath)
                >> std::quoted(artifact.stamp)
                >> std::quoted(artifact.contentHash)
                >> std::quoted(artifact.fingerprint);
            if (stream.fail())
                return std::nullopt;
            index.artifacts.push_back(std::move(artifact));
        }
        else if (key == "end")
        {
            std::string version;
            stream >> std::quoted(version);
            if (version != kStartupAssetPreimportStampVersion)
                return std::nullopt;
            sawEnd = true;
        }
    }

    if (!sawVersion ||
        !sawEnd ||
        index.projectRoot.empty())
    {
        return std::nullopt;
    }
    if (!expectedSourceCount.has_value() ||
        !expectedSourceDirectoryCount.has_value() ||
        !expectedDependencyCount.has_value() ||
        !expectedArtifactCount.has_value() ||
        *expectedSourceCount != index.sources.size() ||
        *expectedSourceDirectoryCount != index.sourceDirectories.size() ||
        *expectedDependencyCount != index.dependencies.size() ||
        *expectedArtifactCount != index.artifacts.size())
    {
        return std::nullopt;
    }
    std::sort(
        index.sourceDirectories.begin(),
        index.sourceDirectories.end(),
        [](const auto& lhs, const auto& rhs)
        {
            return std::tie(lhs.rootMount, lhs.relativePath, lhs.stamp) <
                std::tie(rhs.rootMount, rhs.relativePath, rhs.stamp);
        });
    SortStartupDependencyEntries(index.dependencies);
    SortStartupArtifactEntries(index.artifacts);
    return index;
}

bool WriteLegacyStartupAssetPreimportIndex(
    const std::filesystem::path& stampPath,
    const StartupAssetPreimportIndex& index)
{
    std::error_code error;
std::string directoryDiagnostics;
    if (!stampPath.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(stampPath.parent_path().string(), &directoryDiagnostics))

        return false;

    auto tempPath = stampPath;
    tempPath += ".tmp";
    std::ostringstream serialized;
    serialized << "version " << std::quoted(std::string(kStartupAssetPreimportStampVersion)) << '\n';
    serialized << "projectRoot " << std::quoted(index.projectRoot) << '\n';
    serialized << "artifactDb " << std::quoted(index.artifactDatabaseStamp) << '\n';
    serialized << "sourceCount " << index.sources.size() << '\n';
    serialized << "sourceDirectoryCount " << index.sourceDirectories.size() << '\n';
    serialized << "dependencyCount " << index.dependencies.size() << '\n';
    serialized << "artifactCount " << index.artifacts.size() << '\n';
    for (const auto& source : index.sources)
    {
        serialized << "source "
            << std::quoted(source.rootMount) << ' '
            << std::quoted(source.relativePath) << ' '
            << std::quoted(source.stamp) << ' '
            << std::quoted(source.contentHash) << ' '
            << std::quoted(source.fingerprint) << ' '
            << std::quoted(source.inputHash) << '\n';
    }
    for (const auto& directory : index.sourceDirectories)
    {
        serialized << "sourceDirectory "
            << std::quoted(directory.rootMount) << ' '
            << std::quoted(directory.relativePath) << ' '
            << std::quoted(directory.stamp) << '\n';
    }
    for (const auto& dependency : index.dependencies)
    {
        serialized << "dependency "
            << std::quoted(dependency.ownerAssetPath) << ' '
            << std::quoted(dependency.relativePath) << ' '
            << std::quoted(dependency.stamp) << ' '
            << std::quoted(dependency.contentHash) << ' '
            << std::quoted(dependency.fingerprint) << '\n';
    }
    for (const auto& artifact : index.artifacts)
    {
        serialized << "artifact "
            << std::quoted(artifact.relativePath) << ' '
            << std::quoted(artifact.stamp) << ' '
            << std::quoted(artifact.contentHash) << ' '
            << std::quoted(artifact.fingerprint) << '\n';
    }
    serialized << "end " << std::quoted(std::string(kStartupAssetPreimportStampVersion)) << '\n';
    const auto serializedText = serialized.str();

    {
        std::ifstream existing(stampPath, std::ios::binary);
        if (existing)
        {
            const std::string existingText {
                std::istreambuf_iterator<char>(existing),
                std::istreambuf_iterator<char>()};
            if (existingText == serializedText)
                return true;
        }
    }

    std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;
    output << serializedText;
    output.close();
    if (!output)
    {
        (void)NLS::Core::GetFileSystem().Delete(tempPath.string(), /*recurse=*/false);
        return false;
    }

    // Two atomic attempts: rename, and if that fails clear the target and try once more. AtomicMove rather than
    // Move, because a copy fallback here would leave both the stamp and the temp file present.
    std::string renameDiagnostics;
    if (!NLS::Core::GetFileSystem().AtomicMove(tempPath.string(), stampPath.string(), &renameDiagnostics))
    {
        (void)NLS::Core::GetFileSystem().Delete(stampPath.string(), /*recurse=*/false);
        if (!NLS::Core::GetFileSystem().AtomicMove(tempPath.string(), stampPath.string(), &renameDiagnostics))
        {
            (void)NLS::Core::GetFileSystem().Delete(tempPath.string(), /*recurse=*/false);
            return false;
        }
    }
    ++StartupAssetPreimportShardWriteCountForTestingStorage();
    return true;
}

std::optional<StartupAssetPreimportIndex> LoadStartupAssetPreimportIndex(
    const std::filesystem::path& stampPath,
    const std::string* expectedProjectRoot = nullptr)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    ++StartupAssetPreimportIndexLoadCountForTestingStorage();
#endif
    std::ifstream input(stampPath, std::ios::binary);
    if (!input)
        return std::nullopt;

    std::array<uint8_t, kStartupAssetPreimportBinaryMagic.size()> prefix {};
    input.read(reinterpret_cast<char*>(prefix.data()), static_cast<std::streamsize>(prefix.size()));
    const bool isBinary = input.gcount() == static_cast<std::streamsize>(prefix.size()) &&
        std::equal(prefix.begin(), prefix.end(), kStartupAssetPreimportBinaryMagic.begin());
    if (!isBinary)
    {
        return LoadLegacyStartupAssetPreimportIndex(
            stampPath,
            expectedProjectRoot);
    }

    input.clear();
    input.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes {
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>()};
    return LoadBinaryStartupAssetPreimportIndex(
        bytes,
        expectedProjectRoot);
}

bool WriteStartupAssetPreimportIndex(
    const std::filesystem::path& stampPath,
    const StartupAssetPreimportIndex& index)
{
    const auto serialized = SerializeStartupAssetPreimportIndex(index);
    if (!serialized.has_value() ||
        serialized->size() > static_cast<size_t>(std::numeric_limits<std::streamsize>::max()))
    {
        return false;
    }

    std::error_code error;
std::string directoryDiagnostics2;
    if (!stampPath.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(stampPath.parent_path().string(), &directoryDiagnostics2))

        return false;

    {
        std::ifstream existing(stampPath, std::ios::binary);
        if (existing)
        {
            const std::vector<uint8_t> existingBytes {
                std::istreambuf_iterator<char>(existing),
                std::istreambuf_iterator<char>()};
            if (existingBytes == *serialized)
                return true;
        }
    }

    auto tempPath = stampPath;
    tempPath += ".tmp";
    std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;
    output.write(
        reinterpret_cast<const char*>(serialized->data()),
        static_cast<std::streamsize>(serialized->size()));
    output.close();
    if (!output)
    {
        (void)NLS::Core::GetFileSystem().Delete(tempPath.string(), /*recurse=*/false);
        return false;
    }

    // Two atomic attempts: rename, and if that fails clear the target and try once more. AtomicMove rather than
    // Move, because a copy fallback here would leave both the stamp and the temp file present.
    std::string renameDiagnostics;
    if (!NLS::Core::GetFileSystem().AtomicMove(tempPath.string(), stampPath.string(), &renameDiagnostics))
    {
        (void)NLS::Core::GetFileSystem().Delete(stampPath.string(), /*recurse=*/false);
        if (!NLS::Core::GetFileSystem().AtomicMove(tempPath.string(), stampPath.string(), &renameDiagnostics))
        {
            (void)NLS::Core::GetFileSystem().Delete(tempPath.string(), /*recurse=*/false);
            return false;
        }
    }
    ++StartupAssetPreimportShardWriteCountForTestingStorage();
    return true;
}

StartupAssetPreimportCacheAnalysis AnalyzeStartupAssetPreimportCache(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& stampPath)
{
    NLS_PROFILE_NAMED_SCOPE("AssetPreimport::AnalyzeCache");
    StartupAssetPreimportCacheAnalysis analysis;
    const auto checkBegin = std::chrono::steady_clock::now();
    const auto metadataQueriesAtBegin = StartupAssetPreimportFileMetadataQueryCountForTestingStorage().load();
    const auto contentHashReadsAtBegin = StartupAssetPreimportContentHashReadCountForTestingStorage().load();
    const auto importerFingerprintComputesAtBegin =
        StartupAssetPreimportImporterFingerprintComputeCountForTestingStorage();
    const auto finishAnalysis =
        [
            &analysis,
            checkBegin,
            metadataQueriesAtBegin,
            contentHashReadsAtBegin,
            importerFingerprintComputesAtBegin
        ]() -> StartupAssetPreimportCacheAnalysis
        {
            analysis.profile.trackedFileEntryCount =
                analysis.profile.sourceEntryCount +
                analysis.profile.dependencyEntryCount +
                analysis.profile.artifactEntryCount;
            analysis.profile.elapsedMilliseconds = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - checkBegin).count());
            analysis.profile.fileMetadataQueryCount =
                StartupAssetPreimportFileMetadataQueryCountForTestingStorage().load() - metadataQueriesAtBegin;
            analysis.profile.contentHashReadCount =
                StartupAssetPreimportContentHashReadCountForTestingStorage().load() - contentHashReadsAtBegin;
            analysis.profile.importerFingerprintComputeCount =
                StartupAssetPreimportImporterFingerprintComputeCountForTestingStorage() -
                    importerFingerprintComputesAtBegin;
            return analysis;
        };
    const auto finishMiss =
        [&analysis, &finishAnalysis](std::string reason) -> StartupAssetPreimportCacheAnalysis
        {
            analysis.profile.missReason = std::move(reason);
            return finishAnalysis();
    };
    const auto normalizedProjectRoot = NLS::Core::NormalizeAssetPath(projectRoot);
    const auto normalizedProjectRootString = normalizedProjectRoot.generic_string();
    auto validationStageBegin = std::chrono::steady_clock::now();
    const auto logValidationStage =
        [&validationStageBegin](std::string_view stage, const size_t itemCount = 0u)
        {
            LogStartupTiming(stage, validationStageBegin, itemCount);
            validationStageBegin = std::chrono::steady_clock::now();
        };
    auto index = LoadStartupAssetPreimportIndex(
        stampPath,
        &normalizedProjectRootString);
    logValidationStage("Cache validation stage LoadIndex");
    if (!index.has_value())
    {
        return finishMiss("index-unavailable");
    }
    analysis.loadedIndex = *index;
    analysis.patchLoadedIndexOnCacheHit = index->loadedFromLegacyText;
    if (index->projectRoot != normalizedProjectRootString)
    {
        return finishMiss("project-root-mismatch");
    }
    // Freshness is decided per asset below: each source entry's stored input
    // key (source + settings + importer component + dependency hashes) is
    // compared with the recomputed key, and artifact payloads are validated
    // per file. The ArtifactDB stamp is only a signal that some writer may
    // have edited manifest metadata (importer versions); it makes the plan
    // re-ask the façade per asset and never invalidates cached sources.
    const auto currentArtifactDatabaseStamp = NLS::Core::ArtifactDatabaseDataFileStamp(
        NLS::Core::ArtifactDatabasePathForProject(normalizedProjectRoot));
    const bool artifactDatabaseStampChanged =
        !index->artifactDatabaseStamp.empty() &&
        !currentArtifactDatabaseStamp.empty() &&
        index->artifactDatabaseStamp != currentArtifactDatabaseStamp;
    analysis.profile.sourceEntryCount = index->sources.size();
    analysis.profile.sourceDirectoryEntryCount = index->sourceDirectories.size();
    analysis.profile.dependencyEntryCount = index->dependencies.size();
    analysis.profile.artifactEntryCount = index->artifacts.size();

    std::unordered_map<std::string, StartupAssetPreimportSourceEntry> previousSourcesByKey;
    previousSourcesByKey.reserve(index->sources.size());
    for (const auto& source : index->sources)
        previousSourcesByKey.emplace(SourceEntryKey(source), source);
    logValidationStage("Cache validation stage BuildPreviousSourceMap", index->sources.size());

    auto currentSourceCollection = TryCollectStartupSourceEntriesFromIndex(
        normalizedProjectRoot,
        *index,
        previousSourcesByKey);
    logValidationStage("Cache validation stage CollectSourcesFromIndex", index->sources.size());
    if (!currentSourceCollection.has_value())
    {
        currentSourceCollection = CollectStartupSourceEntries(normalizedProjectRoot, &previousSourcesByKey);
        logValidationStage("Cache validation stage CollectSourcesByEnumeration");
    }
    if (!currentSourceCollection.has_value())
    {
        return finishMiss("source-collection-failed");
    }
    auto currentSources = currentSourceCollection->sources;
    const auto currentDependencies = CollectStartupDependencyEntriesFromIndex(normalizedProjectRoot, *index);
    logValidationStage("Cache validation stage CollectDependenciesFromIndex", index->dependencies.size());
    analysis.currentDependencies = currentDependencies;
    AssignStartupSourceInputHashes(currentSources, currentDependencies);
    logValidationStage("Cache validation stage ComputeSourceInputKeys", currentSources.size());

    // Dependency changes invalidate only their owners (compared below),
    // instead of failing the whole cache validation.
    const auto dependencySignatureByOwner =
        [](const std::vector<StartupAssetPreimportDependencyEntry>& dependencies)
    {
        std::unordered_map<std::string, std::string> signatures;
        for (const auto& dependency : dependencies)
        {
            auto& signature = signatures[NormalizeEditorAssetPath(dependency.ownerAssetPath)];
            signature += NormalizeEditorAssetPath(dependency.relativePath);
            signature.push_back('=');
            signature += dependency.contentHash;
            signature.push_back(';');
        }
        return signatures;
    };
    const auto previousDependencySignatures = dependencySignatureByOwner(index->dependencies);
    const auto currentDependencySignatures = dependencySignatureByOwner(currentDependencies);
    std::vector<std::string> changedDependencyOwnerPaths;
    for (const auto& [ownerPath, signature] : currentDependencySignatures)
    {
        const auto previous = previousDependencySignatures.find(ownerPath);
        if (previous == previousDependencySignatures.end() || previous->second != signature)
            changedDependencyOwnerPaths.push_back(ownerPath);
    }
    for (const auto& [ownerPath, _] : previousDependencySignatures)
    {
        if (!currentDependencySignatures.contains(ownerPath))
            changedDependencyOwnerPaths.push_back(ownerPath);
    }
    std::sort(changedDependencyOwnerPaths.begin(), changedDependencyOwnerPaths.end());
    changedDependencyOwnerPaths.erase(
        std::unique(changedDependencyOwnerPaths.begin(), changedDependencyOwnerPaths.end()),
        changedDependencyOwnerPaths.end());

    std::vector<StartupArtifactCacheValidationResult> artifactValidationResults(index->artifacts.size());
    ParallelForStartupCacheItems(
        index->artifacts.size(),
        [&](const size_t artifactIndex)
        {
            const auto& artifact = index->artifacts[artifactIndex];
            const auto absolutePath = ResolveStartupArtifactPath(normalizedProjectRoot, artifact.relativePath);
            auto& validationResult = artifactValidationResults[artifactIndex];
            if (artifact.fingerprint.rfind("fast:", 0u) == 0u)
            {
                const auto stampMatches = FastFileMetadataStampMatchesStartupCache(absolutePath, artifact.fingerprint);
                if (!stampMatches.has_value())
                {
                    validationResult.failure = StartupArtifactCacheValidationFailure::MetadataUnavailable;
                    return;
                }
                if (stampMatches.value())
                    return;

                const auto metadata = FileMetadataForStartupCache(absolutePath);
                if (!metadata.has_value() || metadata->stamp.empty() || metadata->fastStamp.empty())
                {
                    validationResult.failure = StartupArtifactCacheValidationFailure::MetadataUnavailable;
                    return;
                }
                if (!ArtifactPayloadContentMatchesStartupCache(absolutePath, artifact.contentHash))
                {
                    validationResult.failure = StartupArtifactCacheValidationFailure::ContentMismatch;
                    return;
                }
                validationResult.needsIndexPatch = true;
                validationResult.stamp = metadata->stamp;
                validationResult.fastStamp = metadata->fastStamp;
                return;
            }

            const auto metadata = FileMetadataForStartupCache(absolutePath);
            if (!metadata.has_value() || metadata->stamp.empty() || metadata->fastStamp.empty())
            {
                validationResult.failure = StartupArtifactCacheValidationFailure::MetadataUnavailable;
                return;
            }
            if (metadata->stamp != artifact.stamp &&
                !ArtifactPayloadContentMatchesStartupCache(absolutePath, artifact.contentHash))
            {
                validationResult.failure = StartupArtifactCacheValidationFailure::ContentMismatch;
                return;
            }
            validationResult.needsIndexPatch = true;
            validationResult.stamp = metadata->stamp;
            validationResult.fastStamp = metadata->fastStamp;
        });

    bool needsFastArtifactStampPatch = false;
    StartupAssetPreimportIndex patchedFastArtifactIndex = *index;
    for (size_t artifactIndex = 0u; artifactIndex < index->artifacts.size(); ++artifactIndex)
    {
        const auto& validationResult = artifactValidationResults[artifactIndex];
        switch (validationResult.failure)
        {
        case StartupArtifactCacheValidationFailure::MetadataUnavailable:
            return finishMiss("artifact-metadata-unavailable");
        case StartupArtifactCacheValidationFailure::ContentMismatch:
            return finishMiss("artifact-content-mismatch");
        case StartupArtifactCacheValidationFailure::None:
            break;
        }
        if (!validationResult.needsIndexPatch)
            continue;
        patchedFastArtifactIndex.artifacts[artifactIndex].stamp = validationResult.stamp;
        patchedFastArtifactIndex.artifacts[artifactIndex].fingerprint = validationResult.fastStamp;
        needsFastArtifactStampPatch = true;
    }
    logValidationStage(
        needsFastArtifactStampPatch
            ? "Cache validation stage ValidateArtifactLegacyStamps"
            : "Cache validation stage ValidateArtifactFastStamps",
        index->artifacts.size());
    if (needsFastArtifactStampPatch)
    {
        analysis.loadedIndex = std::move(patchedFastArtifactIndex);
        analysis.patchLoadedIndexOnCacheHit = true;
    }

    analysis.currentSourceAssetPaths.reserve(currentSources.size());
    analysis.currentSources = currentSources;
    for (const auto& source : currentSources)
    {
        if (!source.absolutePath.empty() && !NLS::Core::IsMetaFilePath(source.absolutePath))
            analysis.currentSourceAssetPaths.push_back(source.absolutePath);
    }
    logValidationStage("Cache validation stage BuildCurrentSourcePaths", currentSources.size());

    std::vector<std::filesystem::path> changedPaths;
    std::vector<std::filesystem::path> sourceChangedEditorPaths;
    std::vector<std::filesystem::path> dependencyChangedEditorPaths;
    std::vector<std::filesystem::path> sourceChangedAbsoluteSourcePaths;
    std::vector<std::filesystem::path> dependencyChangedAbsoluteSourcePaths;
    bool sourceContentChanged = false;
    bool inputHashChanged = false;
    size_t metadataOnlySourceChangeCount = 0u;
    size_t contentChangedSourceCount = 0u;
    size_t inputHashChangedSourceCount = 0u;

    const bool sourceEntriesChanged = !SourceEntriesEqual(index->sources, currentSources);
    {
        for (const auto& source : currentSources)
        {
            const auto key = SourceEntryKey(source);
            const auto previous = previousSourcesByKey.find(key);
            const auto editorAssetPath = ToStartupEditorAssetPath(source);
            const auto recordChangedSource = [&]()
            {
                changedPaths.push_back(editorAssetPath);
                sourceChangedEditorPaths.push_back(editorAssetPath);
                if (!source.absolutePath.empty() && !NLS::Core::IsMetaFilePath(source.absolutePath))
                    sourceChangedAbsoluteSourcePaths.push_back(source.absolutePath);
            };

            if (previous == previousSourcesByKey.end())
            {
                sourceContentChanged = true;
                ++contentChangedSourceCount;
                recordChangedSource();
                continue;
            }

            const bool contentChanged = !SourceEntryContentEqual(source, previous->second);
            const bool keyChanged = previous->second.inputHash != source.inputHash;
            if (contentChanged)
            {
                sourceContentChanged = true;
                ++contentChangedSourceCount;
            }
            else if (keyChanged)
            {
                inputHashChanged = true;
                ++inputHashChangedSourceCount;
            }
            else if (!SourceEntryMetadataEqual(source, previous->second))
            {
                ++metadataOnlySourceChangeCount;
            }

            if (contentChanged || keyChanged || !SourceEntryMetadataEqual(source, previous->second))
                recordChangedSource();
            previousSourcesByKey.erase(previous);
        }

        for (const auto& [_, removedSource] : previousSourcesByKey)
        {
            sourceContentChanged = true;
            ++contentChangedSourceCount;
            const auto editorAssetPath = ToStartupEditorAssetPath(removedSource);
            changedPaths.push_back(editorAssetPath);
            sourceChangedEditorPaths.push_back(editorAssetPath);
            if (!removedSource.absolutePath.empty() && !NLS::Core::IsMetaFilePath(removedSource.absolutePath))
                sourceChangedAbsoluteSourcePaths.push_back(removedSource.absolutePath);
        }
    }

    for (const auto& ownerPath : changedDependencyOwnerPaths)
    {
        inputHashChanged = true;
        changedPaths.push_back(ownerPath);
        dependencyChangedEditorPaths.push_back(ownerPath);
        for (const auto& source : currentSources)
        {
            if (ToStartupEditorAssetPath(source) == ownerPath &&
                !source.absolutePath.empty() &&
                !NLS::Core::IsMetaFilePath(source.absolutePath))
            {
                dependencyChangedAbsoluteSourcePaths.push_back(source.absolutePath);
                break;
            }
        }
    }
    logValidationStage("Cache validation stage DetectChangedSources", currentSources.size());

    if (!changedPaths.empty() || artifactDatabaseStampChanged)
    {
        std::sort(changedPaths.begin(), changedPaths.end());
        changedPaths.erase(std::unique(changedPaths.begin(), changedPaths.end()), changedPaths.end());
        LogStartupTiming(
            inputHashChanged
                ? "Per-asset input-key startup cache check"
                : "Changed-source startup cache check",
            checkBegin,
            changedPaths.size());
        auto dependencyCandidateAssetPaths = BuildStartupPreimportCandidateAssetPaths(
            *index,
            dependencyChangedEditorPaths,
            false);
        auto sourceCandidateAssetPaths = BuildStartupPreimportCandidateAssetPaths(
            *index,
            sourceChangedEditorPaths,
            false);
        analysis.candidatePreimportAssetPaths = std::move(dependencyCandidateAssetPaths);
        analysis.candidatePreimportAssetPaths.insert(
            analysis.candidatePreimportAssetPaths.end(),
            sourceCandidateAssetPaths.begin(),
            sourceCandidateAssetPaths.end());
        if (artifactDatabaseStampChanged)
        {
            // Manifests may have been edited by another writer; ask the
            // façade per asset instead of trusting the cached freshness.
            for (const auto& source : currentSources)
            {
                const auto editorAssetPath = ToStartupEditorAssetPath(source);
                if (IsStartupPreimportAssetType(NLS::Core::InferAssetType(editorAssetPath)))
                    analysis.candidatePreimportAssetPaths.push_back(editorAssetPath);
            }
        }
        std::sort(analysis.candidatePreimportAssetPaths.begin(), analysis.candidatePreimportAssetPaths.end());
        analysis.candidatePreimportAssetPaths.erase(
            std::unique(
                analysis.candidatePreimportAssetPaths.begin(),
                analysis.candidatePreimportAssetPaths.end()),
            analysis.candidatePreimportAssetPaths.end());
        size_t resolvedRefreshSourcePathCount = 0u;
        const size_t sourceChangedAbsoluteSourcePathCount = sourceChangedAbsoluteSourcePaths.size();
        const size_t dependencyChangedAbsoluteSourcePathCount = dependencyChangedAbsoluteSourcePaths.size();
        sourceChangedAbsoluteSourcePaths.insert(
            sourceChangedAbsoluteSourcePaths.end(),
            dependencyChangedAbsoluteSourcePaths.begin(),
            dependencyChangedAbsoluteSourcePaths.end());
        std::sort(sourceChangedAbsoluteSourcePaths.begin(), sourceChangedAbsoluteSourcePaths.end());
        sourceChangedAbsoluteSourcePaths.erase(
            std::unique(sourceChangedAbsoluteSourcePaths.begin(), sourceChangedAbsoluteSourcePaths.end()),
            sourceChangedAbsoluteSourcePaths.end());
        if (sourceChangedAbsoluteSourcePaths.empty() && sourceEntriesChanged)
            sourceChangedAbsoluteSourcePaths = ResolveStartupChangedSourceAssetPaths(normalizedProjectRoot, changedPaths);
        analysis.targetedRefreshSourceAssetPaths = sourceChangedAbsoluteSourcePaths.empty()
            ? analysis.currentSourceAssetPaths
            : std::move(sourceChangedAbsoluteSourcePaths);
        std::vector<std::filesystem::path> refreshEditorPaths;
        refreshEditorPaths.reserve(analysis.candidatePreimportAssetPaths.size() + 1u);
        for (const auto& candidateAssetPath : analysis.candidatePreimportAssetPaths)
            refreshEditorPaths.push_back(candidateAssetPath);
        refreshEditorPaths.push_back(kProjectStandardPbrShaderPath);
        auto requiredRefreshSourcePaths = ResolveStartupChangedSourceAssetPaths(normalizedProjectRoot, refreshEditorPaths);
        analysis.targetedRefreshSourceAssetPaths.insert(
            analysis.targetedRefreshSourceAssetPaths.end(),
            requiredRefreshSourcePaths.begin(),
            requiredRefreshSourcePaths.end());
        std::sort(analysis.targetedRefreshSourceAssetPaths.begin(), analysis.targetedRefreshSourceAssetPaths.end());
        analysis.targetedRefreshSourceAssetPaths.erase(
            std::unique(
                analysis.targetedRefreshSourceAssetPaths.begin(),
                analysis.targetedRefreshSourceAssetPaths.end()),
            analysis.targetedRefreshSourceAssetPaths.end());
        resolvedRefreshSourcePathCount = analysis.targetedRefreshSourceAssetPaths.size();
        logValidationStage(
            "Cache validation stage BuildTargetedRefreshPaths",
            analysis.targetedRefreshSourceAssetPaths.size());
        analysis.changedSourcePaths = std::move(changedPaths);
        analysis.startupCacheValidatedArtifactPayloads = !sourceContentChanged;
        analysis.startupCacheValidatedManifestFreshness =
            !sourceContentChanged && !inputHashChanged && !artifactDatabaseStampChanged;
        NLS_LOG_INFO(
            "[StartupAssetPreimport] Targeted startup miss paths: changed=" +
            std::to_string(analysis.changedSourcePaths->size()) +
            " refresh=" + std::to_string(resolvedRefreshSourcePathCount) +
            " candidates=" + std::to_string(analysis.candidatePreimportAssetPaths.size()) +
            " sourceEntriesChanged=" + std::string(sourceEntriesChanged ? "true" : "false") +
            " sourceContentChanged=" + std::string(sourceContentChanged ? "true" : "false") +
            " metadataOnlySources=" + std::to_string(metadataOnlySourceChangeCount) +
            " contentChangedSources=" + std::to_string(contentChangedSourceCount) +
            " inputKeyChangedSources=" + std::to_string(inputHashChangedSourceCount) +
            " dependencyChangedOwners=" + std::to_string(changedDependencyOwnerPaths.size()) +
            " cacheValidatedArtifacts=" +
                std::string(analysis.startupCacheValidatedArtifactPayloads ? "true" : "false") +
            " cacheValidatedManifestFreshness=" +
                std::string(analysis.startupCacheValidatedManifestFreshness ? "true" : "false") +
            " sourceChangedAbs=" + std::to_string(sourceChangedAbsoluteSourcePathCount) +
            " dependencyChangedAbs=" + std::to_string(dependencyChangedAbsoluteSourcePathCount));
        if (!analysis.candidatePreimportAssetPaths.empty())
        {
            std::ostringstream candidates;
            for (size_t index = 0u; index < analysis.candidatePreimportAssetPaths.size(); ++index)
            {
                if (index != 0u)
                    candidates << ", ";
                candidates << analysis.candidatePreimportAssetPaths[index];
            }
            NLS_LOG_INFO("[StartupAssetPreimport] Targeted startup candidate assets: " + candidates.str());
        }
        analysis.profile.missReason = inputHashChanged
            ? "input-hash-mismatch"
            : sourceEntriesChanged || sourceContentChanged
                ? "source-mismatch"
                : "artifact-database-stamp-mismatch";
        return finishAnalysis();
    }

    LogStartupTiming(
        "Cache validation",
        checkBegin,
        index->sources.size() + index->dependencies.size() + index->artifacts.size());
    if (!index->failedSources.empty())
    {
        NLS_LOG_WARNING(
            "[StartupAssetPreimport] " + std::to_string(index->failedSources.size()) +
            " previously failed source(s) remain unimported and unchanged; "
            "they will be retried only after their source or importer changes.");
    }
    analysis.cacheHit = true;
    return finishAnalysis();
}

void LogStartupAssetPreimportProgress(const ImportProgressEvent& event)
{
    NLS_LOG_INFO("[StartupAssetPreimport] " + FormatStartupAssetPreimportProgressLabel(event));
}

void PublishStartupAssetPreimportProgress(
    const StartupAssetPreimportProgressSink& progressSink,
    const ImportPhase phase,
    const double normalizedProgress,
    std::string message,
    std::string sourcePath)
{
    ImportProgressEvent event;
    event.sourcePath = std::move(sourcePath);
    event.targetPlatform = "editor";
    event.phase = phase;
    event.normalizedProgress = normalizedProgress;
    event.message = std::move(message);
    LogStartupAssetPreimportProgress(event);
    if (progressSink)
        progressSink(event);
}

PreparedPrefabCachePreflightSummary PreflightPreparedPrefabCache(
    const std::filesystem::path& projectRoot,
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    const size_t maxPreflightCount,
    const std::chrono::milliseconds maxPreflightDuration,
    const std::vector<std::string>& priorityAssetPaths,
    const StartupAssetPreimportProgressSink& progressSink)
{
    PreparedPrefabCachePreflightSummary summary;
    if (maxPreflightCount == 0u)
        return summary;

    std::error_code error;
    if (!NLS::Core::FilesystemQuery::IsDirectory(projectRoot / "Library" / "PreparedPrefabCache").value)
        return summary;

    auto modelAssets = NLS::Editor::AssetDatabase::FindAssets("type:model-scene", {}, databaseRoots);
    for (auto& assetPath : modelAssets)
        assetPath = NormalizeEditorAssetPath(assetPath);
    modelAssets.erase(
        std::remove_if(
            modelAssets.begin(),
            modelAssets.end(),
            [](const std::string& assetPath)
            {
                return assetPath.rfind("Assets/", 0u) != 0u;
            }),
        modelAssets.end());
    std::unordered_map<std::string, size_t> priorityByAssetPath;
    for (size_t index = 0u; index < priorityAssetPaths.size(); ++index)
    {
        const auto normalizedPath = NormalizeEditorAssetPath(priorityAssetPaths[index]);
        if (!normalizedPath.empty() &&
            normalizedPath.rfind("Assets/", 0u) == 0u)
        {
            priorityByAssetPath.emplace(normalizedPath, index);
        }
    }
    std::sort(
        modelAssets.begin(),
        modelAssets.end(),
        [&priorityByAssetPath](const std::string& lhs, const std::string& rhs)
        {
            const auto lhsPriority = priorityByAssetPath.find(lhs);
            const auto rhsPriority = priorityByAssetPath.find(rhs);
            const bool lhsHasPriority = lhsPriority != priorityByAssetPath.end();
            const bool rhsHasPriority = rhsPriority != priorityByAssetPath.end();
            if (lhsHasPriority != rhsHasPriority)
                return lhsHasPriority;
            if (lhsHasPriority && rhsHasPriority && lhsPriority->second != rhsPriority->second)
                return lhsPriority->second < rhsPriority->second;
            return lhs < rhs;
        });
    modelAssets.erase(std::unique(modelAssets.begin(), modelAssets.end()), modelAssets.end());
    if (modelAssets.empty())
        return summary;

    PublishStartupAssetPreimportProgress(
        progressSink,
        ImportPhase::Queued,
        0.96,
        "Preparing imported prefab cache",
        std::to_string(std::min(maxPreflightCount, modelAssets.size())) + " model assets");

    EditorAssetDragDropBridge bridge(projectRoot / "Assets");
    const auto preflightBegin = std::chrono::steady_clock::now();
    for (const auto& assetPath : modelAssets)
    {
        if (summary.attemptedCount >= maxPreflightCount)
            break;
        if (summary.attemptedCount > 0u &&
            maxPreflightDuration.count() >= 0 &&
            std::chrono::steady_clock::now() - preflightBegin >= maxPreflightDuration)
        {
            break;
        }
        ++summary.attemptedCount;

        const auto guid = NLS::Editor::AssetDatabase::AssetPathToGUID(assetPath, databaseRoots);
        auto assetId = guid.empty()
            ? NLS::Core::AssetId {}
            : NLS::Core::AssetId(NLS::Guid::Parse(guid));
        if (!assetId.IsValid())
            continue;

        UnifiedPrefabLoadRequest request;
        request.source = NormalizePrefabSourceIdentity(
            projectRoot,
            assetPath,
            "prefab:" + std::filesystem::path(assetPath).stem().generic_string(),
            assetId,
            NLS::Core::AssetType::ModelScene);
        request.loadMode = UnifiedPrefabLoadMode::Prewarm;
        request.ownerKind = UnifiedPrefabOwnerKind::AsyncJob;
        request.ownerScopeId = "startup-prepared-prefab-cache";
        request.requiredReadiness = UnifiedPrefabReadiness::PrefabGraphOnly;
        request.allowPending = true;

        if (bridge.TryPreloadExistingPreparedPrefabHotCache(request))
            ++summary.preparedCount;
    }
    return summary;
}

}

std::string FormatStartupAssetPreimportProgressLabel(const ImportProgressEvent& event)
{
    if (event.message.empty())
        return event.sourcePath;
    if (event.sourcePath.empty())
        return event.message;

    auto fileName = std::filesystem::path(event.sourcePath).filename().generic_string();
    if (fileName.empty())
        fileName = event.sourcePath;
    if (fileName == event.sourcePath)
        return event.message + ": " + event.sourcePath;
    return event.message + ": " + fileName + " (" + event.sourcePath + ")";
}

struct StartupAssetPreimportCacheAnalysisTask::State
{
    std::future<StartupAssetPreimportCacheAnalysis> future;
};

StartupAssetPreimportCacheAnalysisTask StartStartupAssetPreimportCacheAnalysis(
    const std::filesystem::path& projectRoot)
{
    StartupAssetPreimportCacheAnalysisTask task;
    task.m_state = std::make_shared<StartupAssetPreimportCacheAnalysisTask::State>();
    const auto stampPath = GetStartupAssetPreimportStampPath(projectRoot);
    task.m_state->future = std::async(
        std::launch::async,
        [projectRoot, stampPath]
        {
            NLS_PROFILE_REGISTER_THREAD("Startup Asset Cache Analysis");
            return AnalyzeStartupAssetPreimportCache(projectRoot, stampPath);
        });
    return task;
}

StartupAssetPreimportResult RunBlockingStartupAssetPreimport(
    const StartupAssetPreimportOptions& options,
    StartupAssetPreimportProgressSink progressSink,
    StartupAssetPreimportCacheAnalysisTask* cacheAnalysisTask)
{
    NLS_PROFILE_NAMED_SCOPE("AssetPreimport::RunBlocking");
    StartupAssetPreimportResult result;
    if (options.projectRoot.empty())
        return result;

    const auto startupStampPath = GetStartupAssetPreimportStampPath(options.projectRoot);
    PublishStartupAssetPreimportProgress(
        progressSink,
        ImportPhase::Queued,
        0.001,
        "Checking startup asset cache",
        "Assets");
    const auto cacheCheckBegin = std::chrono::steady_clock::now();
    StartupAssetPreimportCacheAnalysis cacheAnalysis;
    bool usedOverlappedCacheAnalysis = false;
    if (cacheAnalysisTask != nullptr &&
        cacheAnalysisTask->m_state != nullptr &&
        cacheAnalysisTask->m_state->future.valid())
    {
        try
        {
            cacheAnalysis = cacheAnalysisTask->m_state->future.get();
            usedOverlappedCacheAnalysis = true;
        }
        catch (const std::exception& exception)
        {
            NLS_LOG_WARNING(
                "[StartupAssetPreimport] Overlapped cache analysis failed; retrying synchronously: " +
                std::string(exception.what()));
        }
        catch (...)
        {
            NLS_LOG_WARNING(
                "[StartupAssetPreimport] Overlapped cache analysis failed; retrying synchronously.");
        }
    }
    if (!usedOverlappedCacheAnalysis)
        cacheAnalysis = AnalyzeStartupAssetPreimportCache(options.projectRoot, startupStampPath);
    result.cacheValidationProfile = cacheAnalysis.profile;
    LogStartupCacheValidationProfile(result.cacheValidationProfile);
    if (options.forceReimport)
    {
        cacheAnalysis.cacheHit = false;
        cacheAnalysis.changedSourcePaths = cacheAnalysis.currentSourceAssetPaths;
        cacheAnalysis.targetedRefreshSourceAssetPaths = cacheAnalysis.currentSourceAssetPaths;
        cacheAnalysis.profile.missReason = "forced-prewarm-reimport";
        NLS_LOG_INFO("[StartupAssetPreimport] Forced prewarm reimport enabled; all startup source assets will be replanned.");
    }
    if (cacheAnalysis.cacheHit)
    {
        if (cacheAnalysis.patchLoadedIndexOnCacheHit && cacheAnalysis.loadedIndex.has_value())
        {
            const auto indexPatchBegin = std::chrono::steady_clock::now();
            if (WriteStartupAssetPreimportIndex(startupStampPath, *cacheAnalysis.loadedIndex))
            {
                ++StartupAssetPreimportPatchedIndexWriteCountForTestingStorage();
                LogStartupTiming("Startup asset cache index patch", indexPatchBegin);
            }
            else
            {
                NLS_LOG_WARNING("[StartupAssetPreimport] Failed to patch startup asset preimport cache stamp.");
            }
        }
        LogStartupTiming("Startup asset cache hit", cacheCheckBegin);
        result.succeeded = true;
        result.usedCache = true;
        PublishStartupAssetPreimportProgress(
            progressSink,
            ImportPhase::Finished,
            1.0,
            "Startup asset artifacts are current",
            "Assets");
        return result;
    }
    LogStartupTiming("Startup asset cache miss analysis", cacheCheckBegin);

    const auto databaseRoots = MakeProjectEditorAssetRoots(options.projectRoot);
    NLS::Editor::AssetDatabase::SetResidentPrefabPreviewRegistry(options.residentPrefabPreviewRegistry, databaseRoots);
    ImportProgressTracker tracker;
    std::unordered_map<std::string, ImportJobTerminalStatus> terminalStatusBySource;
    std::mutex terminalStatusMutex;
    tracker.Subscribe([progressSink, &terminalStatusBySource, &terminalStatusMutex](const ImportProgressEvent& event)
    {
        if (event.terminalStatus != ImportJobTerminalStatus::None && !event.sourcePath.empty())
        {
            std::lock_guard lock(terminalStatusMutex);
            terminalStatusBySource.insert_or_assign(
                NormalizeEditorAssetPath(event.sourcePath),
                event.terminalStatus);
        }
        LogStartupAssetPreimportProgress(event);
        if (progressSink)
            progressSink(event);
    });
    if (options.cancelFlag)
    {
        tracker.Subscribe([cancelFlag = options.cancelFlag, &tracker](const ImportProgressEvent& event)
        {
            if (cancelFlag->load(std::memory_order_relaxed) && event.jobId.IsValid())
            {
                if (const auto token = tracker.GetCancellationToken(event.jobId); token.has_value())
                    token->get().Cancel();
            }
        });
    }

    AssetPreimportScheduler scheduler;
    PublishStartupAssetPreimportProgress(
        progressSink,
        ImportPhase::Queued,
        0.01,
        "Scanning project assets",
        "Assets");
    const auto refreshBegin = std::chrono::steady_clock::now();
    const auto& targetedRefreshSourcePaths = cacheAnalysis.targetedRefreshSourceAssetPaths.empty()
        ? cacheAnalysis.currentSourceAssetPaths
        : cacheAnalysis.targetedRefreshSourceAssetPaths;
    // The analysis already enumerated the current sources; registering
    // exactly those paths avoids a second full source scan here.
    const bool canUseTargetedRefresh =
        !targetedRefreshSourcePaths.empty();
    bool refreshSucceeded = canUseTargetedRefresh ? NLS::Editor::AssetDatabase::RefreshKnownSourceAssets(targetedRefreshSourcePaths, databaseRoots) : NLS::Editor::AssetDatabase::Refresh(databaseRoots);
    if (!refreshSucceeded && canUseTargetedRefresh)
        refreshSucceeded = NLS::Editor::AssetDatabase::Refresh(databaseRoots);
    if (!refreshSucceeded)
    {
        result.diagnostics = NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots);
        result.hadRunningJobsAfterCompletion = tracker.HasRunningJobs();
        return result;
    }
    LogStartupTiming(
        canUseTargetedRefresh
            ? "Startup asset targeted database refresh"
            : "Startup asset database refresh",
        refreshBegin);

    if (NLS::Editor::AssetDatabase::AssetPathToGUID(kProjectStandardPbrShaderPath, databaseRoots).empty())
    {
        NLS::Core::AssetDiagnostic diagnostic;
        diagnostic.severity = NLS::Core::AssetDiagnosticSeverity::Error;
        diagnostic.code = "startup-standard-pbr-source-missing";
        diagnostic.path = kProjectStandardPbrShaderPath;
        diagnostic.message =
            "Startup asset preimport could not find the built-in StandardPBR ShaderLab source in the mounted engine shader root.";
        result.diagnostics.push_back(std::move(diagnostic));
        result.hadRunningJobsAfterCompletion = tracker.HasRunningJobs();
        return result;
    }

    bool standardPbrDependencyReady = NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(kProjectStandardPbrShaderPath, false, databaseRoots);
    if (!standardPbrDependencyReady)
    {
        PublishStartupAssetPreimportProgress(
            progressSink,
            ImportPhase::Queued,
            0.025,
            "Importing built-in shader dependency",
            kProjectStandardPbrShaderPath);
        const auto beforeInternalImportCount = NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots);
        if (!NLS::Editor::AssetDatabase::ImportAssetFromCurrentDatabase(
                kProjectStandardPbrShaderPath,
                tracker,
                1u,
                databaseRoots))
        {
            NLS_LOG_WARNING(
                "[StartupAssetPreimport] Built-in StandardPBR ShaderLab artifact import failed; "
                "model material imports will keep referencing the ShaderLab source and shader variants can be rebuilt later.");
        }
        else
        {
            result.importedShaderDependencyCount = NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots) - beforeInternalImportCount;
            standardPbrDependencyReady = true;
        }
    }

    constexpr auto spriteShaderPath = "Assets/Engine/Shaders/ShaderLab/SpriteUnlit.shader";
    if (!NLS::Editor::AssetDatabase::AssetPathToGUID(spriteShaderPath, databaseRoots).empty() && !NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(spriteShaderPath, false, databaseRoots))
    {
        const auto beforeImportCount = NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots);
        if (!NLS::Editor::AssetDatabase::ImportAssetFromCurrentDatabase(spriteShaderPath, tracker, 1u, databaseRoots))
            NLS_LOG_WARNING("[StartupAssetPreimport] Built-in SpriteUnlit shader import failed; Sprite rendering will report the missing artifact.");
        result.importedShaderDependencyCount += NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots) - beforeImportCount;
    }

    PublishStartupAssetPreimportProgress(
        progressSink,
        ImportPhase::Queued,
        0.03,
        "Planning startup asset imports",
        "Assets");
    const auto planBegin = std::chrono::steady_clock::now();
    AssetPreimportRequest planRequest;
    planRequest.reason = AssetPreimportReason::EditorStartup;
    planRequest.forceRebuildAll = options.forceReimport;
    if (cacheAnalysis.changedSourcePaths.has_value() && !cacheAnalysis.changedSourcePaths->empty())
    {
        planRequest.changedPaths = *cacheAnalysis.changedSourcePaths;
        planRequest.candidateAssetPaths = cacheAnalysis.candidatePreimportAssetPaths;
        planRequest.startupCacheValidatedArtifactPayloads = cacheAnalysis.startupCacheValidatedArtifactPayloads;
        planRequest.startupCacheValidatedManifestFreshness =
            cacheAnalysis.startupCacheValidatedManifestFreshness;
    }
    else if (!cacheAnalysis.candidatePreimportAssetPaths.empty())
    {
        // Stamp-mismatch revalidation: candidates were already enumerated by
        // the analysis, so planning reuses them instead of rescanning.
        planRequest.candidateAssetPaths = cacheAnalysis.candidatePreimportAssetPaths;
        planRequest.startupCacheValidatedArtifactPayloads = cacheAnalysis.startupCacheValidatedArtifactPayloads;
        planRequest.startupCacheValidatedManifestFreshness =
            cacheAnalysis.startupCacheValidatedManifestFreshness;
    }
    const auto plan = scheduler.BuildPlan(databaseRoots, planRequest);
    result.plannedAssetCount = plan.assetPaths.size();
    LogStartupTiming("Startup asset import planning", planBegin, result.plannedAssetCount);
    PublishStartupAssetPreimportProgress(
        progressSink,
        ImportPhase::Queued,
        plan.assetPaths.empty() ? 1.0 : 0.04,
        plan.assetPaths.empty()
            ? "Startup asset artifacts are current"
            : "Importing startup assets",
        plan.assetPaths.empty()
            ? "Assets"
            : std::to_string(plan.assetPaths.size()) + " assets");

    if (options.cancelFlag && options.cancelFlag->load(std::memory_order_relaxed))
    {
        result.succeeded = false;
        return result;
    }

    const auto completedBeforePlan = NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots);
    const auto importBegin = std::chrono::steady_clock::now();
    result.succeeded = scheduler.RunAlreadyPlanned(
        databaseRoots,
        tracker,
        planRequest,
        plan);
    const auto completedAfterPlan = NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots);
    result.importedAssetCount = completedAfterPlan >= completedBeforePlan ? completedAfterPlan - completedBeforePlan : 0u;
    LogStartupTiming("Startup asset import execution", importBegin, result.importedAssetCount);
    std::unordered_set<std::string> failedSourcePaths;
    bool hasCancelledImport = false;
    {
        std::lock_guard lock(terminalStatusMutex);
        for (const auto& [sourcePath, terminalStatus] : terminalStatusBySource)
        {
            if (terminalStatus == ImportJobTerminalStatus::Failed)
                failedSourcePaths.insert(sourcePath);
            else if (terminalStatus == ImportJobTerminalStatus::Cancelled)
                hasCancelledImport = true;
        }
    }
    // The index is keyed per asset, so a background publisher rewriting the
    // ArtifactDB after this point no longer invalidates it: artifact entries
    // and input keys are rechecked per file on the next launch.
    if (result.succeeded)
    {
        if (options.enablePreparedPrefabCachePreflight)
        {
            const auto preflightBegin = std::chrono::steady_clock::now();
            const auto preflight = PreflightPreparedPrefabCache(
                options.projectRoot,
                databaseRoots,
                options.maxPreparedPrefabCachePreflightCount,
                options.maxPreparedPrefabCachePreflightDuration,
                options.priorityPreparedPrefabAssetPaths,
                progressSink);
            result.preparedPrefabCachePreflightAttemptCount = preflight.attemptedCount;
            result.preparedPrefabCachePreflightCount = preflight.preparedCount;
            LogStartupTiming(
                "Prepared prefab cache preflight",
                preflightBegin,
                result.preparedPrefabCachePreflightAttemptCount);
        }

        const auto indexBuildBegin = std::chrono::steady_clock::now();
        // Internal shader imports can change ArtifactDB and its payload set
        // after cache analysis; the previous index cannot be patched safely.
        const bool patchedStartupIndex =
            standardPbrDependencyReady &&
            result.importedShaderDependencyCount == 0u &&
            result.plannedAssetCount == 0u &&
            result.importedAssetCount == 0u &&
            TryPatchStartupAssetPreimportIndexForEmptyPlan(options.projectRoot, startupStampPath, cacheAnalysis);
        if (patchedStartupIndex)
        {
            LogStartupTiming("Startup asset cache index patch", indexBuildBegin);
        }
        else
        {
            ++StartupAssetPreimportFullIndexRebuildCountForTestingStorage();
            std::optional<StartupAssetPreimportIndex> startupIndex;
            std::unordered_set<std::string> repaired;
            for (;;)
            {
                std::vector<std::string> staleOwners;
                startupIndex = BuildStartupAssetPreimportIndex(
                    options.projectRoot,
                    databaseRoots,
                    cacheAnalysis.loadedIndex ? &*cacheAnalysis.loadedIndex : nullptr,
                    nullptr,
                    &staleOwners);
                if (staleOwners.empty())
                    break;

                std::erase_if(staleOwners, [&](const auto& path)
                              { return repaired.contains(path); });
                if (staleOwners.empty() || (options.cancelFlag && options.cancelFlag->load(std::memory_order_relaxed)))
                {
                    result.succeeded = false;
                    break;
                }
                const std::vector<std::filesystem::path> changed(staleOwners.begin(), staleOwners.end());
                const auto refresh = ResolveStartupChangedSourceAssetPaths(options.projectRoot, changed);
                if (refresh.empty() || !AssetDatabase::RefreshKnownSourceAssets(refresh, databaseRoots))
                {
                    result.succeeded = false;
                    break;
                }

                AssetPreimportRequest followup;
                followup.reason = AssetPreimportReason::EditorStartup;
                followup.candidateAssetPaths = std::move(staleOwners);
                const auto owners = scheduler.BuildPlan(databaseRoots, followup);
                if (owners.assetPaths.empty())
                    break;
                repaired.insert(owners.assetPaths.begin(), owners.assetPaths.end());
                result.plannedAssetCount += owners.assetPaths.size();
                const auto before = AssetDatabase::GetCompletedImportCount(databaseRoots);
                result.succeeded = scheduler.RunAlreadyPlanned(databaseRoots, tracker, followup, owners);
                result.importedAssetCount += AssetDatabase::GetCompletedImportCount(databaseRoots) - before;
                if (!result.succeeded)
                    break;
            }
            LogStartupTiming("Startup asset cache index rebuild", indexBuildBegin);
            if (standardPbrDependencyReady &&
                startupIndex.has_value() &&
                !WriteStartupAssetPreimportIndex(startupStampPath, *startupIndex))
            {
                NLS_LOG_WARNING("[StartupAssetPreimport] Failed to write startup asset preimport cache stamp.");
            }
        }
    }
    else if (standardPbrDependencyReady &&
        !failedSourcePaths.empty() &&
        !hasCancelledImport &&
        !tracker.HasRunningJobs())
    {
        const auto indexBuildBegin = std::chrono::steady_clock::now();
        ++StartupAssetPreimportFullIndexRebuildCountForTestingStorage();
        auto startupIndex = BuildStartupAssetPreimportIndex(
            options.projectRoot,
            databaseRoots,
            cacheAnalysis.loadedIndex ? &*cacheAnalysis.loadedIndex : nullptr,
            &failedSourcePaths);
        LogStartupTiming("Startup asset partial cache index rebuild", indexBuildBegin);
        if (!startupIndex || !WriteStartupAssetPreimportIndex(startupStampPath, *startupIndex))
        {
            NLS_LOG_WARNING(
                "[StartupAssetPreimport] Could not persist the successful portion of the startup cache; "
                "the next launch may repeat completed imports.");
        }
        else
        {
            NLS_LOG_INFO(
                "[StartupAssetPreimport] Cached successful assets; failed sources will be retried next launch: " +
                std::to_string(failedSourcePaths.size()));
        }
    }
    result.hadRunningJobsAfterCompletion = tracker.HasRunningJobs();
    result.diagnostics = NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots);
    return result;
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void ResetStartupAssetPreimportIndexLoadCountForTesting()
{
    StartupAssetPreimportIndexLoadCountForTestingStorage() = 0u;
}

size_t GetStartupAssetPreimportIndexLoadCountForTesting()
{
    return StartupAssetPreimportIndexLoadCountForTestingStorage();
}

void ResetStartupAssetPreimportSourceEnumerationCountForTesting()
{
    StartupAssetPreimportSourceEnumerationCountForTestingStorage() = 0u;
}

size_t GetStartupAssetPreimportSourceEnumerationCountForTesting()
{
    return StartupAssetPreimportSourceEnumerationCountForTestingStorage();
}

void ResetStartupAssetPreimportContentHashReadCountForTesting()
{
    StartupAssetPreimportContentHashReadCountForTestingStorage().store(0u);
}

size_t GetStartupAssetPreimportContentHashReadCountForTesting()
{
    return StartupAssetPreimportContentHashReadCountForTestingStorage().load();
}

void ResetStartupAssetPreimportFileMetadataQueryCountForTesting()
{
    StartupAssetPreimportFileMetadataQueryCountForTestingStorage().store(0u);
}

size_t GetStartupAssetPreimportFileMetadataQueryCountForTesting()
{
    return StartupAssetPreimportFileMetadataQueryCountForTestingStorage().load();
}

void ResetStartupAssetPreimportFastFileMetadataQueryCountForTesting()
{
    StartupAssetPreimportFastFileMetadataQueryCountForTestingStorage() = 0u;
}

size_t GetStartupAssetPreimportFastFileMetadataQueryCountForTesting()
{
    return StartupAssetPreimportFastFileMetadataQueryCountForTestingStorage();
}

void ResetStartupAssetPreimportShardWriteCountForTesting()
{
    StartupAssetPreimportShardWriteCountForTestingStorage() = 0u;
}

size_t GetStartupAssetPreimportShardWriteCountForTesting()
{
    return StartupAssetPreimportShardWriteCountForTestingStorage();
}

void ResetStartupAssetPreimportFullIndexRebuildCountForTesting()
{
    StartupAssetPreimportFullIndexRebuildCountForTestingStorage() = 0u;
}

size_t GetStartupAssetPreimportFullIndexRebuildCountForTesting()
{
    return StartupAssetPreimportFullIndexRebuildCountForTestingStorage();
}

void ResetStartupAssetPreimportPatchedIndexWriteCountForTesting()
{
    StartupAssetPreimportPatchedIndexWriteCountForTestingStorage() = 0u;
}

size_t GetStartupAssetPreimportPatchedIndexWriteCountForTesting()
{
    return StartupAssetPreimportPatchedIndexWriteCountForTestingStorage();
}

void ResetStartupAssetPreimportImporterFingerprintComputeCountForTesting()
{
    StartupAssetPreimportImporterFingerprintComputeCountForTestingStorage() = 0u;
}

size_t GetStartupAssetPreimportImporterFingerprintComputeCountForTesting()
{
    return StartupAssetPreimportImporterFingerprintComputeCountForTestingStorage();
}

bool RewriteStartupAssetPreimportIndexForTesting(const std::filesystem::path& projectRoot)
{
    const auto databaseRoots = MakeProjectEditorAssetRoots(projectRoot);
    if (!NLS::Editor::AssetDatabase::Refresh(databaseRoots))
        return false;

    const auto startupIndex = BuildStartupAssetPreimportIndex(projectRoot, databaseRoots);
    if (!startupIndex.has_value())
        return false;
    return WriteStartupAssetPreimportIndex(GetStartupAssetPreimportStampPath(projectRoot), *startupIndex);
}

bool RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(const std::filesystem::path& projectRoot)
{
    const auto databaseRoots = MakeProjectEditorAssetRoots(projectRoot);
    if (!NLS::Editor::AssetDatabase::Refresh(databaseRoots))
        return false;

    const auto startupIndex = BuildStartupAssetPreimportIndex(projectRoot, databaseRoots);
    if (!startupIndex.has_value())
        return false;
    return WriteLegacyStartupAssetPreimportIndex(GetStartupAssetPreimportStampPath(projectRoot), *startupIndex);
}

bool IsStartupAssetPreimportIndexBinaryForTesting(const std::filesystem::path& stampPath)
{
    std::ifstream input(stampPath, std::ios::binary);
    if (!input)
        return false;

    std::array<uint8_t, kStartupAssetPreimportBinaryMagic.size()> prefix {};
    input.read(reinterpret_cast<char*>(prefix.data()), static_cast<std::streamsize>(prefix.size()));
    return input.gcount() == static_cast<std::streamsize>(prefix.size()) &&
        std::equal(prefix.begin(), prefix.end(), kStartupAssetPreimportBinaryMagic.begin());
}
#endif
}
