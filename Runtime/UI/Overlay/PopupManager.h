#pragma once

#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Overlay/OverlayStack.h"
#include "UI/Core/VisualPanel.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace NLS::UI
{
// Where an overlay is placed relative to its anchor. A popup that always opened
// at the same corner would fall off the surface near the right or bottom edge, so
// the host flips placement when the preferred side does not fit.
enum class EOverlaySide : uint8_t
{
    Below,
    Above,
    Right,
    Left
};

struct OverlayPlacement
{
    EOverlaySide preferred = EOverlaySide::Below;
    // Distance from the anchor rect to the overlay rect, in surface units.
    float offset = 2.0f;
    // Keep this much space between the overlay and the surface edge when
    // flipping or shifting it back into view.
    float surfaceMargin = 4.0f;
    // Allow the overlay to leave the surface on the axis it is anchored on. Off by
    // default: a popup the user cannot see is worse than one that moved.
    bool allowOverflow = false;
};

// What the host needs to know about one frame before it can place overlays.
struct OverlayFrame
{
    // Surface size in layout units. Used to keep overlays inside the surface.
    NLS::Maths::Vector2 surfaceSize{};
    float dpiScale = 1.0f;
    uint64_t frameId = 0u;
};

// One request to open an overlay.
//
// The content tree is built by the caller and handed over. The host owns it from
// then on: an overlay that outlived a caller's local tree would draw freed
// memory, and a popup is exactly the case where the opener's stack frame is gone
// before the overlay closes.
struct OverlayRequest
{
    EOverlayKind kind = EOverlayKind::Popup;
    UIElement* anchor = nullptr;
    std::unique_ptr<UIElement> content;
    uint64_t ownerToken = 0u;
    OverlayPlacement placement{};
    // Focus returns here when the overlay closes. Null means "leave focus alone",
    // which is what a tooltip wants.
    UIElement* focusOnOpen = nullptr;
};

// Owns the overlay trees for one surface, keeps them positioned, and merges their
// geometry into the frame's draw snapshot above the surface's own content.
//
// Why this is separate from VisualPanel: a panel lays out one tree inside one
// rect and clips to it. An overlay must paint outside its owner's rect, keep its
// own tree so its layout does not disturb the surface, and stack across several
// owners. Those three needs are what make it a host rather than a panel.
//
// The host does not implement input routing. It answers "which overlay owns this
// point" and exposes the focus hooks; deciding when to ask belongs to the surface
// host, which knows about the ImGui panels the overlays float over.
class NLS_UI_API PopupManager final
{
public:
    PopupManager();
    ~PopupManager();

    PopupManager(const PopupManager&) = delete;
    PopupManager& operator=(const PopupManager&) = delete;

    // Opens an overlay and returns its id, or 0 when the request is unusable
    // (no content tree). Ownership of `content` transfers only on success.
    [[nodiscard]] uint64_t Open(OverlayRequest request);

    // Replaces the content of an open overlay. Same ownership rule as Open.
    // Returns false when the id is unknown.
    [[nodiscard]] bool ReplaceContent(uint64_t overlayId, std::unique_ptr<UIElement> content);

    // Closes the overlay and everything above it. Returns the number removed.
    [[nodiscard]] uint32_t Close(uint64_t overlayId, EOverlayCloseReason reason);

    // Closes the topmost non-tooltip overlay. This is what Escape and a click
    // outside both resolve to.
    [[nodiscard]] bool CloseTopmost(EOverlayCloseReason reason);

    // Drops every overlay belonging to one owner. Called when that surface goes
    // away, so a popup cannot outlive the panel that opened it.
    [[nodiscard]] uint32_t CloseOwnedBy(uint64_t ownerToken);

    void CloseAll();

    // Lays out and places every open overlay for this frame, then appends their
    // geometry to `snapshot`.
    //
    // Call after the surface's own content is already in the snapshot: overlays
    // paint above it, and the append order is what makes that true.
    [[nodiscard]] bool BuildFrame(const OverlayFrame& frame, UIDrawSnapshot& snapshot);

    // Runs the per-frame housekeeping the host cannot do without a layout pass:
    // refresh anchor rects, close overlays whose anchor is gone, and clamp
    // overlays that would otherwise sit off-surface.
    void TickAnchors(const OverlayFrame& frame);

    [[nodiscard]] const OverlayStack& GetStack() const { return m_stack; }
    [[nodiscard]] OverlayStack& GetStack() { return m_stack; }

    // Closes one entry without the parent/child cascade Pop performs. Used by
    // CloseTopmost, where the entries above the target are tooltips rather than
    // children: dismissing a popup must not tear down a tooltip it never owned.
    [[nodiscard]] bool CloseSingleKeepingTooltips(uint64_t overlayId, EOverlayCloseReason reason);

    [[nodiscard]] bool HasModal() const { return m_stack.HasModal(); }
    [[nodiscard]] uint64_t GetTopModalId() const;

    // True when the point belongs to the overlay layer, so the surface beneath
    // must not see it. A modal consumes every point, not only its own rect.
    [[nodiscard]] bool ConsumesPointer(NLS::Maths::Vector2 point) const;

    // The overlay under the point, or null. Tooltips are excluded.
    [[nodiscard]] uint64_t HitTestOverlay(NLS::Maths::Vector2 point) const;

    // The element focus should move to when an overlay closes, resolved from the
    // focus element captured at open time. Returns null when it no longer
    // resolves, in which case the caller should leave focus where it is rather
    // than guess.
    [[nodiscard]] UIElement* ResolveFocusReturn(uint64_t overlayId) const;

    // Geometry of one open overlay, for a host that wants to draw it itself
    // instead of merging into the shared snapshot.
    [[nodiscard]] std::optional<NLS::Maths::Rect> GetOverlayRect(uint64_t overlayId) const;

    [[nodiscard]] uint64_t GetRevision() const { return m_revision; }

private:
    struct OpenOverlay
    {
        OverlayEntry entry{};
        std::unique_ptr<VisualPanel> panel;
        OverlayPlacement placement{};
        UIElement* focusReturn = nullptr;
        uint32_t focusReturnGeneration = 0u;
    };

    [[nodiscard]] OpenOverlay* FindOpen(uint64_t overlayId);
    [[nodiscard]] const OpenOverlay* FindOpen(uint64_t overlayId) const;
    [[nodiscard]] NLS::Maths::Rect ResolvePlacement(const OpenOverlay& overlay, const OverlayFrame& frame) const;
    void RefreshAnchor(OpenOverlay& overlay);

    OverlayStack m_stack;
    std::vector<OpenOverlay> m_open;
    uint64_t m_revision = 0u;
};
} // namespace NLS::UI
