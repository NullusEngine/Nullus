#pragma once
#include "PlatformDef.h"
#include <cstdint>
#include <string>

namespace NLS::Platform
{
/** Process DPI scaling request. Platforms without a process-level DPI mode treat the request as satisfied. */
enum class DpiAwareness : uint8_t
{
    Unaware,
    SystemAware,
    PerMonitorAware,
};

/** Configure process DPI scaling before creating the first native window and return the effective mode. */
NLS_PLATFORM_API DpiAwareness DeclareDpiAwareness(DpiAwareness requested);

/** Read the effective process DPI scaling mode. */
NLS_PLATFORM_API DpiAwareness GetCurrentDpiAwareness();

/** A concise description of an effective DPI scaling mode. */
NLS_PLATFORM_API const char* DescribeDpiAwareness(DpiAwareness awareness);

/**
 * Machine and system facts: the subset application code actually branches on.
 *
 * The counterpart in this codebase is PlatformDependent/Win/SystemInfo.cpp, which implements 28 functions; the ones here
 * are the subset application code actually branches on. Each uses the Win32 call that answers the question
 * directly, including the places where the obvious call is the wrong one (see GetOperatingSystem).
 *
 * Everything is a free function rather than a class: there is no state to hold, and a singleton would only
 * add a lifetime question.
 */
// Free functions rather than a nested namespace: the project rule allows at most two namespace
// segments (NLS::<Module>), and four functions do not need a scope of their own.
/**
 * The OS version packed as major*1000 + minor, so
 * comparisons look like `>= 1000` for Windows 10.
 *
 * Uses RtlGetVersion rather than GetVersionEx: GetVersionEx reports the manifest's declared version, not
 * the real one, unless the binary ships a compatibility manifest claiming recent Windows versions. That
 * failure mode is silent and has shipped in commercial software, so the reliable call is used directly.
 */
NLS_PLATFORM_API int GetOperatingSystemNumeric();

/** The OS version as "major.minor.build", for diagnostics rather than comparisons. */
NLS_PLATFORM_API std::string GetOperatingSystem();

/** Installed physical memory in MB, via GlobalMemoryStatusEx. */
NLS_PLATFORM_API int GetPhysicalMemoryMB();

/**
 * Physical processor count, via GetSystemInfo.
 *
 * Distinct from GetLogicalProcessorCount: The reference asks for the physical count here, and code that sizes a
 * thread pool from this number assumes that meaning.
 */
NLS_PLATFORM_API int GetProcessorCount();

/** Logical processor count, the number std::thread::hardware_concurrency reports. */
NLS_PLATFORM_API int GetLogicalProcessorCount();

/**
 * The user's UI language as an ISO code such as "en-US", via GetUserDefaultUILanguage.
 * SystemInfo.cpp:545).
 *
 * Returns an ISO string rather than a large language enum: that table has no
 * consumer here, and a locale lookup needs the string.
 */
NLS_PLATFORM_API std::string GetSystemLanguageISO();

/**
 * The per-user directory for application data that must survive updates.
 *
 * The counterpart in this codebase is systeminfo::GetPersistentDataPath (PlatformDependent/Win/SystemInfo.cpp:391).
 *
 * @note Returns %LOCALAPPDATA%, matching where Nullus's existing pipeline and shader caches already
 *       live -- NOT AppData\LocalLow. LocalLow suits for sandboxed hosts; redirecting an
 *       existing installation would orphan every cache written so far. A caller that specifically
 *       needs LocalLow must ask for it explicitly rather than assume this returns it.
 *
 * The directory is NOT created: The reference does not create it either, and a failed permission check would
 * otherwise look like a successful call.
 */
NLS_PLATFORM_API std::string GetPersistentDataPath();

/**
 * The machine-wide directory for data shared between users (%PROGRAMDATA%).
 *
 * Uses CSIDL_COMMON_APPDATA. Kept separate
 * from the per-user path because installing shared resources and writing per-user state are different
 * questions. Not created, same reasoning as above.
 */
NLS_PLATFORM_API std::string GetCommonPersistentDataPath();

/**
 * The per-user temporary directory, without a trailing separator.
 *
 * Uses GetTempPathW. This is the base directory
 * only -- callers append their own subdirectory, because files placed directly in %TEMP% make cleanup
 * guesswork.
 */
NLS_PLATFORM_API std::string GetTemporaryCachePath();

/**
 * Format a Win32 error code as text, e.g. "Access is denied.".
 *
 * The counterpart in this codebase is winutils::ErrorCodeToMsg (PlatformDependent/Win/WinUtils.cpp:322):
 * FormatMessageW with FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
 * FORMAT_MESSAGE_IGNORE_INSERTS, falling back to "Unknown error [<code>]" when the system cannot
 * explain it. Nullus had no FormatMessage call anywhere, so every Win32 failure surfaced as a bare
 * number. The trailing CR/LF that FormatMessage appends is stripped, because callers embed the text
 * in their own messages.
 */
NLS_PLATFORM_API std::string Win32ErrorToMessage(unsigned int code);

/**
 * Whether this binary is a 64-bit build.
 *
 * The counterpart in this codebase is the static Is64BitWindows (SystemInfo.cpp:45-56), which is a COMPILE-TIME
 * constant, not an API call -- the binary's own bitness is known when it is built. Kept that way
 * deliberately: a runtime IsWow64Process query answers a different question (see Is64BitOs).
 */
[[nodiscard]] NLS_PLATFORM_API bool Is64BitWindows();

/**
 * Whether the operating system is 64-bit, which can differ from the binary: a 32-bit process runs
 * on a 64-bit OS under WOW64. The reference does not expose this separately (its Is64BitWindows answers the
 * binary question), but a caller deciding which native libraries it may load needs the OS answer.
 * Uses IsWow64Process on the current process.
 */
[[nodiscard]] NLS_PLATFORM_API bool Is64BitOs();

/**
 * The processor's marketing name, e.g. "AMD Ryzen 7 5800X 8-Core Processor".
 *
 * The counterpart in this codebase is systeminfo::GetProcessorType (SystemInfo.cpp:191-208), which reads
 * HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0 ProcessorNameString and then collapses runs of
 * whitespace -- the registry value routinely contains them, and returning it verbatim makes log lines
 * and settings UI look broken. Returns an empty string when the key is unreadable.
 */
NLS_PLATFORM_API std::string GetProcessorType();

/**
 * The processor's nominal clock in MHz, from the same registry key's "~MHz" value.
 * SystemInfo.cpp:210-214). Returns 0 when unavailable, which callers read as "unknown".
 */
NLS_PLATFORM_API int GetProcessorFrequencyMHz();

/**
 * The number of PHYSICAL processor cores.
 *
 * Distinct from GetProcessorCount, which returns SYSTEM_INFO.dwNumberOfProcessors -- the LOGICAL
 * count. The physical count needs GetLogicalProcessorInformation
 * and counts RelationProcessorCore entries, the same enumeration its DetectProcessorCores needs for
 * per-core affinity masks. A machine with SMT reports twice as many logical as physical, so code
 * sizing work per physical core needs this and cannot derive it from GetProcessorCount.
 */
NLS_PLATFORM_API int GetPhysicalProcessorCount();

/**
 * The affinity mask of physical core `core`, or 0xffffffff when the core does not exist or the
 * enumeration failed.
 *
 * A physical core can cover more than one logical processor under SMT, which is why the answer is a
 * mask rather than an index: pinning work to a core means pinning to all of its logical processors.
 */
NLS_PLATFORM_API unsigned long long GetCoreAffinityMask(unsigned int core);

/**
 * Total page file size in MB, i.e. MEMORYSTATUSEX.ullTotalPageFile.
 * This is what Windows calls "system paged memory", not physical RAM -- GetPhysicalMemoryMB covers
 * the latter, and conflating them is how a memory budget gets computed against the wrong number.
 */
NLS_PLATFORM_API int GetSystemPagedMemoryMB();

/**
 * Used page file in MB: ullTotalPageFile minus ullAvailPageFile.
 */
NLS_PLATFORM_API int GetUsedSystemPagedMemoryMB();

/**
 * This process's private committed memory in MB, from PROCESS_MEMORY_COUNTERS_EX.PrivateUsage.
 *
 * Rounds UP: it adds 1MB-1 before dividing, so
 * a process using a few bytes of private memory reports 1 rather than 0. Kept, because reporting 0 for
 * a live allocation reads as "nothing allocated".
 */
NLS_PLATFORM_API int GetUsedVirtualMemoryMB();

/**
 * The summed size of the process's loaded modules in MB.
 * Useful for judging how much of the address space the executable plus its DLLs occupy.
 */
NLS_PLATFORM_API int GetExecutableSizeMB();

/**
 * The computer's name, via GetComputerNameW. Empty when the call
 * fails, which happens in some sandboxed contexts.
 */
NLS_PLATFORM_API std::string GetDeviceName();

/**
 * The machine's manufacturer and model, e.g. "LENOVO 82B1".
 *
 * The reference queries WMI (Win32_ComputerSystem Manufacturer/Model, SystemInfo.cpp:1112-1140). This reads
 * the registry keys WMI itself reads (HARDWARE\\DESCRIPTION\\System\\BIOS SystemManufacturer and
 * SystemProductName) instead: COM/WMI is a heavy dependency for two strings, and adding a COM
 * apartment to a library callable from any thread invites lifetime bugs. The answers correspond; the
 * source differs, and that is stated rather than hidden.
 */
NLS_PLATFORM_API std::string GetDeviceModel();

/**
 * The operating system family name, always the literal "Windows".
 *
 * Returned as a constant rather than derived: every caller that branches on the OS family already
 * knows it is Windows, and a value computed at runtime could disagree with itself across calls.
 */
NLS_PLATFORM_API std::string GetDeviceSystemName();

/**
 * The operating system version string. The reference returns GetOperatingSystem() here (:1163-1167); this
 * does the same, so the two cannot disagree.
 */
NLS_PLATFORM_API std::string GetDeviceSystemVersion();

/**
 * A per-install machine identifier, from SOFTWARE\\Microsoft\\Cryptography MachineGuid.
 *
 * Deliberately not a hardware serial: hardware changes, and an identifier that changes invalidates
 * every saved preference keyed on it. MachineGuid is what Windows itself assigns per installation.
 * The identifier is per-installation by design, so a machine that gains or loses hardware keeps the
 * same identity and its saved preferences still resolve.
 */
NLS_PLATFORM_API std::string GetDeviceUniqueIdentifier();

/**
 * The machine's serial number.
 *
 * The reference queries WMI Win32_BIOS SerialNumber (SystemInfo.cpp:1009-1020). Same reasoning as
 * GetDeviceModel: the registry value WMI reads is used instead of standing up COM. Falls back from
 * the baseboard serial to the system serial when the first is absent.
 */
NLS_PLATFORM_API std::string GetBIOSIdentifier();

/**
 * The MAC address of the first non-loopback adapter, formatted "AA:BB:CC:DD:EE:FF".
 *
 * Walks IP_ADAPTER_ADDRESSES from GetAdaptersAddresses. Loopback adapters
 * and adapters whose address is entirely zero are skipped: reporting 00:00:00:00:00:00 as the
 * machine's address is worse than reporting none. Empty when no suitable adapter exists.
 */
NLS_PLATFORM_API std::string GetMacAddress();

/**
 * The battery state.
 *
 * The enumerators keep the classic k prefix (kBatteryStatusUnknown, ...) and an explicit ordering --
 * Unknown, Charging, Discharging, NotCharging, Full -- rather than being renamed for style. The
 * spelling and order are the contract: a caller mapping a stored value to a state depends on them,
 * and a reordering would silently change which state a stored number means.
 */
enum class BatteryStatus
{
    Unknown,
    Charging,
    Discharging,
    NotCharging,
    Full,
};

/**
 * The battery charge as a fraction in [0, 1], or -1 when the platform cannot say.
 *
 * Returns -1.0f (kBatteryLevelUnknown) when SYSTEM_POWER_STATUS reports BatteryLifePercent == 255.
 * Returning 0 instead would tell a caller the battery is empty, which on a desktop with no battery at
 * all is both false and alarming -- so the sentinel is kept rather than clamped.
 */
NLS_PLATFORM_API float GetBatteryLevel();

/**
 * The battery state, from ACLineStatus and the charge level.
 *
 * The test order matters: on mains with level >= 1.0 the answer is Full, checked BEFORE the general
 * plugged-in case, so a charged battery reports Full rather than Charging. AC and level each report
 * 255 when unknown, and the result is then Unknown.
 */
NLS_PLATFORM_API BatteryStatus GetBatteryStatus();

/**
 * The operating system build number, from RtlGetVersion's dwBuildNumber. This is the same call
 * GetOperatingSystemNumeric already makes, so it
 * reads the cached version rather than querying the OS again. Returns 0 when unavailable.
 */
NLS_PLATFORM_API int GetOperatingSystemBuildNumber();

/**
 * Bytes available to this caller on the volume containing `path`; 0 when it cannot be determined.
 *
 * The counterpart in this codebase is LocalFileSystemWindowsShared::GetAvailableDiskSpace, which calls
 * GetDiskFreeSpaceExW and uses the lpFreeBytesAvailable output. the documented reason is why that
 * one rather than lpTotalNumberOfFreeBytes: it accounts for disk quota management (KB231497), so it
 * reports what this user may actually write rather than space they are not entitled to.
 */
[[nodiscard]] NLS_PLATFORM_API unsigned long long GetAvailableDiskSpace(const std::string& path);

/**
 * The vendor and application names, for paths and window titles, with `outVendor`/`outApplication`
 * overwritten. Returns false when no name could be determined.
 *
 * An external app.info file would be one source for these names; Nullus has no such file, so the
 * application name comes from the running executable and a vendor name is stated explicitly.
 * Absent values report "Unknown Vendor" / "Unknown Application" rather than an empty string, so a
 * caller rendering a title never produces a dangling separator.
 */
NLS_PLATFORM_API bool GetApplicationVendorAndName(std::string& outVendor, std::string& outApplication);
} // namespace NLS::Platform
