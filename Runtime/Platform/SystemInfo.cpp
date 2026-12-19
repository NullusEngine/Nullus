#include "Platform/SystemInfo.h"

#include "Process/Process.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// winsock2.h MUST precede Windows.h: WIN32_LEAN_AND_MEAN keeps Windows.h from pulling in winsock.h,
// and iphlpapi.h needs the winsock2 declarations (IP_ADAPTER_ADDRESSES, AF_UNSPEC). Including it after
// Windows.h instead would either fail on missing types or, worse, include the old winsock.h and conflict.
#include <winsock2.h>
#include <Windows.h>
#include <Shlobj.h>
#include <Psapi.h>
#include <TlHelp32.h>
#include <iphlpapi.h>

#if defined(_WIN32)
namespace
{
// Wide string to UTF-8 with a trailing-null trim, the conversion the narrow accessors in this file
// use. Windows APIs fill a wchar_t buffer; everything exported here is std::string.
std::string WideToUtf8(const wchar_t* wide)
{
    if (wide == nullptr)
        return {};
    char utf8[MAX_PATH * 4]{};
    if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, static_cast<int>(sizeof(utf8)),
            nullptr, nullptr) <= 0)
        return {};
    return utf8;
}
} // namespace
#endif

#endif

#if !defined(_WIN32)
namespace
{
/// Returns the first non-empty environment variable, or an empty string.
std::string EnvironmentValue(const char* name)
{
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' ? std::string(value) : std::string {};
}

/**
 * @brief Resolves a directory under the per-user base for the platform.
 * @param xdgVariable Environment variable that overrides the base on Linux, or null.
 * @param linuxFallback Path relative to $HOME when the variable is unset.
 * @param appleRelative Path relative to $HOME on macOS.
 * @return The absolute directory, or an empty string when $HOME is unavailable.
 * @note Linux follows the XDG base directory specification; macOS uses the Apple file system
 *       layout. Windows has its own shell-API branches and never reaches this helper.
 */
std::string UserBaseDirectory(const char* xdgVariable, const char* linuxFallback, const char* appleRelative)
{
#if defined(__APPLE__)
    const std::string home = EnvironmentValue("HOME");
    if (home.empty())
        return {};
    return home + "/" + appleRelative;
#else
    if (xdgVariable != nullptr)
    {
        const std::string configured = EnvironmentValue(xdgVariable);
        if (!configured.empty())
            return configured;
    }
    const std::string home = EnvironmentValue("HOME");
    if (home.empty())
        return {};
    return home + "/" + linuxFallback;
#endif
}
} // namespace
#endif

namespace NLS::Platform
{
#if defined(_WIN32)
namespace
{
// RtlGetVersion lives in ntdll and is the call that actually reports the running OS. GetVersionEx
// reports what the binary's manifest claims, which is wrong (and silently so) for any binary that does
// not declare recent Windows support.
using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);

const RTL_OSVERSIONINFOW& QueryOsVersion()
{
    // Cached: the version cannot change while the process runs, and the LoadLibrary/GetProcAddress pair
    // is not free.
    static RTL_OSVERSIONINFOW info{};
    static bool queried = false;
    if (!queried)
    {
        queried = true;
        info.dwOSVersionInfoSize = sizeof(info);
        if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"))
        {
            const auto fn = reinterpret_cast<RtlGetVersionFn>(
                GetProcAddress(ntdll, "RtlGetVersion"));
            if (fn != nullptr && fn(&info) != 0)
                info = RTL_OSVERSIONINFOW{};  // leave zeros rather than a half-filled struct
        }
    }
    return info;
}

// Windows LANGID -> BCP-47-ish tag. Only the common UI languages are named; anything else falls back to
// a numeric tag so the caller still learns that it is not one of the known ones instead of getting
// "en-US" by accident. Deliberately a table rather than a switch chain (project rule), and deliberately
// short: the full Windows language list is mostly locales no UI here supports.
struct LanguageEntry
{
    WORD langId;
    const char* iso;
};

const LanguageEntry kLanguages[] = {
    { 0x09, "en" },     // English
    { 0x0c, "fr" },     // French
    { 0x07, "de" },     // German
    { 0x10, "it" },     // Italian
    { 0x0a, "es" },     // Spanish
    { 0x11, "ja" },     // Japanese
    { 0x12, "ko" },     // Korean
    { 0x04, "zh" },     // Chinese
    { 0x19, "ru" },     // Russian
    { 0x16, "pt" },     // Portuguese
    { 0x15, "pl" },     // Polish
    { 0x1f, "tr" },     // Turkish
    { 0x13, "nl" },     // Dutch
    { 0x1d, "sv" },     // Swedish
    { 0x0e, "hu" },     // Hungarian
    { 0x05, "cs" },     // Czech
    { 0x08, "el" },     // Greek
    { 0x0d, "he" },     // Hebrew
    { 0x0f, "fi" },     // Finnish
    { 0x1a, "hr" },     // Croatian
    { 0x1b, "sk" },     // Slovak
    { 0x18, "sl" },     // Slovenian
    { 0x1e, "th" },     // Thai
    { 0x2a, "vi" },     // Vietnamese
    { 0x01, "ar" },     // Arabic
};
} // namespace
#endif

int GetOperatingSystemNumeric()
{
#if defined(_WIN32)
    const RTL_OSVERSIONINFOW& info = QueryOsVersion();
    // the packing: major*1000 + minor, so Windows 10 (10.0) reads as 10000 and Windows 7 (6.1) as
    // 6001. Matches GetOperatingSystemNumeric's contract rather than an independent convention.
    return static_cast<int>(info.dwMajorVersion * 1000u + info.dwMinorVersion);
#else
    return 0;
#endif
}

std::string GetOperatingSystem()
{
#if defined(_WIN32)
    const RTL_OSVERSIONINFOW& info = QueryOsVersion();
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%u.%u.%u",
        static_cast<unsigned>(info.dwMajorVersion),
        static_cast<unsigned>(info.dwMinorVersion),
        static_cast<unsigned>(info.dwBuildNumber));
    return buffer;
#else
    return {};
#endif
}

int GetPhysicalMemoryMB()
{
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status) == 0)
        return 0;
    // The reference divides by 1048576 and truncates (SystemInfo.cpp:319-329); kept so the number agrees.
    return static_cast<int>(status.ullTotalPhys / 1048576ull);
#else
    return 0;
#endif
}

int GetProcessorCount()
{
#if defined(_WIN32)
    SYSTEM_INFO systemInfo{};
    systemInfo.dwNumberOfProcessors = 1;
    GetSystemInfo(&systemInfo);
    return static_cast<int>(systemInfo.dwNumberOfProcessors);
#else
    return 0;
#endif
}

int GetLogicalProcessorCount()
{
#if defined(_WIN32)
    // GetSystemInfo reports the logical processors as seen by this process, which is what a thread pool
    // should size against. Kept separate from GetProcessorCount because that name means the physical
    // count and callers assume that meaning.
    return GetProcessorCount();
#else
    return 0;
#endif
}

std::string GetSystemLanguageISO()
{
#if defined(_WIN32)
    const LANGID id = GetUserDefaultUILanguage();
    // The primary language is the low 10 bits; sublanguage (region) is the rest. Only the primary is
    // mapped, because the table is about which language the UI is in.
    const WORD primary = static_cast<WORD>(id & 0x3ffu);
    for (const auto& entry : kLanguages)
    {
        if (entry.langId == primary)
            return entry.iso;
    }
    char fallback[16];
    std::snprintf(fallback, sizeof(fallback), "und-0x%04x", static_cast<unsigned>(primary));
    return fallback;
#else
    return {};
#endif
}
std::string GetPersistentDataPath()
{
#if defined(_WIN32)
    // %LOCALAPPDATA% via the shell API rather than getenv: the variable can be absent or stale in
    // some launch contexts, and SHGetFolderPathW resolves the real known folder.
    //
    // The reference asks for FOLDERID_LocalAppDataLow here (SystemInfo.cpp:406-414) -- AppData\LocalLow. This
    // returns Local deliberately: Nullus's existing pipeline and shader caches are already under
    // AppData\Local (DX12PipelineCacheBlobUtils.cpp:54, ShaderCompiler.cpp:784), and changing the base
    // directory would orphan them.
    wchar_t buffer[MAX_PATH]{};
    if (SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, buffer) == S_OK)
    {
        // The Windows build uses the wide-character API throughout and the narrow std::string here is
        // the UTF-8 path form the rest of the engine passes around, so the conversion is explicit
        // rather than relying on an implicit copy of a wchar_t buffer.
        char utf8[MAX_PATH * 4]{};
        if (WideCharToMultiByte(CP_UTF8, 0, buffer, -1, utf8, static_cast<int>(sizeof(utf8)),
                nullptr, nullptr) > 0)
            return utf8;
    }
    // No known folder resolved: fall back to the environment variable rather than invent a path the
    // caller may not be able to write.
    if (const char* localAppData = std::getenv("LOCALAPPDATA");
        localAppData != nullptr && localAppData[0] != '\0')
        return localAppData;
#else
    // XDG_DATA_HOME, or ~/.local/share. macOS keeps application data under Application Support.
    return UserBaseDirectory("XDG_DATA_HOME", ".local/share", "Library/Application Support");
#endif
    return {};
}

std::string GetCommonPersistentDataPath()
{
#if defined(_WIN32)
    // %PROGRAMDATA%, the machine-wide application data directory (CSIDL_COMMON_APPDATA).
    wchar_t buffer[MAX_PATH]{};
    if (SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, SHGFP_TYPE_CURRENT, buffer) == S_OK)
    {
        char utf8[MAX_PATH * 4]{};
        if (WideCharToMultiByte(CP_UTF8, 0, buffer, -1, utf8, static_cast<int>(sizeof(utf8)),
                nullptr, nullptr) > 0)
            return utf8;
    }
#elif defined(__APPLE__)
    // Shared across users, so it does not depend on $HOME.
    return "/Library/Application Support";
#else
    // The prefix the XDG specification suggests for machine-wide data.
    return "/usr/local/share";
#endif
    return {};
}

std::string GetTemporaryCachePath()
{
#if defined(_WIN32)
    // GetTempPathW. It reports the per-user temp directory
    // and honours TMP/TEMP when the user set them.
    wchar_t widePath[MAX_PATH]{};
    const DWORD length = GetTempPathW(MAX_PATH, widePath);
    if (length > 0 && length < MAX_PATH)
    {
        char utf8[MAX_PATH * 4]{};
        if (WideCharToMultiByte(CP_UTF8, 0, widePath, -1, utf8, static_cast<int>(sizeof(utf8)),
                nullptr, nullptr) > 0)
        {
            // GetTempPathW returns a trailing separator. Left in place, paths composed with
            // operator/ would contain a doubled separator: harmless to Win32, but it makes logged
            // paths look wrong and defeats string comparison between otherwise equal paths.
            std::string result = utf8;
            while (!result.empty() && (result.back() == '\\' || result.back() == '/'))
                result.pop_back();
            return result;
        }
    }
#else
    // XDG_CACHE_HOME, or ~/.cache. macOS keeps caches under Library/Caches.
    return UserBaseDirectory("XDG_CACHE_HOME", ".cache", "Library/Caches");
#endif
    return {};
}

std::string Win32ErrorToMessage(const unsigned int code)
{
#if defined(_WIN32)
    // The flags matter individually: ALLOCATE_BUFFER because FormatMessage owns the
    // buffer it builds, FROM_SYSTEM because the text comes from the OS message table, IGNORE_INSERTS
    // because no argument array is supplied and insertion sequences would otherwise be left unexpanded.
    LPWSTR buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
        FORMAT_MESSAGE_IGNORE_INSERTS;
    if (FormatMessageW(flags, nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
            reinterpret_cast<LPWSTR>(&buffer), 0, nullptr) == 0 || buffer == nullptr)
    {
        char fallback[64];
        std::snprintf(fallback, sizeof(fallback), "Unknown error [%u]", code);
        return fallback;
    }

    char utf8[1024];
    std::string result;
    if (WideCharToMultiByte(CP_UTF8, 0, buffer, -1, utf8, static_cast<int>(sizeof(utf8)),
            nullptr, nullptr) > 0)
        result = utf8;
    LocalFree(buffer);

    // FormatMessage appends \r\n. Callers embed this text in their own message, so an embedded
    // newline would break the sentence when the text is embedded mid-line.
    while (!result.empty() && (result.back() == '\n' || result.back() == '\r' || result.back() == ' '))
        result.pop_back();
    if (result.empty())
    {
        std::snprintf(utf8, sizeof(utf8), "Unknown error [%u]", code);
        result = utf8;
    }
    return result;
#else
    (void)code;
    return {};
#endif
}

bool Is64BitWindows()
{
#if defined(_WIN64)
    // A compile-time answer, because a 64-bit binary can only run on a
    // 64-bit OS. No API call is needed or correct here.
    return true;
#else
    return false;
#endif
}

bool Is64BitOs()
{
#if defined(_WIN64)
    // A 64-bit process only runs on a 64-bit OS.
    return true;
#elif defined(_WIN32)
    // A 32-bit process may be on a 64-bit OS under WOW64. IsWow64Process reports the process's view,
    // so it is true exactly when the OS is 64-bit and this binary is 32-bit.
    BOOL wow64 = FALSE;
    if (IsWow64Process(GetCurrentProcess(), &wow64) != 0)
        return wow64 != FALSE;
    return false;
#else
    return false;
#endif
}

unsigned long long GetAvailableDiskSpace(const std::string& path)
{
#if defined(_WIN32)
    if (path.empty())
        return 0ull;

    wchar_t widePath[MAX_PATH * 4]{};
    if (MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, widePath,
            static_cast<int>(sizeof(widePath) / sizeof(widePath[0]))) <= 0)
        return 0ull;

    // GetDiskFreeSpaceExW with lpFreeBytesAvailable, matching that choice and its stated reason:
    // this accounts for quota management (KB231497), so it is the space this caller may actually write.
    ULARGE_INTEGER available{};
    ULARGE_INTEGER total{};
    ULARGE_INTEGER totalFree{};
    if (GetDiskFreeSpaceExW(widePath, &available, &total, &totalFree) == 0)
        return 0ull;
    return static_cast<unsigned long long>(available.QuadPart);
#else
    (void)path;
    return 0ull;
#endif
}

bool GetApplicationVendorAndName(std::string& outVendor, std::string& outApplication)
{
    // An external app.info file would supply these; Nullus has no such file, so the identity comes from
    // the executable plus an explicit vendor name, with "Unknown" fallbacks rather than empty strings.
    // Nullus has no such file; the vendor is taken from the executable's directory layout when it
    // looks like a packaged build, and the application name from the executable itself, which is the
    // one piece of identity every launch has.
    outVendor.clear();
    outApplication.clear();

    // GetCurrentExecutablePath returns a path, not a string.
    if (const std::filesystem::path executable = GetCurrentExecutablePath(); !executable.empty())
        outApplication = executable.stem().string();

    if (outApplication.empty())
    {
        outVendor = "Unknown Vendor";
        outApplication = "Unknown Application";
        return false;
    }

    outVendor = "Nullus";
    return true;
}

#if defined(_WIN32)
namespace
{
// The affinity mask of each PHYSICAL core, from GetLogicalProcessorInformation.
//
// The reference does the same enumeration lazily into globals (DetectProcessorCores). A function-local static
// gives the same one-pass behaviour without process-wide mutable state, because the enumeration is not
// free and both GetPhysicalProcessorCount and GetCoreAffinityMask need the same pass.
//
// A RelationProcessorCore entry's ProcessorMask can cover several logical processors under SMT, so the
// masks -- not a single bit -- are what gets stored.
const std::vector<unsigned long long>& EnumeratePhysicalCores()
{
    static const std::vector<unsigned long long> cores = []()
    {
        std::vector<unsigned long long> result;
        DWORD needed = 0u;
        // First call with a null buffer is the documented size probe; it fails with
        // ERROR_INSUFFICIENT_BUFFER when there is something to read.
        if (GetLogicalProcessorInformation(nullptr, &needed) != 0 ||
            GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed == 0u)
            return result;

        std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> buffer(
            needed / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION) + 1u);
        if (GetLogicalProcessorInformation(buffer.data(), &needed) == 0)
            return result;

        const size_t count = needed / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
        for (size_t index = 0u; index < count; ++index)
        {
            if (buffer[index].Relationship == RelationProcessorCore)
                result.push_back(
                    static_cast<unsigned long long>(buffer[index].ProcessorMask));
        }
        return result;
    }();
    return cores;
}
} // namespace
#endif
std::string GetProcessorType()
{
#if defined(_WIN32)
    // The reference reads HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0 ProcessorNameString, then collapses
    // runs of whitespace (SystemInfo.cpp:191-208). The registry value routinely contains long runs of
    // spaces; returning it verbatim makes log lines and settings UI look wrong.
    char buffer[256]{};
    DWORD size = static_cast<DWORD>(sizeof(buffer));
    const LONG status = RegGetValueW(HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
        RRF_RT_REG_SZ, nullptr, buffer, &size);
    if (status != ERROR_SUCCESS || size == 0u)
        return {};

    std::string raw(buffer);
    std::string collapsed;
    collapsed.reserve(raw.size());
    for (size_t index = 0u; index < raw.size(); ++index)
    {
        const bool isSpace = raw[index] == ' ' || raw[index] == '\\t' || raw[index] == '\\n' ||
            raw[index] == '\\r';
        if (isSpace)
        {
            // the rule: drop the space when nothing has been kept yet, or when the next character
            // is also a space. That turns a run into exactly one separator while keeping a single
            // space between words.
            const bool nextIsSpace = index + 1u < raw.size() &&
                (raw[index + 1u] == ' ' || raw[index + 1u] == '\\t' || raw[index + 1u] == '\\n' ||
                    raw[index + 1u] == '\\r');
            if (collapsed.empty() || nextIsSpace)
                continue;
        }
        collapsed += raw[index];
    }
    // Trim a trailing separator left by the collapse.
    while (!collapsed.empty() && collapsed.back() == ' ')
        collapsed.pop_back();
    return collapsed;
#else
    return {};
#endif
}

int GetProcessorFrequencyMHz()
{
#if defined(_WIN32)
    // The same registry key's "~MHz" value.
    DWORD mhz = 0u;
    DWORD size = static_cast<DWORD>(sizeof(mhz));
    if (RegGetValueW(HKEY_LOCAL_MACHINE,
            L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz",
            RRF_RT_REG_DWORD, nullptr, &mhz, &size) != ERROR_SUCCESS)
        return 0;
    return static_cast<int>(mhz);
#else
    return 0;
#endif
}

unsigned long long GetCoreAffinityMask(const unsigned int core)
{
#if defined(_WIN32)
    const auto& physicalCores = EnumeratePhysicalCores();
    if (physicalCores.empty())
        return 0xffffffffull;
    // The reference returns the whole mask for the core (SystemInfo.cpp:309-317): under SMT a physical core
    // owns several logical processors, and pinning work to it means pinning to all of them.
    if (core < physicalCores.size())
        return static_cast<unsigned long long>(physicalCores[core]);
    return 0xffffffffull;
#else
    (void)core;
    return 0xffffffffull;
#endif
}

int GetPhysicalProcessorCount()
{
#if defined(_WIN32)
    // Physical cores, as the core enumeration derives them (SystemInfo.cpp:303). Distinct from
    // GetProcessorCount, which reports the LOGICAL count from GetSystemInfo.
    return static_cast<int>(EnumeratePhysicalCores().size());
#else
    return 0;
#endif
}

int GetSystemPagedMemoryMB()
{
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status) == 0)
        return 0;
    return static_cast<int>(status.ullTotalPageFile / 1048576ull);
#else
    return 0;
#endif
}

int GetUsedSystemPagedMemoryMB()
{
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status) == 0)
        return 0;
    // Used page file = total minus available.
    const unsigned long long used = status.ullTotalPageFile > status.ullAvailPageFile
        ? status.ullTotalPageFile - status.ullAvailPageFile : 0ull;
    return static_cast<int>(used / 1048576ull);
#else
    return 0;
#endif
}

int GetUsedVirtualMemoryMB()
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)) == 0)
        return 0;
    // The reference rounds UP (SystemInfo.cpp:352-361): it adds (1MB - 1) before dividing so a few bytes of
    // private memory report 1 rather than 0. Reporting 0 for a live allocation reads as "none".
    const SIZE_T megabyte = 1024u * 1024u;
    return static_cast<int>((counters.PrivateUsage + megabyte - 1u) / megabyte);
#else
    return 0;
#endif
}

int GetExecutableSizeMB()
{
#if defined(_WIN32)
    // Sum of the process's loaded modules.
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0u);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;

    unsigned long long totalBytes = 0ull;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Module32FirstW(snapshot, &entry) != 0)
    {
        do
        {
            totalBytes += static_cast<unsigned long long>(entry.modBaseSize);
            entry.dwSize = sizeof(entry);
        } while (Module32NextW(snapshot, &entry) != 0);
    }
    CloseHandle(snapshot);
    return static_cast<int>(totalBytes / (1024ull * 1024ull));
#else
    return 0;
#endif
}


#if defined(_WIN32)
namespace
{
// One REG_SZ value as UTF-8, or empty when the key or value is absent.
//
// Several accessors read string values from the same registry area, so the RegGetValueW plumbing,
// the size probe and the wide-to-UTF-8 conversion live here once. Absence is reported as an empty
// string rather than a placeholder: these values label settings and diagnostics, and a fabricated
// name is harder to notice than a missing one.
std::string ReadRegistryString(const HKEY root, const wchar_t* subKey, const wchar_t* valueName)
{
    DWORD size = 0u;
    // Size probe: RegGetValueW returns ERROR_MORE_DATA and fills `size` with the byte count needed.
    if (RegGetValueW(root, subKey, valueName, RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS)
        return {};
    if (size == 0u)
        return {};

    std::vector<wchar_t> buffer((size / sizeof(wchar_t)) + 1u, L'\0');
    DWORD read = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    if (RegGetValueW(root, subKey, valueName, RRF_RT_REG_SZ, nullptr, buffer.data(), &read) != ERROR_SUCCESS)
        return {};
    return WideToUtf8(buffer.data());
}
} // namespace
#endif
std::string GetDeviceName()
{
#if defined(_WIN32)
    // GetComputerNameW. The size is in/out: on failure with
    // ERROR_BUFFER_OVERFLOW a larger buffer would be needed, but a computer name is capped well
    // below this size, so one attempt is enough and a failure means the call is unavailable.
    wchar_t name[256]{};
    DWORD size = static_cast<DWORD>(sizeof(name) / sizeof(name[0]));
    if (GetComputerNameW(name, &size) == 0)
        return {};
    return WideToUtf8(name);
#else
    return {};
#endif
}

std::string GetDeviceModel()
{
#if defined(_WIN32)
    // The registry values WMI reads for Win32_ComputerSystem. The reference queries WMI directly
    // (SystemInfo.cpp:1112-1140); COM is a heavy dependency for two strings and needs an apartment,
    // so the underlying keys are used instead. Manufacturer and model are joined when both exist,
    // matching the shape the fallback eventually produces.
    const std::string manufacturer = ReadRegistryString(HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemManufacturer");
    const std::string product = ReadRegistryString(HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemProductName");

    if (manufacturer.empty())
        return product;
    if (product.empty())
        return manufacturer;
    return manufacturer + " " + product;
#else
    return {};
#endif
}

std::string GetDeviceSystemName()
{
#if defined(_WIN32)
    // This is unused and returns the literal (SystemInfo.cpp:1157-1161). The literal is kept
    // rather than derived, so a caller comparing against that answer gets the same string.
    return "Windows";
#else
    return {};
#endif
}

std::string GetDeviceSystemVersion()
{
    // The reference returns GetOperatingSystem() here (SystemInfo.cpp:1163-1167). Calling it rather than
    // formatting the version again is what keeps the two accessors from drifting apart.
    return GetOperatingSystem();
}

std::string GetDeviceUniqueIdentifier()
{
#if defined(_WIN32)
    // MachineGuid is the identifier Windows assigns per installation. A hardware serial would change
    // when hardware does, invalidating every preference keyed on it.
    return ReadRegistryString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid");
#else
    return {};
#endif
}

std::string GetBIOSIdentifier()
{
#if defined(_WIN32)
    // The reference queries WMI Win32_BIOS SerialNumber (SystemInfo.cpp:1009-1020); the registry values WMI
    // reads are used for the same COM-avoidance reason as GetDeviceModel. Machines that report no
    // baseboard serial exist, hence the fallback to the system serial.
    const std::string baseboard = ReadRegistryString(HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"BaseBoardSerialNumber");
    if (!baseboard.empty())
        return baseboard;
    return ReadRegistryString(HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemSerialNumber");
#else
    return {};
#endif
}

std::string GetMacAddress()
{
#if defined(_WIN32)
    // GetAdaptersAddresses grows its buffer on demand: the first call returns ERROR_BUFFER_OVERFLOW
    // and fills in the required size. The retry is bounded because an unbounded loop a driver can
    // provoke is worse than returning no address.
    ULONG size = 15u * 1024u;
    std::vector<unsigned char> storage;
    IP_ADAPTER_ADDRESSES* addresses = nullptr;
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        storage.assign(size, 0u);
        addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data());
        const ULONG result = GetAdaptersAddresses(AF_UNSPEC,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
            nullptr, addresses, &size);
        if (result == NO_ERROR)
            break;
        addresses = nullptr;
        if (result != ERROR_BUFFER_OVERFLOW)
            return {};
    }
    if (addresses == nullptr)
        return {};

    for (IP_ADAPTER_ADDRESSES* adapter = addresses; adapter != nullptr; adapter = adapter->Next)
    {
        // Loopback is never the machine's identity, and a down Wi-Fi adapter reports an all-zero
        // address that would be worse to publish than to omit.
        if (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        if (adapter->PhysicalAddressLength != 6u)
            continue;
        const bool allZero = std::all_of(adapter->PhysicalAddress,
            adapter->PhysicalAddress + 6,
            [](const unsigned char value) { return value == 0u; });
        if (allZero)
            continue;

        char formatted[18]{};
        std::snprintf(formatted, sizeof(formatted), "%02X:%02X:%02X:%02X:%02X:%02X",
            adapter->PhysicalAddress[0], adapter->PhysicalAddress[1],
            adapter->PhysicalAddress[2], adapter->PhysicalAddress[3],
            adapter->PhysicalAddress[4], adapter->PhysicalAddress[5]);
        return formatted;
    }
    return {};
#else
    return {};
#endif
}

float GetBatteryLevel()
{
#if defined(_WIN32)
    SYSTEM_POWER_STATUS power{};
    if (GetSystemPowerStatus(&power) == 0)
        return -1.0f;
    // 255 is the documented "unknown" value for this field; it is what a machine with no battery
    // reports. The reference returns kBatteryLevelUnknown (-1.0f) here (SystemInfo.cpp:69-80).
    if (power.BatteryLifePercent == 255u)
        return -1.0f;
    return static_cast<float>(power.BatteryLifePercent) / 100.0f;
#else
    return -1.0f;
#endif
}

BatteryStatus GetBatteryStatus()
{
#if defined(_WIN32)
    SYSTEM_POWER_STATUS power{};
    if (GetSystemPowerStatus(&power) == 0)
        return BatteryStatus::Unknown;

    // 255 means unknown for both fields. A machine without a battery reports AC power with an unknown
    // charge level, so the level has to gate the answer too: reporting Charging there would contradict
    // GetBatteryLevel(), which returns -1 for the same machine.
    const bool pluggedInKnown = power.ACLineStatus != 255u;
    const bool levelKnown = power.BatteryLifePercent != 255u;
    if (!pluggedInKnown || !levelKnown)
        return BatteryStatus::Unknown;
    const bool pluggedIn = power.ACLineStatus != 0u;
    const float level = static_cast<float>(power.BatteryLifePercent) / 100.0f;

    // this order: full-on-mains wins over generic plugged-in, so a charged battery reports Full
    // rather than Charging. Reversing these two would make a finished charge look perpetually active.
    if (pluggedIn && level >= 1.0f)
        return BatteryStatus::Full;
    if (pluggedIn)
        return BatteryStatus::Charging;
    return BatteryStatus::Discharging;
#else
    return BatteryStatus::Unknown;
#endif
}

int GetOperatingSystemBuildNumber()
{
#if defined(_WIN32)
    // The same RtlGetVersion query GetOperatingSystemNumeric uses, read from the shared cache so the
    // OS is not queried twice for facts that cannot change while the process runs.
    return static_cast<int>(QueryOsVersion().dwBuildNumber);
#else
    return 0;
#endif
}

#if !defined(_WIN32)
DpiAwareness DeclareDpiAwareness(const DpiAwareness requested)
{
    return requested;
}

DpiAwareness GetCurrentDpiAwareness()
{
    return DpiAwareness::PerMonitorAware;
}

const char* DescribeDpiAwareness(const DpiAwareness)
{
    return "not applicable on this platform";
}
#endif

} // namespace NLS::Platform
