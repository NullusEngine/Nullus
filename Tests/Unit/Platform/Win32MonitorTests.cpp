// S1: the native monitor backend, tested against the real display.
//
// These run against whatever monitor this machine actually has, so the assertions are about
// INVARIANTS rather than specific pixel counts: a screen has positive dimensions, the work area fits
// inside the full bounds, and a taskbar makes them differ (or not, on a kiosk setup).

#include <gtest/gtest.h>

#include <Platform/Windowing/Backends/Win32/Win32Monitor.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

using namespace NLS::Platform;

TEST(Win32Monitor, ThePrimaryMonitorHasAPositiveSize)
{
    bool usedFallback = false;
    const MonitorRect bounds = GetPrimaryMonitorBounds(&usedFallback);

    EXPECT_TRUE(bounds.IsValid()) << "a display always has a positive area";
    EXPECT_GT(bounds.Width(), 0);
    EXPECT_GT(bounds.Height(), 0);
    // Even the fallback is a usable desktop size, never zero.
    EXPECT_GE(bounds.Width(), 640);
    EXPECT_GE(bounds.Height(), 480);
}

TEST(Win32Monitor, TheSizeIsReportedInPixelsNotTheFallback)
{
    // A machine running this suite has a real display, so the query must succeed. If it silently
    // fell back, that means GetMonitorInfo failed and callers would lay out at 1280x720 forever.
    bool usedFallback = true;
    const MonitorRect bounds = GetPrimaryMonitorBounds(&usedFallback);
    EXPECT_FALSE(usedFallback) << "the monitor query must succeed on a real desktop";
}

TEST(Win32Monitor, TheWorkAreaFitsInsideTheFullBounds)
{
    // The taskbar is carved OUT of the full bounds; a work area larger than the monitor would mean
    // the two queries came from different monitors.
    bool usedFallback = false;
    const MonitorRect bounds = GetPrimaryMonitorBounds(&usedFallback);
    const MonitorRect work = GetPrimaryMonitorWorkArea(&usedFallback);

    EXPECT_TRUE(work.IsValid());
    EXPECT_GE(work.left, bounds.left) << "the work area cannot start left of the monitor";
    EXPECT_GE(work.top, bounds.top) << "the work area cannot start above the monitor";
    EXPECT_LE(work.right, bounds.right) << "the work area cannot extend past the monitor";
    EXPECT_LE(work.bottom, bounds.bottom);
}

TEST(Win32Monitor, TheWorkAreaIsNoTallerThanTheMonitor)
{
    // With a taskbar the work area is strictly shorter; on a kiosk setup it can be equal. Either way
    // it must never exceed the full bounds, since that is what a maximised window may occupy.
    bool usedFallback = false;
    const MonitorRect bounds = GetPrimaryMonitorBounds(&usedFallback);
    const MonitorRect work = GetPrimaryMonitorWorkArea(&usedFallback);

    EXPECT_LE(work.Width(), bounds.Width());
    EXPECT_LE(work.Height(), bounds.Height());
}

TEST(Win32Monitor, WorkAreaAndBoundsUsuallyDifferByTheTaskbar)
{
    // Not a hard assertion (a hidden or auto-hide taskbar makes them equal), but the common desktop
    // case has a taskbar, and this documents which one is which: reporting the FULL bounds as the
    // work area is the bug this guards against.
    POINT origin{ 0, 0 };
    HMONITOR monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    ASSERT_NE(monitor, nullptr);
    ASSERT_NE(GetMonitorInfoW(monitor, &info), FALSE);

    bool usedFallback = false;
    const MonitorRect work = GetPrimaryMonitorWorkArea(&usedFallback);
    EXPECT_EQ(work.left, info.rcWork.left);
    EXPECT_EQ(work.right, info.rcWork.right);
    // The work-area height is the one that shrinks when a bottom taskbar is present.
    EXPECT_EQ(work.Height(), static_cast<int32_t>(info.rcWork.bottom - info.rcWork.top));
}

TEST(Win32Monitor, TheRefreshRateIsEitherSaneOrReportedUnknown)
{
    const int32_t rate = GetPrimaryMonitorRefreshRate();

    // 0 means "Windows did not give a real value" (headless/virtual adapter), which callers treat as
    // unknown. A fake 60 would mis-pace an uncapped renderer, so 0 is the correct answer there.
    if (rate == 0)
        GTEST_SKIP() << "the adapter reports no fixed refresh rate";

    EXPECT_GT(rate, 1) << "1 Hz is Windows' 'hardware default' marker, not a real rate";
    EXPECT_LT(rate, 1000) << "no consumer display exceeds 1000 Hz";
}

TEST(Win32Monitor, AFailedQueryReportsTheFallbackRatherThanZero)
{
    // The fallback flag is the contract: a caller that ignores dimensions still learns the value is
    // synthetic. Feeding a deliberately impossible window handle is not possible here, so this pins
    // the documented default instead: a zero-sized display would divide by zero in layout code.
    bool usedFallback = false;
    const MonitorRect bounds = GetPrimaryMonitorBounds(&usedFallback);
    if (usedFallback)
    {
        EXPECT_EQ(bounds.Width(), 1280);
        EXPECT_EQ(bounds.Height(), 720);
    }
    else
    {
        EXPECT_TRUE(bounds.IsValid());
    }
}
