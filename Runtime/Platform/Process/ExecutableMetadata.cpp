#include "ExecutableMetadata.h"

#ifdef _WIN32
#include <Windows.h>
#include <winver.h>
#endif

#include <cstddef>
#include <sstream>
#include <vector>

namespace NLS::Platform
{
std::optional<std::string> GetExecutableProductVersion(const std::filesystem::path& executablePath)
{
#ifdef _WIN32
    DWORD ignored = 0u;
    const DWORD size = GetFileVersionInfoSizeW(executablePath.c_str(), &ignored);
    if (size == 0u)
        return std::nullopt;

    std::vector<std::byte> data(size);
    if (!GetFileVersionInfoW(executablePath.c_str(), 0u, size, data.data()))
        return std::nullopt;

    VS_FIXEDFILEINFO* versionInfo = nullptr;
    UINT versionInfoSize = 0u;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&versionInfo), &versionInfoSize) ||
        versionInfo == nullptr || versionInfoSize < sizeof(VS_FIXEDFILEINFO) ||
        versionInfo->dwSignature != 0xFEEF04BDu)
    {
        return std::nullopt;
    }

    const DWORD versionMs = versionInfo->dwProductVersionMS;
    const DWORD versionLs = versionInfo->dwProductVersionLS;
    std::ostringstream output;
    output << HIWORD(versionMs) << '.' << LOWORD(versionMs) << '.'
        << HIWORD(versionLs) << '.' << LOWORD(versionLs);
    return output.str();
#else
    (void)executablePath;
    return std::nullopt;
#endif
}
}
