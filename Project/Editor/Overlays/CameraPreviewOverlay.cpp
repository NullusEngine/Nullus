#include "Overlays/CameraPreviewOverlay.h"

#include "Core/EditorActions.h"
#include "Panels/SceneView.h"
#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"

#include <Components/CameraComponent.h>
#include <GameObject.h>
#include <SceneSystem/Scene.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Dropdown.h>

#include <algorithm>
#include <utility>

namespace NLS::Editor
{
bool CameraPreviewOverlay::Initialize(UI::Panel& panel,
                                      const NLS::meta::OverlayAttribute& attribute)
{
    auto* view = dynamic_cast<SceneView*>(&panel);
    if (view == nullptr)
        return false;
    m_view = view;
    SetDescriptor(MakeOverlayDescriptor(&attribute, {.collapsedLabel = "Cameras", .headerHeight = 21.0f, .drawFrame = true, .headerActions = true, .resizable = true, .icon = std::string(ToolbarCamera.value)}));
    return true;
}

bool CameraPreviewOverlay::IsAvailable() const
{
    return m_view && m_view->GetCameraPreviewTarget();
}

bool CameraPreviewOverlay::CanRetainContent() const
{
    auto* target = m_view ? m_view->GetCameraPreviewTarget() : nullptr;
    if (!target || target->GetInstanceID() != m_displayedTarget || m_view->m_renderedPreviewCameraId != m_displayedTarget)
        return false;
    const auto texture = m_view->m_cameraPreviewTextureId;
    if (!texture.IsValid() || texture.value != m_textureId || texture.generation != m_textureGeneration)
        return false;

    size_t index = 0;
    for (auto* camera : m_view->GetScene()->GetFastAccessComponents().cameras)
    {
        auto* owner = camera ? camera->gameobject() : nullptr;
        if (!owner || !owner->IsAlive() || owner->IsEditorTransient())
            continue;
        if (index >= m_displayedCameras.size())
            return false;
        const auto& [id, name] = m_displayedCameras[index++];
        if (id != owner->GetInstanceID() || name != owner->GetName())
            return false;
    }
    return index == m_displayedCameras.size();
}

std::unique_ptr<UI::UIElement> CameraPreviewOverlay::CreatePanelContent(const OverlayFrame& frame)
{
    m_displayedCameras.clear();
    m_displayedTarget = 0;
    m_textureId = 0;
    m_textureGeneration = 0;
    auto* target = m_view ? m_view->GetCameraPreviewTarget() : nullptr;
    if (!target)
        return {};

    auto content = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "camera-preview-content");
    content->SetInteractive(false);
    UI::DropdownOptions options;
    options.visibleRowCount = 8;
    std::vector<int32_t> cameraIds;
    for (auto* camera : m_view->GetScene()->GetFastAccessComponents().cameras)
    {
        auto* owner = camera ? camera->gameobject() : nullptr;
        if (!owner || !owner->IsAlive() || owner->IsEditorTransient())
            continue;
        if (owner == target)
            options.selected = static_cast<int32_t>(cameraIds.size());
        cameraIds.push_back(owner->GetInstanceID());
        options.items.push_back(owner->GetName());
        m_displayedCameras.emplace_back(cameraIds.back(), options.items.back());
    }
    auto selector = std::make_unique<UI::Dropdown>("camera-preview-selector");
    (void)selector->Synchronize(options);
    selector->SetTooltip("Preview camera");
    selector->SetAccessibilityLabel("Preview camera");
    selector->AddEventListener(UI::UIEventType::ValueChanged, [view = m_view, ids = std::move(cameraIds)](UI::UIEvent& event)
                               {
        const auto index = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
        if (index >= 0 && static_cast<size_t>(index) < ids.size())
            view->m_previewCameraId = ids[index];
        event.StopPropagation(); });
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {3, 1};
    constexpr float buttonSize = 20.0f;
    constexpr float step = buttonSize + 3.0f;
    layout.size = {(std::max)(0.0f, frame.content.width - 8 - step * 2), buttonSize};
    selector->SetLayout(layout);
    const auto appendAction = [&](const std::string& id, const char* tooltip, const char* fallback, IconId iconId, float x, bool enabled, auto action)
    {
        auto button = std::make_unique<UI::Button>(id);
        button->SetTooltip(tooltip);
        button->SetAccessibilityLabel(tooltip);
        button->SetEnabled(enabled);
        button->AddClass("editor-control");
        UI::UILayoutParams buttonLayout;
        buttonLayout.mode = UI::UILayoutMode::Absolute;
        buttonLayout.offsetMin = {x, 1};
        buttonLayout.size = {buttonSize, buttonSize};
        button->SetLayout(buttonLayout);
        auto* icons = SceneView::ResolveToolbarIcons();
        auto icon = icons ? icons->MakeIconElement(id + "/icon", iconId, {16, 16}, enabled ? IconState::Normal : IconState::Disabled) : nullptr;
        if (icon)
        {
            buttonLayout.offsetMin = {2, 2};
            buttonLayout.size = {16, 16};
            icon->SetLayout(buttonLayout);
            icon->SetInteractive(false);
            button->AddChild(std::move(icon));
        }
        else
            button->SetText(fallback);
        button->AddEventListener(UI::UIEventType::Click, [action](UI::UIEvent& event)
                                 {
            action();
            event.StopPropagation(); });
        content->AddChild(std::move(button));
    };
    const float firstAction = layout.offsetMin.x + layout.size.x + 3.0f;
    appendAction("camera-preview-inspect", "Select camera in Inspector", "i", GlyphSearch, firstAction, true, [view = m_view]
                 {
        if (auto* current = view->GetCameraPreviewTarget())
            EDITOR_EXEC(SelectGameObject(*current)); });
    appendAction("camera-preview-look-through", "Look through camera", "View", ToolbarCamera, firstAction + step, m_view->CanToggleCameraView(), [view = m_view]
                 {
        if (!view->HasActiveCameraView())
            view->ToggleCameraView(); });
    const Maths::Rect imageRect{2, 23, frame.content.width - 4, frame.content.height - 25};
    if (auto preview = m_view->BuildCameraPreviewContent(imageRect))
    {
        m_displayedTarget = target->GetInstanceID();
        m_textureId = m_view->m_cameraPreviewTextureId.value;
        m_textureGeneration = m_view->m_cameraPreviewTextureId.generation;
        layout.offsetMin = {imageRect.x, imageRect.y};
        layout.size = {imageRect.width, imageRect.height};
        preview->SetLayout(layout);
        preview->SetInteractive(false);
        content->AddChild(std::move(preview));
    }
    content->AddChild(std::move(selector));
    return content;
}
}
