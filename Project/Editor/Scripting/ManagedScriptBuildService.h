#pragma once

#include <filesystem>
#include <future>
#include <string>
#include <vector>

namespace NLS::Editor
{
struct ManagedScriptBuildRequest
{
    std::filesystem::path projectRoot;
    std::filesystem::path dotnetPath;
    std::filesystem::path outputRoot;
    std::string configuration = "Debug";
    std::filesystem::path scriptApiManifest;
    std::string expectedSchemaHash;
};

struct ManagedScriptBuildResult
{
    bool succeeded = false;
    // True when the build inputs matched the last successful build and its
    // published artifacts were reused without running the compiler.
    bool skippedUpToDate = false;
    int exitCode = -1;
    std::filesystem::path projectRoot;
    std::filesystem::path assembly;
    std::filesystem::path symbols;
    std::filesystem::path deps;
    std::filesystem::path runtimeConfig;
    std::filesystem::path sarifDiagnostics;
    std::vector<std::filesystem::path> sarifDiagnosticFiles;
    std::string output;
};

struct ManagedBuildDiagnostic
{
    enum class Severity { Info, Warning, Error };
    Severity severity = Severity::Error;
    std::string message;
    std::string sourcePath;
    int line = 0;
    int column = 0;
};

class ManagedScriptBuildService final
{
public:
    ManagedScriptBuildService() = default;
    ~ManagedScriptBuildService();

    ManagedScriptBuildService(const ManagedScriptBuildService&) = delete;
    ManagedScriptBuildService& operator=(const ManagedScriptBuildService&) = delete;

    std::future<ManagedScriptBuildResult> Start(ManagedScriptBuildRequest request);
    static ManagedScriptBuildResult Build(const ManagedScriptBuildRequest& request);

    static std::filesystem::path ResolveRepositoryDotnet(const std::filesystem::path& projectRoot);
    static std::string BuildCommand(const ManagedScriptBuildRequest& request);
    static std::vector<ManagedBuildDiagnostic> ReadDiagnostics(const ManagedScriptBuildResult& result);

    /// @brief Returns the build output directory for a request.
    /// @param p_request Build request whose project/output roots are resolved.
    /// @return Directory holding published GameScripts artifacts and the stamp.
    static std::filesystem::path ResolveOutputRoot(const ManagedScriptBuildRequest& p_request);

    /// @brief Computes the digest of every input that can change compiled output.
    /// @param p_request Build request describing the project and SDK contract.
    /// @return Hex digest, or an empty string when inputs cannot be enumerated.
    /// @note Includes project and SDK sources, project/SDK build files, the
    /// Script API manifest, configuration, expected schema hash and a build
    /// format version so any input change invalidates a reused artifact.
    static std::string ComputeBuildInputDigest(const ManagedScriptBuildRequest& p_request);

private:
    std::future<ManagedScriptBuildResult> m_activeBuild;
};
}
