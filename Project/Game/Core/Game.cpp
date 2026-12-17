#include "Core/Game.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include <Scripting/ProjectPhysicsTiming.h>
#include "ECSSceneStartup.h"
#include "RuntimeAssetManifestStartup.h"
#include "Engine/ECS/ECSAssets.h"
#include <Engine/Components/SpriteRendererComponent.h>
#include <Engine/Rendering/SpriteSceneRenderer.h>

#include <Platform/Utils/PlatformFileSystem.h>
#include <UI/Text/UIFontAtlas.h>
#include <UI/Text/UIFontTextShaper.h>


#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>

#include <Debug/Logger.h>
#include <chrono>
#include <Guid.h>

#include <Rendering/Context/DriverAccess.h>
#include <Rendering/Context/RenderingThreadSystem.h>
#include <Jobs/JobSystem.h>
#include <Jobs/BackgroundJobQueue.h>
#include <UI/Rendering/UIDrawSnapshotAdapter.h>
#include <Rendering/RHI/Core/RHIDevice.h>
#include <Rendering/RHI/Core/RHIResource.h>
#include <Rendering/RHI/Core/RHISync.h>
#include <Rendering/FrameGraph/ExternalResourceBridge.h>
#include <Rendering/Settings/EPixelDataFormat.h>
#include <Rendering/Settings/EPixelDataType.h>
#include <Rendering/Tooling/MaterialVisualEvidence.h>
#include <Scripting/ScriptEngineApi.h>
#include <Components/UICanvasComponent.h>
#include <Components/AnimatorComponent.h>
#include <Components/SkinnedMeshRenderer.h>
#include <Components/MeshFilter.h>
#include <Components/MeshRenderer.h>
#include <Core/ResourceManagement/MaterialManager.h>
#include <Rendering/Resources/Mesh.h>

#include "Assembly.h"
#include "Core/AssemblyCore.h"
#include "AssemblyMath.h"
#include "AssemblyEngine.h"
#include "AssemblyPlatform.h"
#include "AssemblyRender.h"

using namespace NLS;

Game::Game::Game(
	Context& p_context,
	std::optional<MaterialValidationLaunchSettings> materialValidation,
    Scripting::RuntimePlaySession::ECSSetup registerECS) :
	m_context(p_context),
	m_sceneRenderer(Engine::CreateSceneRenderer(
		*p_context.driver,
				materialValidation.has_value()&&!materialValidation->spriteTemplateValidation&&
                    (!materialValidation->animationValidation||materialValidation->animationForward)
			? Engine::SceneRendererKind::Forward
			: Engine::GetDefaultSceneRendererKind())),
	m_materialValidation(std::move(materialValidation)),
	// Runtime cadence: one small slice roughly every 30 frames. Decoded assets
	// stay cached while they are hot, and a session that has been dropping
	// content for a while still returns memory without a per-frame spike.
	m_resourceCacheTrim(NLS::Core::ResourceCacheTrimBudget{
		8u,
		64u * 1024u * 1024u,
		30u })
{
	if (m_materialValidation.has_value())
	{
		auto diagnostics = Render::DriverRendererAccess::GetDiagnosticsSettings(*m_context.driver);
		diagnostics.logRenderDrawPath = true;
		Render::DriverRendererAccess::SetDiagnosticsSettings(*m_context.driver, diagnostics);
	}

	// Large-scene settings come from the project file so packaged builds can
	// enable HLOD (and large-scene visibility options) without an editor.
	{
		auto largeSceneSettings = m_sceneRenderer->GetLargeSceneSettings();
		largeSceneSettings.enableHLOD =
			m_context.jsonProjectSettings.enableHLOD.value_or(
				m_context.projectSettings.GetOrDefault<bool>("enable_hlod", largeSceneSettings.enableHLOD));
		largeSceneSettings.enableLOD =
			m_context.jsonProjectSettings.enableLOD.value_or(
				m_context.projectSettings.GetOrDefault<bool>("enable_lod", largeSceneSettings.enableLOD));
		largeSceneSettings.enableHZBOcclusion =
			m_context.jsonProjectSettings.enableHZBOcclusion.value_or(
				m_context.projectSettings.GetOrDefault<bool>("enable_hzb_occlusion", largeSceneSettings.enableHZBOcclusion));
		m_sceneRenderer->SetLargeSceneSettings(largeSceneSettings);
	}

	// Resource cache trim comes from the project file too: a packaged title can
	// tune how much memory it returns without an editor. Zero/absent values keep
	// the conservative defaults already set on the scheduler.
	{
		auto budget = m_resourceCacheTrim.GetBudget();
		budget.maxCandidatesPerSlice = static_cast<size_t>(m_context.projectSettings.GetOrDefault<int>(
			"resource_cache_trim_candidates", static_cast<int>(budget.maxCandidatesPerSlice)));
		budget.maxBytesPerSlice = static_cast<size_t>(m_context.projectSettings.GetOrDefault<int>(
			"resource_cache_trim_bytes_mb", 64)) * 1024u * 1024u;
		budget.frameInterval = static_cast<uint64_t>(m_context.projectSettings.GetOrDefault<int>(
			"resource_cache_trim_frame_interval", static_cast<int>(budget.frameInterval)));
		m_resourceCacheTrim.SetBudget(budget);
	}

	Assembly::Instance().Instance().Load<AssemblyMath>().Load<AssemblyCore>().Load<AssemblyPlatform>().Load<AssemblyRender>().Load<Engine::AssemblyEngine>();

	// Same font chain as the Editor: bundled engine face plus an OS CJK fallback,
	// rasterized once at a 90pt SDF sampling size so every UI size shares it.
	{
		NLS::UI::SetUIFallbackFontFinder([]
		{
			std::vector<std::filesystem::path> faces;
			if (const auto cjk = NLS::Platform::FindSystemCjkFont(); cjk.has_value())
				faces.push_back(*cjk);
			return faces;
		});
		(void)NLS::UI::EnsureSharedUIFallbackFont();
		NLS::UI::GetSharedUIFontAtlas().SetSdfSamplingPixelSize(90u);
		NLS::UI::GetSharedUIFontAtlas().SetSdfEnabled(true);
		const auto engineFont =
			std::filesystem::path(m_context.engineAssetsPath) / "Fonts" / "Ruda-Bold.ttf";
		if (!NLS::UI::GetSharedUIFontAtlas().LoadFontFromFile(engineFont))
			NLS::UI::SetSharedUIFontAtlasFontPath(engineFont);
		// Same Phase 6 decision as the Editor: prewarm the ASCII chrome set at the
		// 90pt sampling size so the first frames do not upload per window.
		const auto prewarmStarted = std::chrono::steady_clock::now();
		const auto prewarmed = NLS::UI::PrewarmSharedUIFontAtlas(
			" !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ"
			"[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~",
			90u);
		const auto prewarmMs = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - prewarmStarted).count();
		const auto& startupAtlas = NLS::UI::GetSharedUIFontAtlas();
		NLS_LOG_INFO("[Startup] Font atlas prewarm: glyphs=" + std::to_string(prewarmed) +
			" pages=" + std::to_string(startupAtlas.GetPages().size()) +
			" contentGeneration=" + std::to_string(startupAtlas.GetContentGeneration()) +
			" sdf=" + std::to_string(startupAtlas.IsSdfEnabled() ? 1 : 0) +
			" samplingSize=" + std::to_string(startupAtlas.GetSdfSamplingPixelSize()) +
			" ms=" + std::to_string(prewarmMs));
	}

	const auto startScene = m_context.projectSettings.Get<std::string>("start_scene");
	const auto startScenePath = m_context.projectAssetsPath + startScene;
    const bool ecsStart = IsECSStartScene(startScene);
    if (m_context.packagedContent)
    {
        if (!m_context.runtimeAssetDatabase)
            throw std::runtime_error("Packaged startup requires a runtime manifest.");
        const auto& database = *m_context.runtimeAssetDatabase;
        const auto reference = ResolvePlayerStartScene(database, m_context.projectSettings, ecsStart ? Core::ArtifactType::ECSScene : Core::ArtifactType::Scene);
        if (ecsStart)
        {
            auto loader = database.PlayerFiles() ? Engine::ECSAssetLoader(database) : Engine::ECSAssetLoader(m_context.assetLoadService);
            ConfigureECSStartScene(m_runtimePlaySession, std::move(loader), reference, std::move(registerECS));
            m_context.sceneManager.LoadEmptyLightedScene();
        }
        else
        {
            const bool loaded = database.PlayerFiles() ? m_context.sceneManager.LoadSceneAsset(database, reference) :
                                                         m_context.assetLoadService && m_context.sceneManager.LoadSceneAsset(*m_context.assetLoadService, reference);
            if (!loaded)
                throw std::runtime_error("Cannot load packaged scene " + startScene);
        }
    }
    else if (ecsStart)
    {
        auto relative = std::filesystem::path(startScene).generic_string();
        if (relative.starts_with("Assets/"))
            relative.erase(0, 7);
        const auto reference = ResolveECSStartSceneAsset(
            m_context.projectSettings.GetOrDefault<std::string>("start_scene_asset", ""),
            m_context.projectSettings.GetOrDefault<std::string>("start_scene_subasset", ""),
            std::filesystem::path(m_context.projectAssetsPath) / relative);
        ConfigureECSStartScene(m_runtimePlaySession, Engine::ECSAssetLoader(m_context.assetLoadService), reference, std::move(registerECS));
        m_context.sceneManager.LoadEmptyLightedScene();
    }
    else if (const auto asset = m_context.projectSettings.GetOrDefault<std::string>("start_scene_asset", ""); !asset.empty())
    {
        if (!m_context.runtimeAssetDatabase || !m_context.assetLoadService)
            throw std::runtime_error("A configured scene identity needs a runtime publication.");
        const auto reference = ResolvePlayerStartScene(*m_context.runtimeAssetDatabase, m_context.projectSettings, Core::ArtifactType::Scene);
        if (!m_context.sceneManager.LoadSceneAsset(*m_context.assetLoadService, reference))
            throw std::runtime_error("Cannot load development scene " + startScene);
    }
        else if (!startScene.empty() && NLS::Core::FilesystemQuery::Exists(startScenePath).value)
	{
            if (!m_context.assetLoadService)
                throw std::runtime_error("Start scene source exists, but no runtime asset manifest is available.");
            if (!m_context.sceneManager.LoadSceneAssetBySourcePath(*m_context.assetLoadService, startScene))
                throw std::runtime_error("Start scene artifact could not be resolved from the runtime manifest: " + startScene);
	}
	else
	{
		if (!startScene.empty())
			NLS_LOG_WARNING("Start scene not found, loading default validation scene: " + startScenePath);
		m_context.sceneManager.LoadEmptyLightedScene();
	}

	if (auto* scene = m_context.sceneManager.GetCurrentScene())
	{
        std::string timingError;
        if(!Scripting::ConfigureProjectPhysicsTiming(m_runtimePlaySession,m_context.projectSettings,timingError))throw std::runtime_error(timingError);
        m_runtimePlaySession.ConfigureInput(m_context.inputManager->GetInputSystem(), &m_context.inputManager->GetPlatformBackend());
        const auto begun = m_runtimePlaySession.Begin(m_context.scriptRuntime, m_context.sceneManager, 1, m_context.audioDevice);
        if (!begun.Succeeded()) throw std::runtime_error(begun.message);
        if (ecsStart) NLS_LOG_INFO("ECS start scene loaded: " + startScene + " entities=" +
            std::to_string(m_runtimePlaySession.GetECS()->GetWorld().GetEntityCount()));
		const auto playOutput=m_context.window->GetFramebufferSize();
        m_runtimePlaySession.ConfigureUI(uint32_t(std::max(1.f,playOutput.x)),uint32_t(std::max(1.f,playOutput.y)),m_context.window->GetDpiScale());
		scene->Play();
            if(m_materialValidation&&m_materialValidation->animationValidation)
            {
                for(auto* animator:scene->GetFastAccessComponents().animators)
                {animator->Pause();animator->Seek(m_materialValidation->animationTime);}
                scene->UpdateAnimations(0);
            }
	}
}

Game::Game::~Game()
{
    const auto ended=m_runtimePlaySession.End();
    if (!ended.Succeeded()) NLS_LOG_ERROR("Failed to end the game script session: "+ended.message);
	m_context.sceneManager.UnloadCurrentScene();
	// The scene release dropped its owners; reclaim the cache the scene left
	// behind so a restart or scene switch does not inherit the old residency.
	(void)m_resourceCacheTrim.Tick(m_context.resourceLifetimeRegistry, m_frameIndex + 1u);
}

void Game::Game::PreUpdate()
{
	(void)Render::RenderingThreadSystem::PumpGameThreadTasks(64u);
	// Async artifact loads hand their resource uploads back to the game thread;
	// without this drain the JobSystem path records a failure instead of
	// completing, so the pump has to share the frame budget above.
	(void)NLS::Base::DrainMainThreadContinuations(64u);
		// Materials requested by skinned scene components must finish even before
		// the first visible drawable exists. Finalization runs on the game thread.
		m_context.materialManager.PumpAsyncLoads(4u);
	m_context.device->PollEvents();
}

	namespace
	{
		std::string BuildDefaultSummaryPath(const std::string& outputPath)
		{
			std::filesystem::path summaryPath(outputPath);
			summaryPath.replace_extension(".txt");
			return summaryPath.string();
		}

		void RenderCurrentScene(
		Engine::BaseSceneRenderer& p_renderer,
			const Game::Context& p_context,
			const Render::PostSubmitTextureReadbackRequest* readback = nullptr
	)
	{
		if (auto currentScene = p_context.sceneManager.GetCurrentScene())
		{
			if (auto camera = currentScene->FindMainCamera())
			{
				auto windowSize = p_context.window->GetFramebufferSize();

				p_renderer.AddDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>({
					*currentScene,
					std::nullopt,
					nullptr
				});

				NLS::Render::FrameDescriptor frameDescriptor;
				frameDescriptor.renderWidth = windowSize.x;
				frameDescriptor.renderHeight = windowSize.y;
				frameDescriptor.camera = camera->GetRenderCamera();
                frameDescriptor.gameTime=Scripting::ScriptEngineApi::GetFrameContext().time;
                frameDescriptor.playSessionId=Scripting::ScriptEngineApi::GetPlaySessionId();
                frameDescriptor.simulationFrame=Scripting::ScriptEngineApi::GetFrameContext().frameIndex;

				p_renderer.BeginFrame(frameDescriptor);
				p_renderer.DrawFrame();
					if (readback != nullptr)
						p_renderer.SetNextFramePostSubmitTextureReadback(*readback);
				p_renderer.EndFrame();
			}
			else
			{
				NLS_LOG_ERROR("RenderCurrentScene: no camera found");
			}
		}
		else
		{
			NLS_LOG_ERROR("RenderCurrentScene: no current scene");
		}
	}

		void RenderCurrentSceneToFramebuffer(
		Engine::BaseSceneRenderer& p_renderer,
		const Game::Context& p_context,
			Render::Framebuffer& outputFramebuffer,
			Render::PostSubmitTextureReadbackRequest readback)
	{
		if (auto currentScene = p_context.sceneManager.GetCurrentScene())
		{
			if (auto camera = currentScene->FindMainCamera())
			{
					auto windowSize = p_context.window->GetFramebufferSize();
				outputFramebuffer.Resize(
					static_cast<uint16_t>(windowSize.x),
					static_cast<uint16_t>(windowSize.y));

				p_renderer.AddDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>({
					*currentScene,
					std::nullopt,
					nullptr
				});

				NLS::Render::FrameDescriptor frameDescriptor;
				frameDescriptor.renderWidth = static_cast<uint16_t>(windowSize.x);
				frameDescriptor.renderHeight = static_cast<uint16_t>(windowSize.y);
				frameDescriptor.camera = camera->GetRenderCamera();
                    frameDescriptor.gameTime=Scripting::ScriptEngineApi::GetFrameContext().time;
                    frameDescriptor.playSessionId=Scripting::ScriptEngineApi::GetPlaySessionId();
                    frameDescriptor.simulationFrame=Scripting::ScriptEngineApi::GetFrameContext().frameIndex;
				NLS::Render::SetExternalSceneOutputFramebuffer(frameDescriptor, &outputFramebuffer);

				p_renderer.BeginFrame(frameDescriptor);
				p_renderer.DrawFrame();
					readback.texture = outputFramebuffer.GetExplicitTextureHandle();
					p_renderer.SetNextFramePostSubmitTextureReadback(std::move(readback));
				p_renderer.EndFrame();
			}
		}

	}

	void WriteMaterialValidationFailureSummary(
		const std::string& summaryPath,
		const std::string& message)
	{
		if (summaryPath.empty())
			return;

		std::error_code error;
		const std::filesystem::path path(summaryPath);
		if (!path.parent_path().empty())
			(void)NLS::Core::GetFileSystem().CreatePath(path.parent_path().string(), nullptr);

		std::ofstream output(path, std::ios::binary | std::ios::trunc);
		if (output)
		{
			output << "Material Visual Evidence: FAIL\n";
			output << "Diagnostic: " << message << "\n";
		}
	}
}

void Game::Game::Update(float p_deltaTime)
{
    const float unscaledDelta = std::max(0.0f, p_deltaTime);
    m_frameIndex = m_runtimePlaySession.GetFrame().frameIndex + 1;
    auto gameInput=NLS::Scripting::GameInputFrame::Capture(*m_context.inputManager);
    gameInput.sessionId=m_runtimePlaySession.GetSessionId();
    const auto inputSize=m_context.window->GetSize();
    const auto outputSize=m_context.window->GetFramebufferSize();
    gameInput.width=static_cast<uint32_t>(std::max(0.0f,outputSize.x));
    gameInput.height=static_cast<uint32_t>(std::max(0.0f,outputSize.y));
    gameInput.position={gameInput.position.x*outputSize.x/std::max(1.f,inputSize.x),gameInput.position.y*outputSize.y/std::max(1.f,inputSize.y)};
    gameInput.focused=m_context.window->IsFocused();
    gameInput.pointerAvailable=gameInput.focused;
    m_runtimePlaySession.NotifyFocus(gameInput.focused);
    NLS::Scripting::ScriptEngineApi::SetGameInputFrame(std::move(gameInput));
	if (m_context.inputManager->IsKeyPressed(Windowing::EKey::KEY_F11))
	{
		if (m_context.inputManager->GetKeyState(Windowing::EKey::KEY_LEFT_CONTROL) == Windowing::EKeyState::KEY_DOWN)
			Render::DriverUIAccess::OpenLatestRenderDocCapture(*m_context.driver);
		else if (Render::DriverUIAccess::IsRenderDocAvailable(*m_context.driver))
			Render::DriverUIAccess::QueueRenderDocCapture(*m_context.driver, "Game");
	}

	// Alt+Enter toggles fullscreen, the Windows convention (and what a player reaches for without
	// being told). F11 is not used for it: Ctrl+F11 already opens the latest RenderDoc capture above,
	// and rebinding F11 would break that.
	//
	// Goes through SetDisplayMode rather than SetFullscreen so it takes the mode ladder: the request
	// gets the resolution the display actually supports, and the borderless result is letterboxed
	// instead of stretched.
	const auto altDown = m_context.inputManager->GetKeyState(Windowing::EKey::KEY_LEFT_ALT) == Windowing::EKeyState::KEY_DOWN
		|| m_context.inputManager->GetKeyState(Windowing::EKey::KEY_RIGHT_ALT) == Windowing::EKeyState::KEY_DOWN;
	if (altDown && m_context.inputManager->IsKeyPressed(Windowing::EKey::KEY_ENTER))
	{
		const bool leavingFullscreen = m_context.window->GetDisplayMode() != Windowing::FullscreenMode::Windowed;
		if (leavingFullscreen)
		{
			// One call: SetDisplayMode(Windowed) restores the geometry that entering fullscreen saved,
			// and deliberately ignores the sizes passed here. They are only an API formality -- a
			// fullscreen caller's only readable size is the monitor's, so it could not supply the
			// right answer even if it wanted to.
			const auto current = m_context.window->GetSize();
			m_context.window->SetDisplayMode(
				static_cast<uint32_t>(std::max(1.0f, current.x)),
				static_cast<uint32_t>(std::max(1.0f, current.y)),
				Windowing::FullscreenMode::Windowed);
		}
		else
		{
			// Cover the monitor without changing its display mode: no driver involvement, instant
			// alt-tab, and the content is letterboxed to the display's shape.
			m_context.window->SetDisplayMode(static_cast<uint32_t>(std::max(1.0f, outputSize.x)),
				static_cast<uint32_t>(std::max(1.0f, outputSize.y)),
				Windowing::FullscreenMode::FullscreenWindow);
		}
	}

	if (auto currentScene = m_context.sceneManager.GetCurrentScene())
	{
		NLS::Scripting::ScriptEngineApi::SetScene(currentScene);
        m_runtimePlaySession.ConfigureUI(static_cast<uint32_t>(std::max(1.0f,outputSize.x)),static_cast<uint32_t>(std::max(1.0f,outputSize.y)),m_context.window->GetDpiScale());
        m_runtimePlaySession.Tick(unscaledDelta);
			if(m_materialValidation.has_value()&&(m_frameIndex==1||m_presentedFrames+1==m_materialValidation->captureAfterFrames))
			{
				for(auto* object:currentScene->GetGameObjects())
				{
					if(auto* animator=object->GetComponent<Engine::AnimatorComponent>())
						NLS_LOG_INFO("[AnimationValidation] Animator "+object->GetName()+" pose="+std::to_string(bool(animator->CaptureFrame()))+" error="+animator->LastError());
					if(auto* skinned=object->GetComponent<Engine::SkinnedMeshRenderer>())
					{
						auto* filter=object->GetComponent<Engine::MeshFilter>();
						NLS_LOG_INFO("[AnimationValidation] Skin "+object->GetName()+" mesh="+std::to_string(filter&&filter->ResolveMesh())+" error="+skinned->LastError());
						if(auto* renderer=object->GetComponent<Engine::MeshRenderer>())
							for(const auto& path:renderer->GetMaterialPaths())
								NLS_LOG_INFO("[AnimationValidation] Material path="+path+" resolved="+std::to_string(bool(renderer->ResolveMaterialAtIndex(0)))+" state="+std::to_string(int(m_context.materialManager.TryProbeAsyncArtifactLoad(path))));
						if(auto* geometry=filter?filter->ResolveMesh():nullptr)
							NLS_LOG_INFO("[AnimationValidation] Bounds center="+std::to_string(geometry->GetBounds().center.x)+","+std::to_string(geometry->GetBounds().center.y)+","+std::to_string(geometry->GetBounds().center.z));
					}
				}
			}
        #if defined(NLS_ENABLE_GAME_UI)
        // Build the shared core's frame and publish it in place of the scene UI when asked.
        //
        // The upload above is what registers the atlas texture, so the glyph quads the core's text
        // shaper emits have something to sample; the two calls are therefore ordered, not independent.
        if (std::getenv("NLS_GAME_UICORE_OVERLAY") != nullptr)
        {
            const auto windowSize = m_context.window->GetSize();
            if (!m_uiCorePanel)
                m_uiCorePanel = std::make_unique<NLS::UI::VisualPanel>();

            NLS::UI::PanelSettings panelSettings;
            panelSettings.width = windowSize.x;
            panelSettings.height = windowSize.y;
            // The real scale, not a literal 1: the panel is rebuilt every frame, so a hardcoded
            // value here would override the DPI the rest of the UI is laid out at and undo the
            // correction made at the play-session level.
            panelSettings.dpiScale = m_context.window->GetDpiScale();
            panelSettings.frameId = m_presentedFrames;
            m_uiCorePanel->SetSettings(panelSettings);

            if (m_uiCorePanel->GetRoot() == nullptr)
            {
                NLS::UI::DemoTreeSizes sizes;
                sizes.surfaceWidth = windowSize.x;
                sizes.surfaceHeight = windowSize.y;
                m_uiCorePanel->SetRoot(NLS::UI::BuildSharedDemoTree(sizes));
            }

            NLS::UI::UIDrawSnapshot coreSnapshot;
            if (m_uiCorePanel->BuildFrame(coreSnapshot))
            {
                // The overlay uploads each atlas page from the render thread, so
                // the snapshot only needs the page-0 white texel for untextured
                // quads; no stacked upload has to complete first.
                NLS::UI::UIDrawSnapshotUvOptions uvOptions;
                uvOptions.whitePixelUv = NLS::UI::GetSharedUIFontAtlas().GetWhitePixelUv();
                uvOptions.untexturedTextureId = NLS::UI::MakeUiFontAtlasTextureId(0u);
                uvOptions.untexturedTextureGeneration = 1u;
                Render::DriverUIAccess::PublishUiDrawDataSnapshot(
                    *m_context.driver,
                    NLS::UI::AdaptUIDrawSnapshot(coreSnapshot, uvOptions));
            }
        }
        else
        {
            m_uiSnapshot=m_runtimePlaySession.GetUI().GetLatestSnapshot();
            Render::DriverUIAccess::PublishUiDrawDataSnapshot(*m_context.driver,NLS::UI::AdaptUIDrawSnapshot(m_uiSnapshot));
        }
        #else
        m_uiSnapshot.reset();
        #endif
		if (m_materialValidation.has_value() &&
			!m_materialValidationCaptured &&
			m_presentedFrames + 1u >= std::max(1u, m_materialValidation->captureAfterFrames))
		{
				const auto windowSize = m_context.window->GetSize();
				m_materialValidationReadbackWidth = static_cast<uint32_t>(windowSize.x);
				m_materialValidationReadbackHeight = static_cast<uint32_t>(windowSize.y);
				m_materialValidationReadbackPixels = std::make_shared<std::vector<uint8_t>>(
					static_cast<size_t>(m_materialValidationReadbackWidth) * m_materialValidationReadbackHeight * 4u, 0u);
				m_materialValidationReadbackState = std::make_shared<Render::PostSubmitTextureReadbackState>();
				Render::PostSubmitTextureReadbackRequest readback;
				readback.width = m_materialValidationReadbackWidth;
				readback.height = m_materialValidationReadbackHeight;
				readback.destination = m_materialValidationReadbackPixels->data();
				readback.destinationKeepAlive = m_materialValidationReadbackPixels;
				readback.state = m_materialValidationReadbackState;
				if (m_materialValidation->captureSwapchain)
				{
					readback.source = Render::TextureReadbackSource::FrameSwapchain;
					RenderCurrentScene(*m_sceneRenderer, m_context, &readback);
				}
				else
				{
					if (m_materialValidationFramebuffer == nullptr)
						m_materialValidationFramebuffer = std::make_unique<Render::Framebuffer>();
					RenderCurrentSceneToFramebuffer(*m_sceneRenderer, m_context,
						*m_materialValidationFramebuffer, std::move(readback));
				}
		}
		else
		{
			RenderCurrentScene(*m_sceneRenderer, m_context);
		}
		}
	#if defined(NLS_ENABLE_GAME_UI)
		else
		{
			m_uiSnapshot.reset();
			Render::DriverUIAccess::PublishUiDrawDataSnapshot(
				*m_context.driver,
				nullptr);
		}
	#endif

		NLS::Scripting::ScriptEngineApi::FlushDeferredDestructions();
	if (auto currentScene = m_context.sceneManager.GetCurrentScene())
		currentScene->CollectGarbages();
	m_context.sceneManager.Update();

	// Runtime cache trim: same registry lease rules as the editor, sliced so a
	// busy frame never pays for a whole sweep. The scheduler throttles itself and
	// only touches resources with zero active leases.
	(void)m_resourceCacheTrim.Tick(m_context.resourceLifetimeRegistry, m_frameIndex);

#ifdef _DEBUG
	if (m_context.inputManager->IsKeyPressed(Windowing::EKey::KEY_R))
		NLS::Render::ShaderLoader::Recompile(
			*m_context.shaderManager[":Shaders/Standard.hlsl"],
			"Data/Engine/Shaders/Standard.hlsl",
			m_context.projectAssetsPath);
#endif
}

void Game::Game::PostUpdate()
{
	Render::DriverUIAccess::PresentSwapchain(*m_context.driver);
	++m_presentedFrames;

	if (m_materialValidation.has_value() &&
		!m_materialValidationCaptured &&
		m_presentedFrames >= std::max(1u, m_materialValidation->captureAfterFrames))
	{
		m_materialValidationCaptured = true;
		Render::DriverRendererAccess::DrainThreadedRendering(*m_context.driver);

		const std::string outputPath = m_materialValidation->outputPath;
		const std::string summaryPath = m_materialValidation->summaryPath.empty()
			? BuildDefaultSummaryPath(outputPath)
			: m_materialValidation->summaryPath;

			Render::RHIReadbackResult readback {
				Render::RHIReadbackStatusCode::BackendFailure,
				"material validation readback was not carried into a rendered frame"
			};
			if (m_materialValidationReadbackState != nullptr)
		{
				std::lock_guard lock(m_materialValidationReadbackState->mutex);
				if (m_materialValidationReadbackState->beginAttempted)
				{
					readback.code = m_materialValidationReadbackState->resultCode;
					readback.message = m_materialValidationReadbackState->resultMessage;
					readback.completion = m_materialValidationReadbackState->completion;
				}
		}
			if (readback.Succeeded() && readback.completion != nullptr)
			{
				const auto completion = readback.completion->Wait(300'000'000'000ull);
				if (!completion.Succeeded())
				{
					readback.code = Render::RHIReadbackStatusCode::BackendFailure;
					readback.message = completion.message.empty()
						? "material validation GPU readback did not complete" : completion.message;
				}
			}

		if (!readback.Succeeded())
		{
			const std::string message = "material validation readback failed: " + readback.message;
			NLS_LOG_ERROR(message);
			WriteMaterialValidationFailureSummary(summaryPath, message);
			m_context.window->SetShouldClose(true);
			m_context.inputManager->ClearEvents();
			return;
		}

			const uint32_t width = m_materialValidationReadbackWidth;
			const uint32_t height = m_materialValidationReadbackHeight;
			const uint32_t channels = 4u;
			const auto& pixels = *m_materialValidationReadbackPixels;
            if (m_materialValidation->spriteTemplateValidation)
            {
                const auto stats = m_sceneRenderer->GetSpriteStatistics();
                if (!stats.submitted)
                {
                    size_t found = 0;
                    if (auto* scene = m_context.sceneManager.GetCurrentScene())
                        for (auto* object : scene->GetGameObjects())
                            if (auto* sprite = object->GetComponent<Engine::SpriteRendererComponent>())
                            {
                                ++found;
                                std::string error;
                                if (!Engine::CaptureSpriteRenderProxy(*sprite, error))
                                    NLS_LOG_ERROR("[SpriteValidation] " + object->GetName() + ": " + error);
                            }
                    NLS_LOG_INFO("[SpriteValidation] SpriteRenderer components=" + std::to_string(found));
                }
                const auto resources = m_context.resourceLifetimeRegistry.CreateDiagnosticSnapshot();
                NLS_LOG_INFO("[SpriteValidation] submitted=" + std::to_string(stats.submitted) +
                    " visible=" + std::to_string(stats.visible) + " culled=" + std::to_string(stats.culled) +
                    " batches=" + std::to_string(stats.batches) + " drawCalls=" + std::to_string(stats.drawCalls) +
                    " cpuExpanded=" + std::to_string(stats.cpuExpanded) + " prepared=" + std::to_string(stats.prepared) +
                    " activeLeases=" + std::to_string(resources.activeLeaseCount));
            }
            const std::vector<Render::MaterialVisualProbe> animationProbes={
                {"Cooked animation silhouette",{.25f,.1f,.75f,.9f},Render::MaterialVisualChannel::Blue}};
            const std::vector<Render::MaterialVisualProbe> spriteProbes={
                {"TwoD template Sprite",{.4f,.3f,.6f,.7f},Render::MaterialVisualChannel::Blue}};
			const auto evidence = Render::AnalyzeMaterialVisualEvidence(
			pixels.data(),
			width,
			height,
			channels,
			width * channels,
					m_materialValidation->spriteTemplateValidation?spriteProbes:
                    m_materialValidation->animationValidation?animationProbes:Render::BuildDefaultImportedMaterialVisualProbes());

		std::string writeError;
		if (!outputPath.empty() && !Render::WriteMaterialVisualEvidencePng(
			outputPath,
			pixels.data(),
			width,
			height,
			channels,
			width * channels,
			&writeError))
		{
			NLS_LOG_ERROR("material validation PNG write failed: " + writeError);
		}

		if (!summaryPath.empty() && !Render::WriteMaterialVisualEvidenceReport(
			summaryPath,
			evidence,
			&writeError))
		{
			NLS_LOG_ERROR("material validation summary write failed: " + writeError);
		}

		NLS_LOG_INFO(Render::BuildMaterialVisualEvidenceReport(evidence));
		m_context.window->SetShouldClose(true);
	}

	m_context.inputManager->ClearEvents();
}
