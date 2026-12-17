#pragma once
#include "UI/Rendering/UIDrawSnapshot.h"

#include <SceneSystem/SceneManager.h>

#include "Panels/AView.h"
#include "Core/GameViewInputRouter.h"
#include <Engine/UI/UIRuntimeService.h>
#include <UI/Core/VisualPanel.h>
#include <UI/Controls/PanelTreeBuilders.h>

namespace NLS::Editor
{
	class GameView : public AView
	{
	public:
        using AView::Render;
        void BeginPlayPreview();
        void Update(float deltaSeconds) override;
        void EndPlayPreview();
        NLS::Scripting::GameInputFrame CaptureGameInput();
        bool OwnsGameInput() const { return m_input.IsFocused(); }
        void ReleaseGameInput();
        const GameViewPresentation& GetPresentation() const { return m_presentation; }
		/**
		* Constructor
		* @param p_title
		* @param p_opened
		* @param p_windowSettings
		*/
		GameView(const std::string& title, bool opened);

		/**
		* Returns the main camera used by the attached scene
		*/
		virtual Render::Camera* GetCamera();
        void EnsureRenderer() override;

		/**
		* Returns the scene used by this view
		*/
		virtual Engine::Scene* GetScene();

	protected:
        Maths::Rect ResolveViewportRect(float width, float height) const override;
        Maths::Rect ResolvePresentedImage(Maths::Rect viewportRect) override;
        /// @brief Track controls that change the viewport layout and toolbar.
        void PrepareContent() override;
        /// @brief Refresh the game image or regenerate the active overlay layers.
        /// @param root New image surface.
        /// @param viewport Local viewport bounds.
        /// @param live Current tree if available.
        /// @return Whether the current controls were reused.
        bool UpdateViewportLayers(UI::UIElement& root, Maths::Rect viewport, UI::UIElement* live) override;
        void OnFocusChanged(bool focused) override;
        void OnOpenChanged(bool opened) override;
        std::pair<uint16_t, uint16_t> ResolveRenderSize(Maths::Vector2 available) const override;
        void AppendControls(UI::UIElement& root, float width);
        void AppendGizmos(UI::UIElement& root, Maths::Rect viewport);
        void SaveViewSettings();
        void Render(uint16_t width,uint16_t height) override;
        void ConfigureFrameDescriptor(Render::FrameDescriptor& descriptor) override;
		Engine::BaseSceneRenderer::SceneDescriptor CreateSceneDescriptor() override;
		Engine::SceneManager& m_sceneManager;
        bool m_wasOpenedBeforePlay = true;
        bool m_maximized = false;
        GameViewPresentation m_presentation;
        GameViewInputRouter m_input;
        Maths::Vector2 m_pan;
        uint64_t m_lastPointerInputFrame = 0;
        bool m_renderingOutput=false, m_backgroundPass=false, m_lastCameraPass=false;
        bool m_includeSkybox=true, m_outputNeedsClear=true;
        Render::Camera m_outputCamera;
        Maths::Vector4 m_outputViewport;
        std::vector<std::unique_ptr<Engine::BaseSceneRenderer>> m_cameraRenderers;
        Engine::UIRuntimeService m_previewUI;
        std::shared_ptr<const NLS::UI::UiDrawDataSnapshot> m_previewSnapshot;
        // The shared core's demo panel and its last snapshot, kept between frames so the tree
        // survives instead of being rebuilt per frame.
        std::unique_ptr<NLS::UI::VisualPanel> m_uiCorePanel;
        std::shared_ptr<const NLS::UI::UiDrawDataSnapshot> m_uiCoreSnapshot;
        bool m_showOptions = false;
        UI::EPanelDock m_previousDock = UI::EPanelDock::Center;
        Maths::Rect m_previousRect{};
        std::optional<Render::FrameInfo> m_outputStats;
        double m_lastRenderMilliseconds=0;
        uint64_t m_outputSession=0,m_outputFrame=0;
        uint64_t m_outputSceneEpoch=0;
        uint32_t m_outputDisplay=0,m_outputWidth=0,m_outputHeight=0;
        uint32_t m_renderOutputWidth=0,m_renderOutputHeight=0;
	};
}
