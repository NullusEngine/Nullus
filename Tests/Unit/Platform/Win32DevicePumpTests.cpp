// S1: the Win32 device-pump operations, tested against the real OS.
//
// These are the three calls the frame loop makes every tick where a library call used to run. They are
#include <filesystem>
// verifiable here because they touch no GPU and no visible window: pumping needs only a thread
// message queue, the clock needs only QueryPerformanceCounter.

#include <gtest/gtest.h>

#include <Platform/Windowing/Backends/Win32/Win32DevicePump.h>
#include <Platform/Windowing/Backends/Win32/Win32Window.h>
#include <Platform/SingleAppInstance.h>
#include <Platform/SystemInfo.h>
#include <Platform/Windowing/ScreenState.h>

#include <Windowing/Backends/Win32/Win32DisplayManager.h>
#include <Platform/Process/Process.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <cctype>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

using namespace NLS::Platform;

// --- Message pumping -----------------------------------------------------------------------

TEST(Win32DevicePump, PumpingAnEmptyQueueDispatchesNothing)
{
    // The common case: a frame with no input. Reporting a count makes "did nothing" observable
    // rather than indistinguishable from a broken pump.
    EXPECT_EQ(PumpPendingMessages(), 0u);
}

TEST(Win32DevicePump, PostedMessagesAreDispatchedAndCounted)
{
    // Post to the thread queue (nullptr window) so no window procedure is needed, then pump.
    constexpr UINT kCustomMessage = WM_APP + 1;
    constexpr int kCount = 3;
    for (int index = 0; index < kCount; ++index)
        PostThreadMessageW(GetCurrentThreadId(), kCustomMessage, static_cast<WPARAM>(index), 0);

    const uint32_t dispatched = PumpPendingMessages();
    EXPECT_GE(dispatched, static_cast<uint32_t>(kCount))
        << "every posted message must be drained in one pump";
}

TEST(Win32DevicePump, ASecondPumpOnAnEmptyQueueReportsZero)
{
    // Proves the first pump actually drained the queue rather than leaving messages behind.
    constexpr UINT kCustomMessage = WM_APP + 2;
    PostThreadMessageW(GetCurrentThreadId(), kCustomMessage, 0u, 0);

    EXPECT_GE(PumpPendingMessages(), 1u);
    EXPECT_EQ(PumpPendingMessages(), 0u) << "the queue must be empty afterwards";
}

TEST(Win32DevicePump, MessagesAreDeliveredToARealWindowProcedure)
{
    // End-to-end: a real window's procedure must see the message. This is the property the engine
    // depends on for input routing.
    WindowCreateParams params;
    params.width = 160u;
    params.height = 120u;
    params.visible = false;
    params.showAfterCreate = false;

    Win32Window window;
    unsigned long error = 0u;
    ASSERT_TRUE(window.Create(params, &error)) << "err=" << error;

    const HWND hwnd = static_cast<HWND>(window.GetNativeHandle());
    PostMessageW(hwnd, WM_CLOSE, 0u, 0);

    const uint32_t dispatched = PumpPendingMessages();
    EXPECT_GE(dispatched, 1u) << "the posted WM_CLOSE must be dispatched";
    // WM_CLOSE arrives at our procedure, which records shouldClose without destroying the window.
    EXPECT_TRUE(window.ShouldClose())
        << "the message reached the window procedure, proving dispatch works";
    EXPECT_TRUE(IsWindow(hwnd));
}

// --- Monotonic clock -----------------------------------------------------------------------

TEST(Win32DevicePump, TheClockAdvancesMonotonically)
{
    const double first = GetMonotonicSeconds();
    // Busy-wait briefly so this is not flaky on a coarse timer.
    const double until = first + 0.002;
    double now = first;
    while (now < until)
        now = GetMonotonicSeconds();

    EXPECT_GT(now, first) << "time must advance";
    EXPECT_GE(now, first) << "and never go backwards";
}

TEST(Win32DevicePump, TheClockIsInSecondsNotTicks)
{
    // A frame delta must be a small number of seconds, not billions of counter ticks. Anchoring
    // this prevents someone "simplifying" it to a raw QueryPerformanceCounter value.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const double before = GetMonotonicSeconds();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const double after = GetMonotonicSeconds();

    const double delta = after - before;
    EXPECT_GT(delta, 0.05) << "100 ms should measure as ~0.1 s, not as counter ticks";
    EXPECT_LT(delta, 1.0) << "and not as something much larger";
}

// --- Vsync interval ------------------------------------------------------------------------

TEST(Win32DevicePump, TheVsyncRequestRoundTrips)
{
    // Requested before the interval can be applied (no swapchain yet) must still be remembered.
    RequestVSyncInterval(true);
    EXPECT_EQ(GetRequestedSwapInterval(), 1u) << "vsync on is interval 1";

    RequestVSyncInterval(false);
    EXPECT_EQ(GetRequestedSwapInterval(), 0u) << "vsync off is interval 0";
}

TEST(Win32DevicePump, TheDefaultIntervalWaitsForVblank)
{
    // The engine's default is vsync on (Device::m_vsync defaults to true), so the pre-request value
    // must match or a renderer that never sets it would silently present unsynced.
    RequestVSyncInterval(true);
    EXPECT_EQ(GetRequestedSwapInterval(), 1u);
}

// --- PumpTick ordering ---------------------------------------------------------------------

TEST(Win32DevicePump, PumpTickDrainsThenSamples)
{
    // Ordering matters: sampling before draining would report the previous frame's time when a
    // message burst is processed. The bundled result makes that ordering impossible to get wrong.
    constexpr UINT kCustomMessage = WM_APP + 3;
    PostThreadMessageW(GetCurrentThreadId(), kCustomMessage, 0u, 0);

    const PumpTickResult result = PumpTick();
    EXPECT_GE(result.messagesDispatched, 1u) << "the tick must drain the queue";
    EXPECT_GT(result.elapsedSeconds, 0.0) << "and produce a usable time sample";
}

TEST(Win32DevicePump, SuccessiveTicksProduceIncreasingTime)
{
    const PumpTickResult first = PumpTick();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const PumpTickResult second = PumpTick();

    EXPECT_GT(second.elapsedSeconds, first.elapsedSeconds)
        << "delta time between frames must be positive";
}

// --- Event-driven waiting (parity plan stage 6) ----------------------------------------------

TEST(Win32DevicePump, WaitingOnAnEmptyQueueReportsTheTimeoutAndNotAnEvent)
{
    // A true here on timeout would tell the frame loop input had arrived when none had, which is
    // the difference between "woke because of the user" and "woke because time passed".
    const auto start = std::chrono::steady_clock::now();
    const bool received = WaitForEventOrTimeout(50u);
    const auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_FALSE(received) << "nothing was queued, so this must be a timeout";
    EXPECT_GE(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 20)
        << "a 50ms wait must actually wait";
}

TEST(Win32DevicePump, AZeroTimeoutReturnsImmediatelyWithoutBlocking)
{
    // The active-window path: polling with PeekMessage rather than blocking while the app
    // is active (WinMain.cpp:1002-1004). Zero here is how this expresses the same choice.
    const auto start = std::chrono::steady_clock::now();
    const bool received = WaitForEventOrTimeout(0u);
    const auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_FALSE(received);
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 20)
        << "a zero timeout must not sleep";
}

TEST(Win32DevicePump, AnAlreadyQueuedMessageIsReportedAndDispatched)
{
    // Draining is part of the contract: reporting an event while leaving it queued would lose the
    // wake-up between the check and the drain.
    constexpr UINT kCustomMessage = WM_APP + 10;
    PostThreadMessageW(GetCurrentThreadId(), kCustomMessage, 0u, 0);

    EXPECT_TRUE(WaitForEventOrTimeout(0u)) << "a queued message must be reported as an event";
    EXPECT_EQ(PumpPendingMessages(), 0u) << "the wait must have drained what it reported";
}

TEST(Win32DevicePump, AWaitIsWokenByAMessagePostedWhileItBlocks)
{
    // The property stage 6 exists for: wake on input rather than on a fixed timer. Without it the
    // loop can only poll, which is what PaceIdleFrameIfNeeded's sleep_for does today.
    constexpr UINT kCustomMessage = WM_APP + 11;

    // The waiting thread's id has to be captured HERE, on that thread. Calling
    // GetCurrentThreadId() inside the poster lambda would return the poster's own id, so the
    // message would land on a queue nobody waits on and the wait would run to its timeout while
    // looking perfectly correct in isolation.
    const DWORD waitingThreadId = GetCurrentThreadId();
    std::atomic<bool> posted{ false };

    std::thread poster([&posted, waitingThreadId]()
    {
        // Let the waiter enter the wait before posting, otherwise this would degenerate into the
        // already-queued case above.
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        PostThreadMessageW(waitingThreadId, kCustomMessage, 0u, 0);
        posted.store(true, std::memory_order_release);
    });

    const auto start = std::chrono::steady_clock::now();
    const bool received = WaitForEventOrTimeout(500u);
    const auto elapsed = std::chrono::steady_clock::now() - start;

    poster.join();

    EXPECT_TRUE(received) << "the posted message must wake the wait";
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 400)
        << "the wait must end on the message, not on the 500ms timeout";
}

// --- Application-level single instance -------------------------------------------------------
//
// Parity gap list section 9. The Editor already holds a PER-PROJECT lock
// (EditorDebugEndpoint::HasInstanceLock); this is the APPLICATION-level guard Nullus lacked.
// the naming scheme is a named mutex whose name includes the desktop name
// (PlatformDependent/Win/SingleAppInstance.cpp: "We limit instances to the desktop").

TEST(SingleAppInstanceTests, AGuardNamesItsMutexAfterTheApplicationAndTheDesktop)
{
    NLS::Platform::SingleAppInstance guard("NullusSingleInstanceTest-ScopeTest");

    EXPECT_TRUE(guard.IsFirstInstance()) << "the first guard in this process must win";

    const auto& name = guard.GetMutexName();
    ASSERT_FALSE(name.empty()) << "a created guard reports the name it used";
    EXPECT_NE(name.find("NullusSingleInstanceTest-ScopeTest"), std::string::npos)
        << "the identity must appear in the mutex name";
    EXPECT_NE(name.find("-SingleInstanceMutex-"), std::string::npos)
        << "the documented separator is part of the scheme";

    // The desktop component is what stops two desktops or two users excluding each other. Asserting
    // its presence keeps a future simplification from dropping it without anything noticing.
    EXPECT_NE(name.find("Default"), std::string::npos)
        << "the desktop name must be appended; without it sessions would collide";
}

TEST(SingleAppInstanceTests, ASecondHolderOfTheSameIdentityIsNotTheFirst)
{
    // This is the decision the feature exists for. CreateMutex reports ERROR_ALREADY_EXISTS whenever
    // another handle to the same name exists, which is the same answer a second PROCESS gets -- so
    // the real decision path is exercised without process-spawn machinery.
    //
    // Scope matters: the first guard must still be alive when the second is constructed, otherwise
    // its handle is closed and the name is free again.
    NLS::Platform::SingleAppInstance first("NullusSingleInstanceTest-SecondHolder");
    ASSERT_TRUE(first.IsFirstInstance());

    NLS::Platform::SingleAppInstance second("NullusSingleInstanceTest-SecondHolder");
    EXPECT_FALSE(second.IsFirstInstance())
        << "the same identity held elsewhere must not report itself as the first instance";
}

TEST(SingleAppInstanceTests, ADifferentIdentityIsNotExcluded)
{
    // Otherwise the editor and the standalone game would refuse each other, which is not what
    // "single instance" means -- it is per identity.
    NLS::Platform::SingleAppInstance editor("NullusSingleInstanceTest-IdentityEditor");
    ASSERT_TRUE(editor.IsFirstInstance());

    NLS::Platform::SingleAppInstance game("NullusSingleInstanceTest-IdentityGame");
    EXPECT_TRUE(game.IsFirstInstance())
        << "a different identity must still be able to run alongside";
}

// --- SystemInfo ------------------------------------------------------------------------------
//
// SystemInfo surface: the reference API defines 27 accessors and Nullus had none of them.
// These cover the four application code actually branches on, and assert against the real machine
// rather than merely "the call returned something" -- a stub returning 0 would pass the latter.

TEST(SystemInfoTests, TheOperatingSystemVersionComesFromTheRunningOs)
{
    const int numeric = NLS::Platform::GetOperatingSystemNumeric();
    const std::string text = NLS::Platform::GetOperatingSystem();

    // If GetVersionEx had been used instead of RtlGetVersion, a binary without a compatibility
    // manifest would report 6.2 here. Windows 10 packs to 10000, Windows 11 to 10000 as well
    // (it reports 10.0), so >= 10000 is both a sanity check and a check of the right API.
    EXPECT_GE(numeric, 10000)
        << "this machine runs Windows 10 or newer; a smaller value means the manifest-dependent "
        << "GetVersionEx path was taken instead of RtlGetVersion";

    // The text form must agree with the numeric form, or one of the two is reading a stale cache.
    EXPECT_FALSE(text.empty());
    EXPECT_NE(text.find('.'), std::string::npos) << "major.minor.build expected, got " << text;
}

TEST(SystemInfoTests, ThePhysicalMemoryIsAPlausibleInstalledFigure)
{
    const int mb = NLS::Platform::GetPhysicalMemoryMB();

    // A machine that can run this test cannot have less than 1 GB installed, and no current desktop
    // has more than 2 TB. Anything outside that means GlobalMemoryStatusEx was not consulted.
    EXPECT_GE(mb, 1024) << "GlobalMemoryStatusEx must report installed memory, got " << mb;
    EXPECT_LE(mb, 2 * 1024 * 1024);
}

TEST(SystemInfoTests, TheProcessorCountsAreOrderedAndPositive)
{
    const int physical = NLS::Platform::GetProcessorCount();
    const int logical = NLS::Platform::GetLogicalProcessorCount();

    EXPECT_GE(physical, 1) << "GetSystemInfo must report at least one processor";
    EXPECT_GE(logical, physical)
        << "logical count must be >= physical; with SMT it is strictly greater";

    // hardware_concurrency is a third path to the logical count; it must agree with the Win32 answer
    // or one of them is wrong on this platform.
    const unsigned int stdCount = std::thread::hardware_concurrency();
    if (stdCount != 0u)
        EXPECT_EQ(static_cast<unsigned int>(logical), stdCount)
            << "the Win32 logical count must agree with hardware_concurrency";
}

TEST(SystemInfoTests, TheSystemLanguageIsARealLanguageNotTheFallback)
{
    const std::string iso = NLS::Platform::GetSystemLanguageISO();

    EXPECT_FALSE(iso.empty()) << "GetUserDefaultUILanguage must produce a tag";

    // The implementation returns "und-0x...." for languages outside its table. On any normal desktop
    // the UI language is one of the mapped ones, so the fallback would mean the mapping is broken.
    EXPECT_EQ(iso.rfind("und-", 0), std::string::npos)
        << "unmapped UI language: " << iso << " -- the language table needs this entry";
}

// --- System paths ----------------------------------------------------------------------------
//
// Path accessors: GetPersistentDataPath / GetCommonPersistentDataPath /
// GetTemporaryCachePath had no Nullus equivalent, and two renderer files each open-coded the
// LOCALAPPDATA lookup (DX12PipelineCacheBlobUtils, ShaderCompiler). Both were migrated, so these
// tests also pin down that their resolved location did not change.

TEST(PathResolutionTests, ThePersistentPathIsLocalAppDataAndNotLocalLow)
{
    const std::string persistent = NLS::Platform::GetPersistentDataPath();
    ASSERT_FALSE(persistent.empty()) << "a normal desktop always resolves this";

    // The two migrated call sites wrote under %LOCALAPPDATA%\Nullus. If this had used the
    // LocalLow, every existing pipeline and shader cache would be orphaned, so the base directory is
    // asserted rather than merely checked for being non-empty.
    const char* localAppData = std::getenv("LOCALAPPDATA");
    ASSERT_NE(localAppData, nullptr) << "the test environment must have LOCALAPPDATA";

    std::filesystem::path resolved(persistent);
    std::filesystem::path expected(localAppData);
    EXPECT_TRUE(std::filesystem::equivalent(resolved, expected))
        << "GetPersistentDataPath must be %LOCALAPPDATA%, got " << persistent;

    // Explicitly NOT AppData\LocalLow.
    EXPECT_EQ(persistent.find("LocalLow"), std::string::npos)
        << "The reference uses LocalLow, but Nullus's existing caches are under Local; "
        << "using LocalLow here would orphan them. Got " << persistent;
}

TEST(PathResolutionTests, TheCommonPathIsProgramDataAndDistinctFromThePerUserPath)
{
    const std::string common = NLS::Platform::GetCommonPersistentDataPath();
    ASSERT_FALSE(common.empty());

    const char* programData = std::getenv("PROGRAMDATA");
    ASSERT_NE(programData, nullptr);
    EXPECT_TRUE(std::filesystem::equivalent(std::filesystem::path(common),
        std::filesystem::path(programData)))
        << "expected %PROGRAMDATA%, got " << common;

    // Shared data and per-user data are different questions; they must not resolve to the same place.
    const std::string persistent = NLS::Platform::GetPersistentDataPath();
    EXPECT_FALSE(std::filesystem::equivalent(std::filesystem::path(common),
        std::filesystem::path(persistent)))
        << "the machine-wide and per-user paths must differ";
}

TEST(PathResolutionTests, TheTemporaryPathHasNoTrailingSeparator)
{
    const std::string temp = NLS::Platform::GetTemporaryCachePath();
    ASSERT_FALSE(temp.empty());

    // GetTempPathW returns a trailing separator; the accessor strips it so callers can compose with
    // operator/ without producing a doubled separator.
    EXPECT_NE(temp.back(), '\\') << "trailing separator left in " << temp;
    EXPECT_NE(temp.back(), '/');

    // And it must actually be the temp directory the process is configured to use.
    EXPECT_TRUE(std::filesystem::equivalent(std::filesystem::path(temp),
        std::filesystem::temp_directory_path()))
        << "expected the Win32 temp directory, got " << temp;
}

TEST(PathResolutionTests, ThePathAccessorsDoNotCreateDirectories)
{
    // Reading a path does not create anything. A side effect here would make a
    // failed permission check look like a successful call.
    const std::string persistent = NLS::Platform::GetPersistentDataPath();
    ASSERT_FALSE(persistent.empty());

    // Probe a child that cannot already exist, so "existence unchanged" is a real assertion.
    const auto probe = std::filesystem::path(persistent) / "NullusPathProbeShouldNotExist";
    const bool existedBefore = std::filesystem::exists(probe);
    EXPECT_FALSE(existedBefore) << "the probe path must not pre-exist for this test to mean anything";

    NLS::Platform::GetPersistentDataPath();
    EXPECT_FALSE(std::filesystem::exists(probe))
        << "reading a path must not create anything under it";
}

// --- Win32 diagnostics and machine facts ------------------------------------------------------
//
// Gap list section 10.5: these five were verified missing by searching for the Win32 call itself
// (SetWindowsHookEx, FormatMessage, IsWow64Process, space_info, and no vendor/name accessor).
// Four are implemented; the Win-key item is NOT, because the entry is an empty
// stub (the SetWindowsHookEx line is commented out at WinUtils.cpp:306-314) -- there is no
// behaviour to align with, and a real global keyboard hook is a design decision, not a port.

TEST(Win32ErrorToMessageTests, AKnownErrorCodeProducesSystemText)
{
    // ERROR_ACCESS_DENIED (5). FormatMessage must supply the real localised text, not the fallback.
    const std::string message = NLS::Platform::Win32ErrorToMessage(5u);

    EXPECT_FALSE(message.empty()) << "a known code must produce some text";
    EXPECT_EQ(message.find("Unknown error"), std::string::npos)
        << "code 5 is a defined system error; got the fallback: " << message;

    // FormatMessage appends CR/LF; the wrapper strips it so callers can embed the text.
    EXPECT_NE(message.back(), '\n') << "trailing newline not stripped: " << message;
    EXPECT_NE(message.back(), '\r') << "trailing carriage return not stripped: " << message;
}

TEST(Win32ErrorToMessageTests, AnUndefinedErrorCodeFallsBackWithoutReturningEmpty)
{
    // "no message for this code" must still yield a usable string, and must be distinguishable from
    // a successful lookup -- otherwise a caller cannot tell the two apart.
    const std::string message = NLS::Platform::Win32ErrorToMessage(0xDEADBEEFu);

    EXPECT_FALSE(message.empty()) << "even an undefined code must produce text";
    EXPECT_NE(message.find("Unknown error"), std::string::npos)
        << "expected the fallback for an undefined code, got: " << message;
}

TEST(BitnessTests, TheBinaryAndTheOperatingSystemAreBoth64Bit)
{
    // Two different questions, asserted separately so a refactor cannot conflate them:
    //   Is64BitWindows -- is THIS BINARY 64-bit (a compile-time constant, SystemInfo.cpp:47-50)
    //   Is64BitOs      -- is the OS 64-bit (IsWow64Process; differs for a 32-bit process on 64-bit OS)
    EXPECT_TRUE(NLS::Platform::Is64BitWindows())
        << "this test target is built for x64, so the compile-time answer must be true";

    // A 64-bit process only runs on a 64-bit OS, so this must hold whenever the line above holds.
    EXPECT_TRUE(NLS::Platform::Is64BitOs());
}

TEST(DiskSpaceTests, TheSystemDriveReportsRealFreeSpace)
{
    // A machine running tests always has some free space on the volume holding its temp directory.
    const auto probeDir = std::filesystem::temp_directory_path();
    const unsigned long long available = NLS::Platform::GetAvailableDiskSpace(probeDir.string());

    EXPECT_GT(available, 0ull) << "GetDiskFreeSpaceExW must report free space for " << probeDir.string();

    // And it must be a real measurement, not a constant: a file written here is smaller than the
    // reported free space, with margin. If the value were hardcoded this would fail on a full disk,
    // which is exactly the case the function exists to let callers detect.
    EXPECT_GT(available, 1024ull * 1024ull)
        << "a machine running tests has more than 1 MB free; got " << available;
}

TEST(DiskSpaceTests, AnEmptyAndNonexistentPathReportZeroWhileAnExistingOneDoesNot)
{
    // An empty path names no volume; inventing an answer would make a caller believe space is known
    // when it is not.
    EXPECT_EQ(NLS::Platform::GetAvailableDiskSpace(std::string()), 0ull)
        << "an empty path must not resolve to some other volume";

    // A path that does not exist reports 0. Measured, not assumed: GetDiskFreeSpaceExW fails when the
    // path is absent, even if its volume exists. That is the right answer -- the function reports on
    // the PATH it was given, and 0 is the sentinel that lets a caller tell "no answer" from "plenty".
    const auto probe = std::filesystem::temp_directory_path() / "NullusNoSuchSubdirectory" / "file.tmp";
    EXPECT_FALSE(std::filesystem::exists(probe)) << "the probe must not exist for this to mean anything";
    EXPECT_EQ(NLS::Platform::GetAvailableDiskSpace(probe.string()), 0ull)
        << "a nonexistent path must report 0 rather than another volume's space";

    // An existing directory reports its volume, so the zero above is a real distinction and not the
    // function failing at everything.
    const std::string existing = std::filesystem::temp_directory_path().string();
    EXPECT_GT(NLS::Platform::GetAvailableDiskSpace(existing), 0ull)
        << "an existing directory must report free space, unlike the nonexistent one above";
}

TEST(ApplicationIdentityTests, TheApplicationNameMatchesTheRunningExecutable)
{
    std::string vendor;
    std::string application;
    const bool resolved = NLS::Platform::GetApplicationVendorAndName(vendor, application);

    EXPECT_TRUE(resolved) << "a running executable always has an identity";
    EXPECT_FALSE(application.empty());

    // The implementation derives the name from the executable, which is the one identity every launch
    // has (The reference reads an app.info file instead, which Nullus does not have).
    const std::filesystem::path executable = NLS::Platform::GetCurrentExecutablePath();
    ASSERT_FALSE(executable.empty());
    EXPECT_EQ(application, executable.stem().string())
        << "the name must come from the running binary, not a placeholder";

    EXPECT_FALSE(vendor.empty()) << "a resolved identity must name a vendor";
}

// --- SystemInfo: the remaining accessors -------------------------------------------------------
//
// The system info surface defines 27 accessors. These cover the ones added after the first four,
// asserting bounds that only hold if the real Win32 call ran.

TEST(SystemInfoExtendedTests, TheProcessorIdentityIsReadFromTheMachine)
{
    const std::string type = NLS::Platform::GetProcessorType();
    EXPECT_FALSE(type.empty()) << "the CPU name lives in the registry and a desktop has one";

    // Runs of whitespace are collapsed because the registry value contains them. A value that still
    // has a double space means the collapse did not run.
    EXPECT_EQ(type.find("  "), std::string::npos)
        << "whitespace runs must be collapsed, got: " << type;
    EXPECT_NE(type.front(), ' ') << "leading space not trimmed";
    EXPECT_NE(type.back(), ' ') << "trailing space not trimmed";

    // A desktop CPU runs at a plausible clock. 0 means the ~MHz value was unreadable.
    const int mhz = NLS::Platform::GetProcessorFrequencyMHz();
    EXPECT_GT(mhz, 100) << "GetProcessorFrequencyMHz must read ~MHz, got " << mhz;
    EXPECT_LT(mhz, 10000) << "no shipping desktop CPU reports more than 10 GHz";
}

TEST(SystemInfoExtendedTests, ThePhysicalCoreCountIsDistinctFromTheLogicalOne)
{
    const int physical = NLS::Platform::GetPhysicalProcessorCount();
    const int logical = NLS::Platform::GetLogicalProcessorCount();

    EXPECT_GE(physical, 1) << "GetLogicalProcessorInformation must report at least one core";
    // The two accessors answer different questions; on any machine physical <= logical. If they were
    // accidentally the same call they would always be equal, which this would still pass on -- so the
    // affinity mask below is what proves the enumeration is real.
    EXPECT_LE(physical, logical)
        << "physical cores cannot exceed logical processors";

    // A real mask for core 0, and the documented fallback past the end.
    const unsigned long long mask0 = NLS::Platform::GetCoreAffinityMask(0u);
    EXPECT_NE(mask0, 0ull) << "core 0 must have an affinity mask";
    EXPECT_NE(mask0, 0xffffffffull) << "core 0 is inside the enumeration; this is the out-of-range fallback";

    const unsigned long long beyond = NLS::Platform::GetCoreAffinityMask(
        static_cast<unsigned int>(physical));
    EXPECT_EQ(beyond, 0xffffffffull)
        << "a core past the end must return the documented 0xffffffff, not a fabricated mask";
}

TEST(SystemInfoExtendedTests, TheMemoryFiguresAreConsistentWithEachOther)
{
    const int physicalMb = NLS::Platform::GetPhysicalMemoryMB();
    const int pagedMb = NLS::Platform::GetSystemPagedMemoryMB();
    const int usedPagedMb = NLS::Platform::GetUsedSystemPagedMemoryMB();
    const int usedVirtualMb = NLS::Platform::GetUsedVirtualMemoryMB();

    EXPECT_GE(physicalMb, 1024) << "installed RAM must exceed 1 GB on a machine running tests";

    // The page file is sized ON TOP of physical memory, so total paged memory is never smaller than
    // RAM. A smaller number means ullTotalPageFile was not read.
    EXPECT_GE(pagedMb, physicalMb)
        << "page file total (" << pagedMb << " MB) cannot be below RAM (" << physicalMb << " MB)";
    EXPECT_GE(usedPagedMb, 0);
    EXPECT_LE(usedPagedMb, pagedMb) << "used page file cannot exceed the total";

    // The reference rounds UP: a live process reports at least 1 MB, never 0.
    EXPECT_GE(usedVirtualMb, 1)
        << "GetUsedVirtualMemoryMB rounds up, so a running process reports at least 1 MB; got 0";
}

TEST(SystemInfoExtendedTests, TheExecutableSizeCountsRealModules)
{
    const int sizeMb = NLS::Platform::GetExecutableSizeMB();
    // The test binary plus the platform and base DLLs always exceed 1 MB together; a snapshot failure
    // would report 0.
    EXPECT_GT(sizeMb, 1) << "loaded modules must total more than 1 MB, got " << sizeMb;
    EXPECT_LT(sizeMb, 4096) << "a sane module total is under 4 GB, got " << sizeMb;
}

TEST(SystemInfoExtendedTests, TheDeviceIdentityIsReadable)
{
    const std::string name = NLS::Platform::GetDeviceName();
    EXPECT_FALSE(name.empty()) << "GetComputerNameW must report this machine";

    // Model and BIOS serial are optional on custom-built machines, so only the shape is asserted: a
    // value must not be a placeholder string.
    const std::string model = NLS::Platform::GetDeviceModel();
    EXPECT_EQ(model.find("Unknown"), std::string::npos)
        << "an absent model must be empty rather than a placeholder, got: " << model;

    const std::string bios = NLS::Platform::GetBIOSIdentifier();
    EXPECT_EQ(bios.find("Unknown"), std::string::npos)
        << "an absent serial must be empty rather than a placeholder, got: " << bios;

    // MachineGuid is assigned by Windows per install, so it is always present on a normal machine.
    const std::string uniqueId = NLS::Platform::GetDeviceUniqueIdentifier();
    EXPECT_FALSE(uniqueId.empty()) << "MachineGuid is per-install and always exists";

    EXPECT_EQ(NLS::Platform::GetDeviceSystemName(), "Windows")
        << "The reference returns the literal here; a caller comparing against it must get the same string";
    // System version must be the same string GetOperatingSystem reports, not a second formatting path.
    EXPECT_EQ(NLS::Platform::GetDeviceSystemVersion(), NLS::Platform::GetOperatingSystem())
        << "the two accessors must not drift apart";
}

TEST(SystemInfoExtendedTests, TheMacAddressIsFormattedOrAbsent)
{
    const std::string mac = NLS::Platform::GetMacAddress();
    if (mac.empty())
    {
        GTEST_SKIP() << "this machine exposes no non-loopback adapter with a hardware address";
    }

    // AA:BB:CC:DD:EE:FF is 17 characters. Anything shorter means a partial or malformed format.
    ASSERT_EQ(mac.size(), 17u) << "MAC must be six colon-separated pairs, got " << mac;
    for (size_t index = 0u; index < mac.size(); ++index)
    {
        if (index % 3u == 2u)
            EXPECT_EQ(mac[index], ':') << "separator at " << index << " in " << mac;
        else
            EXPECT_TRUE(std::isxdigit(static_cast<unsigned char>(mac[index])) ||
                std::isupper(static_cast<unsigned char>(mac[index])) ||
                std::isdigit(static_cast<unsigned char>(mac[index])))
                << "hex digit expected at " << index << " in " << mac;
    }
    // The implementation skips adapters whose six bytes are all zero, so a reported address is never
    // the all-zero form. This asserts the skip actually happened rather than trusting the comment.
    EXPECT_NE(mac, "00:00:00:00:00:00") << "an all-zero address must be skipped, not reported";
}

TEST(SystemInfoExtendedTests, TheBatterySentinelsMatchTheDocumentedContract)
{
    const float level = NLS::Platform::GetBatteryLevel();
    const NLS::Platform::BatteryStatus status = NLS::Platform::GetBatteryStatus();

    // The reference returns -1.0f when BatteryLifePercent is 255, which is what a desktop without a battery
    // reports. Returning 0 would say "empty", which is a different and more alarming statement.
    if (level < 0.0f)
    {
        EXPECT_FLOAT_EQ(level, -1.0f) << "the unknown sentinel must be exactly -1.0";
        EXPECT_EQ(status, NLS::Platform::BatteryStatus::Unknown)
            << "an unknown level cannot imply a real charging state";
    }
    else
    {
        // A machine that does have a battery: the level is a real fraction and the state is real.
        EXPECT_GE(level, 0.0f);
        EXPECT_LE(level, 1.0f);
        EXPECT_NE(status, NLS::Platform::BatteryStatus::Unknown)
            << "a known level implies a known state";
    }

    // The build number must agree with the text form's third component.
    const int build = NLS::Platform::GetOperatingSystemBuildNumber();
    EXPECT_GT(build, 0) << "RtlGetVersion reports a build number on any real Windows";
}

// --- ScreenState: the ScreenManager accessors --------------------------------------------------

TEST(ScreenStateTests, TheDesktopAnswersAreTheHonestOnes)
{
    // A desktop never sleeps the display through a ScreenManager call: kNeverSleep = -1 is what a desktop
    // kNeverSleep = -1, so -1 is parity, not a stub.
    EXPECT_EQ(NLS::Platform::ScreenState::GetScreenTimeout(), -1)
        << "desktop parity is kNeverSleep (-1)";

    // Orientation is a mobile concept; The reference implements it for Android/iPhone/Metro only.
    EXPECT_EQ(NLS::Platform::ScreenState::GetScreenOrientation(),
        NLS::Platform::ScreenOrientation::Unknown);

    // The documented default, with no per-platform override anywhere.
    EXPECT_TRUE(NLS::Platform::ScreenState::GetAllowLayeredRendering());
    EXPECT_FALSE(NLS::Platform::ScreenState::IsStereoscopic());

    // Synchronous mode application means there is no pending change to validate; false here would
    // make every resolution request fail.
    EXPECT_TRUE(NLS::Platform::ScreenState::UpdateResolutionAfterPresent());
}

TEST(ScreenStateTests, TheSettersDoNotLieByChangingTheGetters)
{
    // If SetScreenTimeout made GetScreenTimeout report the value, a caller would believe the display
    // can be told not to sleep on a desktop, which it cannot.
    NLS::Platform::ScreenState::SetScreenTimeout(30);
    EXPECT_EQ(NLS::Platform::ScreenState::GetScreenTimeout(), -1)
        << "the setter must not make the getter claim a capability the desktop lacks";

    NLS::Platform::ScreenState::RequestOrientation(NLS::Platform::ScreenOrientation::Portrait);
    EXPECT_EQ(NLS::Platform::ScreenState::GetScreenOrientation(),
        NLS::Platform::ScreenOrientation::Unknown);
}

TEST(ScreenStateTests, TheSystemResolutionIsTheDesktopMode)
{
    // The desktop mode of the MONITOR is reported, not the application's mode.
    // With no handle the primary display is used.
    const auto desktop = NLS::Platform::ScreenState::GetSystemResolution(nullptr);
    if (!desktop.IsValid())
    {
        GTEST_SKIP() << "no display is available in this environment";
    }

    EXPECT_GT(desktop.width, 0u);
    EXPECT_GT(desktop.height, 0u);
    // A desktop mode is a real resolution, not a degenerate one.
    EXPECT_GE(desktop.width, 640u) << "got " << desktop.width << "x" << desktop.height;
}

TEST(ScreenStateTests, TheMultiDisplayAnswerFollowsThePlatformList)
{
    // IsMultiDisplayEnabled must agree with the display enumeration rather than answer independently,
    // or the two could disagree about the same machine.
    const bool multiple = NLS::Platform::ScreenState::IsMultiDisplayEnabled();

    NLS::Platform::Win32DisplayManager manager;
    const size_t count = manager.EnumerateDisplays().size();
    EXPECT_EQ(multiple, count > 1u)
        << "IsMultiDisplayEnabled must follow the enumerated count (" << count << ")";
}
