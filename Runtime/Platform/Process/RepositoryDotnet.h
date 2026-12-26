#pragma once

#include <filesystem>

namespace NLS::Platform
{
#if defined(_M_ARM64) || defined(__aarch64__)
inline constexpr const char* DotnetArchitecture = "arm64";
inline constexpr const char* DotnetRootVariable = "DOTNET_ROOT_ARM64";
#else
inline constexpr const char* DotnetArchitecture = "x64";
inline constexpr const char* DotnetRootVariable = "DOTNET_ROOT_X64";
#endif

inline constexpr const char* DotnetRootVariables[] = {"NLS_DOTNET_ROOT", DotnetRootVariable, "DOTNET_ROOT", "DOTNET_ROOT(x86)"};

/**
 * @brief Locate the bundled SDK for the architecture of the running process.
 * @param root Candidate repository root.
 * @return Expected executable path, independent of whether the SDK has been installed.
 */
inline std::filesystem::path RepositoryDotnetExecutable(const std::filesystem::path& root)
{
    const auto directory = root / "Tools" / "Dotnet";
#if defined(_WIN32)
    return directory / "windows" / DotnetArchitecture / "dotnet.exe";
#elif defined(__APPLE__)
    return directory / "macos" / DotnetArchitecture / "dotnet";
#else
    return directory / "linux" / DotnetArchitecture / "dotnet";
#endif
}
} // namespace NLS::Platform
