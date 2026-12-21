#pragma once
#include <UI/Controls/GenericMenu.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <queue>
#include <utility>
#include <vector>

#include <Core/AssetFileWatcher.h>
#include "Core/EditorTaskProgressService.h"
#include "Undo/EditorUndoService.h"
#include <UI/Panels/Panel.h>
#include <Rendering/Resources/Loaders/TextureLoader.h>
#include <Rendering/RHI/RHITypes.h>
#include "Assets/AssetBrowserPresentation.h"
#include "Inspector/EditorSelectionService.h"
#include "Assets/AssetThumbnailAtlas.h"
#include "Assets/AssetThumbnailPool.h"
#include "Assets/AssetThumbnailRenderScheduler.h"
#include "Assets/AssetThumbnailService.h"
#include "Assets/ThumbnailRendererRegistry.h"
#include "Scripting/StaticPreviewThumbnailRenderer.h"
#include "Assets/EditorAssetDatabase.h"
#include "Assets/EditorStartupAssetPreimport.h"
#include "Assets/ResidentPrefabPreviewRegistry.h"
namespace NLS::Render
{
class Texture2D;
}
namespace NLS::Render
{
class RHITexture;
class RHITextureView;
}
namespace NLS::Engine
{
class GameObject;
}
namespace NLS::UI
{
class Group;
class Image;
}
namespace NLS::UI
{
class TextClickable;
}
namespace NLS::Editor
{
class MenuBar;
class AssetBrowserLayout;
struct PrefabInstanceRecord;
// Declared in UI/EditorDragAndDrop.h; the panel only reports the value.
enum class DragVisualMode;

/**
 * @brief Whether a Hierarchy object may be saved as a new Prefab source asset.
 * @param hasUndoContext Undo service and editor context are both available.
 * @param instance Registry entry for the root, including retained unpacked records, or null.
 * @param hasSceneUndoScope The object resolves to a stable scene Undo scope.
 * @return True only when the drop can create a new source asset without forking an instance.
 */
[[nodiscard]] bool CanSaveHierarchyObjectAsNewPrefab(
    bool hasUndoContext, const PrefabInstanceRecord* instance, bool hasSceneUndoScope);
enum class AssetBrowserThumbnailDrawOutcome : uint8_t
{
    Thumbnail,
    Fallback,
    TypeFallback
};

struct AssetBrowserThumbnailDrawOutcomePathTotal
{
    std::string path;
    size_t count = 0u;
};

struct AssetBrowserThumbnailDrawOutcomeTelemetrySnapshot
{
    size_t thumbnailDrawCount = 0u;
    size_t fallbackDrawCount = 0u;
    size_t typeFallbackDrawCount = 0u;
    size_t droppedPathCount = 0u;
    std::vector<AssetBrowserThumbnailDrawOutcomePathTotal> requestBuildFailurePathTotals;
    std::vector<AssetBrowserThumbnailDrawOutcomePathTotal> pathTotals;
    size_t initialVisibleThumbnailCount = 0u;
    // Explicit fallback presentations are excluded from canonical fill metrics.
    size_t initialVisibleCanonicalEligibleCount = 0u;
    size_t canonicalVisibleThumbnailCount = 0u;
    size_t initialVisibleLoadingCount = 0u;
    size_t initialVisibleReadyCount = 0u;
    size_t initialVisibleFailedCount = 0u;
    size_t initialVisibleFallbackCount = 0u;
    size_t initialVisiblePendingAfter30SecondsCount = 0u;
    bool initialVisibleAllTerminal = false;
    bool initialVisibleTimedOut = false;
    uint64_t initialVisibleSetFingerprint = 0u;
    std::optional<double> firstCanonicalDrawMs;
    std::optional<double> canonical90PercentFillMs;
    std::vector<std::string> initialVisiblePresentationDetails;
};

void RecordAssetBrowserThumbnailDrawOutcomeTelemetry(
    std::string_view assetPath,
    AssetBrowserThumbnailDrawOutcome outcome);
void RecordAssetBrowserThumbnailRequestBuildFailureTelemetry(std::string_view itemIdentity);
AssetBrowserThumbnailDrawOutcomeTelemetrySnapshot SnapshotAssetBrowserThumbnailDrawOutcomeTelemetry();
void BeginAssetBrowserThumbnailVisibleSetTelemetry(size_t thumbnailCount);
    void BeginAssetBrowserThumbnailVisibleSetTelemetry(
        size_t thumbnailCount,
        const std::vector<std::string>& itemKeys);
    void BeginAssetBrowserThumbnailVisibleSetTelemetry(
        size_t thumbnailCount,
        const std::vector<std::string>& itemKeys,
        uint64_t visibleSetFingerprint);
void RecordAssetBrowserThumbnailCanonicalDrawTelemetry(std::string_view itemIdentity);
    void RecordAssetBrowserThumbnailPresentationStateTelemetry(
        std::string_view itemIdentity,
        NLS::Editor::ThumbnailPresentationState presentationState,
        const NLS::Editor::AssetThumbnailServiceResult* result = nullptr);
    void RecordAssetBrowserThumbnailTypeFallbackTelemetry(std::string_view itemIdentity);

#if defined(NLS_ENABLE_TEST_HOOKS)
void ClearAssetBrowserThumbnailDrawOutcomeTelemetryForTesting();
void ExpireAssetBrowserThumbnailVisibleSetTelemetryForTesting();

namespace TestHooks
{
void NotifyAssetBrowserReimportedForTesting(
    const NLS::Editor::AssetBrowserItem& item);
void NotifyAssetBrowserReloadedForTesting(
    const NLS::Editor::AssetBrowserItem& item);
void NotifyAssetBrowserExternalModificationForTesting(
    const NLS::Editor::AssetBrowserItem& item);
}
#endif

// Recorded after an Asset Browser Undo command has changed the filesystem.
// The watcher commonly reports those writes one or more frames later; compare
// the resulting state before classifying a notification as external.
struct AssetBrowserWatcherSuppressionRecord
{
    bool exists = false;
    bool directory = false;
    std::uintmax_t size = 0u;
    std::filesystem::file_time_type lastWriteTime {};
    std::string metadataHash;
    std::chrono::steady_clock::time_point expiresAt {};
};
#if defined(NLS_ENABLE_TEST_HOOKS)
namespace TestHooks
{
AssetBrowserWatcherSuppressionRecord CaptureAssetBrowserWatcherStateForTesting(const std::filesystem::path& path);
bool MatchesAssetBrowserWatcherStateForTesting(const AssetBrowserWatcherSuppressionRecord& expected,
    const std::filesystem::path& path);
}
#endif

/**
 * A panel that handle asset management
 */
class AssetBrowser : public UI::Panel
{
public:
    /**
     * Constructor
     * @param p_title
     * @parma p_opened
     * @param p_engineAssetFolder
     * @param p_projectAssetFolder
     */
    AssetBrowser(
        const std::string& p_title,
        bool p_opened,
        const std::string& p_engineAssetFolder = "",
        const std::string& p_projectAssetFolder = "",
        const std::string& p_editorAssetFolder = "",
        NLS::Editor::AssetThumbnailFeatureConfig thumbnailFeatureConfig = {});
    ~AssetBrowser() override;
    bool HasCurrentKeyboardFocus() const { return IsOpened() && IsFocused(); }
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
    void OnDisplayWindowMenu(UI::GenericMenu& menu) override;
    [[nodiscard]] bool IsContextMenuOpen() const { return m_contextMenuControl->IsOpen(); }
    /**
     * @brief Presents a pending context menu in the shared popup after panel input.
     * @param popup Editor popup that receives input above docked panels.
     * @param surface Main window client size in logical points.
     * @param focused Panel currently holding keyboard focus, or null if none.
     */
    void SyncContextMenu(MenuBar& popup, Maths::Vector2 surface, const UI::Panel* focused);
    [[nodiscard]] std::vector<WindowActionButton> GetWindowActions() const override;
    void OnFocusChanged(bool focused) override;

    /// @brief Most recently focused live Asset Browser instance, if any.
    /// @return Active instance, or the primary instance as fallback.
    [[nodiscard]] static AssetBrowser* GetActiveInstance();

    /// @brief Live Asset Browser instance that currently has keyboard
    /// focus, if any.
    /// @return Focused instance, or nullptr.
    [[nodiscard]] static AssetBrowser* GetFocusedInstance();
    // Close producers before the application's shared scheduler is drained.
    void StopBackgroundWork();
    bool ExecuteCommand(const std::string& id, const std::string& targetPath = {});

    // BeginDrag: the browser hands a pressed item's payload to the editor's global drag
    // service. The service owns the movement threshold and the drop routing, so the drag can
    // leave this panel.
    using AssetDragStarter = std::function<void(const std::vector<NLS::Editor::EditorAssetDragPayload>&)>;
    void SetAssetDragStarter(AssetDragStarter starter) { m_assetDragStarter = std::move(starter); }

    /// @brief Reports the file operation previewed by the browser's own folder drag.
    /// @return Copy or move for a valid target, rejected for an invalid target, or none when idle.
    [[nodiscard]] DragVisualMode GetFolderDragMode() const;
    // Reveals an asset in the browser (select and ping): switches to its folder, selects it and
    // flashes a highlight. `projectRelativePath` is "Assets/...".
    void RevealAsset(std::string projectRelativePath) { RequestAssetPing(std::move(projectRelativePath)); }

    /**
     * @brief Routes the editor's global scene-object drag onto a project folder.
     * @param targets Dragged scene objects, or null when the drag left the browser.
     * @param localPosition Pointer in panel-content space.
     * @param delivered True on release; false while the drag only hovers.
     * @return Drop feedback for the hovered folder.
     * @note Dropping a Hierarchy object on a folder saves it as a Prefab source asset through the
     * shared drag/drop workflow, so the folder highlight and the commit agree on the target.
     */
    DragVisualMode HandleExternalSceneObjectDrag(const std::vector<InspectorTargetHandle>* targets,
        Maths::Vector2 localPosition, bool delivered);

    /**
     * Fill the asset browser panels with widgets corresponding to elements in the asset folder
     */
    void Fill();

    /// @brief Pumps asynchronous work and tracks changes to the visible asset presentation.
    void PrepareContent() override;

    /// @brief Applies completed thumbnail uploads to the retained asset grid.
    /// @param root Current panel content.
    /// @param width Current panel width.
    /// @param height Current panel height.
    void UpdateContent(UI::UIElement& root, float width, float height) override;

    /**
     * Clear the asset browser widgets
     */
    void Clear();

    /**
     * Refresh the asset browser widgets (Clear + Fill)
     */
    void Refresh();
    bool QueueProjectAssetReimport(const std::string& assetPath);
    void PrepareStartupWatchers();
    void AdoptStartupWatchers(
        AssetFileWatcher engineAssetsWatcher,
        AssetFileWatcher projectAssetsWatcher);
    // Pump file watchers from the Editor frame, independent of whether the
    // Asset Browser window is currently visible.
    void PumpFileWatchers();
    NLS::Editor::StartupWatcherPreimportResult RunStartupWatcherPreimport(
        const NLS::Editor::StartupAssetPreimportProgressSink& progressSink = {});
	    NLS::Editor::StartupWatcherPreimportResult CompleteStartupWatcherPreimportGate(
	        const NLS::Editor::StartupAssetPreimportProgressSink& progressSink = {});
    void OpenStartupWatcherPreimportGateDeferred();
	    void SelectProjectFolderForValidation(const std::string& projectRelativePath);
    [[nodiscard]] bool IsThumbnailPreviewRenderWarmupComplete() const;
    // Already published on the UI thread; consumers must not rescan source roots
    // just to resolve an imported asset while opening another editor.
    [[nodiscard]] std::shared_ptr<const NLS::Editor::AssetDatabasePublishedState> GetAssetDatabaseSnapshot() const
    { return m_projectAssetDatabaseSnapshot; }
    /**
     * @brief Builds a noninteractive image from the browser's shared file icon queue.
     * @param name Row or field element name.
     * @param reference Source and optional sub-asset identity.
     * @param revision View-owned counter to notify when an image changes.
     * @return An image with the assigned UVs, or null while no icon is available.
     */
    [[nodiscard]] std::unique_ptr<UI::Image> MakeReferenceImage(
        const std::string& name, const Core::AssetReference& reference, const std::shared_ptr<uint64_t>& revision);

    /**
     * @brief Resolves an icon for a catalog entry without loading the source object.
     * @param name Row image element name.
     * @param payload Exact reference from the catalog.
     * @param revision View-owned counter to notify on change.
     * @return A shared image, or null while unavailable.
     */
    [[nodiscard]] std::unique_ptr<UI::Image> MakeReferenceImage(
        const std::string& name, const EditorAssetDragPayload& payload, const std::shared_ptr<uint64_t>& revision);

    /**
     * @brief Requests the same canonical preview used by a project grid item.
     * @param payload Exact catalog entry selected by the search result.
     * @param selected Whether the row owns keyboard selection.
     * @return A shared response updated on the editor thread, or null for an unsupported entry.
     */
    [[nodiscard]] std::shared_ptr<const AssetThumbnailServiceResult> RequestSearchPreview(const EditorAssetDragPayload& payload, bool selected);

    /**
     * @brief Resolves a search result against the current GPU pool or image upload queue.
     * @param name Name of the search result image.
     * @param result Retained result for the current catalog entry.
     * @param revision Viewport counter invalidated when the image is uploaded.
     * @return A live image or null until a texture is available.
     */
    [[nodiscard]] std::unique_ptr<UI::Image> MakeSearchPreviewImage(
        const std::string& name, const AssetThumbnailServiceResult& result, const std::shared_ptr<uint64_t>& revision);

private:
    enum class ProjectBrowserTextDialogKind
    {
        None,
        RenameFolder,
        RenameFile,
        CreateFolder,
        CreateScene,
        CreateCSharpScript,
        CreateLuaScript,
        CreateUIDocument,
        CreateParticleSystem,
        CreateStandardShader,
        CreateStandardPBRShader,
        CreateUnlitShader,
        CreateUnlitTextureShader,
        CreateMaterialGraph,
        CreateMaterialFunction,
        CreateEmptyMaterial,
        CreateStandardMaterial,
        CreateStandardPBRMaterial,
        CreateUnlitMaterial,
        CreateDefaultSurfaceMaterial,
        CreateSavedSearch,
        CreateLabel,
        RenameSavedSearch
    };

    struct ProjectBrowserTextDialogState
    {
        ProjectBrowserTextDialogKind kind = ProjectBrowserTextDialogKind::None;
        std::string title;
        std::filesystem::path targetAbsoluteFolder;
        std::string targetProjectRelativeFolder;
        std::filesystem::path sourceAbsolutePath;
        std::string sourceSubAssetKey;
        int savedSearchIndex = -1;
        std::array<char, 256u> buffer{};
        bool requestOpen = false;
    };

    struct ProjectBrowserInlineRenameState
    {
        bool active = false;
        bool focusRequested = false;
        bool pending = false;
        double pendingSince = 0.0;
        NLS::Editor::AssetBrowserItemKind kind = NLS::Editor::AssetBrowserItemKind::SourceAsset;
        std::string sourceProjectRelativePath;
        std::filesystem::path sourceAbsolutePath;

        std::filesystem::path targetAbsoluteFolder;
        std::string targetProjectRelativeFolder;
        std::array<char, 256u> buffer{};
    };

	    struct ThumbnailTextureDecodeResult;
	    struct AssetDatabaseRefreshResult;
	    struct AssetDatabaseRetirementState;

    void PumpPresentation();
    void StartWatchersAsync();
    void StartWatchersSynchronously();
    void CompleteWatcherStartupIfReady();
    void ConsumeWatcherChangesAndSchedulePreimport();
    void RequestRefresh();
    void ScheduleProjectAssetPreimport(
        NLS::Editor::AssetPreimportRequest request,
        std::vector<std::string> externalWatcherScopeKeys = {});
    /// @brief Installs the immutable snapshot produced by a scan or a completed import.
    /// @param snapshot Published assets for the current project.
    void PublishProjectAssetSnapshot(std::shared_ptr<const AssetDatabasePublishedState> snapshot);
    void RefreshPreservingExpandedFolders();
    void RebuildProjectFolderTreePresentation();
    void RebuildProjectAssetPresentation(NLS::Editor::AssetBrowserRefreshPlan refreshPlan);
    /** @brief Loads the layout and search settings before the first folder request. */
    void LoadBrowserPreferences();

    /**
     * @brief Changes the browse location and resets navigation for the new folder.
     * @param projectRelativePath Project folder to open.
     * @param keepSearch Preserve a saved search while changing its root.
     */
    void SelectProjectFolder(const std::string& projectRelativePath, bool keepSearch = false);

    /**
     * @brief Requests a reveal after pending folder and sub-asset refreshes complete.
     * @param projectRelativePath Project path or resource path with an optional child key.
     */
    void RequestAssetPing(std::string projectRelativePath);
    void ProcessPendingAssetPing();
    void RestoreBrowseLocationAfterSearchClear();
    struct SidebarRow
    {
        enum class Kind
        {
            FavoriteFolder,
            SavedSearch,
            TreeFolder
        };
        Kind kind = Kind::TreeFolder;
        std::string path;
        int savedIndex = -1;
    };
    [[nodiscard]] std::vector<SidebarRow> BuildSidebarVisibleRows() const;
    bool HandleSidebarKey(UI::UIEvent& event);
    void SetProjectFolderExpanded(const std::string& path, bool expanded);
    void SetSubAssetParentExpanded(const NLS::Editor::AssetBrowserItem& item, bool expanded);
    void StartVcsStatusRefresh();
    void PumpVcsStatusRefresh();
    std::unordered_set<std::string> ComputeReferencingSources();
    void HandleEditorSelectionChanged(const NLS::Editor::InspectorTargetSet& targets);
    bool IsAssetBrowserInteractive() const;
    void PrioritizeAssetBrowserUiFeedback();
    bool IsAssetBrowserUiFeedbackPriorityActive() const;
    void MarkProjectAssetDisplayItemsDirty();
    bool ApplyProjectAssetDisclosureImmediately(
        const NLS::Editor::AssetBrowserItem& sourceItem);
    /// @brief Collects folder, search, and disclosure settings for immediate and asynchronous updates.
    /// @return The options for the current browser view.
    AssetBrowserBuildOptions CurrentFolderBuildOptions();
    /// @brief Applies a committed Prefab change without waiting for preimport.
    /// @param changedPaths Normalized project paths affected by the command.
    void ApplyCommittedPrefabChanges(const std::unordered_set<std::string>& changedPaths);
    void RebuildProjectAssetDisplayItemsIfNeeded();
    /**
     * @brief Updates screen residency separately from the adjacent rows to prefetch.
     * @param visibleItems Items whose previews intersect the viewport.
     * @param prefetchItems Nearby items to read from cache after visible work.
     */
    void SetVisibleThumbnailItems(std::vector<AssetBrowserItem> visibleItems, std::vector<AssetBrowserItem> prefetchItems);
    void RefreshVisibleThumbnailImagePaths();
    /**
     * @brief Tests whether a browser row or a reference field needs a decoded image.
     * @param path Normalized image key.
     * @return Whether to spend upload time on this key.
     */
    [[nodiscard]] bool IsThumbnailImageRequested(const std::string& path) const;
    void RequestProjectBrowserTextDialog(
        ProjectBrowserTextDialogKind kind,
        std::string title,
        const std::filesystem::path& targetAbsoluteFolder,
        std::string targetProjectRelativeFolder,
        const std::filesystem::path& sourceAbsolutePath,
        std::string defaultName);
    bool CommitProjectBrowserTextDialog();
    void LoadSavedSearchesFromSettings();
    void SaveSavedSearchesToSettings();
    void RefreshParsedSearch();
    /** @brief Returns whether the current parsed filters restrict the listing. */
    [[nodiscard]] bool HasActiveSearch() const;
    /** @brief Clears the active query, pending text edits and stored filter overrides. */
    void ClearBrowserFilters();
    /**
     * @brief Applies a saved search through the same path for mouse and keyboard activation.
     * @param index Position in the saved search list.
     */
    void ApplySavedSearch(size_t index);
    bool IsResidentPrefabPreviewAvailableForItem(
        const NLS::Editor::AssetBrowserItem& item) const;
    [[nodiscard]] bool ShouldHoldResidentPrefabThumbnailFallback(
        const NLS::Editor::AssetBrowserItem& item,
        const NLS::Editor::AssetThumbnailServiceResult* result) const;
    void PumpStandardPbrShaderPassPrewarm();
    void PumpThumbnailPreviewRenderWarmup();
    /**
     * @brief Updates the grid selection using the modifiers on the triggering event.
     * @param item Row or tile to select.
     * @param modifiers Shift extends the range and Ctrl or Command toggles membership.
     */
    void SelectProjectGridItem(const NLS::Editor::AssetBrowserItem& item, uint32_t modifiers = 0u);
    /**
     * @brief Publishes the browser selection without treating it as an external reveal.
     * @param selection Selected asset targets, or an empty set for a folder.
     */
    void PublishBrowserSelection(NLS::Editor::InspectorTargetSet selection);
    void HandleAssetBrowserKey(NLS::UI::UIEvent& event);
    std::string ResolveAssetBrowserDropFolderPath(float x, float y);
    bool IsProjectGridItemSelected(const NLS::Editor::AssetBrowserItem& item) const;
    void PrepareCSharpScriptDebugProject(const NLS::Editor::AssetBrowserItem& item);
    void PrepareLuaScriptDebugWorkspace(const NLS::Editor::AssetBrowserItem& item);
    void OpenProjectGridItem(const NLS::Editor::AssetBrowserItem& item);
    void OpenProjectGridItemProperties(const NLS::Editor::AssetBrowserItem& item);
    void PreviewProjectGridItem(const NLS::Editor::AssetBrowserItem& item);
    void RebuildProjectAssetPresentationAfterWorkflow();
    void ScheduleProjectAssetPreimportForPath(std::string projectRelativePath);
    void ScheduleProjectAssetPreimportForPath(const std::filesystem::path& projectRelativePath);
    void HandleProjectAssetBrowserDroppedFiles(const std::vector<std::string>& paths);
    void BeginInlineRenameProjectItem(const NLS::Editor::AssetBrowserItem& item);
    void CancelInlineRenameProjectItem();
    bool CommitInlineRenameProjectItem();
    void ClearProjectAssetClipboard();
    void CopySelectedProjectItemToClipboard();
    void CopyProjectItemToClipboard(const NLS::Editor::AssetBrowserItem& item);
    bool PasteClipboardIntoCurrentFolder();
    bool DuplicateProjectItem(const NLS::Editor::AssetBrowserItem& item);
    bool DeleteProjectItem(const NLS::Editor::AssetBrowserItem& item);
    bool RenameProjectItem(const NLS::Editor::AssetBrowserItem& item, const std::string& newName);
    bool ModifyAssetLabel(const NLS::Editor::AssetBrowserItem& item, const std::string& label, bool add);
    bool RenameProjectFileThroughUndo(
        const std::filesystem::path& source,
        const std::filesystem::path& destination,
        std::string assetIdentifier = {});
    bool ImportExternalFilesIntoCurrentFolder(const std::vector<std::filesystem::path>& sourcePaths);
    bool ImportExternalFilesIntoFolder(
        const std::vector<std::filesystem::path>& sourcePaths,
        const std::filesystem::path& destinationFolder);
    void ImportNewAssetsIntoFolder(const std::filesystem::path& destinationFolder);
    // One Assets menu for every surface, mirroring the editor popup menu: the
    // clicked item, folder, or empty area only chooses the context the same
    // command list operates on.
    enum class ContextMenuKind
    {
        None,
        Item,
        Background,
        SavedSearch,
        Create
    };
    void CloseContextMenu();
    void OpenItemContextMenu(
        const NLS::Editor::AssetBrowserItem& item,
        AssetBrowserPoint anchor,
        bool fromFolderTree);
    void OpenBackgroundContextMenu(AssetBrowserPoint anchor);
    void OpenSavedSearchContextMenu(int savedSearchIndex, AssetBrowserPoint anchor);
    void OpenCreateContextMenu(AssetBrowserPoint anchor);
    void BuildOpenContextMenu(const Maths::Vector2 origin, const Maths::Vector2 surface);
    void BuildContextMenuItems();
    [[nodiscard]] std::vector<UI::GenericMenuItem> BuildCreateMenuItems(
        const std::string& targetProjectRelativeFolder,
        const std::filesystem::path& targetAbsoluteFolder);
    /// @brief Updates the shared hover and release destination for a browser drag.
    /// @param event Pointer sample in panel coordinates.
    void UpdateFolderDragTarget(const UI::UIEvent& event);
    /// @brief Applies completed file commands and starts the next reference scan.
    void PumpFolderMoves();
    bool CopyProjectBrowserItemToFolder(
        const NLS::Editor::AssetBrowserItem& item,
        const std::filesystem::path& targetAbsoluteFolder);
    bool SaveHierarchyObjectAsPrefabIntoFolder(
        Engine::GameObject* gameObject,
        const std::string& targetProjectRelativeFolder,
        const std::filesystem::path& targetAbsoluteFolder);
    struct ThumbnailTextureHandle;

    /// @brief Forwards a completed preview only to the matching live search request.
    /// @param result Result published on the editor thread.
    void DeliverSearchPreview(const AssetThumbnailServiceResult& result);

    /// @brief Requests a native texture view without waiting for disk reads or GPU upload.
    /// @param item Published primary texture.
    /// @return Ready or pending delivery, or null to use the static preview.
    [[nodiscard]] std::shared_ptr<const AssetThumbnailServiceResult> RequestSearchTexture(const AssetBrowserItem& item);

    /// @brief Advances visible texture requests and releases abandoned interests.
    /// @param reset Cancel all loads when the catalog or device changes.
    void PumpSearchTextures(bool reset);

    /// @brief Creates a noninteractive image using a resolved view and its atlas coordinates.
    /// @param name Image element name.
    /// @param texture View resolved from the current device.
    /// @param selected Apply the selected grid tile tint.
    /// @return A fitted image or null for an invalid view.
    [[nodiscard]] static std::unique_ptr<UI::Image> MakeThumbnailImage(
        const std::string& name, const ThumbnailTextureHandle& texture, bool selected = false);
    /// @brief Finds the file icon still needed by a browser row or picker viewport.
    /// @param key Icon cache key.
    /// @return A borrowed source while a client displays the icon.
    const AssetFileIconSource* FindVisibleFileIcon(const std::string& key) const;
    /// @brief Withdraws queued work after the last visible client releases an icon.
    /// @param key Icon cache key.
    void ReleaseUnusedFileIcon(const std::string& key);
    /// @brief Releases retired viewport requests before the next decode selection.
    /// @param keys File icons that lost their last picker subscriber.
    void ReleasePickerIcons(const std::vector<std::string>& keys);
    /**
     * @brief Resolves the published GPU image for an exact packed thumbnail.
     * @param normalizedPath Normalized path including the cache key after the final hash.
     * @return A drawable texture while that generation is resident, otherwise an empty handle.
     */
    ThumbnailTextureHandle ResolvePublishedThumbnail(const std::string& normalizedPath) const;
    ThumbnailTextureHandle ResolveCachedThumbnailTextureHandle(
        const std::filesystem::path& imagePath,
        bool queueIfMissing,
        NLS::Render::TextureColorSpace colorSpace);
    bool LoadCachedThumbnailTexture(const std::string& normalizedPath);
    bool LoadDecodedCachedThumbnailTexture(ThumbnailTextureDecodeResult result);
    void MarkCachedThumbnailTextureUploadRetryableFailure(const std::string& normalizedPath);
    void ApplyThumbnailServiceResult(
        const NLS::Editor::AssetThumbnailServiceResult& generated);
	[[nodiscard]] size_t RecoverVisiblePendingThumbnailPresentations(double nowSeconds);
	void PumpThumbnailGeneration(
		bool allowGpuPreviewStart,
		bool allowHeavyGpuPreview,
		bool allowPreviewRenderWarmup,
		bool sceneViewCameraNavigationActive);
	bool EnsureThumbnailPreviewRenderer();
	void ShutdownThumbnailPipeline();
	bool IsEditorWindowClosing() const;
	bool IsEditorSceneReadbackValidationActive() const;
	bool IsStandardPbrShaderPassPrewarmPending() const;
    static ThumbnailTextureDecodeResult DecodeCachedThumbnailTexture(
        std::string normalizedPath,
        NLS::Render::TextureColorSpace colorSpace);
    void QueueCachedThumbnailTextureLoad(
        const std::filesystem::path& imagePath,
        NLS::Render::TextureColorSpace colorSpace);
    void PumpQueuedCachedThumbnailTextureLoads(size_t maxDecodeStartsPerFrame);
    void StartQueuedCachedThumbnailTextureDecodes(size_t maxDecodeStartsPerFrame);
    void ConsumeCompletedCachedThumbnailTextureDecodes();
    void PumpCurrentFolderItemsRefresh();
    void PumpProjectFolderTreeRefresh();
    void RefreshProjectAssetSubAssetSnapshotCache();
    void StartCurrentFolderItemsRefresh(
        const std::filesystem::path& projectRoot,
        std::string selectedFolder,
        NLS::Editor::AssetBrowserBuildOptions buildOptions);
    void StartNextCurrentFolderItemsRefresh();
    void StartProjectFolderTreeRefresh(
        const std::filesystem::path& projectRoot,
        NLS::Editor::AssetBrowserFolderTreeBuildOptions treeOptions);
    void DiscardProjectFolderTreeRefresh();
    void PumpRetiredProjectAssetDatabaseRefreshes();
    static std::shared_ptr<AssetDatabaseRetirementState> SharedProjectAssetDatabaseRetirementState();
    void AbandonProjectAssetDatabaseRefreshFuture(std::future<AssetDatabaseRefreshResult>& future);
    void RetireProjectAssetDatabaseResult(AssetDatabaseRefreshResult result);
    void ScheduleProjectAssetDatabaseRetirementWorker();
    void RetireCurrentProjectAssetDatabase();
    void DiscardProjectAssetDatabaseRefresh();
    void PumpObjectReferencePickerEntriesRefresh();
    void RequestObjectReferencePickerEntriesRefresh();
    void StartNextObjectReferencePickerEntriesRefresh();
    void InvalidateObjectReferencePickerEntriesRefresh();
    void EnsureThumbnailTextureDeviceIdentity();
    void DestroyCachedThumbnailTextures(bool force);
    void ReleaseCachedThumbnailTexture(const std::string& normalizedPath);
    void PruneCachedThumbnailTextures();
    /// @brief Samples visible cards after a rebuild or a retained update, including images already attached.
    void ObserveVisibleThumbnailFrame() const;
    void UpdateThumbnailGenerationScope();
public:
    static const std::string __FILENAMES_CHARS;

private:
    std::string m_engineAssetFolder;
    std::string m_projectAssetFolder;
    std::string m_editorAssetFolder;
    std::unique_ptr<AssetBrowserLayout> m_browserLayout;
    std::string m_selectedProjectFolder = "Assets";
    std::optional<NLS::Editor::AssetBrowserActionIdentity> m_selectedProjectItem;
    NLS::ListenerID m_editorSelectionListener = NLS::InvalidListenerID;
    std::optional<NLS::Editor::AssetBrowserRevealTarget> m_pendingReveal;
    bool m_revealSelectedItem = false;
    std::string m_pingedProjectPath;
    double m_pingHighlightExpiresAt = 0.0;
    std::string m_projectSearchQuery;
    NLS::Editor::AssetBrowserSearchScope m_searchScope = NLS::Editor::AssetBrowserSearchScope::CurrentFolder;
    std::string m_labelFilter;
    int m_importLogFilter = 0;
    std::string m_effectiveNameQuery;
    NLS::Editor::AssetBrowserItemType m_effectiveTypeFilter = NLS::Editor::AssetBrowserItemType::All;
    std::vector<std::string> m_effectiveLabels;
    std::vector<std::string> m_effectivePackNames;
    std::unordered_set<std::string> m_hiddenPackages;
    bool m_showHiddenPackages = false;
    bool m_foldersFirst = true;
    std::vector<std::string> m_packageIds;
    std::string m_packageIdsProjectRoot;
    std::vector<std::string> m_effectiveReferencedBy;
    double m_searchApplyDeadline = 0.0;
    bool m_searchWasSearching = false;
    bool m_focusSearchRequested = false;
    std::string m_effectivePathGlob;
    int m_effectiveImportLogFilter = 0;
    NLS::Editor::AssetBrowserSearchScope m_effectiveSearchScope =
        NLS::Editor::AssetBrowserSearchScope::CurrentFolder;
    // True while this panel publishes its own selection so the selection
    // listener does not treat the event as external and re-ping itself.
    bool m_internalSelectionChange = false;
    bool m_twoColumnLayout = true;
    // Popup for breadcrumb segment/overflow menus; must outlive the click that opens it.
    UI::GenericMenu m_breadcrumbMenu;
    bool m_sidebarFocused = false;
    int m_sidebarFocusIndex = 0;
    int m_sidebarPageRows = 10;
    bool m_revealSidebarRow = false;
    // Recently expanded group keys -> expand time, for fade-in.
    std::unordered_map<std::string, double> m_groupFadeStart;
    double m_lastThumbnailPruneAt = 0.0;
    // Latest `git status` overlay state (project-relative path -> XY).
    std::map<std::string, std::string> m_vcsStatus;
    std::future<std::map<std::string, std::string>> m_vcsStatusFuture;
    bool m_vcsStatusFutureValid = false;
    bool m_vcsStatusLoaded = false;
    uint64_t m_vcsStatusGeneration = 0u;
    uint64_t m_vcsStatusFutureGeneration = 0u;
    bool m_selectedDuringSearch = false;
    std::string m_lastBrowseFolder = "Assets";
    NLS::Editor::AssetBrowserItemType m_projectTypeFilter = NLS::Editor::AssetBrowserItemType::All;
    ContextMenuKind m_contextMenuKind = ContextMenuKind::None;
    bool m_contextMenuFromFolderTree = false;
    bool m_contextMenuHosted = false;
    std::shared_ptr<UI::GenericMenu> m_contextMenuControl = std::make_shared<UI::GenericMenu>();
    mutable bool m_browserLocked = false;
    bool m_prefsLoaded = false;
    std::vector<std::string> m_favoriteFolders;
    bool m_favoritesLoaded = false;
    struct SavedSearchFilter
    {
        std::string name;
        std::string folder;
        std::string query;
        NLS::Editor::AssetBrowserItemType type = NLS::Editor::AssetBrowserItemType::All;
        float thumbnailSize = 0.0f;
        NLS::Editor::AssetBrowserSearchScope searchScope = NLS::Editor::AssetBrowserSearchScope::CurrentFolder;
        // Stable identity assigned on creation/migration; lets rows and
        // reordering survive renames and duplicate display names.
        std::string id;
    };
    std::vector<SavedSearchFilter> m_savedSearches;
    bool m_savedSearchesLoaded = false;
    int m_contextSavedSearchIndex = -1;
    std::optional<NLS::Editor::AssetBrowserActionIdentity> m_selectionAnchor;
    double m_lastContextMenuAt = 0.0;
    float m_sidebarWidthOverride = 0.0f;
    bool m_splitterDragging = false;
    float m_splitterStartX = 0.0f;
    float m_splitterStartWidth = 0.0f;
    NLS::Editor::AssetBrowserPoint m_contextMenuAnchor;
    std::optional<NLS::Editor::AssetBrowserItem> m_pressedDragItem;
    std::vector<NLS::Editor::AssetBrowserItem> m_dragSourceItems;
    /// @brief A queued folder operation owns its paths independently of the displayed entries.
    struct FolderMove
    {
        std::filesystem::path source;
        std::filesystem::path destination;
        std::string identifier;
        bool importDirectory = false;
    };
    /// @brief Prepares a move or stages an external import outside the UI thread.
    /// @param move Source and destination to validate and scan for references.
    void PrepareFolderMove(const FolderMove& move);
    /// @brief Presents the most recent copy counts on the UI thread.
    /// @param move External folder being staged.
    /// @param publishing Whether the prepared tree is ready for the undo command.
    void PresentFolderImportProgress(const FolderMove& move, bool publishing);
    /// @brief Retires the shared editor task and any associated import window.
    /// @param state Terminal state of the folder operation.
    /// @param detail Folder name or failure detail.
    void FinishFolderMoveTask(EditorTaskState state, const std::string& detail);
    /// @brief Closes the folder progress window after the final import pass.
    /// @param state Outcome of the scheduled asset import.
    void FinishFolderAssetImport(EditorTaskState state);
    /// @brief Copy counts shared with a worker that can outlive this browser.
    struct FolderImportProgress
    {
        std::mutex mutex;
        std::optional<std::pair<size_t, size_t>> counts;
        bool dirty = true;
    };
    std::shared_ptr<FolderImportProgress> m_folderImportProgress;
    EditorTaskHandle m_folderAssetImportTask;
    std::queue<FolderMove> m_folderMoves;
    std::future<UndoCommandPtr> m_preparedMove;
    EditorTaskHandle m_moveTask;
    std::string m_dropTargetFolderPath;
    std::string m_dropTargetHoverPath;
    double m_dropTargetHoverSince = 0.0;
    // Folder highlighted while a Hierarchy object drag hovers this panel. The scene-object drag
    // never touches m_dropTargetFolderPath, which belongs to the browser's own file drag.
    std::string m_externalSceneObjectDropFolder;
    NLS::Editor::AssetBrowserPoint m_pressPosition;
    NLS::Editor::AssetBrowserPoint m_dragPosition;
    bool m_assetBrowserDragging = false;
    bool m_dragCopyMode = false;
    AssetDragStarter m_assetDragStarter;
    std::unordered_map<uint64_t, std::string> m_folderDropTargets;
    NLS::Editor::AssetBrowserGridLayout m_gridLayout;
    float m_gridViewportHeight = 0.0f;
    float m_thumbnailSize = 64.0f;
    float m_gridOffset = 0.0f;
    float m_previousFrameSeconds = 0.0f;
    double m_previousFrameAt = 0.0;
    std::optional<AssetBrowserItem> m_contextItem;
    std::string m_lastActivatedItem;
    double m_lastActivatedAt = 0.0;
    NLS::Editor::AssetBrowserFolderNode m_projectFolderTree;
    std::vector<NLS::Editor::AssetBrowserItem> m_unfilteredCurrentFolderItems;
    std::vector<NLS::Editor::AssetBrowserItem> m_currentFolderItems;
    std::shared_ptr<const NLS::Editor::EditorAssetSnapshotIndex> m_projectAssetSubAssetSnapshotIndex;
    std::vector<NLS::Editor::AssetBrowserDisplayItem> m_projectDisplayItems;
    std::vector<NLS::Editor::AssetBrowserBreadcrumbSegment> m_currentBreadcrumb;
    NLS::Editor::AssetThumbnailFeatureConfig m_thumbnailFeatureConfig;
    NLS::Editor::AssetThumbnailService m_thumbnailService;
    double m_lastMaterialThumbnailDirtyPollAt = 0.0;
    std::unordered_map<std::string, uint64_t> m_materialThumbnailEditRevisions;
	    std::shared_ptr<NLS::Editor::ResidentPrefabPreviewRegistry> m_residentPrefabPreviewRegistry;
	    uint64_t m_lastResidentPrefabThumbnailWakeRevision = 0u;
	    NLS::Editor::AssetThumbnailRenderScheduler m_thumbnailRenderScheduler;
	    std::shared_ptr<NLS::Editor::AssetThumbnailPool> m_assetThumbnailPool;
	    std::unordered_map<std::string, NLS::Editor::AssetThumbnail> m_assetThumbnailsByCacheKey;
	    std::shared_ptr<NLS::Editor::EditorThumbnailPreviewRenderer> m_thumbnailPreviewRenderer;
    std::shared_ptr<NLS::Editor::StaticPreviewThumbnailRenderer> m_scriptedStaticPreviewRenderer;
    std::shared_ptr<NLS::Editor::ThumbnailRendererRegistry> m_thumbnailRendererRegistry;
    bool m_thumbnailPipelineShutdown = false;
    double m_heavyGpuThumbnailGenerationDeferredUntil = 0.0;
    double m_sceneLoadThumbnailGateStartedAt = 0.0;
    double m_assetBrowserInteractiveUntil = 0.0;
    std::optional<int> m_assetBrowserUiFeedbackPriorityThroughFrame;
    std::vector<NLS::Editor::AssetBrowserItem> m_visibleThumbnailItems;
    std::vector<AssetBrowserItem> m_prefetchThumbnailItems;
    std::unordered_set<std::string> m_prefetchThumbnailImagePaths;
    bool m_visibleThumbnailItemsKnown = false;
    // Item keys and image paths the cached content actually draws. Thumbnail results and textures outside this set can
    // change without invalidating the content, which keeps off-screen prefetch from rebuilding the whole grid.
    std::unordered_set<std::string> m_visibleThumbnailItemKeys;
    std::unordered_set<std::string> m_visibleThumbnailImagePaths;
    /// @brief Layout and item identity for a visible grid placeholder.
    struct GridThumbnailSlot
    {
        std::string key;
        std::string id;
        size_t index;
        float displaySize;
        float previewInset;
        float previewRadius;
        float opacity;
        uint16_t gridFontSize;
        bool selected;
        bool onStrip;
        bool hasBoundPreview = false;

        /// @brief Adds the label and preview nodes for this slot to the given card.
        void AddLabel(UI::UIElement& card, const AssetBrowserItem& item,
            const AssetBrowserGridLayout& gridLayout, bool focused, bool displayPreview) const;

        /// @brief Adds the thumbnail image node for this slot to the given card.
        void AddImage(UI::UIElement& card, const ThumbnailTextureHandle& texture,
            std::unique_ptr<UI::Image> image, bool hasPreview) const;
    };
    std::vector<GridThumbnailSlot> m_gridThumbnailSlots;
    std::unordered_set<std::string> m_uploadedThumbnailPaths;
    std::unordered_map<std::string, NLS::Editor::AssetFileIconSource> m_visibleFileIcons;
    AssetFileIconSubscriptions m_pickerIcons;
    struct SearchTextureLoad
    {
        AssetThumbnailRequest request;
        std::weak_ptr<AssetThumbnailServiceResult> delivery;
        bool submitted = false;
    };
    std::future<void> m_searchIndexPreparation;
    std::unordered_map<std::string, SearchTextureLoad> m_searchTextureLoads;
    std::unordered_map<std::string, uint64_t> m_searchGpuViews;
    std::unordered_map<std::string, std::weak_ptr<AssetThumbnailServiceResult>> m_searchDeliveries;
    uint64_t m_visibleThumbnailFingerprint = 0u;
    size_t m_visibleThumbnailCount = 0u;
    uint32_t m_visibleThumbnailRequestSize = 0u;
    std::vector<NLS::Editor::AssetBrowserItem> m_pendingThumbnailScopeItems;
    size_t m_pendingThumbnailScopeOffset = 0u;
    NLS::Editor::AssetThumbnailRequestBuildContext m_pendingThumbnailRequestContext;
    bool m_thumbnailScopeBuildInProgress = false;
    bool m_projectDisplayItemsDirty = true;
    std::unordered_map<std::string, NLS::Editor::AssetThumbnailServiceResult> m_thumbnailResultsByItemKey;
	std::unordered_map<std::string, std::vector<std::string>> m_thumbnailItemKeyByCacheKey;
	std::unordered_map<std::string, std::vector<std::string>> m_thumbnailItemKeyByPresentationKey;
    struct ThumbnailTextureCacheEntry
    {
        NLS::Render::Texture2D* texture = nullptr;
        std::shared_ptr<NLS::Render::RHITextureView> textureView;
        void* textureId = nullptr;
        uint32_t width = 0u;
        uint32_t height = 0u;
        std::list<std::string>::iterator lruPosition;
        bool atlas = false;
        std::string atlasPageKey;
        uint32_t atlasPageGeneration = 0u;
        NLS::Editor::AssetThumbnailAtlas::UvRect uv;
    };
    enum class ThumbnailTextureSource
    {
        Standalone,
        Atlas
    };
    struct ThumbnailTextureHandle
    {
        void* textureHandle = nullptr;
        uint32_t width = 0u;
        uint32_t height = 0u;
        ThumbnailTextureSource source = ThumbnailTextureSource::Standalone;
        NLS::Editor::AssetThumbnailAtlas::UvRect uv;
        uint32_t pageGeneration = 0u;
    };
    struct ThumbnailTextureDecodeResult
    {
        std::string normalizedPath;
        std::vector<uint8_t> rgbaPixels;
        uint32_t width = 0u;
        uint32_t height = 0u;
        NLS::Render::TextureColorSpace colorSpace =
            NLS::Render::TextureColorSpace::Linear;
    };
    struct PendingThumbnailTextureUpload
    {
        uint64_t requestId = 0u;
        uint32_t width = 0u;
        uint32_t height = 0u;
        std::optional<NLS::Editor::AssetThumbnailAtlas::Allocation> atlasAllocation;
    };
    struct ThumbnailAtlasPageHandle
    {
        std::shared_ptr<NLS::Render::RHITexture> texture;
        std::shared_ptr<NLS::Render::RHITextureView> textureView;
        void* textureId = nullptr;
        uint32_t pageSize = 0u;
        uint32_t pageGeneration = 0u;
    };
    struct InFlightThumbnailTextureDecode
    {
        std::string normalizedPath;
        NLS::Render::TextureColorSpace colorSpace =
            NLS::Render::TextureColorSpace::Linear;
        std::future<ThumbnailTextureDecodeResult> future;
    };
    struct ObjectReferencePickerRefreshKey
    {
        const NLS::Editor::EditorAssetSnapshotIndex* snapshotIndexIdentity = nullptr;
        const void* lifetimeIdentity = nullptr;

        bool operator==(const ObjectReferencePickerRefreshKey&) const = default;
    };
    struct ObjectReferencePickerRefreshRequest
    {
        ObjectReferencePickerRefreshKey key;
        std::shared_ptr<const NLS::Editor::EditorAssetSnapshotIndex> snapshotIndex;
    };
    struct ObjectReferencePickerRefresh
    {
        ObjectReferencePickerRefreshKey key;
        struct Result
        {
            std::vector<NLS::Editor::ObjectReferencePickerEntry> entries;
            std::string diagnostic;
        };
        std::future<Result> future;
    };

    struct AssetDatabaseRefreshResult
    {
        std::shared_ptr<const NLS::Editor::AssetDatabasePublishedState> snapshot;
        std::string diagnostic;
    };
    struct AssetDatabaseRetirementState
    {
        std::mutex mutex;
        std::vector<AssetDatabaseRefreshResult> pending;
        std::vector<std::future<AssetDatabaseRefreshResult>> pendingFutures;
        bool workerRunning = false;
    };
    struct AssetDatabaseRefresh
    {
        std::filesystem::path root;
        std::future<AssetDatabaseRefreshResult> future;
    };
    struct CurrentFolderItemsRefreshKey
    {
        std::filesystem::path projectRoot;
        std::string selectedFolder;
        const NLS::Editor::AssetDatabasePublishedState* databaseSnapshotIdentity = nullptr;
        const NLS::Editor::EditorAssetSnapshotIndex* snapshotIndexIdentity = nullptr;
        std::shared_ptr<const uint8_t> sourceStateIdentity;
        NLS::Editor::AssetBrowserBuildOptions buildOptions;

        bool operator==(const CurrentFolderItemsRefreshKey&) const = default;
    };
    struct CurrentFolderItemsRefreshRequest
    {
        CurrentFolderItemsRefreshKey key;
        std::shared_ptr<const NLS::Editor::AssetDatabasePublishedState> databaseSnapshot;
        std::shared_ptr<const NLS::Editor::EditorAssetSnapshotIndex> snapshotIndex;
    };
    struct CurrentFolderItemsRefresh
    {
        struct Result
        {
            NLS::Editor::AssetBrowserPresentationBundle bundle;
            std::string diagnostic;
        };
        CurrentFolderItemsRefreshKey key;
        std::future<Result> future;
    };
    struct ProjectFolderTreeRefresh
    {
        uint64_t generation = 0u;
        std::filesystem::path projectRoot;
        std::string selectedFolder;
        std::future<NLS::Editor::AssetBrowserFolderNode> future;
    };
    struct WatcherStartupResult
    {
        AssetFileWatcher engineAssetsWatcher;
        AssetFileWatcher projectAssetsWatcher;
        NLS::Core::AssetDiagnostics diagnostics;
    };
    std::unordered_map<std::string, ThumbnailTextureCacheEntry> m_thumbnailTexturesByPath;
    NLS::Editor::AssetThumbnailAtlas m_thumbnailAtlas;
    std::unordered_map<std::string, ThumbnailAtlasPageHandle> m_thumbnailAtlasPagesByKey;
    std::unordered_map<std::string, PendingThumbnailTextureUpload> m_pendingThumbnailTextureUploadsByPath;
    std::string m_nextPendingThumbnailTextureUploadPollPath;
    std::unordered_map<std::string, uint64_t> m_thumbnailTextureRetryAfterFrameByPath;
    std::list<std::string> m_thumbnailTextureLru;
    std::unordered_set<std::string> m_thumbnailTexturesUsedThisFrame;
    std::unordered_set<std::string> m_thumbnailTexturesPendingRelease;
    std::vector<std::string> m_thumbnailTextureLoadQueue;
    std::unordered_map<std::string, NLS::Render::TextureColorSpace>
        m_thumbnailTextureColorSpacesByPath;
    std::unordered_set<std::string> m_thumbnailTexturesQueuedForLoad;
    std::unordered_set<std::string> m_thumbnailTexturesFailedToLoad;
    std::vector<InFlightThumbnailTextureDecode> m_thumbnailTextureDecodes;
    std::unordered_set<std::string> m_thumbnailTexturesDecoding;
    std::unordered_set<std::string> m_thumbnailTexturesRetryAfterDecode;
    std::future<size_t> m_standardPbrShaderPassPrewarm;
    bool m_standardPbrShaderPassPrewarmQueued = false;
    bool m_standardPbrShaderPassPrewarmCompleted = false;
    bool m_thumbnailPreviewRenderWarmupCompleted = false;
    double m_lightGpuThumbnailGenerationDeferredUntil = 0.0;
	double m_visiblePendingPresentationRecoveryAfter = 0.0;
	size_t m_visiblePendingPresentationRecoveryOffset = 0u;
    uint64_t m_thumbnailTextureFrameSerial = 0u;
    uint64_t m_thumbnailTextureDeviceIdentity = 0u;
    std::optional<ObjectReferencePickerRefresh> m_objectReferencePickerRefresh;
    std::optional<ObjectReferencePickerRefreshRequest> m_pendingObjectReferencePickerRefresh;
    NLS::Editor::AssetBrowserLatestRequestCoordinator<ObjectReferencePickerRefreshKey>
        m_objectReferencePickerRefreshCoordinator;
    std::shared_ptr<const uint8_t> m_objectReferencePickerLifetimeIdentity = std::make_shared<const uint8_t>(0u);
    NLS::Editor::AssetBrowserAsyncRefreshState m_objectReferencePickerRefreshState;
    bool m_objectReferencePickerRefreshRequested = false;
    std::string m_lastThumbnailGenerationScopeKey;
    bool m_thumbnailGenerationScopeDirty = true;
    uint64_t m_previewEffectsRevision = 0u;
    std::future<bool> m_previewShaderRefresh;
    double m_nextPreviewShaderRefresh = 0.0;
    std::shared_ptr<const NLS::Editor::AssetDatabasePublishedState> m_projectAssetDatabaseSnapshot;
    std::filesystem::path m_projectAssetDatabaseRoot;
    bool m_projectAssetDatabaseReady = false;
    std::optional<AssetDatabaseRefresh> m_projectAssetDatabaseRefresh;
    std::vector<AssetDatabaseRefresh> m_retiredProjectAssetDatabaseRefreshes;
    NLS::Editor::AssetBrowserAsyncRefreshState m_projectAssetDatabaseRefreshState;
    std::shared_ptr<AssetDatabaseRetirementState> m_projectAssetDatabaseRetirementState =
        SharedProjectAssetDatabaseRetirementState();
    bool m_projectAssetDatabaseRefreshQueuedAfterInFlight = false;
    std::optional<CurrentFolderItemsRefresh> m_currentFolderItemsRefresh;
    std::optional<CurrentFolderItemsRefreshRequest> m_pendingCurrentFolderItemsRefresh;
    NLS::Editor::AssetBrowserLatestRequestCoordinator<CurrentFolderItemsRefreshKey>
        m_currentFolderItemsRefreshCoordinator;
    NLS::Editor::AssetBrowserAsyncRefreshState m_currentFolderItemsRefreshState;
    std::optional<ProjectFolderTreeRefresh> m_projectFolderTreeRefresh;
    std::vector<ProjectFolderTreeRefresh> m_retiredProjectFolderTreeRefreshes;
    ProjectBrowserTextDialogState m_projectBrowserTextDialog;
    std::vector<std::filesystem::path> m_projectAssetClipboardPaths;
    bool m_projectAssetClipboardCut = false;
    ProjectBrowserInlineRenameState m_projectBrowserInlineRename;
    bool m_projectDeleteShortcutAwaitingRelease = false;
    bool m_projectDeleteActionAwaitingRelease = false;
    double m_projectDeleteActionSuppressedUntil = 0.0;
    NLS::Editor::AssetBrowserExternalDroppedFileQueue m_pendingExternalDroppedFiles;
    uint64_t m_windowDroppedFilesListener = 0u;
    uint64_t m_assetUndoHistoryListener = 0u;
    std::unordered_set<std::string> m_expandedProjectFolders;
    std::unordered_set<std::string> m_expandedProjectAssetItems;
    AssetFileWatcher m_engineAssetsWatcher;
    AssetFileWatcher m_projectAssetsWatcher;
    std::vector<std::filesystem::path> m_deferredEngineWatcherChanges;
    std::vector<std::filesystem::path> m_deferredProjectWatcherChanges;
    std::future<WatcherStartupResult> m_watcherStartup;
    bool m_watchersStartupQueued = false;
    bool m_watchersReadyRefreshQueued = false;
    bool m_refreshRequested = false;
    double m_refreshRequestedAfter = 0.0;
    bool m_projectFolderTreeRefreshRequested = false;
    bool m_startupWatcherPreimportGateOpen = true;
    bool m_projectAssetPreimportRunning = false;
    uint64_t m_projectAssetPresentationGeneration = 0u;
    uint64_t m_projectFolderTreeRefreshGeneration = 0u;
    std::optional<NLS::Editor::AssetPreimportRequest> m_pendingProjectAssetPreimportRequest;
    std::vector<std::string> m_pendingProjectAssetPreimportExternalWatcherScopeKeys;
    std::unordered_map<std::string, AssetBrowserWatcherSuppressionRecord>
        m_assetBrowserUndoWatcherSuppressions;
};
} // namespace NLS::Editor
