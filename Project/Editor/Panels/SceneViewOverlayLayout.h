#pragma once

#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace NLS::Editor
{
// There are nine dock zones. A zone holds two sections (Before/After a spacer), and each
// section orders its overlays by index.
enum class SceneViewOverlayDock : uint8_t
{
    TopToolbar,
    BottomToolbar,
    LeftToolbar,
    RightToolbar,
    LeftColumn,
    RightColumn,
    Floating,
    LeftDynamicPanel,
    RightDynamicPanel
};

enum class SceneViewOverlaySection : uint8_t
{
    Before,
    After
};

/// @brief Content styles available to an overlay.
enum class SceneViewOverlayLayoutMode : uint8_t
{
    Panel,
    HorizontalToolbar,
    VerticalToolbar
};

/// @brief Stores the floating frame origin relative to the closest viewport corner.
struct OverlayFloatingAnchor
{
    bool right = false;
    bool bottom = false;
    float offsetX = 0.0f;
    float offsetY = 0.0f;

    /// @brief Compares the persisted corner and offset.
    /// @param other Anchor to compare.
    /// @return Whether both anchors have the same position.
    bool operator==(const OverlayFloatingAnchor& other) const = default;
};

struct SceneViewOverlayState
{
    std::string id;
    SceneViewOverlayDock dock = SceneViewOverlayDock::TopToolbar;
    SceneViewOverlaySection section = SceneViewOverlaySection::Before;
    bool visible = true;
    // Two ways of hiding content: collapsed replaces the panel with its compact launcher button,
    // folded keeps the header and hides the content underneath it.
    bool collapsed = false;
    bool folded = false;
    float foldHeight = 0.0f;
    SceneViewOverlayLayoutMode layout = SceneViewOverlayLayoutMode::Panel;
    // Runtime capabilities come from the overlay, independently of the saved preference.
    std::optional<SceneViewOverlayLayoutMode> declaredLayout;
    bool toolbarItems = false;

    /// @brief Checks whether the overlay can create the requested content.
    /// @param mode Candidate content style.
    /// @return True when a factory exists for this style.
    [[nodiscard]] bool SupportsLayout(SceneViewOverlayLayoutMode mode) const
    {
        return mode == SceneViewOverlayLayoutMode::Panel || toolbarItems || declaredLayout == mode;
    }

    int order = 0;
    NLS::Maths::Rect floatingRect{8.0f, 8.0f, 320.0f, 32.0f};
    std::optional<OverlayFloatingAnchor> floatingAnchor;
    uint64_t zOrder = 0u;
    // User size wins over the declared preferred size once they resize the overlay.
    NLS::Maths::Vector2 size{};
    bool sizeOverridden = false;
    // Runtime-only: an overlay without resize handles always asks its descriptor for the
    // current size, so a drag must not pin it to the size it had before the content changed.
    bool autoSize = false;
    // Overlays sharing a non-empty container id render as tabs of one frame; only the member
    // with the highest z-order is shown. Persisted with the layout.
    std::string containerId;
    NLS::Maths::Vector2 minSize{24.0f, 22.0f};
    NLS::Maths::Vector2 maxSize{4096.0f, 4096.0f};
    // Per-overlay chunk height inside a dynamic panel. Negative means auto: the preferred
    // content height decides, floored at the minimum chunk.
    float chunkHeight = -1.0f;
    // Runtime-only: cleared when the canvas registers the overlay so the descriptor supplies
    // fold height and size limits once. Persisted entries keep the loaded layout/collapse state.
    bool metadataLoaded = false;
    // Placement (dock/section/order/visible) is older than the v3 layout fields; a v2 file still
    // owns those values even though it has no folded/layout data.
    bool placementLoaded = false;
};

class SceneViewOverlayLayout final
{
public:
    /// @brief Width of the narrow dynamic panel, including the tool padding.
    static constexpr float ToolbarPanelWidth = 66.0f;

    SceneViewOverlayState& Ensure(std::string_view id, SceneViewOverlayDock defaultDock,
        NLS::Maths::Rect defaultFloatingRect);
    [[nodiscard]] const SceneViewOverlayState* Find(std::string_view id) const;
    [[nodiscard]] const std::unordered_map<std::string, SceneViewOverlayState>& GetStates() const { return m_states; }
    [[nodiscard]] bool IsCollapsed(std::string_view id) const;
    [[nodiscard]] bool IsFolded(std::string_view id) const;
    [[nodiscard]] bool IsVisible(std::string_view id) const;
    void SetVisible(std::string_view id, bool visible);
    void ToggleCollapsed(std::string_view id);
    void SetFolded(std::string_view id, bool folded);
    void ToggleFolded(std::string_view id);
    /// @brief Switches the user's preferred content style and expands the overlay.
    /// @param id Overlay identifier.
    /// @param layout Requested content style.
    void SetLayout(std::string_view id, SceneViewOverlayLayoutMode layout);

    /// @brief Resolves the user's preference against the current container.
    /// @param state Overlay placement and content capabilities.
    /// @return The active layout, or no value when only a launcher fits the container.
    [[nodiscard]] std::optional<SceneViewOverlayLayoutMode> ActiveLayout(const SceneViewOverlayState& state) const;
    void Configure(std::string_view id, SceneViewOverlayLayoutMode defaultLayout, bool folded,
                   float foldHeight, NLS::Maths::Vector2 minSize, NLS::Maths::Vector2 maxSize,
                   SceneViewOverlaySection defaultSection = SceneViewOverlaySection::Before,
                   int defaultOrder = -1, bool defaultVisible = true, bool autoSize = false, bool toolbarItems = false);
    // A floating overlay comes to the front whenever the user presses anywhere on it.
    void BringToFront(std::string_view id);

    // The size the overlay should use right now, after the min/max clamp and collapse.
    [[nodiscard]] NLS::Maths::Vector2 ResolveSize(std::string_view id, NLS::Maths::Vector2 preferredSize) const;
    [[nodiscard]] NLS::Maths::Rect ResolveRect(std::string_view id, NLS::Maths::Rect viewport,
        NLS::Maths::Vector2 preferredSize) const;
    // Resolves every listed overlay in one pass so a section stacks with the real sibling sizes.
    // A section lays out in index order from its own edge; the After section is pushed to the
    // trailing edge by the spacer, so its index 0 sits leftmost/topmost inside the group.
    [[nodiscard]] std::unordered_map<std::string, NLS::Maths::Rect> ResolveRects(
        NLS::Maths::Rect viewport,
        const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes) const;
    void SetSize(std::string_view id, NLS::Maths::Vector2 size);
    void ResetSize(std::string_view id);
    /// @brief Commits a floating resize and recomputes its corner anchor.
    /// @param id Overlay identifier.
    /// @param rect Resized frame in panel coordinates.
    /// @param viewport Visible area in the same coordinates.
    void SetFloatingRect(std::string_view id, Maths::Rect rect, Maths::Rect viewport);
    // Drop commit: zone + section + index, as resolved by ResolveOverlayDropTarget.
    void SetDock(std::string_view id, SceneViewOverlayDock dock, SceneViewOverlaySection section, int index);
    // Tab groups: members sharing a container id are laid out as one slot and rendered as tabs.
    void SetContainer(std::string_view id, std::string_view containerId);
    // Dragging a tab container moves its anchor; these normalise the anchor's size (the tab
    // strip is chrome, not content) and copy its placement to the members on drop.
    void NormalizeContainerDrag(std::string_view anchorId, float tabHeight);
    void SyncContainerMembers(std::string_view anchorId);
    void ApplyState(std::string_view id, const SceneViewOverlayState& state);

    bool BeginDrag(std::string_view id, NLS::Maths::Vector2 pointer,
                   NLS::Maths::Rect viewport, NLS::Maths::Vector2 preferredSize,
                   std::optional<NLS::Maths::Rect> currentRect = std::nullopt);
    bool UpdateDrag(NLS::Maths::Vector2 pointer, NLS::Maths::Rect viewport,
        NLS::Maths::Vector2 preferredSize);
    bool EndDrag(NLS::Maths::Vector2 pointer, NLS::Maths::Rect viewport,
                 NLS::Maths::Vector2 preferredSize, bool allowDock = true);
    /// @brief Updates the temporary layout without changing the stored preference.
    /// @param dock Container under the pointer, or Floating when no zone is picked.
    void SetDragTarget(SceneViewOverlayDock dock);
    void CancelDrag();

    [[nodiscard]] bool IsDragging() const { return !m_draggingId.empty(); }
    [[nodiscard]] bool IsDragging(std::string_view id) const { return m_draggingId == id; }

    bool Load(const std::filesystem::path& path);
    bool Save(const std::filesystem::path& path) const;

    // Dynamic-panel chunks carry their own height, persisted per overlay. A negative height
    // means auto: the preferred content height decides, floored at the minimum chunk.
    [[nodiscard]] float GetChunkHeight(std::string_view id) const;
    void SetChunkHeight(std::string_view id, float height);
    // Drag a chunk edge: growing the chunk takes space from the chunks below it, shrinking
    // hands space back to the first expandable chunk below, exactly like RequestChunkHeightChange.
    void ResizeDynamicPanelChunk(std::string_view id, float delta,
                                 const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes);

    // The Overlay Menu can switch every overlay off at once. The menu itself stays reachable so
    // the switch can be turned back on. The flag round-trips through the layout file.
    [[nodiscard]] bool OverlaysEnabled() const { return m_overlaysEnabled; }
    void SetOverlaysEnabled(bool enabled) { m_overlaysEnabled = enabled; }

    // Visible dynamic panels shrink the rendered content instead of covering it. The flag
    // round-trips through the layout file.
    [[nodiscard]] bool DynamicPanelsDisplace() const { return m_dynamicPanelsDisplace; }
    void SetDynamicPanelsDisplace(bool displace) { m_dynamicPanelsDisplace = displace; }

    // A dynamic panel is one full-height container per side. Its width is shared by every
    // member; zero means "use the widest member's preferred width".
    /// @brief Resolves a side panel's current width without changing its saved width.
    /// @param dock Left or right dynamic panel.
    /// @param autoWidth Width requested by visible members.
    /// @param viewportWidth Available window width, or zero for the intrinsic size.
    /// @return Width of the displayed panel in layout points.
    [[nodiscard]] float ResolveDynamicPanelWidth(SceneViewOverlayDock dock, float autoWidth, float viewportWidth = 0.0f) const;
    void SetDynamicPanelWidth(SceneViewOverlayDock dock, float width);
    // The chunk column scrolls as one content list. The offset is runtime-only; it is not
    // written to the layout file.
    [[nodiscard]] float GetDynamicPanelScrollOffset(SceneViewOverlayDock dock) const;
    void SetDynamicPanelScrollOffset(SceneViewOverlayDock dock, float offset);
    [[nodiscard]] float DynamicPanelOverflow(SceneViewOverlayDock dock, NLS::Maths::Rect viewport,
                                             const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes) const;
    [[nodiscard]] float ClampDynamicPanelScrollOffset(SceneViewOverlayDock dock, float offset,
                                                      NLS::Maths::Rect viewport,
                                                      const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes) const;
    /// @brief Layout of the side containers and the rendered camera image in canvas coordinates.
    struct DockBounds
    {
        static constexpr float Divider = 1.0f;
        static constexpr float ColumnMargin = 2.0f;
        Maths::Rect insideToolbars;
        Maths::Rect scene;
        float dynamicWidths[2]{};
    };

    /// @brief Measures visible edge strips before positioning individual overlays.
    /// @param viewport Full overlay canvas.
    /// @param preferredSizes Measured sizes of the participating overlays.
    /// @return Inner bounds, scene image and dynamic panel widths in logical points.
    [[nodiscard]] DockBounds ResolveDockBounds(Maths::Rect viewport, const std::unordered_map<std::string, Maths::Vector2>& preferredSizes) const;
    // Minimized keeps only the members' folded headers at the minimum container width.
    [[nodiscard]] bool IsDynamicPanelMinimized(SceneViewOverlayDock dock) const;
    void SetDynamicPanelMinimized(SceneViewOverlayDock dock, bool minimized);
    [[nodiscard]] bool IsDynamicPanelToolbar(SceneViewOverlayDock dock) const;
    void SetDynamicPanelToolbar(SceneViewOverlayDock dock, bool toolbar);
    // The full container state machine: Panel (chunks enabled) -> Minimized (folded headers)
    // -> Toolbar (vertical toolbar items).
    enum class DynamicPanelState : uint8_t
    {
        Panel,
        Minimized,
        Toolbar
    };
    [[nodiscard]] DynamicPanelState GetDynamicPanelState(SceneViewOverlayDock dock) const;
    void SetDynamicPanelState(SceneViewOverlayDock dock, DynamicPanelState state);

    /// @brief Applies saved placement and container settings, preserving registered content capabilities.
    /// @param preset Loaded overlay layout.
    void ApplyPreset(const SceneViewOverlayLayout& preset);

    /// @brief Compares user-facing settings, excluding transient scroll, focus and input state.
    /// @param baseline Snapshot taken after applying or saving a preset.
    /// @return True if the preset has no unsaved edits.
    [[nodiscard]] bool MatchesPreset(const SceneViewOverlayLayout& baseline) const;

    // Toolbar containers scroll when their section overflows. Offsets are runtime state keyed
    // by dock/section and clamped against the same extents the canvas renders.
    void SetToolbarScrollOffset(SceneViewOverlayDock dock, SceneViewOverlaySection section, float offset);
    [[nodiscard]] float GetToolbarScrollOffset(SceneViewOverlayDock dock,
                                               SceneViewOverlaySection section) const;
    [[nodiscard]] float ToolbarOverflow(SceneViewOverlayDock dock, SceneViewOverlaySection section,
                                        Maths::Rect viewport, const std::unordered_map<std::string, Maths::Vector2>& preferredSizes) const;
    [[nodiscard]] float ClampToolbarScrollOffset(SceneViewOverlayDock dock,
                                                 SceneViewOverlaySection section, float offset, Maths::Rect viewport,
                                                 const std::unordered_map<std::string, Maths::Vector2>& preferredSizes) const;

private:
    static std::string DockName(SceneViewOverlayDock dock);
    static SceneViewOverlayDock ParseDock(std::string_view value);
    static std::string SectionName(SceneViewOverlaySection section);
    static SceneViewOverlaySection ParseSection(std::string_view value);
    static std::string LayoutName(SceneViewOverlayLayoutMode layout);
    static SceneViewOverlayLayoutMode ParseLayout(std::string_view value);
    SceneViewOverlayState* FindMutable(std::string_view id);
    [[nodiscard]] bool UseDynamicToolbarOnDrop(const SceneViewOverlayState& state, SceneViewOverlayDock dock) const;
    static bool IsVerticalStrip(SceneViewOverlayDock dock);
    [[nodiscard]] float DynamicPanelContentHeight(SceneViewOverlayDock dock,
                                                  const std::unordered_map<std::string, NLS::Maths::Vector2>& preferredSizes) const;

    std::unordered_map<std::string, SceneViewOverlayState> m_states;
    std::string m_draggingId;
    std::optional<SceneViewOverlayState> m_beforeDrag;
    SceneViewOverlayDock m_dragTarget = SceneViewOverlayDock::Floating;
    NLS::Maths::Vector2 m_dragOffset{};
    NLS::Maths::Vector2 m_dragSize{};
    uint64_t m_zSequence = 0u;
    bool m_overlaysEnabled = true;
    bool m_dynamicPanelsDisplace = false;
    // Left/right dynamic-panel widths. Zero follows the widest member.
    float m_dynamicPanelWidth[2] = {0.0f, 0.0f};
    float m_dynamicPanelScroll[2] = {0.0f, 0.0f};
    bool m_dynamicPanelMinimized[2] = {false, false};
    bool m_dynamicPanelToolbar[2] = {false, false};
    std::unordered_map<std::string, float> m_toolbarScrollOffsets;
};
}
