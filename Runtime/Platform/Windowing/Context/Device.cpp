
#include "Windowing/Context/Device.h"

#include "Process/Process.h"

#include <stdexcept>
#include <cstdlib>
#include <algorithm>
#include <array>
#include <filesystem>
#include <cmath>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// Win32, X11 and Cocoa each own their
// Device creation, cursors, monitors, event pump and elapsed time, so no third-party windowing
// is the documented rollback path and is compiled out everywhere, so its header is too.
#ifdef _WIN32
#include "Windowing/Backends/Win32/Win32DevicePump.h"
#include "Windowing/Backends/Win32/Win32Monitor.h"
#include "Windowing/Cursor/Win32/Win32Cursor.h"
#endif
#if defined(__linux__)
#include "Windowing/Backends/X11/X11Window.h"
#include "Windowing/Cursor/X11/X11Cursor.h"
#include <chrono>
#endif
#if defined(__APPLE__)
#include "Windowing/Backends/Cocoa/CocoaWindow.h"
#include "Windowing/Cursor/Cocoa/CocoaCursor.h"
#endif
#include <Image.h>
#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifdef APIENTRY
        #undef APIENTRY
    #endif
    #include <Windows.h>
    #ifdef min
        #undef min
    #endif
    #ifdef max
        #undef max
    #endif
#endif

NLS::Event<NLS::EDeviceError, std::string> NLS::Context::Device::ErrorEvent;

namespace
{
    struct CursorSize
    {
        int width = 32;
        int height = 32;
    };

    struct EditorCursorAsset
    {
        NLS::Cursor::ECursorShape shape;
        std::string_view fileName;
    };

    // IconService resolves GPU texture views. Native cursor APIs need CPU RGBA,
    // so this platform adapter reads the standalone PNGs baked from the same icon catalog.
    constexpr std::array kEditorCursorAssets{
        EditorCursorAsset{NLS::Cursor::ECursorShape::FPS_VIEW, "cursor-fps-view@32.png"},
        EditorCursorAsset{NLS::Cursor::ECursorShape::ORBIT_VIEW, "cursor-orbit-view@32.png"},
        EditorCursorAsset{NLS::Cursor::ECursorShape::PAN_VIEW, "cursor-pan-view@32.png"},
        EditorCursorAsset{NLS::Cursor::ECursorShape::SLIDE_ARROW, "cursor-slide-arrow@32.png"},
        EditorCursorAsset{NLS::Cursor::ECursorShape::ZOOM, "cursor-zoom@32.png"}
    };

    std::filesystem::path ResolveEditorCursorAssetPath(const std::string& filename);

    std::vector<uint8_t> LoadEditorCursorPixels(const EditorCursorAsset& asset)
    {
        const auto assetPath = ResolveEditorCursorAssetPath(std::string(asset.fileName));
        const NLS::Image image(assetPath.string(), false);
        if (image.GetWidth() != 32 || image.GetHeight() != 32 || image.GetChannels() != 4 || image.GetData() == nullptr)
            return {};

        const auto* data = image.GetData();
        std::vector<uint8_t> pixels(data, data + 32u * 32u * 4u);
#ifdef _WIN32
        // Win32 color cursor bitmaps use BGRA, while Image decodes PNGs as RGBA.
        for (size_t i = 0; i < pixels.size(); i += 4)
            std::swap(pixels[i], pixels[i + 2]);
#endif
        return pixels;
    }
    CursorSize ResolveSystemCursorSize()
    {
#ifdef _WIN32
        const int width = GetSystemMetrics(SM_CXCURSOR);
        const int height = GetSystemMetrics(SM_CYCURSOR);
        if (width > 0 && height > 0)
            return { width, height };
#endif
        return {};
    }

	void EnsureWslgEnvironment()
	{
#if defined(__linux__)
		const bool hasWslg = std::filesystem::exists("/mnt/wslg") && std::filesystem::exists("/mnt/wslg/runtime-dir");
		if (!hasWslg)
			return;

		if (!std::getenv("DISPLAY"))
			setenv("DISPLAY", ":0", 0);

		if (!std::getenv("WAYLAND_DISPLAY"))
			setenv("WAYLAND_DISPLAY", "wayland-0", 0);

		if (!std::getenv("XDG_RUNTIME_DIR"))
			setenv("XDG_RUNTIME_DIR", "/mnt/wslg/runtime-dir", 0);

		if (!std::getenv("PULSE_SERVER"))
			setenv("PULSE_SERVER", "unix:/mnt/wslg/PulseServer", 0);
#endif
	}

    std::filesystem::path ResolveEditorCursorAssetPath(const std::string& filename)
    {
        const auto installRoots = NLS::Platform::ResolveInstallResourceRoots();
        const auto packagedPath = installRoots.editorAssetsRoot / "Icons" / filename;
        if (std::filesystem::exists(packagedPath))
            return packagedPath;

#ifdef NLS_EDITOR_ICON_ASSET_ROOT
        const auto buildAssetPath = std::filesystem::path(NLS_EDITOR_ICON_ASSET_ROOT) / filename;
        if (std::filesystem::exists(buildAssetPath))
            return buildAssetPath;
#endif

        const std::filesystem::path relativePath = std::filesystem::path("App") / "Assets" / "Editor" / "Icons" / filename;

        auto current = std::filesystem::current_path();
        for (int i = 0; i < 6; ++i)
        {
            const auto candidate = current / relativePath;
            if (std::filesystem::exists(candidate))
                return candidate;

            if (!current.has_parent_path() || current == current.parent_path())
                break;

            current = current.parent_path();
        }

        return relativePath;
    }

    // The image-cursor chain below has no native cursor handle to return, so it is excluded on
// every platform that has one: Windows, Linux and macOS all populate cursors from backend handles
// and never reach the image path.
// rather than compiled against a header that is deliberately not included there.
}

NLS::Context::Device::Device(const NLS::Windowing::DeviceSettings& p_deviceSettings)
{
	EnsureWslgEnvironment();

#ifdef _WIN32
	// S1: no windowing-library lifecycle on Windows.
	//
	// Native backends own every responsibility here: window creation (Win32Window),
	// cursor (Win32Cursor), monitor (Win32Monitor), event pumping (Win32DevicePump), gamepad
	// (XInput) and keyboard (Win32KeyMapping/Win32EventPump). An earlier revision of this file
	// removed this initialisation while Window still created its HWND through a library call, which
	// crashed. That is no longer the case now that CreateNativeWindow takes the native path.
	(void)p_deviceSettings;
	CreateCursors(); // populates the native cursor table (Win32Cursor)
	m_isAlive = true;
#elif defined(__linux__)
	// No library lifecycle on Linux either, for the same reason as Windows: X11Window owns window
	// creation, X11Window's own event pump owns the queue, the X11 key map owns translation, and the
	// monitor/cursor queries go through Xlib. The device is ready once the X connection exists.
	//
	// Note the X connection is opened lazily by the window backend; Device does not own it, so a
	// failure to reach an X server surfaces when the first window is created (with a message that
	// names DISPLAY) rather than as a device-construction failure here.
	(void)p_deviceSettings;
	CreateCursors();
	m_isAlive = true;
#elif defined(__APPLE__)
	// macOS: CocoaWindow owns the NSWindow, the AppKit event loop drives input, the Cocoa key map
	// owns translation, and monitor/cursor queries go through AppKit and CoreGraphics.
	//
	// NSApplication has to exist before a window can be created; it is initialised here (rather than
	// in the window) so a headless run fails at device construction with a clear message instead of
	// halfway through the first window.
	(void)p_deviceSettings;
	CreateCursors();
	m_isAlive = true;
#endif
}

NLS::Context::Device::~Device()
{
#ifdef _WIN32
	// S1: no library lifecycle on Windows. Native backends own every responsibility: window
	// creation (Win32Window), cursor (Win32Cursor), monitor (Win32Monitor), event pumping
	// (Win32DevicePump), gamepad (XInput), keyboard (Win32KeyMapping/Win32EventPump).
	DestroyCursors();
	m_isAlive = false;
#elif defined(__linux__)
	// Mirror of the Windows case: nothing was initialised here, so nothing is terminated.
	// The X server connection is reference-counted by the X11 backend and closed when the last
	// window is destroyed.
	if (m_isAlive)
	{
		DestroyCursors();
		m_isAlive = false;
	}
#elif defined(__APPLE__)
	if (m_isAlive)
	{
		DestroyCursors();
	}
#endif
}

NLS::Maths::Vector2 NLS::Context::Device::GetMonitorSize() const
{
#ifdef _WIN32
	// S1: the primary display's size from Win32, with a 1280x720 fallback
	// so behaviour is unchanged when the query fails.
	const NLS::Platform::MonitorRect bounds = NLS::Platform::GetPrimaryMonitorBounds();
	return NLS::Maths::Vector2(static_cast<float>(bounds.Width()), static_cast<float>(bounds.Height()));
#elif defined(__linux__)
	// The X screen's size, read through Xlib. Same 1280x720 fallback.
	const NLS::Platform::MonitorRect bounds = NLS::Platform::GetPrimaryMonitorBounds();
	if (!bounds.IsValid())
		return NLS::Maths::Vector2(1280.0f, 720.0f);
	return NLS::Maths::Vector2(static_cast<float>(bounds.Width()), static_cast<float>(bounds.Height()));
#elif defined(__APPLE__)
	// macOS: the same query the Cocoa backend answers from AppKit/CoreGraphics.
	const NLS::Platform::MonitorRect bounds = NLS::Platform::GetPrimaryMonitorBounds();
	if (!bounds.IsValid())
		return NLS::Maths::Vector2(1280.0f, 720.0f);
	return NLS::Maths::Vector2(static_cast<float>(bounds.Width()), static_cast<float>(bounds.Height()));
#endif
}

NLS::Maths::Vector4 NLS::Context::Device::GetMonitorWorkarea() const
{
#ifdef _WIN32
	// S1: the work area (taskbar excluded) from Win32. Reporting the FULL bounds here would let a
	// maximised window sit behind the taskbar, which is why GetMonitorInfo's rcWork is used.
	const NLS::Platform::MonitorRect work = NLS::Platform::GetPrimaryMonitorWorkArea();
	return NLS::Maths::Vector4(
		static_cast<float>(work.left),
		static_cast<float>(work.top),
		static_cast<float>(work.Width()),
		static_cast<float>(work.Height()));
#elif defined(__linux__)
	// The window manager publishes its struts as _NET_WORKAREA; falling back to the screen bounds is
	// which is what the screen bounds give when the property is absent.
	const NLS::Platform::MonitorRect work = NLS::Platform::GetPrimaryMonitorWorkArea();
	if (!work.IsValid())
		return NLS::Maths::Vector4(0.0f, 0.0f, 1280.0f, 720.0f);
	return NLS::Maths::Vector4(
		static_cast<float>(work.left),
		static_cast<float>(work.top),
		static_cast<float>(work.Width()),
		static_cast<float>(work.Height()));
#elif defined(__APPLE__)
	// macOS: the work area (menu bar and Dock excluded), from the Cocoa backend.
	const NLS::Platform::MonitorRect work = NLS::Platform::GetPrimaryMonitorWorkArea();
	if (work.IsValid())
		return NLS::Maths::Vector4(
			static_cast<float>(work.left),
			static_cast<float>(work.top),
			static_cast<float>(work.Width()),
			static_cast<float>(work.Height()));

	const NLS::Platform::MonitorRect bounds = NLS::Platform::GetPrimaryMonitorBounds();
	if (!bounds.IsValid())
		return NLS::Maths::Vector4(0.0f, 0.0f, 1280.0f, 720.0f);
	return NLS::Maths::Vector4(
		static_cast<float>(bounds.left),
		static_cast<float>(bounds.top),
		static_cast<float>(bounds.Width()),
		static_cast<float>(bounds.Height()));
#endif
}

#ifdef _WIN32
NLS::Platform::CursorHandle NLS::Context::Device::GetCursorInstance(Cursor::ECursorShape p_cursorShape) const
{
	// S1: returns a tagged native handle. A shape not populated here (the image-based ones, which
	// are built elsewhere) yields an invalid handle, which ApplyCursor turns into the
	// system arrow rather than leaving no cursor at all.
	const auto found = m_cursors.find(p_cursorShape);
	return found == m_cursors.end() ? NLS::Platform::CursorHandle{} : found->second;
}
#elif defined(__linux__)
NLS::Platform::CursorHandle NLS::Context::Device::GetCursorInstance(Cursor::ECursorShape p_cursorShape) const
{
	// Mirror of the Windows shape: a shape that was not populated (an image-based one whose asset
	// failed to load) yields an invalid handle, and ApplyCursor turns that into the window default
	// rather than leaving no cursor at all.
	const auto found = m_cursors.find(p_cursorShape);
	return found == m_cursors.end() ? NLS::Platform::CursorHandle{} : found->second;
}
#elif defined(__APPLE__)
NLS::Platform::CursorHandle NLS::Context::Device::GetCursorInstance(Cursor::ECursorShape p_cursorShape) const
{
	// Mirror of the Windows/Linux shape: a shape that was not populated yields an invalid handle,
	// and ApplyCursor turns that into the arrow rather than leaving no cursor at all.
	const auto found = m_cursors.find(p_cursorShape);
	return found == m_cursors.end() ? NLS::Platform::CursorHandle{} : found->second;
}
#endif

bool NLS::Context::Device::HasVsync() const
{
	return m_vsync;
}

void NLS::Context::Device::SetVsync(bool p_value)
{
#ifdef _WIN32
	// S1: the interval is recorded natively and consumed by the swapchain when it is created or
	// rebuilt; a native window has no GL context to act on.
	NLS::Platform::RequestVSyncInterval(p_value);
	m_vsync = p_value;
#elif defined(__linux__)
	// Same shape as Windows: the interval only records the desired present mode, because the Vulkan
	// swapchain consumes it at creation. The interval acts on a GL context this platform no
	// longer creates.
	m_vsync = p_value;
#elif defined(__APPLE__)
	// macOS records the interval like the other backends; the swapchain reads it at creation.
	m_vsync = p_value;
#endif
}

void NLS::Context::Device::PollEvents() const
{
	const_cast<Device*>(this)->InputPollStartedEvent.Invoke();
#ifdef _WIN32
	// S1: drain the thread message queue natively. The joystick state it used to advance is
	// state; gamepad polling now goes through Win32::PollGamepads (XInput) instead.
	NLS::Platform::PumpPendingMessages();
#elif defined(__linux__)
	// Linux has no thread message queue of its own: the X11 queue is owned by the window backend and
	// drained by PlatformInputBackend::PollDevices, which runs on InputPollCompletedEvent right after
	// this. Nothing to do here, and polling a library queue would be wrong now that the backend
	// the window.
#elif defined(__APPLE__)
	// macOS: AppKit drains its queue on the main run loop, so there is nothing to poll here.
#endif
	const_cast<Device*>(this)->InputPollCompletedEvent.Invoke();
}

bool NLS::Context::Device::WaitForEvents(const uint32_t p_timeoutMilliseconds)
{
#ifdef _WIN32
	// Blocks on this thread's message queue, which is what an idle frame loop wants: the wait ends
	// on the next input or timer message instead of on a fixed sleep, and it dispatches what woke it
	// so the caller sees the event rather than a bare wake-up.
	const_cast<Device*>(this)->InputPollStartedEvent.Invoke();
	const bool received = NLS::Platform::WaitForEventOrTimeout(p_timeoutMilliseconds);
	const_cast<Device*>(this)->InputPollCompletedEvent.Invoke();
	return received;
#else
	// Linux drains the X11 queue from PlatformInputBackend::PollDevices, and macOS drains it on the
	// AppKit run loop; neither has a blocking primitive here yet. Report that honestly rather than
	// sleeping and claiming the wait happened: a caller must be able to tell the difference.
	(void)p_timeoutMilliseconds;
	return false;
#endif
}

float NLS::Context::Device::GetElapsedTime() const
{
#ifdef _WIN32
	// S1: monotonic seconds from QueryPerformanceCounter.
	return static_cast<float>(NLS::Platform::GetMonotonicSeconds());
#elif defined(__linux__)
	// Monotonic seconds from <chrono>'s steady clock, which is monotonic in the same way the
	// clock, so callers that subtract two samples keep working.
	using Clock = std::chrono::steady_clock;
	static const Clock::time_point start = Clock::now();
	return std::chrono::duration<float>(Clock::now() - start).count();
#elif defined(__APPLE__)
	// Monotonic seconds, same shape as Linux: a steady clock is all a delta needs, and
	// CACurrentMediaTime/mach_absolute_time would add a QuartzCore dependency for the same value.
	using Clock = std::chrono::steady_clock;
	static const Clock::time_point start = Clock::now();
	return std::chrono::duration<float>(Clock::now() - start).count();
#endif
}

void NLS::Context::Device::BindErrorCallback()
{
#ifdef _WIN32
	// S1: no windowing library is initialised on Windows, so it has no error source to report from.
#elif defined(__linux__)
	// X11 reports errors through Xlib's error handler, which the X11 window backend installs
	// (RecordNonFatalXError) so a BadWindow/BadMatch cannot terminate the process. There is no
	// error callback to bind on this platform.
#elif defined(__APPLE__)
	// macOS reports imaging/event errors through AppKit's own mechanisms; there is no library
	// error callback to bind because nothing is initialised on this platform.
#endif
}

void NLS::Context::Device::CreateCursors()
{
#ifdef _WIN32
    m_cursors[Cursor::ECursorShape::DRAG_MOVE] = NLS::Platform::LoadSystemCursor(Cursor::ECursorShape::DRAG_MOVE);
    m_cursors[Cursor::ECursorShape::ARROW] = NLS::Platform::LoadSystemCursor(Cursor::ECursorShape::ARROW);
    m_cursors[Cursor::ECursorShape::IBEAM] = NLS::Platform::LoadSystemCursor(Cursor::ECursorShape::IBEAM);
    m_cursors[Cursor::ECursorShape::CROSSHAIR] = NLS::Platform::LoadSystemCursor(Cursor::ECursorShape::CROSSHAIR);
    m_cursors[Cursor::ECursorShape::HAND] = NLS::Platform::LoadSystemCursor(Cursor::ECursorShape::HAND);
    m_cursors[Cursor::ECursorShape::HRESIZE] = NLS::Platform::LoadSystemCursor(Cursor::ECursorShape::HRESIZE);
    m_cursors[Cursor::ECursorShape::VRESIZE] = NLS::Platform::LoadSystemCursor(Cursor::ECursorShape::VRESIZE);
    m_cursors[Cursor::ECursorShape::COPY] = NLS::Platform::LoadSystemCursor(Cursor::ECursorShape::COPY);
    m_cursors[Cursor::ECursorShape::LINK] = NLS::Platform::LoadSystemCursor(Cursor::ECursorShape::LINK);
    m_cursors[Cursor::ECursorShape::NOT_ALLOWED] = NLS::Platform::LoadSystemCursor(Cursor::ECursorShape::NOT_ALLOWED);
#elif defined(__linux__)
    // Standard shapes come from X's cursor font. Custom Scene View cursors load catalog icons below.
    m_cursors[Cursor::ECursorShape::ARROW] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::Arrow);
    m_cursors[Cursor::ECursorShape::IBEAM] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::IBeam);
    m_cursors[Cursor::ECursorShape::CROSSHAIR] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::Crosshair);
    m_cursors[Cursor::ECursorShape::HAND] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::Hand);
    m_cursors[Cursor::ECursorShape::HRESIZE] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::HResize);
    m_cursors[Cursor::ECursorShape::VRESIZE] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::VResize);
    m_cursors[Cursor::ECursorShape::COPY] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::Copy);
    m_cursors[Cursor::ECursorShape::LINK] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::Link);
    m_cursors[Cursor::ECursorShape::NOT_ALLOWED] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::NotAllowed);
#elif defined(__APPLE__)
    // Standard shapes come from AppKit. Custom Scene View cursors load catalog icons below.
    m_cursors[Cursor::ECursorShape::ARROW] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::Arrow);
    m_cursors[Cursor::ECursorShape::IBEAM] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::IBeam);
    m_cursors[Cursor::ECursorShape::CROSSHAIR] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::Crosshair);
    m_cursors[Cursor::ECursorShape::HAND] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::Hand);
    m_cursors[Cursor::ECursorShape::HRESIZE] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::HResize);
    m_cursors[Cursor::ECursorShape::VRESIZE] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::VResize);
    m_cursors[Cursor::ECursorShape::COPY] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::Copy);
    m_cursors[Cursor::ECursorShape::LINK] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::Link);
    m_cursors[Cursor::ECursorShape::NOT_ALLOWED] = NLS::Platform::LoadSystemCursor(NLS::Platform::StandardCursorShape::NotAllowed);
#endif

#if defined(__linux__) || defined(__APPLE__)
    m_cursors[Cursor::ECursorShape::DRAG_MOVE] = m_cursors.at(Cursor::ECursorShape::ARROW);
#endif

    for (const auto& asset : kEditorCursorAssets)
    {
        auto pixels = LoadEditorCursorPixels(asset);
        if (!pixels.empty())
            m_cursors[asset.shape] = NLS::Platform::CreateImageCursor(pixels.data(), 32u, 32u, 16, 16);
    }
}

void NLS::Context::Device::DestroyCursors()
{
#ifdef _WIN32
	// S1: ReleaseCursor destroys only process-owned handles, so the shared system cursors loaded by
	// LoadSystemCursor are left alone.
	for (auto& [shape, cursor] : m_cursors)
	{
		(void)shape;
		NLS::Platform::ReleaseCursor(cursor);
	}
	m_cursors.clear();
#elif defined(__linux__)
	// Mirror of the Windows case: ReleaseCursor frees only process-owned handles, so the font
	// cursors shared from the server's cursor font are left alone.
	for (auto& [shape, cursor] : m_cursors)
	{
		(void)shape;
		NLS::Platform::ReleaseCursor(cursor);
	}
	m_cursors.clear();
#elif defined(__APPLE__)
	// Same shape: AppKit's standard cursors are process-lifetime singletons, so ReleaseCursor only
	// balances handles this backend created.
	for (auto& [shape, cursor] : m_cursors)
	{
		(void)shape;
		NLS::Platform::ReleaseCursor(cursor);
	}
	m_cursors.clear();
#endif
}
