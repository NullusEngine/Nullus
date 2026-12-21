#pragma once

#include "Assets/EditorAssetDragPayload.h"
#include "Inspector/InspectorTypes.h"

#include <Math/Vector2.h>

#include <cstdint>
#include <functional>
#include <vector>

namespace NLS::Editor
{
// Drop feedback for the current hover.
enum class DragVisualMode
{
    None,
    Rejected,
    Copy,
    Link,
    Move
};

// The editor's DragAndDrop singleton.
//
// One active payload, the pointer position and the current drop target live in static
// state, so a drag started in one panel can be answered by every other panel and by the dock.
// Nullus keeps that state here instead: the panel that owns the pressed item starts a candidate,
// the editor feeds the pointer once per frame, and the drag becomes active only after the pointer
// moves past the same 6 px drag threshold. Handlers answer DragOver
// with a DragVisualMode instead of a boolean so the editor can present copy/link/rejected
// cursors. Modifier bits use the UIInputModifier layout
// (Shift 1, Control 2, Alt 4, Super 8).
class EditorDragAndDrop
{
public:
    // Called every frame while dragging. `payload` is null when a drag ends or is cancelled, so
    // listeners can clear their hover/preview state. The return value is the target's current
    // feedback for this hover position.
    using DragOverHandler = std::function<DragVisualMode(const EditorAssetDragPayload* payload, NLS::Maths::Vector2 position)>;
    // Called once on release. Returns the drop feedback; anything other than None and Rejected
    // means the target accepted the payload.
    using DropHandler = std::function<DragVisualMode(const EditorAssetDragPayload& payload, NLS::Maths::Vector2 position)>;
    // Scene-object drags (for example Hierarchy rows) use the same global drag state, but carry
    // stable object handles instead of an asset payload.
    using SceneObjectDragOverHandler = std::function<DragVisualMode(const std::vector<InspectorTargetHandle>* targets, NLS::Maths::Vector2 position)>;
    using SceneObjectDropHandler = std::function<DragVisualMode(const std::vector<InspectorTargetHandle>& targets, NLS::Maths::Vector2 position)>;

    using AssetDragStartHandler = std::function<void(const EditorAssetDragPayload&)>;

    /**
     * @brief Set the handlers for asset drag gestures.
     * @param dragOver Updates target feedback and clears it when the gesture ends.
     * @param drop Delivers each dragged asset on release.
     * @param onStart Receives the primary asset once when movement begins with the button held.
     */
    void SetHandlers(DragOverHandler dragOver, DropHandler drop, AssetDragStartHandler onStart = {});
    void SetSceneObjectHandlers(SceneObjectDragOverHandler dragOver, SceneObjectDropHandler drop);

    // A panel calls this on press. The position is in main-window surface coordinates.
    void Begin(const EditorAssetDragPayload& payload, NLS::Maths::Vector2 position);
    // Multi-item variant (for example a multi-selection in the asset browser).
    // DragOver still reports the first payload for previews; on release the drop
    // handler is invoked once per payload in order.
    void BeginMany(std::vector<EditorAssetDragPayload> payloads, NLS::Maths::Vector2 position);
    /// @brief Takes over a row drag that has already crossed the hierarchy's movement threshold.
    /// @param targets Scene objects selected for this drag.
    /// @param position Current pointer position in the editor workspace.
    void BeginSceneObjects(std::vector<InspectorTargetHandle> targets, NLS::Maths::Vector2 position);
    // Fed by the editor from the main window's pointer state every frame. `modifiers` uses the
    // UIInputModifier bit layout; `cancelPressed` is Escape held this frame.
    void Update(
        NLS::Maths::Vector2 position,
        bool primaryButtonDown,
        uint32_t modifiers = 0u,
        bool cancelPressed = false);
    void Cancel();

    [[nodiscard]] bool HasCandidate() const { return m_kind != PayloadKind::None; }
    [[nodiscard]] bool IsDragging() const { return m_kind != PayloadKind::None && m_dragging; }
    [[nodiscard]] const EditorAssetDragPayload* GetPayload() const
    {
        return m_kind == PayloadKind::Asset ? &m_payload : nullptr;
    }
    [[nodiscard]] const std::vector<EditorAssetDragPayload>& GetPayloads() const { return m_payloads; }
    [[nodiscard]] const std::vector<InspectorTargetHandle>* GetSceneTargets() const
    {
        return m_kind == PayloadKind::SceneObjects ? &m_sceneTargets : nullptr;
    }
    [[nodiscard]] NLS::Maths::Vector2 GetPosition() const { return m_position; }
    [[nodiscard]] DragVisualMode GetVisualMode() const { return m_visualMode; }
    [[nodiscard]] uint32_t GetModifiers() const { return m_modifiers; }
    // The action key: Control on Windows/Linux, Command (Super) on macOS.
    [[nodiscard]] bool IsActionKeyDown() const;

private:
    enum class PayloadKind : uint8_t
    {
        None,
        Asset,
        SceneObjects
    };

    void Clear();

    PayloadKind m_kind = PayloadKind::None;
    EditorAssetDragPayload m_payload{};
    std::vector<EditorAssetDragPayload> m_payloads;
    std::vector<InspectorTargetHandle> m_sceneTargets;
    bool m_dragging = false;
    NLS::Maths::Vector2 m_start{};
    NLS::Maths::Vector2 m_position{};
    uint32_t m_modifiers = 0u;
    DragVisualMode m_visualMode = DragVisualMode::None;
    AssetDragStartHandler m_onAssetDragStart;
    DragOverHandler m_dragOver;
    DropHandler m_drop;
    SceneObjectDragOverHandler m_sceneDragOver;
    SceneObjectDropHandler m_sceneDrop;
};
} // namespace NLS::Editor
