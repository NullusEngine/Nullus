#pragma once

#include <Windowing/Context/Device.h>
#include <Windowing/Window.h>
#include <Core/ResourceManagement/ShaderManager.h>
#include <Rendering/Context/Driver.h>
#include <Rendering/Settings/EGraphicsBackend.h>
#include <Rendering/Settings/DriverSettings.h>
#include <UI/Panels/PanelView.h>
#include <UI/Panels/Panel.h>
#include <UI/Panels/UiViewScale.h>
#include <UI/Rendering/UiDrawDataSnapshot.h>
#include <UI/Text/UIClipboard.h>
#include <Windowing/Inputs/InputManager.h>

#include <chrono>
#include <exception>
#include <vector>

#include <Eventing/Event.h>

#include "Core/LauncherCanvasInput.h"
#include "Core/LauncherUiPresenter.h"
#include "Core/TemplateManager.h"

namespace NLS::Render
{
    class Texture2D;
}

namespace NLS::Render
{
    class RHITextureView;
}

namespace NLS
{
struct LauncherRunResult
{
    bool ready = false;
    std::string projectPath;
    std::string projectName;
    std::string editorExecutablePath;
};

struct LauncherActionIconIds
{
    UI::UiTextureId openFolder{};
    UI::UiTextureId back{};
    UI::UiTextureId add{};
    UI::UiTextureId templates{};
    UI::UiTextureId listView{};
    UI::UiTextureId gridView{};
    UI::UiTextureId starOutline{};
    UI::UiTextureId starFilled{};
    UI::UiTextureId more{};
    UI::UiTextureId statusValid{};
    UI::UiTextureId statusWarning{};
};

class LauncherPanel;

/**
 * A simple panel that allow the user to select the project to launch
 */
class Launcher
{
public:
    /**
     * Constructor
     * @param backendOverride Optional backend override from command line
     * @param renderDocOverride Optional one-shot RenderDoc override from command line
     */
    Launcher(
        std::optional<Render::EGraphicsBackend> backendOverride = std::nullopt,
        std::optional<Render::RenderDocSettings> renderDocOverride = std::nullopt);

    ~Launcher();

    /**
     * Run the project hub logic
     */
    LauncherRunResult Run();

    /**
     * Setup the project hub specific context (minimalist context)
     */
    void SetupContext();

    /**
     * Register the project (identified from the given path) into the project hub
     * @param p_path
     */
    void RegisterProject(const std::string& p_path);

private:
    std::shared_ptr<NLS::Render::RHITextureView> m_brandTextureView;
    NLS::Render::Texture2D* m_brandTextureResource = nullptr;
    UI::UiTextureId m_brandTextureId{};
    uint32_t m_brandTextureWidth = 0u;
    uint32_t m_brandTextureHeight = 0u;
    // Navigation icons use the editor's texture/UV icon assets, not line geometry.
    std::shared_ptr<NLS::Render::RHITextureView> m_projectsIconView;
    std::shared_ptr<NLS::Render::RHITextureView> m_installsIconView;
    std::shared_ptr<NLS::Render::RHITextureView> m_settingsIconView;
    std::shared_ptr<NLS::Render::RHITextureView> m_searchIconView;
    NLS::Render::Texture2D* m_projectsIconTexture = nullptr;
    NLS::Render::Texture2D* m_installsIconTexture = nullptr;
    NLS::Render::Texture2D* m_settingsIconTexture = nullptr;
    NLS::Render::Texture2D* m_searchIconTexture = nullptr;
    UI::UiTextureId m_projectsIcon{};
    UI::UiTextureId m_installsIcon{};
    UI::UiTextureId m_settingsIcon{};
    UI::UiTextureId m_searchIcon{};
    LauncherActionIconIds m_actionIconIds;
    std::vector<std::shared_ptr<NLS::Render::RHITextureView>> m_actionIconViews;
    std::vector<NLS::Render::Texture2D*> m_actionIconTextures;

    Core::ShaderManager m_shaderManager;
    std::unique_ptr<NLS::Context::Device> m_device;
    std::unique_ptr<Windowing::Window> m_window;
    std::unique_ptr<NLS::UI::UIClipboard> m_uiClipboard;
    std::unique_ptr<Render::Driver> m_driver;
    std::unique_ptr<Windowing::InputManager> m_inputManager;

    void ApplyUiCursor(UI::UICursor cursor);
    void RenderFrame(bool dispatchInput);
    void RenderNativeResizeFrame() noexcept;
    [[nodiscard]] UI::UiViewScale ResolveViewScale() const;
    void SyncWindowSizeLimits();

    UI::PanelRegistry m_registry;
    LauncherPanel* m_mainPanel = nullptr;
    std::unique_ptr<UI::PanelView> m_view;
    LauncherCanvasInput m_canvasInput;
    LauncherUiPresenter m_uiPresenter;
    uint64_t m_frameCounter = 0u;
    bool m_uiNeedsRebuild = true;
    bool m_hasRenderedUiFrame = false;
    float m_lastUiWindowWidth = 0.0f;
    float m_lastUiWindowHeight = 0.0f;
    float m_lastUiFramebufferWidth = 0.0f;
    float m_lastUiFramebufferHeight = 0.0f;
    std::chrono::steady_clock::time_point m_lastUiFrameBuild{};
    uint32_t m_lastSwapchainFramebufferWidth = 0u;
    uint32_t m_lastSwapchainFramebufferHeight = 0u;
    std::chrono::steady_clock::time_point m_lastNativeResizeFrameTime{};
    std::exception_ptr m_nativeResizeCallbackException;
    bool m_isRenderingNativeResizeFrame = false;
    // Points per native client unit. Read every frame so a monitor change is picked up without a resize.
    float m_clientPerPoint = 1.0f;
    ListenerID m_dpiChangedListener = InvalidListenerID;

    std::string m_projectPath = "";
    std::string m_projectName = "";
    std::string m_editorExecutablePath = "";
    bool m_readyToGo = false;
    Render::EGraphicsBackend m_graphicsBackend = Render::EGraphicsBackend::NONE;
    std::optional<Render::EGraphicsBackend> m_backendOverride = std::nullopt;
    std::optional<Render::RenderDocSettings> m_renderDocOverride;

    TemplateManager m_templateManager;
};
} // namespace NLS
