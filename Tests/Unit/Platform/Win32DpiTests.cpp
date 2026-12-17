// S1 increment: DPI awareness for a Win32-hosted editor.
//
// Why this matters
// ----------------
// A process that declares no DPI awareness is treated by Windows as "DPI unaware": on a 125% or
// 150% display the OS renders the whole window at 96 DPI and then bitmap-stretches the result, so
// text and the 3D viewport are blurry and the client area the engine computes is not the real
// pixel size. Declaring per-monitor awareness makes GetDpiForWindow report the true scale and makes
// the client rect equal the framebuffer rect -- which is exactly the assumption the native Win32
// window backend already documents (Win32Window.h:82).
//
// These tests probe the real process state, so they can prove whether the declaration is in effect
// and whether the helpers that the app uses to size UI agree with the OS.

#include <gtest/gtest.h>

#include <Platform/Windowing/Backends/Win32/Win32Window.h>
#include <Platform/Windowing/Backends/Win32/Win32Monitor.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <cstring>

using namespace NLS::Platform;

namespace
{
// DPI_AWARENESS_CONTEXT values are the documented way to interrogate awareness on Win10+.
// The API only exists from Windows 10 1607, so it is resolved dynamically and the tests skip
// cleanly on older systems rather than failing to load.
bool TryGetThreadDpiAwarenessContext(int& out)
{
    struct Api
    {
        HANDLE (WINAPI* getThread)(void);
        int (WINAPI* getFromContext)(HANDLE);
    } api{};

    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 == nullptr)
        return false;
    api.getThread = reinterpret_cast<HANDLE(WINAPI*)()>(
        GetProcAddress(user32, "GetThreadDpiAwarenessContext"));
    api.getFromContext = reinterpret_cast<int(WINAPI*)(HANDLE)>(
        GetProcAddress(user32, "GetAwarenessFromDpiAwarenessContext"));
    if (api.getThread == nullptr || api.getFromContext == nullptr)
        return false;

    const HANDLE context = api.getThread();
    if (context == nullptr)
        return false;
    out = api.getFromContext(context);
    return true;
}

// DPI_AWARENESS enum values.
constexpr int kAwarenessInvalid = -1;
constexpr int kAwarenessUnaware = 0;
constexpr int kAwarenessSystemAware = 1;
constexpr int kAwarenessPerMonitorAware = 2;
}

TEST(Win32Dpi, TheProcessDeclaresSomeDpiAwareness)
{
    // A completely unaware process bitmap-stretches everything on a high-DPI display, which is the
    // defect this increment addresses. Any declared awareness is better than none; per-monitor is
    // what the native backend's "client rect == framebuffer rect" assumption depends on.
    //
    // DeclareDpiAwareness returns the EFFECTIVE value, which is what makes this assertable: a
    // process can only raise its awareness, so requesting it is enough to prove the helper works.
    const DpiAwareness effective = DeclareDpiAwareness(DpiAwareness::PerMonitorAware);

    EXPECT_NE(effective, DpiAwareness::Unaware)
        << "the process is DPI unaware: Windows will bitmap-stretch the window on a scaled display";

    EXPECT_EQ(GetCurrentDpiAwareness(), effective)
        << "the query and the declaration must agree";
}

TEST(Win32Dpi, DeclaringAwarenessIsIdempotentAndNeverLowersIt)
{
    // A caller that declares twice must not break the process, and no caller can downgrade the
    // process back to unaware once it has been raised (Windows ignores that).
    const DpiAwareness raised = DeclareDpiAwareness(DpiAwareness::PerMonitorAware);
    const DpiAwareness again = DeclareDpiAwareness(DpiAwareness::PerMonitorAware);
    EXPECT_EQ(raised, again) << "repeating the same declaration must be stable";

    const DpiAwareness attemptToLower = DeclareDpiAwareness(DpiAwareness::Unaware);
    EXPECT_EQ(attemptToLower, raised) << "awareness cannot be lowered once raised";
}

TEST(Win32Dpi, AnUnscaledWindowHasA96DpiNeutralFallback)
{
    // A null handle has no monitor to ask, so the helper must answer the neutral 96 rather than 0 --
    // every caller divides by it.
    EXPECT_EQ(GetWindowDpi(nullptr), 96u);
}

TEST(Win32Dpi, TheSharedChainFallsBackRatherThanGivingUp)
{
    // Editor, Game and Launcher all call DeclareDpiAwareness and then report the result. The chain
    // is per-monitor v2 -> v1 -> system-aware -> the Vista-era SetProcessDPIAware, so on any supported
    // Windows at least one step must succeed. A result of Unaware here would mean every one of those
    // four entry points was tried and rejected, which cannot happen on a machine that can show a
    // window -- so treat it as a hard failure rather than a skip.
    const DpiAwareness effective = DeclareDpiAwareness(DpiAwareness::PerMonitorAware);
    EXPECT_NE(effective, DpiAwareness::Unaware)
        << "no step of the DPI chain was accepted; the process stays DPI unaware";
}

TEST(Win32Dpi, EveryAwarenessValueHasADistinctDescription)
{
    // The description is what the three entry points print. If two values ever produced the same
    // string, a real downgrade would read like a success in the log.
    const char* perMonitor = DescribeDpiAwareness(DpiAwareness::PerMonitorAware);
    const char* systemAware = DescribeDpiAwareness(DpiAwareness::SystemAware);
    const char* unaware = DescribeDpiAwareness(DpiAwareness::Unaware);

    ASSERT_NE(perMonitor, nullptr);
    ASSERT_NE(systemAware, nullptr);
    ASSERT_NE(unaware, nullptr);

    EXPECT_STRNE(perMonitor, systemAware);
    EXPECT_STRNE(perMonitor, unaware);
    EXPECT_STRNE(systemAware, unaware);

    // And the failing case must be unmistakable: someone reading the log has to see that the
    // process is still unaware, not merely that some call "returned".
    EXPECT_NE(std::strstr(unaware, "FAILED"), nullptr)
        << "the unaware description must make the failure obvious";
}

TEST(Win32Dpi, TheWindowReportsTheMonitorScaleAndAFramesizeMatchingTheClient)
{
    // The backend documents that on a DPI-aware process the client rect equals the framebuffer rect.
    // Reading it from the OS proves the assumption holds for a real window.
    WindowCreateParams params;
    params.title = "Nullus DPI probe";
    params.width = 320u;
    params.height = 240u;
    params.visible = false;
    params.showAfterCreate = false;

    Win32Window window;
    unsigned long error = 0u;
    ASSERT_TRUE(window.Create(params, &error)) << "err=" << error;

    const WindowState state = window.QueryState();
    EXPECT_TRUE(state.valid);
    EXPECT_GT(state.dpiScale, 0.5f) << "a real monitor always reports a positive scale";
    EXPECT_LT(state.dpiScale, 4.0f) << "no consumer display exceeds 4x";
    EXPECT_EQ(state.framebufferWidth, state.clientWidth)
        << "client and framebuffer must agree on a DPI-aware process";
    EXPECT_EQ(state.framebufferHeight, state.clientHeight);
}

TEST(Win32Dpi, TheScaleMatchesTheDescriptorForThisWindow)
{
    // Cross-check the backend's number against Win32's own answer, so a hard-coded 1.0 cannot pass.
    WindowCreateParams params;
    params.title = "Nullus DPI cross-check";
    params.width = 200u;
    params.height = 150u;
    params.visible = false;
    params.showAfterCreate = false;

    Win32Window window;
    unsigned long error = 0u;
    ASSERT_TRUE(window.Create(params, &error)) << "err=" << error;

    HWND hwnd = static_cast<HWND>(window.GetNativeHandle());
    ASSERT_NE(hwnd, nullptr);
    const UINT dpi = GetDpiForWindow(hwnd);
    ASSERT_GT(dpi, 0u);

    const float expected = static_cast<float>(dpi) / 96.0f;
    EXPECT_FLOAT_EQ(window.GetMonitorDpiScale(), expected);
}

TEST(Win32Dpi, AScaledClientSizeIsHonouredExactlyInPhysicalPixels)
{
    // The reason DPI correctness matters: a window asked for 400x300 logical pixels must have a
    // 400x300 *physical* client area when the process is aware. If it were unaware, Windows would
    // have scaled it and this would differ.
    WindowCreateParams params;
    params.title = "Nullus DPI sizing";
    params.width = 400u;
    params.height = 300u;
    params.visible = false;
    params.showAfterCreate = false;

    Win32Window window;
    unsigned long error = 0u;
    ASSERT_TRUE(window.Create(params, &error)) << "err=" << error;

    const WindowState state = window.QueryState();
    EXPECT_EQ(state.clientWidth, 400u);
    EXPECT_EQ(state.clientHeight, 300u);
}

TEST(Win32Dpi, TheMonitorWorkAreaIsExpressedInTheSamePixelSpace)
{
    // UI layout divides the work area by the DPI scale, so the two must come from the same space.
    bool usedFallback = false;
    const MonitorRect work = GetPrimaryMonitorWorkArea(&usedFallback);
    EXPECT_TRUE(work.IsValid());
    EXPECT_FALSE(usedFallback) << "the query must succeed on a real desktop";
    EXPECT_GT(work.Width(), 0);
    EXPECT_GT(work.Height(), 0);
}
