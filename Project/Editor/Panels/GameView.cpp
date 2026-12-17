#include <Components/CameraComponent.h>
#include "UI/EditorUiScale.h"
#include <Rendering/Buffers/UniformBuffer.h>
#include <Rendering/SceneRendererFactory.h>
#include <Engine/Rendering/GameOutput.h>
#include <Engine/Components/TransformComponent.h>
#include <Engine/Components/MeshFilter.h>
#include <Rendering/Resources/Mesh.h>
#include "Panels/GameView.h"
#include "Panels/EditorPanelPrimitives.h"
#include "Core/EditorActions.h"
#include "Core/EditorInputFrame.h"
#include "Settings/EditorSettings.h"
#include "Settings/EditorSettingsPersistence.h"
#include <UI/Controls/Button.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/TextField.h>
#include <Components/PhysicsColliderComponent.h>
#include <Components/LightComponent.h>
#include <charconv>
#include <Scripting/ScriptEngineApi.h>
#include <Rendering/RHI/Core/RHIResource.h>
#include <UI/Rendering/UIDrawSnapshotAdapter.h>
#include <Rendering/Context/DriverAccess.h>
#include <UI/Documents/UIDocumentSourceResolver.h>
#include <UI/Dev/SharedDemoTree.h>
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <array>
#include <cstring>

using namespace NLS;
using namespace NLS::Editor;
namespace
{
constexpr float toolbarRowHeight = 26.0f;
constexpr float toolbarGap = 4.0f;

float GameViewFramebufferScale()
{
    const auto& window = *EDITOR_CONTEXT(window);
    return EditorUiScale::FromWindow(window).pixelsPerPoint;
}

void Place(UI::UIElement& element, Maths::Rect rect)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {rect.x, rect.y};
    layout.size = {rect.width, rect.height};
    layout.clipChildren = true;
    element.SetLayout(layout);
}

Maths::Color Rgba(unsigned r, unsigned g, unsigned b, unsigned a)
{
    return {r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f};
}
} // namespace
#include "GameViewGizmos.inl"
void GameView::BeginPlayPreview()
{
    m_wasOpenedBeforePlay = IsOpened();
    m_maximized = EditorSettings::GetGameViewSettingsObject().maximizeOnPlay || std::getenv("NLS_EDITOR_FOCUS_GAMEVIEW") != nullptr;
    if (m_maximized)
    {
        m_previousDock = GetDock();
        m_previousRect = GetRect();
        const auto surface = EDITOR_EXEC(GetPanelsManager()).GetSurfaceSize();
        SetDock(UI::EPanelDock::Floating);
        SetRect({0, 0, surface.x, surface.y});
    }
    m_outputNeedsClear=true;
    m_outputSession=0;m_outputFrame=0;
    Render::DriverRendererAccess::SetPreviewVsyncOverride(*EDITOR_CONTEXT(driver),
        EditorSettings::GetGameViewSettingsObject().vsync?std::optional<bool>(true):std::nullopt);
    Open();
    Focus();
}
void GameView::EndPlayPreview()
{
    ReleaseGameInput();
    if (std::exchange(m_maximized, false))
    {
        SetDock(m_previousDock);
        SetRect(m_previousRect);
    }
    Render::DriverRendererAccess::SetPreviewVsyncOverride(*EDITOR_CONTEXT(driver),std::nullopt);
    m_outputNeedsClear=true;
    m_outputSession=0;m_outputFrame=0;
    if (!m_wasOpenedBeforePlay) Close();
}

void GameView::Update(float deltaSeconds)
{
    AView::Update(deltaSeconds);
    if (m_maximized)
    {
        const auto surface = EDITOR_EXEC(GetPanelsManager()).GetSurfaceSize();
        SetRect({0, 0, surface.x, surface.y});
    }
    if (!IsOpened() || !IsHovered() || EDITOR_EXEC(GetPlayModeController()).IsActive()) return;
    const auto frame = CaptureEditorInputFrame(*EDITOR_CONTEXT(inputManager));
    if (frame.sourceInputFrame == m_lastPointerInputFrame) return;
    m_lastPointerInputFrame = frame.sourceInputFrame;
    const auto& settings = EditorSettings::GetGameViewSettingsObject();
    if (!settings.fit && frame.mouse[2]) m_pan += frame.delta;
}

void GameView::ReleaseGameInput()
{
    if (m_input.IsFocused())
    {
        EDITOR_CONTEXT(window)->SetCursorMode(Cursor::ECursorMode::NORMAL);
        EDITOR_CONTEXT(window)->SetInfiniteCursorWrapEnabled(false);
    }
    m_input.Release();
}

NLS::Scripting::GameInputFrame GameView::CaptureGameInput()
{
    auto raw = CaptureEditorInputFrame(*EDITOR_CONTEXT(inputManager));
    const auto pointer = EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).ToPoints(EDITOR_CONTEXT(inputManager)->GetMousePosition());
    const bool ownsPointer = IsHovered() && m_presentation.Contains(pointer);
    const bool windowFocused = EDITOR_CONTEXT(window)->IsFocused() && (!m_input.IsFocused() || IsFocused());
    auto& controller = EDITOR_EXEC(GetPlayModeController());
    const bool active = controller.GetState() == PlaySessionState::Playing || controller.GetState() == PlaySessionState::Stepping;
    if (!IsOpened() || !active) ReleaseGameInput();
    const bool wasFocused = m_input.IsFocused();
    auto frame = m_input.Route(std::move(raw), m_presentation, pointer, ownsPointer,
        IsOpened() && windowFocused, active && m_presentation.sessionId==controller.GetSessionId() &&
        m_presentation.display==static_cast<uint32_t>(EditorSettings::GetGameViewSettingsObject().display), controller.GetSessionId());
    if (wasFocused && !m_input.IsFocused())
        EDITOR_CONTEXT(window)->SetCursorMode(Cursor::ECursorMode::NORMAL);
    EDITOR_EXEC(GetRuntimePlaySession()).NotifyFocus(frame.focused);
    return frame;
}

void GameView::OnFocusChanged(bool focused)
{
    if (!focused) ReleaseGameInput();
}

void GameView::OnOpenChanged(bool opened)
{
    AView::OnOpenChanged(opened);
    if (!opened) ReleaseGameInput();
}

Maths::Rect GameView::ResolveViewportRect(float width, float height) const
{
    const float rowStride = toolbarRowHeight + toolbarGap;
    const float optionsTop = m_showOptions ? 3.0f * rowStride : 0.0f;
    const float top = toolbarGap + rowStride + optionsTop;
    return {0, top, width, (std::max)(0.0f, height - top)};
}

Maths::Rect GameView::ResolvePresentedImage(Maths::Rect viewport)
{
    auto size = GetSafeSize();
    if (m_outputTextureView && m_outputTextureView->GetTexture())
    {
        const auto& actual = m_outputTextureView->GetTexture()->GetDesc().extent;
        size = {static_cast<uint16_t>(actual.width), static_cast<uint16_t>(actual.height)};
    }
    const auto& settings = EditorSettings::GetGameViewSettingsObject();
    m_presentation = GameViewPresentation::Resolve({m_viewportWindowRect.x, m_viewportWindowRect.y},
        {viewport.width, viewport.height}, GameViewSizeMode::FixedResolution,
        size.first, size.second, GameViewFramebufferScale(), false, settings.fit, settings.scale, m_pan);
    m_presentation.generation = m_outputFrame;
    m_presentation.sessionId = m_outputSession;
    m_presentation.display = m_outputDisplay;
    const auto imageSize = m_presentation.imageMax - m_presentation.imageMin;
    return {viewport.x + m_presentation.imageMin.x - m_viewportWindowRect.x,
        viewport.y + m_presentation.imageMin.y - m_viewportWindowRect.y, imageSize.x, imageSize.y};
}

std::pair<uint16_t, uint16_t> GameView::ResolveRenderSize(Maths::Vector2 available) const
{
    const auto& settings = EditorSettings::GetGameViewSettingsObject();
    const auto view = GameViewPresentation::Resolve({}, available,
        settings.sizeMode,
        std::clamp(settings.width, 1, 8192), std::clamp(settings.height, 1, 8192),
        GameViewFramebufferScale(), settings.lowResolution, true, 1, {});
    return {static_cast<uint16_t>(view.width), static_cast<uint16_t>(view.height)};
}

void GameView::SaveViewSettings()
{
    const auto& settings = EditorSettings::GetGameViewSettingsObject();
    if (EDITOR_EXEC(GetPlayModeController()).IsActive())
        Render::DriverRendererAccess::SetPreviewVsyncOverride(*EDITOR_CONTEXT(driver),
            settings.vsync ? std::optional<bool>(true) : std::nullopt);
    EditorSettingsRegistry registry;
    EditorSettings::RegisterSettingObjects(registry);
    EditorSettingsPersistence::Save(EditorSettingsPersistence::UserSettingsPath(), registry);
    InvalidateStaticFrameCache();
}

void GameView::AppendControls(UI::UIElement& root, float width)
{
    auto& settings = EditorSettings::GetGameViewSettingsObject();
    float x = toolbarGap;
    float y = toolbarGap;
    const float step = toolbarRowHeight + toolbarGap;
    const auto place = [&](UI::UIElement& element, float requestedWidth) {
        const float available = (std::max)(0.0f, width - x - toolbarGap);
        const float actualWidth = (std::min)(requestedWidth, available);
        Place(element, {x, y, actualWidth, toolbarRowHeight});
        x += actualWidth + toolbarGap;
    };
    const auto addButton = [&](std::string id, std::string text, float requestedWidth, std::function<void()> action, bool selected = false) {
        auto control = std::make_unique<UI::Button>(std::move(id));
        control->SetText(std::move(text));
        control->SetSelected(selected);
        ApplyPanelControl(*control, selected);
        place(*control, requestedWidth);
        control->AddEventListener(UI::UIEventType::Click, [action = std::move(action)](UI::UIEvent&) { action(); });
        root.AddChild(std::move(control));
    };
    const auto toggle = [&](const char* id, const char* label, float requestedWidth, bool EditorGameViewSettingsObject::* field) {
        addButton(id, label, requestedWidth, [this, field] {
            auto& current = EditorSettings::GetGameViewSettingsObject();
            current.*field = !(current.*field);
            SaveViewSettings();
        }, settings.*field);
    };
    addButton("display", "Display " + std::to_string(static_cast<int>(settings.display) + 1), width * 0.16f, [this] {
        auto& current = EditorSettings::GetGameViewSettingsObject();
        current.display = static_cast<GameViewDisplayIndex>((static_cast<int>(current.display) + 1) % 8);
        SaveViewSettings();
    });
    struct Preset { const char* name; GameViewSizeMode mode; int width; int height; };
    static constexpr std::array presets{Preset{"Free Aspect", GameViewSizeMode::FreeAspect, 16, 9}, Preset{"16:9", GameViewSizeMode::AspectRatio, 16, 9},
        Preset{"4:3", GameViewSizeMode::AspectRatio, 4, 3}, Preset{"9:16", GameViewSizeMode::AspectRatio, 9, 16}, Preset{"1280 x 720", GameViewSizeMode::FixedResolution, 1280, 720},
        Preset{"1920 x 1080", GameViewSizeMode::FixedResolution, 1920, 1080}, Preset{"3840 x 2160", GameViewSizeMode::FixedResolution, 3840, 2160}};
    auto preset = std::make_unique<UI::Dropdown>("resolution");
    UI::DropdownOptions options;
    for (size_t i = 0; i < presets.size(); ++i)
    {
        const auto& item = presets[i];
        options.items.push_back(item.name);
        if (settings.sizeMode == item.mode && (item.mode == GameViewSizeMode::FreeAspect || (settings.width == item.width && settings.height == item.height)))
            options.selected = static_cast<int32_t>(i);
    }
    options.items.emplace_back("Custom");
    if (options.selected < 0) options.selected = static_cast<int32_t>(presets.size());
    (void)preset->Synchronize(options);
    place(*preset, width * 0.24f);
    preset->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        const auto index = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
        if (index < 0 || static_cast<size_t>(index) >= presets.size()) return;
        const auto& preset = presets[static_cast<size_t>(index)];
        auto& current = EditorSettings::GetGameViewSettingsObject();
        current.sizeMode = preset.mode;
        current.width = preset.width;
        current.height = preset.height;
        m_pan = {};
        SaveViewSettings();
    });
    toggle("fit", "Fit", width * 0.11f, &EditorGameViewSettingsObject::fit);
    addButton("original-scale", "1:1", width * 0.11f, [this] {
        auto& current = EditorSettings::GetGameViewSettingsObject();
        current.fit = false;
        current.scale = 1;
        m_pan = {};
        SaveViewSettings();
    });
    addButton("options", "Options", width * 0.17f, [this] { m_showOptions = !m_showOptions; });
    if (m_showOptions)
    {
        auto row = [&] { x = toolbarGap; y += step; };
        row();
        toggle("maximize", "Maximize", width / 6.4f, &EditorGameViewSettingsObject::maximizeOnPlay);
        toggle("mute", "Mute", width / 6.4f, &EditorGameViewSettingsObject::muteAudio);
        toggle("shortcuts", "Shortcuts", width / 6.4f, &EditorGameViewSettingsObject::editorShortcuts);
        toggle("vsync", "VSync", width / 6.4f, &EditorGameViewSettingsObject::vsync);
        toggle("stats", "Stats", width / 6.4f, &EditorGameViewSettingsObject::stats);
        toggle("gizmos", "Gizmos", width / 6.4f, &EditorGameViewSettingsObject::gizmos);
        row();
        toggle("cameras", "Cameras", width / 6.4f, &EditorGameViewSettingsObject::cameraGizmos);
        toggle("lights", "Lights", width / 6.4f, &EditorGameViewSettingsObject::lightGizmos);
        toggle("colliders", "Colliders", width / 6.4f, &EditorGameViewSettingsObject::colliderGizmos);
        toggle("bounds", "Bounds", width / 6.4f, &EditorGameViewSettingsObject::boundsGizmos);
        toggle("warning", "Warn", width / 6.4f, &EditorGameViewSettingsObject::warnNoCamera);
        toggle("clear", "Clear", width / 6.4f, &EditorGameViewSettingsObject::clearInEdit);
        row();
        toggle("low-res", "Low-res", width * 0.18f, &EditorGameViewSettingsObject::lowResolution);
        const auto numeric = [&](const char* id, int EditorGameViewSettingsObject::* field) {
            auto control = std::make_unique<UI::TextField>(id);
            UI::TextFieldOptions options;
            options.filter.allowedCharacters = "0123456789";
            options.filter.maxLengthBytes = 4;
            control->Synchronize(std::to_string(settings.*field), options);
            control->AddEventListener(UI::UIEventType::ValueChanged, [this, field](UI::UIEvent& event) {
                const auto& text = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
                int value = 0;
                if (std::from_chars(text.data(), text.data() + text.size(), value).ec != std::errc{}) return;
                auto& current = EditorSettings::GetGameViewSettingsObject();
                current.*field = std::clamp(value, 1, 8192);
                SaveViewSettings();
            });
            place(*control, width * 0.19f);
            root.AddChild(std::move(control));
        };
        numeric("width", &EditorGameViewSettingsObject::width);
        numeric("height", &EditorGameViewSettingsObject::height);
        addButton("custom-mode", settings.sizeMode == GameViewSizeMode::AspectRatio ? "Aspect" : "Pixels", width * 0.18f, [this] {
            auto& current = EditorSettings::GetGameViewSettingsObject();
            current.sizeMode = current.sizeMode == GameViewSizeMode::AspectRatio ? GameViewSizeMode::FixedResolution : GameViewSizeMode::AspectRatio;
            SaveViewSettings();
        });
    }
    root.AddChild(std::move(preset));
}

void GameView::PrepareContent()
{
    const auto& settings = EditorSettings::GetGameViewSettingsObject();
    ObserveContent(m_showOptions, settings.display, settings.sizeMode, settings.width, settings.height, settings.fit, settings.gizmos, settings.stats, settings.warnNoCamera && !GetCamera());
    if (m_showOptions)
        ObserveContent(settings.maximizeOnPlay, settings.muteAudio, settings.editorShortcuts, settings.vsync, settings.cameraGizmos, settings.lightGizmos, settings.colliderGizmos, settings.boundsGizmos, settings.warnNoCamera, settings.clearInEdit, settings.lowResolution);
}

bool GameView::UpdateViewportLayers(UI::UIElement& root, Maths::Rect viewport, UI::UIElement* live)
{
    const auto& settings = EditorSettings::GetGameViewSettingsObject();
    if (!settings.gizmos && !settings.stats && AView::UpdateViewportLayers(root, viewport, live))
        return true;
    if (settings.gizmos) AppendGizmos(root, viewport);
    if (!GetCamera() && settings.warnNoCamera)
    {
        auto warning = std::make_unique<UI::Label>("camera-warning");
        warning->SetText("No cameras rendering");
        Place(*warning, {viewport.x + 10, viewport.y + 8, viewport.width - 20, 22});
        root.AddChild(std::move(warning));
    }
    if (settings.stats)
    {
        const auto& session = EDITOR_EXEC(GetRuntimePlaySession());
        const auto& frame = session.GetFrame();
        char text[256];
        std::snprintf(text, sizeof(text), "Game: %.1f FPS | %u x %u\nCPU: %.2f ms | Audio Voices: %zu",
            frame.unscaledDeltaTime > 0 ? 1.0 / frame.unscaledDeltaTime : 0.0,
            m_presentation.width, m_presentation.height, session.GetLastTickMilliseconds() + m_lastRenderMilliseconds,
            session.GetAudioVoiceCount());
        auto label = std::make_unique<UI::Label>("game-stats");
        std::string stats(text);
        if (m_outputStats)
            stats += "\nDraws: " + std::to_string(m_outputStats->batchCount) + " | Triangles: " +
                std::to_string(m_outputStats->polyCount) + " | Vertices: " + std::to_string(m_outputStats->vertexCount);
        label->SetText(std::move(stats));
        Place(*label, {viewport.x + 10, viewport.y + 32, viewport.width - 20, 72});
        root.AddChild(std::move(label));
    }
    root.SetInteractive(true);
    root.AddEventListener(UI::UIEventType::Scroll, [this, viewport](UI::UIEvent& event) {
        if (event.position.y < viewport.y || EDITOR_EXEC(GetPlayModeController()).IsActive()) return;
        auto& current = EditorSettings::GetGameViewSettingsObject();
        current.fit = false;
        current.scale = std::clamp(current.scale * std::pow(1.15f, -event.wheel), 0.1f, 8.0f);
        event.StopPropagation();
    });
    AppendControls(root, viewport.width);
    return false;
}

GameView::GameView(const std::string& title, bool opened)
    : AView({.name = title, .identity = "game-view", .dock = UI::EPanelDock::Center, .opened = opened}),
      m_sceneManager(EDITOR_CONTEXT(sceneManager))
{
    SetRequiresRetiredFrameConsumption(true);
}

void GameView::EnsureRenderer()
{
    if (m_renderer != nullptr)
        return;
    if (!IsSceneRendererAvailable())
        return;

    NLS_LOG_INFO("[Startup] Creating Game View renderer");
    m_renderer = Engine::CreateSceneRenderer(*EDITOR_CONTEXT(driver),Engine::SceneRendererKind::Forward);
}

Render::Camera* GameView::GetCamera()
{
    if(m_renderingOutput)return &m_outputCamera;
    auto* scene=m_sceneManager.GetCurrentScene();
    if(!scene)return nullptr;
    const auto output=Engine::GameOutput::Build(*scene,static_cast<uint32_t>(EditorSettings::GetGameViewSettingsObject().display),m_lastResolvedViewSize.first,m_lastResolvedViewSize.second);
    return output.cameras.empty()?nullptr:output.cameras.front()->GetRenderCamera();
}

Engine::Scene* GameView::GetScene()
{
	return m_sceneManager.GetCurrentScene();
}

Engine::BaseSceneRenderer::SceneDescriptor GameView::CreateSceneDescriptor()
{
	auto descriptor = AView::CreateSceneDescriptor();
	descriptor.trustSceneRenderContentRevision = true;
    descriptor.skipSceneDrawables=m_backgroundPass;
    descriptor.includeSkyboxes=m_includeSkybox;
	return descriptor;
}

void GameView::ConfigureFrameDescriptor(Render::FrameDescriptor& descriptor)
{
    if(!m_renderingOutput)return;
    descriptor.outputViewport=m_outputViewport;
    descriptor.renderWidth=static_cast<uint16_t>(m_outputViewport.z);
    descriptor.renderHeight=static_cast<uint16_t>(m_outputViewport.w);
    auto& session=EDITOR_EXEC(GetRuntimePlaySession());
    if(session.IsActive())
    {
        descriptor.playSessionId=session.GetSessionId();
        descriptor.simulationFrame=session.GetFrame().frameIndex;
        descriptor.gameTime=session.GetFrame().time;
        if(m_lastCameraPass)
            descriptor.gameUiSnapshot=NLS::UI::AdaptUIDrawSnapshot(session.GetUI().BuildScreenSnapshot(m_renderOutputWidth,m_renderOutputHeight,1,session.GetFrame().frameIndex,static_cast<uint32_t>(EditorSettings::GetGameViewSettingsObject().display)));
    }
    else if(m_lastCameraPass)descriptor.gameUiSnapshot=m_uiCoreSnapshot?m_uiCoreSnapshot:m_previewSnapshot;
}

void GameView::Render(uint16_t width,uint16_t height)
{
    auto* scene=GetScene();
    if(!scene || !width || !height || !IsSceneRendererAvailable())return;
    const auto& settings=EditorSettings::GetGameViewSettingsObject();
    const auto output=Engine::GameOutput::Build(*scene,static_cast<uint32_t>(settings.display),width,height);
    m_renderOutputWidth=width;m_renderOutputHeight=height;
    const auto renderStarted=std::chrono::steady_clock::now();
    const auto& session=EDITOR_EXEC(GetRuntimePlaySession());
    const auto sessionId=session.IsActive()?session.GetSessionId():0;
    const auto sceneEpoch=static_cast<uint64_t>(scene->GetInstanceID());
    if(m_outputSession!=sessionId || m_outputSceneEpoch!=sceneEpoch || m_outputDisplay!=output.display || m_outputWidth!=width || m_outputHeight!=height)
        m_outputNeedsClear=true;
    Render::FrameInfo totalStats{};
    bool hasStats=true,allPublished=true;
    const size_t count=output.cameras.size()+1;
    if(m_cameraRenderers.size()+1<count)m_cameraRenderers.resize(count-1);
    const bool edit=!EDITOR_EXEC(GetPlayModeController()).IsActive();
    if(edit)
    {
        m_previewUI.SyncCanvases(scene->GetFastAccessComponents().uiCanvases);
        for(auto* canvas:m_previewUI.GetCanvases())
            if(canvas && !canvas->GetDocument() && !canvas->GetDocumentPath().empty())
            {
                const auto path=NLS::UI::ResolveProjectUIDocumentPath(EDITOR_CONTEXT(projectAssetsPath),canvas->GetDocumentPath());
                if(!path.empty())canvas->LoadDocumentResolvedPath(path,nullptr);
            }
        // One real scale for this frame's UI. The panel wants a logical extent with a
        // physical/logical ratio (VisualPanel.h:29-35), and the preview UI service wants
        // a scale for the target it is about to lay out against. Both want the window's
        // ratio, which is what the DPI scale helper applies.
        const float viewDpiScale = EDITOR_CONTEXT(window) != nullptr
        	? EDITOR_CONTEXT(window)->GetDpiScale() : 1.0f;
        m_previewUI.SetInputDisplay(output.display);
        // The preview target is `width`x`height` physical, so it is laid out at that
        // scale rather than at a literal 1.
        m_previewUI.ConfigureOutput(output.display,{float(width),float(height)},viewDpiScale);
        m_previewUI.Tick(0,{float(width),float(height)},viewDpiScale,0);
        // The shared core's own tree, drawn through the same snapshot and the same renderer as the
        // document canvases above. This is what makes the core's output visible in a real render
        // target instead of only in an offscreen check: the editor host builds a VisualPanel,
        // produces a frame and hands it to the GameView's UI overlay.
        //
        // The tree is built once when the panel has no root yet, not per frame: BuildFrame arranges
        // the existing tree each frame, so rebuilding would allocate a tree only to throw it away.
        if (std::getenv("NLS_EDITOR_UICORE_DEMO") != nullptr)
        {
            auto& panel = m_uiCorePanel;
            if (!panel)
                panel = std::make_unique<NLS::UI::VisualPanel>();
            NLS::UI::PanelSettings panelSettings;
            // `width`/`height` are the physical render extent (ResolveRenderSize already
            // multiplied the logical size by the framebuffer scale), and PanelSettings
            // width is documented as logical, so the logical extent is used here instead.
            const auto logicalViewSize = EDITOR_CONTEXT(window) != nullptr
            	? EDITOR_CONTEXT(window)->GetSize() : Maths::Vector2{ float(width), float(height) };
            panelSettings.width = logicalViewSize.x;
            panelSettings.height = logicalViewSize.y;
            // The real ratio, not a literal 1: the panel is rebuilt every frame, so a literal
            // here would size its elements in device pixels rather than logical units.
            panelSettings.dpiScale = viewDpiScale;
            panelSettings.frameId = 0u;
            panel->SetSettings(panelSettings);
            if (panel->GetRoot() == nullptr)
            {
                NLS::UI::DemoTreeSizes demoSizes;
                demoSizes.surfaceWidth = static_cast<float>(width);
                demoSizes.surfaceHeight = static_cast<float>(height);
                panel->SetRoot(NLS::UI::BuildSharedDemoTree(demoSizes));
            }
            NLS::UI::UIDrawSnapshot coreSnapshot;
            if (panel->BuildFrame(coreSnapshot))
                m_uiCoreSnapshot = NLS::UI::AdaptUIDrawSnapshot(coreSnapshot);
        }
        m_previewSnapshot=NLS::UI::AdaptUIDrawSnapshot(m_previewUI.GetLatestSnapshot());
    }
    const bool clear=m_outputNeedsClear || (edit && settings.clearInEdit) || output.cameras.empty();
    // Separate renderer capture state per camera; all packages retain the same immutable attachments.
    m_renderingOutput=true;
    for(size_t index=0;index<count;++index)
    {
        m_backgroundPass=index==0;
        m_lastCameraPass=index+1==count;
        m_includeSkybox=false;
        // A retained output does not need a background pass when cameras
        // follow it. Publishing an empty pass fails the offscreen submission.
        if (m_backgroundPass && !clear && !m_lastCameraPass)
            continue;
        if(m_backgroundPass)
        {
            m_outputCamera=Render::Camera{};
            m_outputCamera.SetClearColor({0,0,0});
            m_outputCamera.SetClearColorBuffer(clear);
            m_outputCamera.SetClearDepthBuffer(clear);
            m_outputCamera.SetClearStencilBuffer(clear);
            m_outputViewport={0,0,float(width),float(height)};
        }
        else
        {
            auto* camera=output.cameras[index-1];
            m_outputCamera=*camera->GetRenderCamera();
            const auto mode=camera->GetClearMode();
            m_includeSkybox=mode==Engine::CameraComponent::ECameraClearMode::SKYBOX;
            m_outputCamera.SetClearColorBuffer(mode==Engine::CameraComponent::ECameraClearMode::SKYBOX || mode==Engine::CameraComponent::ECameraClearMode::SOLID_COLOR);
            m_outputCamera.SetClearDepthBuffer(mode!=Engine::CameraComponent::ECameraClearMode::NOTHING);
            m_outputCamera.SetClearStencilBuffer(mode!=Engine::CameraComponent::ECameraClearMode::NOTHING);
            const auto rect=camera->GetViewportRect();
            const int x=std::clamp(int(std::round(rect.x*width)),0,int(width)-1);
            const int y=std::clamp(int(std::round((1-rect.y-rect.w)*height)),0,int(height)-1);
            m_outputViewport={float(x),float(y),float(std::max(1,std::min(int(width)-x,int(std::round(rect.z*width))))),
                float(std::max(1,std::min(int(height)-y,int(std::round(rect.w*height)))))};
        }
        if(index)m_renderer.swap(m_cameraRenderers[index-1]);
        // AView records renderer-owned snapshots and preserves the existing retirement policy.
        AView::Render(width,height);
        allPublished &= WasLastRenderFramePublished();
        const auto& stats=GetLastRenderedFrameInfoSnapshot();
        if(stats){totalStats.batchCount+=stats->batchCount;totalStats.polyCount+=stats->polyCount;totalStats.vertexCount+=stats->vertexCount;}
        else hasStats=false;
        if(index)m_renderer.swap(m_cameraRenderers[index-1]);
    }
    m_backgroundPass=false;m_lastCameraPass=false;m_renderingOutput=false;
    m_outputNeedsClear=!allPublished;
    m_outputStats=hasStats?std::optional(totalStats):std::nullopt;
    m_lastRenderMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-renderStarted).count();
    if(allPublished){m_outputSession=sessionId;m_outputFrame=session.GetFrame().frameIndex;m_outputSceneEpoch=sceneEpoch;m_outputDisplay=output.display;m_outputWidth=width;m_outputHeight=height;}
}
