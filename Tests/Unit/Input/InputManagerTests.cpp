#include <gtest/gtest.h>

#include <cstdlib>

#include "Windowing/Context/Device.h"
#include "Windowing/Inputs/InputManager.h"
#include "Windowing/Settings/WindowSettings.h"
#include "Windowing/Window.h"

// The cursor-inside tests send real window messages (WM_MOUSEMOVE / WM_MOUSELEAVE / WM_KILLFOCUS),
// so the Win32 constants and SendMessageW are needed. Those tests are Windows-only.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

using namespace NLS;

namespace
{
bool CanCreateHeadlessPlatformWindow()
{
#if defined(_WIN32) || defined(__APPLE__)
    return true;
#else
    return std::getenv("DISPLAY") != nullptr || std::getenv("WAYLAND_DISPLAY") != nullptr;
#endif
}

#ifdef _WIN32
constexpr unsigned int kHandledNativeMessage = 0x8000u + 77u;
constexpr long long kHandledNativeMessageResult = 12345;

long long TestNativeMessageHandler(void*, unsigned int message, unsigned long long, long long)
{
    return message == kHandledNativeMessage ? kHandledNativeMessageResult : 0;
}
#endif
}

TEST(InputManagerTests, ClearEventsClearsWheelMovement)
{
    if (!CanCreateHeadlessPlatformWindow())
        GTEST_SKIP() << "a display is not available in this environment.";

    Windowing::DeviceSettings deviceSettings;
    NLS::Context::Device device(deviceSettings);

    Windowing::WindowSettings windowSettings;
    windowSettings.title = "InputManagerTests";
    windowSettings.width = 64;
    windowSettings.height = 64;
    windowSettings.visible = false;
    windowSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

    Windowing::Window window(device, windowSettings);
    Windowing::InputManager inputManager(window);

    window.MouseScrollEvent.Invoke(0.0, -1.0);
    ASSERT_FLOAT_EQ(inputManager.GetWheelMovement().y, -1.0f);

    inputManager.ClearEvents();

    EXPECT_FLOAT_EQ(inputManager.GetWheelMovement().x, 0.0f);
    EXPECT_FLOAT_EQ(inputManager.GetWheelMovement().y, 0.0f);
}

TEST(InputManagerTests, TransientInputEventsReportKeysMouseButtonsAndWheel)
{
    if (!CanCreateHeadlessPlatformWindow())
        GTEST_SKIP() << "a display is not available in this environment.";

    Windowing::DeviceSettings deviceSettings;
    NLS::Context::Device device(deviceSettings);

    Windowing::WindowSettings windowSettings;
    windowSettings.title = "InputManagerTransientInputTests";
    windowSettings.width = 64;
    windowSettings.height = 64;
    windowSettings.visible = false;
    windowSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

    Windowing::Window window(device, windowSettings);
    Windowing::InputManager inputManager(window);

    EXPECT_FALSE(inputManager.HasTransientInputEvents());

    window.KeyPressedEvent.Invoke(static_cast<int>(Windowing::EKey::KEY_A));
    EXPECT_TRUE(inputManager.HasTransientInputEvents());
    inputManager.ClearEvents();
    EXPECT_FALSE(inputManager.HasTransientInputEvents());

    window.MouseButtonPressedEvent.Invoke(static_cast<int>(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));
    EXPECT_TRUE(inputManager.HasTransientInputEvents());
    inputManager.ClearEvents();
    EXPECT_FALSE(inputManager.HasTransientInputEvents());

    window.MouseScrollEvent.Invoke(0.0, 1.0);
    EXPECT_TRUE(inputManager.HasTransientInputEvents());
    inputManager.ClearEvents();
    EXPECT_FALSE(inputManager.HasTransientInputEvents());
}

TEST(InputManagerTests, MousePressAndReleaseInSameFrameAreBothVisible)
{
    if (!CanCreateHeadlessPlatformWindow())
        GTEST_SKIP() << "a display is not available in this environment.";

    Windowing::DeviceSettings deviceSettings;
    NLS::Context::Device device(deviceSettings);

    Windowing::WindowSettings windowSettings;
    windowSettings.title = "InputManagerSameFrameMouseClickTests";
    windowSettings.width = 64;
    windowSettings.height = 64;
    windowSettings.visible = false;
    windowSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

    Windowing::Window window(device, windowSettings);
    Windowing::InputManager inputManager(window);

    window.MouseButtonPressedEvent.Invoke(static_cast<int>(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));
    window.MouseButtonReleasedEvent.Invoke(static_cast<int>(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));

    EXPECT_TRUE(inputManager.IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));
    EXPECT_TRUE(inputManager.IsMouseButtonReleased(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));

    inputManager.ClearEvents();

    EXPECT_FALSE(inputManager.IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));
    EXPECT_FALSE(inputManager.IsMouseButtonReleased(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));
}

#ifdef _WIN32
TEST(InputManagerTests, MainWindowMouseMessagesReachTheInputSystem)
{
    if (!CanCreateHeadlessPlatformWindow())
        GTEST_SKIP() << "a display is not available in this environment.";

    Windowing::DeviceSettings deviceSettings;
    NLS::Context::Device device(deviceSettings);

    Windowing::WindowSettings windowSettings;
    windowSettings.title = "InputManagerMainWindowMouseTests";
    windowSettings.width = 64;
    windowSettings.height = 64;
    windowSettings.visible = false;
    windowSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

    Windowing::Window window(device, windowSettings);
    Windowing::InputManager inputManager(window);
    const HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);

    SendMessageW(hwnd, WM_MOUSEMOVE, 0u, MAKELPARAM(12, 14));
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(12, 14));
    EXPECT_EQ(inputManager.GetMouseButtonState(Windowing::EMouseButton::MOUSE_BUTTON_LEFT),
        Windowing::EMouseButtonState::MOUSE_DOWN);
    EXPECT_TRUE(inputManager.IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));

    SendMessageW(hwnd, WM_LBUTTONUP, 0u, MAKELPARAM(12, 14));
    EXPECT_EQ(inputManager.GetMouseButtonState(Windowing::EMouseButton::MOUSE_BUTTON_LEFT),
        Windowing::EMouseButtonState::MOUSE_UP);
    EXPECT_TRUE(inputManager.IsMouseButtonReleased(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));
}

TEST(WindowNativeMessageTests, NonZeroNativeMessageHandlerResultShortCircuitsDefaultWindowProcedure)
{
    if (!CanCreateHeadlessPlatformWindow())
        GTEST_SKIP() << "a display is not available in this environment.";

    Windowing::DeviceSettings deviceSettings;
    NLS::Context::Device device(deviceSettings);

    Windowing::WindowSettings windowSettings;
    windowSettings.title = "NativeMessageHandlerTests";
    windowSettings.width = 64;
    windowSettings.height = 64;
    windowSettings.visible = false;
    windowSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

    Windowing::Window window(device, windowSettings);
    window.SetNativeMessageHandler(&TestNativeMessageHandler);

    EXPECT_EQ(
        window.HandleNativeWindowMessage(
            window.GetNativeWindowHandle(),
            kHandledNativeMessage,
            0,
            0),
        kHandledNativeMessageResult);
}
#endif

// --- Cursor-inside-window tracking (parity plan stage 4) -------------------------------------
//
// Win32 stops sending WM_MOUSEMOVE once the pointer leaves the client area, so hover derived from
// pointer movement alone never clears while the pointer is over another window. The backend arms
// TrackMouseEvent on entry and clears the flag on WM_MOUSELEAVE -- the pair The reference uses
// (PlatformDependent/Win/Input/Input.cpp:336-343, :348-351).

// The test drives the real Win32 window procedure with SendMessageW, so it only exists there.
#ifdef _WIN32
TEST(InputManagerTests, AMoveInsideTheClientAreaReportsThePointerInside)
{
    if (!CanCreateHeadlessPlatformWindow())
        GTEST_SKIP() << "a display is not available in this environment.";

    Windowing::DeviceSettings deviceSettings;
    NLS::Context::Device device(deviceSettings);

    Windowing::WindowSettings windowSettings;
    windowSettings.title = "InputManagerPointerInsideTests";
    windowSettings.width = 64;
    windowSettings.height = 64;
    windowSettings.visible = false;
    windowSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

    Windowing::Window window(device, windowSettings);
    // Constructing the InputManager subclasses the window, so the production handler runs.
    Windowing::InputManager inputManager(window);

    EXPECT_FALSE(window.IsCursorInsideWindow())
        << "a fresh window has not seen the pointer yet";

    const HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);

    // A move inside the client area must arm tracking and report the pointer as inside.
    SendMessageW(hwnd, WM_MOUSEMOVE, 0u, MAKELPARAM(10, 10));
    EXPECT_TRUE(window.IsCursorInsideWindow())
        << "a move inside the client area must report the pointer as inside";
    EXPECT_TRUE(inputManager.IsPointerInsideWindow())
        << "InputManager must forward the window state";

    // Departure is what makes hover clearable; without it the last element stays painted.
    SendMessageW(hwnd, WM_MOUSELEAVE, 0u, 0);
    EXPECT_FALSE(window.IsCursorInsideWindow()) << "WM_MOUSELEAVE must clear the state";
    EXPECT_FALSE(inputManager.IsPointerInsideWindow());

    // A move after the departure re-arms it: WM_MOUSELEAVE is one-shot per registration, so the
    // move handler has to arm again or the second departure would never be reported.
    SendMessageW(hwnd, WM_MOUSEMOVE, 0u, MAKELPARAM(20, 20));
    EXPECT_TRUE(window.IsCursorInsideWindow()) << "a later move must re-arm tracking";

    // Losing focus also means the cursor is not meaningfully inside.
    SendMessageW(hwnd, WM_KILLFOCUS, 0u, 0);
    EXPECT_FALSE(window.IsCursorInsideWindow())
        << "focus loss must clear the state, or a departure while unfocused is swallowed";
}
#endif
