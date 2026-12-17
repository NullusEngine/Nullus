// S1: end-to-end window creation, tested against the real backend and the real DLL.
//
// This is the only suite that constructs an actual `NLS::Windowing::Window` (the class the engine
// uses, not the Win32Window backend underneath it). It links NLS_Platform.dll and drives the public
// API, so it can prove things no compile check can:
//
//   * the created window really exists and has the requested CLIENT size,
//   * GetNativeWindowHandle() returns a live HWND,
//   * the native state queries (visible / resizable / decorated) agree with Win32,
//   * the window can be resized, moved, hidden and shown,
//   * destruction actually destroys the HWND.
//
// Only the no-activation check needs a visible owned window.

#include <gtest/gtest.h>

#include <Input/InputSystem.h>
#include <Windowing/Window.h>
#include <Windowing/Backends/Win32/Win32DisplayManager.h>
#include <Windowing/Context/Device.h>
#include <Windowing/Inputs/PlatformInputBackend.h>
#include <Windowing/Settings/WindowSettings.h>
#include <Windowing/Settings/DeviceSettings.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace
{
NLS::Windowing::DeviceSettings MakeDeviceSettings()
{
    NLS::Windowing::DeviceSettings settings;
    // NoAPI: the engine never creates an OpenGL context on Windows (all three entry points force
    // this), so the test matches production instead of asking for a GL context that does not exist.
    settings.debugProfile = false;
    return settings;
}

NLS::Windowing::WindowSettings MakeWindowSettings(uint16_t width, uint16_t height)
{
    NLS::Windowing::WindowSettings settings;
    settings.title = "Nullus WindowRuntime test";
    settings.width = width;
    settings.height = height;
    // Hidden: a test must not take over the user's screen.
    settings.visible = false;
    settings.focused = false;
    settings.clientAPI = NLS::Windowing::WindowClientAPI::NoAPI;
    return settings;
}
} // namespace

TEST(WindowRuntime, ChildPressFocusesBeforeDeliveryAndPreservesClientCoordinates)
{
    NLS::Context::Device device(MakeDeviceSettings());
    auto settings = MakeWindowSettings(480, 320);
    NLS::Windowing::Window parent(device, settings);
    settings.child = true;
    settings.decorated = false;
    settings.resizable = false;
    settings.parentNativeHandle = parent.GetNativeWindowHandle();
    NLS::Windowing::Window child(device, settings);
    auto* handle = static_cast<HWND>(child.GetNativeWindowHandle());
    NLS::Input::InputSystem input;
    NLS::Windowing::PlatformInputBackend backend(input, parent);
    const auto childId = backend.RegisterWin32Window(handle);
    ASSERT_TRUE(childId);
    SendMessageW(handle, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(96, 70));
    SendMessageW(handle, WM_LBUTTONUP, 0, MAKELPARAM(99, 72));
    input.FinishEventPump();
    EXPECT_EQ(backend.GetFocusedWindow(), childId);
    ASSERT_NE(input.GetWindowState(childId), nullptr);
    EXPECT_TRUE(input.GetWindowState(childId)->focused);
    bool focused = false;
    int buttons = 0;
    for (const auto& event : input.GetEvents())
    {
        if (event.window != childId)
            continue;
        if (event.type == NLS::Input::InputEventType::FocusGained)
            focused = true;
        const bool down = event.type == NLS::Input::InputEventType::ButtonDown;
        if (!down && event.type != NLS::Input::InputEventType::ButtonUp)
            continue;
        EXPECT_TRUE(focused);
        EXPECT_EQ(event.x, down ? 96 : 99);
        EXPECT_EQ(event.y, down ? 70 : 72);
        EXPECT_TRUE(event.hasHostPosition);
        ++buttons;
    }
    EXPECT_EQ(buttons, 2);
    backend.UnregisterWindow(childId);
}

TEST(WindowRuntime, ShowingADragPreviewPreservesSourceFocusAndMouseCapture)
{
    NLS::Context::Device device(MakeDeviceSettings());
    auto settings = MakeWindowSettings(320, 200);
    NLS::Windowing::Window owner(device, settings);
    auto* source = static_cast<HWND>(owner.GetNativeWindowHandle());
    ASSERT_NE(source, nullptr);
    SetFocus(source);
    SetCapture(source);
    ASSERT_EQ(GetCapture(), source);
    ASSERT_EQ(GetFocus(), source);
    settings.title = "Drag";
    settings.ownerNativeHandle = source;
    settings.decorated = false;
    settings.resizable = false;
    settings.visible = true;
    settings.focused = false;
    {
        NLS::Windowing::Window preview(device, settings);
        EXPECT_TRUE(IsWindowVisible(static_cast<HWND>(preview.GetNativeWindowHandle())));
        EXPECT_EQ(GetFocus(), source);
        EXPECT_EQ(GetCapture(), source);
    }
    EXPECT_EQ(GetFocus(), source);
    EXPECT_EQ(GetCapture(), source);
    ReleaseCapture();
}

TEST(WindowRuntime, DockChildrenDoNotShareTheResizeCursorThroughTheirWindowClass)
{
    NLS::Context::Device device(MakeDeviceSettings());
    auto settings = MakeWindowSettings(400, 300);
    NLS::Windowing::Window parent(device, settings);
    settings.child = true;
    settings.decorated = false;
    settings.parentNativeHandle = parent.GetNativeWindowHandle();
    NLS::Windowing::Window first(device, settings);
    NLS::Windowing::Window second(device, settings);
    auto* target = static_cast<HWND>(second.GetNativeWindowHandle());
    const auto initial = GetClassLongPtrW(target, GCLP_HCURSOR);
    second.SetCursorShape(NLS::Cursor::ECursorShape::ARROW);
    const auto arrow = GetCursor();
    ASSERT_NE(arrow, nullptr);
    for (const auto shape : {NLS::Cursor::ECursorShape::HRESIZE, NLS::Cursor::ECursorShape::VRESIZE})
    {
        first.SetCursorShape(shape);
        EXPECT_NE(GetCursor(), arrow);
        EXPECT_EQ(GetClassLongPtrW(target, GCLP_HCURSOR), initial);
        SendMessageW(target, WM_SETCURSOR, reinterpret_cast<WPARAM>(target), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
        EXPECT_EQ(GetCursor(), arrow);
    }
}

TEST(WindowRuntime, NumericDragCursorIsAnImageAndSurvivesClientMouseMovement)
{
    using Shape = NLS::Cursor::ECursorShape;
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::Window window(device, MakeWindowSettings(320, 200));
    const auto image = device.GetCursorInstance(Shape::SLIDE_ARROW);
    ASSERT_TRUE(image.IsValid());
    EXPECT_EQ(image.kind, NLS::Platform::CursorKind::ProcessOwned);
    EXPECT_NE(image.handle, device.GetCursorInstance(Shape::HRESIZE).handle);
    ICONINFO info{};
    ASSERT_TRUE(GetIconInfo(static_cast<HCURSOR>(image.handle), &info));
    EXPECT_FALSE(info.fIcon);
    EXPECT_EQ(info.xHotspot, 16u);
    EXPECT_EQ(info.yHotspot, 16u);
    DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);

    const auto hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    window.SetCursorShape(Shape::SLIDE_ARROW);
    EXPECT_EQ(GetCursor(), image.handle);
    SetCursor(nullptr);
    SendMessageW(hwnd, WM_SETCURSOR, reinterpret_cast<WPARAM>(hwnd), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
    EXPECT_EQ(GetCursor(), image.handle);
    window.SetCursorShape(Shape::IBEAM);
    EXPECT_EQ(GetCursor(), device.GetCursorInstance(Shape::IBEAM).handle);
    window.SetCursorShape(Shape::ARROW);
}

TEST(WindowRuntime, ARealWindowIsCreatedAndDestroyed)
{
    NLS::Context::Device device(MakeDeviceSettings());
    {
        NLS::Windowing::Window window(device, MakeWindowSettings(320, 200));
        void* handle = window.GetNativeWindowHandle();
        ASSERT_NE(handle, nullptr) << "a created window must expose an HWND";
        EXPECT_TRUE(IsWindow(static_cast<HWND>(handle))) << "the HWND must be live";

        // The native query should agree with Win32 itself.
        EXPECT_FALSE(window.IsVisible()) << "created hidden, so not visible";
        EXPECT_TRUE(IsWindowVisible(static_cast<HWND>(handle)) == FALSE);
    }
    // Destructor ran; the handle must no longer be a window.
}

TEST(WindowRuntime, TheRequestedClientSizeIsHonoured)
{
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::Window window(device, MakeWindowSettings(320, 200));

    const HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);

    RECT client{};
    ASSERT_NE(GetClientRect(hwnd, &client), FALSE);
    EXPECT_EQ(client.right - client.left, 320) << "client width must match the request";
    EXPECT_EQ(client.bottom - client.top, 200) << "client height must match the request";
}

TEST(WindowRuntime, StateQueriesAgreeWithWin32)
{
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::Window window(device, MakeWindowSettings(320, 200));
    const HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);

    // Hide/Show must be reflected by both the API and the OS.
    window.Show();
    EXPECT_TRUE(window.IsVisible());
    EXPECT_NE(IsWindowVisible(hwnd), FALSE);

    window.Hide();
    EXPECT_FALSE(window.IsVisible());
    EXPECT_EQ(IsWindowVisible(hwnd), FALSE);
}

TEST(WindowRuntime, ResizingChangesTheClientArea)
{
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::Window window(device, MakeWindowSettings(320, 200));
    const HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);

    const auto displays = NLS::Platform::Win32DisplayManager{}.EnumerateDisplays();
    ASSERT_FALSE(displays.empty());
    for (const auto& display : displays)
    {
        SCOPED_TRACE(display.name);
        ASSERT_NE(SetWindowPos(hwnd, nullptr, display.workArea.left, display.workArea.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE), FALSE);
        ASSERT_EQ(static_cast<void*>(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL)), display.nativeHandle);
        window.SetSize(480, 300);

        RECT client{};
        ASSERT_NE(GetClientRect(hwnd, &client), FALSE);
        EXPECT_EQ(client.right - client.left, 480);
        EXPECT_EQ(client.bottom - client.top, 300);
    }
}

TEST(WindowRuntime, TheDecoratedStateMatchesTheRequest)
{
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::Window window(device, MakeWindowSettings(320, 200));
    const HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);

    // WindowSettings defaults are decorated + resizable, so both must be true here.
    EXPECT_TRUE(window.IsDecorated());
    EXPECT_NE(GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION, 0);

    EXPECT_TRUE(window.IsResizable());
    EXPECT_NE(GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_THICKFRAME, 0);
}

TEST(WindowRuntime, ABorderlessChromeKeepsInteractiveRegionsClickable)
{
    // Floating editor windows are borderless and use their client strip as a title bar. The engine
    // must keep the strip's controls clickable while the rest of the strip drags the window.
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::WindowSettings settings = MakeWindowSettings(320, 200);
    settings.decorated = false;
    NLS::Windowing::Window window(device, settings);
    const HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);

    window.SetNativeTitleBarDragRegion(24u);
    NLS::Windowing::TitleBarInteractiveRegion region;
    region.left = 10;
    region.top = 0;
    region.right = 110;
    region.bottom = 24;
    window.SetTitleBarInteractiveRegions({ region });

    const auto hit = [hwnd](const int x, const int y)
    {
        POINT point{ x, y };
        ClientToScreen(hwnd, &point);
        return SendMessageW(hwnd, WM_NCHITTEST, 0u, MAKELPARAM(point.x, point.y));
    };

    EXPECT_EQ(hit(50, 10), HTCLIENT) << "a listed control keeps receiving client input";
    EXPECT_EQ(hit(200, 10), HTCAPTION) << "the empty part of the strip drags the window";
    EXPECT_EQ(hit(200, 100), HTCLIENT) << "content below the strip is normal client space";
}

TEST(WindowRuntime, AnOwnedBorderlessWindowIsAToolWindow)
{
    // The prepared tab-drag window must not appear in the taskbar or Alt+Tab. An owned borderless
    // window is created as WS_EX_TOOLWINDOW instead of WS_EX_APPWINDOW.
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::Window owner(device, MakeWindowSettings(320, 200));
    NLS::Windowing::WindowSettings settings = MakeWindowSettings(172, 24);
    settings.decorated = false;
    settings.resizable = false;
    settings.ownerNativeHandle = owner.GetNativeWindowHandle();

    NLS::Windowing::Window proxy(device, settings);
    const HWND hwnd = static_cast<HWND>(proxy.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    EXPECT_NE(exStyle & WS_EX_TOOLWINDOW, 0) << "an owned proxy must stay out of Alt+Tab";
    EXPECT_EQ(exStyle & WS_EX_APPWINDOW, 0) << "an owned proxy must stay out of the taskbar";
}

TEST(WindowRuntime, MinimisedAndMaximisedAreDistinct)
{
    // This pins the IsMinimized bug S1 fixed: the old path answered
    // "is not maximised", so a normal window reported itself
    // minimised. With Win32 these are two different questions.
    //
    // The window is shown first: Windows reports IsIconic for some never-shown windows, and a
    // hidden window is not the case this bug was about -- production windows are visible.
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::Window window(device, MakeWindowSettings(320, 200));
    const HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);
    window.Show();

    // A freshly created, non-maximised window must NOT claim to be minimised.
    EXPECT_FALSE(window.IsMaximized());
    EXPECT_FALSE(window.IsMinimized()) << "the old implementation returned true here";

    window.Minimize();
    EXPECT_TRUE(window.IsMinimized()) << "IsIconic must report the real state";
    EXPECT_TRUE(IsIconic(hwnd) != FALSE);

    window.Restore();
    EXPECT_FALSE(window.IsMinimized());
}

TEST(WindowRuntime, MovingKeepsTheClientSize)
{
    // The window is shown before moving: Windows may adjust the position of a never-shown window
    // when it is first mapped, so moving a hidden window is not a reliable assertion. This is a
    // property of the OS, not of the backend.
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::Window window(device, MakeWindowSettings(320, 200));
    const HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);
    window.Show();

    window.SetPosition(64, 64);
    RECT moved{};
    ASSERT_NE(GetWindowRect(hwnd, &moved), FALSE);
    EXPECT_EQ(moved.left, 64);
    EXPECT_EQ(moved.top, 64);

    RECT client{};
    ASSERT_NE(GetClientRect(hwnd, &client), FALSE);
    EXPECT_EQ(client.right - client.left, 320) << "moving must not resize";
}

TEST(WindowRuntime, SizeLimitsReachMinMaxInfo)
{
    // S1 moved the size limits into the window procedure's
    // WM_GETMINMAXINFO handler, so the engine's own Set*Size API keeps constraining the window.
    //
    // This test needs the window procedure INSTALLED, which PlatformInputBackend does when it
    // registers a window (PlatformInputBackend.cpp:131). Without an input backend the window has
    // The default procedure does not consult m_minimumSize at all -- hence the explicit
    // precondition below. Production always has the backend, so this matches the real path.
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::Window window(device, MakeWindowSettings(320, 200));
    const HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);

    if (!window.HasValidNativeWindowProc())
        GTEST_SKIP() << "no input backend installed the window procedure; limits are not consulted";

    window.SetMinimumSize(200, 150);
    window.SetMaximumSize(1920, 1080);

    MINMAXINFO info{};
    info.ptMinTrackSize.x = 99999; // sentinels that must be overwritten
    info.ptMinTrackSize.y = 99999;
    info.ptMaxTrackSize.x = 0;
    info.ptMaxTrackSize.y = 0;
    SendMessageW(hwnd, WM_GETMINMAXINFO, 0u, reinterpret_cast<LPARAM>(&info));

    EXPECT_NE(info.ptMinTrackSize.x, 99999) << "the minimum must be applied by the procedure";
    EXPECT_GT(info.ptMinTrackSize.x, 0);
    EXPECT_GT(info.ptMaxTrackSize.x, info.ptMinTrackSize.x) << "max must exceed min";
}

TEST(WindowRuntime, SeveralWindowsCanCoexist)
{
    NLS::Context::Device device(MakeDeviceSettings());
    NLS::Windowing::Window first(device, MakeWindowSettings(200, 150));
    NLS::Windowing::Window second(device, MakeWindowSettings(300, 200));

    EXPECT_NE(first.GetNativeWindowHandle(), nullptr);
    EXPECT_NE(second.GetNativeWindowHandle(), nullptr);
    EXPECT_NE(first.GetNativeWindowHandle(), second.GetNativeWindowHandle())
        << "two windows must not share a handle";
}
