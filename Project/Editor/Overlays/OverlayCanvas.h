#pragma once

#include "Overlays/Overlay.h"
#include "Panels/SceneViewOverlayDrag.h"
#include "Panels/SceneViewOverlayResize.h"

#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace NLS::Editor
{
// One overlay row in the Overlay Menu: user-controlled overlays that opt into the menu, with
// the menu itself excluded. `label` is the compact docked-toggle text.
struct OverlayMenuEntry
{
    std::string id;
    std::string displayName;
    std::string label;
    std::string icon;
    std::string group;
    int priority = -100000;
    bool visible = true;
    bool transient = false;
};

// Scene View owns the preset files because it owns the layout path; the canvas renders the
// Overlay Menu rows and calls back through these hooks.
struct OverlayPresetHooks
{
    std::function<std::vector<std::string>()> list;
    std::function<bool(const std::string&)> save;
    std::function<bool(const std::string&)> apply;
    std::function<bool(const std::string&)> remove;
    // The preset dropdown shows the applied preset and marks unsaved edits with '*'.
    std::function<std::string()> current;
    std::function<bool()> dirty;
};

// The expanded/collapsed state of catalog groups is stored separately from the overlay layout,
// so expanding a group does not mark a preset dirty.
using OverlayCatalogGroupState = std::unordered_map<std::string, bool>;
struct OverlayMenuStateHooks
{
    std::function<OverlayCatalogGroupState()> load;
    std::function<void(const OverlayCatalogGroupState&)> save;
};

// Window-owned overlay instances. Input is resolved against the window's reconciled
// visual tree, whose elements also own focus and pointer capture.
class OverlayCanvas final
{
public:
    using Changed = std::function<void(bool committed)>;
    explicit OverlayCanvas(SceneViewOverlayLayout& layout) : m_layout(layout) {}
    ~OverlayCanvas();
    OverlayCanvas(const OverlayCanvas&) = delete;
    OverlayCanvas& operator=(const OverlayCanvas&) = delete;

    // Reflected overlay types are discovered and constructed lazily: reflection may finish
    // registering types after the window constructor, so the canvas picks them up while building.
    void Attach(UI::Panel& window, Changed changed = {});
    bool Add(std::unique_ptr<Overlay> overlay);
    bool Remove(std::string_view id);
    void Detach();
    [[nodiscard]] Overlay* Find(std::string_view id) const;
    [[nodiscard]] bool IsExpanded(std::string_view id) const;
    [[nodiscard]] bool OwnsPointer(Maths::Vector2 panelPoint) const;
    [[nodiscard]] bool HasActiveInteraction() const;
    /**
     * @brief Checks whether the previous canvas can stay attached for another frame.
     * @return True if visible content is stable and no transient UI needs updating.
     */
    [[nodiscard]] bool CanRetainContent() const;
    [[nodiscard]] bool HasPresentingInteraction() const;
    void CancelInteraction();
    void SetVisible(std::string_view id, bool visible);
    void ToggleCollapsed(std::string_view id);
    void ToggleFolded(std::string_view id);
    // Escape / outside click dismissal for transient canvas UI (collapsed popup or header menu).
    [[nodiscard]] bool DismissTransient();
    // Opens the reflection-driven overlay catalog (visibility toggles per overlay).
    void OpenCatalogMenu(Maths::Vector2 position);

    /// @brief A command or checked option in a canvas menu.
    struct MenuAction
    {
        std::string label;
        std::function<void()> invoke;
        bool selected = false;
        std::string group;
    };

    /// @brief Opens a menu above the docked strips, anchored to the clicked control.
    /// @param id Owner overlay identifier.
    /// @param control Live event target in the panel tree.
    /// @param actions Menu rows retained across tree rebuilds.
    void OpenToolbarMenu(std::string_view id, const UI::UIElement& control, std::vector<MenuAction> actions);

    /// @brief Builds the controls inside a toolbar popup on each canvas rebuild.
    using PopupContent = std::function<void(UI::UIElement&, Maths::Rect)>;

    /// @brief Opens an interactive settings panel outside the toolbar clip.
    /// @param id Owner overlay identifier.
    /// @param control Live anchor in the panel tree.
    /// @param size Preferred content dimensions before viewport clipping.
    /// @param build Populates the settings controls in the supplied local bounds.
    void OpenToolbarPanel(std::string_view id, const UI::UIElement& control, Maths::Vector2 size, PopupContent build);
    void SetPresetHooks(OverlayPresetHooks hooks);
    void SetMenuStateHooks(OverlayMenuStateHooks hooks);
    // The "Enable Overlays" switch; the Overlay Menu itself stays reachable.
    void SetOverlaysEnabled(bool enabled);
    [[nodiscard]] bool AreOverlaysEnabled() const;
    // Rows the Overlay Menu docked toolbar and catalog popup both render, sorted by menu
    // priority. Entries with `menuEntry == false` stay out of the user-controlled list.
    [[nodiscard]] std::vector<OverlayMenuEntry> GetMenuEntries() const;
    [[nodiscard]] bool IsOverlayVisible(std::string_view id) const;
    // Transient overlays are shown as a modal popup at `position` instead of docking.
    bool ShowPopup(std::string_view id, Maths::Vector2 position);
    void ClosePopup();
    [[nodiscard]] bool IsPopupOpen(std::string_view id) const;
    /// @brief Measures the scene image before the render target and overlays are built.
    /// @param viewport Full overlay canvas in window-local coordinates.
    /// @param retain Whether the host still has the previous tree and its view state.
    /// @return Camera image inside the edge toolbars and any displacing dynamic panels.
    [[nodiscard]] Maths::Rect ResolveContentRect(Maths::Rect viewport, bool retain = false);

    void Build(UI::UIElement& parent, Maths::Rect viewport);
    // Toolbar container scroll state lives in the layout so ResolveRects can shift the
    // overflowing section by the same offset the canvas renders.
    void SetToolbarScrollOffset(SceneViewOverlayDock dock, SceneViewOverlaySection section, float offset);
    [[nodiscard]] float GetToolbarScrollOffset(SceneViewOverlayDock dock,
                                               SceneViewOverlaySection section) const;

private:
    struct Entry
    {
        std::unique_ptr<Overlay> overlay;
        bool presenting = false;
        std::unique_ptr<UI::UIElement> measuredToolbar;
        bool available = false;
    };
    /**
     * @brief Checks the content required by the current overlay presentation.
     * @param entry Measured overlay.
     * @return Whether the existing controls can be reused.
     */
    [[nodiscard]] bool CanRetainEntry(const Entry& entry) const;

    struct Grip
    {
        std::string id;
        uint32_t pointerId;
        Maths::Vector2 size;
        bool launcher;
        Maths::Vector2 pointer;
        std::optional<OverlayDropCandidate> origin;
        Maths::Vector2 preferred;
        bool moved = false;
    };
    struct Resize
    {
        std::string id;
        uint32_t pointerId;
        OverlayResizeEdge edge;
        Maths::Vector2 down;
        Maths::Rect startRect;
        SceneViewOverlayState startState;
    };
    struct DynamicPanelResize
    {
        SceneViewOverlayDock dock;
        uint32_t pointerId;
        float startWidth = 0.0f;
        float startPointerX = 0.0f;
    };
    // Dynamic-panel chunk edge drag. Deltas are incremental so each move redistributes the
    // height immediately, as a per-frame translation difference.
    struct ChunkDrag
    {
        std::string id;
        uint32_t pointerId = 0u;
        float startPointerY = 0.0f;
        float applied = 0.0f;
    };
    struct HeaderMenu
    {
        std::string id;
        Maths::Vector2 position{};
        // Catalog mode lists every overlay with a visibility toggle instead of one overlay's
        // Hide/Collapse/Reset actions.
        bool catalog = false;
        std::optional<Maths::Rect> anchor;
        std::vector<MenuAction> actions;
        Maths::Vector2 contentSize{};
        PopupContent build;
        float scrollOffset = 0;
    };
    // Tab overflow: the menu lists every member of a container when its tabs do not fit.
    struct ContainerMenu
    {
        std::string anchorId;
        Maths::Vector2 position{};
    };

    void SyncReflectedOverlays();
    void Notify(bool committed);
    /// @brief Checks whether an active interaction needs fresh controls every frame.
    /// @return True for moving chrome, dynamic popups or interacting overlay content.
    [[nodiscard]] bool NeedsContinuousBuild() const;
    void CancelGrip();
    void HideContent(Entry& entry);
    void RetireLiveLayers(std::string_view id);
    void AppendGrip(UI::UIElement& frame, const OverlayDescriptor& desc, const OverlayFrame& placement,
                    float containerTabHeight = 0.0f, bool fillFrame = false);
    void AppendResizeHandles(UI::UIElement& frame, const OverlayDescriptor& desc, const OverlayFrame& placement,
                             float containerTabHeight = 0.0f);
    void CancelResize();
    void BindDrag(UI::UIElement& handle, const std::string& id, Maths::Rect rect, float tabHeight, bool launcher);
    void AppendLauncher(UI::UIElement& parent, const OverlayDescriptor& desc, Maths::Rect rect, Maths::Rect viewportRect);
    void AppendDynamicPanelWidthDraggers(UI::UIElement& parent, const std::unordered_map<int, Maths::Rect>& zones);
    void AppendToolbarScrollControls(UI::UIElement& parent, Maths::Rect viewport,
                                     const std::unordered_map<std::string, Maths::Vector2>& preferredSizes);
    void CancelDynamicPanelResize();
    void MeasureOverlays(Maths::Rect viewport);
    /**
     * @brief Checks the canvas size and visible overlay set before reusing measurements.
     * @param viewport Panel-local canvas bounds.
     * @return Whether all previous layout inputs are still valid.
     */
    [[nodiscard]] bool CanReuseMeasurement(Maths::Rect viewport) const;
    bool AppendFrame(UI::UIElement& parent, Overlay& overlay, const OverlayFrame& placement, bool popup,
                     bool folded = false, const Maths::Rect* dragFrameRect = nullptr);
    std::unique_ptr<UI::UIElement> BuildOverlayContent(Overlay& overlay, const OverlayFrame& placement);
    // Tab containers render one frame with a tab strip; only the active member's content exists.
    bool AppendContainer(UI::UIElement& parent, std::span<Overlay* const> members, Overlay& active,
                         const OverlayFrame& placement, bool folded = false, const Maths::Rect* dragFrameRect = nullptr);
    void AppendBackdrop(UI::UIElement& parent, Maths::Rect viewport, const std::string& id);
    void OpenHeaderMenu(std::string_view id, Maths::Vector2 position);
    void CloseHeaderMenu();
    // Only the overlay under the pointer is highlighted (or every overlay in a hovered group).
    // The catalog owns the set so the next Build can outline exactly those frames.
    bool SetOverlayHighlight(std::string_view id, bool highlighted);
    void SetOverlayGroupHighlight(std::span<const std::string> ids, bool highlighted);
    void ClearOverlayHighlights();
    void RefreshOverlayHighlights();
    [[nodiscard]] bool IsOverlayHighlighted(std::string_view id) const;
    // Clears the collapsed/transient popup id and its transient anchor.
    void ClearPopup();
    void AppendHeaderMenu(UI::UIElement& parent, Maths::Rect viewport);
    void OpenAnchoredMenu(HeaderMenu menu, const UI::UIElement& control);
    void AppendMenuRows(UI::UIElement& parent, Maths::Rect viewport, const std::vector<MenuAction>& rows);
    void AppendCatalogMenu(UI::UIElement& parent, Maths::Rect viewport);
    void SaveCatalogGroupState() const;
    void OpenContainerMenu(std::string_view anchorId, Maths::Vector2 position);
    void AppendContainerMenu(UI::UIElement& parent, Maths::Rect viewport);
    [[nodiscard]] std::unordered_map<std::string, Maths::Rect> ResolveDragRects();
    [[nodiscard]] OverlayDropTarget ResolveDropPreview(const std::unordered_map<std::string, Maths::Rect>& rects, Maths::Vector2 pointer) const;
    OverlayDropTarget UpdateGrip(Maths::Vector2 pointer);
    void AppendDropPreview(UI::UIElement& parent, const OverlayDropTarget& preview);

    SceneViewOverlayLayout& m_layout;
    UI::Panel* m_window = nullptr;
    Changed m_changed;
    std::vector<Entry> m_entries;
    std::optional<Grip> m_grip;
    std::string m_draggedLauncher;
    std::optional<Resize> m_resize;
    std::optional<DynamicPanelResize> m_dynamicPanelResize;
    std::optional<ChunkDrag> m_chunkDrag;
    // The pre-render measurement is consumed by the immediately following canvas build.
    bool m_measurementPending = false;
    bool m_measurementReused = false;
    bool m_contentRetainable = false;
    std::unordered_map<std::string, Maths::Vector2> m_preferredSizes;
    std::optional<HeaderMenu> m_headerMenu;
    std::optional<ContainerMenu> m_containerMenu;
    // Which overlay groups the menu has expanded; the built-in group starts open.
    std::unordered_map<std::string, bool> m_catalogGroupExpanded;
    OverlayMenuStateHooks m_menuStateHooks;
    std::unordered_set<std::string> m_highlightedOverlays;
    // The frame or launcher that represents each overlay this frame. Hover updates the class on
    // these retained elements directly, so a catalog hover does not need to rebuild the window.
    std::unordered_map<std::string, UI::UIElement*> m_highlightTargets;
    OverlayPresetHooks m_presetHooks;
    // The catalog is rebuilt every frame; the draft name survives so typing is not lost.
    std::string m_presetNameDraft = "Preset";
    std::string m_popup;
    // Set when m_popup is a transient overlay; the popup then anchors at this point.
    std::optional<Maths::Vector2> m_popupPosition;
    bool m_syncedOverlays = false;
    Maths::Rect m_viewport{};
};
}
