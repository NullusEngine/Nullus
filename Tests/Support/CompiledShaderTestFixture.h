#pragma once

#include "Assets/AssetDatabase.h"
#include "Assets/EditorAssetPath.h"
#include "Assets/ArtifactManifest.h"
#include "Platform/Process/InterprocessFileLock.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <system_error>
#include <vector>

namespace NLS::Tests
{
// The read-only compiler output is shared. Every project receives its own writable copy.
struct CompiledShaderTestFixture
{
    NLS::Core::ArtifactManifest manifest;
    std::vector<std::vector<uint8_t>> payloads;
    std::filesystem::path sourcePath;
    std::filesystem::path sourceRelativeToProject;
    std::string error;
};

inline constexpr char kTestSpriteUnlitPath[] = "Assets/Engine/Shaders/ShaderLab/SpriteUnlit.shader";
inline constexpr char kTestStandardPbrPath[] = "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader";

inline constexpr const char* kMinimalStandardPbrSource = R"(
Shader "Tests/StandardPBR" {
SubShader { Pass { Name "Forward" Tags { "LightMode" = "Forward" }
HLSLPROGRAM
#pragma vertex VSMain
#pragma fragment PSMain
float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
ENDHLSL
} } })";

/**
 * @brief Check DXC availability using the same discovery rules as asset imports.
 * @return Whether the renderer found a usable compiler.
 */
inline bool HasExecutableShaderCompilerForTests()
{
    const auto toolchain = NLS::Render::GetCurrentShaderCompilerToolchainIdentity();
    return !toolchain.compilerPath.empty() && toolchain.compilerPath != "unavailable";
}

/**
 * @brief Load current compiler outputs or import the built-in shader under a process lock.
 * @param shaderPath Built-in shader path in the editor asset database.
 * @return The validated manifest and payloads, or an error description.
 */
inline CompiledShaderTestFixture BuildCompiledShaderTestFixture(const char* shaderPath)
{
    CompiledShaderTestFixture fixture;
    const auto root = std::filesystem::path(NLS_BUILD_DIR) / "tmp" / "shader-fixtures" / NLS_BUILD_CONFIGURATION;
    std::error_code error;
    std::filesystem::create_directories(root / "Assets", error);
    if (error)
    {
        fixture.error = "Could not create the shared shader fixture project: " + error.message();
        return fixture;
    }

    // AssetDatabase is process-local. Serialize publication and copy out the immutable bytes under the same lock.
    const NLS::Platform::InterprocessFileLock lock(root / "fixture.lock", true, std::chrono::seconds(120));
    const auto databaseRoots = NLS::Editor::MakeProjectEditorAssetRoots(root);
    if (!NLS::Editor::AssetDatabase::Refresh(databaseRoots) || (!NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(shaderPath, false, databaseRoots) && !NLS::Editor::AssetDatabase::ImportAsset(shaderPath, databaseRoots)))
    {
        fixture.error = "Could not compile the built-in shader fixture.";
        return fixture;
    }
    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(shaderPath, databaseRoots);
    if (!manifest || manifest->subAssets.empty())
    {
        fixture.error = "The compiled shader fixture has no artifacts.";
        return fixture;
    }
    fixture.manifest = *manifest;
    fixture.sourcePath = NLS::Editor::ResolveEditorAssetPath(
        NLS::Editor::MakeProjectEditorAssetRoots(root), shaderPath);
    fixture.sourceRelativeToProject = std::filesystem::relative(fixture.sourcePath, root, error);
    if (error || fixture.sourceRelativeToProject.empty())
    {
        fixture.error = "Could not resolve the shader fixture source relative to its project.";
        return fixture;
    }

    for (auto& artifact : fixture.manifest.subAssets)
    {
        const auto source = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(shaderPath, artifact.subAssetKey, databaseRoots);
        artifact.artifactPath = NLS::Core::TryMakePortableContentArtifactPath(artifact.artifactPath);
        std::ifstream input(source, std::ios::binary | std::ios::ate);
        if (artifact.artifactPath.empty() || !input)
        {
            fixture.error = "Could not read a compiled shader fixture artifact.";
            return fixture;
        }
        const auto size = static_cast<std::streamoff>(input.tellg());
        if (size <= 0 || size > (std::numeric_limits<std::streamsize>::max)())
        {
            fixture.error = "Invalid shader fixture size.";
            return fixture;
        }
        auto& payload = fixture.payloads.emplace_back(static_cast<size_t>(size));
        input.seekg(0);
        if (!input.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(size)))
        {
            fixture.error = "A compiled shader fixture artifact is empty or unreadable.";
            return fixture;
        }
    }
    return fixture;
}

/**
 * @brief Publish a validated copy of a built-in shader in an isolated project.
 * @tparam ShaderPath Built-in shader path, used to cache each dependency separately.
 * @param projectRoot Destination project.
 * @param databaseRoots Mounted editor asset roots for that project.
 * @param error Failure details, empty for an incompatible source or mount.
 * @return Whether the fixture was installed.
 */
template<const char* ShaderPath = kTestStandardPbrPath>
inline bool InstallCompiledShaderTestFixture(
    const std::filesystem::path& projectRoot,
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    std::string& error)
{
    error.clear();
    static const auto fixture = BuildCompiledShaderTestFixture(ShaderPath);
    if (!fixture.error.empty())
    {
        error = fixture.error;
        return false;
    }

    const auto source = NLS::Editor::ResolveEditorAssetPath(
        NLS::Editor::MakeProjectEditorAssetRoots(projectRoot), ShaderPath);
    std::error_code fileError;
    const bool sameSource = std::filesystem::equivalent(source, fixture.sourcePath, fileError);
    if (fileError || !sameSource || NLS::Editor::AssetDatabase::AssetPathToGUID(ShaderPath, databaseRoots) != fixture.manifest.sourceAssetId.ToString())
        return false;
    const auto relative = std::filesystem::relative(source, projectRoot, fileError);
    if (fileError || relative != fixture.sourceRelativeToProject)
        return false;

    for (size_t index = 0; index < fixture.manifest.subAssets.size(); ++index)
    {
        auto destination = std::filesystem::path(fixture.manifest.subAssets[index].artifactPath);
        if (destination.generic_string().starts_with("Artifacts/"))
            destination = std::filesystem::path("Library") / destination;
        destination = projectRoot / destination;
        std::filesystem::create_directories(destination.parent_path(), fileError);
        if (fileError)
        {
            error = "Could not create the shader fixture artifact directory: " + fileError.message();
            return false;
        }
        std::ofstream output(destination, std::ios::binary | std::ios::trunc);
        const auto& payload = fixture.payloads[index];
        output.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
        if (!output)
        {
            error = "Could not copy a compiled shader fixture artifact.";
            return false;
        }
    }

    NLS::Editor::AssetDatabase::AddArtifactManifest(fixture.manifest, databaseRoots);
    if (!NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(ShaderPath, databaseRoots) || !NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(ShaderPath, false, databaseRoots))
    {
        error = "The copied shader fixture was not published as current.";
        return false;
    }
    return true;
}
}
