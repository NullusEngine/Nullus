#include "PlatformFileSystem.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <iterator>
#include <string>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <unistd.h>
#endif

namespace NLS::Platform
{
namespace
{
std::filesystem::path NormalizePath(const std::filesystem::path& path)
{
    std::error_code error;
    auto normalized = std::filesystem::weakly_canonical(path, error);
    return error ? path.lexically_normal() : normalized;
}
}

bool ArePathsEquivalent(const std::filesystem::path& left, const std::filesystem::path& right)
{
    if (left.empty() || right.empty())
        return left == right;

    std::error_code error;
    if (std::filesystem::equivalent(left, right, error) && !error)
        return true;

    const auto normalizedLeft = NormalizePath(left);
    const auto normalizedRight = NormalizePath(right);
#ifdef _WIN32
    const auto& leftNative = normalizedLeft.native();
    const auto& rightNative = normalizedRight.native();
    return CompareStringOrdinal(leftNative.data(), static_cast<int>(leftNative.size()),
        rightNative.data(), static_cast<int>(rightNative.size()), TRUE) == CSTR_EQUAL;
#else
    return normalizedLeft == normalizedRight;
#endif
}

bool ArePathComponentsEquivalent(const std::filesystem::path& left, const std::filesystem::path& right)
{
#ifdef _WIN32
    const auto& leftNative = left.native();
    const auto& rightNative = right.native();
    return CompareStringOrdinal(leftNative.data(), static_cast<int>(leftNative.size()),
        rightNative.data(), static_cast<int>(rightNative.size()), TRUE) == CSTR_EQUAL;
#else
    return left == right;
#endif
}

bool IsDirectoryWritable(const std::filesystem::path& path)
{
#ifdef _WIN32
    HANDLE directory = CreateFileW(path.c_str(), FILE_ADD_FILE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (directory == INVALID_HANDLE_VALUE)
        return false;
    CloseHandle(directory);
    return true;
#else
    return access(path.c_str(), W_OK | X_OK) == 0;
#endif
}

bool IsReservedFileName(const std::string_view name)
{
#ifdef _WIN32
    std::string upper(name);
    std::transform(upper.begin(), upper.end(), upper.begin(), [](const unsigned char value)
    {
        return static_cast<char>(std::toupper(value));
    });
    static constexpr std::array reserved{
        std::string_view("CON"), std::string_view("PRN"), std::string_view("AUX"), std::string_view("NUL"),
        std::string_view("COM1"), std::string_view("COM2"), std::string_view("COM3"), std::string_view("COM4"),
        std::string_view("COM5"), std::string_view("COM6"), std::string_view("COM7"), std::string_view("COM8"),
        std::string_view("COM9"), std::string_view("LPT1"), std::string_view("LPT2"), std::string_view("LPT3"),
        std::string_view("LPT4"), std::string_view("LPT5"), std::string_view("LPT6"), std::string_view("LPT7"),
        std::string_view("LPT8"), std::string_view("LPT9")
    };
    return std::find(reserved.begin(), reserved.end(), upper) != reserved.end();
#else
    (void)name;
    return false;
#endif
}

bool HasNativeExecutableExtension(const std::filesystem::path& path)
{
#ifdef _WIN32
    const auto extension = path.extension().wstring();
    constexpr wchar_t executableExtension[] = L".exe";
    return CompareStringOrdinal(extension.data(), static_cast<int>(extension.size()),
        executableExtension, static_cast<int>(std::size(executableExtension) - 1u), TRUE) == CSTR_EQUAL;
#else
    (void)path;
    return true;
#endif
}

std::string_view GetNativeExecutableFilePattern()
{
#ifdef _WIN32
    return "*.exe";
#else
    return "*";
#endif
}

std::optional<std::filesystem::path> FindSystemCjkFont()
{
#ifdef _WIN32
    std::wstring windowsDirectory(32768u, L'\0');
    const UINT length = GetWindowsDirectoryW(windowsDirectory.data(),
        static_cast<UINT>(windowsDirectory.size()));
    if (length == 0u || length >= windowsDirectory.size())
        return std::nullopt;
    windowsDirectory.resize(length);

    const auto fontDirectory = std::filesystem::path(windowsDirectory) / L"Fonts";
    for (const wchar_t* candidate : { L"Deng.ttf", L"simhei.ttf" })
    {
        const auto fontPath = fontDirectory / candidate;
        std::error_code error;
        if (std::filesystem::is_regular_file(fontPath, error) && !error)
            return fontPath;
    }
#endif
    return std::nullopt;
}
}
