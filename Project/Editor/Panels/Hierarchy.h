#pragma once

#include "Inspector/EditorSelectionService.h"
#include "UI/EditorDragAndDrop.h"
#include "Panels/HierarchyTreeState.h"

#include <Engine/PrimitiveType.h>
#include <UI/Controls/GenericMenu.h>
#include <UI/Panels/Panel.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace NLS::Engine
{
    class GameObject;
    class Scene;
    struct PrefabArtifact;
}

namespace NLS::UI
{
    struct UIEvent;
}

namespace NLS::Editor
{
class IconPainter;
class MenuBar;
struct EditorAssetDragPayload;
enum class PrefabDragReplaceAction : uint8_t;

class Hierarchy : public UI::Panel
{
public:
    using SceneSource = std::function<Engine::Scene*()>;
    using SceneListSource = std::function<std::vector<Engine::Scene*>()>;
    // Called once when a hierarchy row drag crosses its threshold. The editor uses it to start the
    // global scene-object drag so the Inspector can accept the drop.
    using SceneObjectDragStarter = std::function<void(std::vector<InspectorTargetHandle>)>;
    Hierarchy(const std::string& title, bool opened, SceneSource sceneSource = {},
        IconPainter* iconPainter = nullptr, SceneListSource sceneListSource = {});
    ~Hierarchy() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
    /// @brief Tracks the current scene projection and interaction state.
    void PrepareContent() override;
    void SetSceneObjectDragStarter(SceneObjectDragStarter starter)
    {
        m_sceneObjectDragStarter = std::move(starter);
    }
    // The lock button lives on the window tab: a locked hierarchy stops following the global
    // selection. The Dock shows the button because this panel reports itself lockable (Panel
    // lock infrastructure).
    [[nodiscard]] bool IsLockable() const override { return true; }
    // Frame/Ping: expands ancestors, scrolls the row in and flashes it.
    void PingIdentity(uint64_t identity);
    void SetSortMode(HierarchySortMode mode) { m_treeState.sortMode = mode; }
    [[nodiscard]] HierarchySortMode GetSortMode() const { return m_treeState.sortMode; }
    void SetColumnVisible(const std::string& columnId, bool visible);
    [[nodiscard]] bool IsColumnVisible(const std::string& columnId) const;
    void ResetColumns() { m_treeState.columns.clear(); m_treeState.columnOrder.clear(); }
    // Column reorder (header drag in the UI; this is the testable seam).
    void MoveColumn(const std::string& columnId, size_t newIndex);
    [[nodiscard]] std::vector<std::string> GetColumnOrder() const;
    // Query builder blocks: kind 0=text, 1=type (t:), 2=exclude type (-t:),
    // 3=exclude name (-). BuildQueryString is the pure reconstruction used
    // by the builder bar and unit tests.
    struct QueryBlock
    {
        int kind = 0;
        std::string value;
        bool operator==(const QueryBlock&) const = default;
    };
    [[nodiscard]] static std::string BuildQueryString(const std::vector<QueryBlock>& blocks);

    /**
     * @brief Clears the reorder preview when a row is dragged outside its source hierarchy.
     * @param accepted True when another panel accepted the drop and owns the result.
     */
    void HandleDragOutside(bool accepted)
    {
        if (!m_dragging)
            return;
        if (accepted)
            CancelDrag();
        else
            m_dropTarget = {};
    }

    [[nodiscard]] const HierarchyTreeState& GetTreeState() const { return m_treeState; }
    [[nodiscard]] const std::vector<uint64_t>& GetVisibleRowIdentities() const { return m_visibleRowIdentities; }
    void SetSearchText(std::string text);
    void SetSearchMode(HierarchySearchMode mode);
    [[nodiscard]] HierarchySearchMode GetSearchMode() const { return m_treeState.searchMode; }
    void SetScrollOffset(float offset);
    [[nodiscard]] float GetScrollOffset() const { return m_treeState.scrollOffset; }
    void SetExpanded(uint64_t identity, bool expanded);
    [[nodiscard]] bool IsExpanded(uint64_t identity) const;
    bool SelectIdentity(uint64_t identity, SelectionOperation operation = SelectionOperation::Replace);
    bool MoveSelection(int offset);
    bool ChangeSelectedExpansion(bool expanded);
    void CollapseAll();
    void ExpandAll();
    void ClearSelection();
    void SelectAllVisible();

    [[nodiscard]] bool IsContextMenuOpen() const { return m_contextMenuControl->IsOpen(); }
    /**
     * @brief Presents a pending context menu in the shared popup after panel input.
     * @param popup Editor popup that receives input above docked panels.
     * @param surface Main window client size in logical points.
     * @param focused Panel currently holding keyboard focus, or null if none.
     */
    void SyncContextMenu(MenuBar& popup, Maths::Vector2 surface, const UI::Panel* focused);
    [[nodiscard]] size_t GetContextMenuRowCount() const { return m_contextMenuRowCount; }
    [[nodiscard]] bool TryGetFirstRowCentre(Maths::Vector2& out);
    bool OpenContextMenuAt(float x, float y);
    void InvalidateBuild();

    // The editor's global asset drag. `localPosition` is panel-content space; hovering shows the
    // same row drop indicator an internal drag uses, and `delivered` creates the asset at the
    // hovered row/scene root through the existing undo command.
    DragVisualMode HandleExternalAssetDrag(const EditorAssetDragPayload* payload,
                                           Maths::Vector2 localPosition, bool delivered);
    // True while an external asset drag hovers a valid row/scene-root target.
    [[nodiscard]] Engine::GameObject* GetDefaultParentObject() const;

    /// @brief Reports whether the current row drag has a valid reparenting target.
    /// @return True when release would apply a local move.
    [[nodiscard]] bool HasRowDropTarget() const
    {
        return m_dragging && m_dropTarget.placement != DropPlacement::None;
    }

    [[nodiscard]] bool HasExternalAssetDropTarget() const
    {
        return m_externalAssetDrag && m_dropTarget.placement != DropPlacement::None;
    }

protected:
    void OnFocusChanged(bool focused) override;

private:
    enum class ContextCommand : uint8_t
    {
        None,
        Focus,
        Rename,
        Duplicate,
        Delete,
        CreateEmptyChild,
        HideWithChildren,
        ShowWithChildren,
        HideThisObject,
        ShowThisObject,
        CreatePrimitive,
        CreateWithComponent,
        SetActiveScene,
        SaveScene,
        SaveSceneAs,
        LoadSceneAdditive,
        SaveAllScenes,
        RemoveScene,
        SavePrefabStage,
        ClosePrefabStage,
        Cut,
        Copy,
        Paste,
        PasteAsChildLocal,
        PasteAsChildWorld,
        SelectAll,
        DeselectAll,
        InvertSelection,
        SelectChildren,
        FindReferences,
        SetDefaultParent,
        ClearDefaultParent,
        ExpandAllCmd,
        CollapseAllCmd,
        OpenPrefabContext,
        SelectPrefabAsset,
        SelectPrefabRoot,
        UnpackPrefab,
        UnpackPrefabCompletely,
        DiscardSceneChanges,
        UnloadScene,
        FindSceneInProject,
        AddNewScene,
        ToggleColumn,
        ResetColumnsCmd,
        ToggleStretchName,
    };

    struct ContextCommandBinding
    {
        ContextCommand action = ContextCommand::None;
        size_t entryIndex = 0u;
        bool opensSubmenu = false;
        Engine::PrimitiveType primitive = Engine::PrimitiveType::Cube;
        std::string componentTypeName;
        std::string columnId;
    };

    enum class DropPlacement : uint8_t
    {
        None,
        Upon,
        Before,
        After,
        SceneRoot
    };

    struct DropTarget
    {
        uint64_t identity = 0u;
        DropPlacement placement = DropPlacement::None;
        // Requested insertion index among the parent's children (or the scene roots when
        // dropping before/after a root object); SIZE_MAX means append at the end.
        size_t siblingIndex = static_cast<size_t>(-1);
    };

    [[nodiscard]] Engine::Scene* DisplayedScene() const;
    [[nodiscard]] std::vector<Engine::Scene*> DisplayedScenes() const;
    [[nodiscard]] Engine::Scene* ResolveSceneHeader(uint64_t identity) const;
    [[nodiscard]] Engine::GameObject* ResolveObject(uint64_t identity) const;
    [[nodiscard]] UI::UIElement* HitRow(Maths::Vector2 position);
    [[nodiscard]] uint64_t RowAt(Maths::Vector2 position);
    /// @brief Appends scene objects in display order to the panel's snapshot.
    /// @param scene Scene containing the objects.
    /// @param sceneIdentity Identity of the scene header.
    void AppendSceneItems(const Engine::Scene& scene, uint64_t sceneIdentity);
    /// @brief Identifies source and ordering changes that require a fresh scene traversal.
    /// @param scenes Scenes in display order.
    /// @return Revision of the flattened hierarchy.
    [[nodiscard]] uint64_t GetItemsRevision(const std::vector<Engine::Scene*>& scenes) const;
    /// @brief Identifies changes in the set of rows independent of the viewport.
    /// @param itemsRevision Revision of the source hierarchy.
    /// @return Revision of the projected rows.
    [[nodiscard]] uint64_t GetRowsRevision(uint64_t itemsRevision) const;
    /// @brief Updates the viewport after a scroll within the same projected tree.
    /// @param root Retained panel content.
    /// @param width Panel width in points.
    /// @param height Panel height in points.
    void UpdateContent(UI::UIElement& root, float width, float height) override;
    /// @brief Populates visible rows, retaining objects that stay inside the viewport.
    /// @param viewport Attached or newly created list container.
    void PopulateViewport(UI::UIElement& viewport);
    [[nodiscard]] std::string SceneHeaderTitle(const Engine::Scene& scene) const;
    void BeginDrag(uint64_t identity);
    [[nodiscard]] DropTarget GetDropTarget(Maths::Vector2 position);
    [[nodiscard]] DropTarget GetExternalAssetDropTarget(Maths::Vector2 position);
    void ApplyDrop(const DropTarget& target);
    void CancelDrag();
    void CreateRootGameObject();
    void EnsureRowVisible(uint64_t identity);
    void SelectRow(uint64_t identity, uint32_t modifiers);
    void SyncSelection();
    void HandleKey(UI::UIEvent& event);
    void BindRowEvents(UI::UIElement& row, uint64_t identity);
    bool BeginRename(uint64_t identity);
    void EndRename(bool accept, bool restoreFocus = true);
    // Inline Tag/Layer column cell editing (kind 1 = Tag, 2 = Layer).
    void BeginCellEdit(uint64_t identity, int kind);
    void EndCellEdit(bool accept, bool restoreFocus = true);
    void FrameObject(const Engine::GameObject& object) const;
    void CloseContextMenu();
    void BuildOpenContextMenu(Maths::Vector2 origin, Maths::Vector2 surface);
    void BuildDragReplaceMenu();
    void BuildContextMenuItems();
    void ExecuteDragReplaceMenuAction(PrefabDragReplaceAction action);
    void HandleContextCommand(const ContextCommandBinding& binding);
    void SyncSearchWithSceneView();
    [[nodiscard]] std::vector<Engine::GameObject*> CollectSelectedObjects() const;
    void FrameAndRenameCreated();
    void PasteClipboard(bool asChild, bool keepWorldTransform);
    void CopyCutSelection(bool cut);
    void SetExpandedRecursive(uint64_t identity, bool expanded);
    [[nodiscard]] Engine::GameObject* ResolveDefaultParent() const;
    // Per-stage view state (saved per stage and restored on stage navigation).
    [[nodiscard]] std::string CurrentStageKey() const;
    void CaptureStageSnapshot(const std::string& key);
    void RestoreStageSnapshot(const std::string& key);
    void SavePersistedViewState();
    void LoadPersistedViewState();

    SceneSource m_sceneSource;
    IconPainter* m_iconPainter = nullptr;
    SceneListSource m_sceneListSource;
    /// @brief A column's placement shared by the header and virtualized rows.
    struct ColumnLayout
    {
        std::string id;
        float x = 0.0f;
        float width = 0.0f;
        bool visible = false;
    };
    /// @brief Looks up a column in the current viewport.
    /// @param id Name of the column.
    /// @return Current geometry or an empty hidden column.
    [[nodiscard]] const ColumnLayout& GetColumnLayout(std::string_view id) const;
    std::vector<ColumnLayout> m_columnLayouts;
    HierarchyTreeState m_treeState;
    std::vector<uint64_t> m_visibleRowIdentities;
    std::unordered_set<uint64_t> m_objectIdentities;
    std::unordered_set<uint64_t> m_sceneHeaders;
    std::unordered_map<uint64_t, Engine::Scene*> m_sceneByIdentity;
    std::unordered_map<uint64_t, std::size_t> m_displayIndexByIdentity;
    std::size_t m_displayedRowCount = 0u;
    Maths::Rect m_viewport{};
    float m_drawnScrollOffset = 0.0f;
    uint64_t m_selectionRevision = 0u;
    uint64_t m_renameIdentity = 0u;
    std::string m_renameDraft;
    uint64_t m_cellEditIdentity = 0u;
    int m_cellEditKind = 0;
    std::string m_cellEditDraft;
    uint64_t m_pressedIdentity = 0u;
    DropTarget m_dropTarget;
    bool m_externalAssetDrag = false;
    uint64_t m_dragReplaceTargetIdentity = 0u;
    std::shared_ptr<const NLS::Engine::PrefabArtifact> m_dragReplaceArtifact;
    std::string m_dragReplacePrefabSubAssetKey;
    EditorAssetDragPayload m_dragReplacePayload {};
    bool m_dragReplaceMenuOpenedForDrag = false;
    uint64_t m_externalDragHoverIdentity = 0u;
    std::chrono::steady_clock::time_point m_externalDragHoverSince{};
    std::unordered_set<uint64_t> m_expandedBeforeExternalDrag;
    bool m_externalDragAutoExpanded = false;
    std::chrono::steady_clock::time_point m_lastExternalEdgeScroll{};
    std::vector<uint64_t> m_dragRows;
    SceneObjectDragStarter m_sceneObjectDragStarter;
    std::unordered_set<uint64_t> m_collapsedScenes;
    uint64_t m_sceneHeader = 0u;
    Maths::Vector2 m_pressPosition{};
    bool m_dragging = false;
    uint64_t m_contextMenuIdentity = 0u;
    Maths::Vector2 m_contextMenuAnchor{};
    size_t m_contextMenuRowCount = 0u;
    bool m_contextMenuBackground = false;
    bool m_columnMenuOpen = false;
    std::shared_ptr<UI::GenericMenu> m_contextMenuControl = std::make_shared<UI::GenericMenu>();
    bool m_contextMenuHosted = false;
    bool m_queryBuilderOpen = false;
    std::string m_columnResizeId;
    float m_columnResizeStartX = 0.0f;
    float m_columnResizeStartW = 0.0f;
    std::string m_columnDragId;
    std::vector<QueryBlock> m_queryBlocks;
    bool m_queryBlocksSeeded = false;
    uint64_t m_itemsRevision = 0u;
    uint64_t m_rowsRevision = 0u;
    std::vector<HierarchyTreeItem> m_items;
    std::vector<HierarchyVisibleRow> m_rows;
    static Hierarchy* s_lastInteractedHierarchy;
    // Locked windows keep their displayed selection instead of following the
    // global selection; internal selects set this flag around their sync.
    bool m_acceptSelectionSync = false;
    mutable uint64_t m_pingIdentity = 0u;
    mutable std::chrono::steady_clock::time_point m_pingUntil{};
    uint64_t m_defaultParentIdentity = 0u;
    bool m_pendingRenameCreated = false;
    size_t m_searchMatchCount = 0u;
    uint64_t m_dragHoverIdentity = 0u;
    std::chrono::steady_clock::time_point m_dragHoverSince{};
    std::unordered_set<uint64_t> m_expandedBeforeDrag;
    bool m_dragAutoExpanded = false;
    std::chrono::steady_clock::time_point m_lastEdgeScroll{};
    struct StageViewSnapshot
    {
        std::unordered_set<uint64_t> expandedIds;
        std::unordered_set<uint64_t> collapsedScenes;
        float scrollOffset = 0.0f;
        std::string searchString;
        HierarchySearchMode searchMode = HierarchySearchMode::All;
        HierarchySortMode sortMode = HierarchySortMode::ChildOrder;
        std::vector<HierarchyColumnState> columns;
        std::vector<std::string> columnOrder;
        bool stretchNameColumn = true;
    };
    std::unordered_map<std::string, StageViewSnapshot> m_stageSnapshots;
    std::string m_loadedStageKey;
    bool m_persistedLoaded = false;
};
}
