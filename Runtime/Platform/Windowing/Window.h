
#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <memory>

#include "Windowing/Context/Device.h"
#include "Windowing/Settings/WindowSettings.h"
#include "Windowing/Cursor/ECursorShape.h"
#include "Windowing/Cursor/ECursorMode.h"
#include "Windowing/InfiniteCursorWrapState.h"
#include "Math/Vector2.h"
#include "Math/Color.h"
#include "PlatformDef.h"
#include "Windowing/Inputs/WindowInputEvent.h"
#include "Windowing/Letterbox.h"
#include "Windowing/DisplayManager.h"
#include "Windowing/Settings/FullscreenMode.h"
#include "Windowing/Settings/Resolution.h"
#include "Windowing/WindowTitleBar.h"
#ifdef _WIN32
#include "Windowing/Backends/Win32/Win32Window.h"
#endif
#if defined(__linux__)
#include "Windowing/Backends/X11/X11Window.h"
#endif
#if defined(__APPLE__)
#include "Windowing/Backends/Cocoa/CocoaWindow.h"
#endif


namespace NLS::Windowing
{
	/**
	* A simple OS-based window.
	* It needs a Device to work
	*/
	class NLS_PLATFORM_API Window
	{
	public:
			Event<const WindowInputEvent&> InputEvent;
			bool IsDispatchingInputEvent() const { return m_dispatchingInputEvent; }
			PlatformInputBackend* GetInputBackend() const { return m_inputBackend; }
			void SetInputBackend(PlatformInputBackend* backend) { m_inputBackend = backend; }

			/**
			* 注入显示器管理器（调用方持有其生命周期，可为 nullptr）。
			*
			* 与 SetInputBackend 同一模式：给宿主一个替换平台实现的位置。未注入时回退到具体后端
			* （Win32 下为 Win32DisplayManager），生产行为因此不变。
			*
			* 存在的理由是可测性：对齐计划阶段 0 的验收要求「DisplayManager 可用假显示器列表做单元
			* 测试」，而唯一的消费点曾经把 Win32DisplayManager 写死在 QueryCurrentDisplayModes 里，
			* 抽象接口没有可被替换的位置，验收因此一直无法达成。
			*/
			void SetDisplayManager(DisplayManager* manager) { m_displayManager = manager; }
			[[nodiscard]] DisplayManager* GetDisplayManager() const { return m_displayManager; }

			/**
			* 枚举当前平台可见的显示器。
			* @note 走的是当前生效的管理器（注入的优先，否则是平台后端）。
			*/
			[[nodiscard]] std::vector<DisplayInfo> EnumerateDisplays() const;
		/* Inputs relatives */
		Event<int> KeyPressedEvent;
		Event<int> KeyReleasedEvent;
			Event<unsigned int> CharacterEvent;
		Event<int> MouseButtonPressedEvent;
		Event<int> MouseButtonReleasedEvent;
		Event<double, double> MouseScrollEvent;
		Event<const std::vector<std::string>&> DroppedFilesEvent;
		// The same OS file drop with the client-space drop point, so a host can target a dock tab
		// or a panel at the release position instead of the pointer's last reported location.
		Event<const std::vector<std::string>&, const NLS::Maths::Vector2&> DroppedFilesAtEvent;
		/* Window events */
		Event<uint16_t, uint16_t> ResizeEvent;
		Event<uint16_t, uint16_t> FramebufferResizeEvent;
		Event<int16_t, int16_t> MoveEvent;

		/**
		* The display configuration changed: a monitor was plugged, unplugged, or its mode changed.
		*
		* Everything that caches per-display facts (the monitor list, the mode list, a cached
		* letterbox, a chosen display index) is stale after this fires. Win32 reports it as
		* WM_DISPLAYCHANGE; the backend already publishes it as
		* Win32Window::LoopEvent::DisplayChanged, but no loop callback is installed in production, so
		* it never reached the engine layer. This event is that missing hop.
		*/
		Event<> DisplayChangedEvent;
		Event<int16_t, int16_t> CursorMoveEvent;
		Event<> MinimizeEvent;
		Event<> MaximizeEvent;
		Event<> GainFocusEvent;
		Event<> LostFocusEvent;
		Event<> RefreshEvent;
		Event<> CloseEvent;
		// Fires when the window moves to a monitor with a different scale factor. Carries the new
		// scale (1.0 at 96 DPI) so a listener can re-lay-out without querying the window again,
		// which matters because the query goes through the platform layer and a listener that
		// already knows the value should not have to.
		Event<float> DpiChangedEvent;

		/**
		* Create the window
		* @param p_device
		* @param p_windowSettings
		*/
		Window(Context::Device& p_device, const WindowSettings& p_windowSettings);

		/**
		* Destructor of the window, responsible for releasing the native window
		*/
		~Window();
		/**
		* Set Icon
		* @param p_filePath
		*/
		void SetIcon(const std::string& p_filePath);

		/**
		* Set Icon from memory
		* @param p_data
		* @param p_width
		* @param p_height
		*/
		void SetIconFromMemory(uint8_t* p_data, uint32_t p_width, uint32_t p_height);


		/**
		* Resize the window
		* @param p_width
		* @param p_height
		*/
		void SetSize(uint16_t p_width, uint16_t p_height);

		/**
		* Defines a minimum size for the window
		* @param p_minimumWidth
		* @param p_minimumHeight
		* @note -1 (WindowSettings::DontCare) value means no limitation
		*/
		void SetMinimumSize(int16_t p_minimumWidth, int16_t p_minimumHeight);

		/**
		* Defines a maximum size for the window
		* @param p_maximumWidth
		* @param p_maximumHeight
		* @note -1 (WindowSettings::DontCare) value means no limitation
		*/
		void SetMaximumSize(int16_t p_maximumWidth, int16_t p_maximumHeight);

		/**
		* Define a position for the window
		* @param p_x
		* @param p_y
		*/
		void SetPosition(int16_t p_x, int16_t p_y);

		/**
		* Minimize the window
		*/
		void Minimize() const;

		/**
		* Maximize the window
		*/
		void Maximize() const;

		/**
		* Restore the window
		*/
		void Restore() const;

		/**
		* Hides the specified window if it was previously visible
		*/
		void Hide() const;

		/**
		* Show the specified window if it was previously hidden
		*/
		void Show() const;

		/**
		* Focus the window
		*/
		void Focus() const;

        /**
        * Begin a native window move operation when supported by the platform.
        */
        void BeginSystemMove() const;

        /**
        * Configure a native draggable title bar region for undecorated windows.
        */
        void SetNativeTitleBarDragRegion(uint16_t p_height, uint16_t p_rightInset = 0);

        /**
        * Disable the native draggable title bar region.
        */
        void ClearNativeTitleBarDragRegion();

		/**
		* Set the should close flag of the window to true
		* @param p_value
		*/
		void SetShouldClose(bool p_value) const;

		/**
		* Return true if the window should close
		*/
		bool ShouldClose() const;

		/**
		* Set the window in fullscreen or windowed mode
		* @param p_value (True for fullscreen mode, false for windowed)
		*/
		void SetFullscreen(bool p_value);

		/**
		* Switch to a display mode.
		*
		* Windowed and MaximizedWindow just size and position the window. FullscreenWindow covers the
		* chosen monitor with a borderless window and keeps the content at @p p_width x @p p_height,
		* filling the remainder with bars (see GetLetterbox). ExclusiveFullscreen is accepted but
		* currently falls back to FullscreenWindow: changing the display mode itself needs renderer
		* support this engine does not have yet.
		*
		* The mode is applied to the monitor the window is on, or to @p p_monitorIndex when it is not
		* negative. A request the platform cannot honour -- a resolution the monitor does not list,
		* a monitor index past the end of the list -- falls back rather than failing outright, and the
		* return value reports whether the requested mode was applied exactly.
		*
		* @return true when the requested mode was applied as asked; false when a fallback was used
		*/
		bool SetDisplayMode(uint32_t p_width, uint32_t p_height, FullscreenMode p_mode,
			int32_t p_preferredRefreshRate = -1);

		/**
		* Return the mode the window is currently in.
		*/
		FullscreenMode GetDisplayMode() const { return m_displayMode; }

		/**
		* Return where the rendered image sits inside the client area, and the mapping from client
		* coordinates to the resolution's coordinates.
		*
		* Identity unless the window is in FullscreenWindow with an aspect that differs from the
		* monitor's.
		*/
		const Letterbox& GetLetterbox() const { return m_letterbox; }

		/**
		* Whether the mouse cursor is currently inside this window's client area.
		*
		* Win32 stops sending WM_MOUSEMOVE once the pointer leaves, so a host that derives hover from
		* pointer movement alone keeps painting the last element as hovered while the pointer is over
		* another window. This flag is what makes the departure observable: the backend arms
		* TrackMouseEvent on entry and clears it on WM_MOUSELEAVE, the same pair The reference uses
		* (PlatformDependent/Win/Input/Input.cpp:336-343, :348-351).
		*
		* Consumed by InputManager::IsPointerInsideWindow and by hosts that must stop routing hover
		* once the pointer is gone.
		*/
		[[nodiscard]] bool IsCursorInsideWindow() const { return m_cursorInsideWindow; }

		/**
		* Recorded by the platform input backend when it sees the cursor arrive or leave.
		*
		* Not for application code: the backend owns it because only the backend sees the window
		* messages, and a caller writing it would put the flag out of step with the OS.
		*/
		void SetCursorInsideWindow(const bool value) { m_cursorInsideWindow = value; }

		/**
		* Return the resolution last requested through SetDisplayMode, which is what the renderer
		* should render at even when the window covers more than that.
		*/
		const Resolution& GetRequestedResolution() const { return m_requestedResolution; }

		/**
		* Move this window onto the monitor at `p_displayIndex` in EnumerateDisplays()'s order.
		*
		* The counterpart in this codebase is ScreenManager::SetupDisplay(int displayIndex)
		* (Runtime/Graphics/ScreenManager.h:134). The index matches the order EnumerateDisplays()
		* returns, because that is the list a settings UI shows and therefore what a user picks.
		*
		* The window is centred in the destination's WORK AREA rather than placed at its bounds:
		* bounds include the taskbar, and a window at the bounds origin would sit over it.
		*
		* While fullscreen the window covers its monitor by definition, so nothing is moved; the
		* choice takes effect on the next SetDisplayMode. That avoids fighting the fullscreen
		* transition, which owns the geometry during the switch.
		*
		* @return false when the index is out of range or the display is invalid -- a caller holding
		*         a stale index (the monitor was unplugged after the list was read) learns that
		*         instead of getting a silent no-op.
		*/
		bool SetupDisplay(int32_t p_displayIndex);

		/**
		* The part of the drawable surface a UI may place content in, in client pixels.
		*
		* The reference exposes this as ScreenManager::GetSafeArea() (Runtime/Graphics/ScreenManager.h:205).
		* Its DESKTOP implementation is a no-op returning the whole surface
		* (Runtime/Graphics/ScreenManager.cpp:262-265: Rectf(0, 0, GetWidth(), GetHeight())); only the
		* Android and iPhone backends override it, where notches and rounded corners make part of the
		* surface unusable.
		*
		* So on a desktop window the whole client area is safe, and that is what this returns. It
		* exists rather than being omitted so that UI code written against the ScreenManager shape
		* gets the same answer the reference gives, and so a future mobile backend has a place to override.
		*
		* @note Coordinates are client-space and start at (0,0). Window position is deliberately not
		*       included: safe area describes the surface the app draws on, not where it sits on the
		*       desktop.
		*/
		[[nodiscard]] Maths::Vector4 GetSafeArea() const;

		/**
		* Re-derive the state a display-configuration change invalidates.
		*
		* Called from the window procedure on WM_DISPLAYCHANGE, before DisplayChangedEvent fires, so a
		* listener reading state in response to the event sees values consistent with it.
		*
		* Only what this class can determine on its own is refreshed: the letterbox (derived from the
		* requested resolution and the live client area) and the recorded monitor choice (validated
		* against the new list, dropped when it no longer resolves). Whether to switch modes in
		* response belongs to the host, not here.
		*/
		void RefreshDerivedDisplayState();

		/**
		* Whether the last SetDisplayMode asked for exclusive (display-mode-owning) fullscreen,
		* and whether the renderer has since confirmed it.
		*
		* The window cannot switch the display mode itself: that belongs to the swapchain, which the
		* platform layer must not reach into. So SetDisplayMode records the intent here and arranges
		* the borderless form, and the layer that owns the renderer reads this and forwards the request.
		*
		* exclusiveActive is false until the renderer reports success, so a caller that has not
		* forwarded the request yet cannot mistake the arrangement for the real thing.
		*/
		bool WasExclusiveFullscreenRequested() const { return m_exclusiveFullscreenRequested; }
		bool IsExclusiveFullscreenActive() const { return m_exclusiveFullscreenActive; }

		/** The refresh rate the exclusive request asked for, in hertz; 0 means the display's own. */
		uint32_t GetExclusiveFullscreenRefreshRate() const { return m_exclusiveFullscreenRefreshRateHz; }

		/**
		* Record the outcome of forwarding the exclusive request to the renderer.
		*
		* The layer above owns the driver, so it is the only one that can know whether the switch
		* happened. Clearing the request on failure keeps the state honest: the borderless form stays,
		* and WasExclusiveFullscreenRequested() stops claiming a mode the renderer refused.
		*/
		void NotifyExclusiveFullscreenResult(const bool active);
		/**
		* Switch the window to fullscreen or windowed mode depending
		* on the current state
		*/
		void ToggleFullscreen();

		/**
		* Return true if the window is fullscreen
		*/
		bool IsFullscreen() const;

		/**
		* Return true if the window is hidden
		*/
		bool IsHidden() const;

		/**
		* Return true if the window is visible
		*/
		bool IsVisible() const;

		/**
		* Return true if the windows is maximized
		*/
		bool IsMaximized() const;

		/**
		* Return true if the windows is minimized
		*/
		bool IsMinimized() const;

		/**
		* Return true if the windows is focused
		*/
		bool IsFocused() const;

		/**
		* Return true if the windows is resizable
		*/
		bool IsResizable() const;

		/**
		* Make the window resizable or fixed-size at runtime.
		*
		* Changing this rewrites the frame style, which is why it exists as a setter rather than
		* requiring the window to be recreated: a maximized window may want to drop its resize affordance
		* without its client area moving, and SetResizable preserves that area.
		*/
		void SetResizable(bool p_resizable);

        /**
        * Return true while the platform is running a native interactive move/resize loop.
        */
        bool IsNativeResizeInProgress() const;

		/**
		* Return true if the windows is decorated
		*/
		bool IsDecorated() const;

		/**
		* Add or remove the window frame at runtime, keeping the client area where it is.
		*
		* This is what borderless fullscreen is built on: the frame has to disappear so the client area
		* can cover the whole monitor, and the client size must not move while it happens.
		*/
		void SetDecorated(bool p_decorated);

		/**
		* Define the window as the current context
		*/
		void MakeCurrentContext() const;

		/**
		* Legacy OpenGL-only buffer swap entry point.
		* Prefer Render::Context::Driver::PresentSwapchain() for the runtime frame path.
		*/
		void SwapBuffers() const;

		/**
		* Define a mode for the mouse cursor
		* @param p_cursorMode
		*/
		void SetCursorMode(Cursor::ECursorMode p_cursorMode);

		/**
		* Define a shape to apply to the current cursor
		* @param p_cursorShape
		*/
		void SetCursorShape(Cursor::ECursorShape p_cursorShape);

		/**
		* Move the cursor to the given position
		*/
		void SetCursorPosition(int16_t p_x, int16_t p_y);

        /**
        * Enable edge wrapping for drag interactions that need unbounded mouse travel.
        */
        void SetInfiniteCursorWrapEnabled(bool p_enabled);

        bool IsInfiniteCursorWrapEnabled() const;

        /**
        * Wrap the cursor to the opposite edge when needed and return the warp compensation.
        */
        Maths::Vector2 PollInfiniteCursorWrap();

		/**
		* Define a title for the window
		* @param p_title
		*/
		void SetTitle(const std::string& p_title);

		/** Request a native non-client border color. Returns false when the platform does not support it. */
		bool SetBorderColor(const Maths::Color& p_color);

		/** Set the native title-bar background and foreground colors when supported by the platform. */
		bool SetTitleBarColors(const Maths::Color& p_background, const Maths::Color& p_foreground);

		/**
		* Extend the client surface into the native title bar while retaining the platform caption
		* buttons. The client area then includes the title bar; query GetTitleBarClientAreaHeight() and
		* reserve that space in the UI layout. Returns false when this platform cannot provide it.
		*/
		bool SetTitleBarClientAreaEnabled(bool p_enabled);
		[[nodiscard]] uint32_t GetTitleBarClientAreaHeight() const;
		void SetTitleBarInteractiveRegions(std::vector<TitleBarInteractiveRegion> p_regions);

		/**
		* Defines a refresh rate (Use WindowSettings::DontCare to use the highest available refresh rate)
		* @param p_refreshRate
		* @note You need to switch to fullscreen mode to apply this effect (Or leave fullscreen and re-apply)
		*/
		void SetRefreshRate(int32_t p_refreshRate);

		/**
		* Return the title of the window
		*/
		std::string GetTitle() const;

		/**
		* Return the current size of the window
		*/
		Maths::Vector2 GetSize() const;

		/**
		* Return the current minimum size of the window
		* @note -1 (WindowSettings::DontCare) values means no limitation
		*/
		Maths::Vector2 GetMinimumSize() const;

		/**
		* Return the current maximum size of the window
		* @note -1 (WindowSettings::DontCare) values means no limitation
		*/
		Maths::Vector2 GetMaximumSize() const;

		/**
		* Return the current position of the window
		*/
		Maths::Vector2 GetPosition() const;

		/** Return the client area's origin in desktop coordinates. */
		Maths::Vector2 GetClientOriginOnScreen() const;

		/**
		* Return the framebuffer size (Viewport size)
		*/
		Maths::Vector2 GetFramebufferSize() const;

		/**
		* Return the current cursor mode
		*/
		Cursor::ECursorMode GetCursorMode() const;

		/**
		* Return the current cursor shape
		*/
		Cursor::ECursorShape GetCursorShape() const;

		/**
		* Return the current refresh rate (Only applied to the fullscreen mode).
		* If the value is -1 (WindowSettings::DontCare) the highest refresh rate will be used
		*/
		int32_t GetRefreshRate() const;

		/**
		* Return the native window handle: HWND on Windows, X11 Window on Linux, NSView on macOS.
		* This is what the renderer builds its surface from.
		*/
		void* GetNativeWindowHandle() const;

		// True when this window was created as a child surface of another native window.
		[[nodiscard]] bool IsChildWindow() const { return m_isChild; }

		/**
		* Return the scale factor of the monitor this window is on: 1.0 at 96 DPI, 1.5 at 144 DPI.
		*
		* Queried from the platform rather than cached, because the answer changes when the window
		* is dragged to another monitor and caching it is how a UI ends up laid out at the wrong size
		* until the next resize. A listener that needs to react should use DpiChangedEvent instead of
		* polling this.
		*
		* Returns 1.0 when the platform cannot report one, so a caller never has to handle 0.
		*/
		float GetDpiScale() const;
		bool SetClipboardText(std::string_view text) const;
		[[nodiscard]] std::string GetClipboardText() const;
#if defined(__linux__)
		/**
		* Return the X11 backend window.
		*
		* The input backend registers an X11 window through this object rather than through the raw
		* XID: on Linux the event queue is driven by the backend itself, so the caller needs the
		* object and not just the id.
		*/
		NLS::Platform::X11Window* GetX11Window() const { return m_x11Window.get(); }
#endif


#if defined(__APPLE__)
		/**
		* Return the Cocoa backend window.
		*
		* The input backend uses this to pick its ingress kind, and the Metal backend to reach the
		* NSView whose layer becomes the CAMetalLayer.
		*/
		NLS::Platform::CocoaWindow* GetCocoaWindow() const { return m_cocoaWindow.get(); }
#endif
		void ShowConsole(bool state);

		Context::Device* GetDevice() const
        {
			return &m_device;
        }
#ifdef _WIN32
        using NativeMessageHandler = long long (*)(void*, unsigned int, unsigned long long, long long);

        bool HasValidNativeWindowProc() const;
        void InstallNativeWindowProc();
        void RestoreNativeWindowProc();
        void SetNativeMessageHandler(NativeMessageHandler p_handler);
        long long HandleNativeWindowMessage(void* p_hwnd, unsigned int p_msg, unsigned long long p_wParam, long long p_lParam);
#endif
	private:
		void CreateNativeWindow(const WindowSettings& p_windowSettings);
			void PublishInputEvent(const WindowInputEvent& event);

		/* Callbacks binding */
		void BindKeyCallback() const;
			void BindCharacterCallback() const;
		void BindMouseCallback() const;
		void BindScrollsCallback() const;
		void BindResizeCallback() const;
		void BindFramebufferResizeCallback() const;
		void BindCursorMoveCallback() const;
		void BindMoveCallback() const;
		void BindIconifyCallback() const;
		void BindFocusCallback() const;
		void BindRefreshCallback() const;
		void BindCloseCallback() const;
		void BindDropCallback() const;

		/* Event listeners */
		void OnResize(uint16_t p_width, uint16_t p_height);
		void OnMove(int16_t p_x, int16_t p_y);

		/* Internal helpers */
		void UpdateSizeLimit() const;

		// The mode list of the display this window is on, for SetDisplayMode's fall-back ladder.
		// Returns an empty list on platforms that cannot enumerate modes, which the ladder treats as
		// "keep the request and report it as not honoured exactly".
		[[nodiscard]] DisplayModes QueryCurrentDisplayModes() const;

	private:

		Context::Device& m_device;
#ifdef _WIN32
		// S1: Windows owns the HWND here; there is no windowing-library handle any more.
		std::unique_ptr<NLS::Platform::Win32Window> m_win32Window;
		// S1: saved windowed geometry, so leaving Win32 full screen restores what the user had.
		// Plain longs (left, top, right, bottom) keep this header free of <Windows.h>.
		long m_nativeWindowedStyle = 0;
		long m_nativeWindowedRect[4]{ 0, 0, 0, 0 };
#endif
#if defined(__linux__)
		// Linux uses the engine's own X11 backend for the same reason Windows uses Win32: the
		// window should not drag a third-party windowing library into the link closure. X11 rather
		// than Wayland because the engine needs absolute window placement and pointer warping,
		// which the Wayland protocol deliberately does not expose to clients.
		std::unique_ptr<NLS::Platform::X11Window> m_x11Window;
#endif
#if defined(__APPLE__)
		// macOS uses the engine's own Cocoa backend: NSWindow + NSView, whose layer the Metal
		// backend turns into a CAMetalLayer.
		std::unique_ptr<NLS::Platform::CocoaWindow> m_cocoaWindow;
#endif
			PlatformInputBackend* m_inputBackend = nullptr;
		// True while the cursor is inside the client area; see IsCursorInsideWindow.
		bool m_cursorInsideWindow = false;

		// The monitor chosen through SetupDisplay, or DontCare when none was chosen. Applied by
		// SetDisplayMode so the choice survives a fullscreen transition.
		int32_t m_selectedDisplayIndex = -1;
			// 可为空：为空时回退到平台后端（见 SetDisplayManager）。调用方持有生命周期。
			DisplayManager* m_displayManager = nullptr;
			bool m_dispatchingInputEvent = false;
			bool m_warpingPointer = false;
                bool m_pendingPointerWarp = false;
                double m_pointerWarpX = 0.0;
                double m_pointerWarpY = 0.0;
                void WarpCursor(double x, double y);

		/* Window settings */
		std::string m_title;
		Maths::Vector2 m_size;
		Maths::Vector2 m_minimumSize;
		Maths::Vector2 m_maximumSize;
		Maths::Vector2 m_position;
		WindowClientAPI m_clientAPI = WindowClientAPI::OpenGL;
		bool m_fullscreen;
		bool m_isChild = false;

		// The mode the window is in, and the resolution the renderer should use. `m_letterbox` is
		// recomputed whenever either changes, so a caller never sees a stale mapping.
		FullscreenMode m_displayMode = FullscreenMode::Windowed;

		// True once SetDisplayMode has arranged a real fullscreen state, and cleared when it arranges a
		// windowed one. Distinct from m_fullscreen on purpose:
		//
		//   m_fullscreen is initialised from IsModeFullscreen(requestedMode), and FullscreenMode::Invalid
		//   counts as fullscreen there (FullscreenMode.h:49-50, so an unset mode does not silently shrink
		//   the window). A default-constructed window therefore reports m_fullscreen == true without any
		//   arrangement existing at all.
		//
		// Callers that must distinguish "the window is actually covering its monitor" from "the mode
		// field says fullscreen" (SetupDisplay, and the windowed-restore path) need this flag, not
		// m_fullscreen. Both earlier attempts to derive the distinction from existing fields got a
		// default window wrong.
		bool m_fullscreenArrangementEstablished = false;
		// Exclusive fullscreen intent, kept apart from m_displayMode: the window arranges the
		// borderless form either way, so the mode value alone cannot say what was asked for.
		bool m_exclusiveFullscreenRequested = false;
		bool m_exclusiveFullscreenActive = false;
		uint32_t m_exclusiveFullscreenRefreshRateHz = 0u;
		Resolution m_requestedResolution;
		Letterbox m_letterbox;
		int32_t m_refreshRate;
		Cursor::ECursorMode m_cursorMode;
		Cursor::ECursorShape m_cursorShape;
        InfiniteCursorWrapState m_infiniteCursorWrapState;
        bool m_isDecorated = true;
        uint16_t m_nativeTitleBarDragHeight = 0;
        uint16_t m_nativeTitleBarDragRightInset = 0;
	    bool m_titleBarClientAreaEnabled = false;
	    std::vector<TitleBarInteractiveRegion> m_titleBarInteractiveRegions;
#ifdef _WIN32
        void* m_originalWindowProc = nullptr;
        NativeMessageHandler m_nativeMessageHandler = nullptr;
        bool m_nativeResizeInProgress = false;
		// S1: Win32 has no "should close" flag -- WM_CLOSE is a message, not state. This mirrors
		// so ShouldClose keeps working.
		bool m_shouldCloseFlag = false;
        bool m_dispatchingNativeResizeRefresh = false;
#endif
	};
}
