#include "Panels/SceneView.h"
#include "UI/EditorUiScale.h"

#include "Core/EditorInteractionBlocker.h"
#include "Core/SceneViewOrientationTarget.h"
#include "Core/SceneViewOrientationUtility.h"
#include "Icons/Generated/IconIds.generated.h"
#include "Overlays/OrientationGizmoOverlay.h"
#include "Shortcuts/EditorInputActions.h"
#include <UI/Controls/Button.h>
#include <UI/Controls/ControlGeometry.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/Shape.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace NLS::Editor
{
namespace
{
using Part = SceneViewOrientationPart;
using namespace Maths;

void Place(UI::UIElement& element, Rect rect)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {rect.x, rect.y};
    layout.size = {rect.width, rect.height};
    element.SetLayout(layout);
}

void AddLabel(UI::UIElement& parent, std::string name, std::string text, Rect rect)
{
    auto label = std::make_unique<UI::Label>(std::move(name));
    label->SetText(std::move(text));
    label->SetInteractive(false);
    Place(*label, rect);
    parent.AddChild(std::move(label));
}

void DrawLock(UI::Shape& shape, bool locked, bool hovered)
{
    const Color color = hovered ? Color{1, 0.8f, 0.22f, 1} : Color{0.78f, 0.78f, 0.78f, 1};
    const float x = SceneViewOrientationLockRect.x;
    const float y = SceneViewOrientationLockRect.y;
    const float offset = locked ? 0.0f : 3.0f;
    shape.AddShapePolyline({{x + 2, y + 12}, {x + 2, y + 8}, {x + 4, y + 6 - offset},
        {x + 12, y + 6 - offset}, {x + 14, y + 8 - offset}, {x + 14, y + 12 - offset}}, 1.3f, color);
    shape.AddShapePolygon({{x, y + 11}, {x + SceneViewOrientationLockIconSize, y + 11},
        {x + SceneViewOrientationLockIconSize, y + 18}, {x, y + 18}}, color);
}

void DrawProjectionMark(UI::Shape& shape, float orthographicAmount, float x, Color color)
{
    for (int row = -1; row <= 1; ++row)
    {
        const float offset = static_cast<float>(row);
        shape.AddShapeLine({x, 100 + offset * std::lerp(0.5f, 3.0f, orthographicAmount)},
            {x + 10, 100 + offset * std::lerp(4.5f, 3.0f, orthographicAmount)}, 1, color);
    }
}
} // namespace

bool SceneView::RefreshOrientationGizmo(UI::UIElement& root)
{
    const auto rotation = GetOrientationRotation();
    const float projection = GetOrientationOrthographicAmount();
    if (rotation == m_drawnOrientation && projection == m_drawnProjection)
        return true;

    if (auto* control = root.FindByName("orientation-gizmo"))
    {
        auto* shape = dynamic_cast<UI::Shape*>(control);
        auto* overlay = dynamic_cast<OrientationGizmoOverlay*>(m_overlayCanvas.Find("Orientation"));
        if (!shape || !overlay)
            return false;

        const auto size = control->GetAuthoredLayout().size;
        OverlayFrame frame{};
        frame.content = {0.0f, 0.0f, size.x, size.y};
        auto next = overlay->CreatePanelContent(frame);
        auto* nextShape = dynamic_cast<UI::Shape*>(next.get());
        if (!nextShape || control->GetChildren().size() != nextShape->GetChildren().size())
            return false;

        // Only the glyph positions change during a turn. A different set of labels needs layout.
        for (const auto& label : nextShape->GetChildren())
        {
            auto* current = control->FindByName(label->GetName());
            if (!current || current->GetAuthoredLayout().size != label->GetAuthoredLayout().size)
                return false;
        }
        for (const auto& label : nextShape->GetChildren())
        {
            auto* current = control->FindByName(label->GetName());
            current->SetText(label->GetText());
            current->SetTransform({.translation = label->GetAuthoredLayout().offsetMin - current->GetAuthoredLayout().offsetMin});
        }
        shape->TakeGeometryFrom(*nextShape);
        shape->ReplaceDeclaredListeners(*nextShape);
    }

    m_drawnOrientation = rotation;
    m_drawnProjection = projection;
    return true;
}

bool SceneView::IsPointerOverSceneOverlay(const Maths::Vector2 pointer) const
{
    const Maths::Vector2 panelPoint = pointer - Maths::Vector2{m_viewportWindowRect.x, m_viewportWindowRect.y};
    return m_overlayCanvas.OwnsPointer(panelPoint);
}

void SceneView::ActivateSceneOrientation(Part part, bool alternate, bool doubleClick)
{
    if (part == Part::None || m_is2D || IsCameraControlActive() || m_gizmoEditSession || DoesEditorModalBlockSceneInput()) return;
    if (part == Part::Lock)
    {
        m_rotationLocked = !m_rotationLocked;
        m_cameraController.SetSceneNavigationMode(m_currentOperation == EGizmoOperation::VIEW, m_rotationLocked);
        return;
    }
    if (m_rotationLocked) return;
    CancelSceneSelectionGesture(true);
    if (doubleClick && part == Part::Center)
    {
        FocusSelection();
        return;
    }
    EnsureCameraFocus();
    m_cameraController.SetFocusState(&m_cameraFocus);
    auto rotation = m_camera.GetRotation();
    bool orthographic = m_cameraController.IsSceneOrthographicTarget();
    if (static_cast<size_t>(part) < SceneViewAxisNames.size())
    {
        rotation = GetSceneViewAxisRotation(part);
        orthographic |= alternate;
    }
    else if (part == Part::Center && alternate)
    {
        rotation = GetSceneViewObliqueRotation(rotation);
        orthographic = false;
    }
    else
        orthographic = !orthographic;
    m_cameraController.AnimateScenePose(m_cameraFocus.focusPoint, rotation, m_cameraController.GetSceneViewSize(), orthographic);
    m_hasPickingSample = false;
    m_cameraMovedForPresentation = true;
    InvalidateStaticFrameCache();
}


void SceneView::SetOrientationRotationLocked(const bool locked)
{
    m_rotationLocked = locked;
    m_cameraController.SetSceneNavigationMode(m_currentOperation == EGizmoOperation::VIEW, locked);
}

void SceneView::AlignSceneViewToOblique(const bool keepOrthographic)
{
    EnsureCameraFocus();
    m_cameraController.SetFocusState(&m_cameraFocus);
    m_cameraController.AnimateScenePose(m_cameraFocus.focusPoint,
        GetSceneViewObliqueRotation(m_camera.GetRotation()),
        m_cameraController.GetSceneViewSize(), keepOrthographic);
    m_cameraMovedForPresentation = true;
    InvalidateStaticFrameCache();
}

void SceneView::AppendCameraViewOverlay(UI::UIElement& root, const Maths::Rect viewport)
{
    if (!HasActiveCameraView()) return;
    auto overlay = std::make_unique<UI::Shape>("scene-camera-view-overlay");
    const float scale = std::clamp(m_cameraViewOverscanScale, 0.001f, 10.0f);
    const float width = viewport.width / scale;
    const float height = viewport.height / scale;
    const float x = viewport.x + (viewport.width - width) * 0.5f;
    const float y = viewport.y + (viewport.height - height) * 0.5f;
    const Maths::Color color{0.85f, 0.85f, 0.85f, std::clamp(m_cameraViewOverscanOpacity, 0.0f, 1.0f)};
    overlay->AddShapePolyline({{x, y}, {x + width, y}, {x + width, y + height}, {x, y + height}, {x, y}}, 2.0f, color);
    overlay->AddShapeLine({x, y}, {x + width * 0.08f, y}, 4.0f, color);
    overlay->AddShapeLine({x, y}, {x, y + height * 0.08f}, 4.0f, color);
    overlay->SetInteractive(false);
    Place(*overlay, viewport);
    root.AddChild(std::move(overlay));
    auto exit = std::make_unique<UI::Button>("scene-camera-view-exit");
    exit->SetText("Exit Camera View");
    exit->SetTooltip("Restore the Scene View camera");
    exit->AddClass("editor-control");
    exit->AddClass("editor-window-overlay");
    exit->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event)
                           {
        if (HasActiveCameraView())
            ToggleCameraView();
        event.StopPropagation(); });
    const float buttonWidth = std::clamp(viewport.width - 8.0f, 0.0f, 140.0f);
    Place(*exit, {viewport.x + (viewport.width - buttonWidth) * 0.5f, viewport.y + std::max(0.0f, viewport.height - 72.0f), buttonWidth, 24.0f});
    root.AddChild(std::move(exit));
}


bool OrientationGizmoOverlay::Initialize(UI::Panel& panel,
                                         const NLS::meta::OverlayAttribute& attribute)
{
    auto* view = dynamic_cast<SceneView*>(&panel);
    if (view == nullptr)
        return false;
    m_view = view;
    SetDescriptor(MakeOverlayDescriptor(&attribute, {.id = "Orientation", .displayName = "Orientation", .preferredSize = {85.0f, 109.0f}, .dragHandle = {3.0f, 3.0f, 63.0f, 10.0f}, .icon = std::string(ToolbarGizmos.value)}));
    return true;
}

bool OrientationGizmoOverlay::IsAvailable() const
{
    return m_view != nullptr && !m_view->m_is2D;
}

bool OrientationGizmoOverlay::HasActiveInteraction() const
{
    return m_menuOpen || m_pressPart != Part::None;
}

void OrientationGizmoOverlay::CancelInteraction()
{
    m_menuOpen = false;
    m_pressPart = Part::None;
    m_hoverPart = Part::None;
}

void OrientationGizmoOverlay::OnContentHidden()
{
    CancelInteraction();
}

std::unique_ptr<UI::UIElement> OrientationGizmoOverlay::CreatePanelContent(const OverlayFrame& frame)
{
    const auto rect = Rect{0.0f, 0.0f, frame.content.width, frame.content.height};
    const auto rotation = m_view->GetOrientationRotation();
    const bool orthographic = m_view->IsOrientationOrthographic();
    const float orthographicAmount = m_view->GetOrientationOrthographicAmount();
    const bool locked = m_view->m_rotationLocked;

    SceneViewOrientationTarget target(rotation, orthographic, locked, [this](const Part part, const bool alternate, const bool doubleClick)
                                      { m_view->ActivateSceneOrientation(part, alternate, doubleClick); },
                                      [this](const bool value)
                                      { m_view->SetOrientationRotationLocked(value); },
                                      [this]
                                      { m_view->ActivateSceneOrientation(Part::Projection, false); });

    const auto* label = GetSceneViewOrientationLabel(rotation, orthographic, m_view->m_is2D);
    auto control = std::make_unique<UI::Shape>("orientation-gizmo");
    control->SetInteractive(true);
    control->SetFocusable(false);
    Place(*control, rect);
    if (m_showBackground)
        control->AddShapePolygon({{0, 0}, {rect.width, 0}, {rect.width, rect.height}, {0, rect.height}},
            {0.10f, 0.10f, 0.12f, 0.82f});

    auto geometry = BuildSceneViewOrientation(rotation, orthographicAmount);
    const auto hovered = m_hoverPart;
    const std::array axisVectors{Vector3::Right, Vector3::Up, Vector3::Forward,
        -Vector3::Right, -Vector3::Up, -Vector3::Forward};
    const std::array axisColors{Color{219.0f / 255.0f, 62.0f / 255.0f, 29.0f / 255.0f, 1.0f},
        Color{154.0f / 255.0f, 243.0f / 255.0f, 72.0f / 255.0f, 1.0f},
        Color{58.0f / 255.0f, 122.0f / 255.0f, 248.0f / 255.0f, 1.0f}};
    for (size_t index = 0; index < axisVectors.size(); ++index)
    {
        const float depth = OrientationGizmoAxisDepth(axisVectors[index], rotation);
        const float fade = OrientationGizmoBehindCenterFadeAlpha(depth) * (locked ? 0.4f : 1.0f);
        const bool positive = index < 3;
        auto color = axisColors[index % 3];
        color.a = fade * (positive ? 0.7f : 0.5f);
        const float radius = positive ? 7.0f : 6.0f;
        auto direction = geometry.axisScreenPositions[index] - geometry.center;
        const auto length = std::hypot(direction.x, direction.y);
        if (length > 0.0001f) direction = direction / length;
        const auto end = geometry.axisScreenPositions[index] - direction * radius;
        control->AddShapeLine(geometry.center, end, 1.5f, color);
    }

    std::array<float, 6> axisDepths{};
    std::array<size_t, 6> axisOrder{0u, 1u, 2u, 3u, 4u, 5u};
    for (size_t index = 0u; index < axisVectors.size(); ++index)
        axisDepths[index] = OrientationGizmoAxisDepth(axisVectors[index], rotation);
    std::stable_sort(axisOrder.begin(), axisOrder.end(), [&](const size_t left, const size_t right)
    { return axisDepths[left] > axisDepths[right]; });
    const auto drawCenter = [&]
    {
        const auto centerColor = hovered == Part::Center
            ? Color{246.0f / 255.0f, 242.0f / 255.0f, 50.0f / 255.0f, 0.89f}
            : Color{0.8f, 0.8f, 0.8f, locked ? 0.4f * 0.93f : 0.93f};
        if (orthographic)
            control->AddShapePolygon({geometry.center + Vector2{-3, -3}, geometry.center + Vector2{3, -3},
                geometry.center + Vector2{3, 3}, geometry.center + Vector2{-3, 3}}, centerColor);
        else
            control->AddShapeCircle(geometry.center, 3.0f, centerColor);
    };
    bool centerDrawn = false;
    const Color selectedColor{246.0f / 255.0f, 242.0f / 255.0f, 50.0f / 255.0f, 1.0f};
    for (const auto index : axisOrder)
    {
        if (!centerDrawn && axisDepths[index] <= 0.0f)
        {
            drawCenter();
            centerDrawn = true;
        }
        const bool positive = index < 3u;
        const bool hoveredAxis = hovered == static_cast<Part>(index) || m_pressPart == static_cast<Part>(index);
        auto color = hoveredAxis ? selectedColor : axisColors[index % 3u];
        const float fade = OrientationGizmoBehindCenterFadeAlpha(axisDepths[index]) * (locked ? 0.4f : 1.0f);
        if (positive)
        {
            color.a *= fade * (hoveredAxis ? 0.85f : 1.0f);
            control->AddShapeCircle(geometry.axisScreenPositions[index], 7.0f, color);
        }
        else
        {
            color.a *= fade * (hoveredAxis ? 1.0f : 0.85f);
            control->AddShapeRing(geometry.axisScreenPositions[index], 4.5f, 6.0f, 0.0f, 6.2831853f, color, 16u);
        }
    }
    if (!centerDrawn) drawCenter();

    constexpr std::array letters{"X", "Y", "Z"};
    for (size_t i = 0; i < letters.size(); ++i)
        if (geometry.axisOpacity[i] >= 0.1f)
            AddLabel(*control, std::string("orientation-axis-") + letters[i], letters[i],
                {geometry.axisScreenPositions[i].x - 5, geometry.axisScreenPositions[i].y - 8, 14, 17});
    DrawLock(*control, locked, hovered == Part::Lock);
    const float textWidth = static_cast<float>(std::char_traits<char>::length(label)) * 7.0f;
    const float labelX = 42.5f - textWidth * 0.5f;
    DrawProjectionMark(*control, orthographicAmount, labelX - 14,
        {0.86f, 0.86f, 0.86f, locked ? 0.35f : 0.8f});
    AddLabel(*control, "orientation-projection-label", label, {labelX, 92, textWidth + 6, 17});

    const auto localPoint = [](const UI::UIEvent& event)
    {
        return event.position - UI::GetSurfaceOrigin(*event.currentTarget);
    };
    const auto hit = [geometry, locked, localPoint](const UI::UIEvent& event)
    {
        return HitTestSceneViewOrientation(geometry, localPoint(event), locked);
    };
    control->SetLocalPickTest([geometry, locked](const Vector2 point)
        { return HitTestSceneViewOrientation(geometry, point, locked) != Part::None; });
    control->AddEventListener(UI::UIEventType::PointerDown, [this, hit](UI::UIEvent& event)
                              {
        const auto part = m_view->IsCameraControlActive() || m_view->m_gizmoEditSession ? Part::None : hit(event);
        m_pressPart = part;
        const auto events = EDITOR_CONTEXT(inputManager)->GetInputSystem().GetEvents();
        m_middlePress = std::any_of(events.begin(), events.end(), [&event](const auto& raw)
                                    { return raw.sequence == event.timestamp && raw.type == Input::InputEventType::ButtonDown
                                             && raw.control == static_cast<uint16_t>(Windowing::EMouseButton::MOUSE_BUTTON_MIDDLE); });
        event.requestPointerCapture = part != Part::None;
        event.StopPropagation(); });
    control->AddEventListener(UI::UIEventType::PointerMove, [this, hit](UI::UIEvent& event)
                              { m_hoverPart = hit(event); });
    control->AddEventListener(UI::UIEventType::HoverLeave, [this](UI::UIEvent&) { m_hoverPart = Part::None; });
    control->AddEventListener(UI::UIEventType::PointerCancel, [this](UI::UIEvent&) { m_pressPart = Part::None; });
    control->AddEventListener(UI::UIEventType::Click, [this, target, hit](UI::UIEvent& event)
    {
        const auto pressed = std::exchange(m_pressPart, Part::None);
        if (pressed != Part::None && pressed == hit(event) && !(m_middlePress && pressed == Part::Lock))
        {
            const auto now = std::chrono::steady_clock::now();
            const bool twice = pressed == Part::Center && now - m_lastCenterClick < std::chrono::milliseconds(350);
            m_lastCenterClick = pressed == Part::Center && !twice ? now : std::chrono::steady_clock::time_point{};
            target.AlignTo(pressed, m_middlePress || (event.modifiers & UI::UIInputModifierShift) != 0, twice);
        }
        event.StopPropagation();
    });
    control->AddEventListener(UI::UIEventType::ContextMenu, [this, localPoint](UI::UIEvent& event)
                              {
        const auto point = localPoint(event);
        if (!m_view->m_rotationLocked && !m_view->IsCameraControlActive() && !m_view->m_gizmoEditSession && (ContainsSceneViewPoint(SceneViewOrientationMenuHitRect, point) || ContainsSceneViewPoint(SceneViewOrientationLabelRect, point)))
            m_menuOpen = true;
        event.StopPropagation(); });

    m_view->m_validationOrientationPrimitiveCount = control->GetShapePrimitiveCount();
    return control;
}

void OrientationGizmoOverlay::AppendPopup(UI::UIElement& root, const OverlayFrame& frame)
{
    if (!m_menuOpen) return;
    constexpr float menuWidth = 132.0f;
    const float rowHeight = std::min(22.0f, frame.viewport.height / 9.0f);
    const float x = frame.viewport.x + std::max(0.0f, frame.viewport.width - menuWidth - 6.0f);
    const float y = frame.viewport.y + std::clamp(frame.frame.height, 0.0f,
        std::max(0.0f, frame.viewport.height - rowHeight * 8.0f));
    const bool orthographic = m_view->IsOrientationOrthographic();
    const auto* label = GetSceneViewOrientationLabel(m_view->GetOrientationRotation(), orthographic, m_view->m_is2D);
    const bool isAxis = std::find_if(SceneViewAxisNames.begin(), SceneViewAxisNames.end(),
        [label](const char* name) { return std::string_view(name) == label; }) != SceneViewAxisNames.end();
    const auto addItem = [&](std::string text, int row, bool selected, std::function<void()> invoke)
    {
        auto button = std::make_unique<UI::Button>("orientation-menu-" + std::to_string(row));
        Place(*button, {x, y + row * rowHeight, std::min(menuWidth, frame.viewport.width), rowHeight});
        button->SetText(std::move(text));
        button->SetSelected(selected);
        button->SetBackgroundColor({0.15f, 0.17f, 0.20f, 1});
        button->AddEventListener(UI::UIEventType::Click, [this, invoke = std::move(invoke)](UI::UIEvent& event)
        {
            m_menuOpen = false;
            invoke();
            event.StopPropagation();
        });
        root.AddChild(std::move(button));
    };
    addItem("Free", 0, !isAxis, [this, orthographic]
            { m_view->AlignSceneViewToOblique(orthographic); });
    for (size_t i = 0; i < SceneViewAxisNames.size(); ++i)
        addItem(SceneViewAxisNames[i], static_cast<int>(i + 1), std::string_view(label) == SceneViewAxisNames[i], [this, i]
                { m_view->ActivateSceneOrientation(static_cast<Part>(i), false); });
    addItem("Perspective", 7, !orthographic, [this]
            { m_view->ActivateSceneOrientation(Part::Projection, false); });
    addItem("Show background", 8, m_showBackground,
        [this] { m_showBackground = !m_showBackground; });
}
}
