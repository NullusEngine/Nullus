#include "Windowing/Window.h"
#include "Windowing/Inputs/PlatformInputBackend.h"
#include <Debug/Assertion.h>
#include <Debug/Logger.h>
// S2: the window is created through a native backend on every platform -- Win32 on Windows,
// X11 on Linux, Cocoa on macOS. Each owns creation, the event pump and input, so this file holds
// no third-party windowing dependency at all.
#include <algorithm>
#include <vector>
#ifdef _WIN32
    #include "Windowing/Backends/Win32/Win32DisplayManager.h"
    #include <dwmapi.h>
    #ifdef APIENTRY
        #undef APIENTRY
    #endif
    #include "Windows.h"
    #include "windowsx.h"
    #include <shellapi.h>
    #ifdef IsMaximized
        #undef IsMaximized
    #endif
    #ifdef IsMinimized
        #undef IsMinimized
    #endif
#endif

#include <stdexcept>
#include <optional>
#include "Image.h"

#if defined(__linux__)
#include "Windowing/Backends/X11/X11DisplayManager.h"
#elif defined(__APPLE__)
#include "Windowing/Backends/Cocoa/CocoaDisplayManager.h"
#endif
#ifdef _WIN32
namespace
{
constexpr UINT_PTR kNativeResizeRefreshTimerId = 0x4E4C5352u;
constexpr UINT kNativeResizeRefreshIntervalMs = 16u;

int GetSystemMetricForWindowDpi(const HWND hwnd, const int metric)
{
	UINT dpi = hwnd != nullptr ? GetDpiForWindow(hwnd) : GetDpiForSystem();
	if (dpi == 0u)
		dpi = 96u;
	using GetSystemMetricsForDpiFn = int(WINAPI*)(int, UINT);
	static const auto getForDpi = reinterpret_cast<GetSystemMetricsForDpiFn>(
		GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi"));
	return getForDpi != nullptr ? getForDpi(metric, dpi) : GetSystemMetrics(metric);
}

// Size of a window's CLIENT area, read from Win32 directly.
//
// Reads the size of the window's CLIENT area from Win32 directly.
// The caller already holds the HWND, through GetNativeWindowHandle().
std::optional<NLS::Maths::Vector2> TryGetNativeClientSize(void* p_nativeHandle)
{
    HWND hwnd = static_cast<HWND>(p_nativeHandle);
    if (hwnd == nullptr || !IsWindow(hwnd))
        return std::nullopt;

    RECT clientRect{};
    if (GetClientRect(hwnd, &clientRect))
    {
        const int width = clientRect.right >= clientRect.left ? clientRect.right - clientRect.left : 0;
        const int height = clientRect.bottom >= clientRect.top ? clientRect.bottom - clientRect.top : 0;
        return NLS::Maths::Vector2(width, height);
    }

    return std::nullopt;
}

LRESULT CALLBACK NullusWindowProc(HWND p_hwnd, UINT p_msg, WPARAM p_wParam, LPARAM p_lParam)
{
    if (auto* windowInstance = reinterpret_cast<NLS::Windowing::Window*>(GetWindowLongPtr(p_hwnd, GWLP_USERDATA)))
    {
        return static_cast<LRESULT>(windowInstance->HandleNativeWindowMessage(
            p_hwnd,
            p_msg,
            static_cast<unsigned long long>(p_wParam),
            static_cast<long long>(p_lParam)));
    }

    return DefWindowProc(p_hwnd, p_msg, p_wParam, p_lParam);
}
}
#endif

NLS::Windowing::Window::Window(Context::Device& p_device, const WindowSettings& p_windowSettings) :
	m_device(p_device),
	m_title(p_windowSettings.title),
	m_size{ static_cast<float>(p_windowSettings.width), static_cast<float>(p_windowSettings.height) },
	m_minimumSize { static_cast<float>(p_windowSettings.minimumWidth), static_cast<float>(p_windowSettings.minimumHeight) },
	m_maximumSize { static_cast<float>(p_windowSettings.maximumWidth), static_cast<float>(p_windowSettings.maximumHeight) },
	m_clientAPI(p_windowSettings.clientAPI),
	// m_fullscreen tracks the borderless transition SetFullscreen owns; the requested mode is applied
	// below via SetDisplayMode, which drives that transition for whichever fullscreen form was asked
	// for. Any fullscreen mode starts out claiming that state so SetFullscreen does not re-enter it.
	m_fullscreen(IsModeFullscreen(p_windowSettings.fullscreenMode)),
	m_refreshRate(p_windowSettings.refreshRate),
	m_cursorMode(p_windowSettings.cursorMode),
	m_cursorShape(p_windowSettings.cursorShape),
    m_isDecorated(p_windowSettings.decorated),
    m_isChild(p_windowSettings.child)
{
	/* Window creation */
	CreateNativeWindow(p_windowSettings);
#ifdef _WIN32
	if (!m_isChild)
		DragAcceptFiles(static_cast<HWND>(GetNativeWindowHandle()), TRUE);
#endif

	/* Window settings */
	SetCursorMode(p_windowSettings.cursorMode);
	SetCursorShape(p_windowSettings.cursorShape);

	// Honour the requested starting mode. CreateNativeWindow always produces a windowed window --
	// the backend has no notion of a display mode -- so a settings file asking for fullscreen used
	// to be silently ignored and the window stayed windowed while IsFullscreen() reported true from
	// the member alone.
	//
	// Done after creation rather than inside the backend because entering fullscreen is a mode
	// transition: it saves the windowed geometry, covers the monitor and recomputes the letterbox,
	// none of which the backend knows about.
	// Honour the mode the caller asked for rather than assuming borderless. A project that selects
	// ExclusiveFullscreen needs the request to reach the render layer, which only happens if the mode
	// is kept: this is the point where it used to be flattened to FullscreenWindow (Window.cpp:99-102).
	// Invalid means no preference, so nothing is applied.
	if (!m_isChild && p_windowSettings.fullscreenMode != FullscreenMode::Invalid)
	{
		SetDisplayMode(p_windowSettings.width, p_windowSettings.height,
			p_windowSettings.fullscreenMode, p_windowSettings.refreshRate);
	}

	/* Callback binding */

	/* Event listening */
	ResizeEvent.AddListener(std::bind(&Window::OnResize, this, std::placeholders::_1, std::placeholders::_2));
	MoveEvent.AddListener(std::bind(&Window::OnMove, this, std::placeholders::_1, std::placeholders::_2));

}

NLS::Windowing::Window::~Window()
{
#ifdef _WIN32
    RestoreNativeWindowProc();
    // The native backend owns the HWND, so destroying it is the backend's job.
    if (m_win32Window)
    {
        m_win32Window->Destroy();
        m_win32Window.reset();
    }
#elif defined(__linux__)
    // Linux mirror of the Windows case: the X11 backend owns the window.
    if (m_x11Window)
    {
        m_x11Window->Destroy();
        m_x11Window.reset();
    }
#elif defined(__APPLE__)
    // macOS mirror as well: the Cocoa backend owns the NSWindow.
    if (m_cocoaWindow)
    {
        m_cocoaWindow->Destroy();
        m_cocoaWindow.reset();
    }
#endif
}

void NLS::Windowing::Window::SetIcon(const std::string& p_filePath)
{
#if defined(__APPLE__)
    // Regular macOS windows take their icon from the app bundle, so this is a no-op.
    (void)p_filePath;
    return;
#endif

    auto image = Image(p_filePath);
    if (image.GetData() == nullptr || image.GetWidth() <= 0 || image.GetHeight() <= 0)
        return;

    std::vector<uint8_t> rgbaPixels(static_cast<size_t>(image.GetWidth()) * static_cast<size_t>(image.GetHeight()) * 4);
    const unsigned char* source = image.GetData();
    const int channels = image.GetChannels();

    for (int i = 0; i < image.GetWidth() * image.GetHeight(); ++i)
    {
        const int src = i * channels;
        const int dst = i * 4;

        switch (channels)
        {
        case 4:
            rgbaPixels[dst + 0] = source[src + 0];
            rgbaPixels[dst + 1] = source[src + 1];
            rgbaPixels[dst + 2] = source[src + 2];
            rgbaPixels[dst + 3] = source[src + 3];
            break;
        case 3:
            rgbaPixels[dst + 0] = source[src + 0];
            rgbaPixels[dst + 1] = source[src + 1];
            rgbaPixels[dst + 2] = source[src + 2];
            rgbaPixels[dst + 3] = 255;
            break;
        case 1:
            rgbaPixels[dst + 0] = source[src + 0];
            rgbaPixels[dst + 1] = source[src + 0];
            rgbaPixels[dst + 2] = source[src + 0];
            rgbaPixels[dst + 3] = 255;
            break;
        default:
            return;
        }
    }

#ifdef _WIN32
    // S1: apply the icon natively. The pixels are already normalized to RGBA above; the backend
    // swaps to BGRA and sets both the small and large icon slots.
    NLS::Platform::ApplyWindowIconFromRgba(GetNativeWindowHandle(), rgbaPixels.data(),
        static_cast<uint32_t>(image.GetWidth()), static_cast<uint32_t>(image.GetHeight()));
#elif defined(__linux__)
	// Linux: the icon goes through the native backend, which takes pixels rather than an image.
	NLS::Platform::ApplyWindowIconFromRgba(GetNativeWindowHandle(), rgbaPixels.data(),
		static_cast<uint32_t>(image.GetWidth()), static_cast<uint32_t>(image.GetHeight()));
#elif defined(__APPLE__)
	// Linux: the icon goes through the native backend, which takes pixels rather than an image.
	NLS::Platform::ApplyWindowIconFromRgba(GetNativeWindowHandle(), rgbaPixels.data(),
		static_cast<uint32_t>(image.GetWidth()), static_cast<uint32_t>(image.GetHeight()));
#endif
}

void NLS::Windowing::Window::SetIconFromMemory(uint8_t* p_data, uint32_t p_width, uint32_t p_height)
{
#if defined(__APPLE__)
    (void)p_data;
    (void)p_width;
    (void)p_height;
    return;
#endif

#ifdef _WIN32
	// S1: same native path as SetIcon. The memory form is already RGBA, so it goes straight in.
	NLS::Platform::ApplyWindowIconFromRgba(GetNativeWindowHandle(), p_data, p_width, p_height);
#elif defined(__linux__)
	NLS::Platform::ApplyWindowIconFromRgba(GetNativeWindowHandle(), p_data, p_width, p_height);
#elif defined(__APPLE__)
	NLS::Platform::ApplyWindowIconFromRgba(GetNativeWindowHandle(), p_data, p_width, p_height);
#endif
}



void NLS::Windowing::Window::SetSize(uint16_t p_width, uint16_t p_height)
{
#ifdef _WIN32
    if (m_win32Window)
        m_win32Window->SetSize(p_width, p_height);
#elif defined(__linux__)
	// Linux: the X11 backend's SetSize takes CLIENT pixels, which is what the request means.
	if (m_x11Window) m_x11Window->SetSize(p_width, p_height);
#elif defined(__APPLE__)
	// Linux: the X11 backend's SetSize takes CLIENT pixels, which is what the request means.
	if (m_cocoaWindow) m_cocoaWindow->SetSize(p_width, p_height);
#endif
}

void NLS::Windowing::Window::SetMinimumSize(int16_t p_minimumWidth, int16_t p_minimumHeight)
{
	m_minimumSize.x = p_minimumWidth;
	m_minimumSize.y = p_minimumHeight;

	UpdateSizeLimit();
}

void NLS::Windowing::Window::SetMaximumSize(int16_t p_maximumWidth, int16_t p_maximumHeight)
{
	m_maximumSize.x = p_maximumWidth;
	m_maximumSize.y = p_maximumHeight;

	UpdateSizeLimit();
}

void NLS::Windowing::Window::SetPosition(int16_t p_x, int16_t p_y)
{
#ifdef _WIN32
	if (m_isChild)
	{
		if (m_win32Window)
			m_win32Window->SetPosition(p_x, p_y);
		return;
	}
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		RECT current{};
		GetWindowRect(hwnd, &current);
		SetWindowPos(hwnd, nullptr, static_cast<int>(p_x), static_cast<int>(p_y),
			current.right - current.left, current.bottom - current.top,
			SWP_NOZORDER | SWP_NOACTIVATE);
	}
#elif defined(__linux__)
	if (m_x11Window) m_x11Window->SetPosition(p_x, p_y);
#elif defined(__APPLE__)
	if (m_cocoaWindow) m_cocoaWindow->SetPosition(p_x, p_y);
#endif
}

void NLS::Windowing::Window::Minimize() const
{
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		
ShowWindow(hwnd, SW_MINIMIZE);
	}
#elif defined(__linux__)
	if (m_x11Window) m_x11Window->Minimize();
#elif defined(__APPLE__)
	if (m_cocoaWindow) m_cocoaWindow->Minimize();
#endif
}

void NLS::Windowing::Window::Maximize() const
{
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		
ShowWindow(hwnd, SW_MAXIMIZE);
	}
#elif defined(__linux__)
	if (m_x11Window) m_x11Window->Maximize();
#elif defined(__APPLE__)
	if (m_cocoaWindow) m_cocoaWindow->Maximize();
#endif
}

void NLS::Windowing::Window::Restore() const
{
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		
ShowWindow(hwnd, SW_RESTORE);
	}
#elif defined(__linux__)
	if (m_x11Window) m_x11Window->Restore();
#elif defined(__APPLE__)
	if (m_cocoaWindow) m_cocoaWindow->Restore();
#endif
}

void NLS::Windowing::Window::Hide() const
{
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		
ShowWindow(hwnd, SW_HIDE);
	}
#elif defined(__linux__)
	if (m_x11Window) m_x11Window->SetVisible(false);
#elif defined(__APPLE__)
	if (m_cocoaWindow) m_cocoaWindow->SetVisible(false);
#endif
}

void NLS::Windowing::Window::Show() const
{
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		ShowWindow(hwnd, SW_SHOW);
		// Child view surfaces toggle visibility with the dock layout; logging each show would flood
		// the editor log when a menu opens and closes.
		if (m_isChild)
			return;
		RECT rect{};
		GetWindowRect(hwnd, &rect);
		NLS_LOG_INFO(
			"Window::Show title='" + m_title + "' visible=" +
			std::to_string(IsWindowVisible(hwnd) ? 1 : 0) +
			" hwnd=" + std::to_string(reinterpret_cast<uintptr_t>(hwnd)) +
			" rect=" + std::to_string(rect.left) + "," + std::to_string(rect.top) + "," +
			std::to_string(rect.right) + "," + std::to_string(rect.bottom) +
			" minimized=" + std::to_string(IsIconic(hwnd) ? 1 : 0) +
			" maximized=" + std::to_string(IsZoomed(hwnd) ? 1 : 0));
		return;
	}
#elif defined(__linux__)
	if (m_x11Window) m_x11Window->SetVisible(true);
#elif defined(__APPLE__)
	if (m_cocoaWindow) m_cocoaWindow->SetVisible(true);
#endif
}

void NLS::Windowing::Window::Focus() const
{
#ifdef _WIN32
    if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
    {
        if ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) != 0)
            SetFocus(hwnd);
        else
            SetForegroundWindow(hwnd);
    }
#elif defined(__linux__)
	if (m_x11Window) m_x11Window->Focus();
#elif defined(__APPLE__)
	if (m_cocoaWindow) m_cocoaWindow->Focus();
#endif
}

void NLS::Windowing::Window::BeginSystemMove() const
{
#ifdef _WIN32
    if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
    {
        ReleaseCapture();
        SendMessage(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    }
#endif
}

bool NLS::Windowing::Window::SetTitleBarClientAreaEnabled(const bool p_enabled)
{
#ifdef _WIN32
	if (!m_win32Window || (p_enabled && !m_isDecorated))
		return false;
	if (m_titleBarClientAreaEnabled == p_enabled)
		return true;

	// The message handler reads this state during the synchronous frame recalculation below.
	const bool previous = m_titleBarClientAreaEnabled;
	m_titleBarClientAreaEnabled = p_enabled;
	m_win32Window->SetTitleBarInteractiveRegions(m_titleBarInteractiveRegions);
	if (!m_win32Window->SetTitleBarClientAreaEnabled(p_enabled))
	{
		m_titleBarClientAreaEnabled = previous;
		return false;
	}
	return true;
#else
	if (p_enabled)
		return false;
	m_titleBarClientAreaEnabled = false;
	m_titleBarInteractiveRegions.clear();
	return true;
#endif
}

uint32_t NLS::Windowing::Window::GetTitleBarClientAreaHeight() const
{
#ifdef _WIN32
	return m_titleBarClientAreaEnabled && m_win32Window
		? m_win32Window->GetTitleBarClientAreaHeight()
		: 0u;
#else
	return 0u;
#endif
}

void NLS::Windowing::Window::SetTitleBarInteractiveRegions(
	std::vector<TitleBarInteractiveRegion> p_regions)
{
	m_titleBarInteractiveRegions = std::move(p_regions);
#ifdef _WIN32
	if (m_win32Window)
		m_win32Window->SetTitleBarInteractiveRegions(m_titleBarInteractiveRegions);
#endif
}

void NLS::Windowing::Window::SetNativeTitleBarDragRegion(uint16_t p_height, uint16_t p_rightInset)
{
    m_nativeTitleBarDragHeight = p_height;
    m_nativeTitleBarDragRightInset = p_rightInset;
}

void NLS::Windowing::Window::ClearNativeTitleBarDragRegion()
{
    m_nativeTitleBarDragHeight = 0;
    m_nativeTitleBarDragRightInset = 0;
}

void NLS::Windowing::Window::SetShouldClose(bool p_value) const
{
#ifdef _WIN32
	// Win32 has no should-close flag: WM_CLOSE is a message, not state. The flag lives on the window
	// object and is set by HandleNativeWindowMessage when WM_CLOSE arrives.
	const_cast<Window*>(this)->m_shouldCloseFlag = p_value;
#elif defined(__linux__)
	if (m_x11Window) m_x11Window->SetShouldClose(p_value);
#elif defined(__APPLE__)
	if (m_cocoaWindow) m_cocoaWindow->SetShouldClose(p_value);
#endif
}

bool NLS::Windowing::Window::ShouldClose() const
{
#ifdef _WIN32
	return m_shouldCloseFlag;
#elif defined(__linux__)
	return m_x11Window ? m_x11Window->ShouldClose() : false;
#elif defined(__APPLE__)
	return m_cocoaWindow ? m_cocoaWindow->ShouldClose() : false;
#endif
}

void NLS::Windowing::Window::SetFullscreen(bool p_value)
{
	if (m_isChild)
		return;
#ifdef _WIN32
	// S1: borderless full screen through Win32 instead of the legacy full-screen switch. The windowed
	// style/geometry is saved on the way in so leaving full screen restores what the user had.
	HWND hwnd = static_cast<HWND>(GetNativeWindowHandle());
	if (hwnd == nullptr)
	{
		m_fullscreen = p_value;
		return;
	}

	if (p_value)
	{
		if (m_nativeWindowedStyle == 0)
		{
			RECT savedRect{};
			GetWindowRect(hwnd, &savedRect);
			m_nativeWindowedRect[0] = savedRect.left; m_nativeWindowedRect[1] = savedRect.top;
			m_nativeWindowedRect[2] = savedRect.right; m_nativeWindowedRect[3] = savedRect.bottom;
			m_nativeWindowedStyle = GetWindowLongPtrW(hwnd, GWL_STYLE);
		}

		MONITORINFO info{};
		info.cbSize = sizeof(info);
		HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
		if (GetMonitorInfoW(monitor, &info) != FALSE)
		{
			SetWindowLongPtrW(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
			SetWindowPos(hwnd, HWND_TOP, info.rcMonitor.left, info.rcMonitor.top,
				info.rcMonitor.right - info.rcMonitor.left,
				info.rcMonitor.bottom - info.rcMonitor.top,
				SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
		}
		// Tell the window procedure to pin this window to its monitor: while it covers one, a move
		// would leave a strip of desktop showing.
		if (m_win32Window) m_win32Window->SetNativeFullscreenWindow(true);
		m_fullscreen = true;
	}
	else
	{
		if (m_nativeWindowedStyle != 0)
		{
			SetWindowLongPtrW(hwnd, GWL_STYLE, m_nativeWindowedStyle);
			SetWindowPos(hwnd, HWND_TOP, m_nativeWindowedRect[0], m_nativeWindowedRect[1],
				m_nativeWindowedRect[2] - m_nativeWindowedRect[0],
				m_nativeWindowedRect[3] - m_nativeWindowedRect[1],
				SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
			m_nativeWindowedStyle = 0;
		}
		// Leaving fullscreen: stop pinning the geometry.
		if (m_win32Window) m_win32Window->SetNativeFullscreenWindow(false);
		m_fullscreen = false;
	}
#elif defined(__linux__)
	// X11 has no exclusive-fullscreen switch: full screen is a borderless window that covers the
	// screen, which the backend reaches through its EWMH maximize/restore pair. Recording the state
	// here keeps Window::IsFullscreen stable.
	if (m_fullscreen == p_value)
		return;
	if (m_x11Window)
	{
		p_value ? m_x11Window->Maximize() : m_x11Window->Restore();
	}
	m_fullscreen = p_value;
#elif defined(__APPLE__)
	// X11 has no exclusive-fullscreen switch: full screen is a borderless window that covers the
	// screen, which the backend reaches through its EWMH maximize/restore pair. Recording the state
	// here keeps Window::IsFullscreen stable.
	if (m_fullscreen == p_value)
		return;
	if (m_cocoaWindow)
	{
		p_value ? m_cocoaWindow->Maximize() : m_cocoaWindow->Restore();
	}
	m_fullscreen = p_value;
#endif
}

bool NLS::Windowing::Window::SetDisplayMode(const uint32_t p_width, const uint32_t p_height,
	const FullscreenMode p_mode, const int32_t p_preferredRefreshRate)
{
	if (m_isChild)
	{
		// A child surface follows its parent's client area; it cannot own a display mode.
		return false;
	}
	// Exclusive fullscreen changes the display mode itself, which only the swapchain can do; the
	// platform layer must not reach into the renderer to ask. So the intent is recorded here and the
	// borderless form is arranged -- the window has to cover the monitor either way -- while the
	// layer that owns the renderer reads WasExclusiveFullscreenRequested() and forwards it to
	// Driver::SetPlatformSwapchainExclusiveFullscreen().
	//
	// appliedExactly stays false for an exclusive request: from the window's own point of view the
	// display mode has not changed, and claiming otherwise before the renderer confirms would be the
	// lie this flag exists to prevent. NotifyExclusiveFullscreenResult records what the renderer
	// actually managed.
	// Record what was actually asked for before deciding the arrangement. A request that is not
	// exclusive clears the intent, so switching back to Windowed cannot leave a stale request behind
	// for the layer above to forward.
	const bool askedForExclusive = p_mode == FullscreenMode::ExclusiveFullscreen;
	m_exclusiveFullscreenRequested = askedForExclusive;
	if (!askedForExclusive)
		m_exclusiveFullscreenActive = false;
	m_exclusiveFullscreenRefreshRateHz = askedForExclusive && p_preferredRefreshRate > 0
		? static_cast<uint32_t>(p_preferredRefreshRate) : 0u;
	FullscreenMode effective = askedForExclusive ? FullscreenMode::FullscreenWindow : p_mode;
	bool appliedExactly = !askedForExclusive;

	// Fall-back ladder.
	//
	// A settings screen offers the modes the display advertises, but the display can change between
	// the moment the list was read and the moment the mode is applied -- a monitor unplugged, another
	// application switching the mode, a remote session. Rather than refusing the request outright and
	// leaving the window in whatever state it was in, each step below degrades to something that
	// still covers the screen:
	//
	//   1. the requested size, if the display lists it
	//   2. the closest size the display does list
	//   3. windowed at the requested size, if nothing fullscreen works
	//
	// A window that ends up in step 2 or 3 returns false, so a caller can tell the user their
	// preference was not honoured instead of showing a checkbox that lies.
	uint32_t width = p_width;
	uint32_t height = p_height;
	uint32_t refreshHz = p_preferredRefreshRate > 0
		? static_cast<uint32_t>(p_preferredRefreshRate) : 0u;

	// Honour a monitor chosen through SetupDisplay before the ladder reads the mode list: the
	// ladder asks the platform which modes the display the window is ON accepts, so the window has
	// to be on the chosen display first or it would resolve against the wrong monitor's modes.
	// SetupDisplay records the choice but skips the move while fullscreen, because the transition
	// owns the geometry -- so this is where it takes effect.
	if (m_selectedDisplayIndex >= 0)
		SetupDisplay(m_selectedDisplayIndex);

	if (IsModeFullscreen(effective))
	{
		// Only ask the platform when a fullscreen mode is requested: a windowed request does not need
		// the mode list, and querying it on every window creation would be wasted work.
		const DisplayModes modes = QueryCurrentDisplayModes();
		if (!modes.resolutions.empty())
		{
			const Resolution exact = DisplayManager::FindClosestResolution(modes.resolutions,
				width, height);
			if (exact.IsValid())
			{
				// FindClosestResolution already prefers an exact size hit. When it had to pick
				// something else, the request is not being honoured as asked.
				if (!(exact.width == width && exact.height == height))
					appliedExactly = false;
				width = exact.width;
				height = exact.height;

				if (refreshHz != 0u)
				{
					const Resolution withRefresh = DisplayManager::FindBestRefresh(modes.resolutions,
						refreshHz);
					// FindBestRefresh reports "no mode matched the rate" by returning a mode whose
					// rate differs; only claim the rate was honoured when it actually was.
					if (withRefresh.IsValid() && withRefresh.RefreshRateHz() != refreshHz)
						appliedExactly = false;
				}
			}
			else
			{
				// The display would not tell us what it supports. Keep the request rather than
				// inventing a size, and let the result flag below carry the uncertainty.
				appliedExactly = false;
			}
		}
		else
		{
			// No mode list at all (headless, some remote sessions). The borderless form still works:
			// it covers the monitor at the desktop's current mode.
			appliedExactly = false;
		}
	}

	// The requested resolution is remembered after the ladder: the renderer renders at the size that
	// was actually settled on, not at the one that failed.
	m_requestedResolution.width = width;
	m_requestedResolution.height = height;
	m_requestedResolution.refreshNumerator = refreshHz;
	m_requestedResolution.refreshDenominator = refreshHz != 0u ? 1u : 0u;

	switch (effective)
	{
	case FullscreenMode::Windowed:
	{
		// Two distinct intents arrive here and they need different handling:
		//
		//   a) the window was fullscreen: the caller wants the previous windowed geometry back. The
		//      saved geometry is the only record of it, so the restore must not be overridden by a
		//      size the caller had to pass -- while fullscreen, the only size it can read is the
		//      monitor's.
		//
		//   b) the window is already windowed: the caller wants a specific size, and there is
		//      nothing to restore.
		//
		// Decided from the saved geometry rather than from the requested size, because the requested
		// size is precisely the value the caller had to guess at.
		//
		// Windows: m_nativeWindowedStyle is non-zero exactly while a saved windowed state exists.
		//
		// Linux/macOS: there is no saved geometry, because their SetFullscreen (:494-515) only
		// maximises and restores through the window manager, which preserves the geometry itself. So
		// the question is whether the window is fullscreen RIGHT NOW -- sampled before
		// SetFullscreen(false) below changes the answer. Using the post-transition state would always
		// answer "windowed", making every fullscreen->windowed call honour the caller's guessed size
		// and discard the geometry the window manager had already kept.
		//
		// This line previously read m_nativeWindowedStyle unguarded on every platform, which does not
		// compile off Windows (that member is inside #ifdef _WIN32 in Window.h:614-621). It was
		// pre-existing code, found by the first real Linux build.
#ifdef _WIN32
		const bool restoringFromFullscreen = m_nativeWindowedStyle != 0;
#else
		const bool restoringFromFullscreen = IsFullscreen();
#endif
		SetFullscreen(false);
		if (!restoringFromFullscreen)
			SetSize(static_cast<uint16_t>(width), static_cast<uint16_t>(height));
		// On the restore path the saved geometry is deliberately kept, and the requested size
		// ignored: a fullscreen caller cannot know the previous windowed size, so honouring its
		// guess would throw away the correct answer it could not have supplied.
		break;
	}
	case FullscreenMode::MaximizedWindow:
	{
		// Maximizing into the work area is a window-manager operation, not a display-mode one. It
		// goes through the existing maximize path so the platform's own work-area rules apply
		// (which is what keeps the window clear of the taskbar).
		SetFullscreen(false);
		Maximize();
		break;
	}
	case FullscreenMode::FullscreenWindow:
	case FullscreenMode::ExclusiveFullscreen:
	{
		// SetFullscreen owns the borderless transition: it saves the windowed geometry and style,
		// covers the monitor, and restores both on the way out. This call only has to make sure the
		// window ends up in that state and then compute the letterbox for the requested size.
		SetFullscreen(true);
		break;
	}
	default:
		break;
	}

	m_displayMode = effective;
	// Record whether a real fullscreen arrangement now exists. This is the fact SetupDisplay and the
	// windowed-restore path need: m_fullscreen cannot answer it (see the member's comment).
	m_fullscreenArrangementEstablished = IsModeFullscreen(effective);

	// Recompute the mapping from the window's actual client area, not from the monitor's size: a
	// borderless window can be moved afterwards, and the letterbox has to describe where the picture
	// really sits.
	uint32_t clientWidth = 0u;
	uint32_t clientHeight = 0u;
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		if (RECT client{}; GetClientRect(hwnd, &client) != 0)
		{
			clientWidth = static_cast<uint32_t>(client.right - client.left);
			clientHeight = static_cast<uint32_t>(client.bottom - client.top);
		}
	}
#elif defined(__linux__)
	if (m_x11Window != nullptr)
	{
		const NLS::Platform::WindowState state = m_x11Window->QueryState();
		clientWidth = state.clientWidth;
		clientHeight = state.clientHeight;
	}
#elif defined(__APPLE__)
	if (m_cocoaWindow != nullptr)
	{
		const NLS::Platform::CocoaWindow::WindowState state = m_cocoaWindow->QueryState();
		clientWidth = state.clientWidth;
		clientHeight = state.clientHeight;
	}
#endif

	if (clientWidth == 0u || clientHeight == 0u)
	{
		// Fall back to the settled size: the window may not have been laid out yet, and computing
		// against a zero client area would produce an invalid letterbox.
		clientWidth = width;
		clientHeight = height;
	}

	m_letterbox = Letterbox::Compute(m_requestedResolution, clientWidth, clientHeight);
	return appliedExactly;
}

void NLS::Windowing::Window::RefreshDerivedDisplayState()
{
	// Called when the display configuration changed (WM_DISPLAYCHANGE). Only state this class can
	// re-derive correctly on its own is touched; deciding whether to switch modes belongs to the host.

	// 1. The letterbox describes where the image sits inside the CURRENT client area. A monitor that
	//    was unplugged or re-moded can leave that area differently shaped, and the cached value would
	//    still describe the old one. Recompute from the live client rect, the same way
	//    SetDisplayMode does at :705.
	uint32_t clientWidth = 0u;
	uint32_t clientHeight = 0u;
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		RECT client{};
		if (GetClientRect(hwnd, &client) != 0)
		{
			clientWidth = static_cast<uint32_t>(client.right - client.left);
			clientHeight = static_cast<uint32_t>(client.bottom - client.top);
		}
	}
#endif
	if (clientWidth > 0u && clientHeight > 0u)
		m_letterbox = Letterbox::Compute(m_requestedResolution, clientWidth, clientHeight);

	// 2. A monitor chosen through SetupDisplay can disappear. Keeping a stale index would make
	//    SetupDisplay keep failing and SetDisplayMode keep re-applying an index that no longer
	//    resolves, so validate it against the new list and drop it when it is gone.
	if (m_selectedDisplayIndex >= 0)
	{
		const std::vector<DisplayInfo> displays = EnumerateDisplays();
		if (static_cast<size_t>(m_selectedDisplayIndex) >= displays.size() ||
			!displays[static_cast<size_t>(m_selectedDisplayIndex)].IsValid())
			m_selectedDisplayIndex = -1;
	}
}

NLS::Windowing::DisplayModes NLS::Windowing::Window::QueryCurrentDisplayModes() const
{
	DisplayModes modes;
	if (void* handle = GetNativeWindowHandle())
	{
#ifdef _WIN32
		// An injected manager wins, so a test can drive this with a fake display list; otherwise
		// the real backend is used and production behaviour is unchanged.
		NLS::Platform::Win32DisplayManager defaultManager;
		const DisplayManager& manager = m_displayManager != nullptr
			? *m_displayManager : static_cast<const DisplayManager&>(defaultManager);
		// The display the window is on, not the primary: a fullscreen request applies to the monitor
		// the user has the window on, and its mode list is what can be honoured.
		const DisplayInfo display = manager.GetDisplayForWindow(handle);
		if (display.IsValid())
			modes = manager.QueryDisplayModes(display.nativeHandle);
#elif defined(__linux__)
		// XRandR reports each output's accepted modes, so the list is available; the previous comment
		// here claimed X11 could not expose one, which described the missing implementation rather than
		// the platform. X11DisplayManager reads it, and an injected manager still wins so a test can
		// drive this with a fake list.
		const NLS::Platform::X11DisplayManager defaultManager;
		const DisplayManager& manager = m_displayManager != nullptr
			? *m_displayManager : static_cast<const DisplayManager&>(defaultManager);
		// The display the window is on, not the primary: a fullscreen request applies to the monitor the
		// user has the window on, and that monitor's mode list is the one that can be honoured.
		const DisplayInfo display = manager.GetDisplayForWindow(handle);
		if (display.IsValid())
			modes = manager.QueryDisplayModes(display.nativeHandle);
#elif defined(__APPLE__)
		// macOS DOES expose per-display mode lists -- CGDisplayCopyAllDisplayModes, which the
		// PlatformDependent/OSX/ScreenManagerOSX.cpp uses at :184. The previous comment here claimed
		// otherwise, which described the missing implementation rather than the platform (the same
		// mistake the Linux branch carried until stage 7 fixed it).
		//
		// Unverified: CocoaDisplayManager has never been compiled or run.
		const NLS::Platform::CocoaDisplayManager defaultManager;
		const DisplayManager& manager = m_displayManager != nullptr
			? *m_displayManager : static_cast<const DisplayManager&>(defaultManager);
		// The display the window is on, not the primary: a fullscreen request applies to the monitor
		// the user has the window on, and that monitor's mode list is the one that can be honoured.
		const DisplayInfo display = manager.GetDisplayForWindow(handle);
		if (display.IsValid())
			modes = manager.QueryDisplayModes(display.nativeHandle);
#endif
	}
	return modes;
}

bool NLS::Windowing::Window::SetupDisplay(const int32_t p_displayIndex)
{
	if (p_displayIndex < 0)
		return false;

	const std::vector<DisplayInfo> displays = EnumerateDisplays();
	// A stale index is a caller error worth reporting: the list it picked from may predate a monitor
	// being unplugged, and silently doing nothing would look like the window refusing to move.
	if (static_cast<size_t>(p_displayIndex) >= displays.size())
		return false;

	const DisplayInfo& target = displays[static_cast<size_t>(p_displayIndex)];
	if (!target.IsValid())
		return false;

	m_selectedDisplayIndex = p_displayIndex;

	// A window that is actually covering its monitor already sits on it, and the fullscreen
	// transition owns the geometry while it runs, so moving it here would fight that. The recorded
	// choice is applied by the next SetDisplayMode instead.
	//
	// The test is NOT IsFullscreen(): that reports m_fullscreen, which the constructor sets from
	// IsModeFullscreen(). FullscreenMode::Invalid counts as fullscreen there (FullscreenMode.h:49-50,
	// deliberately, so an unset mode does not silently shrink the window), so a freshly created
	// window with default settings reports IsFullscreen() == true while being an ordinary window.
	// Gating on it disabled SetupDisplay for exactly the case it exists for: choosing a monitor
	// before ever going fullscreen.
	//
	// Only skip the move when a real fullscreen arrangement exists. Deriving that from m_fullscreen or
	// m_displayMode is what went wrong twice: m_fullscreen is true for a default window (Invalid counts
	// as fullscreen), and m_displayMode stays at its member initialiser (Windowed) for a default window
	// because the constructor skips SetDisplayMode entirely (Window.cpp:110-114). So the arrangement is
	// recorded as its own flag by the only code that establishes one.
	if (m_fullscreenArrangementEstablished)
		return true;

	// Centre in the work area rather than the bounds: bounds include the taskbar, and the work area is
	// the part a decorated window may legally occupy.
	const MonitorRect& work = target.workArea.IsValid() ? target.workArea : target.bounds;
	const Maths::Vector2 clientSize = GetSize();
	const int32_t x = work.left + (work.Width() - static_cast<int32_t>(clientSize.x)) / 2;
	const int32_t y = work.top + (work.Height() - static_cast<int32_t>(clientSize.y)) / 2;
	SetPosition(static_cast<int16_t>(x), static_cast<int16_t>(y));
	return true;
}

std::vector<NLS::Windowing::DisplayInfo> NLS::Windowing::Window::EnumerateDisplays() const
{
	// An injected manager wins on every platform, so a test can supply a fake display list without a
	// second monitor (or any monitor at all). Same precedence as QueryCurrentDisplayModes.
	const DisplayManager* manager = m_displayManager;
#ifdef _WIN32
	const NLS::Platform::Win32DisplayManager defaultManager;
	if (manager == nullptr)
		manager = &defaultManager;
#elif defined(__linux__)
	const NLS::Platform::X11DisplayManager defaultManager;
	if (manager == nullptr)
		manager = &defaultManager;
#elif defined(__APPLE__)
	// Unverified: CocoaDisplayManager has never been compiled or run (see its header). The wiring is
	// the same shape as the other platforms so the macOS CI job exercises it directly.
	const NLS::Platform::CocoaDisplayManager defaultManager;
	if (manager == nullptr)
		manager = &defaultManager;
#endif
	return manager->EnumerateDisplays();
}

void NLS::Windowing::Window::ToggleFullscreen()
{
	if (m_isChild)
		return;
	SetFullscreen(!m_fullscreen);
}

bool NLS::Windowing::Window::IsFullscreen() const
{
	return m_fullscreen;
}

bool NLS::Windowing::Window::IsHidden() const
{
#ifdef _WIN32
	// S1: query Win32 directly through the HWND the window owns.
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
		return IsWindowVisible(hwnd) == FALSE;
	return true;
#elif defined(__linux__)
	// Linux: the X11 backend's state query answers this.
	return m_x11Window ? !m_x11Window->QueryState().visible : false;
#elif defined(__APPLE__)
	// Linux: the X11 backend's state query answers this.
	return m_cocoaWindow ? !m_cocoaWindow->QueryState().visible : false;
#endif
}

bool NLS::Windowing::Window::IsVisible() const
{
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
		return IsWindowVisible(hwnd) != FALSE;
	return false;
#elif defined(__linux__)
	return m_x11Window ? m_x11Window->QueryState().visible : false;
#elif defined(__APPLE__)
	return m_cocoaWindow ? m_cocoaWindow->QueryState().visible : false;
#endif
}

bool NLS::Windowing::Window::IsMaximized() const
{
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
		return IsZoomed(hwnd) != FALSE;
	return false;
#elif defined(__linux__)
	return m_x11Window ? m_x11Window->QueryState().maximized : false;
#elif defined(__APPLE__)
	return m_cocoaWindow ? m_cocoaWindow->QueryState().maximized : false;
#endif
}

bool NLS::Windowing::Window::IsMinimized() const
{
#ifdef _WIN32
	// S1 also fixes a latent bug: the old answer meant "is NOT maximised", so a restored normal
	// window reported itself minimised. IsIconic is the actual question.
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
		return IsIconic(hwnd) != FALSE;
	return false;
#elif defined(__linux__)
	return m_x11Window ? !m_x11Window->QueryState().maximized : true;
#elif defined(__APPLE__)
	return m_cocoaWindow ? !m_cocoaWindow->QueryState().maximized : true;
#endif
}

bool NLS::Windowing::Window::IsFocused() const
{
#ifdef _WIN32
    if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
    {
        if ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) != 0)
            return GetFocus() == hwnd;
        return GetForegroundWindow() == hwnd;
    }
    return false;
#elif defined(__linux__)
	return m_x11Window ? m_x11Window->QueryState().focused : false;
#elif defined(__APPLE__)
	return m_cocoaWindow ? m_cocoaWindow->QueryState().focused : false;
#endif
}

bool NLS::Windowing::Window::IsResizable() const
{
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
		return (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_THICKFRAME) != 0;
	return false;
#elif defined(__linux__)
	return m_x11Window ? m_x11Window->QueryState().resizable : false;
#elif defined(__APPLE__)
	return m_cocoaWindow ? m_cocoaWindow->QueryState().resizable : false;
#endif
}

bool NLS::Windowing::Window::IsNativeResizeInProgress() const
{
#ifdef _WIN32
    return m_nativeResizeInProgress;
#else
    return false;
#endif
}

bool NLS::Windowing::Window::IsDecorated() const
{
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
		return (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) != 0;
	return false;
#elif defined(__linux__)
	return m_x11Window ? m_x11Window->QueryState().decorated : false;
#elif defined(__APPLE__)
	return m_cocoaWindow ? m_cocoaWindow->QueryState().decorated : false;
#endif
}

void NLS::Windowing::Window::SetDecorated(const bool p_decorated)
{
	if (m_isChild)
		return;
	m_isDecorated = p_decorated;
#ifdef _WIN32
	// Win32 does not apply a style change until SetWindowPos forces the non-client area to be
	// recomputed, and the frame's thickness is part of the client-to-window delta. The backend owns
	// that pair so the client area stays put -- see Win32Window::SetDecorated.
	if (m_win32Window)
		m_win32Window->SetDecorated(p_decorated);
#else
	// X11 and Cocoa backends do not expose a runtime decoration change. On X11 it would mean asking
	// the window manager to re-apply _MOTIF_WM_HINTS and waiting for a configure event; on macOS it
	// would mean swapping the NSWindow style mask. Neither is implemented, so the member is updated
	// but the window keeps its frame -- rather than silently claiming a change that did not happen,
	// a caller on those platforms gets IsDecorated() reporting the truth from the window.
	(void)p_decorated;
#endif
}

void NLS::Windowing::Window::SetResizable(const bool p_resizable)
{
	if (m_isChild)
		return;
	// IsResizable() reads the live style on Win32, so this only has to forward. Tracking it in a
	// member would risk the member disagreeing with the window after a system change.
#ifdef _WIN32
	if (m_win32Window)
		m_win32Window->SetResizable(p_resizable);
#else
	// Not supported by the X11 or Cocoa backends; see SetDecorated above.
	(void)p_resizable;
#endif
}

void NLS::Windowing::Window::MakeCurrentContext() const
{
#ifdef _WIN32
	// S1: legacy OpenGL API. No Windows target creates an OpenGL context, so there is nothing to make
	// current. There is no windowing library left to call into here.
#elif defined(__linux__)
	// Linux mirror of the Windows comment: no Linux target creates an OpenGL context, so there is
	// nothing to make current. The explicit RHI backends own presentation.
#elif defined(__APPLE__)
	// Linux mirror of the Windows comment: no Linux target creates an OpenGL context, so there is
	// nothing to make current. The explicit RHI backends own presentation.
#endif
}

void NLS::Windowing::Window::SwapBuffers() const
{
	NLS_ASSERT(m_clientAPI == WindowClientAPI::OpenGL,
		"Window::SwapBuffers() is a legacy OpenGL-only path. Use Render::Context::Driver::PresentSwapchain() for explicit backends.");
}

void NLS::Windowing::Window::SetCursorMode(Cursor::ECursorMode p_cursorMode)
{
	m_cursorMode = p_cursorMode;
#ifdef _WIN32
	// S1: the three modes map to distinct Win32 mechanisms (clip + hide + centre).
	NLS::Platform::CursorVisibility visibility = NLS::Platform::CursorVisibility::Normal;
	switch (p_cursorMode)
	{
	case Cursor::ECursorMode::DISABLED: visibility = NLS::Platform::CursorVisibility::Disabled; break;
	case Cursor::ECursorMode::HIDDEN:   visibility = NLS::Platform::CursorVisibility::Hidden;   break;
	default:                            visibility = NLS::Platform::CursorVisibility::Normal;   break;
	}
	NLS::Platform::ApplyCursorMode(GetNativeWindowHandle(), visibility);
#elif defined(__linux__)
	// X11 has no "cursor mode" as such: hiding means defining an invisible cursor, and disabling
	// additionally grabs the pointer so it cannot leave the window. HIDDEN hides without the grab,
	// matching the Win32 split.
	const bool hidden = p_cursorMode != Cursor::ECursorMode::NORMAL;
	NLS::Platform::ApplyCursorMode(GetNativeWindowHandle(), static_cast<int>(p_cursorMode), hidden);
#elif defined(__APPLE__)
	// X11 has no "cursor mode" as such: hiding means defining an invisible cursor, and disabling
	// additionally grabs the pointer so it cannot leave the window. HIDDEN hides without the grab,
	// matching the Win32 split.
	const bool hidden = p_cursorMode != Cursor::ECursorMode::NORMAL;
	NLS::Platform::ApplyCursorMode(GetNativeWindowHandle(), static_cast<int>(p_cursorMode), hidden);
#endif
}

void NLS::Windowing::Window::SetCursorShape(Cursor::ECursorShape p_cursorShape)
{
	m_cursorShape = p_cursorShape;
#ifdef _WIN32
	// S1: apply the cursor through the native backend. Device hands back a tagged handle whose kind
	// decides whether it may be destroyed, which keeps the system-shared standard cursors intact.
	const NLS::Platform::CursorHandle cursor = m_device.GetCursorInstance(p_cursorShape);
	NLS::Platform::ApplyCursor(GetNativeWindowHandle(), cursor);
	// Record it so WM_SETCURSOR can put it back: Windows resets the cursor to the class default on
	// every pointer move, which would otherwise undo this on the next mouse motion.
	if (m_win32Window)
		m_win32Window->SetActiveCursor(cursor.handle);
#elif defined(__linux__)
	// Linux mirror: the X11 handle is tagged the same way (font cursors are server-owned, image
	// cursors are process-owned), and ApplyCursor resets to the window default for an invalid one.
	NLS::Platform::ApplyCursor(GetNativeWindowHandle(), m_device.GetCursorInstance(p_cursorShape));
#elif defined(__APPLE__)
	// Linux mirror: the X11 handle is tagged the same way (font cursors are server-owned, image
	// cursors are process-owned), and ApplyCursor resets to the window default for an invalid one.
	NLS::Platform::ApplyCursor(GetNativeWindowHandle(), m_device.GetCursorInstance(p_cursorShape));
#endif
}

void NLS::Windowing::Window::SetCursorPosition(int16_t p_x, int16_t p_y)
{
    m_infiniteCursorWrapState.SeedCursorPosition(static_cast<double>(p_x), static_cast<double>(p_y));
    WarpCursor(p_x, p_y);
}

void NLS::Windowing::Window::WarpCursor(double x, double y)
{
    m_pointerWarpX = x;
    m_pointerWarpY = y;
    m_pendingPointerWarp = true;
    m_warpingPointer = true;
#ifdef _WIN32
    // S1: SetCursorPos takes SCREEN coordinates while this API takes CLIENT coordinates, so the
    // conversion is what keeps a warp to (10,10) landing at the client origin.
    if (HWND warpHwnd = static_cast<HWND>(GetNativeWindowHandle()))
    {
        POINT pt{ static_cast<LONG>(x), static_cast<LONG>(y) };
        ClientToScreen(warpHwnd, &pt);
        SetCursorPos(pt.x, pt.y);
    }
#elif defined(__linux__)
	if (m_x11Window) m_x11Window->WarpPointer(x, y);
#elif defined(__APPLE__)
	if (m_cocoaWindow) m_cocoaWindow->WarpPointer(x, y);
#endif
    m_warpingPointer = false;
    // Some platforms do not send a callback for a programmatic warp.
    // Keep the device snapshot current without manufacturing relative movement.
    if (m_pendingPointerWarp)
    {
        WindowInputEvent event;
        event.type = WindowInputEventType::PointerMove;
        event.x = x;
        event.y = y;
        event.pointerWarp = true;
        PublishInputEvent(event);
    }
}

void NLS::Windowing::Window::SetInfiniteCursorWrapEnabled(bool p_enabled)
{
    const bool wasEnabled = m_infiniteCursorWrapState.IsEnabled();
    m_infiniteCursorWrapState.SetEnabled(p_enabled);
    if (!p_enabled || wasEnabled || GetNativeWindowHandle() == nullptr)
        return;

    double x = 0.0;
    double y = 0.0;
#ifdef _WIN32
    if (HWND wrapHwnd = static_cast<HWND>(GetNativeWindowHandle()))
    {
        POINT pt{};
        GetCursorPos(&pt);
        ScreenToClient(wrapHwnd, &pt);
        x = pt.x;
        y = pt.y;
    }
#elif defined(__linux__)
	if (m_x11Window)
	{
		// X11 answers the pointer position relative to the window's client origin.
		m_x11Window->QueryPointer(x, y);
	}
#elif defined(__APPLE__)
	if (m_cocoaWindow)
	{
		// X11 answers the pointer position relative to the window's client origin.
		m_cocoaWindow->QueryPointer(x, y);
	}
#endif
    m_infiniteCursorWrapState.SeedCursorPosition(x, y);
}

bool NLS::Windowing::Window::IsInfiniteCursorWrapEnabled() const
{
    return m_infiniteCursorWrapState.IsEnabled();
}

NLS::Maths::Vector2 NLS::Windowing::Window::PollInfiniteCursorWrap()
{
    m_infiniteCursorWrapState.BeginFrame();

    if (!m_infiniteCursorWrapState.IsEnabled() || GetNativeWindowHandle() == nullptr || !IsFocused())
        return {};

    int width = 0;
    int height = 0;
#ifdef _WIN32
    if (HWND wrapSizeHwnd = static_cast<HWND>(GetNativeWindowHandle()))
    {
        RECT wr{};
        GetClientRect(wrapSizeHwnd, &wr);
        width = wr.right - wr.left;
        height = wr.bottom - wr.top;
    }
#elif defined(__linux__)
	// Linux: the X11 backend reports the client size; there is no separate framebuffer size on X11.
	if (m_x11Window)
	{
		const NLS::Platform::WindowState state = m_x11Window->QueryState();
		width = static_cast<int>(state.clientWidth);
		height = static_cast<int>(state.clientHeight);
	}
#elif defined(__APPLE__)
	// Linux: the X11 backend reports the client size; there is no separate framebuffer size on X11.
	if (m_cocoaWindow)
	{
		const NLS::Platform::WindowState state = m_cocoaWindow->QueryState();
		width = static_cast<int>(state.clientWidth);
		height = static_cast<int>(state.clientHeight);
	}
#endif
    if (width <= 2 || height <= 2)
        return {};

    // Cursor callbacks can stop updating once the OS clamps at the display edge,
    // so poll the current cursor position here before evaluating wrap state.
    double x = 0.0;
    double y = 0.0;
#ifdef _WIN32
    if (HWND wrapHwnd = static_cast<HWND>(GetNativeWindowHandle()))
    {
        POINT pt{};
        GetCursorPos(&pt);
        ScreenToClient(wrapHwnd, &pt);
        x = pt.x;
        y = pt.y;
    }
#elif defined(__linux__)
	if (m_x11Window)
	{
		// X11 answers the pointer position relative to the window's client origin.
		m_x11Window->QueryPointer(x, y);
	}
#elif defined(__APPLE__)
	if (m_cocoaWindow)
	{
		// X11 answers the pointer position relative to the window's client origin.
		m_cocoaWindow->QueryPointer(x, y);
	}
#endif
    m_infiniteCursorWrapState.SeedCursorPosition(x, y);

    const auto wrapRequest = m_infiniteCursorWrapState.Evaluate(
        Maths::Vector2(static_cast<float>(width), static_cast<float>(height)),
        true);
    if (!wrapRequest.has_value())
        return {};

    WarpCursor(wrapRequest->targetPosition.x, wrapRequest->targetPosition.y);

    return wrapRequest->compensation;
}

void NLS::Windowing::Window::SetTitle(const std::string& p_title)
{
	m_title = p_title;
#ifdef _WIN32
	// S1: Win32 takes UTF-16; the engine stores UTF-8. Converting here keeps the public API unchanged.
	HWND hwnd = static_cast<HWND>(GetNativeWindowHandle());
	if (hwnd != nullptr)
	{
		const int wideLength = MultiByteToWideChar(CP_UTF8, 0, p_title.c_str(),
			static_cast<int>(p_title.size()), nullptr, 0);
		if (wideLength > 0)
		{
			std::wstring wide(static_cast<size_t>(wideLength), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, p_title.c_str(), static_cast<int>(p_title.size()),
				wide.data(), wideLength);
			SetWindowTextW(hwnd, wide.c_str());
		}
		else
		{
			SetWindowTextW(hwnd, L"");
		}
	}
#elif defined(__linux__)
	if (m_x11Window) m_x11Window->SetTitle(p_title);
#elif defined(__APPLE__)
	if (m_cocoaWindow) m_cocoaWindow->SetTitle(p_title);
#endif
}

bool NLS::Windowing::Window::SetBorderColor(const Maths::Color& p_color)
{
#ifdef _WIN32
	const auto channel = [](const float value)
	{
		return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
	};
	return m_win32Window && m_win32Window->SetBorderColor(
		channel(p_color.r), channel(p_color.g), channel(p_color.b));
#else
	(void)p_color;
	return false;
#endif
}

bool NLS::Windowing::Window::SetTitleBarColors(const Maths::Color& p_background,
    const Maths::Color& p_foreground)
{
#ifdef _WIN32
	const auto channel = [](const float value)
	{
		return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
	};
	return m_win32Window && m_win32Window->SetTitleBarColors(
		channel(p_background.r), channel(p_background.g), channel(p_background.b),
		channel(p_foreground.r), channel(p_foreground.g), channel(p_foreground.b));
#else
	(void)p_background;
	(void)p_foreground;
	return false;
#endif
}

void NLS::Windowing::Window::SetRefreshRate(int32_t p_refreshRate)
{
	m_refreshRate = p_refreshRate;
}

std::string NLS::Windowing::Window::GetTitle() const
{
	return m_title;
}

NLS::Maths::Vector4 NLS::Windowing::Window::GetSafeArea() const
{
	// The desktop implementation is exactly this: the whole surface is safe
	// (Runtime/Graphics/ScreenManager.cpp:262-265). Mobile backends override it where the hardware
	// cuts the surface; there is no such hardware on a desktop window.
	//
	// Returned as (x, y, width, height) in client pixels, origin at the client area's top-left. Callers
	// that need the bottom-right corner compute x + width / y + height, which is the same convention
	// Letterbox and MonitorRect use (exclusive right/bottom bounds are only an internal detail there).
	const Maths::Vector2 size = GetSize();
	return Maths::Vector4{ 0.0f, 0.0f, size.x, size.y };
}

NLS::Maths::Vector2 NLS::Windowing::Window::GetSize() const
{
#ifdef _WIN32
    if (m_nativeResizeInProgress || m_dispatchingNativeResizeRefresh)
    {
        if (const auto nativeSize = TryGetNativeClientSize(GetNativeWindowHandle()); nativeSize.has_value())
            return nativeSize.value();
    }
#endif
#ifdef _WIN32
	// S1: the client area, not the outer frame.
	if (HWND sizeHwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		RECT r{};
		GetClientRect(sizeHwnd, &r);
		return NLS::Maths::Vector2(static_cast<int16_t>(r.right - r.left),
			static_cast<int16_t>(r.bottom - r.top));
	}
	return {};
#elif defined(__linux__)
	// Linux: the X11 backend reports the client size directly; on X11 there is no separate
	// framebuffer size, so this and GetFramebufferSize agree.
	if (m_x11Window)
	{
		const NLS::Platform::WindowState state = m_x11Window->QueryState();
		return NLS::Maths::Vector2(static_cast<int16_t>(state.clientWidth),
			static_cast<int16_t>(state.clientHeight));
	}
	return {};
#elif defined(__APPLE__)
	// Linux: the X11 backend reports the client size directly; on X11 there is no separate
	// framebuffer size, so this and GetFramebufferSize agree.
	if (m_cocoaWindow)
	{
		const NLS::Platform::WindowState state = m_cocoaWindow->QueryState();
		return NLS::Maths::Vector2(static_cast<int16_t>(state.clientWidth),
			static_cast<int16_t>(state.clientHeight));
	}
	return {};
#endif
}

NLS::Maths::Vector2 NLS::Windowing::Window::GetMinimumSize() const
{
	return m_minimumSize;
}

NLS::Maths::Vector2 NLS::Windowing::Window::GetMaximumSize() const
{
	return m_maximumSize;
}

NLS::Maths::Vector2 NLS::Windowing::Window::GetPosition() const
{
#ifdef _WIN32
	if (m_isChild && m_win32Window)
	{
		const NLS::Platform::WindowState state = m_win32Window->QueryState();
		return { static_cast<float>(state.positionX), static_cast<float>(state.positionY) };
	}
	// S1: outer window position.
	if (HWND posHwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		RECT wr{};
		GetWindowRect(posHwnd, &wr);
		return NLS::Maths::Vector2(static_cast<int16_t>(wr.left), static_cast<int16_t>(wr.top));
	}
	return {};
#elif defined(__linux__)
	// Linux: X11 attributes report the window's own position, which is the same meaning.
	if (m_x11Window)
	{
		const NLS::Platform::WindowState state = m_x11Window->QueryState();
		return NLS::Maths::Vector2(static_cast<int16_t>(state.positionX),
			static_cast<int16_t>(state.positionY));
	}
	return {};
#elif defined(__APPLE__)
	// Linux: X11 attributes report the window's own position, which is the same meaning.
	if (m_cocoaWindow)
	{
		const NLS::Platform::WindowState state = m_cocoaWindow->QueryState();
		return NLS::Maths::Vector2(static_cast<int16_t>(state.positionX),
			static_cast<int16_t>(state.positionY));
	}
	return {};
#endif
}

NLS::Maths::Vector2 NLS::Windowing::Window::GetClientOriginOnScreen() const
{
#ifdef _WIN32
	if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		POINT origin{};
		if (ClientToScreen(hwnd, &origin))
			return { static_cast<float>(origin.x), static_cast<float>(origin.y) };
	}
#elif defined(__linux__)
	if (m_x11Window)
	{
		int32_t x = 0;
		int32_t y = 0;
		if (m_x11Window->GetClientOriginOnScreen(x, y))
			return { static_cast<float>(x), static_cast<float>(y) };
	}
#elif defined(__APPLE__)
	if (m_cocoaWindow)
	{
		int32_t x = 0;
		int32_t y = 0;
		if (m_cocoaWindow->GetClientOriginOnScreen(x, y))
			return { static_cast<float>(x), static_cast<float>(y) };
	}
#endif
	return GetPosition();
}

NLS::Maths::Vector2 NLS::Windowing::Window::GetFramebufferSize() const
{
#ifdef _WIN32
    if (m_nativeResizeInProgress || m_dispatchingNativeResizeRefresh)
    {
        if (const auto nativeSize = TryGetNativeClientSize(GetNativeWindowHandle()); nativeSize.has_value())
            return nativeSize.value();
    }
#endif
#ifdef _WIN32
	// S1: on a per-monitor-DPI-aware process the client rect IS the framebuffer rect.
	if (HWND fbHwnd = static_cast<HWND>(GetNativeWindowHandle()))
	{
		RECT r{};
		GetClientRect(fbHwnd, &r);
		return NLS::Maths::Vector2(static_cast<uint16_t>(r.right - r.left),
			static_cast<uint16_t>(r.bottom - r.top));
	}
	return {};
#elif defined(__linux__)
	// Linux: X11 has no framebuffer/client split (the compositor may scale, but the engine does not
	// request that), so the reported framebuffer size equals the client size.
	if (m_x11Window)
	{
		const NLS::Platform::WindowState state = m_x11Window->QueryState();
		return NLS::Maths::Vector2(static_cast<uint16_t>(state.framebufferWidth),
			static_cast<uint16_t>(state.framebufferHeight));
	}
	return {};
#elif defined(__APPLE__)
	// Linux: X11 has no framebuffer/client split (the compositor may scale, but the engine does not
	// request that), so the reported framebuffer size equals the client size.
	if (m_cocoaWindow)
	{
		const NLS::Platform::WindowState state = m_cocoaWindow->QueryState();
		return NLS::Maths::Vector2(static_cast<uint16_t>(state.framebufferWidth),
			static_cast<uint16_t>(state.framebufferHeight));
	}
	return {};
#endif
}

NLS::Cursor::ECursorMode NLS::Windowing::Window::GetCursorMode() const
{
	return m_cursorMode;
}

NLS::Cursor::ECursorShape NLS::Windowing::Window::GetCursorShape() const
{
	return m_cursorShape;
}

int32_t NLS::Windowing::Window::GetRefreshRate() const
{
	return m_refreshRate;
}


void* NLS::Windowing::Window::GetNativeWindowHandle() const
{
#ifdef _WIN32
	// S1: the HWND now comes from the native backend, which owns window creation on this platform.
	//
	// NOTE: this function must never call itself. An earlier bulk edit replaced the backend call with a
	// self-call, which made every GetNativeWindowHandle() recurse until the stack ran out -- the
	// "hang" that took several rounds to trace.
	return m_win32Window ? m_win32Window->GetNativeHandle() : nullptr;
#elif defined(__linux__)
	// The X11 Window id (an XID). vkCreateXlibSurfaceKHR pairs it with the shared Display.
	return m_x11Window ? m_x11Window->GetNativeHandle() : nullptr;
#elif defined(__APPLE__)
	// The content NSView, not the NSWindow: the Metal backend attaches a CAMetalLayer to the view.
	// Returned as an opaque pointer, so this file needs no AppKit header.
	return m_cocoaWindow ? m_cocoaWindow->GetNativeHandle() : nullptr;
#endif
}

void NLS::Windowing::Window::NotifyExclusiveFullscreenResult(const bool active)
{
	m_exclusiveFullscreenActive = active;
	// A refused switch must stop advertising the request: the caller keeps the borderless form,
	// and a later frame that still saw the flag would forward the same doomed request again.
	if (!active)
		m_exclusiveFullscreenRequested = false;
}

float NLS::Windowing::Window::GetDpiScale() const
{
	// The platform backends each answer this from their own monitor query. The value is deliberately
	// not cached: a window dragged between monitors has a different scale on each one, and a cached
	// answer is how a UI ends up laid out for the previous monitor.
#ifdef _WIN32
	const float scale = m_win32Window ? m_win32Window->GetMonitorDpiScale() : 1.0f;
#elif defined(__linux__)
	// X11 and Cocoa expose the scale as a free function rather than a member: neither backend owns a
	// per-window DPI concept, they read the primary monitor's scale.
	const float scale = m_x11Window ? NLS::Platform::GetPrimaryMonitorDpiScale() : 1.0f;
#elif defined(__APPLE__)
	const float scale = m_cocoaWindow ? NLS::Platform::GetPrimaryMonitorDpiScale() : 1.0f;
#else
	const float scale = 1.0f;
#endif
	// A platform that cannot report a scale returns 0 or a negative. Reporting 1.0 keeps every caller
	// from having to special-case it; the alternative is each consumer writing its own "or 1.0".
	return scale > 0.0f ? scale : 1.0f;
}

bool NLS::Windowing::Window::SetClipboardText(const std::string_view text) const
{
#ifdef _WIN32
    const auto hwnd = static_cast<HWND>(GetNativeWindowHandle());
    if (hwnd == nullptr || !OpenClipboard(hwnd))
        return false;
    EmptyClipboard();

    const int wideLength = WideCharToMultiByte(CP_UTF8, 0, nullptr, 0, nullptr, 0, nullptr, nullptr);
    (void)wideLength;
    std::wstring wide;
    if (!text.empty())
    {
        wide.resize(text.size());
        const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
            wide.data(), static_cast<int>(wide.size()));
        if (count <= 0)
        {
            CloseClipboard();
            return false;
        }
        wide.resize(static_cast<size_t>(count));
    }
    const SIZE_T bytes = (wide.size() + 1u) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory == nullptr)
    {
        CloseClipboard();
        return false;
    }
    auto* data = static_cast<wchar_t*>(GlobalLock(memory));
    if (data == nullptr)
    {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }
    std::copy(wide.begin(), wide.end(), data);
    data[wide.size()] = L'\0';
    GlobalUnlock(memory);
    const bool succeeded = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
    if (!succeeded)
        GlobalFree(memory);
    CloseClipboard();
    return succeeded;
#else
    (void)text;
    return false;
#endif
}

std::string NLS::Windowing::Window::GetClipboardText() const
{
#ifdef _WIN32
    const auto hwnd = static_cast<HWND>(GetNativeWindowHandle());
    if (hwnd == nullptr || !OpenClipboard(hwnd))
        return {};
    std::string result;
    if (const HANDLE handle = GetClipboardData(CF_UNICODETEXT); handle != nullptr)
    {
        const auto* wide = static_cast<const wchar_t*>(GlobalLock(handle));
        if (wide != nullptr)
        {
            const int length = static_cast<int>(wcslen(wide));
            result.resize(static_cast<size_t>(length) * 4u + 1u);
            const int count = WideCharToMultiByte(CP_UTF8, 0, wide, length,
                result.data(), static_cast<int>(result.size()), nullptr, nullptr);
            if (count > 0)
                result.resize(static_cast<size_t>(count));
            else
                result.clear();
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    return result;
#else
    return {};
#endif
}

void NLS::Windowing::Window::ShowConsole(bool state)
{
#ifdef _WIN32
    HWND consoleWindow = GetConsoleWindow();

    ShowWindow(consoleWindow, state ? SW_RESTORE : SW_HIDE);

	Focus();
#endif
}

void NLS::Windowing::Window::CreateNativeWindow(const WindowSettings& p_windowSettings)
{
#ifdef _WIN32
	// S1: create the HWND through the native backend.
	//
	// WindowCreateParams carries every hint that has a Win32 meaning. The ones with none
	// (GL version, profile, samples, forward-compat) configure an OpenGL context, and no Windows entry
	// point requests one -- Editor/Game/Launcher all force WindowClientAPI::NoAPI because rendering
	// goes through DX12 with an explicit swapchain.
	NLS::Platform::WindowCreateParams params;
	params.title = m_title;
	params.width = static_cast<uint32_t>(m_size.x);
	params.height = static_cast<uint32_t>(m_size.y);
	params.resizable = p_windowSettings.resizable;
	params.decorated = p_windowSettings.decorated;
	params.visible = p_windowSettings.visible;
	params.maximized = p_windowSettings.maximized;
	params.minimized = false;
	params.minimumWidth = static_cast<int16_t>(m_minimumSize.x);
	params.minimumHeight = static_cast<int16_t>(m_minimumSize.y);
	params.maximumWidth = static_cast<int16_t>(m_maximumSize.x);
	params.maximumHeight = static_cast<int16_t>(m_maximumSize.y);
	params.parentHandle = p_windowSettings.parentNativeHandle;
	params.ownerHandle = p_windowSettings.ownerNativeHandle;
    params.focusOnCreate = p_windowSettings.focused;
    params.child = p_windowSettings.child;
	// -1 centres the window on the primary monitor.
	params.x = -1;
	params.y = -1;

	m_win32Window = std::make_unique<NLS::Platform::Win32Window>();
	unsigned long createError = 0u;
	if (!m_win32Window->Create(params, &createError))
	{
		m_win32Window.reset();
		throw std::runtime_error("Failed to create Win32 window, error=" +
			std::to_string(createError) + " title='" + m_title + "' child=" +
			(p_windowSettings.child ? "1" : "0") + " parent=" +
			std::to_string(reinterpret_cast<uintptr_t>(p_windowSettings.parentNativeHandle)) +
			" owner=" +
			std::to_string(reinterpret_cast<uintptr_t>(p_windowSettings.ownerNativeHandle)));
	}


	// The native backend has its own procedure; the engine's HandleNativeWindowMessage still has to
	// run on top of it for input routing and the size-limit handler, so install ours now. The later
	// call from PlatformInputBackend is idempotent.
	InstallNativeWindowProc();
	return;
#elif defined(__linux__)
	// Linux mirror of the Windows branch above: the engine's X11 backend creates the window, so
	// This arm builds the window from the backend's own parameters.
	NLS::Platform::WindowCreateParams params;
	params.title = m_title;
	params.width = static_cast<uint32_t>(m_size.x);
	params.height = static_cast<uint32_t>(m_size.y);
	params.resizable = p_windowSettings.resizable;
	params.decorated = p_windowSettings.decorated;
	params.visible = p_windowSettings.visible;
	params.maximized = p_windowSettings.maximized;
	params.minimized = false;
	params.minimumWidth = static_cast<int16_t>(m_minimumSize.x);
	params.minimumHeight = static_cast<int16_t>(m_minimumSize.y);
	params.maximumWidth = static_cast<int16_t>(m_maximumSize.x);
	params.maximumHeight = static_cast<int16_t>(m_maximumSize.y);
	// -1 centres the window on the primary monitor.
	params.x = -1;
	params.y = -1;

	m_x11Window = std::make_unique<NLS::Platform::X11Window>();
	unsigned long createError = 0u;
	if (!m_x11Window->Create(params, &createError))
	{
		m_x11Window.reset();
		// Error 1 is "no X server", which is a different story from "the server refused the
		// window" and must say so, or a headless run sends people chasing a driver problem.
		throw std::runtime_error(createError == 1ul
			? "Failed to create X11 window: no X display available (is DISPLAY set?)"
			: "Failed to create X11 window, error=" + std::to_string(createError));
	}

	// Event selection is part of creating the window on X11 (there is no separate "install
	// callbacks" step): the mask decides which events the server delivers at all.
	m_x11Window->SelectEngineEventMask();
	return;
#elif defined(__APPLE__)
	// macOS mirror: the Cocoa backend creates the NSWindow and the content NSView whose layer the
	// Metal backend turns into a CAMetalLayer. This arm builds the window from the backend's own
	// platform's window path any more.
	NLS::Platform::WindowCreateParams cocoaParams;
	cocoaParams.title = m_title;
	cocoaParams.width = static_cast<uint32_t>((std::max)(1, static_cast<int>(m_size.x)));
	cocoaParams.height = static_cast<uint32_t>((std::max)(1, static_cast<int>(m_size.y)));
	cocoaParams.resizable = p_windowSettings.resizable;
	cocoaParams.decorated = p_windowSettings.decorated;
	cocoaParams.visible = p_windowSettings.visible;
	cocoaParams.maximized = p_windowSettings.maximized;
	cocoaParams.minimized = false;
	cocoaParams.minimumWidth = static_cast<int16_t>(m_minimumSize.x);
	cocoaParams.minimumHeight = static_cast<int16_t>(m_minimumSize.y);
	cocoaParams.maximumWidth = static_cast<int16_t>(m_maximumSize.x);
	cocoaParams.maximumHeight = static_cast<int16_t>(m_maximumSize.y);
	// -1 lets the backend place the window itself.
	cocoaParams.x = -1;
	cocoaParams.y = -1;

	m_cocoaWindow = std::make_unique<NLS::Platform::CocoaWindow>();
	unsigned long createError = 0u;
	if (!m_cocoaWindow->Create(cocoaParams, &createError))
	{
		m_cocoaWindow.reset();
		throw std::runtime_error(createError == 1ul
			? "Failed to create Cocoa window: no NSApplication available (is this a GUI session?)"
			: "Failed to create Cocoa window, error=" + std::to_string(createError));
	}

	// AppKit delivers events through the delegate, so installing the sink is the whole "install
	// callbacks" step on this platform.
	m_cocoaWindow->SelectEngineEventMask();
	UpdateSizeLimit();
	return;
#endif
}

#ifdef _WIN32
bool NLS::Windowing::Window::HasValidNativeWindowProc() const
{
    // S1: the old window guard was dropped -- on Windows the HWND comes from m_win32Window,
    // so the old early-out reported "no procedure" for a healthy native window (which made the
    // size-limit test skip itself).
    if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
        return GetWindowLongPtr(hwnd, GWLP_WNDPROC) != 0;

    return false;
}

void NLS::Windowing::Window::InstallNativeWindowProc()
{
    if (m_originalWindowProc != nullptr)
        return;

    if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
    {
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_originalWindowProc = reinterpret_cast<void*>(
            SetWindowLongPtr(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&NullusWindowProc)));
    }
}

void NLS::Windowing::Window::RestoreNativeWindowProc()
{
    if (m_originalWindowProc == nullptr)
        return;

    if (HWND hwnd = static_cast<HWND>(GetNativeWindowHandle()))
    {
        KillTimer(hwnd, kNativeResizeRefreshTimerId);
        m_nativeResizeInProgress = false;
        const auto currentWindowProc = reinterpret_cast<void*>(GetWindowLongPtr(hwnd, GWLP_WNDPROC));
        if (currentWindowProc == reinterpret_cast<void*>(&NullusWindowProc))
            SetWindowLongPtr(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_originalWindowProc));

        SetWindowLongPtr(hwnd, GWLP_USERDATA, 0);
    }

    m_originalWindowProc = nullptr;
}

void NLS::Windowing::Window::SetNativeMessageHandler(NativeMessageHandler p_handler)
{
    m_nativeMessageHandler = p_handler;
}

long long NLS::Windowing::Window::HandleNativeWindowMessage(void* p_hwnd, unsigned int p_msg, unsigned long long p_wParam, long long p_lParam)
{
    HWND hwnd = static_cast<HWND>(p_hwnd);
	if (m_titleBarClientAreaEnabled)
	{
		LRESULT dwmResult = 0;
		if (DwmDefWindowProc(hwnd, p_msg, static_cast<WPARAM>(p_wParam),
			static_cast<LPARAM>(p_lParam), &dwmResult) != FALSE)
			return dwmResult;
	}
    const auto inputContext = m_inputBackend ? m_inputBackend->GetWindowContext(reinterpret_cast<uintptr_t>(p_hwnd)) : InputForwardingContext{};
    struct ContextScope
    {
        InputForwardingContext hooks; void* previous;
        ~ContextScope() { if (hooks.restore) hooks.restore(previous); }
    } scope{inputContext, inputContext.activate ? inputContext.activate(inputContext.context) : nullptr};
    if (m_inputBackend)
    {
        // A consumed message must not reach the text path, so the check sits between the two calls.
        // Window procedures report handled with TRUE; returning anything else lets DefWindowProc run
        // and undo the suppression.
        if (m_inputBackend->HandleNativeInputMessage(p_msg, p_wParam, p_lParam))
            return TRUE;
        m_inputBackend->HandleNativeTextMessage(p_hwnd, p_msg, p_lParam);
    }

    if (m_nativeMessageHandler)
    {
        const long long handlerResult = m_nativeMessageHandler(p_hwnd, p_msg, p_wParam, p_lParam);
        if (handlerResult != 0)
            return handlerResult;
    }

#ifdef _WIN32
	if (p_msg == WM_DROPFILES)
	{
		HDROP drop = reinterpret_cast<HDROP>(static_cast<UINT_PTR>(p_wParam));
		POINT point{};
		DragQueryPoint(drop, &point);
		const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0u);
		std::vector<std::string> paths;
		paths.reserve(count);
		for (UINT index = 0u; index < count; ++index)
		{
			const UINT length = DragQueryFileW(drop, index, nullptr, 0u);
			if (length == 0u)
				continue;
			std::vector<wchar_t> wide(static_cast<size_t>(length) + 1u, L'\0');
			DragQueryFileW(drop, index, wide.data(), length + 1u);
			const int utf8Length = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
				static_cast<int>(length), nullptr, 0, nullptr, nullptr);
			if (utf8Length <= 0)
				continue;
			std::string utf8(static_cast<size_t>(utf8Length), '\0');
			WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(length),
				utf8.data(), utf8Length, nullptr, nullptr);
			paths.push_back(std::move(utf8));
		}
		DragFinish(drop);
		const NLS::Maths::Vector2 localPoint{ static_cast<float>(point.x),
			static_cast<float>(point.y) };
		if (!paths.empty())
		{
			DroppedFilesEvent.Invoke(paths);
			DroppedFilesAtEvent.Invoke(paths, localPoint);
		}
		return 0;
	}

	if (p_msg == WM_NCCALCSIZE && p_wParam != 0u && m_titleBarClientAreaEnabled)
	{
		// DWM still owns and draws the standard caption buttons. The whole window becomes the
		// renderer's client surface; WM_NCHITTEST below restores native resize and move behavior.
		return 0;
	}

    // Geometry changes reach the engine here, not through the backend's LoopEvent.
    //
    // The backend publishes its own events (Win32Window::LoopEvent) but nothing installs a callback
    // for them, so a resize observed only there would stop at the backend. These two messages are the
    // authoritative signal for the engine-side Window, and firing ResizeEvent/MoveEvent here is what
    // makes OnResize -- and with it the letterbox recomputation -- actually run.
    if (p_msg == WM_SIZE)
    {
        const uint32_t width = static_cast<uint32_t>(LOWORD(p_lParam));
        const uint32_t height = static_cast<uint32_t>(HIWORD(p_lParam));
        // WM_SIZE also reports SIZE_MINIMIZED with a zero client size. Reporting that as a resize
        // would drive every layout to 0x0 and, for a fullscreen window, rebuild the letterbox
        // against a degenerate area.
        if (width > 0u && height > 0u)
        {
            ResizeEvent.Invoke(static_cast<uint16_t>(width), static_cast<uint16_t>(height));
            FramebufferResizeEvent.Invoke(static_cast<uint16_t>(width), static_cast<uint16_t>(height));
        }
    }
    else if (p_msg == WM_MOVE)
    {
        const int32_t x = static_cast<int32_t>(LOWORD(p_lParam));
        const int32_t y = static_cast<int32_t>(HIWORD(p_lParam));
        MoveEvent.Invoke(static_cast<int16_t>(x), static_cast<int16_t>(y));
    }
    else if (p_msg == WM_DPICHANGED)
    {
        // Windows sends the new scale in the high word of wParam. Firing here is what lets a UI
        // re-lay-out on the drag rather than one frame later when something happens to query the
        // window again -- and on a per-monitor-DPI-aware process the layout is wrong in between.
        const uint32_t dpi = HIWORD(p_wParam);
        DpiChangedEvent.Invoke(dpi == 0u ? 1.0f : static_cast<float>(dpi) / 96.0f);
    }
    else if (p_msg == WM_MOUSEMOVE)
    {
        // Arm TrackMouseEvent the first time the pointer is seen inside the client area.
        //
        // Win32 stops sending WM_MOUSEMOVE once the pointer leaves, so without this the window never
        // learns that the cursor is gone: hit-testing keeps using the stale last position and an
        // element stays painted as hovered while the pointer is over another window. The engine arms the
        // same notification on entry (PlatformDependent/Win/Input/Input.cpp:336-343).
        //
        // WM_MOUSELEAVE is delivered once per registration, so the flag doubles as the arming state:
        // re-arming on every move would be wasted work, and not re-arming after a departure would
        // mean the next departure is never reported.
        if (!m_cursorInsideWindow)
        {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(TRACKMOUSEEVENT);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd;
            // Only claim the cursor is inside when the OS accepted the registration; otherwise the
            // departure would never arrive and the flag would be stuck true.
            if (TrackMouseEvent(&track) != 0)
                m_cursorInsideWindow = true;
        }
    }
    else if (p_msg == WM_MOUSELEAVE)
    {
        // The registration fired; clearing the flag is also what lets the next move re-arm it.
        m_cursorInsideWindow = false;
    }
    else if (p_msg == WM_KILLFOCUS)
    {
        // A window that lost focus is not under the cursor in any useful sense, and a departure
        // arriving while it is unfocused would otherwise be swallowed entirely.
        m_cursorInsideWindow = false;
    }
    else if (p_msg == WM_DISPLAYCHANGE)
    {
        // The display configuration changed. The backend publishes its own LoopEvent for this,
        // but no loop callback is installed in production, so it stops at the backend -- the same
        // reason WM_SIZE / WM_MOVE / WM_DPICHANGED are re-published here (see the comment above).
        //
        // Re-derive what this change invalidates BEFORE telling anyone: a listener that is handed
        // an event is entitled to read state that is already consistent with it, and a listener
        // that reads a stale letterbox would draw against the previous monitor layout.
        RefreshDerivedDisplayState();
        DisplayChangedEvent.Invoke();
    }

    if (p_msg == WM_GETMINMAXINFO)    {
        // S1: the ONLY place Win32 lets a window constrain interactive resizing. The limits
        // are stored on this object (UpdateSizeLimit) and
        // applied here, so SetMinimumSize/SetMaximumSize keeps working.
        auto* info = reinterpret_cast<MINMAXINFO*>(static_cast<INT_PTR>(p_lParam));
        if (info != nullptr)
        {
            // DontCare (-1) means "no limit". Win32 has no sentinel for an unlimited maximum, so an
            // unset maximum is clamped above any real monitor rather than 0 (0 forbids resizing).
            constexpr LONG kUnlimited = 100000;
            const LONG minWidth = m_minimumSize.x < 0 ? 0 : static_cast<LONG>(m_minimumSize.x);
            const LONG minHeight = m_minimumSize.y < 0 ? 0 : static_cast<LONG>(m_minimumSize.y);
            const LONG maxWidth = m_maximumSize.x < 0 ? kUnlimited : static_cast<LONG>(m_maximumSize.x);
            const LONG maxHeight = m_maximumSize.y < 0 ? kUnlimited : static_cast<LONG>(m_maximumSize.y);

            // These are CLIENT sizes; WM_GETMINMAXINFO wants FRAME sizes, so convert through the
            // window's current styles or the user could shrink by the frame width below the request.
            const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
			if (m_titleBarClientAreaEnabled)
			{
				info->ptMinTrackSize.x = minWidth;
				info->ptMinTrackSize.y = minHeight;
				info->ptMaxTrackSize.x = maxWidth;
				info->ptMaxTrackSize.y = maxHeight;
			}
			else
			{
				RECT minRect{ 0, 0, minWidth, minHeight };
				AdjustWindowRectEx(&minRect, static_cast<DWORD>(style), FALSE, static_cast<DWORD>(exStyle));
				RECT maxRect{ 0, 0, maxWidth, maxHeight };
				AdjustWindowRectEx(&maxRect, static_cast<DWORD>(style), FALSE, static_cast<DWORD>(exStyle));

				info->ptMinTrackSize.x = minRect.right - minRect.left;
				info->ptMinTrackSize.y = minRect.bottom - minRect.top;
				info->ptMaxTrackSize.x = maxRect.right - maxRect.left;
				info->ptMaxTrackSize.y = maxRect.bottom - maxRect.top;
			}
            return 0; // handled: do not let DefWindowProc overwrite the values
        }
    }

    if (p_msg == WM_CLOSE)
    {
        // Win32 WM_CLOSE is the close request; there is no persistent window flag. Record it here
        // so ShouldClose() answers from state this object owns, and notify hosts that own the
        // window's lifetime (the editor keeps layered windows alive across frames).
        m_shouldCloseFlag = true;
        CloseEvent.Invoke();
    }
#endif

    if (p_msg == WM_ENTERSIZEMOVE)
    {
        m_nativeResizeInProgress = true;
        // The OS sizing loop blocks the application's normal event/frame loop.
        SetTimer(hwnd, kNativeResizeRefreshTimerId, kNativeResizeRefreshIntervalMs, nullptr);
    }
    else if (p_msg == WM_EXITSIZEMOVE)
    {
        KillTimer(hwnd, kNativeResizeRefreshTimerId);
        m_nativeResizeInProgress = false;
    }

    if (p_msg == WM_ERASEBKGND && m_nativeResizeInProgress)
    {
        // During interactive resize, avoid letting Windows repaint a stale background
        // between swapchain presents. The runtime draws the full client area itself.
        return 1;
    }

	if (p_msg == WM_NCHITTEST && m_titleBarClientAreaEnabled && m_isDecorated)
	{
		POINT cursorPoint{ GET_X_LPARAM(static_cast<LPARAM>(p_lParam)), GET_Y_LPARAM(static_cast<LPARAM>(p_lParam)) };
		ScreenToClient(hwnd, &cursorPoint);

		RECT clientRect{};
		GetClientRect(hwnd, &clientRect);
		const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
		const bool canResize = (style & WS_THICKFRAME) != 0 && IsZoomed(hwnd) == FALSE;
		if (canResize)
		{
			const int borderX = GetSystemMetricForWindowDpi(hwnd, SM_CXSIZEFRAME) +
				GetSystemMetricForWindowDpi(hwnd, SM_CXPADDEDBORDER);
			const int borderY = GetSystemMetricForWindowDpi(hwnd, SM_CYSIZEFRAME) +
				GetSystemMetricForWindowDpi(hwnd, SM_CXPADDEDBORDER);
			const bool left = cursorPoint.x < borderX;
			const bool right = cursorPoint.x >= clientRect.right - borderX;
			const bool top = cursorPoint.y < borderY;
			const bool bottom = cursorPoint.y >= clientRect.bottom - borderY;
			if (top && left) return HTTOPLEFT;
			if (top && right) return HTTOPRIGHT;
			if (bottom && left) return HTBOTTOMLEFT;
			if (bottom && right) return HTBOTTOMRIGHT;
			if (left) return HTLEFT;
			if (right) return HTRIGHT;
			if (top) return HTTOP;
			if (bottom) return HTBOTTOM;
		}

		const int titleBarHeight = static_cast<int>(m_win32Window
			? m_win32Window->GetTitleBarClientAreaHeight() : 0u);
		if (cursorPoint.y >= 0 && cursorPoint.y < titleBarHeight)
		{
			for (const auto& region : m_titleBarInteractiveRegions)
			{
				if (cursorPoint.x >= region.left && cursorPoint.x < region.right &&
					cursorPoint.y >= region.top && cursorPoint.y < region.bottom)
					return HTCLIENT;
			}
			return HTCAPTION;
		}
		return HTCLIENT;
	}

	if (p_msg == WM_NCHITTEST && !m_isDecorated && m_nativeTitleBarDragHeight > 0)
    {
        const LRESULT hit = CallWindowProc(
            reinterpret_cast<WNDPROC>(m_originalWindowProc),
            hwnd,
            p_msg,
            static_cast<WPARAM>(p_wParam),
            static_cast<LPARAM>(p_lParam));

        if (hit == HTCLIENT)
        {
            POINT cursorPoint{ GET_X_LPARAM(static_cast<LPARAM>(p_lParam)), GET_Y_LPARAM(static_cast<LPARAM>(p_lParam)) };
            ScreenToClient(hwnd, &cursorPoint);

            // A borderless window that uses a client strip as its title bar keeps its interactive
            // controls clickable: a region listed by the host stays HTCLIENT instead of becoming a
            // caption drag. This is what lets a dock tab strip double as the window title bar.
            for (const auto& region : m_titleBarInteractiveRegions)
            {
                if (cursorPoint.x >= region.left && cursorPoint.x < region.right &&
                    cursorPoint.y >= region.top && cursorPoint.y < region.bottom)
                    return HTCLIENT;
            }

            RECT clientRect{};
            GetClientRect(hwnd, &clientRect);
            const int draggableRightEdge = clientRect.right - static_cast<int>(m_nativeTitleBarDragRightInset);

            if (cursorPoint.y >= 0 &&
                cursorPoint.y < static_cast<int>(m_nativeTitleBarDragHeight) &&
                cursorPoint.x >= 0 &&
                cursorPoint.x < draggableRightEdge)
            {
                return HTCAPTION;
            }
        }

        return hit;
    }

    LRESULT result = 0;
    if (m_originalWindowProc)
    {
        result = CallWindowProc(
            reinterpret_cast<WNDPROC>(m_originalWindowProc),
            hwnd,
            p_msg,
            static_cast<WPARAM>(p_wParam),
            static_cast<LPARAM>(p_lParam));
    }
    else
    {
        result = DefWindowProc(hwnd, p_msg, static_cast<WPARAM>(p_wParam), static_cast<LPARAM>(p_lParam));
    }

	if (p_msg == WM_DPICHANGED && m_titleBarClientAreaEnabled && m_win32Window)
	{
		// The suggested DPI transition has been applied by the original procedure. Recompute the
		// extended DWM frame using the new monitor metrics so the exposed client titlebar stays aligned.
		(void)m_win32Window->SetTitleBarClientAreaEnabled(true);
	}

    const bool shouldRefreshDuringNativeResize = p_msg == WM_EXITSIZEMOVE ||
        (m_nativeResizeInProgress &&
        (p_msg == WM_PAINT ||
            p_msg == WM_SIZE ||
            p_msg == WM_SIZING ||
            p_msg == WM_WINDOWPOSCHANGING ||
            p_msg == WM_WINDOWPOSCHANGED ||
            (p_msg == WM_TIMER && p_wParam == kNativeResizeRefreshTimerId)));

    if (shouldRefreshDuringNativeResize && !m_dispatchingNativeResizeRefresh)
    {
        m_dispatchingNativeResizeRefresh = true;
        RefreshEvent.Invoke();
        m_dispatchingNativeResizeRefresh = false;
    }

    return result;
}
#endif

void NLS::Windowing::Window::PublishInputEvent(const WindowInputEvent& event)
{
    struct Guard
    {
        bool& value;
        bool previous;
        ~Guard() { value = previous; }
    } guard{m_dispatchingInputEvent, m_dispatchingInputEvent};
    m_dispatchingInputEvent = true;
    InputEvent.Invoke(event);
    using Kind = WindowInputEventType;
    switch (event.type)
    {
    case Kind::KeyDown: KeyPressedEvent.Invoke(event.key); break;
    case Kind::KeyUp: KeyReleasedEvent.Invoke(event.key); break;
    case Kind::MouseDown: MouseButtonPressedEvent.Invoke(event.key); break;
    case Kind::MouseUp: MouseButtonReleasedEvent.Invoke(event.key); break;
    case Kind::PointerMove: CursorMoveEvent.Invoke(static_cast<int16_t>(event.x), static_cast<int16_t>(event.y)); break;
    case Kind::Wheel: MouseScrollEvent.Invoke(event.x, event.y); break;
    case Kind::Character: CharacterEvent.Invoke(event.character); break;
    case Kind::FocusGained: GainFocusEvent.Invoke(); break;
    case Kind::FocusLost: LostFocusEvent.Invoke(); break;
    default: break;
    }
}


void NLS::Windowing::Window::OnResize(uint16_t p_width, uint16_t p_height)
{
	m_size.x = p_width;
	m_size.y = p_height;

	// The letterbox describes where the image sits inside the client area, so it goes stale the
	// moment the client area changes. Recomputing here -- at the one place a resize is observed --
	// keeps the mapping correct through user drags and mode switches alike. Without this, a window
	// resized after entering fullscreen would keep mapping input against its old geometry, and every
	// click would drift further off as the window shrank or grew.
	//
	// Only meaningful once a resolution has been requested: before the first SetDisplayMode the
	// requested size is zero, which Letterbox::Compute reports as an invalid rect rather than a
	// bogus mapping.
	if (m_requestedResolution.IsValid() && p_width > 0u && p_height > 0u)
		m_letterbox = Letterbox::Compute(m_requestedResolution, p_width, p_height);
}

void NLS::Windowing::Window::OnMove(int16_t p_x, int16_t p_y)
{
	if (!m_fullscreen)
	{
		m_position.x = p_x;
		m_position.y = p_y;
	}
}

void NLS::Windowing::Window::UpdateSizeLimit() const
{
#ifdef _WIN32
	// S1: the limits are read from m_minimumSize/m_maximumSize by HandleNativeWindowMessage when
	// Windows sends WM_GETMINMAXINFO (i.e. when the user starts resizing), so there is nothing to push
	// here. No SendMessageW(WM_GETMINMAXINFO) either: that message does not change the live window.
#elif defined(__linux__)
	// Linux: the limits are pushed to the window manager as PMinSize/PMaxSize hints, which is what
	// constrains interactive resizing on X11. X11 spells "no limit" as the absence of the flag, so
	// the backend handles the -1 sentinels.
	if (m_x11Window)
		m_x11Window->SetSizeLimits(m_minimumSize.x, m_minimumSize.y,
			m_maximumSize.x, m_maximumSize.y);
#elif defined(__APPLE__)
	// Linux: the limits are pushed to the window manager as PMinSize/PMaxSize hints, which is what
	// constrains interactive resizing on X11. X11 spells "no limit" as the absence of the flag, so
	// the backend handles the -1 sentinels.
	if (m_cocoaWindow)
		m_cocoaWindow->SetSizeLimits(m_minimumSize.x, m_minimumSize.y,
			m_maximumSize.x, m_maximumSize.y);
#endif
}
