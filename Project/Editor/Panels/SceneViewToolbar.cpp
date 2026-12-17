#include "Panels/SceneView.h"
#include "UI/EditorUiScale.h"
#include "Panels/Toolbar.h"
#include "Core/EditorActions.h"
#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"
#include "Overlays/SceneCameraPopup.h"
#include "Overlays/SceneGizmoPopup.h"
#include "Overlays/SceneToolbarButton.h"

#include "Settings/EditorSettings.h"
#include "Settings/EditorSettingsPersistence.h"
#include "Shortcuts/EditorCommandInvocation.h"
#include <Debug/Logger.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/TextField.h>
#include <GameObject.h>
#include <SceneSystem/Scene.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Editor
{
namespace
{
using DrawMode = SceneViewDrawMode;

// Scene View search is a case-insensitive substring match on the object name. Component-type
// matching is not part of the basic filter.
bool NameMatchesSearch(std::string_view name, std::string_view query)
{
    if (query.empty())
        return true;
    const auto lower = [](const char character)
    { return static_cast<char>(std::tolower(static_cast<unsigned char>(character))); };
    std::string loweredName(name);
    std::transform(loweredName.begin(), loweredName.end(), loweredName.begin(), lower);
    std::string loweredQuery(query);
    std::transform(loweredQuery.begin(), loweredQuery.end(), loweredQuery.begin(), lower);
    return loweredName.find(loweredQuery) != std::string::npos;
}

// Preset names become file stems under UserSettings/OverlayPresets; reject path characters
// and traversal before the layout writer sees them.
bool IsValidOverlayPresetName(const std::string& name)
{
    if (name.empty() || name.size() > 64 || name.find("..") != std::string::npos)
        return false;
    return std::all_of(name.begin(), name.end(), [](const char character)
                       { return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9') || character == ' ' || character == '-' || character == '_' || character == '.'; });
}

void CollectObjectIds(const Engine::GameObject& object, std::vector<int32_t>& ids, bool children = true)
{
    ids.push_back(object.GetInstanceID());
    if (children)
        for (auto* child : object.GetChildren())
            if (child) CollectObjectIds(*child, ids);
}

} // namespace

IconPainter* SceneView::ResolveToolbarIcons()
{
    if (!NLS::Core::ServiceLocator::Contains<EditorActions>())
        return nullptr;
    auto& context = NLS_SERVICE(EditorActions).GetContext();
    return context.editorResources ? &context.editorResources->GetIconPainter() : nullptr;
}

SceneViewToolbarState SceneView::GetToolbarState() const
{
    auto mode = static_cast<DrawMode>(EditorSettings::GetSceneViewSettingsObject().drawMode);
    if (m_distanceFieldDebug.visualization == Render::DistanceFieldVisualization::Mesh)
        mode = DrawMode::MeshDistanceField;
    else if (m_distanceFieldDebug.visualization == Render::DistanceFieldVisualization::Global)
        mode = DrawMode::GlobalDistanceField;
    return {m_currentOperation, m_currentPivot, m_currentSpace, mode, m_is2D};
}

void SceneView::SetDrawMode(const DrawMode mode)
{
    namespace df = NLS::Render;
    const auto previous = GetToolbarState().drawMode;
    m_drawModeHistory.Remember(previous);
    if (mode == DrawMode::MeshDistanceField || mode == DrawMode::GlobalDistanceField)
        m_distanceFieldDebug.visualization = mode == DrawMode::MeshDistanceField ?
            df::DistanceFieldVisualization::Mesh : df::DistanceFieldVisualization::Global;
    else
    {
        m_distanceFieldDebug.visualization = df::DistanceFieldVisualization::Off;
        EditorSettings::GetSceneViewSettingsObject().drawMode = static_cast<DrawMode>(GetSceneViewDrawModeInfo(mode).persistedValue);
        m_toolbarSettingsDirty = true;
    }
    if (previous != GetToolbarState().drawMode)
    {
        ++m_distanceFieldDebugRevision;
        InvalidateStaticFrameCache();
    }
}

void SceneView::Set2D(const bool enabled)
{
    if (m_is2D == enabled) return;
    if (enabled && HasActiveCameraView())
        ToggleCameraView();
    CancelInputGesture();
    m_vertexSnapLatched = false;
    EnsureCameraFocus();
    m_cameraController.SetFocusState(&m_cameraFocus);
    m_cameraController.SetPlanarNavigation(enabled);
    m_is2D = enabled;
    if (enabled)
    {
        m_saved3DCamera = CaptureSceneViewCamera(m_camera, m_cameraFocus);
        m_saved3DCamera->projection = m_cameraController.IsSceneOrthographicTarget()
            ? Render::EProjectionMode::ORTHOGRAPHIC : Render::EProjectionMode::PERSPECTIVE;
        m_cameraController.AnimateScenePose(m_cameraFocus.focusPoint,
            Maths::Quaternion::LookAt(-Maths::Vector3::Forward, Maths::Vector3::Up),
            m_cameraController.GetSceneViewSize(), true);
        if (m_currentOperation == EGizmoOperation::TRANSLATE) SetCurrentGizmoOperation(EGizmoOperation::RECT);
    }
    else if (m_saved3DCamera)
    {
        m_cameraController.AnimateScenePose(m_cameraFocus.focusPoint, m_saved3DCamera->rotation,
            m_cameraController.GetSceneViewSize(), m_saved3DCamera->projection == Render::EProjectionMode::ORTHOGRAPHIC);
        m_saved3DCamera.reset();
        if (m_currentOperation == EGizmoOperation::RECT) SetCurrentGizmoOperation(EGizmoOperation::TRANSLATE);
    }
    m_cameraMovedForPresentation = true;
    m_pendingClickPickRenderPos.reset();
    m_pendingClickPickingSignature.reset();
    InvalidateStaticFrameCache();
}

bool SceneView::IsToolbarInteractionActive() const
{
    return m_overlayCanvas.HasActiveInteraction() || m_overlayLayout.IsDragging();
}

Maths::Rect SceneView::ResolveViewportRect(float width, float height) const
{
    return {0, 0, width, height};
}

SceneView::OverlayState SceneView::CaptureOverlayState() const
{
    const auto toolbar = GetToolbarState();
    const auto& view = EditorSettings::GetSceneViewSettingsObject();
    const auto& tools = EditorSettings::GetSceneToolSettingsObject();
    auto* icons = ResolveToolbarIcons();
    return {
        .operation = toolbar.operation,
        .pivot = toolbar.pivot,
        .space = toolbar.space,
        .drawMode = toolbar.drawMode,
        .planar = toolbar.is2D,
        .grid = view.showGrid,
        .snap = view.snapEnabled,
        .effects = view.effectsEnabled,
        .visibility = view.sceneVisibility,
        .gizmos = view.showGizmos,
        .translationUnit = tools.translationSnapUnit,
        .rotationUnit = tools.rotationSnapUnit,
        .scalingUnit = tools.scalingSnapUnit,
        .locked = m_rotationLocked,
        .orthographic = IsOrientationOrthographic(),
        .icons = icons,
        .registryGeneration = icons ? icons->GetService().GetRegistry().Generation() : 0u,
        .textureRevision = icons ? icons->GetService().GetTextureRevision() : 0u,
        .iconPixels = ComputeIconTargetPixels(16.0f, CurrentIconMetrics()),
        .iconTheme = static_cast<int>(GetEditorIconThemeVariant()),
    };
}

Maths::Rect SceneView::ResolveContentRect(const Maths::Rect viewportRect)
{
    const bool retain = m_drawnOverlayState && *m_drawnOverlayState == CaptureOverlayState();
    return m_overlayCanvas.ResolveContentRect(viewportRect, retain);
}

void SceneView::SaveSceneOverlayLayout()
{
    if (!m_overlayLayoutPath.empty() && !m_overlayLayout.Save(m_overlayLayoutPath))
        NLS_LOG_ERROR("Could not save Scene View overlay layout: " + m_overlayLayoutPath.string());
}

void SceneView::SetOverlayVisible(const std::string_view id, const bool visible)
{
    m_overlayCanvas.SetVisible(id, visible);
}

void SceneView::ToggleOverlayCollapsed(const std::string_view id)
{
    m_overlayCanvas.ToggleCollapsed(id);
}

void SceneView::SaveOverlayLayout()
{
    SaveSceneOverlayLayout();
}

void SceneView::OpenOverlayMenuAtCursor()
{
    const auto& inputManager = EDITOR_CONTEXT(inputManager);
    if (!inputManager)
        return;
    const auto mouse = EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).ToPoints(inputManager->GetMousePosition());
    // The catalog places itself in overlay-viewport coordinates, like header context menus.
    m_overlayCanvas.OpenCatalogMenu({mouse.x - m_viewportWindowRect.x, mouse.y - m_viewportWindowRect.y});
}

std::filesystem::path SceneView::GetOverlayPresetDirectory() const
{
    return m_overlayLayoutPath.parent_path() / "OverlayPresets";
}

std::filesystem::path SceneView::GetOverlayMenuStatePath() const
{
    // The Overlay Menu foldout state lives in its own file, separate from the layout/presets:
    // expanding a group must not mark a preset dirty.
    return m_overlayLayoutPath.parent_path() / "scene-view-overlay-menu.state";
}

OverlayCatalogGroupState SceneView::LoadOverlayMenuState() const
{
    OverlayCatalogGroupState state;
    std::ifstream file(GetOverlayMenuStatePath());
    if (!file)
        return state;

    std::string line;
    while (std::getline(file, line))
    {
        const auto separator = line.find('\t');
        if (separator == std::string::npos)
            continue;
        const bool expanded = line.substr(0, separator) == "1";
        const std::string group = line.substr(separator + 1);
        if (!group.empty())
            state[group] = expanded;
    }
    return state;
}

bool SceneView::SaveOverlayMenuState(const OverlayCatalogGroupState& state) const
{
    const auto path = GetOverlayMenuStatePath();
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error)
    {
        NLS_LOG_ERROR("Could not create the Overlay Menu state directory: " + path.parent_path().string());
        return false;
    }

    std::ofstream file(path, std::ios::trunc);
    if (!file)
    {
        NLS_LOG_ERROR("Could not save the Overlay Menu state: " + path.string());
        return false;
    }
    for (const auto& [group, expanded] : state)
        file << (expanded ? '1' : '0') << '\t' << group << '\n';
    return static_cast<bool>(file);
}

std::vector<std::string> SceneView::GetOverlayPresetNames() const
{
    std::vector<std::string> names;
    const auto directory = GetOverlayPresetDirectory();
    std::error_code error;
    if (!std::filesystem::is_directory(directory, error))
        return names;
    for (const auto& entry : std::filesystem::directory_iterator(directory, error))
    {
        if (!entry.is_regular_file(error) || entry.path().extension() != ".layout")
            continue;
        names.push_back(entry.path().stem().string());
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool SceneView::SaveOverlayPreset(const std::string_view name)
{
    const std::string presetName(name);
    if (!IsValidOverlayPresetName(presetName))
        return false;
    if (!m_overlayLayout.Save(GetOverlayPresetDirectory() / (presetName + ".layout")))
        return false;
    m_currentOverlayPreset = presetName;
    m_overlayPresetBaseline = m_overlayLayout;
    return true;
}

bool SceneView::ApplyOverlayPreset(const std::string_view name)
{
    const std::string presetName(name);
    if (!IsValidOverlayPresetName(presetName))
        return false;
    SceneViewOverlayLayout preset;
    if (!preset.Load(GetOverlayPresetDirectory() / (presetName + ".layout")))
        return false;
    m_overlayCanvas.CancelInteraction();
    m_overlayLayout.ApplyPreset(preset);
    m_drawnOverlayState.reset();
    SaveSceneOverlayLayout();
    InvalidateStaticFrameCache();
    m_currentOverlayPreset = presetName;
    m_overlayPresetBaseline = m_overlayLayout;
    return true;
}

bool SceneView::DeleteOverlayPreset(const std::string_view name)
{
    const std::string presetName(name);
    if (!IsValidOverlayPresetName(presetName))
        return false;
    std::error_code error;
    if (!std::filesystem::remove(GetOverlayPresetDirectory() / (presetName + ".layout"), error))
        return false;
    if (m_currentOverlayPreset == presetName)
    {
        m_currentOverlayPreset.clear();
        m_overlayPresetBaseline.reset();
    }
    return true;
}

bool SceneView::IsOverlayPresetDirty() const
{
    return m_overlayPresetBaseline && !m_overlayLayout.MatchesPreset(*m_overlayPresetBaseline);
}

std::unique_ptr<UI::UIElement> SceneView::BuildSceneViewToolBarContent(const Maths::Rect& contentRect)
{
    constexpr float gap = 1.0f;
    constexpr float height = 20.0f;
    const float overlayWidth = (std::max)(0.0f, contentRect.width);

    auto toolbar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene-view-toolbar");
    UI::UILayoutParams toolbarLayout;
    toolbarLayout.mode = UI::UILayoutMode::Absolute;
    toolbarLayout.offsetMin = {0.0f, 0.0f};
    toolbarLayout.size = {contentRect.width, contentRect.height};
    toolbarLayout.clipChildren = true;
    toolbar->SetLayout(toolbarLayout);
    toolbar->SetInteractive(true);

    float x = gap;
    constexpr float y = gap;
    auto place = [&](UI::UIElement& element, float requestedWidth) {
        const float available = (std::max)(0.0f, overlayWidth - x - gap);
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.offsetMin = {x, y};
        layout.size = {(std::min)(requestedWidth, available), height};
        layout.clipChildren = true;
        element.SetLayout(layout);
        x += layout.size.x + gap;
    };
    IconPainter* icons = ResolveToolbarIcons();
    auto add = [&](std::string id, std::string label, float size, std::function<void(UI::UIEvent&)> action, bool selected = false, std::string_view iconId = {}, bool arrow = false)
    {
        auto control = std::make_unique<UI::Button>(std::move(id));
        control->SetText(std::move(label));
        control->SetTooltip(control->GetText());
        control->SetAccessibilityLabel(control->GetText());
        control->SetSelected(selected);
        control->AddClass("editor-control");
        control->SetEnabled(static_cast<bool>(action));
        place(*control, size);
        if (icons != nullptr && !iconId.empty())
        {
            auto icon = icons->MakeIconElement(control->GetName() + "/icon", IconId{iconId}, {16.0f, 16.0f},
                selected ? IconState::Selected : action ? IconState::Normal : IconState::Disabled);
            if (icon)
            {
                UI::UILayoutParams iconLayout;
                iconLayout.mode = UI::UILayoutMode::Absolute;
                iconLayout.offsetMin = {(size - (arrow ? 26.0f : 16.0f)) * 0.5f, (height - 16.0f) * 0.5f};
                icon->SetInteractive(false);
                iconLayout.size = {16.0f, 16.0f};
                icon->SetLayout(iconLayout);
                control->SetText(std::string{});
                control->AddChild(std::move(icon));
            }
        }
        if (arrow)
        {
            if (iconId.empty())
                control->SetText({});
            auto marker = std::make_unique<UI::DisclosureArrow>(control->GetName() + "/arrow", UI::DisclosureArrowDirection::Down);
            marker->AddClass("editor-disclosure-arrow");
            UI::UILayoutParams layout;
            layout.mode = UI::UILayoutMode::Absolute;
            layout.offsetMin = {iconId.empty() ? 3.0f : size - 11, 4};
            layout.size = {10, 12};
            marker->SetLayout(layout);
            control->AddChild(std::move(marker));
        }
        control->AddEventListener(UI::UIEventType::Click, std::move(action));
        toolbar->AddChild(std::move(control));
    };
    const auto separator = [&]
    {
        auto line = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "toolbar-separator");
        line->SetInteractive(false);
        line->AddClass("editor-menu-separator");
        UI::UILayoutParams lineLayout;
        lineLayout.mode = UI::UILayoutMode::Absolute;
        lineLayout.offsetMin = {x, y + 6.0f};
        lineLayout.size = {1.0f, height - 12.0f};
        line->SetLayout(lineLayout);
        toolbar->AddChild(std::move(line));
        x += 1.0f + gap;
    };
    add("planar", "2D", 30.0f, [this](UI::UIEvent&)
        { Set2D(!m_is2D); },
        m_is2D,
        m_is2D ? Toolbar2dOn.value : Toolbar2d.value);
    auto toggleSetting = [this, &add](const char* label, bool EditorSceneViewSettingsObject::* member,
        float size, const std::string_view offIconId, const std::string_view onIconId)
    {
        auto& value = EditorSettings::GetSceneViewSettingsObject();
        const bool selected = value.*member;
        add(label, label, size, [this, member](UI::UIEvent&)
            {
            auto& settings = EditorSettings::GetSceneViewSettingsObject();
            settings.*member = !(settings.*member);
            m_toolbarSettingsDirty = true;
            SaveSceneToolbarSettings();
            InvalidateStaticFrameCache(); },
            selected,
            selected ? onIconId : offIconId);
    };
    toggleSetting("Fx", &EditorSceneViewSettingsObject::effectsEnabled, 28.0f, ToolbarEffects.value, ToolbarEffectsOn.value);
    toggleSetting("Visibility", &EditorSceneViewSettingsObject::sceneVisibility, 32.0f, ToolbarVisibility.value, ToolbarVisibility.value);
    add("camera-view", "Scene Camera", 38.0f, [this, id = toolbar->GetName()](UI::UIEvent& event)
        {
        m_overlayCanvas.OpenToolbarPanel(id, *event.currentTarget, SceneCameraPopup::Size,
            [this](UI::UIElement& parent, Maths::Rect bounds)
            {
                SceneCameraPopup::Build(parent, bounds, EditorSettings::GetSceneViewSettingsObject(), EditorSettings::GetViewSettingsObject(),
                    m_camera.GetProjectionMode() != Render::EProjectionMode::ORTHOGRAPHIC,
                    [this](bool commit)
                    {
                        m_toolbarSettingsDirty = true;
                        InvalidateStaticFrameCache();
                        if (commit)
                            SaveSceneToolbarSettings();
                    });
            });
        event.StopPropagation(); },
        false,
        ToolbarCamera.value,
        true);
    const auto toggleGizmos = [this]
    {
        auto& settings = EditorSettings::GetSceneViewSettingsObject();
        settings.showGizmos = !settings.showGizmos;
        m_toolbarSettingsDirty = true;
        SaveSceneToolbarSettings();
        InvalidateStaticFrameCache();
    };
    const auto openGizmos = [this, id = toolbar->GetName()](const UI::UIElement& anchor)
    {
        auto popup = std::make_shared<SceneGizmoPopup>();
        m_overlayCanvas.OpenToolbarPanel(id, anchor, SceneGizmoPopup::Size, [this, popup](UI::UIElement& parent, Maths::Rect bounds)
                                         { popup->Build(parent, bounds, EditorSettings::GetSceneViewSettingsObject(), [this](bool commit)
                                                        {
                    InvalidateStaticFrameCache();
                    if(commit)
                    {
                        m_toolbarSettingsDirty = true;
                        SaveSceneToolbarSettings();
                    } }); });
    };
    auto gizmos = MakeSceneToolbarButton(SceneToolbarGlyph::Gizmos, "Gizmos", "Toggle Gizmos", EditorSettings::GetSceneViewSettingsObject().showGizmos, toggleGizmos, openGizmos);
    place(*gizmos, gizmos->GetLayout().size.x);
    toolbar->AddChild(std::move(gizmos));
    separator();
    add("scene-options", "Options", 28.0f, [this, id = toolbar->GetName()](UI::UIEvent& event)
        {
        const auto& settings = EditorSettings::GetSceneViewSettingsObject();
        std::vector<OverlayCanvas::MenuAction> rows;
        const auto toggle = [&](const char* label, bool EditorSceneViewSettingsObject::* member)
        {
            rows.push_back({label, [this, member]
                            {
                                auto& value = EditorSettings::GetSceneViewSettingsObject().*member;
                                value = !value;
                                m_toolbarSettingsDirty = true;
                                SaveSceneToolbarSettings();
                                InvalidateStaticFrameCache();
                            }, settings.*member});
        };
        toggle("Skybox", &EditorSceneViewSettingsObject::showSkybox);
        toggle("Lighting", &EditorSceneViewSettingsObject::sceneLighting);
        toggle("Effects", &EditorSceneViewSettingsObject::effectsEnabled);
        toggle("Post Processing", &EditorSceneViewSettingsObject::postProcessing);
        toggle("Particles", &EditorSceneViewSettingsObject::showParticles);
        toggle("Gizmos", &EditorSceneViewSettingsObject::showGizmos);
        toggle("3D Icons", &EditorSceneViewSettingsObject::icons3D);
        toggle("Fade Gizmos", &EditorSceneViewSettingsObject::fadeGizmos);
        toggle("Outline", &EditorSceneViewSettingsObject::showSelectionOutline);
        toggle("Wire", &EditorSceneViewSettingsObject::showSelectionWire);
        toggle("Visibility", &EditorSceneViewSettingsObject::sceneVisibility);
        toggle("Always Refresh", &EditorSceneViewSettingsObject::alwaysRefresh);
        rows.push_back({"Hide Selected", [this]
                        { for (auto* object : EDITOR_EXEC(GetSelectedGameObjects())) SetObjectVisibility(*object, false); }});
        rows.push_back({"Show Selected", [this]
                        { for (auto* object : EDITOR_EXEC(GetSelectedGameObjects())) SetObjectVisibility(*object, true); }});
        auto* scene = GetScene();
        rows.push_back({"Isolate", [this]
                        {
                            if (auto* current = GetScene())
                            {
                                auto& visibility = GetSceneVisibilityState(*current);
                                if (visibility.IsIsolating())
                                {
                                    visibility.ExitIsolation();
                                    InvalidateStaticFrameCache();
                                }
                                else
                                    IsolateSelection();
                            }
                        }, scene && GetSceneVisibilityState(*scene).IsIsolating()});
        rows.push_back({"Show All", [this] { ShowAllObjects(); }});
        rows.push_back({"Frame", [this] { FocusSelection(); }});
        rows.push_back({"Build Fields", [this] { BuildSceneDistanceFields(); }});
        m_overlayCanvas.OpenToolbarMenu(id, *event.currentTarget, std::move(rows));
        event.StopPropagation(); },
        false,
        GlyphMore.value);
    return toolbar;
}

std::unique_ptr<UI::UIElement> SceneView::BuildSearchOverlayContent(const Maths::Rect& contentRect)
{
    // Re-apply the filter when the view starts pointing at another scene; per-scene visibility
    // state is reset on bind, so the query has to be rebuilt there.
    if (m_sceneSearchScene != GetScene())
        ApplySceneSearch();

    auto panel = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene-view-search-toolbar");
    UI::UILayoutParams panelLayout;
    panelLayout.mode = UI::UILayoutMode::Absolute;
    panelLayout.offsetMin = {0.0f, 0.0f};
    panelLayout.size = {contentRect.width, contentRect.height};
    panelLayout.clipChildren = true;
    panel->SetLayout(panelLayout);
    panel->SetInteractive(true);

    const float clearWidth = m_sceneSearchQuery.empty() ? 0.0f : 22.0f;
    auto field = std::make_unique<UI::TextField>("scene-search");
    UI::TextFieldOptions options;
    options.commitMode = UI::ETextFieldCommitMode::Continuous;
    options.placeholder = "Search scene";
    field->Synchronize(m_sceneSearchQuery, options);
    field->SetTooltip("Filter the Scene View by object name");
    UI::UILayoutParams fieldLayout;
    fieldLayout.mode = UI::UILayoutMode::Absolute;
    fieldLayout.offsetMin = {4.0f, 4.0f};
    fieldLayout.size = {(std::max)(0.0f, contentRect.width - 8.0f - clearWidth), 25.0f};
    fieldLayout.clipChildren = true;
    field->SetLayout(fieldLayout);
    field->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                            {
        m_sceneSearchQuery = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        ApplySceneSearch(); });
    panel->AddChild(std::move(field));

    if (clearWidth > 0.0f)
    {
        auto clear = std::make_unique<UI::Button>("scene-search-clear");
        clear->SetText("x");
        clear->SetTooltip("Clear the Scene View search");
        clear->AddClass("editor-control");
        UI::UILayoutParams clearLayout;
        clearLayout.mode = UI::UILayoutMode::Absolute;
        clearLayout.offsetMin = {(std::max)(0.0f, contentRect.width - clearWidth - 4.0f), 4.0f};
        clearLayout.size = {clearWidth - 2.0f, 25.0f};
        clear->SetLayout(clearLayout);
        clear->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                                { ClearSceneSearch(); });
        panel->AddChild(std::move(clear));
    }
    return panel;
}

void SceneView::ClearSceneSearch()
{
    m_sceneSearchQuery.clear();
    ApplySceneSearch();
}

void SceneView::SetSceneSearchQuery(std::string query)
{
    if (m_sceneSearchQuery == query)
        return;
    m_sceneSearchQuery = std::move(query);
    ApplySceneSearch();
}

void SceneView::ApplySceneSearch()
{
    auto* scene = GetScene();
    if (scene == nullptr)
        return;
    m_sceneSearchScene = scene;
    auto& visibility = GetSceneVisibilityState(*scene);
    if (m_sceneSearchQuery.empty())
    {
        visibility.ClearSearchHidden();
    }
    else
    {
        std::vector<int32_t> hidden;
        for (auto* object : scene->GetGameObjects())
        {
            if (object == nullptr)
                continue;
            if (!NameMatchesSearch(object->GetName(), m_sceneSearchQuery))
                hidden.push_back(object->GetInstanceID());
        }
        visibility.ReplaceSearchHidden(hidden);
    }
    m_hasPickingSample = false;
    m_pendingClickPickRenderPos.reset();
    m_pendingClickPickingSignature.reset();
    InvalidateStaticFrameCache();
}

void SceneView::SetObjectVisibility(Engine::GameObject& object, bool visible, bool includeChildren)
{
    auto* scene = object.GetScene();
    if (!scene)
        return;
    auto& visibility = GetSceneVisibilityState(*scene);
    std::vector<int32_t> ids;
    CollectObjectIds(object, ids, includeChildren);
    visibility.SetHidden(ids, !visible);
    m_hasPickingSample = false;
    m_pendingClickPickRenderPos.reset(); m_pendingClickPickingSignature.reset();
    InvalidateStaticFrameCache();
}

bool SceneView::IsObjectHidden(const Engine::GameObject& object) const
{
    const auto* scene = object.GetScene();
    const auto* visibility = scene ? FindSceneVisibilityState(*scene) : nullptr;
    return visibility && visibility->IsHidden(object.GetInstanceID());
}

void SceneView::SetObjectPicking(Engine::GameObject& object, bool enabled, bool includeChildren)
{
    auto* scene = object.GetScene();
    if (!scene)
        return;
    auto& visibility = GetSceneVisibilityState(*scene);
    std::vector<int32_t> ids;
    CollectObjectIds(object, ids, includeChildren);
    visibility.SetPickingDisabled(ids, !enabled);
    m_hasPickingSample = false;
    m_pendingClickPickRenderPos.reset(); m_pendingClickPickingSignature.reset();
    InvalidateStaticFrameCache();
}

bool SceneView::IsObjectPickingDisabledSelf(const Engine::GameObject& object) const
{
    const auto* scene = object.GetScene();
    const auto* visibility = scene ? FindSceneVisibilityState(*scene) : nullptr;
    return visibility && visibility->IsPickingDisabled(object.GetInstanceID());
}

uint64_t SceneView::GetSceneVisibilityRevision(const Engine::Scene& scene) const
{
    const auto* visibility = FindSceneVisibilityState(scene);
    return visibility != nullptr ? visibility->Revision() : 0u;
}

bool SceneView::IsObjectPickingDisabled(const Engine::GameObject& object) const
{
    for (const auto* current = &object; current != nullptr; current = current->GetParent())
    {
        if (IsObjectPickingDisabledSelf(*current))
            return true;
    }
    return false;
}

void SceneView::IsolateSelection()
{
    const auto selected = EDITOR_EXEC(GetSelectedGameObjects());
    auto* scene = GetScene();
    if (!scene || selected.empty())
        return;
    auto& visibility = GetSceneVisibilityState(*scene);
    std::vector<int32_t> ids;
    for (auto* object : selected)
        if (object && object->GetScene() == scene)
            CollectObjectIds(*object, ids);
    std::sort(ids.begin(), ids.end()); ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    if (ids.empty())
        return;
    visibility.Isolate(ids);
    InvalidateStaticFrameCache();
}

void SceneView::ShowAllObjects()
{
    // "Show All" resets every visibility filter, including the transient search query.
    m_sceneSearchQuery.clear();
    if (auto* scene = GetScene())
        GetSceneVisibilityState(*scene).ShowAll();
    m_hasPickingSample = false;
    InvalidateStaticFrameCache();
}

void SceneView::SaveSceneToolbarSettings()
{
    EditorSettingsRegistry registry;
    EditorSettings::RegisterSettingObjects(registry);
    const auto path = EditorSettingsPersistence::UserSettingsPath();
    if (EditorSettingsPersistence::Save(path, registry))
        m_toolbarSettingsDirty = false;
    else
        NLS_LOG_ERROR("Could not save Scene View preferences: " + path.string());
}
}
