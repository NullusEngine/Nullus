#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "RenderDef.h"

namespace NLS::Render
{
    struct PipelineState;
}

namespace NLS::Render
{
    struct DriverSettings;
    enum class EGraphicsBackend : uint8_t;
    struct RuntimeBackendReadinessDecision;
    enum class ERasterizationMode : uint8_t;
}

namespace NLS::Render
{
    struct SwapchainDesc;
    struct NativeRenderDeviceInfo;
}

namespace NLS::Windowing
{
    class Window;
}

namespace NLS::Render
{
}

namespace NLS::Render
{
class DriverImpl;
class ScopedFrameResourceContext;
struct RenderThreadCoordinator;
class RhiCommandListExecutor;
enum class RhiSubmissionAttribution : uint8_t;
struct DriverRendererAccess;
struct DriverTestAccess;
struct DriverUIAccess;

/**
 * Handles the lifecycle of the underlying graphics context
 */
class NLS_RENDER_API Driver final
{
public:
    /**
     * Creates the driver
     * @param p_driverSettings
     */
    Driver(const DriverSettings& p_driverSettings);

    /**
     * Destroy the driver
     */
	~Driver();

    RuntimeBackendReadinessDecision EvaluateEditorMainRuntimeReadiness(EGraphicsBackend requestedBackend) const;
    RuntimeBackendReadinessDecision EvaluateGameMainRuntimeReadiness(EGraphicsBackend requestedBackend) const;
    std::optional<std::string> GetEditorPickingReadbackWarning() const;
    EGraphicsBackend GetActiveGraphicsBackend() const;
    /**
     * Resolved RHI thread mode and the reason for the decision, including a
     * rejection when a forced mode is unsupported by the backend. Empty until the
     * threaded rendering workers have been started.
     */
    std::string GetRhiThreadModeSummary() const;
    /**
     * Effective foreground/background split of the shared scheduler attached to
     * the rendering TaskGraph. If the application started Jobs first, its worker
     * configuration wins. TaskGraph does not add another pool to this count.
     * Zero until the threaded rendering workers have been started.
     */
    uint32_t GetBudgetedJobsForegroundWorkerCount() const;
    uint32_t GetBudgetedJobsBackgroundWorkerCount() const;
    ::NLS::Render::NativeRenderDeviceInfo GetNativeDeviceInfo() const;
	bool CreatePlatformSwapchain(
			NLS::Windowing::Window& window,
		uint32_t width,
		uint32_t height,
		bool vsync,
		uint32_t imageCount = 3u);

	/**
	 * Give another native window its own swapchain. The editor's docked panels torn out into their
	 * own OS window render through this rather than through the main window's swapchain.
	 *
 * One native window, one swapchain, and the window owns its present. The device is
 * shared, so the swapchain is created by the same RHIDevice.
	 */
	bool CreateSecondaryPlatformSwapchain(
		NLS::Windowing::Window& window,
		uint32_t width,
		uint32_t height,
		bool vsync,
		uint32_t imageCount = 3u);
	void DestroySecondaryPlatformSwapchain(const NLS::Windowing::Window& window);
	// Selects whose swapchain the following frames render into. Pass null to return to the main window.
	bool ActivateSecondaryPlatformSwapchain(const NLS::Windowing::Window* window);
	// Resizes a secondary window's swapchain in place (DXGI ResizeBuffers), so a drag window can
	// change shape mid-drag without creating a second swapchain on the same HWND.
	bool ResizeSecondaryPlatformSwapchain(NLS::Windowing::Window& window, uint32_t width, uint32_t height);
	[[nodiscard]] bool HasSecondaryPlatformSwapchain(const NLS::Windowing::Window& window) const;
	/** Queues the latest client framebuffer size without blocking the window thread. */
	void ResizePlatformSwapchain(uint32_t width, uint32_t height);

	/**
	 * Ask the swapchain to own the display mode, or give it back.
	 *
	 * Deferred like a resize: the request is recorded here and applied on the render thread once
	 * the swapchain has been drained. Returns false when there is no explicit swapchain to
	 * switch (a device that came up without one), so the caller can fall back to the borderless
	 * form instead of claiming a mode change that cannot happen.
	 *
	 * refreshRateHz == 0 keeps the display's current rate. A backend that cannot own the display
	 * refuses at apply time, and the mode is left unchanged rather than half-applied.
	 */
	bool SetPlatformSwapchainExclusiveFullscreen(bool enabled, uint32_t refreshRateHz = 0u);
    void ShutdownThreadedRendering();

    // Invoked on the render thread before resize. Clearing joins any active callback,
    // so captured application objects may be destroyed after this call returns.
    using SwapchainWillResizeCallback = std::function<void()>;
    void SetSwapchainWillResizeCallback(SwapchainWillResizeCallback callback);

private:
    friend class ScopedFrameResourceContext;
    friend struct DriverRendererAccess;
    friend struct DriverTestAccess;
    friend struct DriverUIAccess;
    friend struct DriverResourceAccess;
    friend struct RenderThreadCoordinator;
    friend class RhiCommandListExecutor;

	bool CreateSwapchain(const ::NLS::Render::SwapchainDesc& desc);
	void DestroySwapchain();
	void ResizeSwapchain(uint32_t width, uint32_t height);
    void PresentSwapchain();
    void SetPolygonMode(ERasterizationMode mode);
    void StartThreadedRenderingWorkers();
    void StopThreadedRenderingWorkers();
    bool IsThreadedRenderingEnabled() const;
    void ShutdownRhiResources();

    void ApplyPendingSwapchainResize();
    void SetPipelineState(::NLS::Render::PipelineState p_state);
    std::unique_ptr<DriverImpl> m_impl;
};
} // namespace NLS::Render
