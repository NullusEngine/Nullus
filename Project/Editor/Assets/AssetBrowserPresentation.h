#pragma once

#include "Assets/AssetDatabase.h"
#include "Assets/AssetDiagnostics.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Assets/AssetThumbnailCache.h"
#include "Utils/PathParser.h"

#include <array>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <utility>
#include <vector>

namespace NLS::Editor
{
struct AssetThumbnailServiceResult;

enum class AssetBrowserItemKind
{
    Folder,
    SourceAsset,
    GeneratedSubAsset
};

enum class AssetBrowserItemType
{
    All,
    Folder,
    Model,
    Prefab,
    Mesh,
    Material,
    Texture,
    Shader,
    Scene,
    Script,
    Other,
    Audio,
    Count
};

inline constexpr size_t kAssetBrowserItemTypeCount = static_cast<size_t>(AssetBrowserItemType::Count);

struct AssetBrowserFolderNode
{
    std::string displayName;
    std::string projectRelativePath;
    std::filesystem::path absolutePath;
    std::vector<AssetBrowserFolderNode> children;
    bool hasChildren = false;
    bool childrenEnumerated = false;
};

struct AssetBrowserItem
{
    std::string displayName;
    std::string projectRelativePath;
    std::string sourceAssetPath;
    std::filesystem::path absolutePath;
    std::string artifactPath;
    AssetBrowserItemKind kind = AssetBrowserItemKind::SourceAsset;
    AssetBrowserItemType type = AssetBrowserItemType::Other;
    NLS::Core::AssetId assetId;
    std::string subAssetKey;
    std::string dragResourcePath;
    std::string selectionResourcePath;
    NLS::Core::ArtifactType artifactType = NLS::Core::ArtifactType::Unknown;
    bool generatedReadOnly = false;
    bool previewableInAssetView = false;
    bool hasGeneratedSubAssets = false;
    std::vector<std::string> labels;
    // Asset-pack name assigned in meta (ASSET_PACK_NAME), empty if none.
    std::string packName;
    // Highest import diagnostic severity for this asset: 0 none, 1 warning, 2 error.
    int importSeverity = 0;
    // Per-kind diagnostic presence. An asset may carry both a warning and an
    // error; importSeverity alone (the maximum) cannot express that.
    bool importHasWarning = false;
    bool importHasError = false;

    bool operator==(const AssetBrowserItem&) const = default;
};

struct AssetBrowserActionIdentity
{
    AssetBrowserItemKind kind = AssetBrowserItemKind::Folder;
    std::string canonicalSourcePath;
    NLS::Core::AssetId assetId;
    std::string subAssetKey;

    bool operator==(const AssetBrowserActionIdentity&) const = default;
};

std::optional<AssetBrowserActionIdentity> BuildAssetBrowserActionIdentity(
    const AssetBrowserItem& item);

bool AssetBrowserItemMatchesActionIdentity(
    const AssetBrowserItem& item,
    const AssetBrowserActionIdentity& identity);

struct AssetBrowserBreadcrumbSegment
{
    std::string displayName;
    std::string projectRelativePath;
};

struct AssetBrowserFolderSelection
{
    std::string projectRelativePath = "Assets";
    std::filesystem::path absolutePath;
    bool exists = false;
};

enum class AssetBrowserSearchScope
{
    CurrentFolder,
    AllAssets,
    Packages,
    // "All": assets plus visible packages.
    All
};

struct AssetBrowserBuildOptions
{
    bool includeGeneratedSubAssets = false;
    bool verifyGeneratedSubAssetManifests = true;
    bool loadSourceAssetMetadataWithoutDatabase = true;
    std::unordered_set<std::string> expandedSourceAssets;
    std::string searchQuery;
    AssetBrowserItemType typeFilter = AssetBrowserItemType::All;
    AssetBrowserSearchScope searchScope = AssetBrowserSearchScope::CurrentFolder;
    // Explicit recursive-search roots for the CurrentFolder scope. Empty
    // means the single selected folder.
    std::vector<std::string> searchFolders;
    // False selects the single-column layout: browsing enumerates the
    // selected folder recursively as a flat list.
    bool twoColumnLayout = true;
    // Single-column browse root and expanded folder set; items below a
    // collapsed folder are hidden in that mode.
    std::string selectedFolder;
    std::unordered_set<std::string> expandedFolders;
    // Label filter: an item passes when it carries at least one of these labels.
    std::vector<std::string> labels;
    // Path glob filter (glob:), matched against the project-relative path.
    std::string pathGlob;
    // Asset-pack filter (b:): an item passes when its pack name matches any.
    std::vector<std::string> packNames;
    // Hidden package mount paths excluded from the Packages scope.
    std::unordered_set<std::string> hiddenPackages;
    // Folders-first preference: lift folders ahead of files in search results (stable).
    bool foldersFirst = false;
    // Global-search result cap; 0 = none.
    size_t searchResultCap = 0u;
    // Reverse-reference filter (ref:): normalized source paths whose
    // assets reference the requested target. Empty with the flag set
    // matches nothing.
    std::unordered_set<std::string> referencingSources;
    bool hasReferenceFilter = false;
    // Import-log filter: 0 no requirement, 1 has warning, 2 has error, 3 has
    // warning or error. Legacy persisted value 1 meant "warning or error";
    // migration maps it to 3 on load (see AssetBrowser settings load).
    int importLogFilter = 0;

    bool operator==(const AssetBrowserBuildOptions&) const = default;
};

struct AssetBrowserFolderTreeBuildOptions
{
    std::unordered_set<std::string> expandedFolders;
    std::string selectedFolder = "Assets";
};

enum class AssetBrowserRefreshReason
{
    InitialBuild,
    AssetDatabaseMutation,
    AssetDatabaseReady,
    FolderSelection,
    FilterChange,
    Count
};

inline constexpr size_t kAssetBrowserRefreshReasonCount = static_cast<size_t>(AssetBrowserRefreshReason::Count);

struct AssetBrowserRefreshPlan
{
    bool refreshAssetDatabase = false;
    bool rebuildFolderTree = false;
    bool rebuildCurrentFolderItems = true;
    bool clearCurrentFolderItemsBeforeAsyncRefresh = false;
};

struct AssetDatabaseRefreshSchedulingDecision
{
    bool startRefresh = false;
    bool queueRefreshAfterInFlight = false;
    bool retainPublishedPresentation = false;
};

enum class AssetBrowserAsyncRefreshStatus
{
    Idle,
    Loading,
    Success,
    Failure,
    Closed
};

struct AssetBrowserAsyncRefreshState
{
    AssetBrowserAsyncRefreshStatus status = AssetBrowserAsyncRefreshStatus::Idle;
    std::string diagnostic;
};

void ResetAssetBrowserAsyncRefresh(AssetBrowserAsyncRefreshState& state);
void BeginAssetBrowserAsyncRefresh(AssetBrowserAsyncRefreshState& state);
void CompleteAssetBrowserAsyncRefresh(AssetBrowserAsyncRefreshState& state);
void FailAssetBrowserAsyncRefresh(AssetBrowserAsyncRefreshState& state, std::string diagnostic);
void CloseAssetBrowserAsyncRefresh(AssetBrowserAsyncRefreshState& state);

enum class AssetBrowserLatestRequestDisposition
{
    StartNow,
    ActiveUnchanged,
    PendingReplaced
};

template<typename Key>
struct AssetBrowserLatestRequestCoordinator
{
    std::optional<Key> desiredKey;
    std::optional<Key> activeKey;
    std::optional<Key> pendingKey;
};

template<typename Key>
struct AssetBrowserLatestRequestCompletion
{
    bool publish = false;
    std::optional<Key> nextKey;
};

template<typename Key>
AssetBrowserLatestRequestDisposition QueueAssetBrowserLatestRequest(
    AssetBrowserLatestRequestCoordinator<Key>& coordinator,
    Key key)
{
    coordinator.desiredKey = key;
    if (!coordinator.activeKey.has_value())
    {
        coordinator.pendingKey = std::move(key);
        return AssetBrowserLatestRequestDisposition::StartNow;
    }
    if (*coordinator.activeKey == key)
    {
        coordinator.pendingKey.reset();
        return AssetBrowserLatestRequestDisposition::ActiveUnchanged;
    }
    coordinator.pendingKey = std::move(key);
    return AssetBrowserLatestRequestDisposition::PendingReplaced;
}

template<typename Key>
std::optional<Key> ActivateAssetBrowserLatestRequest(
    AssetBrowserLatestRequestCoordinator<Key>& coordinator)
{
    if (coordinator.activeKey.has_value() || !coordinator.pendingKey.has_value())
        return std::nullopt;
    coordinator.activeKey = std::move(coordinator.pendingKey);
    coordinator.pendingKey.reset();
    return coordinator.activeKey;
}

template<typename Key>
AssetBrowserLatestRequestCompletion<Key> CompleteAssetBrowserLatestRequest(
    AssetBrowserLatestRequestCoordinator<Key>& coordinator,
    const Key& completedKey)
{
    AssetBrowserLatestRequestCompletion<Key> completion;
    if (!coordinator.activeKey.has_value() || *coordinator.activeKey != completedKey)
        return completion;

    completion.publish =
        coordinator.desiredKey.has_value() &&
        *coordinator.desiredKey == completedKey;
    coordinator.activeKey.reset();
    if (coordinator.pendingKey.has_value() &&
        coordinator.desiredKey.has_value() &&
        *coordinator.pendingKey == *coordinator.desiredKey)
    {
        completion.nextKey = coordinator.pendingKey;
    }
    return completion;
}

template<typename Key>
void CloseAssetBrowserLatestRequestCoordinator(AssetBrowserLatestRequestCoordinator<Key>& coordinator)
{
    coordinator.desiredKey.reset();
    coordinator.activeKey.reset();
    coordinator.pendingKey.reset();
}

using AssetBrowserExternalDroppedFileBatch = std::vector<std::string>;
using AssetBrowserExternalDroppedFileQueue = std::deque<AssetBrowserExternalDroppedFileBatch>;

enum class AssetDatabaseRefreshDiscardAction
{
    Drop,
    Retire
};

AssetBrowserRefreshPlan BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason reason);

void EnqueueAssetBrowserExternalDroppedFiles(
    AssetBrowserExternalDroppedFileQueue& queue,
    AssetBrowserExternalDroppedFileBatch paths);

std::optional<AssetBrowserExternalDroppedFileBatch> ConsumeAssetBrowserExternalDroppedFiles(
    AssetBrowserExternalDroppedFileQueue& queue,
    bool currentFolderHovered);

AssetDatabaseRefreshSchedulingDecision PlanAssetDatabaseRefreshScheduling(
    bool projectRootEmpty,
    bool refreshRequested,
    bool databaseReady,
    bool refreshInFlightForSameRoot);

AssetDatabaseRefreshDiscardAction PlanAssetDatabaseRefreshDiscardAction(
    bool futureValid,
    bool futureReady);

std::string NormalizeAssetBrowserProjectRelativePath(std::string path);

bool ShouldStopDrawingAssetBrowserFolderNodeAfterSelection(
    const std::string& selectedFolder,
    const std::string& clickedFolder);

bool ShouldStopDrawingAssetBrowserGridAfterOpeningItem(
    const std::string& selectedFolder,
    const AssetBrowserItem& openedItem);

struct AssetBrowserWorkflowCapabilities
{
    bool canShowInExplorer = false;
    bool canImportHere = false;
    bool canCreateChildren = false;
    bool canRename = false;
    bool canDelete = false;
    bool canDuplicate = false;
    bool canOpenExternal = false;
    bool canReimport = false;
    bool canReload = false;
    bool canCompile = false;
    bool canPreview = false;
    bool canEdit = false;
    bool canOpenProperties = false;
    bool canAcceptAssetDrops = false;
    bool canAcceptHierarchyDrops = false;
};

struct AssetBrowserItemTypeColor
{
    uint8_t red = 135u;
    uint8_t green = 142u;
    uint8_t blue = 150u;
    uint8_t alpha = 255u;
};

enum class AssetBrowserContentViewMode
{
    Grid,
    List
};

struct AssetBrowserDisplayItem
{
    AssetBrowserItem item;
    uint64_t groupId = 0u;
    size_t childCount = 0u;
    bool subAsset = false;
    bool expanded = false;
};

bool ShouldShowAssetBrowserSubAssetDisclosure(const AssetBrowserDisplayItem& displayItem);

std::vector<AssetBrowserDisplayItem> BuildAssetBrowserImmediateDisclosureFeedback(
    const AssetBrowserDisplayItem& sourceDisplayItem,
    bool expanded);

struct AssetBrowserPresentationBundle
{
    std::vector<AssetBrowserItem> rootItems;
    std::vector<AssetBrowserItem> visibleItems;
    std::vector<AssetBrowserDisplayItem> displayItems;
};

struct AssetBrowserPoint
{
    float x = 0.0f;
    float y = 0.0f;
};

struct AssetBrowserRect
{
    AssetBrowserPoint min;
    AssetBrowserPoint max;
};

struct AssetBrowserDisplayItemRange
{
    size_t begin = 0u;
    size_t count = 0u;
};

struct AssetBrowserGroupSegment
{
    AssetBrowserDisplayItemRange range;
    bool trueSegmentStart = false;
    bool trueSegmentEnd = false;
};

AssetBrowserWorkflowCapabilities BuildAssetBrowserWorkflowCapabilities(
    const AssetBrowserItem& item);

AssetBrowserItemType AssetBrowserItemTypeFromPathParserFileType(
    NLS::Utils::PathParser::EFileType fileType);

bool AssetBrowserSourceAssetCanHaveGeneratedSubAssets(const std::string& sourceAssetPath);

std::optional<AssetBrowserItemType> AssetBrowserGeneratedArtifactItemType(
    NLS::Core::ArtifactType artifactType);

const char* AssetBrowserItemTypeDisplayLabel(AssetBrowserItemType type);

AssetBrowserItemTypeColor AssetBrowserItemTypeDisplayColor(AssetBrowserItemType type);

const char* AssetBrowserFallbackIconId(AssetBrowserItemType type);

const char* AssetBrowserScriptIconId(std::string_view sourceAssetPath);

std::string_view ResolveAssetBrowserDisplayFallbackIconId(
    AssetBrowserItemType type,
    std::string_view thumbnailFallbackIcon,
    std::string_view sourceAssetPath = {});

/** @brief Source path and opaque child identifier for a project selection. */
struct AssetBrowserRevealTarget
{
    std::string sourcePath;
    std::string subAssetKey;

    /**
     * @brief Matches a source or one specific generated child of that source.
     * @param item Candidate display item.
     * @return Whether this is the requested browser entry.
     */
    [[nodiscard]] bool Matches(const AssetBrowserItem& item) const;
};

/**
 * @brief Resolves project and Assets-relative paths without interpreting the child key as a path.
 * @param resourcePath Resource to reveal, optionally followed by a hash and sub-asset key.
 * @return A normalized project target, or no target for a path outside Assets.
 */
[[nodiscard]] std::optional<AssetBrowserRevealTarget> ResolveAssetBrowserRevealTarget(std::string_view resourcePath);

/**
 * @brief Restores a saved scope from its persisted integer.
 * @param value Stored scope.
 * @return A supported search scope.
 */
[[nodiscard]] AssetBrowserSearchScope RestoreAssetBrowserSearchScope(int value);

/**
 * @brief Resolves a wheel step across the list and grid display bands.
 * @param size Current slider value.
 * @param zoomIn Whether to enlarge previews.
 * @return Next slider value.
 */
[[nodiscard]] float StepAssetBrowserThumbnailSize(float size, bool zoomIn);

/**
 * @brief Selects the presentation shared by layout and keyboard navigation.
 * @param thumbnailSize Current slider value.
 * @param twoColumns Whether the folder sidebar is visible.
 * @param searching Whether results are shown instead of the folder tree.
 * @return The effective grid or list mode.
 */
AssetBrowserContentViewMode ResolveAssetBrowserContentViewMode(float thumbnailSize, bool twoColumns = true, bool searching = false);

/// @brief Normalizes a raw zoom-slider value to the effective display
/// size: below 20 becomes 16 (list), 20-31 becomes 32 (grid minimum),
/// otherwise clamped to 32-96.
/// @param thumbnailSize Raw slider value.
/// @return Effective icon display size.
float ResolveAssetBrowserThumbnailDisplaySize(float thumbnailSize);

/// @brief Grid layout for the icon grid.
struct AssetBrowserGridLayout
{
    size_t columns = 1u;
    size_t rows = 0u;
    float cellWidth = 0.0f;
    float cellHeight = 0.0f;
    float horizontalSpacing = 12.0f;
    float verticalSpacing = 15.0f;
    float margin = 10.0f;
    float contentHeight = 0.0f;

    /** @brief Returns this view's vertical distance between successive rows. */
    [[nodiscard]] float RowPitch() const { return cellHeight + verticalSpacing; }

    /**
     * @brief Scrolls just enough to reveal the item, including available label padding.
     * @param index Display index including expanded children.
     * @param offset Current scroll position.
     * @param viewportHeight Height of the clipped grid or list.
     * @return A scroll position within the content bounds.
     */
    [[nodiscard]] float Reveal(size_t index, float offset, float viewportHeight) const;

    /**
     * @brief Keeps the first visible item in view when zoom or width changes the column count.
     * @param previous Geometry used to draw the preceding frame.
     * @param offset Previous scroll position.
     * @param itemCount Number of displayed entries.
     * @return Scroll position before clamping to the new viewport.
     */
    [[nodiscard]] float ReflowOffset(const AssetBrowserGridLayout& previous, float offset, size_t itemCount) const;

    /**
     * @brief Moves a page without jumping columns at the first or last row.
     * @param index Current display index.
     * @param itemCount Number of displayed entries.
     * @param viewportHeight Height available for rows.
     * @param forward True for Page Down and false for Page Up.
     * @return Destination in the same column.
     */
    [[nodiscard]] size_t PageTarget(size_t index, size_t itemCount, float viewportHeight, bool forward) const;
};

/// @brief Height the label under a grid icon needs for one line of the body
/// font. The reference 14-point band assumes an 11-point face; a larger editor
/// font must grow the band or the glyph descenders are clipped by the card.
/// @param bodyFontSize Body font pixel size.
/// @return Label band height in logical units.
float AssetBrowserGridLabelHeight(float bodyFontSize);

/// @brief Computes grid columns/rows/spacing for a content width.
/// @param contentWidth Available width in logical units.
/// @param iconSize Effective icon size (32-96).
/// @param itemCount Number of display items.
/// @param labelHeight Height reserved below the icon for the item label.
/// @return Layout with cell rectangles via AssetBrowserGridLayoutCellRect.
AssetBrowserGridLayout ComputeAssetBrowserGridLayout(
    float contentWidth,
    float iconSize,
    size_t itemCount,
    float labelHeight);

/// @brief Cell rectangle for an item index under a computed layout.
/// @param layout Layout from ComputeAssetBrowserGridLayout.
/// @param index Item index in display order.
/// @param scrollOffset Current vertical scroll offset.
/// @return Cell rectangle in viewport coordinates.
AssetBrowserRect AssetBrowserGridLayoutCellRect(
    const AssetBrowserGridLayout& layout,
    size_t index,
    float scrollOffset);

/// @brief Centers a preview at its native size or scales it down to fit the available area.
/// @param bounds Usable preview area within the card.
/// @param imageWidth Source width in pixels.
/// @param imageHeight Source height in pixels.
/// @return Image bounds in card coordinates.
AssetBrowserRect ComputeAssetBrowserThumbnailRect(
    AssetBrowserRect bounds,
    uint32_t imageWidth,
    uint32_t imageHeight);

std::vector<AssetBrowserDisplayItem> BuildAssetBrowserDisplayItems(
    const std::vector<AssetBrowserItem>& items,
    const std::unordered_set<std::string>& expandedSourceAssets);

/// @brief Meta key holding the canonical `;`-joined label list.
inline constexpr std::string_view kAssetBrowserLabelsKey = "LABELS";
/// @brief Legacy meta key for labels written by older panels; read-only union.
inline constexpr std::string_view kAssetBrowserLegacyLabelsKey = "labels";

/// @brief Splits a `;`-joined label list, trimming blanks and removing
/// case-insensitive duplicates while preserving first-seen spelling.
/// @param joined Joined label text from asset settings.
/// @return Normalized labels in first-seen order.
std::vector<std::string> ParseAssetBrowserLabels(std::string_view joined);

/// @brief Joins labels with `;`, the separator used by asset settings.
/// @param labels Labels to join.
/// @return Joined label text.
std::string JoinAssetBrowserLabels(const std::vector<std::string>& labels);

/// @brief Reads labels from asset settings, unioning the canonical and legacy
/// keys and deduplicating case-insensitively.
/// @param settings Asset settings map.
/// @return Unioned labels in canonical-key-first order.
std::vector<std::string> ReadAssetBrowserLabels(
    const std::map<std::string, std::string>& settings);

/// @brief Tests an item against an import-log filter value (see
/// AssetBrowserBuildOptions::importLogFilter). Items carrying only the legacy
/// max severity fall back to it when no per-kind flag is set.
/// @param item Item to test.
/// @param importLogFilter Filter value 0-3.
/// @return Whether the item satisfies the filter.
bool AssetBrowserItemMatchesImportLogFilter(const AssetBrowserItem& item, int importLogFilter);

/// @brief Matches a project-relative path against a glob pattern with
/// `*`/`?` within a segment and `**` across segments (case-insensitive).
/// @param path Project-relative path to test.
/// @param pattern Glob pattern.
/// @return Whether the path matches.
bool AssetBrowserPathMatchesGlob(std::string_view path, std::string_view pattern);

/// @brief Parses `git status --porcelain=v1` output into a map from
/// project-relative path to the two-character XY status.
/// @param porcelain Raw porcelain output (relative paths).
/// @return Path to XY status for every reported entry.
std::map<std::string, std::string> ParseAssetBrowserGitStatus(std::string_view porcelain);

/// @brief Maps a git XY status to a short overlay badge ("M", "A", "D",
/// "R", "?", "!"), or empty when unmodified.
/// @param xy Two-character porcelain status.
/// @return Badge text.
std::string AssetBrowserVcsBadge(std::string_view xy);

/// @brief Builds the set of normalized source paths whose published
/// manifests reference the target asset (direct references only).
/// @param database Published database state.
/// @param target Project-relative source path, path with `#subAssetKey`,
/// or asset GUID string.
/// @return Normalized referencing source paths.
std::unordered_set<std::string> BuildAssetBrowserReferencingSources(
    const AssetDatabasePublishedState& database,
    const std::string& target);

std::vector<AssetBrowserDisplayItem> BuildFilteredAssetBrowserDisplayItems(
    const std::vector<AssetBrowserItem>& items,
    const std::unordered_set<std::string>& expandedSourceAssets,
    const AssetBrowserBuildOptions& options);

AssetBrowserPresentationBundle BuildAssetBrowserPresentationBundle(
    std::vector<AssetBrowserItem> rootItems,
    const EditorAssetSnapshotIndex* snapshotIndex,
    const AssetBrowserBuildOptions& options);

bool ShouldPublishPartialAssetBrowserDisplayRebuild(
    size_t processedSinceLastPublish,
    bool interactive);

std::optional<AssetBrowserDisplayItemRange> ResolveAssetBrowserExpandedSubAssetRange(
    const std::vector<AssetBrowserDisplayItem>& displayItems,
    size_t sourceDisplayIndex);

/// @brief Finds runs of child assets in one visible grid row.
/// @param displayItems Ordered sources and expanded children.
/// @param rowBegin First item in the row.
/// @param columnCount Number of columns in the grid.
/// @return Segments with continuity at both row edges.
std::vector<AssetBrowserGroupSegment> ResolveAssetBrowserGridRowGroupSegments(
    const std::vector<AssetBrowserDisplayItem>& displayItems,
    size_t rowBegin,
    size_t columnCount);

const std::array<AssetBrowserItemType, kAssetBrowserItemTypeCount>& AssetBrowserItemTypeFilterOptions();

/**
 * @brief Identifies requests that can survive changes to the visible rows.
 * @param selectedFolder Project-relative folder selected by the browser.
 * @param requestedSize Preview size in pixels.
 * @return A generation key shared by all views of the same folder at this size.
 */
std::string BuildAssetBrowserThumbnailGenerationScopeKey(const std::string& selectedFolder, uint32_t requestedSize);

std::string BuildAssetBrowserThumbnailItemKey(
    const AssetBrowserItem& item,
    uint32_t requestedSize);

std::vector<std::filesystem::path> BuildAssetBrowserThumbnailImageCandidates(
    const std::filesystem::path& canonicalImagePath,
    const std::filesystem::path& retainedImagePath,
    const std::filesystem::path& pendingCacheImagePath);

bool AssetBrowserThumbnailItemMatchesResultIdentity(
    const AssetBrowserItem& item,
    const std::string& sourceAssetPath,
    const std::string& subAssetKey,
    AssetThumbnailKind requestKind);

template<typename ItemKeyMap>
void RegisterAssetBrowserThumbnailCacheKeyBinding(
    ItemKeyMap& itemKeysByCacheKey,
    const std::string& cacheKey,
    const std::string& itemKey)
{
    auto& itemKeys = itemKeysByCacheKey[cacheKey];
    if (std::find(itemKeys.begin(), itemKeys.end(), itemKey) == itemKeys.end())
        itemKeys.push_back(itemKey);
}

template<typename Result, typename = void>
struct AssetBrowserThumbnailResultHasImagePath : std::false_type
{
};

template<typename Result>
struct AssetBrowserThumbnailResultHasImagePath<
    Result,
    std::void_t<decltype(std::declval<const Result&>().imagePath)>> : std::true_type
{
};

template<typename Result, typename = void>
struct AssetBrowserThumbnailResultHasRetainedImage : std::false_type
{
};

template<typename Result>
struct AssetBrowserThumbnailResultHasRetainedImage<
    Result,
    std::void_t<decltype(std::declval<const Result&>().retainedImage)>> : std::true_type
{
};

template<typename Result, typename = void>
struct AssetBrowserThumbnailResultHasCacheEntry : std::false_type
{
};

template<typename Result>
struct AssetBrowserThumbnailResultHasCacheEntry<
    Result,
    std::void_t<decltype(std::declval<const Result&>().cacheEntry)>> : std::true_type
{
};

template<typename Result, typename = void>
struct AssetBrowserThumbnailResultHasGpuTexture : std::false_type
{
};

template<typename Result>
struct AssetBrowserThumbnailResultHasGpuTexture<
    Result,
    std::void_t<decltype(std::declval<const Result&>().gpuTexture.IsValid())>> : std::true_type
{
};

template<typename Result, typename = void>
struct AssetBrowserThumbnailResultHasGpuTextureGeneration : std::false_type
{
};

template<typename Result>
struct AssetBrowserThumbnailResultHasGpuTextureGeneration<
    Result,
    std::void_t<decltype(std::declval<const Result&>().gpuTextureGeneration)>> : std::true_type
{
};

template<typename Result, typename = void>
struct AssetBrowserThumbnailResultHasRetainedGpuPresentation : std::false_type
{
};

template<typename Result>
struct AssetBrowserThumbnailResultHasRetainedGpuPresentation<
    Result,
    std::void_t<decltype(std::declval<const Result&>().retainedGpuPresentation)>> : std::true_type
{
};

template<typename Result>
bool AssetBrowserThumbnailResultHasDisplayImage(const Result& result)
{
    if constexpr (AssetBrowserThumbnailResultHasImagePath<Result>::value)
    {
        if (!result.imagePath.empty())
            return true;
    }
    if constexpr (AssetBrowserThumbnailResultHasRetainedImage<Result>::value)
    {
        if (result.retainedImage.has_value() &&
            !result.retainedImage->imagePath.empty())
        {
            return true;
        }
    }
    if constexpr (AssetBrowserThumbnailResultHasGpuTexture<Result>::value)
    {
        if (result.gpuTexture.IsValid())
            return true;
    }
    return false;
}

template<typename Result, typename = void>
struct AssetBrowserThumbnailResultHasPresentationKey : std::false_type
{
};

template<typename Result>
struct AssetBrowserThumbnailResultHasPresentationKey<
    Result,
    std::void_t<decltype(std::declval<const Result&>().presentationKey)>> : std::true_type
{
};

template<typename Result, typename = void>
struct AssetBrowserThumbnailResultHasRequestRevision : std::false_type
{
};

template<typename Result>
struct AssetBrowserThumbnailResultHasRequestRevision<
    Result,
    std::void_t<decltype(std::declval<const Result&>().requestRevision)>> : std::true_type
{
};

template<typename Result, typename = void>
struct AssetBrowserThumbnailResultHasPresentationState : std::false_type
{
};

template<typename Result>
struct AssetBrowserThumbnailResultHasPresentationState<
    Result,
    std::void_t<decltype(std::declval<const Result&>().presentationState)>> : std::true_type
{
};

template<typename Result>
bool AssetBrowserThumbnailResultPresentationIsPending(const Result& result)
{
    if constexpr (AssetBrowserThumbnailResultHasPresentationState<Result>::value)
    {
        using PresentationState = std::decay_t<decltype(result.presentationState)>;
        return result.presentationState == PresentationState::Loading ||
            result.presentationState == PresentationState::StaleRefreshing;
    }
    return !AssetBrowserThumbnailResultHasDisplayImage(result);
}

template<typename Result>
bool AssetBrowserThumbnailResultNeedsCanonicalRecovery(const Result& result)
{
    return AssetBrowserThumbnailResultPresentationIsPending(result) ||
        !AssetBrowserThumbnailResultHasDisplayImage(result);
}

template<typename ExistingResult, typename IncomingResult>
bool AssetBrowserThumbnailResultsSharePresentation(
    const ExistingResult& existing,
    const IncomingResult& incoming)
{
    if constexpr (
        AssetBrowserThumbnailResultHasPresentationKey<ExistingResult>::value &&
        AssetBrowserThumbnailResultHasPresentationKey<IncomingResult>::value)
    {
        return !existing.presentationKey.empty() &&
            existing.presentationKey == incoming.presentationKey;
    }
    return false;
}

template<typename ExistingResult, typename IncomingResult>
bool AssetBrowserThumbnailResultIsOlder(
    const ExistingResult& existing,
    const IncomingResult& incoming)
{
    if constexpr (
        AssetBrowserThumbnailResultHasRequestRevision<ExistingResult>::value &&
        AssetBrowserThumbnailResultHasRequestRevision<IncomingResult>::value)
    {
        const auto existingRevision = existing.requestRevision;
        const auto incomingRevision = incoming.requestRevision;
        if (existingRevision != 0u && incomingRevision != 0u)
        {
            if (incomingRevision < existingRevision)
                return true;

            if constexpr (
                AssetBrowserThumbnailResultHasPresentationKey<ExistingResult>::value &&
                AssetBrowserThumbnailResultHasPresentationKey<IncomingResult>::value)
            {
                if (incomingRevision == existingRevision &&
                    !existing.presentationKey.empty() &&
                    !incoming.presentationKey.empty() &&
                    existing.presentationKey != incoming.presentationKey)
                {
                    return true;
                }
            }
        }
    }
    return false;
}

template<typename ExistingResult, typename IncomingResult>
bool AssetBrowserThumbnailResultCompletesSamePresentation(
    const ExistingResult& existing,
    const IncomingResult& incoming)
{
    return AssetBrowserThumbnailResultsSharePresentation(existing, incoming) &&
        AssetBrowserThumbnailResultPresentationIsPending(existing) &&
        !AssetBrowserThumbnailResultPresentationIsPending(incoming);
}

template<typename ExistingResult, typename IncomingResult>
bool AssetBrowserThumbnailResultRegressesSamePresentation(
    const ExistingResult& existing,
    const IncomingResult& incoming)
{
    return AssetBrowserThumbnailResultsSharePresentation(existing, incoming) &&
        !AssetBrowserThumbnailResultPresentationIsPending(existing) &&
        AssetBrowserThumbnailResultPresentationIsPending(incoming);
}

template<typename ExistingResult, typename IncomingResult>
std::decay_t<decltype(std::declval<const IncomingResult&>())> PreserveAssetBrowserThumbnailRetainedImage(
    const ExistingResult& existing,
    const IncomingResult& incoming)
{
    auto replacement = incoming;

    if constexpr (
        AssetBrowserThumbnailResultHasGpuTexture<ExistingResult>::value &&
        AssetBrowserThumbnailResultHasGpuTextureGeneration<ExistingResult>::value &&
        AssetBrowserThumbnailResultHasCacheEntry<ExistingResult>::value &&
        AssetBrowserThumbnailResultHasRetainedGpuPresentation<ExistingResult>::value &&
        AssetBrowserThumbnailResultHasGpuTexture<IncomingResult>::value &&
        AssetBrowserThumbnailResultHasRetainedGpuPresentation<IncomingResult>::value)
    {
        if (!replacement.gpuTexture.IsValid() &&
            !replacement.retainedGpuPresentation.has_value())
        {
            if (existing.gpuTexture.IsValid() && existing.cacheEntry.has_value())
            {
                using RetainedGpuPresentation = typename std::decay_t<
                    decltype(replacement.retainedGpuPresentation)>::value_type;
                replacement.retainedGpuPresentation = RetainedGpuPresentation {
                    existing.cacheEntry->cacheKey,
                    existing.gpuTextureGeneration
                };
            }
            else if (existing.retainedGpuPresentation.has_value())
            {
                replacement.retainedGpuPresentation = existing.retainedGpuPresentation;
            }
        }
    }

    if constexpr (
        AssetBrowserThumbnailResultHasImagePath<ExistingResult>::value &&
        AssetBrowserThumbnailResultHasRetainedImage<ExistingResult>::value &&
        AssetBrowserThumbnailResultHasImagePath<IncomingResult>::value &&
        AssetBrowserThumbnailResultHasRetainedImage<IncomingResult>::value)
    {
        if (replacement.imagePath.empty() || replacement.retainedImage.has_value())
            return replacement;

        using RetainedImage = typename std::decay_t<decltype(replacement.retainedImage)>::value_type;
        RetainedImage retained;
        if (!existing.imagePath.empty())
        {
            retained.imagePath = existing.imagePath;
            if constexpr (AssetBrowserThumbnailResultHasCacheEntry<ExistingResult>::value)
            {
                if (existing.cacheEntry.has_value())
                    retained.cacheKey = existing.cacheEntry->cacheKey;
            }
            if constexpr (AssetBrowserThumbnailResultHasRequestRevision<ExistingResult>::value)
                retained.requestRevision = existing.requestRevision;
        }
        else if (existing.retainedImage.has_value())
        {
            retained = *existing.retainedImage;
        }
        else if constexpr (AssetBrowserThumbnailResultHasCacheEntry<ExistingResult>::value)
        {
            if (existing.cacheEntry.has_value())
            {
                retained.imagePath = existing.cacheEntry->imagePath;
                retained.cacheKey = existing.cacheEntry->cacheKey;
                if constexpr (AssetBrowserThumbnailResultHasRequestRevision<ExistingResult>::value)
                    retained.requestRevision = existing.requestRevision;
            }
        }

        if (!retained.imagePath.empty() && retained.imagePath != replacement.imagePath)
        {
            if (retained.cacheKey.empty())
                retained.cacheKey = retained.imagePath.lexically_normal().generic_string();
            replacement.retainedImage = std::move(retained);
        }
    }
    return replacement;
}

/**
 * @brief Updates progress without rebuilding the grid when all bindings still show the same request.
 * @param cacheBindings Item keys grouped by thumbnail cache key.
 * @param presentationBindings Item keys grouped by stable presentation key.
 * @param results Latest result for each item.
 * @param update Incoming resource progress.
 * @return True when only diagnostics changed for all bound items.
 */
template<typename BindingMap, typename ResultMap, typename Result>
bool TryApplyAssetBrowserThumbnailProgress(
    const BindingMap& cacheBindings,
    const BindingMap& presentationBindings,
    ResultMap& results,
    const Result& update)
{
    if (!update.cacheEntry)
        return false;
    const auto cache = cacheBindings.find(update.cacheEntry->cacheKey);
    if (cache == cacheBindings.end() || cache->second.empty())
        return false;

    const auto presentation = presentationBindings.find(update.presentationKey);
    const auto matches = [&](const auto& key)
    {
        const auto tile = results.find(key);
        return tile != results.end() && update.IsProgressOnlyUpdateFor(tile->second);
    };
    if (!std::all_of(cache->second.begin(), cache->second.end(), matches))
        return false;
    if (presentation != presentationBindings.end() && !std::all_of(presentation->second.begin(), presentation->second.end(), matches))
        return false;

    for (const auto& key : cache->second)
        results.at(key).diagnostic = update.diagnostic;
    if (presentation != presentationBindings.end() && presentation->second != cache->second)
    {
        for (const auto& key : presentation->second)
            results.at(key).diagnostic = update.diagnostic;
    }
    return true;
}

template<typename ItemKeyRange, typename ResultMap, typename Result>
void ApplyAssetBrowserThumbnailResultToItemKeys(
    const ItemKeyRange& itemKeys,
    ResultMap& resultsByItemKey,
    const Result& result)
{
    for (const auto& itemKey : itemKeys)
    {
        const auto existing = resultsByItemKey.find(itemKey);
        if (existing != resultsByItemKey.end() &&
            AssetBrowserThumbnailResultRegressesSamePresentation(existing->second, result))
        {
            continue;
        }
        const bool completesSamePresentation =
            existing != resultsByItemKey.end() &&
            AssetBrowserThumbnailResultCompletesSamePresentation(existing->second, result);
        if (existing != resultsByItemKey.end() &&
            AssetBrowserThumbnailResultIsOlder(existing->second, result) &&
            !completesSamePresentation)
        {
            continue;
        }
        if (existing != resultsByItemKey.end() &&
            AssetBrowserThumbnailResultHasDisplayImage(existing->second) &&
            !AssetBrowserThumbnailResultHasDisplayImage(result) &&
            !completesSamePresentation)
        {
            continue;
        }
        resultsByItemKey[itemKey] = existing != resultsByItemKey.end()
            ? PreserveAssetBrowserThumbnailRetainedImage(existing->second, result)
            : result;
    }
}

template<typename ItemKeyMap, typename ResultMap, typename Result>
void ApplyAssetBrowserThumbnailCacheKeyResult(
    const ItemKeyMap& itemKeysByCacheKey,
    ResultMap& resultsByItemKey,
    const std::string& cacheKey,
    const Result& result)
{
    const auto foundItemKeys = itemKeysByCacheKey.find(cacheKey);
    if (foundItemKeys == itemKeysByCacheKey.end())
        return;

    ApplyAssetBrowserThumbnailResultToItemKeys(
        foundItemKeys->second,
        resultsByItemKey,
        result);
}

template<typename ItemKeyMap, typename ResultMap, typename Result>
void ApplyAssetBrowserThumbnailPresentationKeyResult(
    const ItemKeyMap& itemKeysByPresentationKey,
    ResultMap& resultsByItemKey,
    const std::string& presentationKey,
    const Result& result)
{
    if (presentationKey.empty())
        return;

    const auto foundItemKeys = itemKeysByPresentationKey.find(presentationKey);
    if (foundItemKeys == itemKeysByPresentationKey.end())
        return;

    ApplyAssetBrowserThumbnailResultToItemKeys(
        foundItemKeys->second,
        resultsByItemKey,
        result);
}

struct AssetBrowserPostDrawThumbnailPumpPermissions
{
    bool allowGpuPreviewStart = false;
    bool allowHeavyGpuPreview = false;
};

struct AssetBrowserPostDrawThumbnailPumpInput
{
    bool interactive = false;
    bool sceneViewCameraNavigationActive = false;
    double nowSeconds = 0.0;
    double lightDeferredUntilSeconds = 0.0;
    double heavyDeferredUntilSeconds = 0.0;
};

struct AssetBrowserHeavyGpuThumbnailPumpInput
{
    bool allowHeavyGpuPreview = true;
    bool interactive = false;
    bool sceneViewCameraNavigationActive = false;
    bool hasQueuedWork = false;
    bool hasQueuedNonGpuWork = false;
    bool hasInFlightWork = false;
    bool hasQueuedReadback = false;
    bool hasQueuedResourceContinuation = false;
    bool hasPreviewRenderer = false;
    bool sceneLoadRendererResourcesPending = false;
    bool sceneLoadThumbnailEscapeHatchActive = false;
    bool hasQueuedVisibleResidentPreview = false;
    // A newer complete resident revision must not inherit the old heavy
    // preview cooldown from its provisional frame.
    bool hasQueuedReadyResidentPreview = false;
    double nowSeconds = 0.0;
    double deferredUntilSeconds = 0.0;
    double nextAllowedSeconds = 0.0;
};

struct AssetBrowserHeavyGpuThumbnailPumpDecision
{
    bool shouldPump = false;
};

struct AssetBrowserLightGpuThumbnailPumpInput
{
    bool allowGpuPreviewStart = true;
    bool interactive = false;
    bool hasQueuedWork = false;
    bool hasInFlightWork = false;
    bool hasExclusivePreviewContinuation = false;
    bool hasPreviewRenderer = false;
    bool standardPbrShaderPassPrewarmPending = false;
    double nowSeconds = 0.0;
    double deferredUntilSeconds = 0.0;
};

struct AssetBrowserLightGpuThumbnailPumpDecision
{
    bool shouldPump = false;
};

struct AssetBrowserThumbnailPumpInput
{
    bool interactive = false;
    bool hasQueuedWork = false;
    bool hasInFlightWork = false;
    size_t interactiveStartsThisFrame = 0u;
    size_t maxInteractiveStartsPerFrame = 1u;
};

struct AssetBrowserThumbnailPumpDecision
{
    bool shouldStartBackgroundWork = false;
};

struct AssetBrowserCachedThumbnailTexturePumpInput
{
    bool interactive = false;
    size_t queuedTextureLoads = 0u;
    size_t inFlightDecodes = 0u;
    size_t pendingTextureUploads = 0u;
    size_t interactiveStartsThisFrame = 0u;
    size_t maxInteractiveStartsPerFrame = 1u;
};

struct AssetBrowserCachedThumbnailTexturePumpDecision
{
    bool shouldPump = false;
};

struct AssetBrowserThumbnailTextureUploadBudgetInput
{
    size_t uploadedThisFrame = 0u;
    size_t maxUploadsPerFrame = 0u;
    size_t polledThisFrame = 0u;
    size_t maxPollsPerFrame = 0u;
    uint64_t elapsedMicroseconds = 0u;
    uint64_t maxElapsedMicroseconds = 0u;
};

struct AssetBrowserThumbnailRequestBudgetInput
{
    size_t requestedThisFrame = 0u;
    size_t maxRequestsPerFrame = 0u;
    uint64_t elapsedMicroseconds = 0u;
    uint64_t maxElapsedMicroseconds = 0u;
};

AssetBrowserPostDrawThumbnailPumpPermissions PlanAssetBrowserPostDrawThumbnailPump(
    const AssetBrowserPostDrawThumbnailPumpInput& input = {});

AssetBrowserHeavyGpuThumbnailPumpDecision PlanAssetBrowserHeavyGpuThumbnailPump(
    const AssetBrowserHeavyGpuThumbnailPumpInput& input);

double PlanAssetBrowserHeavyGpuThumbnailContinuationDelay(
    bool pending,
    std::string_view diagnostic,
    double resourcePendingDelaySeconds,
    double defaultDelaySeconds);

/**
 * @brief Identifies a Prefab preview continuation that must retain its scene.
 * @param diagnostic Preview result diagnostic.
 * @return Whether the diagnostic describes scene assembly or draw prewarming.
 */
bool IsAssetBrowserPrefabPreviewSceneContinuationDiagnostic(
    std::string_view diagnostic);

AssetBrowserLightGpuThumbnailPumpDecision PlanAssetBrowserLightGpuThumbnailPump(
    const AssetBrowserLightGpuThumbnailPumpInput& input);

AssetBrowserThumbnailPumpDecision PlanAssetBrowserThumbnailPump(
    const AssetBrowserThumbnailPumpInput& input);

AssetBrowserCachedThumbnailTexturePumpDecision PlanAssetBrowserCachedThumbnailTexturePump(
    const AssetBrowserCachedThumbnailTexturePumpInput& input);

bool ShouldContinueAssetBrowserThumbnailTextureUploads(
    const AssetBrowserThumbnailTextureUploadBudgetInput& input);

bool ShouldContinueAssetBrowserThumbnailRequests(
    const AssetBrowserThumbnailRequestBudgetInput& input);

bool ShouldRetryAssetBrowserThumbnailRequestAfterBackpressure(
    std::string_view diagnostic);

AssetBrowserFolderNode BuildProjectAssetFolderTree(const std::filesystem::path& projectRootOrAssetsRoot);

AssetBrowserFolderNode BuildProjectAssetFolderTree(
    const std::filesystem::path& projectRootOrAssetsRoot,
    const AssetBrowserFolderTreeBuildOptions& options);

/**
 * @brief Reconciles committed Prefab paths with the current folder before the database rescan.
 * @param items Unfiltered entries for the current view.
 * @param assetsRoot Project Assets directory.
 * @param changedPaths Project-relative paths affected by the file command.
 * @param options Current folder and search scope.
 * @return Whether the visible list needs rebuilding.
 */
[[nodiscard]] bool ApplyAssetBrowserPrefabChanges(
    std::vector<AssetBrowserItem>& items,
    const std::filesystem::path& assetsRoot,
    const std::unordered_set<std::string>& changedPaths,
    const AssetBrowserBuildOptions& options);

std::vector<AssetBrowserItem> BuildCurrentFolderAssetItems(
    const std::filesystem::path& projectRootOrAssetsRoot,
    const std::string& selectedFolder,
    const AssetDatabasePublishedState* database = nullptr);

std::vector<AssetBrowserItem> BuildCurrentFolderAssetItems(
    const std::filesystem::path& projectRootOrAssetsRoot,
    const std::string& selectedFolder,
    const AssetDatabasePublishedState* database,
    AssetBrowserBuildOptions options);

// Recursively collects read-only items from the project's package (plugin and
// built-in) asset roots for the Packages search scope.
/// @brief Whether build options carry any name/type/label/import-log
/// condition. A scope alone never activates search.
/// @param options Build options to test.
/// @return True when a search (not browsing) should run.
bool AssetBrowserSearchQueryIsActive(const AssetBrowserBuildOptions& options);

/// @brief Normalizes search roots and drops roots already covered by an
/// ancestor root (path-segment aware: Art does not cover Art2).
/// @param roots Candidate project-relative roots.
/// @return Deduplicated roots in first-seen order.
std::vector<std::string> DedupeAssetBrowserSearchRoots(std::vector<std::string> roots);

/// @brief Natural-order comparison (digit runs compare numerically).
/// @param left First text.
/// @param right Second text.
/// @return True when left sorts before right.
bool AssetBrowserNaturalLess(std::string_view left, std::string_view right);

// Recursively collects items under the given folders (deduplicated by
// path segment), naturally sorted, then filtered by options.
std::vector<AssetBrowserItem> BuildRecursiveFolderAssetItems(
    const std::filesystem::path& projectRootOrAssetsRoot,
    const std::vector<std::string>& folders,
    const AssetDatabasePublishedState* database,
    const AssetBrowserBuildOptions& options);

/// @brief Whether a root is a real package root (read-only plugin content,
/// excluding the built-in engine shader root).
/// @param root Asset root to test.
/// @return True for package roots.
bool IsAssetBrowserPackageRoot(const EditorAssetRoot& root);

/// @brief Returns the package roots whose mount path is not hidden.
/// @param roots Candidate roots.
/// @param hiddenPackages Normalized hidden mount paths.
/// @return Visible package roots.
std::vector<EditorAssetRoot> FilterAssetBrowserPackageRoots(
    const std::vector<EditorAssetRoot>& roots,
    const std::unordered_set<std::string>& hiddenPackages);

/// @brief Lists package mount paths available for a project.
/// @param projectRoot Project root containing Assets/.
/// @return Normalized package mount paths in discovery order.
std::vector<std::string> ListAssetBrowserPackageIds(
    const std::filesystem::path& projectRoot);

std::vector<AssetBrowserItem> BuildPackageAssetItems(
    const std::filesystem::path& projectRoot,
    const AssetBrowserBuildOptions& options);

/// @brief Drops items located below collapsed folders (relative to the
/// browse root); the root's direct children are always visible.
/// @param items Items to filter.
/// @param baseFolder Browse root project-relative path.
/// @param expandedFolders Expanded folder paths.
/// @return Visible items in input order.
std::vector<AssetBrowserItem> FilterAssetBrowserItemsByExpandedFolders(
    std::vector<AssetBrowserItem> items,
    const std::string& baseFolder,
    const std::unordered_set<std::string>& expandedFolders);

std::vector<AssetBrowserItem> FilterAssetBrowserItems(
    const std::vector<AssetBrowserItem>& items,
    const AssetBrowserBuildOptions& options);

std::vector<std::string> SelectAssetBrowserThumbnailTextureEvictionCandidates(
    const std::vector<std::string>& lruKeys,
    const std::unordered_set<std::string>& usedThisFrame,
    size_t maxResidentTextures);

/**
 * @brief Discards obsolete loads while retaining in-flight deduplication markers.
 * @param queue Waiting keys in request order.
 * @param queued Deduplication markers for waiting and running decodes.
 * @param decoding Keys already being read by a worker.
 * @param requested Whether a view still needs the image.
 */
void PruneAssetBrowserThumbnailTextureQueue(
    std::vector<std::string>& queue, std::unordered_set<std::string>& queued,
    const std::unordered_set<std::string>& decoding,
    const std::function<bool(const std::string&)>& requested);

std::vector<std::string> SelectAssetBrowserThumbnailTextureDecodeCandidates(
    const std::vector<std::string>& queuedKeys,
    const std::function<bool(const std::string&)>& isResidentKey,
    const std::unordered_set<std::string>& decodingKeys,
    size_t maxDecodes);

size_t AssetBrowserThumbnailTextureDecodeStartBudget(
    size_t inFlightDecodes,
    size_t maxInFlightDecodes);

bool IsAssetBrowserCachedThumbnailTextureSizeAllowed(
    uint32_t width,
    uint32_t height,
    uint32_t maxDimension = 512u);

struct AssetBrowserThumbnailTextureFrameReleasePlan
{
    std::unordered_set<std::string> usedThisFrame;
    std::unordered_set<std::string> pendingRelease;
    std::vector<std::string> releaseNow;
};

/**
 * @brief Selects offscreen standalone textures in least recently used order.
 * @param standalone Oldest first, excluding atlas slots.
 * @param capacity Resident standalone texture limit.
 * @param budget Maximum number to release in this frame.
 * @param pinned Whether a view still needs the texture.
 * @return Keys to release, each copied before any cache mutation.
 */
[[nodiscard]] std::vector<std::string> PlanAssetBrowserThumbnailEvictions(
    const std::list<std::string>& standalone, size_t capacity, size_t budget,
    const std::function<bool(const std::string&)>& pinned);

AssetBrowserThumbnailTextureFrameReleasePlan PlanAssetBrowserThumbnailTextureFullClear(
    const std::vector<std::string>& residentKeys,
    const std::unordered_set<std::string>& usedThisFrame,
    const std::unordered_set<std::string>& pendingRelease);

/**
 * @brief Orders visible previews before adjacent rows and removes duplicate identities.
 * @param visibleItems Rows intersecting the viewport.
 * @param visibleItemsKnown Whether the viewport has been laid out.
 * @param prefetchItems Adjacent rows eligible for a cache lookup only.
 * @return Unique preview requests in priority order.
 */
std::vector<AssetBrowserItem> SelectAssetBrowserThumbnailGenerationItems(
    const std::vector<AssetBrowserItem>& visibleItems,
    bool visibleItemsKnown,
    const std::vector<AssetBrowserItem>& prefetchItems = {});

// Generated sub-assets can be thumbnailable even though they are not opened
// in the Asset View. Keep thumbnail scheduling independent from that UI
// capability flag so unsupported files do not consume thumbnail work.
/// @brief Classifies an asset for browser thumbnails: by artifact type
/// when known, otherwise by source path extension.
/// @param artifactType Artifact type of the asset (Unknown to use the path).
/// @param sourceAssetPath Project-relative source path of the asset.
/// @return Browser item type used for thumbnail kind derivation.
AssetBrowserItemType AssetBrowserItemTypeForArtifact(
    NLS::Core::ArtifactType artifactType,
    const std::string& sourceAssetPath);

bool CanGenerateAssetBrowserThumbnail(const AssetBrowserItem& item);

std::vector<AssetBrowserBreadcrumbSegment> BuildAssetBrowserBreadcrumb(const std::string& selectedFolder);

AssetBrowserFolderSelection ResolveAssetBrowserFolderSelection(
    const std::filesystem::path& projectRootOrAssetsRoot,
    const std::string& requestedFolder);

bool CanMovePhysicalProjectAssetFileIntoFolder(
    const std::filesystem::path& assetsRoot,
    const std::filesystem::path& sourceFile,
    const std::filesystem::path& targetFolder);

bool CanMovePhysicalProjectAssetFolderIntoFolder(
    const std::filesystem::path& assetsRoot,
    const std::filesystem::path& sourceFolder,
    const std::filesystem::path& targetFolder);

/**
 * @brief Checks whether an entry can be dropped into another project folder.
 * @param assetsRoot Absolute project Assets directory.
 * @param item Dragged entry.
 * @param targetFolder Absolute destination directory.
 * @param copy Whether to create a copy.
 * @return True if the drop is valid and will not overwrite an existing asset.
 */
[[nodiscard]] bool CanDropProjectBrowserItemIntoFolder(
    const std::filesystem::path& assetsRoot,
    const AssetBrowserItem& item,
    const std::filesystem::path& targetFolder,
    bool copy);

std::optional<EditorAssetDragPayload> MakeAssetBrowserItemDragPayload(
    const AssetBrowserItem& item,
    const AssetDatabasePublishedState* database);

bool ShouldUseEditorAssetDragPayload(const AssetBrowserItem& item);

struct AssetBrowserSubAssetEntry
{
    std::string displayName;
    std::string sourceAssetPath;
    std::string subAssetKey;
    std::string dragResourcePath;
    NLS::Core::AssetId assetId;
    NLS::Core::ArtifactType artifactType = NLS::Core::ArtifactType::Unknown;
    bool generatedReadOnly = false;
};

std::vector<AssetBrowserSubAssetEntry> BuildAssetBrowserSubAssetEntries(
    const AssetDatabasePublishedState& database,
    const std::string& sourceAssetPath);

struct ObjectReferencePickerEntry
{
    std::string displayName;
    EditorAssetDragPayload payload {};
};

using ObjectReferencePickerEntriesProvider = std::function<std::vector<ObjectReferencePickerEntry>()>;

std::vector<ObjectReferencePickerEntry> BuildObjectReferencePickerEntriesFromSnapshots(
    const std::vector<ObjectReferencePickerAssetSnapshot>& snapshots);

std::vector<ObjectReferencePickerEntry> BuildObjectReferencePickerEntries(
    const AssetDatabasePublishedState& database);

// Scans the mounted asset roots instead of the database snapshot. UI documents
// are authoring sources whose picker entry must not depend on an import having
// published an artifact yet, so the Inspector lists them from disk as well.
std::vector<ObjectReferencePickerEntry> BuildObjectReferencePickerEntriesFromAssetRoots(
    const std::vector<EditorAssetRoot>& roots);

// Appends every UI document found under the mounted asset roots that the given
// catalog does not already contain. Both the synchronous refresh and the asset
// browser's asynchronous publish path route through this so an imported catalog
// can never drop documents the picker is required to offer.
std::vector<ObjectReferencePickerEntry> AppendObjectReferencePickerEntriesFromAssetRoots(
    std::vector<ObjectReferencePickerEntry> entries);

// Re-adds every UI document under the mounted asset roots to the published
// catalog. Invalidation paths call this right after clearing so the Canvas
// Document field never loses the documents it has to keep offering.
void AppendObjectReferencePickerAuthoringDocuments();

void SetObjectReferencePickerAssetRoots(std::vector<EditorAssetRoot> roots);
std::vector<EditorAssetRoot> GetObjectReferencePickerAssetRoots();
void SetObjectReferencePickerEntries(std::vector<ObjectReferencePickerEntry> entries);
void SetObjectReferencePickerEntriesProvider(ObjectReferencePickerEntriesProvider provider);
void MarkObjectReferencePickerEntriesDirty();
bool ShouldDeferObjectReferencePickerEntriesRefresh();
/// @brief Read the publication version shared by asset catalog consumers.
/// @return The current version, including invalidation and replacement of the entries.
uint64_t GetObjectReferencePickerEntriesRevision();
bool RefreshObjectReferencePickerEntries();
/// @brief Borrows the current picker catalog on the editor thread.
/// @return Entries valid until the catalog is updated or invalidated.
const std::vector<ObjectReferencePickerEntry>& GetObjectReferencePickerEntries();

struct AssetWatcherStartupReport
{
    bool succeeded = true;
    NLS::Core::AssetDiagnostics diagnostics;
};

AssetWatcherStartupReport BuildAssetWatcherStartupReport(
    const std::filesystem::path& engineAssetsPath,
    bool engineWatcherStarted,
    const std::filesystem::path& projectAssetsPath,
    bool projectWatcherStarted);
}
