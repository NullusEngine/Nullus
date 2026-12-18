#include "UI/EditorDragAndDrop.h"

#include <utility>

namespace NLS::Editor
{
namespace
{
// A drag starts once the pointer has moved more than this many pixels
// from the press point (ProjectWindowUtil.cs). The global drag uses the same threshold so a
// click and a drag never disagree about when the item left its panel.
constexpr float kDragThreshold = 6.0f;
// UIInputModifier bit layout: Shift, Control, Alt, Super.
constexpr uint32_t kModifierControl = 1u << 1u;
constexpr uint32_t kModifierSuper = 1u << 3u;
} // namespace

void EditorDragAndDrop::SetHandlers(DragOverHandler dragOver, DropHandler drop, AssetDragStartHandler onStart)
{
    m_onAssetDragStart = std::move(onStart);
    m_dragOver = std::move(dragOver);
    m_drop = std::move(drop);
}

void EditorDragAndDrop::SetSceneObjectHandlers(SceneObjectDragOverHandler dragOver,
                                               SceneObjectDropHandler drop)
{
    m_sceneDragOver = std::move(dragOver);
    m_sceneDrop = std::move(drop);
}

void EditorDragAndDrop::Begin(const EditorAssetDragPayload& payload, const NLS::Maths::Vector2 position)
{
    m_kind = PayloadKind::Asset;
    m_payload = payload;
    m_payloads = {payload};
    m_sceneTargets.clear();
    m_dragging = false;
    m_start = position;
    m_position = position;
    m_modifiers = 0u;
    m_visualMode = DragVisualMode::None;
}

void EditorDragAndDrop::BeginMany(std::vector<EditorAssetDragPayload> payloads,
                                  const NLS::Maths::Vector2 position)
{
    if (payloads.empty())
        return;
    m_kind = PayloadKind::Asset;
    m_payload = payloads.front();
    m_payloads = std::move(payloads);
    m_sceneTargets.clear();
    m_dragging = false;
    m_start = position;
    m_position = position;
    m_modifiers = 0u;
    m_visualMode = DragVisualMode::None;
}

void EditorDragAndDrop::BeginSceneObjects(std::vector<InspectorTargetHandle> targets,
                                          const NLS::Maths::Vector2 position)
{
    if (targets.empty())
        return;
    m_kind = PayloadKind::SceneObjects;
    m_payload = {};
    m_payloads.clear();
    m_sceneTargets = std::move(targets);
    m_dragging = false;
    m_start = position;
    m_position = position;
    m_modifiers = 0u;
    m_visualMode = DragVisualMode::None;
}

void EditorDragAndDrop::Update(const NLS::Maths::Vector2 position, const bool primaryButtonDown,
                               const uint32_t modifiers, const bool cancelPressed)
{
    if (m_kind == PayloadKind::None)
        return;
    m_position = position;
    m_modifiers = modifiers;

    if (cancelPressed)
    {
        Cancel();
        return;
    }

    if (!m_dragging)
    {
        const float dx = position.x - m_start.x;
        const float dy = position.y - m_start.y;
        if (dx * dx + dy * dy > kDragThreshold * kDragThreshold)
        {
            m_dragging = true;
            if (primaryButtonDown && m_kind == PayloadKind::Asset && m_onAssetDragStart)
                m_onAssetDragStart(m_payload);
        }
        else if (!primaryButtonDown)
        {
            // A press that never moved is a click; the panel's own click handling owns it.
            Clear();
            if (m_dragOver)
                m_visualMode = m_dragOver(nullptr, position);
            if (m_sceneDragOver)
                m_sceneDragOver(nullptr, position);
            return;
        }
    }

    if (!m_dragging)
        return;

    if (primaryButtonDown)
    {
        if (m_kind == PayloadKind::Asset && m_dragOver)
            m_visualMode = m_dragOver(&m_payload, position);
        else if (m_kind == PayloadKind::SceneObjects && m_sceneDragOver)
            m_visualMode = m_sceneDragOver(&m_sceneTargets, position);
        return;
    }

    if (m_kind == PayloadKind::Asset)
    {
        const auto payloads = m_payloads;
        Clear();
        if (m_drop)
        {
            for (const auto& payload : payloads)
                m_visualMode = m_drop(payload, position);
        }
        if (m_dragOver)
            m_dragOver(nullptr, position);
        m_visualMode = DragVisualMode::None;
        return;
    }

    auto targets = std::move(m_sceneTargets);
    Clear();
    if (m_sceneDrop)
        m_visualMode = m_sceneDrop(targets, position);
    if (m_sceneDragOver)
        m_sceneDragOver(nullptr, position);
    m_visualMode = DragVisualMode::None;
}

void EditorDragAndDrop::Cancel()
{
    if (m_kind == PayloadKind::None)
        return;
    const NLS::Maths::Vector2 position = m_position;
    const PayloadKind kind = m_kind;
    Clear();
    if (kind == PayloadKind::Asset && m_dragOver)
        m_dragOver(nullptr, position);
    else if (kind == PayloadKind::SceneObjects && m_sceneDragOver)
        m_sceneDragOver(nullptr, position);
}

bool EditorDragAndDrop::IsActionKeyDown() const
{
#if defined(__APPLE__)
    return (m_modifiers & kModifierSuper) != 0u;
#else
    return (m_modifiers & kModifierControl) != 0u;
#endif
}

void EditorDragAndDrop::Clear()
{
    m_kind = PayloadKind::None;
    m_dragging = false;
    m_payload = {};
    m_payloads.clear();
    m_sceneTargets.clear();
    m_modifiers = 0u;
    m_visualMode = DragVisualMode::None;
}
} // namespace NLS::Editor
