#pragma once


#include <deque>
#include <memory>
#include <optional>

#include <UI/Panels/Panel.h>
#include <UI/Rendering/UiDrawDataSnapshot.h>
#include <Rendering/Buffers/Framebuffer.h>
#include <Rendering/Data/FrameInfo.h>
#include <Rendering/Entities/Camera.h>
#include <Rendering/BaseSceneRenderer.h>

#if defined(__APPLE__)
namespace NLS::Render
{
    class RHITexture;
}

namespace NLS::Editor
{
    class MetalViewportRenderer;
}
#endif

namespace NLS::Editor
{
    struct ViewOverlayCameraMatrices;
}

namespace NLS::Editor
{
    enum class StaticFrameCacheDecisionReason
    {
        None,
        Hit,
        Disabled,
        Invalid,
        MissingImage,
        MissingTextureView,
        MissingKey,
        KeyChanged,
        Resized,
        ImmediateReadback,
        ForcedRender
    };

    struct ViewOverlayCameraMatrices
    {
        uint64_t frameId = 0u;
        Maths::Matrix4 view = Maths::Matrix4::Identity;
        Maths::Matrix4 projection = Maths::Matrix4::Identity;
    };

	/**
	* Base class for any view
	*/
	class AView : public UI::Panel
	{
	public:

        explicit AView(UI::PanelSpec spec);
        ~AView() override;

		/**
		* Update the view
		* @param p_deltaTime
		*/
		virtual void Update(float p_deltaTime);

		/**
		* Custom implementation of the draw method
		*/
		std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
        bool HasCurrentKeyboardFocus() const { return IsOpened() && IsFocused(); }

        // Explicit render-target texture backing this view's framebuffer, or
        // null before the first resized frame. Used by screenshot capture,
        // which reads the view image back through the render-ordered readback
        // path (the swapchain itself is only reachable on the render thread).
        [[nodiscard]] std::shared_ptr<Render::RHITexture> GetViewTexture() const
        {
            return m_fbo.GetExplicitTextureHandle();
        }

		/**
		* Prepare the renderer for rendering
		*/
		virtual void InitFrame();
        virtual void EnsureRenderer();

		/**
		* Render the view
		*/
		void Render();

		/**
		* Draw the frame (m_renderer->Draw() if not overriden)
		* @note You don't need to begin/end frame inside of this method, as this is called after begin, and after end
		*/
		virtual void DrawFrame();

		/**
		* Hook called after the renderer frame has been fully submitted.
		*/
		virtual void AfterRenderFrame();

		/**
		* Returns the camera used by this view
		*/
		virtual NLS::Render::Camera* GetCamera() = 0;

		/**
		* Returns the scene used by this view
		*/
		virtual Engine::Scene* GetScene() = 0;

		/**
		* Returns the size of the panel ignoring its titlebar height
		*/
		std::pair<uint16_t, uint16_t> GetSafeSize() const;

		/**
		* Returns the renderer used by this view
		*/
        const Engine::BaseSceneRenderer& GetRenderer() const;

		/**
		* Returns the frame info snapshot published after this view's latest successful render.
		*/
		const std::optional<Render::FrameInfo>& GetLastRenderedFrameInfoSnapshot() const;
		bool WasLastRenderFramePublished() const;

		/**
		* Returns true if the given mouse position is inside the rendered view content.
		*/
		bool IsMouseWithinView(const Maths::Vector2& mousePosition) const;

        /**
         * Returns true when this viewport owns mouse input at the given screen position.
         */
        bool IsMouseHoveringView(const Maths::Vector2& mousePosition) const;

		/**
		* Returns true when the previous UI frame drew viewport image bounds that can be used for input.
		*/
		bool HasViewportImageInputBounds() const;

		/**
		* Returns true when the current UI frame has drawn this view's viewport image.
		*/
		bool WasViewportImageDrawnThisFrame() const;

		/**
		* Convert a window-space mouse position to view-local render coordinates.
		*/
            std::optional<Maths::Vector2> GetLocalViewPosition(const Maths::Vector2& mousePosition) const;
            void RequestSkipNextRenderFrame();

            // View geometry of the last drawn viewport image, in screen space.
            // Overlay presenters need it to place content into the view.
            bool HasViewportImageBounds() const;
            Maths::Vector2 GetViewportImageMin() const;
            Maths::Vector2 GetViewportImageMax() const;

	protected:
        /**
         * @brief Render the current frame and synchronize the visible image and overlays.
         * @param root Live viewport tree.
         * @param width Available width in points.
         * @param height Available height in points.
         */
        void UpdateContent(UI::UIElement& root, float width, float height) override;

        virtual Maths::Rect ResolveViewportRect(float width, float height) const;
        /**
         * @brief Renders the view and builds the image layer before any panel overlays.
         * @param width Panel width in points.
         * @param height Panel height in points.
         * @param viewport Receives the panel-local viewport.
         * @return Surface containing the current frame's image or fallback label.
         */
        [[nodiscard]] std::unique_ptr<UI::UIElement> BuildViewportSurface(float width, float height, Maths::Rect& viewport);
        // The rect the rendered image and camera view occupy. Displacement insets it while the
        // overlay viewport keeps the full rect.
        virtual Maths::Rect ResolveContentRect(Maths::Rect viewportRect);
        virtual Maths::Rect ResolvePresentedImage(Maths::Rect viewportRect);
        virtual void BeforeRenderViewport();
        /**
         * @brief Update dynamic layers when possible or populate the next surface.
         * @param next Surface with the rendered image.
         * @param viewport Local viewport bounds.
         * @param live Existing surface, or null on construction.
         * @return True if the existing tree can present this frame.
         */
        virtual bool UpdateViewportLayers(UI::UIElement& next, Maths::Rect viewport, UI::UIElement* live);
        void OnOpenChanged(bool opened) override;
        virtual Engine::BaseSceneRenderer::SceneDescriptor CreateSceneDescriptor();
        virtual bool ShouldUseStaticFrameCache() const;
        virtual uint64_t BuildStaticFrameCacheKey(
            const Render::Camera& camera,
            const Engine::Scene& scene,
            uint16_t width,
            uint16_t height) const;
        virtual void TraceStaticFrameCacheKeyChanged(
            uint64_t previousKey,
            uint64_t currentKey) const;
        virtual void CommitStaticFrameCacheKey(uint64_t staticFrameCacheKey);
        virtual bool ShouldForceStaticFrameRender() const;
        virtual bool ShouldDeferRenderFrame() const;
		virtual bool RequiresRetiredFrameConsumption() const;
		void SetRequiresRetiredFrameConsumption(bool requiresRetiredFrameConsumption);
        virtual bool RequiresImmediateRetiredFrameReadback() const;
        void SetRequiresImmediateRetiredFrameReadback(bool requiresImmediateRetiredFrameReadback);
        virtual bool IsSceneRendererAvailable() const;
        virtual bool RequiresSynchronizedRetiredFramePresentation() const;
		void SyncViewToCurrentContentRegion(Maths::Vector2 available);
        virtual std::pair<uint16_t, uint16_t> ResolveRenderSize(Maths::Vector2 available) const;
			virtual void Render(uint16_t p_width, uint16_t p_height);
        virtual void ConfigureFrameDescriptor(Render::FrameDescriptor& descriptor);
        bool ApplyResolvedViewSize(uint16_t p_width, uint16_t p_height);
        void SetStaticFrameCacheEnabled(bool enabled);
        void InvalidateStaticFrameCache();
        StaticFrameCacheDecisionReason GetLastStaticFrameCacheDecisionReason() const;
        void UpdatePreRenderOverlayCameraMatrices();
        void UpdateSubmittedOverlayCameraMatrices(
            const ViewOverlayCameraMatrices& submittedMatrices,
            bool threadedRendering,
            bool framePublished,
            uint64_t latestPublishedFrameId,
            uint64_t latestRetiredFrameId);
        Maths::Vector2 GetCurrentViewportImageMin() const;
        Maths::Vector2 GetCurrentViewportImageMax() const;
        ViewOverlayCameraMatrices GetViewportOverlayCameraMatrices() const;

	protected:
		std::shared_ptr<Render::RHITextureView> m_outputTextureView;
        void SetOutputTextureView(std::shared_ptr<Render::RHITextureView> view);
        UI::UiTextureId m_outputTextureId{};
        // A replacement produced while rendering must be consumed without a second camera render.
        std::unique_ptr<UI::UIElement> m_pendingSurface;
        // Both rectangles use the client coordinates delivered by the editor input host.
    Maths::Rect m_imageWindowRect{};
        Maths::Rect m_viewportWindowRect{};

		Maths::Vector3 m_gridColor = Maths::Vector3 { 0.176f, 0.176f, 0.176f };

		Render::Framebuffer m_fbo;
        std::unique_ptr<Engine::BaseSceneRenderer> m_renderer;
		std::pair<uint16_t, uint16_t> m_lastResolvedViewSize { 0u, 0u };
		std::optional<std::pair<uint16_t, uint16_t>> m_pendingResolvedViewSize;
        std::optional<ViewOverlayCameraMatrices> m_overlayCameraMatricesForCurrentDraw;
        std::deque<ViewOverlayCameraMatrices> m_submittedOverlayCameraMatrices;
        std::optional<Render::FrameInfo> m_lastRenderedFrameInfo;
        std::optional<uint64_t> m_lastStaticFrameCacheKey;
        StaticFrameCacheDecisionReason m_lastStaticFrameCacheDecisionReason =
            StaticFrameCacheDecisionReason::None;
		bool m_requiresRetiredFrameConsumption = false;
        bool m_requiresImmediateRetiredFrameReadback = false;
        bool m_staticFrameCacheEnabled = false;
        bool m_staticFrameCacheValid = false;
        bool m_resizedViewThisFrame = false;
		bool m_viewportImageAvailableForInput = false;
        bool m_skipNextRenderFrame = false;
		bool m_lastRenderFramePublished = false;
		bool m_loggedSceneRendererUnavailable = false;
		// Wall-clock delta forwarded to the renderer's dithered LOD fade clock.
		float m_frameDeltaSeconds = 0.0f;
#if defined(__APPLE__)
        std::unique_ptr<NLS::Editor::MetalViewportRenderer> m_metalViewportRenderer;
#endif
		};
}
