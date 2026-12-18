#include "Assets/AssetThumbnailCache.h"
#include "Assets/AssetThumbnailPack.h"
#include "Containers/Map.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"

#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/ArtifactDatabasePatch.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetMeta.h"
#include "Assets/EditorAssetPath.h"
#include "Image.h"

#include <Json/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <fstream>
#include <iomanip>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace NLS::Editor
{
bool CommitAssetThumbnailPresentationLocked(
    const AssetThumbnailRequest& request,
    const AssetThumbnailCacheEntry& canonicalEntry,
    uint64_t requestRevision);

namespace
{
constexpr uint64_t kFnvOffset = 14695981039346656037ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;

constexpr size_t kCacheWriteMutexStripeCount = 64u;

#if defined(NLS_ENABLE_TEST_HOOKS)
std::atomic<size_t> g_canonicalPathAttemptCountForTesting {0u};
std::atomic<size_t> g_containmentStampAttemptCountForTesting {0u};
std::atomic<size_t> g_metadataFileLoadCountForTesting {0u};
std::atomic<size_t> g_cacheEvaluationCountForTesting {0u};
#endif

using CanonicalPathCache = std::unordered_map<std::string, std::optional<std::filesystem::path>>;

std::filesystem::path NormalizePath(const std::filesystem::path& path);
std::filesystem::path CacheRoot(const std::filesystem::path& projectRoot);
std::filesystem::path CacheRoot(const AssetThumbnailRequest& request);
bool MetadataFreshnessInputsAreCurrent(
    const AssetThumbnailRequest& request,
    const nlohmann::json& metadata,
    std::string* diagnostic = nullptr);
bool IsPathInside(
    const std::filesystem::path& candidate,
    const std::filesystem::path& root);
bool IsPhysicallyInside(
    const std::filesystem::path& candidate,
    const std::filesystem::path& root);
bool IsCacheCandidateContained(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& candidate);
bool IsCacheCandidateContained(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const std::filesystem::path& candidate);
bool AreCacheEntryPathsContained(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& entryCacheRoot,
    const AssetThumbnailCacheEntry& entry);
bool AreCacheEntryPathsContainedCachedForRead(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const AssetThumbnailCacheEntry& entry,
    const std::string& telemetryPath);
bool HasValidPngCacheHeader(
    const std::filesystem::path& imagePath,
    uint32_t requestedSize);
bool CachedImageMetadataHasIdentity(const nlohmann::json& metadata);
bool WriteAssetThumbnailCacheFileForEntry(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const AssetThumbnailCacheEntry& entry,
    const std::filesystem::path& path,
    const std::vector<uint8_t>& bytes,
    bool acquireWriteLock,
    bool acquireMaintenanceLock);
void InvalidatePackCacheEntry(const std::filesystem::path& path);

struct FilesystemContainmentStamp
{
    std::filesystem::file_type type = std::filesystem::file_type::none;
};

struct CacheEntryContainmentCacheEntry
{
    std::array<FilesystemContainmentStamp, 6u> stamps {};
    bool contained = false;
};

struct CacheRootContainmentCacheEntry
{
    FilesystemContainmentStamp projectRootStamp;
    FilesystemContainmentStamp cacheRootStamp;
    bool contained = false;
};

bool operator==(
    const FilesystemContainmentStamp& lhs,
    const FilesystemContainmentStamp& rhs)
{
    return lhs.type == rhs.type;
}

bool operator==(
    const CacheEntryContainmentCacheEntry& lhs,
    const CacheEntryContainmentCacheEntry& rhs)
{
    return lhs.stamps == rhs.stamps &&
        lhs.contained == rhs.contained;
}

std::mutex& MetadataCacheMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::mutex& CacheEntryContainmentCacheMutex()
{
    static std::mutex mutex;
    return mutex;
}

// Cache writers may overlap each other, but cache deletion/pruning must not
// observe the half-written interval between the image and its canonical
// metadata/presentation commit.
std::shared_mutex& CacheMaintenanceMutex()
{
    static std::shared_mutex mutex;
    return mutex;
}

NLS::Map<std::string, CacheEntryContainmentCacheEntry, NLS::Base::AllocationCategory::Engine>& CacheEntryContainmentCache()
{
    static NLS::Map<std::string, CacheEntryContainmentCacheEntry, NLS::Base::AllocationCategory::Engine> cache;
    return cache;
}

std::mutex& CacheRootContainmentCacheMutex()
{
    static std::mutex mutex;
    return mutex;
}

NLS::Map<std::string, CacheRootContainmentCacheEntry, NLS::Base::AllocationCategory::Engine>& CacheRootContainmentCache()
{
    static NLS::Map<std::string, CacheRootContainmentCacheEntry, NLS::Base::AllocationCategory::Engine> cache;
    return cache;
}

std::string MetadataCacheKey(const std::filesystem::path& path)
{
    return path.lexically_normal().generic_string();
}

FilesystemContainmentStamp BuildFilesystemContainmentStamp(const std::filesystem::path& path)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    g_containmentStampAttemptCountForTesting.fetch_add(1u, std::memory_order_relaxed);
#endif
    FilesystemContainmentStamp stamp;
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND ||
            error == ERROR_PATH_NOT_FOUND ||
            error == ERROR_NOT_READY)
        {
            stamp.type = std::filesystem::file_type::not_found;
        }
        return stamp;
    }

    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
        stamp.type = std::filesystem::file_type::symlink;
    else if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u)
        stamp.type = std::filesystem::file_type::directory;
    else
        stamp.type = std::filesystem::file_type::regular;
    return stamp;
#else
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error)
    {
        std::error_code existsError;
        // "Definitely absent", not "absent or unanswerable": a query that FAILED must not be reported as
        // not_found, which is the difference the old `&& !existsError` drew.
        const auto existsStatus = NLS::Core::FilesystemQuery::Exists(path);
        if (!existsStatus.value &&
            (existsStatus.Ok() || existsStatus.error == NLS::Core::kFileSystemErrorNotFound))
            stamp.type = std::filesystem::file_type::not_found;
        return stamp;
    }

    stamp.type = status.type();
    return stamp;
#endif
}

bool CacheEntryContainmentStampIsCacheable(const FilesystemContainmentStamp& stamp)
{
    return stamp.type == std::filesystem::file_type::directory ||
        stamp.type == std::filesystem::file_type::regular ||
        stamp.type == std::filesystem::file_type::not_found;
}

std::optional<CacheEntryContainmentCacheEntry> BuildCacheEntryContainmentCacheEntry(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const AssetThumbnailCacheEntry& entry,
    const bool contained)
{
    const auto normalizedProjectRoot = NormalizePath(projectRoot);
    const auto imageParent = entry.imagePath.parent_path();
    const auto metadataParent = entry.metadataPath.parent_path();
    const auto projectRootStamp = BuildFilesystemContainmentStamp(normalizedProjectRoot);
    const auto cacheRootStamp = BuildFilesystemContainmentStamp(cacheRoot);
    const auto imageParentStamp = BuildFilesystemContainmentStamp(imageParent);
    const auto imageStamp = BuildFilesystemContainmentStamp(entry.imagePath);
    const auto metadataParentStamp = imageParent == metadataParent
        ? imageParentStamp
        : BuildFilesystemContainmentStamp(metadataParent);
    const auto metadataStamp = BuildFilesystemContainmentStamp(entry.metadataPath);

    CacheEntryContainmentCacheEntry cacheEntry;
    cacheEntry.stamps = {
        projectRootStamp,
        cacheRootStamp,
        imageParentStamp,
        imageStamp,
        metadataParentStamp,
        metadataStamp
    };
    cacheEntry.contained = contained;

    if (!std::all_of(
            cacheEntry.stamps.begin(),
            cacheEntry.stamps.end(),
            CacheEntryContainmentStampIsCacheable))
    {
        return std::nullopt;
    }
    return cacheEntry;
}

std::string CacheEntryContainmentCacheKey(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const AssetThumbnailCacheEntry& entry)
{
    // A pack's virtual image selectors all address the same file. Each read
    // still checks the selector's own filesystem stamp and the pack's parents.
    return MetadataCacheKey(projectRoot) + "|" + MetadataCacheKey(cacheRoot) + "|" + MetadataCacheKey(entry.metadataPath);
}

std::string CacheRootContainmentCacheKey(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot)
{
    return MetadataCacheKey(projectRoot) + "|" + MetadataCacheKey(cacheRoot);
}

std::array<std::mutex, kCacheWriteMutexStripeCount>& CacheWriteMutexStripes()
{
    static std::array<std::mutex, kCacheWriteMutexStripeCount> mutexes;
    return mutexes;
}

std::mutex& CacheWriteMutexForKey(const std::string& cacheKey)
{
    return CacheWriteMutexStripes()[std::hash<std::string> {}(cacheKey) % kCacheWriteMutexStripeCount];
}

std::string ThumbnailTelemetryPathForRequest(const AssetThumbnailRequest& request)
{
    return request.sourceAssetPath + "|" + request.subAssetKey;
}

void RecordThumbnailCacheEvaluationTelemetry(
    const NLS::Core::ArtifactLoadTelemetryStage stage,
    const std::chrono::steady_clock::time_point begin,
    const AssetThumbnailRequest& request,
    const size_t byteCount = 0u)
{
    NLS::Core::RecordArtifactLoadTelemetry({
        stage,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - begin),
        byteCount,
        ThumbnailTelemetryPathForRequest(request)
    });
}

void RecordThumbnailCacheTelemetry(
    const NLS::Core::ArtifactLoadTelemetryStage stage,
    const std::chrono::steady_clock::time_point begin,
    const std::string& path,
    const size_t byteCount = 0u)
{
    NLS::Core::RecordArtifactLoadTelemetry({
        stage,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - begin),
        byteCount,
        path
    });
}


#ifdef _WIN32
std::wstring ToLongWindowsPath(const std::filesystem::path& path)
{
    std::wstring text = path.wstring();
    if (text.size() > 240u && text.rfind(L"\\\\?\\", 0u) != 0u)
    {
        text.insert(0, L"\\\\?\\");
        std::replace(text.begin(), text.end(), L'/', L'\\');
    }
    return text;
}
#endif

bool WriteNewFileExclusive(
    const std::filesystem::path& path,
    const std::vector<uint8_t>& bytes)
{
#ifdef _WIN32
    const auto longPath = ToLongWindowsPath(path);
    HANDLE file = CreateFileW(
        longPath.c_str(),
        GENERIC_WRITE,
        0u,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED,
        nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    bool success = true;
    size_t offset = 0u;
    while (offset < bytes.size())
    {
        const auto remaining = bytes.size() - offset;
        const auto chunkSize = static_cast<DWORD>(
            std::min<size_t>(remaining, static_cast<size_t>(std::numeric_limits<DWORD>::max())));
        DWORD written = 0u;
        if (!WriteFile(file, bytes.data() + offset, chunkSize, &written, nullptr) ||
            written != chunkSize)
        {
            success = false;
            break;
        }
        offset += static_cast<size_t>(written);
    }

    if (!CloseHandle(file))
        success = false;
    if (!success)
        DeleteFileW(longPath.c_str());
    return success;
#else
    int flags = O_WRONLY | O_CREAT | O_EXCL;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int file = open(path.c_str(), flags, 0600);
    if (file < 0)
        return false;

    bool success = true;
    size_t offset = 0u;
    while (offset < bytes.size())
    {
        const auto remaining = bytes.size() - offset;
        const ssize_t written = write(file, bytes.data() + offset, remaining);
        if (written < 0)
        {
            if (errno == EINTR)
                continue;
            success = false;
            break;
        }
        if (written == 0)
        {
            success = false;
            break;
        }
        offset += static_cast<size_t>(written);
    }

    if (close(file) != 0)
        success = false;
    if (!success)
        unlink(path.c_str());
    return success;
#endif
}

bool ReplaceFileWithTemp(
    const std::filesystem::path& tempPath,
    const std::filesystem::path& targetPath)
{
#ifdef _WIN32
    return MoveFileExW(
        ToLongWindowsPath(tempPath).c_str(),
        ToLongWindowsPath(targetPath).c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code error;
    std::filesystem::rename(tempPath, targetPath, error);
    return !error;
#endif
}

std::filesystem::path NormalizePath(const std::filesystem::path& path)
{
    return path.lexically_normal();
}

void HashBytes(uint64_t& hash, const std::string& value)
{
    for (const auto byte : value)
    {
        hash ^= static_cast<unsigned char>(byte);
        hash *= kFnvPrime;
    }
    hash ^= 0xffu;
    hash *= kFnvPrime;
}

std::string HashParts(const std::vector<std::string>& parts)
{
    uint64_t hash = kFnvOffset;
    for (const auto& part : parts)
        HashBytes(hash, part);

    constexpr char kHexDigits[] = "0123456789abcdef";
    std::string result(16u, '0');
    for (size_t index = 0u; index < result.size(); ++index)
    {
        const auto shift = static_cast<unsigned>((result.size() - index - 1u) * 4u);
        result[index] = kHexDigits[(hash >> shift) & 0xfu];
    }
    return result;
}

struct AssetThumbnailKindDescriptor
{
    AssetThumbnailKind kind = AssetThumbnailKind::GenericPreview;
    const char* label = "";
};

struct AssetThumbnailCacheStatusDescriptor
{
    AssetThumbnailCacheStatus status = AssetThumbnailCacheStatus::Missing;
    const char* token = "";
};

constexpr std::array<AssetThumbnailKindDescriptor, kAssetThumbnailKindCount> kAssetThumbnailKindDescriptors {{
    { AssetThumbnailKind::Icon, "icon" },
    { AssetThumbnailKind::Texture, "texture" },
    { AssetThumbnailKind::MaterialSphere, "material-sphere" },
    { AssetThumbnailKind::ModelPreview, "model-preview" },
    { AssetThumbnailKind::PrefabPreview, "prefab-preview" },
    { AssetThumbnailKind::GenericPreview, "generic-preview" },
    { AssetThumbnailKind::AudioWaveform, "audio-waveform" }
}};

constexpr std::array<AssetThumbnailCacheStatusDescriptor, kAssetThumbnailCacheStatusCount> kAssetThumbnailCacheStatusDescriptors {{
    { AssetThumbnailCacheStatus::Fresh, "fresh" },
    { AssetThumbnailCacheStatus::Stale, "stale" },
    { AssetThumbnailCacheStatus::Missing, "missing" },
    { AssetThumbnailCacheStatus::Failed, "failed" }
}};

constexpr bool AssetThumbnailKindDescriptorsAreExhaustive()
{
    if (kAssetThumbnailKindDescriptors.size() != kAssetThumbnailKindCount)
        return false;

    std::array<bool, kAssetThumbnailKindCount> seen {};
    for (const auto& descriptor : kAssetThumbnailKindDescriptors)
    {
        const auto index = static_cast<size_t>(descriptor.kind);
        if (index >= kAssetThumbnailKindCount || seen[index])
            return false;
        seen[index] = true;
    }

    for (const bool covered : seen)
    {
        if (!covered)
            return false;
    }
    return true;
}

static_assert(AssetThumbnailKindDescriptorsAreExhaustive());

constexpr bool AssetThumbnailCacheStatusDescriptorsAreExhaustive()
{
    if (kAssetThumbnailCacheStatusDescriptors.size() != kAssetThumbnailCacheStatusCount)
        return false;

    std::array<bool, kAssetThumbnailCacheStatusCount> seen {};
    for (const auto& descriptor : kAssetThumbnailCacheStatusDescriptors)
    {
        const auto index = static_cast<size_t>(descriptor.status);
        if (index >= kAssetThumbnailCacheStatusCount || seen[index] || descriptor.token == nullptr || descriptor.token[0] == '\0')
            return false;
        seen[index] = true;
    }

    for (const bool covered : seen)
    {
        if (!covered)
            return false;
    }
    return true;
}

static_assert(AssetThumbnailCacheStatusDescriptorsAreExhaustive());

std::string KindToString(const AssetThumbnailKind kind)
{
    const auto index = static_cast<size_t>(kind);
    if (index >= kAssetThumbnailKindCount)
        return "invalid";

    for (const auto& descriptor : kAssetThumbnailKindDescriptors)
    {
        if (descriptor.kind == kind)
            return descriptor.label;
    }
    return "invalid";
}

std::vector<AssetThumbnailFreshnessInput> SortedFreshnessInputs(
    std::vector<AssetThumbnailFreshnessInput> inputs)
{
    std::sort(
        inputs.begin(),
        inputs.end(),
        [](const AssetThumbnailFreshnessInput& left, const AssetThumbnailFreshnessInput& right)
        {
            if (left.name != right.name)
                return left.name < right.name;
            return left.stamp < right.stamp;
        });
    return inputs;
}

std::string ArtifactRecordStamp(const std::string& artifactPath)
{
    const auto portable = NLS::Core::TryMakePortableContentArtifactPath(artifactPath);
    return portable.empty() ? NormalizeEditorAssetPath(artifactPath) : NormalizeEditorAssetPath(portable);
}

std::vector<std::string> BuildAssetThumbnailCommonKeyParts(const AssetThumbnailRequest& request)
{
    std::vector<std::string> parts;
    parts.reserve(11u);
    parts = {
        request.assetId.ToString(),
        NormalizeEditorAssetPath(request.sourceAssetPath),
        request.subAssetKey,
        ArtifactRecordStamp(request.artifactPath),
        KindToString(request.kind),
        std::to_string(request.requestedSize),
        request.previewRendererVersion,
        request.settingsFingerprint,
        request.dependencyStamp,
        request.colorSpaceMode,
        request.hdrMode};
    return parts;
}

bool IsCanonicalSourceTexturePresentationRequest(const AssetThumbnailRequest& request)
{
    if (request.kind != AssetThumbnailKind::Texture ||
        request.sourceAssetPath.empty())
    {
        return false;
    }

    // Keep the identity stable for requests assembled before the builder has
    // attached its scheduling metadata. This covers the short window in
    // which the source row has no manifest sub-asset key while the imported
    // row already carries the conventional primary texture:main alias.
    return request.directSourceTexture ||
        request.subAssetKey.empty() ||
        request.subAssetKey == "texture:main";
}

std::string PresentationSubAssetKey(const AssetThumbnailRequest& request)
{
    if (!IsCanonicalSourceTexturePresentationRequest(request))
        return request.subAssetKey;

    // Directly readable texture assets have one canonical browser image. The
    // imported record may call that image texture:main (or another importer
    // alias), but the alias is not visual identity and is unavailable while a
    // manifest lookup is deferred.
    return "source-texture:" + NormalizeEditorAssetPath(request.sourceAssetPath);
}

std::vector<std::string> BuildAssetThumbnailPresentationKeyParts(
    const AssetThumbnailRequest& request)
{
    return {
        "nullus-thumbnail-presentation-v2",
        NormalizePath(request.projectRoot).generic_string(),
        request.assetId.ToString(),
        PresentationSubAssetKey(request),
        KindToString(request.kind),
        std::to_string(request.requestedSize),
        request.colorSpaceMode,
        request.hdrMode,
        request.previewRendererVersion,
        request.settingsFingerprint
    };
}

std::string BuildAssetThumbnailStablePathKey(const std::vector<std::string>& commonParts)
{
    return HashParts(commonParts);
}

std::string BuildAssetThumbnailStablePathKey(const AssetThumbnailRequest& request)
{
    return BuildAssetThumbnailStablePathKey(BuildAssetThumbnailCommonKeyParts(request));
}

std::filesystem::path CacheRoot(const std::filesystem::path& projectRoot)
{
    return NormalizePath(projectRoot) / "Library" / "AssetThumbnails";
}

std::filesystem::path CacheRoot(const AssetThumbnailRequest& request)
{
    if (!request.cacheRoot.empty())
        return NormalizePath(request.cacheRoot);
    return CacheRoot(request.projectRoot);
}

bool IsPathInside(const std::filesystem::path& candidate, const std::filesystem::path& root)
{
    const auto normalizedCandidate = NormalizePath(candidate);
    const auto normalizedRoot = NormalizePath(root);
    if (normalizedCandidate == normalizedRoot)
        return true;

    const auto relative = normalizedCandidate.lexically_relative(normalizedRoot);
    if (relative.empty() || relative.is_absolute())
        return false;

    for (const auto& part : relative)
    {
        if (part == "..")
            return false;
    }
    return true;
}

bool IsMissingFilesystemPathError(const std::error_code& error)
{
    if (!error)
        return false;

    if (error == std::make_error_code(std::errc::no_such_file_or_directory))
        return true;

#ifdef _WIN32
    return error.category() == std::system_category() &&
        (error.value() == ERROR_FILE_NOT_FOUND ||
         error.value() == ERROR_PATH_NOT_FOUND ||
         error.value() == ERROR_NOT_READY);
#else
    return false;
#endif
}

std::optional<std::filesystem::path> TryWeaklyCanonicalEditorPathCached(
    const std::filesystem::path& path,
    CanonicalPathCache& cache)
{
    const auto key = MetadataCacheKey(path);
    const auto found = cache.find(key);
    if (found != cache.end())
        return found->second;

#if defined(NLS_ENABLE_TEST_HOOKS)
    g_canonicalPathAttemptCountForTesting.fetch_add(1u, std::memory_order_relaxed);
#endif
    auto canonical = TryWeaklyCanonicalEditorPath(path);
    cache.emplace(key, canonical);
    return canonical;
}

std::optional<std::filesystem::path> TryWeaklyCanonicalForContainment(
    const std::filesystem::path& path,
    CanonicalPathCache& cache)
{
    std::filesystem::path probe = NormalizePath(path);
    std::vector<std::filesystem::path> missingSuffix;
    for (;;)
    {
        std::error_code error;
        const auto status = std::filesystem::symlink_status(probe, error);
        const bool pathExists = !error && status.type() != std::filesystem::file_type::not_found;
        if (pathExists)
        {
            auto canonical = TryWeaklyCanonicalEditorPathCached(probe, cache);
            if (!canonical.has_value())
                return std::nullopt;

            for (auto iterator = missingSuffix.rbegin(); iterator != missingSuffix.rend(); ++iterator)
                *canonical /= *iterator;
            return NormalizePath(*canonical);
        }

        if (error && !IsMissingFilesystemPathError(error))
            return std::nullopt;

        const auto parent = probe.parent_path();
        const auto component = probe.filename();
        if (parent.empty() || parent == probe || component.empty())
            return std::nullopt;
        missingSuffix.push_back(component);
        probe = parent;
    }
}

bool IsPhysicallyInside(
    const std::filesystem::path& candidate,
    const std::filesystem::path& root)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    g_canonicalPathAttemptCountForTesting.fetch_add(2u, std::memory_order_relaxed);
#endif
    CanonicalPathCache cache;
    const auto canonicalCandidate = TryWeaklyCanonicalForContainment(candidate, cache);
    const auto canonicalRoot = TryWeaklyCanonicalForContainment(root, cache);
    return canonicalCandidate.has_value() &&
        canonicalRoot.has_value() &&
        IsPathInside(*canonicalCandidate, *canonicalRoot);
}

bool IsPhysicallyInside(
    const std::filesystem::path& candidate,
    const std::filesystem::path& root,
    CanonicalPathCache& cache)
{
    const auto canonicalCandidate = TryWeaklyCanonicalEditorPathCached(candidate, cache);
    const auto canonicalRoot = TryWeaklyCanonicalForContainment(root, cache);
    const auto containmentCandidate = canonicalCandidate.has_value()
        ? canonicalCandidate
        : TryWeaklyCanonicalForContainment(candidate, cache);
    return containmentCandidate.has_value() &&
        canonicalRoot.has_value() &&
        IsPathInside(*containmentCandidate, *canonicalRoot);
}

bool IsCacheRootPhysicallyInsideProject(const std::filesystem::path& projectRoot)
{
    return IsPhysicallyInside(CacheRoot(projectRoot), NormalizePath(projectRoot));
}

bool IsCacheRootPhysicallyInsideProject(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    CanonicalPathCache& cache)
{
    return IsPhysicallyInside(cacheRoot, NormalizePath(projectRoot), cache);
}

bool IsCacheCandidateContained(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& candidate)
{
    return IsCacheCandidateContained(projectRoot, CacheRoot(projectRoot), candidate);
}

bool IsCacheCandidateContained(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const std::filesystem::path& candidate)
{
    const auto root = NormalizePath(cacheRoot);
    CanonicalPathCache cache;
    return IsPathInside(candidate, root) &&
        IsCacheRootPhysicallyInsideProject(projectRoot, root, cache) &&
        IsPhysicallyInside(candidate, root, cache);
}

bool IsCacheCandidateContained(
    const std::filesystem::path& candidate,
    const std::filesystem::path& cacheRoot,
    CanonicalPathCache& cache)
{
    return IsPathInside(candidate, cacheRoot) &&
        IsPhysicallyInside(candidate, cacheRoot, cache);
}

bool AreCacheEntryPathsContained(
    const std::filesystem::path& projectRoot,
    const AssetThumbnailCacheEntry& entry)
{
    return AreCacheEntryPathsContained(projectRoot, CacheRoot(projectRoot), entry);
}

bool AreCacheEntryPathsContained(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const AssetThumbnailCacheEntry& entry)
{
    const auto normalizedCacheRoot = NormalizePath(cacheRoot);
    CanonicalPathCache cache;
    if (!IsCacheRootPhysicallyInsideProject(projectRoot, normalizedCacheRoot, cache))
        return false;

    const auto normalizedProjectRoot = NormalizePath(projectRoot);
    return IsCacheCandidateContained(entry.imagePath.parent_path(), normalizedProjectRoot, cache) &&
        IsCacheCandidateContained(entry.imagePath, normalizedProjectRoot, cache) &&
        IsCacheCandidateContained(entry.metadataPath.parent_path(), normalizedProjectRoot, cache) &&
        IsCacheCandidateContained(entry.metadataPath, normalizedProjectRoot, cache);
}

bool AreCacheEntryPathsLexicallyContained(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const AssetThumbnailCacheEntry& entry)
{
    return IsPathInside(entry.imagePath.parent_path(), projectRoot) &&
        IsPathInside(entry.imagePath, projectRoot) &&
        IsPathInside(entry.metadataPath.parent_path(), projectRoot) &&
        IsPathInside(entry.metadataPath, projectRoot);
}

bool IsCacheRootPhysicallyInsideProjectCachedForRead(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const CacheEntryContainmentCacheEntry& cacheEntry)
{
    const auto key = CacheRootContainmentCacheKey(projectRoot, cacheRoot);
    {
        std::lock_guard<std::mutex> lock(CacheRootContainmentCacheMutex());
        const auto found = CacheRootContainmentCache().find(key);
        if (found != CacheRootContainmentCache().end() &&
            found->second.projectRootStamp == cacheEntry.stamps[0] &&
            found->second.cacheRootStamp == cacheEntry.stamps[1])
        {
            return found->second.contained;
        }
    }

    CanonicalPathCache cache;
    const bool contained = IsCacheRootPhysicallyInsideProject(projectRoot, cacheRoot, cache);
    {
        std::lock_guard<std::mutex> lock(CacheRootContainmentCacheMutex());
        CacheRootContainmentCache()[key] = CacheRootContainmentCacheEntry {
            cacheEntry.stamps[0],
            cacheEntry.stamps[1],
            contained
        };
    }
    return contained;
}

std::optional<bool> TryValidateCacheEntryContainmentFromCacheableStamps(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const AssetThumbnailCacheEntry& entry,
    const CacheEntryContainmentCacheEntry& cacheEntry)
{
    if (!std::all_of(
            cacheEntry.stamps.begin(),
            cacheEntry.stamps.end(),
            CacheEntryContainmentStampIsCacheable))
    {
        return std::nullopt;
    }

    if (!AreCacheEntryPathsLexicallyContained(projectRoot, cacheRoot, entry))
        return false;

    // The stamp shortcut only proves cache-root containment; packs beside
    // artifacts live outside the cache root and need the full check.
    if (!IsPathInside(entry.metadataPath, cacheRoot) ||
        !IsPathInside(entry.metadataPath.parent_path(), cacheRoot))
        return std::nullopt;

    return IsCacheRootPhysicallyInsideProjectCachedForRead(projectRoot, cacheRoot, cacheEntry);
}

bool AreCacheEntryPathsContainedCachedForRead(
    const std::filesystem::path& projectRoot,
    const AssetThumbnailCacheEntry& entry,
    const std::string& telemetryPath)
{
    return AreCacheEntryPathsContainedCachedForRead(
        projectRoot,
        CacheRoot(projectRoot),
        entry,
        telemetryPath);
}

bool AreCacheEntryPathsContainedCachedForRead(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const AssetThumbnailCacheEntry& entry,
    const std::string& telemetryPath)
{
    auto telemetryBegin = std::chrono::steady_clock::now();
    const auto normalizedCacheRoot = NormalizePath(cacheRoot);
    const auto cacheKey = CacheEntryContainmentCacheKey(projectRoot, normalizedCacheRoot, entry);
    RecordThumbnailCacheTelemetry(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateResolveEntryContainmentKey,
        telemetryBegin,
        telemetryPath);
    std::optional<CacheEntryContainmentCacheEntry> cachedEntry;
    {
        std::lock_guard<std::mutex> lock(CacheEntryContainmentCacheMutex());
        const auto found = CacheEntryContainmentCache().find(cacheKey);
        if (found != CacheEntryContainmentCache().end())
            cachedEntry = found->second;
    }
    if (cachedEntry.has_value())
    {
        telemetryBegin = std::chrono::steady_clock::now();
        if (const auto currentCacheEntry =
                BuildCacheEntryContainmentCacheEntry(projectRoot, cacheRoot, entry, cachedEntry->contained);
            currentCacheEntry.has_value() && *cachedEntry == *currentCacheEntry)
        {
            RecordThumbnailCacheTelemetry(
                NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateResolveEntryContainmentStamp,
                telemetryBegin,
                telemetryPath);
            return cachedEntry->contained;
        }
        RecordThumbnailCacheTelemetry(
            NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateResolveEntryContainmentStamp,
            telemetryBegin,
            telemetryPath);
    }

    telemetryBegin = std::chrono::steady_clock::now();
    auto refreshedCacheEntry = BuildCacheEntryContainmentCacheEntry(projectRoot, normalizedCacheRoot, entry, false);
    RecordThumbnailCacheTelemetry(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateResolveEntryContainmentStamp,
        telemetryBegin,
        telemetryPath);

    telemetryBegin = std::chrono::steady_clock::now();
    const auto fastContained = refreshedCacheEntry.has_value()
        ? TryValidateCacheEntryContainmentFromCacheableStamps(projectRoot, normalizedCacheRoot, entry, *refreshedCacheEntry)
        : std::nullopt;
    const bool contained = fastContained.has_value()
        ? *fastContained
        : AreCacheEntryPathsContained(projectRoot, normalizedCacheRoot, entry);
    RecordThumbnailCacheTelemetry(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateResolveEntryContainmentValidate,
        telemetryBegin,
        telemetryPath);
    if (refreshedCacheEntry.has_value())
    {
        refreshedCacheEntry->contained = contained;
        std::lock_guard<std::mutex> lock(CacheEntryContainmentCacheMutex());
        CacheEntryContainmentCache()[cacheKey] = *refreshedCacheEntry;
    }
    return contained;
}

struct PackFileStamp
{
    uint64_t modified = 0;
    uintmax_t bytes = 0;
    uint64_t created = 0;

    bool operator==(const PackFileStamp&) const = default;
};

std::optional<PackFileStamp> ReadPackFileStamp(const std::filesystem::path& path)
{
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    const auto native = ToLongWindowsPath(path);
    if (!GetFileAttributesExW(native.c_str(), GetFileExInfoStandard, &attributes))
        return std::nullopt;
    if ((attributes.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
    {
        const auto combine = [](DWORD high, DWORD low)
        {
            return (static_cast<uint64_t>(high) << 32u) | low;
        };
        const auto& modified = attributes.ftLastWriteTime;
        const auto& created = attributes.ftCreationTime;
        return PackFileStamp{combine(modified.dwHighDateTime, modified.dwLowDateTime),
                             combine(attributes.nFileSizeHigh, attributes.nFileSizeLow),
                             combine(created.dwHighDateTime, created.dwLowDateTime)};
    }
#endif
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error)
        return std::nullopt;
    const auto modifiedTime = std::filesystem::last_write_time(path, error);
    if (error)
        return std::nullopt;
    return PackFileStamp{static_cast<uint64_t>(modifiedTime.time_since_epoch().count()), size};
}

struct PackCacheEntry
{
    PackFileStamp stamp;
    std::shared_ptr<const AssetThumbnailPackSnapshot> snapshot;
};

// Protected by MetadataCacheMutex. A slow disk read must not repopulate an
// invalidated cache entry, even if the new pack has the same size and timestamp.
uint64_t g_packCacheRevision = 0;

NLS::Map<std::string, PackCacheEntry, NLS::Base::AllocationCategory::Engine>& PackCache()
{
    static NLS::Map<std::string, PackCacheEntry, NLS::Base::AllocationCategory::Engine> cache;
    return cache;
}

void InvalidatePackCacheEntry(const std::filesystem::path& path)
{
    std::lock_guard<std::mutex> lock(MetadataCacheMutex());
    ++g_packCacheRevision;
    PackCache().erase(MetadataCacheKey(path));
}

std::filesystem::path PackPathForRequest(const AssetThumbnailRequest& request)
{
    const std::string& artifactPath = !request.packArtifactPath.empty()
        ? request.packArtifactPath
        : request.artifactPath;
    if (!artifactPath.empty())
    {
        const auto artifact = std::filesystem::path(artifactPath);
        auto pack = artifact.is_absolute()
            ? NormalizePath(artifact)
            : NormalizePath(NormalizePath(request.projectRoot) / artifact);
        pack += ".info";
        return NormalizePath(pack);
    }

    std::string assetIdentity = request.assetId.IsValid()
        ? request.assetId.ToString()
        : NormalizeEditorAssetPath(request.sourceAssetPath);
    if (assetIdentity.empty())
        assetIdentity = "thumbnail-pack";
    const auto assetHash = HashParts({assetIdentity});
    const auto directory = CacheRoot(request) / "packs" / assetHash.substr(0u, 2u);
    return NormalizePath(directory / (assetHash + ".info"));
}

std::shared_ptr<const AssetThumbnailPackSnapshot> LoadPackCached(const std::filesystem::path& path)
{
    const auto stamp = ReadPackFileStamp(path);
    if (!stamp)
        return {};

    const auto key = MetadataCacheKey(path);
    uint64_t revision;
    {
        std::lock_guard<std::mutex> lock(MetadataCacheMutex());
        const auto found = PackCache().find(key);
        if (found != PackCache().end() && found->second.stamp == *stamp)
        {
            return found->second.snapshot;
        }
        revision = g_packCacheRevision;
    }

#if defined(NLS_ENABLE_TEST_HOOKS)
    g_metadataFileLoadCountForTesting.fetch_add(1u, std::memory_order_relaxed);
#endif
    auto loaded = std::make_shared<AssetThumbnailPackSnapshot>();
    if (!ReadAssetThumbnailPack(path, loaded->entries, loaded->presentations, false, &loaded->encodedMetadata))
        return {};
    {
        std::lock_guard<std::mutex> lock(MetadataCacheMutex());
        if (revision != g_packCacheRevision)
            return loaded;
        auto& cache = PackCache();
        if (cache.size() >= 1024u)
            cache.clear();
        cache[key] = PackCacheEntry{*stamp, loaded};
    }
    return loaded;
}

nlohmann::json PackEntryToMetadataJson(const AssetThumbnailPackEntry& entry)
{
    nlohmann::json metadata;
    metadata["cacheKey"] = entry.cacheKey;
    metadata["status"] = entry.statusToken;
    metadata["assetId"] = entry.assetId;
    metadata["sourceAssetPath"] = entry.sourceAssetPath;
    metadata["subAssetKey"] = entry.subAssetKey;
    metadata["artifactPath"] = entry.artifactPath;
    metadata["thumbnailKind"] =
        KindToString(static_cast<AssetThumbnailKind>(entry.thumbnailKind));
    metadata["requestedSize"] = entry.requestedSize;
    metadata["previewRendererVersion"] = entry.previewRendererVersion;
    metadata["settingsFingerprint"] = entry.settingsFingerprint;
    metadata["dependencyStamp"] = entry.dependencyStamp;
    metadata["colorSpaceMode"] = entry.colorSpaceMode;
    metadata["hdrMode"] = entry.hdrMode;
    metadata["presentationKey"] = entry.presentationKey;
    metadata["requestRevision"] = entry.requestRevision;
    metadata["requestSessionId"] = entry.requestSessionId;
    metadata["diagnostic"] = entry.diagnostic;
    metadata["freshnessInputs"] = nlohmann::json::array();
    for (const auto& [name, stamp] : entry.freshnessInputs)
        metadata["freshnessInputs"].push_back({{"name", name}, {"stamp", stamp}});
    if (entry.statusToken == AssetThumbnailCacheStatusStorageToken(AssetThumbnailCacheStatus::Fresh))
    {
        metadata["imageSize"] = entry.imageSize;
        metadata["imageHash"] = entry.imageHash;
    }
    return metadata;
}

AssetThumbnailPackEntry PackEntryFromMetadataJson(
    const nlohmann::json& metadata,
    std::vector<uint8_t> blob,
    const std::string& imagePath)
{
    AssetThumbnailPackEntry entry;
    entry.cacheKey = metadata.value("cacheKey", std::string {});
    entry.presentationKey = metadata.value("presentationKey", std::string {});
    entry.statusToken = metadata.value("status", std::string {});
    entry.assetId = metadata.value("assetId", std::string {});
    entry.sourceAssetPath = metadata.value("sourceAssetPath", std::string {});
    entry.subAssetKey = metadata.value("subAssetKey", std::string {});
    entry.artifactPath = metadata.value("artifactPath", std::string {});
    entry.imagePath = imagePath;
    entry.thumbnailKind = static_cast<uint32_t>(AssetThumbnailKind::GenericPreview);
    const auto kindToken = metadata.value("thumbnailKind", std::string {});
    for (const auto& descriptor : kAssetThumbnailKindDescriptors)
    {
        if (kindToken == descriptor.label)
        {
            entry.thumbnailKind = static_cast<uint32_t>(descriptor.kind);
            break;
        }
    }
    entry.requestedSize = metadata.value("requestedSize", 0u);
    entry.previewRendererVersion = metadata.value("previewRendererVersion", std::string {});
    entry.settingsFingerprint = metadata.value("settingsFingerprint", std::string {});
    entry.dependencyStamp = metadata.value("dependencyStamp", std::string {});
    entry.colorSpaceMode = metadata.value("colorSpaceMode", std::string {});
    entry.hdrMode = metadata.value("hdrMode", std::string {});
    entry.requestRevision = metadata.value("requestRevision", uint64_t {});
    entry.requestSessionId = metadata.value("requestSessionId", uint64_t {});
    entry.diagnostic = metadata.value("diagnostic", std::string {});
    entry.imageSize = metadata.value("imageSize", uint64_t {});
    entry.imageHash = metadata.value("imageHash", std::string {});
    if (const auto inputs = metadata.find("freshnessInputs");
        inputs != metadata.end() && inputs->is_array())
    {
        for (const auto& input : *inputs)
        {
            if (input.is_object())
            {
                entry.freshnessInputs.emplace_back(
                    input.value("name", std::string {}),
                    input.value("stamp", std::string {}));
            }
        }
    }
    entry.blob = std::move(blob);
    return entry;
}

struct ThumbnailPackMatch
{
    const AssetThumbnailPackEntry* canonical = nullptr;
    const AssetThumbnailPackEntry* failure = nullptr;
    bool hasImage = false;
};

ThumbnailPackMatch FindThumbnailPackEntries(const AssetThumbnailPackSnapshot& pack, const std::string& cacheKey)
{
    ThumbnailPackMatch match;
    const auto failed = AssetThumbnailCacheStatusStorageToken(AssetThumbnailCacheStatus::Failed);
    const auto fresh = AssetThumbnailCacheStatusStorageToken(AssetThumbnailCacheStatus::Fresh);
    for (const auto& entry : pack.entries)
    {
        if (entry.cacheKey != cacheKey)
            continue;
        if (entry.statusToken == failed)
        {
            if (!match.failure)
                match.failure = &entry;
            continue;
        }
        if (!match.canonical)
            match.canonical = &entry;
        match.hasImage |= entry.statusToken == fresh && entry.imageSize > 0u;
    }
    return match;
}

bool IsPackPathContained(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& packPath)
{
    const auto root = NormalizePath(projectRoot);
    return IsPathInside(packPath, root) && IsPhysicallyInside(packPath, root);
}

bool StoreThumbnailPack(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const std::filesystem::path& packPath,
    const std::vector<AssetThumbnailPackEntry>& entries,
    const std::vector<AssetThumbnailPackPresentation>& presentations)
{
    if (!IsPackPathContained(projectRoot, packPath))
        return false;
    if (!WriteAssetThumbnailPack(packPath, entries, presentations))
        return false;
    InvalidatePackCacheEntry(packPath);
    return true;
}

uint64_t FileSizeOrZero(const std::filesystem::path& path)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    return error ? 0ull : static_cast<uint64_t>(size);
}

struct DiskCachePruneEntry
{
    std::filesystem::path packPath;
    std::string cacheKey;
    std::filesystem::path imagePath;
    uint64_t byteSize = 0u;
    std::filesystem::file_time_type lastWriteTime {};
    bool protectedByPresentation = false;
};

bool ReadFilePrefix(const std::filesystem::path& path, std::vector<uint8_t>& bytes, const size_t size)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return false;

    bytes.resize(size);
    input.read(
        reinterpret_cast<char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    return input.gcount() == static_cast<std::streamsize>(size);
}

uint32_t ReadBigEndianUInt32(const uint8_t* data)
{
    return (static_cast<uint32_t>(data[0]) << 24u) |
        (static_cast<uint32_t>(data[1]) << 16u) |
        (static_cast<uint32_t>(data[2]) << 8u) |
        static_cast<uint32_t>(data[3]);
}

bool HasValidPngCacheHeader(
    const std::filesystem::path& imagePath,
    const uint32_t requestedSize)
{
    constexpr std::array<uint8_t, 8u> kPngSignature {
        0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au
    };
    constexpr size_t kPngSignatureSize = kPngSignature.size();
    constexpr size_t kPngIhdrPrefixSize = 33u;

    std::vector<uint8_t> header;
    if (!ReadFilePrefix(imagePath, header, kPngIhdrPrefixSize))
        return false;

    if (!std::equal(kPngSignature.begin(), kPngSignature.end(), header.begin()))
        return false;

    const auto ihdrLength = ReadBigEndianUInt32(header.data() + kPngSignatureSize);
    if (ihdrLength != 13u)
        return false;

    if (header[kPngSignatureSize + 4u] != 'I' ||
        header[kPngSignatureSize + 5u] != 'H' ||
        header[kPngSignatureSize + 6u] != 'D' ||
        header[kPngSignatureSize + 7u] != 'R')
    {
        return false;
    }

    const auto width = ReadBigEndianUInt32(header.data() + kPngSignatureSize + 8u);
    const auto height = ReadBigEndianUInt32(header.data() + kPngSignatureSize + 12u);
    if (width == 0u || height == 0u)
        return false;
    if (requestedSize > 0u && (width > requestedSize || height > requestedSize))
        return false;

    return true;
}

std::optional<std::string> HashFileForStorage(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return std::nullopt;

    uint64_t hash = kFnvOffset;
    std::array<char, 4096u> buffer {};
    while (input)
    {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        for (std::streamsize index = 0; index < count; ++index)
        {
            hash ^= static_cast<unsigned char>(buffer[static_cast<size_t>(index)]);
            hash *= kFnvPrime;
        }
    }

    if (!input.eof())
        return std::nullopt;

    std::ostringstream stream;
    stream << std::hex << std::setw(16) << std::setfill('0') << hash;
    return stream.str();
}

std::string HashBytesForStorage(const std::vector<uint8_t>& bytes)
{
    uint64_t hash = kFnvOffset;
    for (const auto byte : bytes)
    {
        hash ^= byte;
        hash *= kFnvPrime;
    }
    std::ostringstream stream;
    stream << std::hex << std::setw(16) << std::setfill('0') << hash;
    return stream.str();
}

bool CachedImageMetadataHasIdentity(const nlohmann::json& metadata)
{
    if (!metadata.contains("imageSize") || !metadata.contains("imageHash"))
        return false;
    if (metadata.value("imageSize", std::uintmax_t {}) == 0u)
        return false;
    return !metadata.value("imageHash", std::string {}).empty();
}

std::string FileStampForFreshness(const std::filesystem::path& path)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error)
        return "missing";

    error.clear();
    const auto writeTime = std::filesystem::last_write_time(path, error);
    if (error)
        return "missing";

    return std::to_string(size) + ":" +
        std::to_string(static_cast<std::intmax_t>(writeTime.time_since_epoch().count()));
}

std::optional<std::filesystem::path> ResolveMetadataArtifactPath(
    const std::filesystem::path& projectRoot,
    const std::string& assetId,
    const std::string& artifactPath)
{
    if (projectRoot.empty() || assetId.empty() || artifactPath.empty())
        return std::nullopt;

    const auto normalizedProjectRoot = NormalizePath(projectRoot);
    const auto artifactRoot = NormalizePath(normalizedProjectRoot / "Library" / "Artifacts");
    const auto storedPath = NormalizePath(std::filesystem::path(artifactPath));
    const auto portablePath = storedPath.is_absolute()
        ? NormalizePath(storedPath.lexically_relative(normalizedProjectRoot))
        : storedPath;
    if (!NLS::Core::IsContentStorageArtifactPath(portablePath.generic_string()))
        return std::nullopt;
    auto candidate = storedPath;
    if (candidate.is_relative())
        candidate = NormalizePath(normalizedProjectRoot / candidate);

    if (!IsPathInside(candidate, artifactRoot) || !IsPhysicallyInside(candidate, artifactRoot))
        return std::nullopt;
    return candidate;
}

std::optional<std::string> CurrentMetadataFreshnessStamp(
    const AssetThumbnailRequest& request,
    const nlohmann::json& metadata,
    const std::string& name)
{
    const auto assetId = metadata.value("assetId", request.assetId.ToString());
    if (name == "artifact-db" || name == "artifact-manifest")
    {
        return FileStampForFreshness(NormalizePath(request.projectRoot / "Library" / "ArtifactDB" / "data.mdb"));
    }

    if (name == "artifact-file")
    {
        const auto artifactPath = metadata.value("artifactPath", std::string {});
        const auto resolvedArtifactPath =
            ResolveMetadataArtifactPath(request.projectRoot, assetId, artifactPath);
        if (!resolvedArtifactPath.has_value())
            return std::nullopt;
        return FileStampForFreshness(*resolvedArtifactPath);
    }

    if (name == "artifact-record")
    {
        const auto sourceAssetPath = metadata.value("sourceAssetPath", request.sourceAssetPath);
        const auto* manifest = request.assetDatabaseSnapshot && !sourceAssetPath.empty()
            ? AssetDatabase::FindPublishedManifest(*request.assetDatabaseSnapshot, sourceAssetPath, request.assetId)
            : nullptr;
        std::optional<NLS::Core::ArtifactManifest> diskManifest;
        if (!manifest)
        {
            diskManifest = NLS::Core::ReadProjectArtifactManifest(request.projectRoot, request.assetId);
            if (diskManifest)
                manifest = &*diskManifest;
        }
        if (!manifest)
        {
            // Do not hide a verified content-addressed thumbnail merely because
            // the shared database is between commits or temporarily unreadable.
            // artifact-file still validates the payload; once the manifest is
            // readable this branch is replaced by the exact record comparison.
            const auto artifactPath = metadata.value("artifactPath", std::string {});
            if (artifactPath.empty())
                return std::nullopt;
            return ArtifactRecordStamp(artifactPath);
        }

        const auto subAssetKey = metadata.value("subAssetKey", request.subAssetKey);
        const auto* artifact = subAssetKey.empty()
            ? manifest->FindPrimaryArtifact()
            : manifest->FindSubAsset(subAssetKey);
        if (artifact == nullptr || artifact->artifactPath.empty())
            return std::nullopt;
        return ArtifactRecordStamp(artifact->artifactPath);
    }

    if (name == "source-file")
    {
        const auto sourceAssetPath = metadata.value("sourceAssetPath", std::string {});
        if (sourceAssetPath.empty())
            return std::nullopt;
        auto sourcePath = NormalizePath(std::filesystem::path(sourceAssetPath));
        if (sourcePath.is_relative())
            sourcePath = NormalizePath(request.projectRoot / sourcePath);
        if (!IsPathInside(sourcePath, NormalizePath(request.projectRoot)) ||
            !IsPhysicallyInside(sourcePath, NormalizePath(request.projectRoot)))
        {
            return std::nullopt;
        }
        return FileStampForFreshness(sourcePath);
    }

    if (name == "source-meta")
    {
        const auto sourceAssetPath = metadata.value("sourceAssetPath", std::string {});
        if (sourceAssetPath.empty())
            return std::nullopt;
        auto sourcePath = NormalizePath(std::filesystem::path(sourceAssetPath));
        if (sourcePath.is_relative())
            sourcePath = NormalizePath(request.projectRoot / sourcePath);
        const auto projectRoot = NormalizePath(request.projectRoot);
        if (!IsPathInside(sourcePath, projectRoot) || !IsPhysicallyInside(sourcePath, projectRoot))
            return std::nullopt;
        const auto metaPath = NLS::Core::GetAssetMetaPath(sourcePath);
        if (!IsPathInside(metaPath, projectRoot) || !IsPhysicallyInside(metaPath, projectRoot))
            return std::nullopt;
        return FileStampForFreshness(metaPath);
    }

    return std::nullopt;
}

bool MetadataFreshnessInputsAreCurrent(
    const AssetThumbnailRequest& request,
    const nlohmann::json& metadata,
    std::string* diagnostic)
{
    if (diagnostic != nullptr)
        diagnostic->clear();
    const auto inputs = metadata.find("freshnessInputs");
    if (inputs == metadata.end() || !inputs->is_array())
        return true;

    for (const auto& input : *inputs)
    {
        if (!input.is_object())
            continue;

        const auto name = input.value("name", std::string {});
        if (name != "artifact-file" &&
            name != "artifact-record" &&
            name != "artifact-db" &&
            name != "artifact-manifest" &&
            name != "source-meta" &&
            name != "source-file")
        {
            continue;
        }

        const auto expectedStamp = input.value("stamp", std::string {});
        const auto currentStamp = CurrentMetadataFreshnessStamp(request, metadata, name);
        if (!currentStamp.has_value() || *currentStamp != expectedStamp)
        {
            if (diagnostic != nullptr)
            {
                *diagnostic = name + " expected=" + expectedStamp +
                    " current=" + currentStamp.value_or("unavailable");
            }
            return false;
        }
    }
    return true;
}

bool HasValidPngHeaderBytes(const uint8_t* data, const size_t size, const uint32_t requestedSize)
{
    if (data == nullptr || size < 33u)
        return false;
    constexpr std::array<uint8_t, 8u> kPngSignature {
        0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au
    };
    if (!std::equal(kPngSignature.begin(), kPngSignature.end(), data))
        return false;
    if (ReadBigEndianUInt32(data + 8u) != 13u)
        return false;
    if (data[12] != 'I' || data[13] != 'H' || data[14] != 'D' || data[15] != 'R')
        return false;
    const auto width = ReadBigEndianUInt32(data + 16u);
    const auto height = ReadBigEndianUInt32(data + 20u);
    if (width == 0u || height == 0u)
        return false;
    if (requestedSize > 0u && (width > requestedSize || height > requestedSize))
        return false;
    return true;
}

std::optional<AssetThumbnailPresentationIndexEntry> BuildPackPresentationEntry(
    const AssetThumbnailRequest& request,
    const std::filesystem::path& packPath,
    const AssetThumbnailPackEntry& packEntry,
    const std::string& presentationKey)
{
    if (packEntry.cacheKey.empty() || packEntry.imagePath.empty() ||
        packEntry.presentationKey != presentationKey ||
        packEntry.statusToken !=
            AssetThumbnailCacheStatusStorageToken(AssetThumbnailCacheStatus::Fresh) ||
        packEntry.requestedSize == 0u)
        return std::nullopt;

    const auto metadata = PackEntryToMetadataJson(packEntry);
    if (!CachedImageMetadataHasIdentity(metadata))
        return std::nullopt;

    const auto imagePath = NormalizePath(std::filesystem::path(packEntry.imagePath));
    if (!IsPackPathContained(request.projectRoot, imagePath))
        return std::nullopt;

    std::vector<uint8_t> image;
    const bool found = ReadAssetThumbnailPackEntryBlob(packPath, packEntry.cacheKey, image);
    if (!found || image.size() != packEntry.imageSize || !HasValidPngHeaderBytes(image.data(), image.size(), packEntry.requestedSize))
        return std::nullopt;

    AssetThumbnailPresentationIndexEntry result;
    result.cacheKey = packEntry.cacheKey;
    result.imagePath = imagePath;
    result.metadataPath = packPath;
    result.requestRevision = packEntry.requestRevision;
    result.requestSessionId = packEntry.requestSessionId;

    bool freshnessCanBeValidated = true;
    if (const auto inputs = metadata.find("freshnessInputs");
        inputs != metadata.end() && inputs->is_array())
    {
        for (const auto& input : *inputs)
        {
            if (!input.is_object())
                continue;
            const auto name = input.value("name", std::string {});
            const bool verifiable =
                name == "artifact-file" ||
                name == "artifact-record" ||
                name == "artifact-db" ||
                name == "artifact-manifest" ||
                name == "source-meta" ||
                name == "source-file";
            if (verifiable)
            {
                result.hasVerifiableFreshnessInputs = true;
            }
            else
            {
                freshnessCanBeValidated = false;
            }
        }
    }
    AssetThumbnailRequest freshnessRequest;
    freshnessRequest.projectRoot = request.projectRoot;
    result.verifiableFreshnessCurrent = MetadataFreshnessInputsAreCurrent(
        freshnessRequest,
        metadata,
        &result.freshnessDiagnostic);
    result.freshnessCurrent = freshnessCanBeValidated &&
        result.verifiableFreshnessCurrent;
    return result;
}

struct PresentationReadResult
{
    std::optional<AssetThumbnailPresentationIndex> index;
    bool fromPack = false;
    bool hadInvalidEntries = false;
};

PresentationReadResult ReadPresentationIndexForRequest(const AssetThumbnailRequest& request)
{
    PresentationReadResult result;
    const auto presentationKey = BuildAssetThumbnailPresentationKey(request);
    const auto packPath = PackPathForRequest(request);
    if (const auto loaded = LoadPackCached(packPath))
    {
        for (const auto& record : loaded->presentations)
        {
            if (record.presentationKey != presentationKey)
                continue;
            result.fromPack = true;
            AssetThumbnailPresentationIndex index;
            index.presentationKey = presentationKey;
            index.committedRevision = record.committedRevision;
            index.committedSessionId = record.committedSessionId;
            const auto buildGen = [&](const std::string& cacheKey)
                -> std::optional<AssetThumbnailPresentationIndexEntry>
            {
                if (cacheKey.empty())
                    return std::nullopt;
                for (const auto& packEntry : loaded->entries)
                {
                    if (packEntry.cacheKey == cacheKey)
                    {
                        return BuildPackPresentationEntry(
                            request, packPath, packEntry, presentationKey);
                    }
                }
                return std::nullopt;
            };
            if (!record.currentCacheKey.empty())
            {
                index.current = buildGen(record.currentCacheKey);
                if (!index.current.has_value())
                    result.hadInvalidEntries = true;
            }
            if (!record.previousCacheKey.empty())
            {
                index.previous = buildGen(record.previousCacheKey);
                if (!index.previous.has_value())
                    result.hadInvalidEntries = true;
            }
            result.index = std::move(index);
            return result;
        }
    }

    return result;
}

struct PresentationRotationResult
{
    std::optional<std::string> droppedCacheKey;
};

PresentationRotationResult ApplyPackPresentationRotation(
    std::vector<AssetThumbnailPackPresentation>& presentations,
    const std::string& presentationKey,
    const std::string& cacheKey,
    const uint64_t revision,
    const uint64_t sessionId)
{
    PresentationRotationResult result;
    for (auto& record : presentations)
    {
        if (record.presentationKey != presentationKey)
            continue;
        const std::string oldPrevious = record.previousCacheKey;
        if (record.currentCacheKey != cacheKey)
        {
            if (!record.currentCacheKey.empty())
                record.previousCacheKey = record.currentCacheKey;
            record.currentCacheKey = cacheKey;
        }
        record.committedRevision = revision;
        record.committedSessionId = sessionId;
        if (!oldPrevious.empty() &&
            oldPrevious != record.currentCacheKey &&
            oldPrevious != record.previousCacheKey)
        {
            result.droppedCacheKey = oldPrevious;
        }
        return result;
    }
    presentations.push_back(AssetThumbnailPackPresentation {
        presentationKey, cacheKey, "", revision, sessionId});
    return result;
}

std::string RemovePackEntriesForCacheKey(
    std::vector<AssetThumbnailPackEntry>& entries,
    const std::string& cacheKey)
{
    std::string removedImagePath;
    std::erase_if(entries, [&](const AssetThumbnailPackEntry& entry) {
        if (entry.cacheKey != cacheKey)
            return false;
        if (removedImagePath.empty())
            removedImagePath = entry.imagePath;
        return true;
    });
    return removedImagePath;
}

void RemoveThumbnailEntryFiles(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const std::filesystem::path& imagePath)
{
    (void)cacheRoot;
    if (imagePath.empty() || !IsPackPathContained(projectRoot, imagePath))
        return;
    std::error_code error;
    (void)NLS::Core::GetFileSystem().Delete(imagePath.string(), /*recurse=*/false);
    InvalidatePackCacheEntry(imagePath);
}

bool WriteAssetThumbnailCacheFileForEntry(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& cacheRoot,
    const AssetThumbnailCacheEntry& entry,
    const std::filesystem::path& path,
    const std::vector<uint8_t>& bytes,
    const bool acquireWriteLock = true,
    const bool acquireMaintenanceLock = true)
{
    const auto normalizedPath = NormalizePath(path);
    if (normalizedPath != entry.imagePath &&
        normalizedPath != entry.metadataPath)
    {
        return false;
    }

    std::shared_lock<std::shared_mutex> maintenanceLock(
        CacheMaintenanceMutex(),
        std::defer_lock);
    if (acquireMaintenanceLock)
        maintenanceLock.lock();

    auto& writeMutex = CacheWriteMutexForKey(entry.cacheKey);
    std::unique_lock<std::mutex> writeLock(writeMutex, std::defer_lock);
    if (acquireWriteLock)
        writeLock.lock();

    std::error_code error;
    // Fail-fast preserved: the error_code branch became a direct branch on the facade's result. The empty guard
    // matters because `create_directories("")` is a silent success while `CreatePath("")` refuses.
    std::string directoryDiagnostics;
    if (!normalizedPath.parent_path().empty() &&
        !NLS::Core::GetFileSystem().CreatePath(normalizedPath.parent_path().string(),
            &directoryDiagnostics))
        return false;

    if (!AreCacheEntryPathsContained(projectRoot, cacheRoot, entry) ||
        !IsPackPathContained(projectRoot, normalizedPath.parent_path()))
    {
        return false;
    }
    if (!IsPackPathContained(projectRoot, normalizedPath))
    {
        return false;
    }

    const auto tempPath = MakeThumbnailTemporaryPath(normalizedPath);
    if (!IsPackPathContained(projectRoot, tempPath))
        return false;

    if (!WriteNewFileExclusive(tempPath, bytes))
        return false;

    if (!IsPackPathContained(projectRoot, tempPath))
    {
        (void)NLS::Core::GetFileSystem().Delete(tempPath.string(), /*recurse=*/false);
        return false;
    }

    if (!ReplaceFileWithTemp(tempPath, normalizedPath))
    {
        (void)NLS::Core::GetFileSystem().Delete(tempPath.string(), /*recurse=*/false);
        return false;
    }

    // `error || !wroteRegularFile` collapses into one question: "the path is not a usable regular file, or the
    // query could not answer". `.value` is false in both.
    const NLS::Core::StatusResult wroteRegularFile =
        NLS::Core::FilesystemQuery::IsRegularFile(normalizedPath);
    if (!wroteRegularFile.value || !IsPackPathContained(projectRoot, normalizedPath))
    {
        (void)NLS::Core::GetFileSystem().Delete(normalizedPath.string(), /*recurse=*/false);
        return false;
    }
    if (normalizedPath == entry.metadataPath)
        InvalidatePackCacheEntry(normalizedPath);
    return true;
}

bool RemoveFailureMetadataForEntry(
    const AssetThumbnailRequest& request,
    const AssetThumbnailCacheEntry& entry)
{
    auto& writeMutex = CacheWriteMutexForKey(entry.cacheKey);
    std::lock_guard<std::mutex> writeLock(writeMutex);

    std::vector<AssetThumbnailPackEntry> packEntries;
    std::vector<AssetThumbnailPackPresentation> packPresentations;
    if (!ReadAssetThumbnailPack(entry.metadataPath, packEntries, packPresentations, true))
        return true;
    const auto failedToken =
        AssetThumbnailCacheStatusStorageToken(AssetThumbnailCacheStatus::Failed);
    const size_t before = packEntries.size();
    std::erase_if(packEntries, [&](const AssetThumbnailPackEntry& packEntry) {
        return packEntry.cacheKey == entry.cacheKey &&
            packEntry.statusToken == failedToken;
    });
    if (packEntries.size() == before)
        return true;
    return StoreThumbnailPack(
        request.projectRoot,
        CacheRoot(request),
        entry.metadataPath,
        packEntries,
        packPresentations);
}

bool WriteAssetThumbnailCacheMetadataForEntry(
    const AssetThumbnailRequest& metadataRequest,
    const AssetThumbnailCacheEntry& entry,
    const AssetThumbnailCacheStatus status,
    const std::string& diagnostic,
    const std::vector<uint8_t>* freshBlob = nullptr)
{
    // Metadata is the second half of the canonical commit. Serialize the
    // complete pack transaction so an older retry cannot overwrite metadata
    // after a newer revision has committed.
    std::unique_lock<std::shared_mutex> maintenanceLock(CacheMaintenanceMutex());
    if (!AreCacheEntryPathsContained(
            metadataRequest.projectRoot,
            CacheRoot(metadataRequest),
            entry))
    {
        return false;
    }

    const auto presentationKey = BuildAssetThumbnailPresentationKey(metadataRequest);
    if (status == AssetThumbnailCacheStatus::Fresh)
    {
        if (!IsPackPathContained(metadataRequest.projectRoot, entry.metadataPath))
        {
            return false;
        }
        if (const auto existing = ReadPresentationIndexForRequest(metadataRequest);
            existing.index.has_value())
        {
            const bool sameRequestSession =
                existing.index->committedSessionId == metadataRequest.requestSessionId;
            if (sameRequestSession &&
                (existing.index->committedRevision > metadataRequest.requestRevision ||
                (existing.index->committedRevision == metadataRequest.requestRevision &&
                    existing.index->current.has_value() &&
                    existing.index->current->cacheKey != entry.cacheKey)))
            {
                return false;
            }
        }
    }

    nlohmann::json freshness = nlohmann::json::array();
    for (const auto& input : SortedFreshnessInputs(metadataRequest.freshnessInputs))
    {
        freshness.push_back({
            {"name", input.name},
            {"stamp", input.stamp}
        });
    }

    nlohmann::json metadata {
        {"cacheKey", entry.cacheKey},
        {"status", AssetThumbnailCacheStatusStorageToken(status)},
        {"assetId", metadataRequest.assetId.ToString()},
        {"sourceAssetPath", NormalizeEditorAssetPath(metadataRequest.sourceAssetPath)},
        {"subAssetKey", metadataRequest.subAssetKey},
        {"artifactPath", NormalizeEditorAssetPath(metadataRequest.artifactPath)},
        {"thumbnailKind", KindToString(metadataRequest.kind)},
        {"requestedSize", metadataRequest.requestedSize},
        {"previewRendererVersion", metadataRequest.previewRendererVersion},
        {"settingsFingerprint", metadataRequest.settingsFingerprint},
        {"dependencyStamp", metadataRequest.dependencyStamp},
        {"colorSpaceMode", metadataRequest.colorSpaceMode},
        {"hdrMode", metadataRequest.hdrMode},
        {"presentationKey", presentationKey},
        {"requestRevision", metadataRequest.requestRevision},
        {"requestSessionId", metadataRequest.requestSessionId},
        {"freshnessInputs", freshness},
        {"diagnostic", diagnostic}
    };

    std::vector<uint8_t> blob;
    bool blobFromStagingFile = false;
    if (status == AssetThumbnailCacheStatus::Fresh)
    {
        if (freshBlob != nullptr)
        {
            blob = *freshBlob;
        }
        else
        {
            std::ifstream imageInput(entry.imagePath, std::ios::binary);
            if (!imageInput)
            {
                return false;
            }
            blob.assign(
                std::istreambuf_iterator<char>(imageInput),
                std::istreambuf_iterator<char>());
            blobFromStagingFile = true;
        }
        if (blob.empty() ||
            !HasValidPngHeaderBytes(blob.data(), blob.size(), metadataRequest.requestedSize))
        {
            return false;
        }

        metadata["imageSize"] = static_cast<uint64_t>(blob.size());
        metadata["imageHash"] = HashBytesForStorage(blob);
    }

    AssetThumbnailPackSnapshot pack;
    if (!ReadAssetThumbnailPackForUpdate(entry.metadataPath, pack.entries, pack.presentations))
        return false;

    const bool isFailure = status == AssetThumbnailCacheStatus::Failed;
    const auto failedToken =
        AssetThumbnailCacheStatusStorageToken(AssetThumbnailCacheStatus::Failed);
    std::erase_if(pack.entries, [&](const AssetThumbnailPackEntry& packEntry) {
        if (packEntry.cacheKey != entry.cacheKey)
            return false;
        return isFailure ? packEntry.statusToken == failedToken : true;
    });
    pack.entries.push_back(PackEntryFromMetadataJson(
        metadata,
        isFailure ? std::vector<uint8_t> {} : blob,
        entry.imagePath.generic_string()));

    std::optional<std::string> droppedCacheKey;
    std::string droppedImagePath;
    if (status == AssetThumbnailCacheStatus::Fresh)
    {
        const auto rotation = ApplyPackPresentationRotation(
            pack.presentations,
            presentationKey,
            entry.cacheKey,
            metadataRequest.requestRevision,
            metadataRequest.requestSessionId);
        droppedCacheKey = rotation.droppedCacheKey;
        if (droppedCacheKey.has_value())
            droppedImagePath = RemovePackEntriesForCacheKey(pack.entries, *droppedCacheKey);
    }

    if (!StoreThumbnailPack(
            metadataRequest.projectRoot,
            CacheRoot(metadataRequest),
            entry.metadataPath,
            pack.entries,
            pack.presentations))
    {
        return false;
    }

    if (blobFromStagingFile)
    {
        std::error_code removeError;
        std::filesystem::remove(entry.imagePath, removeError);
    }

    if (droppedCacheKey.has_value() && !droppedImagePath.empty())
    {
        RemoveThumbnailEntryFiles(
            metadataRequest.projectRoot,
            CacheRoot(metadataRequest),
            std::filesystem::path(droppedImagePath));
    }
    return true;
}

}

bool ClearAssetThumbnailCacheFailureMetadata(
    const AssetThumbnailRequest& metadataRequest,
    const AssetThumbnailCacheEntry& entry)
{
    std::unique_lock<std::shared_mutex> maintenanceLock(CacheMaintenanceMutex());
    if (!AreCacheEntryPathsContained(
            metadataRequest.projectRoot,
            CacheRoot(metadataRequest),
            entry))
    {
        return false;
    }

    return RemoveFailureMetadataForEntry(metadataRequest, entry);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void ResetAssetThumbnailCacheCanonicalPathAttemptCountForTesting()
{
    g_canonicalPathAttemptCountForTesting.store(0u, std::memory_order_relaxed);
}

size_t GetAssetThumbnailCacheCanonicalPathAttemptCountForTesting()
{
    return g_canonicalPathAttemptCountForTesting.load(std::memory_order_relaxed);
}

void ResetAssetThumbnailCacheContainmentStampAttemptCountForTesting()
{
    g_containmentStampAttemptCountForTesting.store(0u, std::memory_order_relaxed);
}

size_t GetAssetThumbnailCacheContainmentStampAttemptCountForTesting()
{
    return g_containmentStampAttemptCountForTesting.load(std::memory_order_relaxed);
}

void ResetAssetThumbnailCacheMetadataFileLoadCountForTesting()
{
    g_metadataFileLoadCountForTesting.store(0u, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(MetadataCacheMutex());
    ++g_packCacheRevision;
    PackCache().clear();
}

size_t GetAssetThumbnailCacheMetadataFileLoadCountForTesting()
{
    return g_metadataFileLoadCountForTesting.load(std::memory_order_relaxed);
}

size_t GetAssetThumbnailCacheMetadataCacheEntryCountForTesting()
{
    std::lock_guard<std::mutex> lock(MetadataCacheMutex());
    return PackCache().size();
}

void ResetAssetThumbnailCacheEvaluationCountForTesting()
{
    g_cacheEvaluationCountForTesting.store(0u, std::memory_order_relaxed);
}

size_t GetAssetThumbnailCacheEvaluationCountForTesting()
{
    return g_cacheEvaluationCountForTesting.load(std::memory_order_relaxed);
}
#endif

std::string BuildAssetThumbnailCacheKey(
    std::vector<std::string> parts,
    const std::vector<AssetThumbnailFreshnessInput>& freshnessInputs)
{
    parts.reserve(parts.size() + freshnessInputs.size() * 2u);
    for (const auto& input : SortedFreshnessInputs(freshnessInputs))
    {
        parts.push_back(input.name);
        parts.push_back(input.stamp);
    }
    return HashParts(parts);
}

std::string BuildAssetThumbnailCacheKey(const AssetThumbnailRequest& request)
{
    return BuildAssetThumbnailCacheKey(
        BuildAssetThumbnailCommonKeyParts(request),
        request.freshnessInputs);
}

std::string BuildAssetThumbnailPresentationKey(const AssetThumbnailRequest& request)
{
    if (!request.presentationKey.empty())
        return request.presentationKey;
    return HashParts(BuildAssetThumbnailPresentationKeyParts(request));
}

std::optional<AssetThumbnailPresentationIndex> ReadAssetThumbnailPresentationIndex(
    const AssetThumbnailRequest& request)
{
    if (request.projectRoot.empty() || !request.assetId.IsValid())
        return std::nullopt;

    const auto presentationKey = BuildAssetThumbnailPresentationKey(request);
    auto read = ReadPresentationIndexForRequest(request);
    if (!read.index.has_value() || !read.hadInvalidEntries)
        return read.index;

    // A cache cleaner or an interrupted old build may leave the raw index
    // pointing at a missing generation. Repair the index on read so future
    // processes cannot repeatedly rediscover a dangling current/previous.
    std::unique_lock<std::shared_mutex> maintenanceLock(CacheMaintenanceMutex());
    read = ReadPresentationIndexForRequest(request);
    if (!read.index.has_value() || !read.hadInvalidEntries)
        return read.index;

    if (read.fromPack)
    {
        AssetThumbnailPackSnapshot pack;
        if (ReadAssetThumbnailPack(
                PackPathForRequest(request), pack.entries, pack.presentations, true))
        {
            for (auto& record : pack.presentations)
            {
                if (record.presentationKey != presentationKey)
                    continue;
                record.currentCacheKey =
                    read.index->current.has_value() ? read.index->current->cacheKey : "";
                record.previousCacheKey =
                    read.index->previous.has_value() ? read.index->previous->cacheKey : "";
            }
            (void)StoreThumbnailPack(
                request.projectRoot,
                CacheRoot(request),
                PackPathForRequest(request),
                pack.entries,
                pack.presentations);
        }
        return read.index;
    }

    return read.index;
}

bool CommitAssetThumbnailPresentationLocked(
    const AssetThumbnailRequest& request,
    const AssetThumbnailCacheEntry& canonicalEntry,
    const uint64_t requestRevision)
{
    if (request.projectRoot.empty() || !request.assetId.IsValid() ||
        canonicalEntry.cacheKey.empty() || canonicalEntry.imagePath.empty())
    {
        return false;
    }

    const auto presentationKey = BuildAssetThumbnailPresentationKey(request);
    const auto packPath = PackPathForRequest(request);
    if (!IsPackPathContained(request.projectRoot, packPath) ||
        !AreCacheEntryPathsContained(request.projectRoot, CacheRoot(request), canonicalEntry))
    {
        return false;
    }

    // Keep the revision check and the pack replacement under the same
    // per-presentation lock. Without this, two background writers can both
    // observe the same committed revision and the older result can win the
    // final replace despite the CAS check below.
    auto& presentationWriteMutex = CacheWriteMutexForKey(presentationKey);
    std::lock_guard<std::mutex> presentationWriteLock(presentationWriteMutex);
    auto& candidateWriteMutex = CacheWriteMutexForKey(canonicalEntry.cacheKey);
    std::unique_lock<std::mutex> candidateWriteLock(candidateWriteMutex, std::defer_lock);
    if (&candidateWriteMutex != &presentationWriteMutex)
        candidateWriteLock.lock();

    AssetThumbnailPackSnapshot pack;
    (void)ReadAssetThumbnailPack(packPath, pack.entries, pack.presentations, true);

    const auto freshToken =
        AssetThumbnailCacheStatusStorageToken(AssetThumbnailCacheStatus::Fresh);
    size_t candidateIndex = pack.entries.size();
    for (size_t index = 0u; index < pack.entries.size(); ++index)
    {
        const auto& packEntry = pack.entries[index];
        if (packEntry.cacheKey == canonicalEntry.cacheKey &&
            packEntry.statusToken == freshToken &&
            packEntry.presentationKey == presentationKey)
        {
            candidateIndex = index;
            break;
        }
    }
    const bool candidateValid = candidateIndex < pack.entries.size() &&
        BuildPackPresentationEntry(
            request, packPath, pack.entries[candidateIndex], presentationKey).has_value();
    if (!candidateValid)
        return false;

    if (const auto existing = ReadPresentationIndexForRequest(request);
        existing.index.has_value())
    {
        const bool sameRequestSession =
            existing.index->committedSessionId == request.requestSessionId;
        if (sameRequestSession &&
            (existing.index->committedRevision > requestRevision ||
            (existing.index->committedRevision == requestRevision &&
                existing.index->current.has_value() &&
                existing.index->current->cacheKey != canonicalEntry.cacheKey)))
        {
            return false;
        }
    }

    const auto rotation = ApplyPackPresentationRotation(
        pack.presentations,
        presentationKey,
        canonicalEntry.cacheKey,
        requestRevision,
        request.requestSessionId);
    std::string droppedImagePath;
    if (rotation.droppedCacheKey.has_value())
        droppedImagePath = RemovePackEntriesForCacheKey(pack.entries, *rotation.droppedCacheKey);

    if (!StoreThumbnailPack(
            request.projectRoot,
            CacheRoot(request),
            packPath,
            pack.entries,
            pack.presentations))
        return false;

    if (rotation.droppedCacheKey.has_value() && !droppedImagePath.empty())
    {
        RemoveThumbnailEntryFiles(
            request.projectRoot,
            CacheRoot(request),
            std::filesystem::path(droppedImagePath));
    }
    return true;
}

bool CommitAssetThumbnailPresentation(
    const AssetThumbnailRequest& request,
    const AssetThumbnailCacheEntry& canonicalEntry,
    const uint64_t requestRevision)
{
    std::shared_lock<std::shared_mutex> maintenanceLock(CacheMaintenanceMutex());
    return CommitAssetThumbnailPresentationLocked(
        request,
        canonicalEntry,
        requestRevision);
}

bool DiscardUnreferencedAssetThumbnailCacheCandidate(
    const AssetThumbnailRequest& request,
    const AssetThumbnailCacheEntry& candidate)
{
    std::unique_lock<std::shared_mutex> maintenanceLock(CacheMaintenanceMutex());
    if (request.projectRoot.empty() || !request.assetId.IsValid() ||
        candidate.cacheKey.empty() || candidate.imagePath.empty() ||
        !AreCacheEntryPathsContained(
            request.projectRoot,
            CacheRoot(request),
            candidate))
    {
        return false;
    }

    const auto presentationKey = BuildAssetThumbnailPresentationKey(request);
    const auto packPath = PackPathForRequest(request);
    if (!IsPackPathContained(request.projectRoot, packPath))
        return false;

    // Serialize the reference check with presentation commits, then serialize
    // removal with writers for this cache key. The existing commit path uses
    // the same order (presentation stripe before the pack replacement), so a
    // candidate cannot be deleted after another writer makes it current or
    // previous.
    auto& presentationWriteMutex = CacheWriteMutexForKey(presentationKey);
    std::unique_lock<std::mutex> presentationWriteLock(presentationWriteMutex);
    auto& candidateWriteMutex = CacheWriteMutexForKey(candidate.cacheKey);
    std::unique_lock<std::mutex> candidateWriteLock(candidateWriteMutex, std::defer_lock);
    if (&candidateWriteMutex != &presentationWriteMutex)
        candidateWriteLock.lock();

    const auto read = ReadPresentationIndexForRequest(request);
    const auto referencesCandidate = [&candidate](
        const std::optional<AssetThumbnailPresentationIndexEntry>& entry)
    {
        return entry.has_value() &&
            (entry->cacheKey == candidate.cacheKey ||
                NormalizePath(entry->imagePath) == NormalizePath(candidate.imagePath));
    };
    if (read.index.has_value() &&
        (referencesCandidate(read.index->current) || referencesCandidate(read.index->previous)))
    {
        return false;
    }

    AssetThumbnailPackSnapshot pack;
    if (ReadAssetThumbnailPack(packPath, pack.entries, pack.presentations, true))
    {
        const size_t before = pack.entries.size();
        (void)RemovePackEntriesForCacheKey(pack.entries, candidate.cacheKey);
        std::erase_if(pack.presentations, [&](const AssetThumbnailPackPresentation& record) {
            return record.presentationKey == presentationKey &&
                (record.currentCacheKey == candidate.cacheKey ||
                    record.previousCacheKey == candidate.cacheKey);
        });
        if (pack.entries.size() != before)
        {
            if (pack.entries.empty() && pack.presentations.empty())
            {
                std::error_code error;
                (void)NLS::Core::GetFileSystem().Delete(packPath.string(), /*recurse=*/false);
                InvalidatePackCacheEntry(packPath);
            }
            else
            {
                (void)StoreThumbnailPack(
                    request.projectRoot,
                    CacheRoot(request),
                    packPath,
                    pack.entries,
                    pack.presentations);
            }
        }
    }

    RemoveThumbnailEntryFiles(request.projectRoot, CacheRoot(request), candidate.imagePath);
    // A missing candidate is already in the desired state. Returning true
    // means the reference check completed and the candidate was safe to drop.
    return true;
}

bool RemoveAssetThumbnailPresentation(const AssetThumbnailRequest& request)
{
    std::unique_lock<std::shared_mutex> maintenanceLock(CacheMaintenanceMutex());
    if (request.projectRoot.empty() || !request.assetId.IsValid())
        return false;

    const auto presentationKey = BuildAssetThumbnailPresentationKey(request);
    const auto packPath = PackPathForRequest(request);
    auto& writeMutex = CacheWriteMutexForKey(presentationKey);
    std::lock_guard<std::mutex> writeLock(writeMutex);

    std::vector<std::filesystem::path> paths;
    std::vector<std::string> generationCacheKeys;
    const auto addPath = [&](const std::filesystem::path& path)
    {
        if (!path.empty() && IsCacheCandidateContained(
                request.projectRoot,
                CacheRoot(request),
                path))
        {
            paths.push_back(NormalizePath(path));
        }
    };
    const auto addEntryFiles = [&](const std::filesystem::path& imagePath)
    {
        addPath(imagePath);
    };
    const auto addGeneration = [&](const AssetThumbnailPresentationIndexEntry& entry)
    {
        generationCacheKeys.push_back(entry.cacheKey);
        addEntryFiles(entry.imagePath);
    };

    if (const auto read = ReadPresentationIndexForRequest(request);
        read.index.has_value())
    {
        if (read.index->current.has_value())
            addGeneration(*read.index->current);
        if (read.index->previous.has_value())
            addGeneration(*read.index->previous);
    }
    if (const auto currentEntry = ResolveAssetThumbnailCacheEntry(request);
        currentEntry.has_value())
    {
        generationCacheKeys.push_back(currentEntry->cacheKey);
        addEntryFiles(currentEntry->imagePath);
    }

    bool removed = false;
    AssetThumbnailPackSnapshot pack;
    if (ReadAssetThumbnailPack(packPath, pack.entries, pack.presentations, true))
    {
        const size_t before = pack.entries.size();
        const size_t beforePresentations = pack.presentations.size();
        for (const auto& cacheKey : generationCacheKeys)
            (void)RemovePackEntriesForCacheKey(pack.entries, cacheKey);
        std::erase_if(pack.presentations, [&](const AssetThumbnailPackPresentation& record) {
            return record.presentationKey == presentationKey;
        });
        if (pack.entries.size() != before ||
            pack.presentations.size() != beforePresentations)
        {
            if (pack.entries.empty() && pack.presentations.empty())
            {
                if (NLS::Core::GetFileSystem().Delete(packPath.string(), /*recurse=*/false))
                    removed = true;
                InvalidatePackCacheEntry(packPath);
            }
            else if (StoreThumbnailPack(
                    request.projectRoot,
                    CacheRoot(request),
                    packPath,
                    pack.entries,
                    pack.presentations))
            {
                removed = true;
            }
        }
    }

    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    for (const auto& path : paths)
    {
        std::error_code error;
        if (NLS::Core::GetFileSystem().Delete(path.string(), /*recurse=*/false))
            removed = true;
        InvalidatePackCacheEntry(path);
    }
    return removed;
}

size_t RemoveAssetThumbnailCachesForSourcePath(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& requestedCacheRoot,
    const std::string& sourceAssetPath,
    const bool includeDescendants)
{
    std::unique_lock<std::shared_mutex> maintenanceLock(CacheMaintenanceMutex());
    if (projectRoot.empty() || sourceAssetPath.empty())
        return 0u;

    const auto cacheRoot = requestedCacheRoot.empty()
        ? CacheRoot(projectRoot)
        : NormalizePath(requestedCacheRoot);
    CanonicalPathCache containmentCache;
    if (!IsCacheRootPhysicallyInsideProject(projectRoot, cacheRoot, containmentCache))
        return 0u;

    const auto normalizedSource = NormalizeEditorAssetPath(sourceAssetPath);
    const auto matchesSource = [&](const std::string& candidate)
    {
        const auto normalizedCandidate = NormalizeEditorAssetPath(candidate);
        if (normalizedCandidate == normalizedSource)
            return true;
        if (!includeDescendants || normalizedSource.empty())
            return false;
        const auto prefix = normalizedSource.back() == '/'
            ? normalizedSource
            : normalizedSource + "/";
        return normalizedCandidate.rfind(prefix, 0u) == 0u;
    };

    std::error_code error;
    if (!NLS::Core::FilesystemQuery::Exists(cacheRoot).value &&
        !NLS::Core::FilesystemQuery::Exists(
            NormalizePath(projectRoot) / "Library" / "Artifacts").value)
        return 0u;

    std::unordered_set<std::string> pathsToRemove;
    const auto addPath = [&](const std::filesystem::path& path)
    {
        if (path.empty() || !IsCacheCandidateContained(projectRoot, cacheRoot, path))
            return;
        pathsToRemove.insert(NormalizePath(path).generic_string());
    };

    struct PackRemoval
    {
        std::filesystem::path path;
        std::unordered_set<std::string> cacheKeys;
    };
    std::vector<PackRemoval> packRemovals;
    std::error_code packError;
    const std::vector<std::filesystem::path> packScanRoots {
        cacheRoot / "packs",
        NormalizePath(projectRoot) / "Library" / "Artifacts"
    };
    for (const auto& scanRoot : packScanRoots)
    for (std::filesystem::recursive_directory_iterator iterator(scanRoot, packError), end;
         iterator != end;
         iterator.increment(packError))
    {
        if (packError)
        {
            packError.clear();
            continue;
        }
        const auto packPath = NormalizePath(iterator->path());
        if (packPath.extension() != ".info" ||
            !iterator->is_regular_file(packError) || packError)
        {
            packError.clear();
            continue;
        }
        const auto loaded = LoadPackCached(packPath);
        if (!loaded)
            continue;
        PackRemoval removal;
        removal.path = packPath;
        for (const auto& packEntry : loaded->entries)
        {
            if (!matchesSource(packEntry.sourceAssetPath))
                continue;
            removal.cacheKeys.insert(packEntry.cacheKey);
            addPath(std::filesystem::path(packEntry.imagePath));
        }
        if (!removal.cacheKeys.empty())
            packRemovals.push_back(std::move(removal));
    }

    size_t packRemovedCount = 0u;
    for (const auto& removal : packRemovals)
    {
        AssetThumbnailPackSnapshot pack;
        if (!ReadAssetThumbnailPack(removal.path, pack.entries, pack.presentations, true))
            continue;
        const size_t before = pack.entries.size();
        for (const auto& cacheKey : removal.cacheKeys)
            (void)RemovePackEntriesForCacheKey(pack.entries, cacheKey);
        std::erase_if(pack.presentations, [&](const AssetThumbnailPackPresentation& record) {
            return removal.cacheKeys.find(record.currentCacheKey) != removal.cacheKeys.end() ||
                removal.cacheKeys.find(record.previousCacheKey) != removal.cacheKeys.end();
        });
        if (pack.entries.size() == before)
            continue;
        if (pack.entries.empty() && pack.presentations.empty())
        {
            if (NLS::Core::GetFileSystem().Delete(removal.path.string(), /*recurse=*/false))
                ++packRemovedCount;
            InvalidatePackCacheEntry(removal.path);
        }
        else
        {
            (void)StoreThumbnailPack(
                projectRoot, cacheRoot, removal.path, pack.entries, pack.presentations);
        }
    }

    size_t removedCount = 0u;
    for (const auto& stringPath : pathsToRemove)
    {
        const auto path = std::filesystem::path(stringPath);
        std::error_code removeError;
        if (NLS::Core::GetFileSystem().Delete(path.string(), /*recurse=*/false))
            ++removedCount;
        InvalidatePackCacheEntry(path);
    }
    return removedCount + packRemovedCount;
}

std::optional<AssetThumbnailCacheEntry> BuildAssetThumbnailCacheEntryUnchecked(
    const AssetThumbnailRequest& request)
{
    if (request.projectRoot.empty() || !request.assetId.IsValid())
        return std::nullopt;

    auto commonParts = BuildAssetThumbnailCommonKeyParts(request);
    const auto stableKey = BuildAssetThumbnailStablePathKey(commonParts);
    const auto root = CacheRoot(request);
    AssetThumbnailCacheEntry entry;
    entry.cacheKey = BuildAssetThumbnailCacheKey(std::move(commonParts), request.freshnessInputs);
    entry.metadataPath = PackPathForRequest(request);
    entry.imagePath = std::filesystem::path(
        entry.metadataPath.generic_string() + "#" + entry.cacheKey);
    return entry;
}

std::optional<AssetThumbnailCacheEntry> ResolveAssetThumbnailCacheEntryPathForRead(
    const AssetThumbnailRequest& request)
{
    const auto telemetryPath = ThumbnailTelemetryPathForRequest(request);
    auto telemetryBegin = std::chrono::steady_clock::now();
    auto entry = BuildAssetThumbnailCacheEntryUnchecked(request);
    RecordThumbnailCacheTelemetry(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateResolveEntryBuild,
        telemetryBegin,
        telemetryPath);
    if (!entry.has_value())
        return std::nullopt;

    if (!AreCacheEntryPathsLexicallyContained(request.projectRoot, CacheRoot(request), *entry))
        return std::nullopt;
    return entry;
}

std::optional<AssetThumbnailCacheEntry> ResolveAssetThumbnailCacheEntryForRead(
    const AssetThumbnailRequest& request)
{
    auto entry = ResolveAssetThumbnailCacheEntryPathForRead(request);
    if (!entry.has_value())
        return std::nullopt;

    const auto telemetryPath = ThumbnailTelemetryPathForRequest(request);
    if (!AreCacheEntryPathsContainedCachedForRead(
            request.projectRoot,
            CacheRoot(request),
            *entry,
            telemetryPath))
    {
        return std::nullopt;
    }
    return entry;
}

std::optional<AssetThumbnailCacheEntry> ResolveAssetThumbnailCacheEntry(
    const AssetThumbnailRequest& request)
{
    auto entry = BuildAssetThumbnailCacheEntryUnchecked(request);
    if (!entry.has_value())
        return std::nullopt;

    if (!AreCacheEntryPathsContained(request.projectRoot, CacheRoot(request), *entry))
    {
        return std::nullopt;
    }
    return entry;
}

bool IsAssetThumbnailCachePathContained(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& candidate)
{
    if (projectRoot.empty() || candidate.empty())
        return false;

    return IsCacheCandidateContained(projectRoot, candidate);
}

const std::array<AssetThumbnailCacheStatus, kAssetThumbnailCacheStatusCount>& AssetThumbnailCacheStatusValues()
{
    static const std::array<AssetThumbnailCacheStatus, kAssetThumbnailCacheStatusCount> values = []
    {
        std::array<AssetThumbnailCacheStatus, kAssetThumbnailCacheStatusCount> result {};
        for (size_t index = 0u; index < kAssetThumbnailCacheStatusDescriptors.size(); ++index)
            result[index] = kAssetThumbnailCacheStatusDescriptors[index].status;
        return result;
    }();
    return values;
}

const char* AssetThumbnailCacheStatusStorageToken(const AssetThumbnailCacheStatus status)
{
    const auto index = static_cast<size_t>(status);
    if (index >= kAssetThumbnailCacheStatusCount)
        return "invalid";

    for (const auto& descriptor : kAssetThumbnailCacheStatusDescriptors)
    {
        if (descriptor.status == status)
            return descriptor.token;
    }
    return "invalid";
}

std::optional<AssetThumbnailCacheStatus> AssetThumbnailCacheStatusFromStorageToken(
    const std::string& value)
{
    for (const auto& descriptor : kAssetThumbnailCacheStatusDescriptors)
    {
        if (value == descriptor.token)
            return descriptor.status;
    }
    return std::nullopt;
}

AssetThumbnailCacheEvaluation EvaluateAssetThumbnailCache(
    const AssetThumbnailRequest& request,
    const AssetThumbnailCacheIntegrityMode integrityMode)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    g_cacheEvaluationCountForTesting.fetch_add(1u, std::memory_order_relaxed);
#endif
    AssetThumbnailCacheEvaluation result;
    auto telemetryBegin = std::chrono::steady_clock::now();
    result.entry = ResolveAssetThumbnailCacheEntryPathForRead(request);
    RecordThumbnailCacheEvaluationTelemetry(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateResolveEntry,
        telemetryBegin,
        request);
    if (!result.entry.has_value())
    {
        result.diagnostic = "thumbnail-cache-path-invalid";
        return result;
    }

    telemetryBegin = std::chrono::steady_clock::now();
    const auto pack = LoadPackCached(result.entry->metadataPath);
    RecordThumbnailCacheEvaluationTelemetry(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateMetadataStat,
        telemetryBegin,
        request);
    if (!pack)
        return result;

    if (!AreCacheEntryPathsContainedCachedForRead(
            request.projectRoot,
            CacheRoot(request),
            *result.entry,
            ThumbnailTelemetryPathForRequest(request)))
    {
        result.entry.reset();
        result.diagnostic = "thumbnail-cache-path-invalid";
        return result;
    }

    telemetryBegin = std::chrono::steady_clock::now();
    const auto match = FindThumbnailPackEntries(*pack, result.entry->cacheKey);
    RecordThumbnailCacheEvaluationTelemetry(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateImageStat,
        telemetryBegin,
        request);

    // A failed refresh takes precedence over its still-displayable canonical image.
    if (!match.failure && integrityMode == AssetThumbnailCacheIntegrityMode::Fast && match.hasImage)
    {
        result.status = AssetThumbnailCacheStatus::Fresh;
        return result;
    }
    const auto* selected = match.failure ? match.failure : match.canonical;
    if (!selected)
        return result;
    telemetryBegin = std::chrono::steady_clock::now();
    const auto metadata = PackEntryToMetadataJson(*selected);
    RecordThumbnailCacheEvaluationTelemetry(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateMetadataLoad,
        telemetryBegin,
        request,
        static_cast<size_t>(FileSizeOrZero(result.entry->metadataPath)));

    result.status = AssetThumbnailCacheStatusFromStorageToken(selected->statusToken).value_or(AssetThumbnailCacheStatus::Missing);
    result.diagnostic = selected->diagnostic;
    if (result.status == AssetThumbnailCacheStatus::Fresh || result.status == AssetThumbnailCacheStatus::Failed)
    {
        telemetryBegin = std::chrono::steady_clock::now();
        const bool freshnessCurrent = MetadataFreshnessInputsAreCurrent(request, metadata);
        result.freshnessCurrent = freshnessCurrent;
        RecordThumbnailCacheEvaluationTelemetry(
            NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateFreshness,
            telemetryBegin,
            request,
            request.freshnessInputs.size());
        if (!freshnessCurrent)
        {
            result.status = AssetThumbnailCacheStatus::Stale;
            result.diagnostic = "thumbnail-cache-freshness-stale";
            return result;
        }
    }

    if (result.status == AssetThumbnailCacheStatus::Failed)
        return result;

    if (!match.hasImage)
    {
        result.status = AssetThumbnailCacheStatus::Missing;
        result.diagnostic.clear();
        return result;
    }

    if (result.status == AssetThumbnailCacheStatus::Fresh)
    {
        telemetryBegin = std::chrono::steady_clock::now();
        std::vector<uint8_t> blob;
        const bool read = ReadAssetThumbnailPackEntryBlob(result.entry->metadataPath, result.entry->cacheKey, blob);
        const bool hashMatches = read && blob.size() == selected->imageSize && HashBytesForStorage(blob) == selected->imageHash;
        const bool imageValid = hashMatches && HasValidPngHeaderBytes(blob.data(), blob.size(), request.requestedSize);
        RecordThumbnailCacheEvaluationTelemetry(
            NLS::Core::ArtifactLoadTelemetryStage::ThumbnailCacheEvaluateImageValidate,
            telemetryBegin,
            request);
        if (!imageValid)
        {
            result.status = AssetThumbnailCacheStatus::Stale;
            result.diagnostic = "thumbnail-cache-image-invalid";
            return result;
        }
    }

    if (result.status == AssetThumbnailCacheStatus::Missing ||
        result.status == AssetThumbnailCacheStatus::Stale)
    {
        result.status = AssetThumbnailCacheStatus::Stale;
    }
    return result;
}

bool WriteAssetThumbnailCacheMetadata(
    const AssetThumbnailRequest& request,
    const AssetThumbnailCacheStatus status,
    const std::string& diagnostic)
{
    const auto entry = ResolveAssetThumbnailCacheEntry(request);
    if (!entry.has_value())
        return false;
    return WriteAssetThumbnailCacheMetadataForEntry(request, *entry, status, diagnostic);
}

bool WriteAssetThumbnailCacheMetadata(
    const AssetThumbnailRequest& metadataRequest,
    const AssetThumbnailCacheEntry& entry,
    const AssetThumbnailCacheStatus status,
    const std::string& diagnostic)
{
    if (!AreCacheEntryPathsContained(
            metadataRequest.projectRoot,
            CacheRoot(metadataRequest),
            entry))
        return false;
    return WriteAssetThumbnailCacheMetadataForEntry(metadataRequest, entry, status, diagnostic, nullptr);
}

bool WriteFreshAssetThumbnailPackEntry(
    const AssetThumbnailRequest& metadataRequest,
    const AssetThumbnailCacheEntry& entry,
    const std::vector<uint8_t>& pngBlob)
{
    return WriteAssetThumbnailCacheMetadataForEntry(
        metadataRequest, entry, AssetThumbnailCacheStatus::Fresh, {}, &pngBlob);
}

bool HasAssetThumbnailPackEntry(
    const std::filesystem::path& packPath,
    const std::string& cacheKey)
{
    const auto loaded = LoadPackCached(packPath);
    return loaded && FindThumbnailPackEntries(*loaded, cacheKey).hasImage;
}

bool ReadAssetThumbnailPackEntryBlob(
    const std::filesystem::path& packPath,
    const std::string& cacheKey,
    std::vector<uint8_t>& blobOut)
{
    const auto fresh = AssetThumbnailCacheStatusStorageToken(AssetThumbnailCacheStatus::Fresh);
    const auto key = MetadataCacheKey(packPath);
    std::shared_ptr<const AssetThumbnailPackSnapshot> snapshot;
    {
        std::lock_guard lock(MetadataCacheMutex());
        if (const auto it = PackCache().find(key); it != PackCache().end())
            snapshot = it->second.snapshot;
    }
    return ReadAssetThumbnailPackImage(packPath, cacheKey, fresh, blobOut, snapshot.get());
}


bool WriteAssetThumbnailCacheFile(
    const AssetThumbnailRequest& request,
    const std::filesystem::path& path,
    const std::vector<uint8_t>& bytes)
{
    const auto entry = ResolveAssetThumbnailCacheEntry(request);
    if (!entry.has_value())
    {
        return false;
    }
    return WriteAssetThumbnailCacheFileForEntry(
        request.projectRoot,
        CacheRoot(request),
        *entry,
        path,
        bytes);
}

AssetThumbnailDiskCachePruneResult PruneAssetThumbnailDiskCache(
    const std::filesystem::path& projectRoot,
    const AssetThumbnailDiskCachePruneOptions& options)
{
    std::unique_lock<std::shared_mutex> maintenanceLock(CacheMaintenanceMutex());
    AssetThumbnailDiskCachePruneResult result;
    if (projectRoot.empty())
        return result;

    const auto root = CacheRoot(projectRoot);
    if (!IsCacheRootPhysicallyInsideProject(projectRoot))
        return result;

    std::error_code error;
    const auto artifactsRoot = NormalizePath(projectRoot) / "Library" / "Artifacts";
    if (!NLS::Core::FilesystemQuery::Exists(root).value &&
        !NLS::Core::FilesystemQuery::Exists(artifactsRoot).value)
        return result;

    std::vector<std::filesystem::path> packPaths;
    const std::vector<std::filesystem::path> packScanRoots {
        root / "packs",
        NormalizePath(projectRoot) / "Library" / "Artifacts"
    };
    for (const auto& scanRoot : packScanRoots)
    for (std::filesystem::recursive_directory_iterator iterator(scanRoot, error), end;
         iterator != end;
         iterator.increment(error))
    {
        if (error)
        {
            error.clear();
            continue;
        }
        if (iterator->path().extension() != ".info" ||
            !iterator->is_regular_file(error) || error)
        {
            error.clear();
            continue;
        }
        packPaths.push_back(NormalizePath(iterator->path()));
    }

    // Presentation current/previous are a durability contract, not ordinary
    // LRU entries. Keep both generations protected even when the disk budget
    // is exceeded; otherwise pruning can create a dangling presentation.
    std::unordered_set<std::string> protectedPackCacheKeys;
    std::vector<DiskCachePruneEntry> entries;
    for (const auto& packPath : packPaths)
    {
        if (!IsPackPathContained(projectRoot, packPath))
            continue;
        const auto loaded = LoadPackCached(packPath);
        if (!loaded)
            continue;
        for (const auto& record : loaded->presentations)
        {
            if (!record.currentCacheKey.empty())
                protectedPackCacheKeys.insert(record.currentCacheKey);
            if (!record.previousCacheKey.empty())
                protectedPackCacheKeys.insert(record.previousCacheKey);
        }

        std::error_code timeError;
        const auto packTime = std::filesystem::last_write_time(packPath, timeError);
        std::unordered_map<std::string, size_t> unitIndexByCacheKey;
        for (const auto& packEntry : loaded->entries)
        {
            const auto found = unitIndexByCacheKey.find(packEntry.cacheKey);
            if (found == unitIndexByCacheKey.end())
            {
                DiskCachePruneEntry unit;
                unit.packPath = packPath;
                unit.cacheKey = packEntry.cacheKey;
                unit.imagePath = NormalizePath(std::filesystem::path(packEntry.imagePath));
                unit.lastWriteTime = timeError
                    ? std::filesystem::file_time_type::min()
                    : packTime;
                unit.byteSize = packEntry.imageSize + FileSizeOrZero(unit.imagePath);
                unitIndexByCacheKey.emplace(packEntry.cacheKey, entries.size());
                entries.push_back(std::move(unit));
            }
            else
            {
                entries[found->second].byteSize += packEntry.imageSize;
            }
        }
    }
    for (auto& entry : entries)
    {
        entry.protectedByPresentation =
            protectedPackCacheKeys.find(entry.cacheKey) != protectedPackCacheKeys.end();
    }

    std::sort(
        entries.begin(),
        entries.end(),
        [](const DiskCachePruneEntry& left, const DiskCachePruneEntry& right)
        {
            if (left.lastWriteTime != right.lastWriteTime)
                return left.lastWriteTime > right.lastWriteTime;
            const auto leftKey = left.packPath.generic_string() + "|" + left.cacheKey;
            const auto rightKey = right.packPath.generic_string() + "|" + right.cacheKey;
            return leftKey > rightKey;
        });

    result.scannedEntries = entries.size();

    uint64_t retainedBytes = 0u;
    size_t retainedEntries = 0u;
    struct PackPruneRemoval
    {
        std::filesystem::path packPath;
        std::unordered_set<std::string> cacheKeys;
    };
    std::unordered_map<std::string, PackPruneRemoval> packRemovalsByPath;
    for (const auto& entry : entries)
    {
        if (entry.protectedByPresentation)
        {
            ++retainedEntries;
            retainedBytes += entry.byteSize;
            continue;
        }
        const bool withinEntryBudget = retainedEntries < options.maxEntries;
        const bool withinByteBudget =
            options.maxBytes == UINT64_MAX ||
            retainedBytes + entry.byteSize <= options.maxBytes;
        if (withinEntryBudget && withinByteBudget)
        {
            ++retainedEntries;
            retainedBytes += entry.byteSize;
            continue;
        }

        auto& removal = packRemovalsByPath[entry.packPath.generic_string()];
        removal.packPath = entry.packPath;
        removal.cacheKeys.insert(entry.cacheKey);
        RemoveThumbnailEntryFiles(projectRoot, root, entry.imagePath);
        ++result.removedEntries;
        result.removedBytes += entry.byteSize;
    }

    for (auto& [pathKey, removal] : packRemovalsByPath)
    {
        (void)pathKey;
        AssetThumbnailPackSnapshot pack;
        if (!ReadAssetThumbnailPack(removal.packPath, pack.entries, pack.presentations, true))
            continue;
        const size_t before = pack.entries.size();
        for (const auto& cacheKey : removal.cacheKeys)
            (void)RemovePackEntriesForCacheKey(pack.entries, cacheKey);
        std::erase_if(pack.presentations, [&](const AssetThumbnailPackPresentation& record) {
            return removal.cacheKeys.find(record.currentCacheKey) != removal.cacheKeys.end() ||
                removal.cacheKeys.find(record.previousCacheKey) != removal.cacheKeys.end();
        });
        if (pack.entries.empty() && pack.presentations.empty())
        {
            (void)NLS::Core::GetFileSystem().Delete(removal.packPath.string(), /*recurse=*/false);
            InvalidatePackCacheEntry(removal.packPath);
        }
        else if (pack.entries.size() != before)
        {
            (void)StoreThumbnailPack(
                projectRoot, root, removal.packPath, pack.entries, pack.presentations);
        }
    }

    // Single storage scheme: legacy per-entry JSON/index artifacts are
    // garbage-collected here instead of being read.
    for (std::filesystem::recursive_directory_iterator iterator(root, error), end;
         iterator != end;
         iterator.increment(error))
    {
        if (error)
        {
            error.clear();
            continue;
        }
        const auto path = NormalizePath(iterator->path());
        if (IsPathInside(path, root / "packs") ||
            !iterator->is_regular_file(error) || error)
        {
            error.clear();
            continue;
        }
        const auto extension = path.extension();
        if (extension != ".json" && extension != ".failure" && extension != ".png")
            continue;
        result.removedBytes += FileSizeOrZero(path);
        (void)NLS::Core::GetFileSystem().Delete(path.string(), /*recurse=*/false);
    }

    result.remainingEntries = retainedEntries;
    result.remainingBytes = retainedBytes;
    return result;
}
}
