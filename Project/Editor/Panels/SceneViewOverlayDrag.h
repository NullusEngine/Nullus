#pragma once

#include "Panels/SceneViewOverlayLayout.h"

#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Editor
{
/// @brief Geometry of one visible overlay or the position reserved for the drag source.
struct OverlayDropCandidate
{
    std::string_view id;
    SceneViewOverlayDock zone = SceneViewOverlayDock::TopToolbar;
    SceneViewOverlaySection section = SceneViewOverlaySection::Before;
    int order = 0;
    Maths::Rect rect{};
    bool origin = false;
};

/// @brief Picking priority, from the outer docking controls to the anchored corners.
enum class OverlayDropZoneKind : uint8_t
{
    DynamicPanel,
    Toolbar,
    Origin,
    Overlay,
    Spacer,
    Column,
    None
};

/// @brief A drop zone in the same coordinate space as the pointer.
struct OverlayDropRegion
{
    SceneViewOverlayDock zone;
    Maths::Rect bounds;
    OverlayDropZoneKind kind;
    SceneViewOverlaySection section = SceneViewOverlaySection::Before;
    bool hovered = false;
};

/// @brief Active destination and visual feedback for a single pointer sample.
struct OverlayDropTarget
{
    std::vector<OverlayDropRegion> regions;
    bool valid = false;
    OverlayDropZoneKind kind = OverlayDropZoneKind::None;
    SceneViewOverlayDock zone = SceneViewOverlayDock::Floating;
    SceneViewOverlaySection section = SceneViewOverlaySection::Before;
    int index = 0;
    std::string targetId;
    Maths::Rect indicator{};
    Maths::Rect spacer{};
};

/// @brief Constrains captured input just inside the canvas for edge picking.
/// @param pointer Pointer in the host's logical coordinates.
/// @param viewport Overlay canvas bounds.
/// @return Position used for both motion and drop selection.
[[nodiscard]] Maths::Vector2 ConstrainOverlayPointer(Maths::Vector2 pointer, Maths::Rect viewport);

/// @brief Resolves the highest-priority enabled zone without changing the saved layout.
/// @param pointer Position on the overlay canvas.
/// @param viewport Visible canvas bounds.
/// @param candidates Visible siblings and optional source placeholder.
/// @param draggingId Overlay being moved.
/// @param draggedSize Preview size for the insertion marker.
/// @param leftToolbar Whether the left dynamic panel is in toolbar mode.
/// @param rightToolbar Whether the right dynamic panel is in toolbar mode.
/// @return Available zones and the selected insertion, if any.
[[nodiscard]] OverlayDropTarget ResolveOverlayDropTarget(Maths::Vector2 pointer, Maths::Rect viewport,
                                                         std::span<const OverlayDropCandidate> candidates,
                                                         std::string_view draggingId, Maths::Vector2 draggedSize = {},
                                                         bool leftToolbar = false, bool rightToolbar = false);
}
