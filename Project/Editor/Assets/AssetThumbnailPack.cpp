#include "Assets/AssetThumbnailPack.h"
#include "Guid.h"

#include <Json/json.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <functional>
#include <limits>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace NLS::Editor
{
namespace
{
// Pack layout:
//   [PNG blobs][image footers][preview footer][info buffer][info footer]
// Image footers are 24 bytes: int64 local id, 2x uint32 pad, uint32 size,
// uint32 offset. Both footers are 20 bytes: 16-byte magic plus one uint32.
constexpr char kPreviewMagic[] = "PreviewAssetData";
constexpr char kInfoMagic[] = "AssetInfo_______";
constexpr size_t kMagicSize = 16u;
constexpr size_t kImageFooterSize = 24u;
constexpr size_t kPreviewFooterSize = 20u;
constexpr size_t kInfoFooterSize = 20u;
constexpr uint32_t kMaxImages = 4096u;
constexpr uint32_t kFormatVersion = 2u;
// Bound the extra memory retained by the metadata cache for packs with many sub-assets.
constexpr size_t kMaxCachedMetadataBytes = 128u * 1024u;

#if defined(NLS_ENABLE_TEST_HOOKS)
thread_local size_t g_packParseCount = 0u;
#endif

uint64_t LocalIdForCacheKey(const std::string& cacheKey)
{
    uint64_t hash = 1469598103934665603ULL;
    for (const auto byte : cacheKey)
    {
        hash ^= static_cast<unsigned char>(byte);
        hash *= 1099511628211ULL;
    }
    return hash;
}

void AppendU32(std::vector<uint8_t>& out, const uint32_t value)
{
    std::array<uint8_t, 4u> bytes {};
    std::memcpy(bytes.data(), &value, sizeof(value));
    out.insert(out.end(), bytes.begin(), bytes.end());
}

void AppendI64(std::vector<uint8_t>& out, const int64_t value)
{
    std::array<uint8_t, 8u> bytes {};
    std::memcpy(bytes.data(), &value, sizeof(value));
    out.insert(out.end(), bytes.begin(), bytes.end());
}

uint32_t ReadU32At(const std::vector<uint8_t>& data, const size_t offset)
{
    uint32_t value = 0u;
    std::memcpy(&value, data.data() + offset, sizeof(value));
    return value;
}

int64_t ReadI64At(const std::vector<uint8_t>& data, const size_t offset)
{
    int64_t value = 0;
    std::memcpy(&value, data.data() + offset, sizeof(value));
    return value;
}

#ifdef _WIN32
// Windows may refuse to replace an open destination. Pack names are content hashes,
// so aliases of the parent directory must select the same lock.
std::shared_mutex& PackFileMutex(const std::filesystem::path& path)
{
    static std::array<std::shared_mutex, 128> stripes;
    auto name = path.filename().wstring();
    std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c)
                   { return static_cast<wchar_t>(std::towupper(c)); });
    return stripes[std::hash<std::wstring>{}(name) % stripes.size()];
}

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

bool ReplacePackFile(const std::filesystem::path& temporary, const std::filesystem::path& destination)
{
#ifdef _WIN32
    const std::unique_lock lock(PackFileMutex(destination));
    const BOOL replaced = MoveFileExW(
        ToLongWindowsPath(temporary).c_str(),
        ToLongWindowsPath(destination).c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    return replaced != 0;
#else
    std::error_code error;
    std::filesystem::rename(temporary, destination, error);
    return !error;
#endif
}

std::string JsonString(const nlohmann::json& object, const char* key)
{
    const auto found = object.find(key);
    if (found == object.end() || !found->is_string())
        return {};
    return found->get<std::string>();
}

uint64_t JsonUnsigned(const nlohmann::json& object, const char* key)
{
    const auto found = object.find(key);
    if (found == object.end() || !found->is_number_unsigned())
        return 0u;
    return found->get<uint64_t>();
}

struct PackImageRange
{
    uint32_t offset;
    uint32_t size;
};

struct PackDirectory
{
    nlohmann::json metadata;
    const AssetThumbnailPackSnapshot* matchingSnapshot = nullptr;
    std::unordered_map<int64_t, PackImageRange> images;
};

bool ReadPackRange(std::istream& input, const uint64_t offset, const size_t size, std::vector<uint8_t>& bytes)
{
    if (size > static_cast<uint64_t>((std::numeric_limits<std::streamsize>::max)()) || !input.seekg(static_cast<std::streamoff>(offset), std::ios::beg))
        return false;
    bytes.resize(size);
    if (size > 0 && !input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
    {
        bytes.clear();
        return false;
    }
    return true;
}

bool ReadPackDirectory(
    std::istream& input,
    PackDirectory& directory,
    const AssetThumbnailPackSnapshot* snapshot,
    std::vector<uint8_t>* encodedMetadata)
{
    if (!input.seekg(0, std::ios::end))
        return false;
    const std::streamoff length = input.tellg();
    if (length < static_cast<std::streamoff>(kInfoFooterSize + kPreviewFooterSize))
        return false;

    uint64_t position = static_cast<uint64_t>(length) - kInfoFooterSize;
    std::vector<uint8_t> bytes;
    if (!ReadPackRange(input, position, kInfoFooterSize, bytes) || std::memcmp(bytes.data(), kInfoMagic, kMagicSize) != 0)
        return false;
    const auto infoSize = ReadU32At(bytes, kMagicSize);
    if (infoSize == 0u || infoSize > position - kPreviewFooterSize)
        return false;
    position -= infoSize;
    const auto infoStart = position;
    position -= kPreviewFooterSize;
    if (!ReadPackRange(input, position, kPreviewFooterSize, bytes) || std::memcmp(bytes.data(), kPreviewMagic, kMagicSize) != 0)
        return false;
    const auto count = ReadU32At(bytes, kMagicSize);
    if (count > kMaxImages || count > position / kImageFooterSize)
        return false;
    const auto tableSize = kImageFooterSize * count;
    position -= tableSize;
    if (!ReadPackRange(input, position, tableSize, bytes))
        return false;

    directory.images.reserve(count);
    for (size_t record = 0u; record < tableSize; record += kImageFooterSize)
    {
        const auto id = ReadI64At(bytes, record);
        const auto size = ReadU32At(bytes, record + 16u);
        const auto offset = ReadU32At(bytes, record + 20u);
        if (size == 0u || offset > position || size > position - offset)
            return false;
        if (!directory.images.emplace(id, PackImageRange{offset, size}).second)
            return false;
    }

    if (!ReadPackRange(input, infoStart, infoSize, bytes))
        return false;
    // The size and write time can survive an atomic replacement. Only the open
    // stream's own footer supplies ranges, even when the JSON is identical.
    if (snapshot && snapshot->encodedMetadata == bytes)
    {
        directory.matchingSnapshot = snapshot;
        return true;
    }

#if defined(NLS_ENABLE_TEST_HOOKS)
    ++g_packParseCount;
#endif
    auto& root = directory.metadata;
    root = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, false);
    if (!root.is_object() || JsonUnsigned(root, "version") != kFormatVersion)
        return false;
    const auto entries = root.find("entries");
    if (entries == root.end() || !entries->is_array())
        return false;
    if (!std::all_of(entries->begin(), entries->end(), [](const auto& entry)
                     { return entry.is_object(); }))
        return false;
    if (encodedMetadata && bytes.size() <= kMaxCachedMetadataBytes)
        *encodedMetadata = std::move(bytes);
    return true;
}

bool ReadPackImage(
    std::istream& input,
    const std::string& cacheKey,
    const std::string_view statusToken,
    std::vector<uint8_t>& blob,
    const AssetThumbnailPackSnapshot* snapshot)
{
    blob.clear();
    PackDirectory directory;
    if (!ReadPackDirectory(input, directory, snapshot, nullptr))
        return false;
    const auto image = directory.images.find(static_cast<int64_t>(LocalIdForCacheKey(cacheKey)));
    if (image == directory.images.end())
        return false;
    if (const auto* cached = directory.matchingSnapshot)
    {
        const auto matches = [&](const auto& entry)
        {
            return entry.cacheKey == cacheKey && entry.statusToken == statusToken;
        };
        if (!std::any_of(cached->entries.begin(), cached->entries.end(), matches))
            return false;
    }
    else
    {
        const auto& entries = directory.metadata.at("entries");
        const auto matches = [&](const auto& item)
        {
            return JsonString(item, "cacheKey") == cacheKey && JsonString(item, "status") == statusToken;
        };
        if (!std::any_of(entries.begin(), entries.end(), matches))
            return false;
    }
    return ReadPackRange(input, image->second.offset, image->second.size, blob);
}
} // namespace

#if defined(NLS_ENABLE_TEST_HOOKS)
size_t GetThumbnailPackParseCountForTesting()
{
    return g_packParseCount;
}
#endif

bool ReadAssetThumbnailPackImage(
    std::istream& input,
    const std::string& cacheKey,
    const std::string_view statusToken,
    std::vector<uint8_t>& blob)
{
    return ReadPackImage(input, cacheKey, statusToken, blob, nullptr);
}

bool ReadAssetThumbnailPackImage(
    const std::filesystem::path& path,
    const std::string& cacheKey,
    const std::string_view statusToken,
    std::vector<uint8_t>& blob,
    const AssetThumbnailPackSnapshot* snapshot)
{
#ifdef _WIN32
    const std::shared_lock lock(PackFileMutex(path));
#endif
    std::ifstream input(path, std::ios::binary);
    return ReadPackImage(input, cacheKey, statusToken, blob, snapshot);
}

namespace
{
enum class PackReadMode
{
    Metadata,
    Images,
    Update
};

bool ReadPackFile(
    const std::filesystem::path& path,
    std::vector<AssetThumbnailPackEntry>& entries,
    std::vector<AssetThumbnailPackPresentation>& presentations,
    const PackReadMode mode,
    std::vector<uint8_t>* encodedMetadata = nullptr)
{
    if (encodedMetadata)
        encodedMetadata->clear();
    entries.clear();
    presentations.clear();
#ifdef _WIN32
    const std::shared_lock lock(PackFileMutex(path));
#endif
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        std::error_code error;
        return mode == PackReadMode::Update && !std::filesystem::exists(path, error) && !error;
    }
    PackDirectory directory;
    if (!ReadPackDirectory(input, directory, nullptr, encodedMetadata))
        return mode == PackReadMode::Update && !input.fail();
    const auto& root = directory.metadata;
    const auto entriesFound = root.find("entries");
    entries.reserve(entriesFound->size());
    for (const auto& item : *entriesFound)
    {
        AssetThumbnailPackEntry entry;
        entry.cacheKey = JsonString(item, "cacheKey");
        entry.presentationKey = JsonString(item, "presentationKey");
        entry.statusToken = JsonString(item, "status");
        entry.assetId = JsonString(item, "assetId");
        entry.sourceAssetPath = JsonString(item, "sourceAssetPath");
        entry.subAssetKey = JsonString(item, "subAssetKey");
        entry.artifactPath = JsonString(item, "artifactPath");
        entry.imagePath = JsonString(item, "imagePath");
        entry.thumbnailKind = static_cast<uint32_t>(JsonUnsigned(item, "thumbnailKind"));
        entry.requestedSize = static_cast<uint32_t>(JsonUnsigned(item, "requestedSize"));
        entry.previewRendererVersion = JsonString(item, "previewRendererVersion");
        entry.settingsFingerprint = JsonString(item, "settingsFingerprint");
        entry.dependencyStamp = JsonString(item, "dependencyStamp");
        entry.colorSpaceMode = JsonString(item, "colorSpaceMode");
        entry.hdrMode = JsonString(item, "hdrMode");
        entry.requestRevision = JsonUnsigned(item, "requestRevision");
        entry.requestSessionId = JsonUnsigned(item, "requestSessionId");
        entry.diagnostic = JsonString(item, "diagnostic");
        entry.imageSize = JsonUnsigned(item, "imageSize");
        entry.imageHash = JsonString(item, "imageHash");
        if (const auto inputs = item.find("freshnessInputs");
            inputs != item.end() && inputs->is_array())
        {
            for (const auto& inputItem : *inputs)
            {
                if (inputItem.is_object())
                {
                    entry.freshnessInputs.emplace_back(
                        JsonString(inputItem, "name"), JsonString(inputItem, "stamp"));
                }
            }
        }
        const auto localId = static_cast<int64_t>(LocalIdForCacheKey(entry.cacheKey));
        if (const auto image = directory.images.find(localId); image != directory.images.end())
        {
            entry.imageSize = image->second.size;
            if (mode != PackReadMode::Metadata && !ReadPackRange(input, image->second.offset, image->second.size, entry.blob))
            {
                entries.clear();
                return false;
            }
        }
        entries.push_back(std::move(entry));
    }

    if (const auto presentationsFound = root.find("presentations");
        presentationsFound != root.end() && presentationsFound->is_array())
    {
        presentations.reserve(presentationsFound->size());
        for (const auto& item : *presentationsFound)
        {
            if (!item.is_object())
                continue;
            AssetThumbnailPackPresentation presentation;
            presentation.presentationKey = JsonString(item, "presentationKey");
            presentation.currentCacheKey = JsonString(item, "currentCacheKey");
            presentation.previousCacheKey = JsonString(item, "previousCacheKey");
            presentation.committedRevision = JsonUnsigned(item, "committedRevision");
            presentation.committedSessionId = JsonUnsigned(item, "committedSessionId");
            presentations.push_back(std::move(presentation));
        }
    }
    return true;
}

} // namespace

bool ReadAssetThumbnailPack(
    const std::filesystem::path& path,
    std::vector<AssetThumbnailPackEntry>& entries,
    std::vector<AssetThumbnailPackPresentation>& presentations,
    const bool loadBlobs,
    std::vector<uint8_t>* encodedMetadata)
{
    return ReadPackFile(path, entries, presentations, loadBlobs ? PackReadMode::Images : PackReadMode::Metadata, encodedMetadata);
}

bool ReadAssetThumbnailPackForUpdate(
    const std::filesystem::path& path,
    std::vector<AssetThumbnailPackEntry>& entries,
    std::vector<AssetThumbnailPackPresentation>& presentations)
{
    return ReadPackFile(path, entries, presentations, PackReadMode::Update);
}

std::filesystem::path MakeThumbnailTemporaryPath(const std::filesystem::path& destination)
{
    // Adding a suffix to a content hash can exceed the native stream path limit.
    return destination.parent_path() / ("." + NLS::Guid::New().ToString() + ".tmp");
}

bool WriteAssetThumbnailPack(
    const std::filesystem::path& path,
    const std::vector<AssetThumbnailPackEntry>& entries,
    const std::vector<AssetThumbnailPackPresentation>& presentations)
{
    nlohmann::json root;
    root["version"] = kFormatVersion;
    root["entries"] = nlohmann::json::array();
    root["presentations"] = nlohmann::json::array();

    std::vector<uint8_t> footers;
    uint32_t blobCount = 0u;
    uint64_t cursor = 0u;
    for (const auto& entry : entries)
    {
        nlohmann::json item;
        item["cacheKey"] = entry.cacheKey;
        item["presentationKey"] = entry.presentationKey;
        item["status"] = entry.statusToken;
        item["assetId"] = entry.assetId;
        item["sourceAssetPath"] = entry.sourceAssetPath;
        item["subAssetKey"] = entry.subAssetKey;
        item["artifactPath"] = entry.artifactPath;
        item["imagePath"] = entry.imagePath;
        item["thumbnailKind"] = entry.thumbnailKind;
        item["requestedSize"] = entry.requestedSize;
        item["previewRendererVersion"] = entry.previewRendererVersion;
        item["settingsFingerprint"] = entry.settingsFingerprint;
        item["dependencyStamp"] = entry.dependencyStamp;
        item["colorSpaceMode"] = entry.colorSpaceMode;
        item["hdrMode"] = entry.hdrMode;
        item["requestRevision"] = entry.requestRevision;
        item["requestSessionId"] = entry.requestSessionId;
        item["diagnostic"] = entry.diagnostic;
        item["imageSize"] = entry.imageSize;
        item["imageHash"] = entry.imageHash;
        item["freshnessInputs"] = nlohmann::json::array();
        for (const auto& [name, stamp] : entry.freshnessInputs)
        {
            nlohmann::json input;
            input["name"] = name;
            input["stamp"] = stamp;
            item["freshnessInputs"].push_back(std::move(input));
        }
        root["entries"].push_back(std::move(item));

        if (entry.blob.empty())
            continue;
        if (blobCount >= kMaxImages || entry.blob.size() > 0xFFFFFFFFu || cursor > 0xFFFFFFFFu)
            return false;
        AppendI64(footers, static_cast<int64_t>(LocalIdForCacheKey(entry.cacheKey)));
        AppendU32(footers, 0u);
        AppendU32(footers, 0u);
        AppendU32(footers, static_cast<uint32_t>(entry.blob.size()));
        AppendU32(footers, static_cast<uint32_t>(cursor));
        cursor += entry.blob.size();
        ++blobCount;
    }
    for (const auto& presentation : presentations)
    {
        nlohmann::json item;
        item["presentationKey"] = presentation.presentationKey;
        item["currentCacheKey"] = presentation.currentCacheKey;
        item["previousCacheKey"] = presentation.previousCacheKey;
        item["committedRevision"] = presentation.committedRevision;
        item["committedSessionId"] = presentation.committedSessionId;
        root["presentations"].push_back(std::move(item));
    }

    const std::string infoText = root.dump();
    if (infoText.size() > 0xFFFFFFFFu)
        return false;
    const uint32_t infoSize = static_cast<uint32_t>(infoText.size());

    std::error_code directoryError;
    std::filesystem::create_directories(path.parent_path(), directoryError);
    if (directoryError)
    {
        return false;
    }

    const auto temporary = MakeThumbnailTemporaryPath(path);
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output)
        {
            return false;
        }
        for (const auto& entry : entries)
        {
            if (!entry.blob.empty())
            {
                output.write(
                    reinterpret_cast<const char*>(entry.blob.data()),
                    static_cast<std::streamsize>(entry.blob.size()));
            }
        }
        output.write(
            reinterpret_cast<const char*>(footers.data()),
            static_cast<std::streamsize>(footers.size()));
        output.write(kPreviewMagic, kMagicSize);
        const uint32_t count = blobCount;
        output.write(reinterpret_cast<const char*>(&count), sizeof(count));
        output.write(infoText.data(), static_cast<std::streamsize>(infoText.size()));
        output.write(kInfoMagic, kMagicSize);
        output.write(reinterpret_cast<const char*>(&infoSize), sizeof(infoSize));
        output.flush();
        if (!output)
        {
            output.close();
            std::filesystem::remove(temporary, directoryError);
            return false;
        }
    }
    if (!ReplacePackFile(temporary, path))
    {
        std::filesystem::remove(temporary, directoryError);
        return false;
    }
    return true;
}

}
