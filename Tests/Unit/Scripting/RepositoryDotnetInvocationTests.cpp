#include <gtest/gtest.h>

#include <Build/RepositoryDotnetInvocation.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace
{
struct TemporaryRepository
{
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("NullusDotnetInvocation-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));

    TemporaryRepository()
    {
        std::filesystem::create_directories(root);
    }

    ~TemporaryRepository()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
};
}

TEST(RepositoryDotnetInvocationTests, UsesRepositoryRunnerForBundledSdk)
{
    TemporaryRepository repository;
    const auto runner = repository.root / "Tools" /
#if defined(_WIN32)
        "RunRepositoryDotnet.cmd";
#else
        "RunRepositoryDotnet.sh";
#endif
    const auto sdk = repository.root / "Tools" / "Dotnet" / "windows" / "x64" / "dotnet.exe";
    const auto project = repository.root / "Projects" / "Sample";
    std::filesystem::create_directories(runner.parent_path());
    std::filesystem::create_directories(sdk.parent_path());
    std::filesystem::create_directories(project);
    std::ofstream(runner).put('\n');
    std::ofstream(sdk).put('\n');

    EXPECT_EQ(NLS::Build::ResolveRepositoryDotnetRunner(sdk, project), runner);
    const auto command = NLS::Build::BuildRepositoryDotnetInvocation(sdk, project);
#if defined(_WIN32)
    EXPECT_EQ(command.rfind("call ", 0u), 0u);
#endif
    EXPECT_NE(command.find(runner.string()), std::string::npos);
    EXPECT_NE(command.find(sdk.string()), std::string::npos);
}

TEST(RepositoryDotnetInvocationTests, LeavesSystemDotnetAloneWhenNoRepositoryRunnerExists)
{
    TemporaryRepository repository;
    // The fixture's ordinary temp directory lives under build/ and therefore
    // inherits the checkout's runner. Use an external ancestor chain to model a
    // genuinely unrelated system SDK invocation.
    const auto project = std::filesystem::temp_directory_path().root_path() /
        "NullusExternalDotnetProject";

    EXPECT_TRUE(NLS::Build::ResolveRepositoryDotnetRunner("dotnet", project).empty());
    EXPECT_NE(NLS::Build::BuildRepositoryDotnetInvocation("dotnet", project).find("dotnet"),
        std::string::npos);
}
