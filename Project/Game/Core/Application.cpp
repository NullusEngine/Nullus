#include <Time/Clock.h>

#include "Core/Application.h"
#include "Core/Modules/ModuleServices.h"
#include "Core/Modules/TaskGraphExtensionScheduler.h"
using namespace NLS;
Game::Application::Application(
	std::optional<Render::RenderDocSettings> renderDocOverride,
	std::optional<Render::EGraphicsBackend> backendOverride,
	std::optional<std::string> projectPathOverride,
	std::optional<MaterialValidationLaunchSettings> materialValidation,
    Scripting::RuntimePlaySession::ECSSetup registerECS) :
        m_context(renderDocOverride, backendOverride, projectPathOverride)
{
    NLS::Core::InstallTaskGraphExtensionScheduler();
    NLS::Core::AdvanceHostPhase(NLS::Core::LoadingPhase::PostEngine);
    m_game = std::make_unique<Game>(m_context, std::move(materialValidation), std::move(registerECS));
}

Game::Application::~Application()
{
    m_game.reset();
    NLS::Core::CloseHostModules();
    // Context drains accepted jobs before it unregisters rendering lanes.
}

void Game::Application::Run()
{
	NLS_LOG_INFO("Application::Run: starting game loop");
	Time::Clock clock;

	while (IsRunning())
	{
            m_game->PreUpdate();
            m_game->Update(clock.GetDeltaTime());
            m_game->PostUpdate();

            // Exclusive fullscreen is applied by the driver on its next swapchain pass, not at the
            // moment it is requested: Driver::SetPlatformSwapchainExclusiveFullscreen only records
            // pending state, and the DXGI/Vulkan call happens inside ApplyPendingSwapchainResize
            // (Driver.cpp:4911-4913, then :5129-5140). So this has to run every frame rather than once
            // at startup -- a one-shot call reports the request and then never drives the apply, which
            // leaves IsExclusiveFullscreenActive() false forever. That was measured: with the call placed
            // in startup, requested reported true and active stayed false.
            //
            // The Editor does the same per frame in Application::SyncPlatformSwapchainToFramebufferSize
            // (Editor/Core/Application.cpp:1076-1085). Without it here, a project that selects
            // ExclusiveFullscreen through its settings would silently stay in the borderless form.
            //
            // NotifyExclusiveFullscreenResult clears the request either way, so a refusal (a software
            // adapter, or a backend without the extension) settles into borderless instead of retrying
            // the same doomed request on every frame.
            if (m_context.window->WasExclusiveFullscreenRequested())
            {
                // The intent, not GetDisplayMode(): see the note in the Editor's copy of this
                // block. Window.cpp:537 arranges an exclusive request as FullscreenWindow first,
                // so GetDisplayMode() reports borderless by design and the driver was never told
                // to switch.
                const bool requested = m_context.window->WasExclusiveFullscreenRequested();
                const bool driverResult = m_context.driver->SetPlatformSwapchainExclusiveFullscreen(
                    requested, m_context.window->GetExclusiveFullscreenRefreshRate());
                m_context.window->NotifyExclusiveFullscreenResult(requested && driverResult);
            }

		clock.Update();
	}
	NLS_LOG_INFO("Application::Run: game loop ended");
}

bool Game::Application::IsRunning() const
{
	return !m_context.window->ShouldClose();
}
