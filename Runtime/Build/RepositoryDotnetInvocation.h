#pragma once

#include <filesystem>
#include <string>
#include <system_error>

namespace NLS::Build
{
inline std::filesystem::path ResolveRepositoryDotnetRunner(
    const std::filesystem::path& executable,
    const std::filesystem::path& projectRoot)
{
#if defined(_WIN32)
    constexpr const char* runnerName = "RunRepositoryDotnet.cmd";
#else
    constexpr const char* runnerName = "RunRepositoryDotnet.sh";
#endif

    const auto findFrom = [runnerName](std::filesystem::path start)
    {
        if (start.empty())
            return std::filesystem::path {};

        std::error_code error;
        if (!std::filesystem::is_directory(start, error))
            start = start.parent_path();

        for (auto root = start; !root.empty(); root = root.parent_path())
        {
            const auto runner = root / "Tools" / runnerName;
            error.clear();
            if (std::filesystem::is_regular_file(runner, error) && !error)
                return runner;
            if (root == root.parent_path())
                break;
        }
        return std::filesystem::path {};
    };

    auto runner = findFrom(executable);
    if (!runner.empty())
        return runner;
    return findFrom(projectRoot);
}

inline std::string BuildRepositoryDotnetInvocation(
    const std::filesystem::path& executable,
    const std::filesystem::path& projectRoot)
{
    const auto quote = [](const std::filesystem::path& path)
    {
        std::string result = "\"";
        for (const char character : path.string())
        {
            if (character == '\"')
                result += '\\';
            result += character;
        }
        result += '\"';
        return result;
    };

    const auto runner = ResolveRepositoryDotnetRunner(executable, projectRoot);
    if (runner.empty())
        return quote(executable);
#if defined(_WIN32)
    return "call " + quote(runner) + " " + quote(executable);
#else
    return quote(runner) + " " + quote(executable);
#endif
}
}
