#pragma once

#include <memory>

#include <UI/Core/VisualPanel.h>
#include <UI/Dev/SharedDemoTree.h>
#include <Scripting/RuntimePlaySession.h>
#include <vector>

#include <Engine/Rendering/BaseSceneRenderer.h>
#include <Components/CameraComponent.h>
#include <Engine/Rendering/SceneRendererFactory.h>
#include <Rendering/Buffers/Framebuffer.h>
#include <Rendering/ResourceManagement/ResourceCacheBudget.h>
#include <Engine/UI/UIRuntimeService.h>
#include <UI/Rendering/UIDrawSnapshot.h>


#include "Core/Context.h"
#include "LaunchArgs.h"

namespace NLS::Game
{
	/**
	* Handle the game logic
	*/
	class Game
	{
	public:
		/**
		* Create the game
		* @param p_context
		*/
		Game(
			Context& p_context,
				std::optional<MaterialValidationLaunchSettings> materialValidation = std::nullopt,
                Scripting::RuntimePlaySession::ECSSetup registerECS = {});

		/**
		* Destroy the game
		*/
		~Game();

		/**
		* Pre-update of the game logic
		*/
		void PreUpdate();

		/**
		* Update the game logic
		* @param p_deltaTime
		*/
		void Update(float p_deltaTime);

		/**
		* Post-update of the game logic
		*/
		void PostUpdate();

		[[nodiscard]] std::shared_ptr<const NLS::UI::UIDrawSnapshot> GetLatestUISnapshot() const
		{
			return m_uiSnapshot;
		}

	private:
		Context& m_context;

        NLS::Scripting::RuntimePlaySession m_runtimePlaySession;

		std::unique_ptr<Engine::BaseSceneRenderer> m_sceneRenderer;
		std::unique_ptr<Render::Framebuffer> m_materialValidationFramebuffer;
		std::shared_ptr<Render::PostSubmitTextureReadbackState> m_materialValidationReadbackState;
		std::shared_ptr<std::vector<uint8_t>> m_materialValidationReadbackPixels;
		uint32_t m_materialValidationReadbackWidth = 0u;
		uint32_t m_materialValidationReadbackHeight = 0u;
		std::optional<MaterialValidationLaunchSettings> m_materialValidation;
		uint32_t m_presentedFrames = 0u;
		bool m_materialValidationCaptured = false;
		float m_fixedAccumulator = 0.0f;
		double m_time = 0.0;
		double m_unscaledTime = 0.0;
		uint64_t m_frameIndex = 0;
		uint64_t m_fixedFrameIndex = 0;
		Engine::UIRuntimeService m_uiRuntimeService;
		std::shared_ptr<const NLS::UI::UIDrawSnapshot> m_uiSnapshot;
		// Keeps the engine font atlas resident as a UI texture so retained text
		// has pixels to sample.


		// The shared core's panel, driven from the runtime host.
		//
		// The editor already builds its frame from the same core; holding a panel here is what makes
		// the runtime case real rather than hypothetical, and it reuses the identical tree builder,
		// layout pass and controls.
		std::unique_ptr<NLS::UI::VisualPanel> m_uiCorePanel;
		/**
		 * Runtime cache trim.
		 *
		 * The editor already trims through EditorActions; a standalone game had
		 * no policy at all, so a long play session kept every decoded mesh,
		 * material and texture resident forever. This scheduler applies the same
		 * registry lease rules with a bounded per-frame slice.
		 */
		NLS::Core::ResourceCacheTrimScheduler m_resourceCacheTrim;
	};
}
