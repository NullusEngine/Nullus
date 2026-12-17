#pragma once

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Editor
{
/**
 * @brief Creates a unique sibling path for an atomic thumbnail write.
 * @param destination Final image or pack path.
 * @return Temporary path in the same directory.
 */
std::filesystem::path MakeThumbnailTemporaryPath(const std::filesystem::path& destination);


/// @brief One stored thumbnail record inside an asset pack file.
struct AssetThumbnailPackEntry
{
    std::string cacheKey;
    std::string presentationKey;
    std::string statusToken;
    std::string assetId;
    std::string sourceAssetPath;
    std::string subAssetKey;
    std::string artifactPath;
    std::string imagePath;
    uint32_t thumbnailKind = 0u;
    uint32_t requestedSize = 0u;
    std::string previewRendererVersion;
    std::string settingsFingerprint;
    std::string dependencyStamp;
    std::string colorSpaceMode;
    std::string hdrMode;
    uint64_t requestRevision = 0u;
    uint64_t requestSessionId = 0u;
    std::vector<std::pair<std::string, std::string>> freshnessInputs;
    std::string diagnostic;
    uint64_t imageSize = 0u;
    std::string imageHash;
    /// @brief PNG payload. Only used when writing a pack or when the
    /// reader requests blob loading; empty for failure-only records.
    std::vector<uint8_t> blob;
};

/// @brief Presentation generations pointing at pack entries by cache key.
struct AssetThumbnailPackPresentation
{
    std::string presentationKey;
    std::string currentCacheKey;
    std::string previousCacheKey;
    uint64_t committedRevision = 0u;
    uint64_t committedSessionId = 0u;
};

/// @brief Reads a pack file footer.
/// @param path Pack file to read.
/// @param entries Receives entry records in stored order.
/// @param presentations Receives presentation records.
/// @param loadBlobs When true, each entry blob is filled from the pack.
/// @return False when the file is missing or its format is invalid.
bool ReadAssetThumbnailPack(
    const std::filesystem::path& path,
    std::vector<AssetThumbnailPackEntry>& entries,
    std::vector<AssetThumbnailPackPresentation>& presentations,
    bool loadBlobs = false);

/**
 * @brief Reads just the matching image from a seekable thumbnail pack.
 * @param input Open binary stream, kept on the same file generation throughout the read.
 * @param cacheKey Exact key of the image to extract.
 * @param statusToken Required stored status of the entry.
 * @param blob Receives the encoded image, or an empty vector on failure.
 * @return True if the entry and its entire payload were found.
 */
bool ReadAssetThumbnailPackImage(
    std::istream& input,
    const std::string& cacheKey,
    std::string_view statusToken,
    std::vector<uint8_t>& blob);

/**
 * @brief Reads a single image while keeping the file generation stable during publication.
 * @param path Pack file to read.
 * @param cacheKey Exact key of the image to extract.
 * @param statusToken Required stored status of the entry.
 * @param blob Receives the encoded image, or an empty vector on failure.
 * @return True if the entry and its entire payload were found.
 */
bool ReadAssetThumbnailPackImage(
    const std::filesystem::path& path,
    const std::string& cacheKey,
    std::string_view statusToken,
    std::vector<uint8_t>& blob);

/**
 * @brief Loads images and metadata for a serialized read-modify-write operation.
 * @param path Pack file to update.
 * @param entries Receives records with images, empty for a missing or malformed pack.
 * @param presentations Receives presentation records.
 * @return False on I/O errors so a transient read failure cannot discard sibling images.
 */
bool ReadAssetThumbnailPackForUpdate(
    const std::filesystem::path& path,
    std::vector<AssetThumbnailPackEntry>& entries,
    std::vector<AssetThumbnailPackPresentation>& presentations);

/// @brief Atomically rewrites a pack file with the given records.
/// Blobs are laid out in entry order; entries without a blob store no
/// payload. The previous file is replaced only after the new file is
/// complete.
/// @param path Destination pack file.
/// @param entries Entry records to store.
/// @param presentations Presentation records to store.
/// @return True when the pack was replaced.
bool WriteAssetThumbnailPack(
    const std::filesystem::path& path,
    const std::vector<AssetThumbnailPackEntry>& entries,
    const std::vector<AssetThumbnailPackPresentation>& presentations);

}
