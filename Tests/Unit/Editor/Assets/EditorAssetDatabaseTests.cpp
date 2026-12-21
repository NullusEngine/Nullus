#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
    #include <winerror.h>
#endif

#include "Assets/AssetId.h"
#include "Assets/AssetThumbnailService.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetBrowserPresentation.h"
#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/AssetImporterFacade.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetPipelineVersions.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Assets/EditorAssetDatabase.h"
#include "Core/AssetFileWatcher.h"
#include "Assets/EditorStartupAssetPreimport.h"
#include "Assets/EditorThumbnailPreviewRenderer.h"
#include "Assets/SerializedFile.h"
#include "Assets/PrefabEditorWorkflow.h"
#include "Assets/ResidentPrefabPreviewRegistry.h"
#include "Core/Context.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/MeshManager.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ResourceManagement/TextureManager.h"
#include "Core/ServiceLocator.h"
#include "GameObject.h"
#include "Guid.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/Settings/EGraphicsBackend.h"
#include "Tests/Support/TestServiceLocatorOverrides.h"
#include "Tests/Support/CompiledShaderTestFixture.h"
#include "Tests/Support/ModelTestFixtures.h"

#define NLS_UNREGISTERED_TEST(suite, name) static void suite##_##name##_Unregistered()
#if defined(NLS_REGISTER_LONG_RUNNING_EDITOR_ASSET_DATABASE_TESTS)
#undef TEST
#define TEST(suite, name) NLS_UNREGISTERED_TEST(suite, name)
#define NLS_LONG_RUNNING_TEST(performanceSuite, name) GTEST_TEST(performanceSuite, name)
#else
#define NLS_LONG_RUNNING_TEST(performanceSuite, name) NLS_UNREGISTERED_TEST(performanceSuite, name)
#endif

namespace
{
std::string JoinDiagnosticSummaries(const NLS::Core::AssetDiagnostics& diagnostics)
{
    std::ostringstream stream;
    for (const auto& diagnostic : diagnostics)
    {
        stream << '[' << (diagnostic.severity == NLS::Core::AssetDiagnosticSeverity::Error ? "error" : "warning")
            << "] " << diagnostic.code << ": " << diagnostic.message << '\n';
    }
    return stream.str();
}

std::string JoinImportProgressSummaries(const NLS::Editor::ImportProgressTracker& tracker)
{
    std::ostringstream stream;
    for (uint64_t jobId = 1u; jobId < 16u; ++jobId)
    {
        for (const auto& event : tracker.GetEvents(NLS::Editor::ImportJobId {jobId}))
        {
            stream << "job=" << jobId << " path=" << event.sourcePath
                << " message=" << event.message
                << " status=" << static_cast<int>(event.terminalStatus)
                << '\n';
        }
    }
    return stream.str();
}

using NLS::Tests::ScopedServiceOverride;

std::filesystem::path MakeEditorAssetTestRoot()
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_editor_asset_database_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    return root;
}

NLS::Core::AssetId WriteRuntimeAssetDatabaseForTest(
    const std::filesystem::path& root,
    const size_t subAssetCount,
    const size_t dependencyCount)
{
    using namespace NLS::Core;

    const AssetId sourceAssetId(NLS::Guid::New());
    ArtifactManifest sourceManifest;
    sourceManifest.sourceAssetId = sourceAssetId;
    sourceManifest.importerId = "runtime-asset-database-test";
    sourceManifest.importerVersion = 1u;
    sourceManifest.targetPlatform = "editor";
    sourceManifest.primarySubAssetKey = "mesh:0";
    sourceManifest.subAssets.reserve(subAssetCount);
    sourceManifest.dependencies.reserve(dependencyCount);
    for (size_t dependencyIndex = 0u; dependencyIndex < dependencyCount; ++dependencyIndex)
    {
        sourceManifest.dependencies.push_back({
            AssetDependencyKind::ImportedArtifact,
            AssetId(NLS::Guid::New()).ToString(),
            "dependency:" + std::to_string(dependencyIndex)
        });
    }
    for (size_t subAssetIndex = 0u; subAssetIndex < subAssetCount; ++subAssetIndex)
    {
        const auto artifactPath = std::filesystem::path("Library") / "Artifacts" /
            BuildArtifactStorageRelativePath(
                BuildArtifactStorageFileName(
                    "runtime-db-test:" + sourceAssetId.ToString() + ':' + std::to_string(subAssetIndex)));
        sourceManifest.subAssets.push_back({
            sourceAssetId,
            "mesh:" + std::to_string(subAssetIndex),
            ArtifactType::Mesh,
            "mesh",
            "editor",
            artifactPath.generic_string(),
            "hash:" + std::to_string(subAssetIndex),
            "RuntimeMesh" + std::to_string(subAssetIndex)
        });
    }

    ImportedAssetDB database;
    database.UpsertManifest(
        sourceManifest,
        "Assets/Models/RuntimeDatabaseTest.gltf",
        ArtifactRecordStatus::UpToDate);
    std::filesystem::create_directories(root / "Library");
    EXPECT_TRUE(database.Save(root / "Library" / "ArtifactDB"));
    return sourceAssetId;
}

void WriteText(const std::filesystem::path& path, const std::string& text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << (path.extension() == ".gltf"
        ? NLS::Tests::NormalizeModelGltfFixture(text)
        : text);
}

std::string FileStampForFreshnessOnlyShaderManifest(const std::filesystem::path& path)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error)
        return {};

    error.clear();
    const auto writeTime = std::filesystem::last_write_time(path, error);
    if (error)
        return {};

    return std::to_string(size) + ":" +
        std::to_string(static_cast<std::intmax_t>(writeTime.time_since_epoch().count()));
}

std::string ContentHashForFreshnessOnlyShaderManifest(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    const std::vector<uint8_t> bytes {
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>()
    };
    if (bytes.empty() && !std::filesystem::is_regular_file(path))
        return {};
    return NLS::Core::ComputeSerializedFilePayloadHash(bytes);
}

NLS::Render::ShaderArtifactStage MakeFreshnessOnlyShaderStage(
    const NLS::Render::ShaderTargetPlatform targetPlatform)
{
    NLS::Render::ShaderArtifactStage stage;
    stage.stage = NLS::Render::ShaderCompilationStage::Vertex;
    stage.targetPlatform = targetPlatform;
    stage.entryPoint = "VSMain";
    stage.targetProfile = targetPlatform == NLS::Render::ShaderTargetPlatform::GLSL
        ? "glsl-450"
        : "vs_6_0";
    stage.output.status = NLS::Render::ShaderCompilationStatus::Succeeded;
    // These deterministic placeholder bytes are serialized for freshness tests and never reach a rendering backend.
    stage.output.bytecode = {0x4eu, 0x4cu, 0x53u, static_cast<uint8_t>(targetPlatform)};
    return stage;
}

void PrepareStandardPbrFreshnessOnlyDependency(const std::filesystem::path& root,
    const std::vector<NLS::Core::AssetDependencyRecord>& extraDependencies = {})
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    constexpr const char* standardPbrAssetPath =
        "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader";
    const auto roots = MakeProjectEditorAssetRoots(root);
    const auto shaderRoot = std::find_if(
        roots.begin(),
        roots.end(),
        [](const EditorAssetRoot& candidate)
        {
            return candidate.readOnly &&
                candidate.mountPath == std::filesystem::path("Assets/Engine/Shaders");
        });
    ASSERT_NE(shaderRoot, roots.end());

    const auto shaderSourcePath = shaderRoot->path / "ShaderLab" / "StandardPBR.shader";
    ASSERT_TRUE(std::filesystem::is_regular_file(shaderSourcePath));

    const auto& databaseRoots = roots;
    const std::array shaderSources{shaderSourcePath, shaderRoot->path / "ShaderLab" / "SpriteUnlit.shader"};
    ASSERT_TRUE(AssetDatabase::RefreshKnownSourceAssets(shaderSources, databaseRoots));
    if (extraDependencies.empty() && NLS::Tests::HasExecutableShaderCompilerForTests())
    {
        std::string error;
        const bool installed = NLS::Tests::InstallCompiledShaderTestFixture(root, databaseRoots, error);
        ASSERT_TRUE(installed || error.empty()) << error;
        if (installed)
        {
            const bool spriteInstalled = NLS::Tests::InstallCompiledShaderTestFixture<NLS::Tests::kTestSpriteUnlitPath>(root, databaseRoots, error);
            ASSERT_TRUE(spriteInstalled || error.empty()) << error;
            return;
        }
    }
    const auto shaderId = AssetId(NLS::Guid::Parse(NLS::Editor::AssetDatabase::AssetPathToGUID(standardPbrAssetPath, databaseRoots)));
    ASSERT_TRUE(shaderId.IsValid());

    NLS::Render::ShaderArtifact shaderArtifact;
    shaderArtifact.sourcePath = standardPbrAssetPath;
    shaderArtifact.subAssetKey = "shader:StandardPBR/Forward#0";
    shaderArtifact.stages = {
        MakeFreshnessOnlyShaderStage(NLS::Render::ShaderTargetPlatform::DXIL),
        MakeFreshnessOnlyShaderStage(NLS::Render::ShaderTargetPlatform::SPIRV),
        MakeFreshnessOnlyShaderStage(NLS::Render::ShaderTargetPlatform::GLSL)
    };

    ArtifactWriteRequest request;
    request.sourceAssetId = shaderId;
    request.importerId = "shader";
    request.importerVersion = GetCurrentImporterVersion(AssetType::Shader);
    request.targetPlatform = "editor";
    request.primarySubAssetKey = shaderArtifact.subAssetKey;
    request.artifacts.push_back({
        shaderArtifact.subAssetKey,
        ArtifactType::Shader,
        "shader",
        "StandardPBR Forward",
        "shader",
        NLS::Render::SerializeShaderArtifact(shaderArtifact)
    });

    const auto shaderMetaPath = GetAssetMetaPath(shaderSourcePath);
    const auto metaStamp = FileStampForFreshnessOnlyShaderManifest(shaderMetaPath);
    const auto sourceContentHash = ContentHashForFreshnessOnlyShaderManifest(shaderSourcePath);
    ASSERT_FALSE(sourceContentHash.empty());
    request.dependencies = {
        {
            AssetDependencyKind::SourceFileHash,
            standardPbrAssetPath,
            sourceContentHash
        },
        {
            AssetDependencyKind::PathToGuidMapping,
            std::string(standardPbrAssetPath) + ".meta",
            metaStamp.empty() ? "guid:" + shaderId.ToString() : metaStamp
        },
        {AssetDependencyKind::ImporterVersion, request.importerId, std::to_string(request.importerVersion)},
        {AssetDependencyKind::BuildTarget, request.targetPlatform, request.targetPlatform},
        {
            AssetDependencyKind::PostprocessorVersion,
            "shader-compiler-toolchain",
            NLS::Render::BuildShaderCompilerToolchainDependencyFingerprint()
        }
    };

    request.dependencies.insert(request.dependencies.end(), extraDependencies.begin(), extraDependencies.end());
    ArtifactWriter writer(
        root / "Library" / "ArtifactStaging" / shaderId.ToString(),
        root / "Library" / "Artifacts");
    const auto writeResult = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(writeResult.committed) << JoinDiagnosticSummaries(writeResult.diagnostics);
    NLS::Editor::AssetDatabase::AddArtifactManifest(writeResult.manifest, databaseRoots);

    const auto reloadedDatabaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(reloadedDatabaseRoots));
    const auto persistedManifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(standardPbrAssetPath, reloadedDatabaseRoots);
    ASSERT_TRUE(persistedManifest.has_value());
    ASSERT_EQ(persistedManifest->primarySubAssetKey, shaderArtifact.subAssetKey);
    const auto artifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
        standardPbrAssetPath,
        shaderArtifact.subAssetKey,
        reloadedDatabaseRoots);
    ASSERT_TRUE(std::filesystem::is_regular_file(artifactPath));
    EXPECT_TRUE(IsArtifactStorageFileName(artifactPath.filename().generic_string()));
    const auto persistedArtifact = NLS::Render::LoadShaderArtifact(artifactPath);
    ASSERT_TRUE(persistedArtifact.has_value());
    ASSERT_EQ(persistedArtifact->stages.size(), shaderArtifact.stages.size());
    EXPECT_EQ(persistedArtifact->sourcePath, standardPbrAssetPath);
    EXPECT_EQ(persistedArtifact->subAssetKey, shaderArtifact.subAssetKey);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(standardPbrAssetPath, false, reloadedDatabaseRoots));
}

std::vector<NLS::Editor::EditorAssetRoot> AppendBuiltInShaderRootForTest(
    const std::filesystem::path& root,
    std::vector<NLS::Editor::EditorAssetRoot> roots)
{
    // Package imports resolve their shader dependencies in the importing mount's Library.
    for (auto& mount : roots)
    {
        if (mount.libraryPath.empty())
            mount.libraryPath = root / "Library";
    }
    NLS::Editor::AppendBuiltInShaderAssetRoot(roots, root);
    return roots;
}

std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>()
    };
}

// Replaces the per-asset input key on every legacy-index source line whose
// text contains the given relative-path fragment. Returns the tampered count.
size_t TamperStartupIndexInputHashForSource(std::string& indexText, const std::string_view relativePathFragment)
{
    size_t tamperedCount = 0u;
    std::istringstream input(indexText);
    std::ostringstream output;
    std::string line;
    while (std::getline(input, line))
    {
        if (line.starts_with("source ") && line.find(relativePathFragment) != std::string::npos)
        {
            const auto lastQuote = line.rfind('"');
            const auto valueBegin = lastQuote == std::string::npos ? std::string::npos : line.rfind('"', lastQuote - 1u);
            if (valueBegin != std::string::npos && lastQuote > valueBegin + 1u)
            {
                line.replace(valueBegin + 1u, lastQuote - valueBegin - 1u, "input-fnv1a64:0");
                ++tamperedCount;
            }
        }
        output << line << '\n';
    }
    indexText = output.str();
    return tamperedCount;
}

std::vector<uint8_t> ReadBinary(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>()
    };
}

size_t CountArtifactTelemetryStage(
    const std::vector<NLS::Core::ArtifactLoadTelemetryRecord>& records,
    const NLS::Core::ArtifactLoadTelemetryStage stage)
{
    return static_cast<size_t>(std::count_if(
        records.begin(),
        records.end(),
        [stage](const NLS::Core::ArtifactLoadTelemetryRecord& record)
        {
            return record.stage == stage;
        }));
}

NLS::Core::ImportedArtifact MakeEditorAssetDatabaseArtifact(
    const NLS::Core::AssetId assetId,
    std::string subAssetKey,
    const NLS::Core::ArtifactType artifactType,
    std::string artifactPath)
{
    NLS::Core::ImportedArtifact artifact;
    artifact.sourceAssetId = assetId;
    artifact.subAssetKey = std::move(subAssetKey);
    artifact.artifactType = artifactType;
    artifact.artifactPath = std::move(artifactPath);
    artifact.loaderId = "test";
    artifact.targetPlatform = "editor";
    artifact.contentHash = artifact.subAssetKey + ":hash";
    return artifact;
}

std::string MakeEditorContentAddressedArtifactPath(const std::string& storageKey)
{
    return (std::filesystem::path("Library") /
        "Artifacts" /
        NLS::Core::BuildArtifactStorageRelativePath(
            NLS::Core::BuildArtifactStorageFileName(storageKey))).generic_string();
}

std::string ReadArtifactPayloadText(
    const std::filesystem::path& path,
    const NLS::Core::ArtifactType artifactType,
    const uint32_t schemaVersion)
{
    const auto bytes = ReadBinary(path);
    const auto container = NLS::Core::ReadSerializedFile(bytes, artifactType, schemaVersion);
    if (!container.has_value())
        return {};

    return std::string(container->payload.begin(), container->payload.end());
}

void WriteBinary(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(
        reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
}

void WriteNativeMaterialSource(
    const std::filesystem::path& path,
    std::string displayName,
    const std::string& payloadText)
{
    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Material;
    metadata.schemaName = "material";
    metadata.schemaVersion = 1u;
    metadata.subAssetKey = "material:" + std::move(displayName);
    metadata.displayName = std::filesystem::path(path).stem().generic_string();
    metadata.importerId = "material";
    metadata.importerVersion = NLS::Core::GetCurrentImporterVersion(
        NLS::Core::AssetType::Material);
    metadata.targetPlatform = "editor";

    const std::vector<uint8_t> payload(payloadText.begin(), payloadText.end());
    WriteBinary(path, NLS::Core::WriteSerializedFile(std::move(metadata), payload));
}

std::optional<NLS::Core::ArtifactManifest> LoadArtifactManifestForTest(
    const std::filesystem::path& projectRoot,
    const NLS::Core::AssetId sourceAssetId)
{
    NLS::Core::ImportedAssetDB database;
    if (!database.Load(projectRoot / "Library" / "ArtifactDB"))
        return std::nullopt;
    return database.BuildManifestForSource(sourceAssetId);
}

void SaveArtifactManifestForTest(
    const std::filesystem::path& projectRoot,
    const NLS::Core::ArtifactManifest& manifest,
    const std::string& sourcePath)
{
    NLS::Core::ImportedAssetDB database;
    const auto databasePath = projectRoot / "Library" / "ArtifactDB";
    ASSERT_TRUE(database.Load(databasePath));
    database.UpsertManifest(manifest, sourcePath, NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(databasePath));
}

void ClearStartupPreimportSourceContentHashForTest(
    const std::filesystem::path& stampPath,
    const std::string& rootMount,
    const std::string& relativePath)
{
    std::ifstream input(stampPath, std::ios::binary);
    ASSERT_TRUE(input);

    std::vector<std::string> lines;
    std::string line;
    bool replaced = false;
    while (std::getline(input, line))
    {
        std::istringstream stream(line);
        std::string key;
        stream >> key;
        if (key == "source")
        {
            std::string parsedRootMount;
            std::string parsedRelativePath;
            std::string stamp;
            std::string contentHash;
            std::string fingerprint;
            stream >> std::quoted(parsedRootMount)
                >> std::quoted(parsedRelativePath)
                >> std::quoted(stamp)
                >> std::quoted(contentHash)
                >> std::quoted(fingerprint);
            if (!stream.fail() && parsedRootMount == rootMount && parsedRelativePath == relativePath)
            {
                // Keep every trailing field (such as the per-asset input key)
                // intact so the rewritten index stays loadable.
                size_t contentHashFieldEnd = std::string::npos;
                size_t quotedTokenCount = 0u;
                size_t searchFrom = 0u;
                while (quotedTokenCount < 5u)
                {
                    const auto open = line.find('"', searchFrom);
                    if (open == std::string::npos)
                        break;
                    const auto close = line.find('"', open + 1u);
                    if (close == std::string::npos)
                        break;
                    ++quotedTokenCount;
                    searchFrom = close + 1u;
                    if (quotedTokenCount == 4u)
                    {
                        contentHashFieldEnd = close;
                        break;
                    }
                }
                std::ostringstream replacement;
                replacement << "source "
                    << std::quoted(parsedRootMount) << ' '
                    << std::quoted(parsedRelativePath) << ' '
                    << std::quoted(stamp) << ' '
                    << std::quoted(std::string {});
                if (contentHashFieldEnd != std::string::npos)
                    replacement << line.substr(contentHashFieldEnd + 1u);
                else
                    replacement << ' ' << std::quoted(fingerprint);
                line = replacement.str();
                replaced = true;
            }
        }
        lines.push_back(std::move(line));
    }
    ASSERT_TRUE(replaced);

    std::ofstream output(stampPath, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(output);
    for (const auto& outputLine : lines)
        output << outputLine << '\n';
}

void ReplaceArtifactDatabaseFieldForTest(
    const std::filesystem::path& databasePath,
    const std::string& matchField,
    const size_t fieldIndex,
    const std::string& replacement)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    ASSERT_EQ(fieldIndex, 7u);
    NLS::Core::ImportedAssetDB database;
    ASSERT_TRUE(database.Load(databasePath));
    const auto replaced = database.MutateRecordsForTesting(
        [&](NLS::Core::ArtifactDatabaseRecord& record)
        {
            if (record.subAssetKey != matchField)
                return false;
            record.artifactPath = replacement;
            return true;
        });
    ASSERT_EQ(replaced, 1u);
    ASSERT_TRUE(database.Save(databasePath));
#else
    (void)databasePath;
    (void)matchField;
    (void)fieldIndex;
    (void)replacement;
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inject raw ArtifactDB records.";
#endif
}

std::vector<uint8_t> TinyPng()
{
    return {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x04, 0x00, 0x00, 0x00, 0xB5, 0x1C, 0x0C,
        0x02, 0x00, 0x00, 0x00, 0x0B, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xDA, 0x63, 0xFC, 0xFF, 0x1F, 0x00,
        0x03, 0x03, 0x02, 0x00, 0xEF, 0xBF, 0x4A, 0x3B,
        0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44,
        0xAE, 0x42, 0x60, 0x82
    };
}

void TouchMetaImporterVersion(const std::filesystem::path& metaPath)
{
    std::ifstream input(metaPath, std::ios::binary);
    ASSERT_TRUE(input.good());

    std::string text {
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>()
    };
    const auto key = std::string("IMPORTER_VERSION=");
    const auto begin = text.find(key);
    ASSERT_NE(begin, std::string::npos);
    const auto valueBegin = begin + key.size();
    const auto valueEnd = text.find('\n', valueBegin);
    text.replace(valueBegin, valueEnd - valueBegin, "30001");
    WriteText(metaPath, text);
}

NLS::Render::Driver& EnsureEditorAssetDatabaseTestDriver()
{
    static auto driver = std::make_unique<NLS::Render::Driver>([]()
    {
        NLS::Render::DriverSettings settings;
        settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
        settings.enableExplicitRHI = false;
        return settings;
    }());
    // No render thread: this suite does not exercise threaded frame ownership, so its
    // fixture driver must not keep a process-wide render thread alive for another suite.
    driver->ShutdownThreadedRendering();
NLS::Core::ServiceLocator::Provide(*driver);
    return *driver;
}

class ScopedShaderManagerAssetPaths final
{
public:
    ScopedShaderManagerAssetPaths(
        const std::string& projectAssetsPath,
        const std::string& engineAssetsPath)
    {
        NLS::Core::ShaderManager::ProvideAssetPaths(
            projectAssetsPath,
            engineAssetsPath);
    }

    ~ScopedShaderManagerAssetPaths()
    {
        NLS::Core::ShaderManager::ProvideAssetPaths({}, {});
        NLS::Render::ShaderLoader::SetDefaultProjectAssetsPath({});
    }

    ScopedShaderManagerAssetPaths(const ScopedShaderManagerAssetPaths&) = delete;
    ScopedShaderManagerAssetPaths& operator=(const ScopedShaderManagerAssetPaths&) = delete;
};
}

TEST(EditorAssetDatabaseTests, GeneratedModelPrefabStateIsReadOnlyWithVariantAndUnpackEscapes)
{
    using namespace NLS::Editor;

    const auto sourceAsset = NLS::Core::AssetId(
        NLS::Guid::Parse("11111111-1111-4111-8111-111111111111"));

    const auto root = MakeEditorAssetTestRoot();
    const auto roots = MakeProjectEditorAssetRoots(root);
    AssetDatabase::RegisterGeneratedPrefab(roots, {sourceAsset, "prefab:HeroScene", GeneratedPrefabEditPolicy::ReadOnlyGenerated});

    const auto state = AssetDatabase::FindGeneratedPrefabState(roots, sourceAsset, "prefab:HeroScene");
    ASSERT_TRUE(state.has_value());
    EXPECT_TRUE(state->generatedReadOnly);
    EXPECT_FALSE(state->CanEditInPlace());
    EXPECT_TRUE(state->CanCreateEditableVariant());
    EXPECT_TRUE(state->CanUnpackToSceneObjects());
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, GeneratedModelPrefabExposesVariantAndUnpackCommands)
{
    using namespace NLS::Editor;

    const auto sourceAsset = NLS::Core::AssetId(
        NLS::Guid::Parse("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb"));

    const auto root = MakeEditorAssetTestRoot();
    const auto roots = MakeProjectEditorAssetRoots(root);
    AssetDatabase::RegisterGeneratedPrefab(roots, {sourceAsset, "prefab:HeroScene", GeneratedPrefabEditPolicy::ReadOnlyGenerated});

    const auto commands = AssetDatabase::GetGeneratedPrefabCommands(roots, sourceAsset, "prefab:HeroScene");

    ASSERT_EQ(commands.size(), 2u);
    EXPECT_EQ(commands[0].commandId, "prefab.create-variant");
    EXPECT_EQ(commands[0].displayName, "Create Variant");
    EXPECT_TRUE(commands[0].enabled);
    EXPECT_EQ(commands[1].commandId, "prefab.unpack");
    EXPECT_EQ(commands[1].displayName, "Unpack");
    EXPECT_TRUE(commands[1].enabled);
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, GeneratedModelPrefabRegistrationUpsertsExistingState)
{
    using namespace NLS::Editor;

    const auto sourceAsset = NLS::Core::AssetId(
        NLS::Guid::Parse("cccccccc-cccc-4ccc-8ccc-cccccccccccc"));

    const auto root = MakeEditorAssetTestRoot();
    const auto roots = MakeProjectEditorAssetRoots(root);
    AssetDatabase::RegisterGeneratedPrefab(roots, {sourceAsset, "prefab:HeroScene", GeneratedPrefabEditPolicy::ReadOnlyGenerated});
    AssetDatabase::RegisterGeneratedPrefab(roots, {sourceAsset, "prefab:HeroScene", GeneratedPrefabEditPolicy::EditableSource});

    const auto state = AssetDatabase::FindGeneratedPrefabState(roots, sourceAsset, "prefab:HeroScene");
    ASSERT_TRUE(state.has_value());
    EXPECT_FALSE(state->generatedReadOnly);
    EXPECT_TRUE(state->CanEditInPlace());
    EXPECT_EQ(AssetDatabase::GetGeneratedPrefabStateCount(roots), 1u);

    const auto otherRoots = MakeProjectEditorAssetRoots(root / "Other");
    EXPECT_TRUE(AssetDatabase::GetGeneratedPrefabCommands(otherRoots, sourceAsset, "prefab:HeroScene").empty());
    AssetDatabase::RegisterGeneratedPrefab(otherRoots, {sourceAsset, "prefab:HeroScene", GeneratedPrefabEditPolicy::ReadOnlyGenerated});
    const auto other = AssetDatabase::FindGeneratedPrefabState(otherRoots, sourceAsset, "prefab:HeroScene");
    ASSERT_TRUE(other.has_value());
    EXPECT_TRUE(other->generatedReadOnly);
    const auto original = AssetDatabase::FindGeneratedPrefabState(roots, sourceAsset, "prefab:HeroScene");
    ASSERT_TRUE(original.has_value());
    EXPECT_TRUE(original->CanEditInPlace());
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, AssetWatcherStartupReportMarksFailedWatcherStarts)
{
    using namespace NLS::Editor;

    const auto report = BuildAssetWatcherStartupReport(
        "EngineAssets",
        false,
        "ProjectAssets",
        true);

    EXPECT_FALSE(report.succeeded);
    ASSERT_EQ(report.diagnostics.size(), 1u);
    EXPECT_EQ(report.diagnostics[0].code, "asset-watcher-start-failed");
    EXPECT_EQ(report.diagnostics[0].path, std::filesystem::path("EngineAssets"));
    EXPECT_EQ(report.diagnostics[0].severity, NLS::Core::AssetDiagnosticSeverity::Error);
}

TEST(EditorAssetDatabaseTests, PreimportPlanIncludesColdModelAndPrefabAssets)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(root / "Assets" / "Models" / "ColdHero.gltf", R"({"asset":{"version":"2.0"}})");
    WriteText(root / "Assets" / "Prefabs" / "ColdLamp.prefab", R"({"objects":[]})");
    WriteBinary(root / "Assets" / "Textures" / "Ignored.png", TinyPng());

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    const auto plan = scheduler.BuildPlan(databaseRoots);

    ASSERT_EQ(plan.assetPaths.size(), 3u);
    EXPECT_EQ(plan.assetPaths[0], "Assets/Textures/Ignored.png");
    EXPECT_EQ(plan.assetPaths[1], "Assets/Models/ColdHero.gltf");
    EXPECT_EQ(plan.assetPaths[2], "Assets/Prefabs/ColdLamp.prefab");

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, PreimportPlanIncludesColdMaterialAndTextureAssets)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteBinary(root / "Assets" / "Textures" / "ColdAlbedo.png", TinyPng());
    WriteNativeMaterialSource(
        root / "Assets" / "Materials" / "ColdMaterial.mat",
        "ColdMaterial",
        "shaderLabMaterialVersion=1\n"
        "shader=?\n"
        "surfaceMode=Opaque\n");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    const auto plan = scheduler.BuildPlan(databaseRoots);

    EXPECT_NE(
        std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Materials/ColdMaterial.mat"),
        plan.assetPaths.end());
    EXPECT_NE(
        std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Textures/ColdAlbedo.png"),
        plan.assetPaths.end());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, PreimportPlanSkipsWarmMaterialAndTextureArtifacts)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteBinary(root / "Assets" / "Textures" / "WarmAlbedo.png", TinyPng());
    WriteNativeMaterialSource(
        root / "Assets" / "Materials" / "WarmMaterial.mat",
        "WarmMaterial",
        "shaderLabMaterialVersion=1\n"
        "shader=Assets/Engine/Shaders/ShaderLab/StandardPBR.shader\n"
        "surfaceMode=Opaque\n");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    auto coldPlan = scheduler.BuildPlan(databaseRoots);
    EXPECT_NE(
        std::find(coldPlan.assetPaths.begin(), coldPlan.assetPaths.end(), "Assets/Materials/WarmMaterial.mat"),
        coldPlan.assetPaths.end());
    EXPECT_NE(
        std::find(coldPlan.assetPaths.begin(), coldPlan.assetPaths.end(), "Assets/Textures/WarmAlbedo.png"),
        coldPlan.assetPaths.end());

    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto warmPlan = scheduler.BuildPlan(databaseRoots);
    EXPECT_EQ(
        std::find(warmPlan.assetPaths.begin(), warmPlan.assetPaths.end(), "Assets/Materials/WarmMaterial.mat"),
        warmPlan.assetPaths.end());
    EXPECT_EQ(
        std::find(warmPlan.assetPaths.begin(), warmPlan.assetPaths.end(), "Assets/Textures/WarmAlbedo.png"),
        warmPlan.assetPaths.end());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, PreimportBatchFlushesArtifactDatabaseOnceForMultipleColdAssets)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteBinary(root / "Assets" / "Textures" / "BatchAlbedo.png", TinyPng());
    WriteNativeMaterialSource(
        root / "Assets" / "Materials" / "BatchMaterial.mat",
        "BatchMaterial",
        "shaderLabMaterialVersion=1\n"
        "shader=Assets/Engine/Shaders/ShaderLab/StandardPBR.shader\n"
        "surfaceMode=Opaque\n");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    ResetArtifactDatabaseSaveAttemptCountForTesting();
    ImportProgressTracker tracker;
    AssetPreimportScheduler scheduler;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);

    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);
    EXPECT_EQ(GetArtifactDatabaseSaveAttemptCountForTesting(), 1u);
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Materials/BatchMaterial.mat", false, databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Textures/BatchAlbedo.png", false, databaseRoots));

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StandaloneTextureImportReusesEncodedSourceHashForManifestDependency)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteBinary(root / "Assets" / "Textures" / "SingleReadAlbedo.png", TinyPng());

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    ResetAssetDatabaseSourceFileContentHashReadCountForTesting();
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Textures/SingleReadAlbedo.png", databaseRoots))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));

    EXPECT_EQ(GetAssetDatabaseSourceFileContentHashReadCountForTesting(), 0u)
        << "Standalone texture import already reads the encoded source for decode; manifest dependency hashing "
           "should reuse that byte buffer instead of opening and reading the source file a second time.";
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Textures/SingleReadAlbedo.png", false, databaseRoots));

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count source hash reads.";
#endif
}

TEST(EditorAssetDatabaseTests, PreimportPlanReimportsMaterialAndTextureWhenArtifactPayloadIsCorrupt)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteBinary(root / "Assets" / "Textures" / "CorruptAlbedo.png", TinyPng());
    WriteNativeMaterialSource(
        root / "Assets" / "Materials" / "CorruptMaterial.mat",
        "CorruptMaterial",
        "shaderLabMaterialVersion=1\n"
        "shader=Assets/Engine/Shaders/ShaderLab/StandardPBR.shader\n"
        "surfaceMode=Opaque\n");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto materialArtifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
        "Assets/Materials/CorruptMaterial.mat",
        "material:main",
        databaseRoots);
    const auto textureArtifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
        "Assets/Textures/CorruptAlbedo.png",
        "texture:main",
        databaseRoots);
    ASSERT_FALSE(materialArtifactPath.empty());
    ASSERT_FALSE(textureArtifactPath.empty());
    WriteText(materialArtifactPath, "not-a-material-artifact");
    WriteText(textureArtifactPath, "not-a-texture-artifact");

    const auto plan = scheduler.BuildPlan(databaseRoots);
    EXPECT_NE(
        std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Materials/CorruptMaterial.mat"),
        plan.assetPaths.end());
    EXPECT_NE(
        std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Textures/CorruptAlbedo.png"),
        plan.assetPaths.end());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, PreimportPlanSkipsWarmModelArtifacts)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "WarmHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "WarmHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ASSERT_EQ(scheduler.BuildPlan(databaseRoots).assetPaths.size(), 1u);

    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto planAfterImport = scheduler.BuildPlan(databaseRoots);
    EXPECT_TRUE(planAfterImport.assetPaths.empty());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupRefreshPlansPreimportWhenCentralArtifactDatabaseIsMissing)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "RollbackWarmHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "RollbackWarmHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/RollbackWarmHero.gltf", databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/RollbackWarmHero.gltf", false, databaseRoots));

        const auto artifactDatabasePath = root / "Library" / "ArtifactDB";
        ASSERT_TRUE(std::filesystem::exists(artifactDatabasePath));

        const auto rollbackRoot = root / "Library" / "ArtifactDB.publish-rollback";
        std::error_code error;
        std::filesystem::remove_all(rollbackRoot, error);
        ASSERT_FALSE(error);
        std::filesystem::rename(artifactDatabasePath, rollbackRoot, error);
        ASSERT_FALSE(error);
        ASSERT_FALSE(std::filesystem::exists(artifactDatabasePath));
        ASSERT_TRUE(std::filesystem::exists(rollbackRoot / "data.mdb"));
    }

    const auto restartedDatabaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(restartedDatabaseRoots));

    const auto recoveredRollbackRoot = root / "Library" / "ArtifactDB.publish-rollback";
    EXPECT_TRUE(std::filesystem::exists(recoveredRollbackRoot / "data.mdb"));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/RollbackWarmHero.gltf", false, restartedDatabaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath("Assets/Models/RollbackWarmHero.gltf", "prefab:RollbackWarmHero", restartedDatabaseRoots)
                     .has_value());

    const auto plan = AssetPreimportScheduler().BuildPlan(restartedDatabaseRoots);
    EXPECT_NE(
        std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Models/RollbackWarmHero.gltf"),
        plan.assetPaths.end());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportSkipsWarmSceneAssetsWhenDependenciesAreCurrent)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ChangedHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ChangedHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, {AssetPreimportReason::FileWatcherChanged, {std::filesystem::path("Assets") / "Models" / "ChangedHero.gltf"}}));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportSkipsStalePlanWhenAssetBecameWarmBeforeExecution)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ConcurrentHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ConcurrentHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto planningDatabaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(planningDatabaseRoots));

    AssetPreimportScheduler scheduler;
    const AssetPreimportRequest watcherRequest {
        AssetPreimportReason::FileWatcherChanged,
        {std::filesystem::path("Assets") / "Models" / "ConcurrentHero.gltf"}
    };
    const auto stalePlan = scheduler.BuildPlan(planningDatabaseRoots, watcherRequest);
    ASSERT_EQ(stalePlan.assetPaths, std::vector<std::string>({"Assets/Models/ConcurrentHero.gltf"}));

    const auto importingDatabaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(importingDatabaseRoots));
    ImportProgressTracker tracker;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/ConcurrentHero.gltf", tracker, importingDatabaseRoots));
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(importingDatabaseRoots), 1u);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/ConcurrentHero.gltf", false, importingDatabaseRoots));

    const auto completedBeforePlan = NLS::Editor::AssetDatabase::GetCompletedImportCount(planningDatabaseRoots);
    ASSERT_TRUE(scheduler.RunAlreadyPlanned(planningDatabaseRoots, tracker, watcherRequest, stalePlan));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(planningDatabaseRoots), completedBeforePlan);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportSkipsStalePlanWhenAssetIsManuallyReimporting)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "GuardedConcurrentHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "GuardedConcurrentHeroRoot" }]
        })");

    const auto planningDatabaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(planningDatabaseRoots));

    AssetPreimportScheduler scheduler;
    const AssetPreimportRequest watcherRequest {
        AssetPreimportReason::FileWatcherChanged,
        {std::filesystem::path("Assets") / "Models" / "GuardedConcurrentHero.gltf"}
    };
    const auto stalePlan = scheduler.BuildPlan(planningDatabaseRoots, watcherRequest);
    ASSERT_EQ(stalePlan.assetPaths, std::vector<std::string>({"Assets/Models/GuardedConcurrentHero.gltf"}));

    ImportProgressTracker tracker;
    {
        const auto guard = AssetImporterFacade::MarkReimportInProgressForTesting(
            "Assets/Models/GuardedConcurrentHero.gltf");
        ASSERT_TRUE(scheduler.RunAlreadyPlanned(planningDatabaseRoots, tracker, watcherRequest, stalePlan));
    }

    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(planningDatabaseRoots), 0u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportUsesFilteredBatchSizeAfterSkippingWarmStalePlanEntries)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "AlreadyWarmHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "AlreadyWarmHeroRoot" }]
        })");
    WriteText(
        root / "Assets" / "Models" / "StillColdHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StillColdHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto planningDatabaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(planningDatabaseRoots));

    AssetPreimportScheduler scheduler;
    const AssetPreimportRequest watcherRequest {
        AssetPreimportReason::FileWatcherChanged,
        {std::filesystem::path("Assets") / "Models"}
    };
    const auto stalePlan = scheduler.BuildPlan(planningDatabaseRoots, watcherRequest);
    ASSERT_EQ(stalePlan.assetPaths.size(), 2u);

    const auto importingDatabaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(importingDatabaseRoots));
    ImportProgressTracker importTracker;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/AlreadyWarmHero.gltf", importTracker, importingDatabaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/AlreadyWarmHero.gltf", false, importingDatabaseRoots));

    ImportProgressTracker watcherTracker;
    const auto completedBeforePlan = NLS::Editor::AssetDatabase::GetCompletedImportCount(planningDatabaseRoots);
    ASSERT_TRUE(scheduler.RunAlreadyPlanned(planningDatabaseRoots, watcherTracker, watcherRequest, stalePlan));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(planningDatabaseRoots), completedBeforePlan + 1u);

    const auto batch = watcherTracker.GetBatchProgress();
    EXPECT_EQ(batch.totalAssets, 1u);
    EXPECT_EQ(batch.completedAssets, 1u);
    EXPECT_FALSE(batch.activeJob.has_value());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportSkipsStartupGeneratedMetaForWarmSceneAssets)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "StartupGeneratedMetaHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StartupGeneratedMetaHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(
        "Assets/Models/StartupGeneratedMetaHero.gltf", false, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(
                    "Assets/Models/StartupGeneratedMetaHero.gltf",
                    "prefab:StartupGeneratedMetaHero",
                    databaseRoots)
                    .has_value());

    const AssetPreimportRequest startupGeneratedMetaChange {
        AssetPreimportReason::FileWatcherChanged,
        {root / "Assets" / "Models" / "StartupGeneratedMetaHero.gltf.meta"}
    };
    const auto plan = scheduler.BuildPlan(databaseRoots, startupGeneratedMetaChange);
    EXPECT_TRUE(plan.assetPaths.empty());

    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, startupGeneratedMetaChange));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportReimportsWarmSceneAssetsWhenSourceChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "ChangedHero.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ChangedHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ChangedHeroRoot" }, { "name": "ChangedChild" }]
        })");

    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, {AssetPreimportReason::FileWatcherChanged, {std::filesystem::path("Assets") / "Models" / "ChangedHero.gltf"}}));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportReimportsWarmSceneAssetsWhenArtifactIsMissing)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "MissingArtifactHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "MissingArtifactHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/MissingArtifactHero.gltf", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    const auto* primary = manifest->FindPrimaryArtifact();
    ASSERT_NE(primary, nullptr);
    const auto primaryPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
        "Assets/Models/MissingArtifactHero.gltf",
        primary->subAssetKey,
        databaseRoots);
    ASSERT_FALSE(primaryPath.empty());
    std::filesystem::remove(primaryPath);

    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, {AssetPreimportReason::FileWatcherChanged, {std::filesystem::path("Assets") / "Models" / "MissingArtifactHero.gltf"}}));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, EditorStartupPreimportReimportsWarmSceneAssetsWhenSourceChangedWhileClosed)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "StartupChangedHero.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StartupChangedHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StartupChangedHeroRoot" }, { "name": "ChangedWhileClosed" }]
        })");

    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, EditorStartupPreimportReimportsWarmSceneAssetsWhenArtifactIsMissing)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "StartupMissingArtifactHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StartupMissingArtifactHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/StartupMissingArtifactHero.gltf", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    const auto* primary = manifest->FindPrimaryArtifact();
    ASSERT_NE(primary, nullptr);
    const auto primaryPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
        "Assets/Models/StartupMissingArtifactHero.gltf",
        primary->subAssetKey,
        databaseRoots);
    ASSERT_FALSE(primaryPath.empty());
    std::filesystem::remove(primaryPath);

    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, EditorStartupPreimportReimportsMalformedManifestImporterVersion)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "StartupMalformedManifestHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StartupMalformedManifestHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    const auto guid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/StartupMalformedManifestHero.gltf", databaseRoots);
    ASSERT_FALSE(guid.empty());
    auto manifest = LoadArtifactManifestForTest(root, NLS::Core::AssetId(NLS::Guid::Parse(guid)));
    ASSERT_TRUE(manifest.has_value());
    ++manifest->importerVersion;
    SaveArtifactManifestForTest(root, *manifest, "Assets/Models/StartupMalformedManifestHero.gltf");

    ASSERT_NO_THROW({
        EXPECT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup));
    });
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportReimportsWarmSceneAssetsWhenMetaChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "MetaChangedHero.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "MetaChangedHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    TouchMetaImporterVersion(modelPath.string() + ".meta");

    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, {AssetPreimportReason::FileWatcherChanged, {std::filesystem::path("Assets") / "Models" / "MetaChangedHero.gltf.meta"}}));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, MountedExternalDependencyManifestStaysWarmWhenDependencyIsCurrent)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");
    const auto packageRoot = root / "Packages" / "StarterContent";
    const auto modelPath = packageRoot / "Models" / "MountedDependencyHero.gltf";
    WriteBinary(packageRoot / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "buffers": [
                { "uri": "Hero.bin", "byteLength": 11 }
            ],
            "images": [
                { "uri": "../Textures/HeroBaseColor.png", "mimeType": "image/png" }
            ],
            "materials": [
                {
                    "name": "HeroMaterial",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "textures": [
                { "source": 0 }
            ]
        })");
    WriteText(packageRoot / "Models" / "Hero.bin", "mesh-binary");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = AppendBuiltInShaderRootForTest(root, {EditorAssetRoot{root / "Assets", false, "Assets", root / "Library"}, EditorAssetRoot{packageRoot, false, "Packages/StarterContent"}});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);

    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, {AssetPreimportReason::FileWatcherChanged, {modelPath}})) << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
                                                                                                                << JoinImportProgressSummaries(tracker);
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, MountedExternalDependencyUsesOwningRootWhenAnotherRootHasSameRelativePath)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");
    const auto projectRoot = root / "Project";
    const auto packageRoot = root / "Packages" / "StarterContent";
    const auto modelPath = packageRoot / "Models" / "MountedDependencyCollisionHero.gltf";
    WriteBinary(projectRoot / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteBinary(packageRoot / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "buffers": [
                { "uri": "Hero.bin", "byteLength": 11 }
            ],
            "images": [
                { "uri": "../Textures/HeroBaseColor.png", "mimeType": "image/png" }
            ],
            "materials": [
                {
                    "name": "HeroMaterial",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "textures": [
                { "source": 0 }
            ]
        })");
    WriteText(packageRoot / "Models" / "Hero.bin", "mesh-binary");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = AppendBuiltInShaderRootForTest(root, {EditorAssetRoot{projectRoot, false, {}}, EditorAssetRoot{packageRoot, false, "Packages/StarterContent"}});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 3u);

    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, {AssetPreimportReason::FileWatcherChanged, {modelPath}})) << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
                                                                                                                << JoinImportProgressSummaries(tracker);
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 3u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, CompilerRelativeDependencyPathUsesThePhysicalOwningRoot)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto packageRoot = root / "PhysicalPackage";
    const auto texture = packageRoot / "Textures" / "Hero.png";
    const auto unrelated = root / "Other" / "Textures" / "Hero.png";
    WriteText(packageRoot / "Models" / "Hero.gltf", R"({"asset":{"version":"2.0"}})");
    WriteBinary(texture, TinyPng());
    WriteBinary(unrelated, TinyPng());
    const auto databaseRoots = std::vector<NLS::Editor::EditorAssetRoot>{
        EditorAssetRoot{packageRoot, false, "Packages/StarterContent"},
        EditorAssetRoot{root / "Other", false, "Other"}};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::TryGetCompilerRelativeAssetPath(
                  "Packages/StarterContent/Models/Hero.gltf", texture, databaseRoots),
              "PhysicalPackage/Textures/Hero.png");
    EXPECT_FALSE(NLS::Editor::AssetDatabase::TryGetCompilerRelativeAssetPath(
                     "Packages/StarterContent/Models/Hero.gltf", unrelated, databaseRoots)
                     .has_value());
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, MountedExternalDependencyChangePlansOwningModel)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");
    const auto packageRoot = root / "Packages" / "StarterContent";
    const auto texturePath = packageRoot / "Textures" / "HeroBaseColor.png";
    const auto modelPath = packageRoot / "Models" / "MountedDependencyChangedHero.gltf";
    WriteBinary(texturePath, TinyPng());
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "buffers": [
                { "uri": "Hero.bin", "byteLength": 11 }
            ],
            "images": [
                { "uri": "../Textures/HeroBaseColor.png", "mimeType": "image/png" }
            ],
            "materials": [
                {
                    "name": "HeroMaterial",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "textures": [
                { "source": 0 }
            ],
            "meshes": [{ "primitives": [{ "attributes": {}, "material": 0 }] }]
        })");
    WriteText(packageRoot / "Models" / "Hero.bin", "mesh-binary");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = AppendBuiltInShaderRootForTest(root, {EditorAssetRoot{root / "Assets", false, "Assets", root / "Library"}, EditorAssetRoot{packageRoot, false, "Packages/StarterContent"}});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        << JoinImportProgressSummaries(tracker);
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);

    WriteText(texturePath, "texture-after");
    const auto plan = scheduler.BuildPlan(databaseRoots, {AssetPreimportReason::FileWatcherChanged, {texturePath}});

    ASSERT_EQ(plan.assetPaths.size(), 2u);
    EXPECT_EQ(plan.assetPaths[0], "Packages/StarterContent/Textures/HeroBaseColor.png");
    EXPECT_EQ(plan.assetPaths[1], "Packages/StarterContent/Models/MountedDependencyChangedHero.gltf");

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, MountedExternalDependencyChangeIgnoresDisjointRootWithSameRelativePath)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");
    const auto packageRoot = root / "Packages" / "StarterContent";
    const auto otherRoot = root / "Other" / "StarterContent";
    const auto modelPath = packageRoot / "Models" / "MountedDependencyDisjointHero.gltf";
    WriteBinary(packageRoot / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteBinary(otherRoot / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "images": [
                { "uri": "../Textures/HeroBaseColor.png", "mimeType": "image/png" }
            ],
            "materials": [
                {
                    "name": "HeroMaterial",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "textures": [
                { "source": 0 }
            ],
            "meshes": [{ "primitives": [{ "attributes": {}, "material": 0 }] }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = AppendBuiltInShaderRootForTest(root, {EditorAssetRoot{root / "Assets", false, "Assets", root / "Library"}, EditorAssetRoot{packageRoot, false, "Packages/StarterContent"}, EditorAssetRoot{otherRoot, false, "Other"}});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup));
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 3u);

    // A current owner would be skipped even if the changed dependency matched the wrong mount.
    const auto texturePath = packageRoot / "Textures" / "HeroBaseColor.png";
    WriteText(texturePath, "texture-after");
    const auto plan = scheduler.BuildPlan(databaseRoots, {AssetPreimportReason::FileWatcherChanged, {otherRoot / "Textures" / "HeroBaseColor.png"}});
    EXPECT_TRUE(plan.assetPaths.empty());

    const auto owningPlan = scheduler.BuildPlan(databaseRoots, {AssetPreimportReason::FileWatcherChanged, {texturePath.parent_path()}});
    const std::vector<std::string> expected{
        "Packages/StarterContent/Textures/HeroBaseColor.png",
        "Packages/StarterContent/Models/MountedDependencyDisjointHero.gltf"};
    EXPECT_EQ(owningPlan.assetPaths, expected);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, MountedExternalDependencyChangeIgnoresNestedMountedRootWithSameRelativePath)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");
    const auto parentRoot = root / "Packages";
    const auto childRoot = parentRoot / "StarterContent";
    const auto modelPath = parentRoot / "Models" / "ParentPackageHero.gltf";
    WriteBinary(parentRoot / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteBinary(childRoot / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "images": [
                { "uri": "../Textures/HeroBaseColor.png", "mimeType": "image/png" }
            ],
            "materials": [
                {
                    "name": "HeroMaterial",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "textures": [
                { "source": 0 }
            ]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = AppendBuiltInShaderRootForTest(root, {EditorAssetRoot{root / "Assets", false, "Assets", root / "Library"}, EditorAssetRoot{parentRoot, false, "Packages"}, EditorAssetRoot{childRoot, false, "Packages/StarterContent"}});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup));
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 3u);

    const auto plan = scheduler.BuildPlan(databaseRoots, {AssetPreimportReason::FileWatcherChanged, {childRoot / "Textures" / "HeroBaseColor.png"}});
    EXPECT_TRUE(plan.assetPaths.empty());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, AssetCopiedOrMovedPreimportSkipsWarmSceneAssetsWhenDependenciesAreCurrent)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "CopiedHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "CopiedHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup));
    ASSERT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    const AssetPreimportRequest copiedOrMovedRequest {
        AssetPreimportReason::AssetCopiedOrMoved,
        {std::filesystem::path("Assets") / "Models" / "CopiedHero.gltf"}
    };
    ASSERT_FALSE(copiedOrMovedRequest.forceRebuildAll)
        << "Ordinary file-system preimport requests must not request a forced rebuild.";
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, {AssetPreimportReason::AssetCopiedOrMoved, {std::filesystem::path("Assets") / "Models" / "CopiedHero.gltf"}}));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, AbsoluteChangedPathsUseMountedRootInsteadOfFirstAssetsSegment)
{
    using namespace NLS::Editor;

    const auto outer = MakeEditorAssetTestRoot() / "Assets" / "NestedProject";
    const auto root = outer;
    const auto modelPath = root / "Assets" / "Models" / "NestedHero.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "NestedHeroRoot" }]
        })");
    WriteText(root / "Assets" / "Models" / "StableHero.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    const auto plan = scheduler.BuildPlan(databaseRoots, {AssetPreimportReason::FileWatcherChanged, {modelPath}});

    ASSERT_EQ(plan.assetPaths.size(), 1u);
    EXPECT_EQ(plan.assetPaths[0], "Assets/Models/NestedHero.gltf");

    std::filesystem::remove_all(root.parent_path().parent_path());
}

TEST(EditorAssetDatabaseTests, AbsoluteChangedPathsResolveCustomMountedAssetRoots)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto packageRoot = root / "Packages" / "StarterContent";
    const auto modelPath = packageRoot / "Models" / "MountedHero.gltf";
    WriteText(modelPath, R"({"asset":{"version":"2.0"}})");
    WriteText(packageRoot / "Models" / "StableHero.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = std::vector<NLS::Editor::EditorAssetRoot>{
        EditorAssetRoot{packageRoot, false, "Packages/StarterContent"}};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    const auto plan = scheduler.BuildPlan(databaseRoots, {AssetPreimportReason::FileWatcherChanged, {modelPath}});

    ASSERT_EQ(plan.assetPaths.size(), 1u);
    EXPECT_EQ(plan.assetPaths[0], "Packages/StarterContent/Models/MountedHero.gltf");

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupPlanMatchesMountedFolderAndMetaWithoutPrefixCollisions)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto content = root / "PhysicalContent";
    WriteBinary(content / "Tiles" / "Stone.png", TinyPng());
    WriteBinary(content / "TilesExtra" / "Stone.png", TinyPng());
    WriteBinary(content / "UI" / "Icon.png", TinyPng());
    WriteBinary(content / "UI" / "Icon.png.png", TinyPng());
    const std::vector<EditorAssetRoot> roots{{content, false, "Packages/Kit"}};
    ASSERT_TRUE(AssetDatabase::Refresh(roots));

    AssetPreimportRequest request{AssetPreimportReason::EditorStartup,
                                  {content / "Tiles" / ".", "Packages/Kit/UI/Icon.png.meta"}};
    request.candidateAssetPaths = {
        "Packages/Kit/TilesExtra/Stone.png",
        "Packages/Kit/Tiles/Stone.png",
        "Packages/Kit/UI/Icon.png",
        "Packages/Kit/UI/Icon.png.png"};
    const auto plan = AssetPreimportScheduler().BuildPlan(roots, request);
    const std::vector<std::string> expected{"Packages/Kit/Tiles/Stone.png", "Packages/Kit/UI/Icon.png"};
    EXPECT_EQ(plan.assetPaths, expected);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, AbsolutePathsOutsideMountedRootsAreNotEditorAssetPaths)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto outsideRoot = MakeEditorAssetTestRoot();
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    EXPECT_FALSE(NLS::Editor::AssetDatabase::TryGetEditorAssetPath(outsideRoot / "Assets" / "Models" / "Hero.gltf", databaseRoots).has_value());

    std::filesystem::remove_all(outsideRoot);
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportOnlyPlansChangedSceneAssets)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(root / "Assets" / "Models" / "ChangedHero.gltf", R"({"asset":{"version":"2.0"}})");
    WriteText(root / "Assets" / "Models" / "StableHero.gltf", R"({"asset":{"version":"2.0"}})");
    WriteText(root / "Assets" / "Textures" / "Changed.png", "not-a-real-png");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    const auto plan = scheduler.BuildPlan(databaseRoots, {AssetPreimportReason::FileWatcherChanged, {std::filesystem::path("Assets") / "Models" / "ChangedHero.gltf"}});

    ASSERT_EQ(plan.assetPaths.size(), 1u);
    EXPECT_EQ(plan.assetPaths[0], "Assets/Models/ChangedHero.gltf");

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportMatchesAbsoluteChangedScenePaths)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto changedModel = root / "Assets" / "Models" / "ChangedHero.gltf";
    WriteText(changedModel, R"({"asset":{"version":"2.0"}})");
    WriteText(root / "Assets" / "Models" / "StableHero.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    const auto plan = scheduler.BuildPlan(databaseRoots, {AssetPreimportReason::FileWatcherChanged, {changedModel}});

    ASSERT_EQ(plan.assetPaths.size(), 1u);
    EXPECT_EQ(plan.assetPaths[0], "Assets/Models/ChangedHero.gltf");

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, ArtifactTargetSelectionPreservesExplicitPlatforms)
{
    using NLS::Core::AssetType;
    using NLS::Core::ResolveArtifactTargetPlatform;
    EXPECT_EQ(ResolveArtifactTargetPlatform(AssetType::ModelScene), "editor");
    EXPECT_EQ(ResolveArtifactTargetPlatform(AssetType::Texture, "win64"), "win64");
    EXPECT_EQ(ResolveArtifactTargetPlatform(AssetType::Texture, "linux"), "linux");
#if defined(_WIN32)
    EXPECT_EQ(ResolveArtifactTargetPlatform(AssetType::Texture), "win64-dx12");
#else
    EXPECT_EQ(ResolveArtifactTargetPlatform(AssetType::Texture), "editor");
#endif
}

TEST(EditorAssetDatabaseTests, FileWatcherPreimportPlansModelWhenExternalDependencyChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(root / "Assets" / "Models" / "Hero.bin", "mesh-binary");
    WriteBinary(root / "Assets" / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteText(
        root / "Assets" / "Models" / "Hero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "buffers": [
                { "uri": "Hero.bin", "byteLength": 11 }
            ],
            "images": [
                { "uri": "../Textures/HeroBaseColor.png", "mimeType": "image/png" }
            ],
            "materials": [
                {
                    "name": "HeroMaterial",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "textures": [
                { "source": 0 }
            ],
            "meshes": [{ "primitives": [{ "attributes": {}, "material": 0 }] }]
        })");
    WriteText(root / "Assets" / "Models" / "Stable.gltf", R"({"asset":{"version":"2.0"}})");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    WriteText(root / "Assets" / "Textures" / "HeroBaseColor.png", "changed-texture-bytes");

    const auto plan = scheduler.BuildPlan(databaseRoots, {AssetPreimportReason::FileWatcherChanged, {root / "Assets" / "Textures" / "HeroBaseColor.png"}});

    ASSERT_EQ(plan.assetPaths.size(), 2u);
    EXPECT_EQ(plan.assetPaths[0], "Assets/Textures/HeroBaseColor.png");
    EXPECT_EQ(plan.assetPaths[1], "Assets/Models/Hero.gltf");

    std::error_code error;
    std::filesystem::remove_all(root, error);
#if defined(_WIN32)
    // A reader can still have the changed texture's sidecar open when the plan returns.
    const std::error_code sharingViolation(ERROR_SHARING_VIOLATION, std::system_category());
    for (int retry = 0; error == sharingViolation && retry < 10; ++retry)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::filesystem::remove_all(root, error);
    }
#endif
    EXPECT_FALSE(error) << root << ": " << error.message();
}

TEST(EditorAssetDatabaseTests, PrefabMoveRefreshesOnlyBothPathsAndRetainsTheOtherPreview)
{
    using namespace NLS::Editor;
    const auto root = MakeEditorAssetTestRoot();
    const auto roots = MakeProjectEditorAssetRoots(root);
    for (const auto* name : {"Cube", "Lamp"})
    {
        const auto path = std::string("Assets/Prefabs/") + name + ".prefab";
        NLS::Engine::GameObject object(name, "Prefab");
        const auto created = PrefabEditorWorkflow().CreatePrefabFromSelection({&object, {}, NLS::Core::AssetId::New(), path});
        ASSERT_EQ(created.status, PrefabEditorOperationStatus::Committed);
        WriteText(root / path, created.prefabSourceText);
    }

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(roots, tracker, AssetPreimportReason::EditorStartup)) << JoinDiagnosticSummaries(AssetDatabase::GetDiagnostics(roots));
    const auto before = AssetDatabase::GetPublishedState(roots);
    const auto lamp = AssetDatabase::LoadMainAssetAtPath(*before, "Assets/Prefabs/Lamp.prefab");
    ASSERT_TRUE(lamp);
    const std::string from = "Assets/Prefabs/Cube.prefab";
    const std::string to = "Assets/Cube.prefab";
    const auto guid = AssetDatabase::AssetPathToGUID(*before, from);
    ASSERT_FALSE(guid.empty());
    std::filesystem::rename(root / from, root / to);
    std::filesystem::rename(NLS::Core::GetAssetMetaPath(root / from), NLS::Core::GetAssetMetaPath(root / to));
    WriteText(root / "Assets" / "Unrelated.txt", "not part of the move");

    ResetAssetDatabaseFullSourceRefreshCountForTesting();
    ResetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting();
    ASSERT_TRUE(scheduler.Run(roots, tracker, {AssetPreimportReason::AssetCopiedOrMoved, {from, to, to + ".meta"}}))
        << JoinDiagnosticSummaries(AssetDatabase::GetDiagnostics(roots));
    EXPECT_EQ(GetAssetDatabaseFullSourceRefreshCountForTesting(), 0u);
    EXPECT_EQ(GetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting(), 2u);
    EXPECT_FALSE(std::filesystem::exists(root / "Assets" / "Unrelated.txt.meta"));
    const auto after = AssetDatabase::GetPublishedState(roots);
    EXPECT_EQ(AssetDatabase::GUIDToAssetPath(*after, guid), to);
    EXPECT_TRUE(AssetDatabase::AssetPathToGUID(*after, from).empty());
    EXPECT_EQ(AssetDatabase::GUIDToAssetPath(*before, guid), from);
    const auto retained = AssetDatabase::LoadMainAssetAtPath(*after, "Assets/Prefabs/Lamp.prefab");
    ASSERT_TRUE(retained);
    EXPECT_EQ(retained->assetId, lamp->assetId);
    EXPECT_EQ(retained->artifactPath, lamp->artifactPath);
    EXPECT_TRUE(AssetDatabase::LoadMainAssetAtPath(*after, to));
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, PreimportedPrefabArtifactIsWarmAfterDatabaseRefresh)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    NLS::Engine::GameObject gameObject("Lamp", "Prefab");
    const auto created = NLS::Editor::PrefabEditorWorkflow().CreatePrefabFromSelection({
        &gameObject,
        {},
        NLS::Core::AssetId(NLS::Guid::Parse("eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee")),
        "Assets/Prefabs/Lamp.prefab"
    });
    ASSERT_EQ(created.status, NLS::Editor::PrefabEditorOperationStatus::Committed);
    WriteText(root / "Assets" / "Prefabs" / "Lamp.prefab", created.prefabSourceText);

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup));

    const auto refreshedDatabaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(refreshedDatabaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Prefabs/Lamp.prefab", "prefab:Lamp", refreshedDatabaseRoots)
                    .has_value());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportWarmsColdModelBeforeReturning)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "StartupColdHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StartupColdHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;

    std::vector<ImportProgressEvent> events;
    const auto result = RunBlockingStartupAssetPreimport(
        options,
        [&events](const ImportProgressEvent& event)
        {
            events.push_back(event);
        });

    EXPECT_TRUE(result.succeeded);
    EXPECT_EQ(result.plannedAssetCount, 1u);
    EXPECT_EQ(result.importedAssetCount, 1u);
    EXPECT_FALSE(result.hadRunningJobsAfterCompletion);
    ASSERT_FALSE(events.empty());
    EXPECT_TRUE(std::any_of(
        events.begin(),
        events.end(),
        [](const ImportProgressEvent& event)
        {
            return event.terminalStatus == ImportJobTerminalStatus::Succeeded;
        }));
    EXPECT_EQ(
        std::count_if(
            events.begin(),
            events.end(),
            [](const ImportProgressEvent& event)
            {
                return event.message == "Importing StandardPBR shader dependency";
            }),
        0u);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/StartupColdHero.gltf", "prefab:StartupColdHero", databaseRoots)
                    .has_value());
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/StartupColdHero.gltf", false, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots).empty());
    EXPECT_FALSE(std::filesystem::exists(root / "Assets" / "Engine" / "Shaders"))
        << "Built-in ShaderLab sources must stay in App/Assets and only project Library artifacts may be generated.";

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportSucceedsWhenNoProjectAssetsNeedImport)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;

    const auto result = RunBlockingStartupAssetPreimport(options);

    EXPECT_TRUE(result.succeeded) << JoinDiagnosticSummaries(result.diagnostics);
    EXPECT_EQ(result.plannedAssetCount, 0u);
    EXPECT_EQ(result.importedAssetCount, 0u);
    EXPECT_FALSE(result.hadRunningJobsAfterCompletion);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportImportsUiDocumentSources)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "UI" / "Hud.nxml",
        R"xml(<?visual-tree-asset version="1" document-id="44444444-4444-4444-8444-444444444444"?>
<Label name="Score" text="Score: 0" layout-size="160,24" />)xml");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;

    const auto result = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(result.succeeded) << JoinDiagnosticSummaries(result.diagnostics);
    EXPECT_EQ(result.plannedAssetCount, 1u);
    EXPECT_EQ(result.importedAssetCount, 1u);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/UI/Hud.nxml", false, databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/UI/Hud.nxml", "ui-document:Hud", databaseRoots).has_value());

    // The Inspector object picker is fed from the same published snapshot list,
    // so an imported UI document must be selectable as an asset reference.
    const auto pickerEntries = BuildObjectReferencePickerEntries(*NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots));
    EXPECT_TRUE(std::any_of(
        pickerEntries.begin(),
        pickerEntries.end(),
        [](const ObjectReferencePickerEntry& entry)
        {
            return GetEditorAssetDragPayloadArtifactType(entry.payload) ==
                NLS::Core::ArtifactType::VisualTreeAsset;
        })) << "UI documents must be offered to the object reference picker";

    std::filesystem::remove_all(root);
}

NLS_LONG_RUNNING_TEST(EditorAssetDatabaseIntegrationPerformanceTests, BlockingStartupPreimportImportsBuiltInShaderForEmptyProject)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");

    StartupAssetPreimportOptions options;
    options.projectRoot = root;

    const auto result = RunBlockingStartupAssetPreimport(options);

    EXPECT_TRUE(result.succeeded) << JoinDiagnosticSummaries(result.diagnostics);
    EXPECT_EQ(result.plannedAssetCount, 0u);
    EXPECT_EQ(result.importedAssetCount, 0u);
    EXPECT_FALSE(result.hadRunningJobsAfterCompletion);
    EXPECT_FALSE(std::filesystem::exists(root / "Assets" / "Engine" / "Shaders"))
        << "Built-in ShaderLab imports must produce project Library artifacts without copying sources.";

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots).empty());

    std::filesystem::remove_all(root);
}

NLS_LONG_RUNNING_TEST(EditorAssetDatabaseIntegrationPerformanceTests, BlockingStartupPreimportDoesNotOverwriteProjectShaderLabSources)
{
    using namespace NLS::Editor;

    if (!NLS::Tests::HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "Blocking ShaderLab startup preimport requires an executable DXC compiler.";

    const auto root = MakeEditorAssetTestRoot();
    const auto bundledShaderRoot =
        std::filesystem::path(NLS_ROOT_DIR) /
        "App" /
        "Assets" /
        "Engine" /
        "Shaders";
    const auto bundledStandardPbr = bundledShaderRoot / "ShaderLab" / "StandardPBR.shader";
    const auto bundledCore = bundledShaderRoot / "NullusShaderLibrary" / "Core.hlsl";
    ASSERT_TRUE(std::filesystem::is_regular_file(bundledStandardPbr));
    ASSERT_TRUE(std::filesystem::is_regular_file(bundledCore));

    WriteText(
        root / "Assets" / "Engine" / "Shaders" / "ShaderLab" / "StandardPBR.shader",
        R"(Shader "Project/StandardPBR"
{
    SubShader
    {
        Pass
        {
            Name "Forward"
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain(float4 position : POSITION) : SV_POSITION { return position; }
            float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
}
)");
    WriteText(
        root / "Assets" / "Engine" / "Shaders" / "NullusShaderLibrary" / "Core.hlsl",
        "// stale library\n");
    WriteText(
        root / "Assets" / "Engine" / "Shaders" / "NullusShaderLibrary" / "ProjectOnly.hlsl",
        "// project local include\n");
    WriteText(
        root / "Assets" / "Models" / "StaleBundledShaderHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StaleBundledShaderHeroRoot" }]
        })");

    StartupAssetPreimportOptions options;
    options.projectRoot = root;

    const auto result = RunBlockingStartupAssetPreimport(options);

    if (!result.succeeded)
        for (const auto& diagnostic : result.diagnostics)
            ADD_FAILURE() << diagnostic.code << ": " << diagnostic.message;
    EXPECT_TRUE(result.succeeded);
    EXPECT_GE(result.importedAssetCount, 1u);
    EXPECT_EQ(
        ReadText(root / "Assets" / "Engine" / "Shaders" / "ShaderLab" / "StandardPBR.shader"),
        R"(Shader "Project/StandardPBR"
{
    SubShader
    {
        Pass
        {
            Name "Forward"
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain(float4 position : POSITION) : SV_POSITION { return position; }
            float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
}
)");
    EXPECT_EQ(
        ReadText(root / "Assets" / "Engine" / "Shaders" / "NullusShaderLibrary" / "Core.hlsl"),
        "// stale library\n");
    EXPECT_EQ(
        ReadText(root / "Assets" / "Engine" / "Shaders" / "NullusShaderLibrary" / "ProjectOnly.hlsl"),
        "// project local include\n");
    EXPECT_FALSE(std::filesystem::exists(
        root / "Assets" / "Engine" / "Shaders" / "NullusShaderLibrary" / "Common.hlsl"))
        << "Startup preimport must not seed bundled shader library files into project Assets.";

    std::filesystem::remove_all(root);
}

#if NLS_HAS_ASSIMP_FBX_IMPORTER
TEST(EditorAssetDatabaseTests, BlockingStartupPreimportFallsBackForDefaultFbxReaderWhenAutodeskSdkUnavailable)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto sourcePath = root / "Assets" / "Models" / "StartupDefaultFbx.fbx";
    std::filesystem::create_directories(sourcePath.parent_path());
    std::filesystem::copy_file(
        std::filesystem::path(NLS_ROOT_DIR) / "App" / "Assets" / "Engine" / "Models" / "Cube.fbx",
        sourcePath,
        std::filesystem::copy_options::overwrite_existing);
    WriteText(
        sourcePath.string() + ".meta",
        "GUID=1e1e1e1e-1e1e-4e1e-8e1e-1e1e1e1e1e1e\n"
        "IMPORTER_ID=scene-model\n"
        "IMPORTER_VERSION=" +
            std::to_string(NLS::Core::GetCurrentImporterVersion(
                NLS::Core::AssetType::ModelScene)) +
            "\n"
        "ASSET_TYPE=model-scene\n");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;

    const auto result = RunBlockingStartupAssetPreimport(options);

    EXPECT_TRUE(result.succeeded) << "Default FBX reader should not hard-fail startup when Autodesk SDK is unavailable.";
    EXPECT_EQ(result.plannedAssetCount, 1u);
    EXPECT_EQ(result.importedAssetCount, 1u);
    EXPECT_FALSE(result.hadRunningJobsAfterCompletion);

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/StartupDefaultFbx.fbx", false, databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/StartupDefaultFbx.fbx", "prefab:StartupDefaultFbx", databaseRoots)
                    .has_value());

    std::filesystem::remove_all(root);
}
#endif

TEST(EditorAssetDatabaseTests, StartupPreimportRunsPlannedImportsAgainstCurrentDatabaseSnapshot)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "PlannedHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "PlannedHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    const auto plan = scheduler.BuildPlan(databaseRoots);
    ASSERT_EQ(plan.assetPaths, std::vector<std::string>({"Assets/Models/PlannedHero.gltf"}));

    WriteText(
        root / "Assets" / "Models" / "CreatedAfterPlan.gltf",
        R"({"asset":{"version":"2.0"}})");

    ImportProgressTracker progressTracker;
    EXPECT_TRUE(scheduler.RunAlreadyPlanned(
        databaseRoots,
        progressTracker,
        {AssetPreimportReason::EditorStartup, {}},
        plan));

    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/PlannedHero.gltf", false, databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/CreatedAfterPlan.gltf", databaseRoots).empty());
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/CreatedAfterPlan.gltf", false, databaseRoots));

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupPreimportReportsPlanningAndCurrentAssetProgress)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ProgressHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ProgressHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    std::vector<ImportProgressEvent> events;
    const auto result = RunBlockingStartupAssetPreimport(
        {root},
        [&events](const ImportProgressEvent& event)
        {
            events.push_back(event);
        });

    EXPECT_TRUE(result.succeeded);
    ASSERT_FALSE(events.empty());
    EXPECT_TRUE(std::any_of(
        events.begin(),
        events.end(),
        [](const ImportProgressEvent& event)
        {
            return event.message == "Scanning project assets" &&
                event.sourcePath == "Assets";
        }));
    EXPECT_TRUE(std::any_of(
        events.begin(),
        events.end(),
        [](const ImportProgressEvent& event)
        {
            return event.message == "Planning startup asset imports" &&
                event.sourcePath == "Assets";
        }));
    EXPECT_TRUE(std::any_of(
        events.begin(),
        events.end(),
        [](const ImportProgressEvent& event)
        {
            return event.phase == ImportPhase::SourceParse &&
                event.sourcePath == "Assets/Models/ProgressHero.gltf";
        }));

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupPreimportReportsOneAggregatedProgressForMultipleAssets)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "FirstHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "FirstHeroRoot" }]
        })");
    WriteText(
        root / "Assets" / "Models" / "SecondHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "SecondHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    std::vector<ImportProgressEvent> events;
    const auto result = RunBlockingStartupAssetPreimport(
        {root},
        [&events](const ImportProgressEvent& event)
        {
            events.push_back(event);
        });

    EXPECT_TRUE(result.succeeded);
    EXPECT_EQ(result.plannedAssetCount, 2u);
    EXPECT_EQ(result.importedAssetCount, 2u);

    std::vector<ImportProgressEvent> importEvents;
    std::copy_if(
        events.begin(),
        events.end(),
        std::back_inserter(importEvents),
        [](const ImportProgressEvent& event)
        {
            // Built-in shader dependency imports run in their own batch with their own
            // progress account, so mixing them with the model batch makes the sequence
            // appear to reset from 1.0 back to 0.0. Only the model assets belong to
            // the one aggregated batch this test is about.
            return event.jobId.IsValid() &&
                event.sourcePath.rfind("Assets/Models/", 0) == 0;
        });
    ASSERT_FALSE(importEvents.empty());

    double previousProgress = 0.0;
    for (const auto& event : importEvents)
    {
        EXPECT_GE(event.normalizedProgress, previousProgress);
        previousProgress = event.normalizedProgress;
    }
    EXPECT_DOUBLE_EQ(importEvents.back().normalizedProgress, 1.0);

    const auto secondAssetProgressAfterFirstCompletion = std::find_if(
        importEvents.begin(),
        importEvents.end(),
        [](const ImportProgressEvent& event)
        {
            return event.sourcePath == "Assets/Models/SecondHero.gltf" &&
                event.normalizedProgress >= 0.5;
        });
    ASSERT_NE(secondAssetProgressAfterFirstCompletion, importEvents.end());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BatchModelImportPublishesBothModelsThroughTheSharedCompiler)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto firstPath = root / "Assets" / "Models" / "PreparedFirst.gltf";
    const auto secondPath = root / "Assets" / "Models" / "PreparedSecond.gltf";
    const auto writeModel = [](const std::filesystem::path& path, const char* nodeName)
    {
        WriteText(
            path,
            std::string("{\n") +
                "  \"asset\": { \"version\": \"2.0\" },\n" +
                "  \"scene\": 0,\n" +
                "  \"scenes\": [{ \"nodes\": [0] }],\n" +
                "  \"nodes\": [{ \"name\": \"" + nodeName + "\" }]\n" +
                "}\n");
    };
    writeModel(firstPath, "PreparedFirstRoot");
    writeModel(secondPath, "PreparedSecondRoot");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    std::vector<ImportProgressEvent> events;
    ImportProgressTracker progressTracker;
    progressTracker.Subscribe(
        [&events](const ImportProgressEvent& event)
        {
            events.push_back(event);
        });
    const std::array<std::string, 2u> assetPaths {
        "Assets/Models/PreparedFirst.gltf",
        "Assets/Models/PreparedSecond.gltf"
    };
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAssetsFromCurrentDatabase(
        std::span<const std::string>(assetPaths.data(), assetPaths.size()),
        progressTracker,
        false,
        assetPaths.size(),
        databaseRoots))
        << JoinDiagnosticSummaries(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));

    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 2u);
    for (const auto& assetPath : assetPaths)
    {
        const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(assetPath, databaseRoots);
        ASSERT_TRUE(manifest.has_value());
        EXPECT_NE(manifest->FindPrimaryArtifact(), nullptr);
    }
    EXPECT_EQ(
        std::count_if(
            events.begin(),
            events.end(),
            [](const ImportProgressEvent& event)
            {
                return event.terminalStatus == ImportJobTerminalStatus::Succeeded;
            }),
        assetPaths.size());

    std::filesystem::remove_all(root);
}

TEST(EditorRuntimeAssetDatabaseTests, ReusesRuntimeDependenciesForEverySourceRecord)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect runtime asset database load work.";
#else
    constexpr size_t kSubAssetCount = 64u;
    constexpr size_t kDependencyCount = 32u;
    const auto root = MakeEditorAssetTestRoot();
    const auto sourceAssetId = WriteRuntimeAssetDatabaseForTest(root, kSubAssetCount, kDependencyCount);

    NLS::Core::ImportedAssetDB persistedArtifactDatabase;
    ASSERT_TRUE(persistedArtifactDatabase.Load(root / "Library" / "ArtifactDB"))
        << persistedArtifactDatabase.GetLastError();
    ASSERT_EQ(persistedArtifactDatabase.GetRecords().size(), kSubAssetCount);
    EXPECT_EQ(
        persistedArtifactDatabase.GetRecords().front().status,
        NLS::Core::ArtifactRecordStatus::UpToDate);
    EXPECT_EQ(persistedArtifactDatabase.GetRecords().front().targetPlatform, "editor");

    NLS::Editor::EditorRuntimeAssetDatabaseLoadStats stats;
    const auto runtimeAssetDatabase = NLS::Editor::LoadEditorRuntimeAssetDatabaseForTesting(
        root,
        true,
        &stats);

    ASSERT_TRUE(runtimeAssetDatabase.has_value());
    EXPECT_EQ(stats.sourceManifestBuildCount, 1u);
    EXPECT_EQ(stats.runtimeDependencyBuildCount, 1u);
    EXPECT_EQ(runtimeAssetDatabase->GetManifest().entries.size(), kSubAssetCount);
    EXPECT_EQ(runtimeAssetDatabase->GetManifest().roots.size(), 1u);
    for (const auto& entry : runtimeAssetDatabase->GetManifest().entries)
    {
        EXPECT_EQ(entry.assetId, sourceAssetId);
        EXPECT_EQ(entry.dependencies.size(), kDependencyCount);
    }

    std::filesystem::remove_all(root);
#endif
}

TEST(EditorRuntimeAssetDatabaseTests, DependencyCacheBenchmark)
{
    if (const char* enabled = std::getenv("NLS_RUN_RUNTIME_ASSET_DATABASE_BENCHMARK");
        enabled == nullptr || std::string_view(enabled) != "1")
    {
        GTEST_SKIP() << "Set NLS_RUN_RUNTIME_ASSET_DATABASE_BENCHMARK=1 to run the runtime asset database benchmark.";
    }

#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to compare runtime asset database load paths.";
#else
    constexpr size_t kSubAssetCount = 1024u;
    constexpr size_t kDependencyCount = 128u;
    const auto root = MakeEditorAssetTestRoot();
    (void)WriteRuntimeAssetDatabaseForTest(root, kSubAssetCount, kDependencyCount);
    const auto runTrial = [&](const bool cacheRuntimeDependencies)
    {
        NLS::Editor::EditorRuntimeAssetDatabaseLoadStats stats;
        const auto begin = std::chrono::steady_clock::now();
        const auto runtimeAssetDatabase = NLS::Editor::LoadEditorRuntimeAssetDatabaseForTesting(
            root,
            cacheRuntimeDependencies,
            &stats);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - begin).count();
        EXPECT_TRUE(runtimeAssetDatabase.has_value());
        EXPECT_EQ(stats.sourceManifestBuildCount, 1u);
        EXPECT_EQ(
            stats.runtimeDependencyBuildCount,
            cacheRuntimeDependencies ? 1u : kSubAssetCount);
        return elapsed;
    };

    std::array<int64_t, 3u> legacyMilliseconds {};
    std::array<int64_t, 3u> cachedMilliseconds {};
    for (size_t trial = 0u; trial < legacyMilliseconds.size(); ++trial)
    {
        legacyMilliseconds[trial] = runTrial(false);
        cachedMilliseconds[trial] = runTrial(true);
    }
    std::sort(legacyMilliseconds.begin(), legacyMilliseconds.end());
    std::sort(cachedMilliseconds.begin(), cachedMilliseconds.end());
    std::cout << "[RuntimeAssetDatabaseBenchmark] legacyMs="
        << legacyMilliseconds[0] << ',' << legacyMilliseconds[1] << ',' << legacyMilliseconds[2]
        << " cachedMs="
        << cachedMilliseconds[0] << ',' << cachedMilliseconds[1] << ',' << cachedMilliseconds[2]
        << " subAssets=" << kSubAssetCount
        << " dependencies=" << kDependencyCount
        << '\n';

    std::filesystem::remove_all(root);
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreparedPrefabPreflightBudgetCapsAttempts)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "A_FirstHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "FirstHeroRoot" }]
        })");

    WriteText(
        root / "Assets" / "Models" / "B_SecondHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "SecondHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/A_FirstHero.gltf", databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/B_SecondHero.gltf", databaseRoots));

#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Editor::EditorAssetDragDropBridge bridge(root / "Assets");
    const auto secondGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/B_SecondHero.gltf", databaseRoots);
    ASSERT_FALSE(secondGuid.empty());
    NLS::Editor::UnifiedPrefabLoadRequest secondRequest;
    secondRequest.source = NLS::Editor::NormalizePrefabSourceIdentity(
        root,
        "Assets/Models/B_SecondHero.gltf",
        "prefab:B_SecondHero",
        NLS::Core::AssetId(NLS::Guid::Parse(secondGuid)),
        NLS::Core::AssetType::ModelScene);
    secondRequest.requiredReadiness = NLS::Editor::UnifiedPrefabReadiness::PrefabGraphOnly;
    secondRequest.allowPending = false;
    auto seededSecondCache = bridge.LoadUnifiedPrefabShared(secondRequest);
    ASSERT_NE(seededSecondCache.prefab, nullptr);
    NLS::Editor::ClearImportedPrefabHotCacheForTesting();
#endif

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.enablePreparedPrefabCachePreflight = true;
    options.maxPreparedPrefabCachePreflightCount = 1u;
    options.priorityPreparedPrefabAssetPaths = {"Assets/Models/B_SecondHero.gltf"};

    const auto result = RunBlockingStartupAssetPreimport(options);

    EXPECT_TRUE(result.succeeded);
    EXPECT_EQ(result.plannedAssetCount, 0u);
    EXPECT_EQ(result.importedAssetCount, 0u);
    EXPECT_EQ(result.preparedPrefabCachePreflightAttemptCount, 1u);
#if defined(NLS_ENABLE_TEST_HOOKS)
    EXPECT_EQ(result.preparedPrefabCachePreflightCount, 1u);
#else
    EXPECT_EQ(result.preparedPrefabCachePreflightCount, 0u);
#endif

#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Core::ClearArtifactLoadTelemetry();
    auto secondLoad = bridge.LoadUnifiedPrefabShared(secondRequest);
    ASSERT_NE(secondLoad.prefab, nullptr);
    const auto secondRecords = NLS::Core::SnapshotArtifactLoadTelemetry();
    EXPECT_GE(
        CountArtifactTelemetryStage(
            secondRecords,
            NLS::Core::ArtifactLoadTelemetryStage::CacheHit),
        1u);

    NLS::Editor::ClearImportedPrefabHotCacheForTesting();
    const auto firstGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/A_FirstHero.gltf", databaseRoots);
    ASSERT_FALSE(firstGuid.empty());
    NLS::Editor::UnifiedPrefabLoadRequest firstRequest;
    firstRequest.source = NLS::Editor::NormalizePrefabSourceIdentity(
        root,
        "Assets/Models/A_FirstHero.gltf",
        "prefab:A_FirstHero",
        NLS::Core::AssetId(NLS::Guid::Parse(firstGuid)),
        NLS::Core::AssetType::ModelScene);
    firstRequest.requiredReadiness = NLS::Editor::UnifiedPrefabReadiness::PrefabGraphOnly;
    firstRequest.allowPending = false;

    NLS::Core::ClearArtifactLoadTelemetry();
    auto firstLoad = bridge.LoadUnifiedPrefabShared(firstRequest);
    ASSERT_NE(firstLoad.prefab, nullptr);
    const auto firstRecords = NLS::Core::SnapshotArtifactLoadTelemetry();
    EXPECT_EQ(
        CountArtifactTelemetryStage(
            firstRecords,
            NLS::Core::ArtifactLoadTelemetryStage::CacheHit),
        0u);
    EXPECT_GE(
        CountArtifactTelemetryStage(
            firstRecords,
            NLS::Core::ArtifactLoadTelemetryStage::PrefabGraphLoad),
        1u);
#endif

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupPreimportProgressLabelIncludesCurrentAssetPath)
{
    using namespace NLS::Editor;

    ImportProgressEvent event;
    event.message = "Reading model source";
    event.sourcePath = "Assets/Model/main_sponza/NewSponza_Main_Zup_003.fbx";

    EXPECT_EQ(
        FormatStartupAssetPreimportProgressLabel(event),
        "Reading model source: NewSponza_Main_Zup_003.fbx (Assets/Model/main_sponza/NewSponza_Main_Zup_003.fbx)");
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportProducesWarmDragHandleBeforeEditorOpens)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "StartupDragHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StartupDragHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    const auto result = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(result.succeeded);
    ASSERT_FALSE(result.hadRunningJobsAfterCompletion);

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto guid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/StartupDragHero.gltf", databaseRoots);
    ASSERT_FALSE(guid.empty());

    const auto payload = MakeEditorAssetDragPayload(
        "Assets/Models/StartupDragHero.gltf",
        NLS::Core::AssetId(NLS::Guid::Parse(guid)),
        "prefab:StartupDragHero",
        NLS::Core::ArtifactType::Prefab,
        true,
        true);

    NLS::Engine::Scene scene;
    EditorAssetDragDropBridge bridge(root / "Assets");
    const auto drop = bridge.DropImportedAssetHandleIntoHierarchy(payload, scene);

    ASSERT_TRUE(drop.handled);
    EXPECT_FALSE(drop.pendingImport);
    ASSERT_EQ(drop.dragDrop.status, DragDropOperationStatus::Committed);
    ASSERT_EQ(scene.GetGameObjects().size(), 1u);
    EXPECT_EQ(scene.GetGameObjects().front()->GetName(), "StartupDragHeroRoot");

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportRepairsUnreadableWarmPrefabBeforeEditorOpens)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "UnreadableWarmHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "UnreadableWarmHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/UnreadableWarmHero.gltf", databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/UnreadableWarmHero.gltf", false, databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath("Assets/Models/UnreadableWarmHero.gltf", "prefab:UnreadableWarmHero", databaseRoots)
                        .has_value());

        const auto artifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
            "Assets/Models/UnreadableWarmHero.gltf",
            "prefab:UnreadableWarmHero",
            databaseRoots);
        ASSERT_FALSE(artifactPath.empty());
        WriteText(artifactPath, "not a prefab graph");
    }

    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/UnreadableWarmHero.gltf", false, databaseRoots));
        EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath("Assets/Models/UnreadableWarmHero.gltf", "prefab:UnreadableWarmHero", databaseRoots)
                         .has_value());

        const auto plan = AssetPreimportScheduler().BuildPlan(databaseRoots);
        ASSERT_EQ(plan.assetPaths.size(), 1u);
        EXPECT_EQ(plan.assetPaths[0], "Assets/Models/UnreadableWarmHero.gltf");
    }

    const auto result = RunBlockingStartupAssetPreimport({root});

    ASSERT_TRUE(result.succeeded);
    EXPECT_EQ(result.plannedAssetCount, 1u);
    EXPECT_EQ(result.importedAssetCount, 1u);
    EXPECT_FALSE(result.hadRunningJobsAfterCompletion);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto guid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/UnreadableWarmHero.gltf", databaseRoots);
    ASSERT_FALSE(guid.empty());

    const auto payload = MakeEditorAssetDragPayload(
        "Assets/Models/UnreadableWarmHero.gltf",
        NLS::Core::AssetId(NLS::Guid::Parse(guid)),
        "prefab:UnreadableWarmHero",
        NLS::Core::ArtifactType::Prefab,
        true,
        true);

    NLS::Engine::Scene scene;
    EditorAssetDragDropBridge bridge(root / "Assets");
    const auto drop = bridge.DropImportedAssetHandleIntoHierarchy(payload, scene);

    ASSERT_TRUE(drop.handled);
    EXPECT_FALSE(drop.pendingImport);
    ASSERT_EQ(drop.dragDrop.status, DragDropOperationStatus::Committed);
    ASSERT_EQ(scene.GetGameObjects().size(), 1u);
    EXPECT_EQ(scene.GetGameObjects().front()->GetName(), "UnreadableWarmHeroRoot");

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportRejectsEscapingDatabaseArtifactPath)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto outsideRoot =
        std::filesystem::temp_directory_path() /
        ("nullus_database_escaping_artifact_" + NLS::Guid::New().ToString());
    std::filesystem::path outsideArtifactPath;
    std::string outsideArtifactBytes;
    WriteText(
        root / "Assets" / "Models" / "EscapingDatabaseHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "EscapingDatabaseHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/EscapingDatabaseHero.gltf", databaseRoots));

        const auto artifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
            "Assets/Models/EscapingDatabaseHero.gltf",
            "prefab:EscapingDatabaseHero",
            databaseRoots);
        ASSERT_FALSE(artifactPath.empty());

        std::filesystem::create_directories(outsideRoot);
        outsideArtifactPath = outsideRoot / artifactPath.filename();
        std::filesystem::copy_file(
            artifactPath,
            outsideArtifactPath,
            std::filesystem::copy_options::overwrite_existing);
        outsideArtifactBytes = ReadText(outsideArtifactPath);

        ReplaceArtifactDatabaseFieldForTest(
            root / "Library" / "ArtifactDB",
            "prefab:EscapingDatabaseHero",
            7u,
            outsideArtifactPath.string());
    }
    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/EscapingDatabaseHero.gltf", false, databaseRoots));
        EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath("Assets/Models/EscapingDatabaseHero.gltf", "prefab:EscapingDatabaseHero", databaseRoots)
                         .has_value());

        const auto plan = AssetPreimportScheduler().BuildPlan(databaseRoots);
        ASSERT_EQ(plan.assetPaths.size(), 1u);
        EXPECT_NE(
            std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Models/EscapingDatabaseHero.gltf"),
            plan.assetPaths.end());
    }

    const auto result = RunBlockingStartupAssetPreimport({root});
    EXPECT_FALSE(result.succeeded);
    EXPECT_TRUE(std::any_of(result.diagnostics.begin(), result.diagnostics.end(), [](const auto& diagnostic)
    {
        return diagnostic.code == "assetdatabase-artifactdb-read-failed" &&
            diagnostic.message.find("content-addressed storage") != std::string::npos;
    })) << JoinDiagnosticSummaries(result.diagnostics);
    EXPECT_EQ(ReadText(outsideArtifactPath), outsideArtifactBytes);

    std::filesystem::remove_all(outsideRoot);
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, DatabaseArtifactPathRejectsProjectRelativeTypedPayloadNameInsideOwnerArtifactRoot)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ProjectRelativeArtifactHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ProjectRelativeArtifactHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/ProjectRelativeArtifactHero.gltf", databaseRoots));

        ReplaceArtifactDatabaseFieldForTest(
            root / "Library" / "ArtifactDB",
            "prefab:ProjectRelativeArtifactHero",
            7u,
            "Library/Artifacts/ProjectRelativeArtifactHero/670d35a0d13abf40dfcf953b26cff38db2ba16c57287f484aa491e4fcb490772");
    }

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/ProjectRelativeArtifactHero.gltf", false, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(
                     "Assets/Models/ProjectRelativeArtifactHero.gltf",
                     "prefab:ProjectRelativeArtifactHero",
                     databaseRoots)
                     .has_value());

    const auto plan = AssetPreimportScheduler().BuildPlan(databaseRoots);
    ASSERT_EQ(plan.assetPaths.size(), 1u);
    EXPECT_NE(
        std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Models/ProjectRelativeArtifactHero.gltf"),
        plan.assetPaths.end());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportRejectsArtifactRootRelativeTypedPayloadName)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Model" / "ArtifactRootRelativeHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ArtifactRootRelativeHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Model/ArtifactRootRelativeHero.gltf", databaseRoots));

        ReplaceArtifactDatabaseFieldForTest(
            root / "Library" / "ArtifactDB",
            "prefab:ArtifactRootRelativeHero",
            7u,
            "670d35a0d13abf40dfcf953b26cff38db2ba16c57287f484aa491e4fcb490772");
    }

    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_FALSE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(
                         "Assets/Model/ArtifactRootRelativeHero.gltf",
                         "prefab:ArtifactRootRelativeHero",
                         databaseRoots)
                         .has_value());

        const auto plan = AssetPreimportScheduler().BuildPlan(databaseRoots);
        ASSERT_EQ(plan.assetPaths.size(), 1u);
        EXPECT_NE(
            std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Model/ArtifactRootRelativeHero.gltf"),
            plan.assetPaths.end());
    }

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportScansAssetsButDoesNotImportLibraryArtifacts)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "LibraryIsCacheHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "LibraryIsCacheHeroRoot" }]
        })");
    WriteText(root / "Library" / "Artifacts" / "cached" / "670d35a0d13abf40dfcf953b26cff38db2ba16c57287f484aa491e4fcb490772", "cached-prefab");
    WriteText(root / "Library" / "Artifacts" / "cached" / "36eee85124b95361c55a48634e6956a87607d0b6a69bfd04ffcd04f145ffa8d7", "cached-mesh");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto result = RunBlockingStartupAssetPreimport({root});

    EXPECT_TRUE(result.succeeded);
    EXPECT_EQ(result.plannedAssetCount, 1u);
    EXPECT_EQ(result.importedAssetCount, 1u);
    EXPECT_FALSE(std::filesystem::exists(
        root / "Library" / "Artifacts" / "cached" /
            "670d35a0d13abf40dfcf953b26cff38db2ba16c57287f484aa491e4fcb490772.meta"));
    EXPECT_FALSE(std::filesystem::exists(
        root / "Library" / "Artifacts" / "cached" / "36eee85124b95361c55a48634e6956a87607d0b6a69bfd04ffcd04f145ffa8d7.meta"));

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto plan = AssetPreimportScheduler().BuildPlan(databaseRoots);
    EXPECT_TRUE(plan.assetPaths.empty());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportUsesCacheForUnchangedRepeatStartup)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "CachedStartupHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "CachedStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    EXPECT_FALSE(firstResult.usedCache);
    EXPECT_EQ(firstResult.plannedAssetCount, 1u);
    EXPECT_EQ(firstResult.importedAssetCount, 1u);

    std::vector<std::string> progressMessages;
    const auto secondResult = RunBlockingStartupAssetPreimport(
        options,
        [&progressMessages](const ImportProgressEvent& event)
        {
            progressMessages.push_back(event.message);
        });

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_TRUE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    ASSERT_FALSE(progressMessages.empty());
    EXPECT_EQ(progressMessages.front(), "Checking startup asset cache");
    EXPECT_NE(
        std::find(progressMessages.begin(), progressMessages.end(), "Startup asset artifacts are current"),
        progressMessages.end());
    EXPECT_EQ(
        std::find(progressMessages.begin(), progressMessages.end(), "Scanning project assets"),
        progressMessages.end());
    EXPECT_EQ(
        std::find(progressMessages.begin(), progressMessages.end(), "Planning startup asset imports"),
        progressMessages.end());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportUsesOverlappedCacheAnalysisForUnchangedRepeatStartup)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "OverlappedCachedStartupHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "OverlappedCachedStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    auto cacheAnalysisTask = StartStartupAssetPreimportCacheAnalysis(root);
    const auto secondResult = RunBlockingStartupAssetPreimport(options, {}, &cacheAnalysisTask);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_TRUE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupPreimportSkipsAlreadyCurrentAssetsDuringPlanning)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "PlanSkipWarmHeroA.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "PlanSkipWarmHeroARoot" }]
        })");
    WriteText(
        root / "Assets" / "Models" / "PlanSkipWarmHeroB.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "PlanSkipWarmHeroBRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    EXPECT_EQ(firstResult.plannedAssetCount, 2u);
    EXPECT_EQ(firstResult.importedAssetCount, 2u);

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    WriteText(
        root / "Assets" / "Models" / "PlanSkipWarmHeroB.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "PlanSkipWarmHeroBRootChanged" }]
        })");

    const auto secondResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupPreimportLoadsCacheIndexOnceForChangedSourceMiss)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto stableModelPath = root / "Assets" / "Models" / "SinglePassStableHero.gltf";
    const auto changedModelPath = root / "Assets" / "Models" / "SinglePassChangedHero.gltf";
    WriteText(
        stableModelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "SinglePassStableHeroRoot" }]
        })");
    WriteText(
        changedModelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "SinglePassChangedHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 2u);
    ASSERT_EQ(firstResult.importedAssetCount, 2u);

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    WriteText(
        changedModelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "SinglePassChangedHeroRootUpdated" }]
        })");

    ResetStartupAssetPreimportIndexLoadCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);
    EXPECT_EQ(GetStartupAssetPreimportIndexLoadCountForTesting(), 1u);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup cache index loads.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportAvoidsFullSourceRefreshForChangedSourceMiss)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto stableModelPath = root / "Assets" / "Models" / "TargetedRefreshStableHero.gltf";
    const auto changedModelPath = root / "Assets" / "Models" / "TargetedRefreshChangedHero.gltf";
    WriteText(
        stableModelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "TargetedRefreshStableHeroRoot" }]
        })");
    WriteText(
        changedModelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "TargetedRefreshChangedHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 2u);
    ASSERT_EQ(firstResult.importedAssetCount, 2u);

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    WriteText(
        changedModelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "TargetedRefreshChangedHeroRootUpdated" }]
        })");

    ResetAssetDatabaseFullSourceRefreshCountForTesting();
    ResetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);
    EXPECT_EQ(GetAssetDatabaseFullSourceRefreshCountForTesting(), 0u);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count full source refreshes.";
#endif
}

TEST(EditorAssetDatabaseTests, TargetedRefreshLazilyLoadsPersistedManifestForKnownSource)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "LazyTargetedManifestHero.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "LazyTargetedManifestHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    {
        const auto warmDatabaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(warmDatabaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/LazyTargetedManifestHero.gltf", warmDatabaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(
            "Assets/Models/LazyTargetedManifestHero.gltf", false, warmDatabaseRoots));
    }

    ResetAssetDatabaseFullSourceRefreshCountForTesting();
    ResetAssetDatabasePersistedManifestLoadCountForTesting();
    const auto targetedDatabaseRoots = MakeProjectEditorAssetRoots(root);
    const std::array knownSourcePaths {modelPath};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::RefreshKnownSourceAssets(knownSourcePaths, targetedDatabaseRoots));
    EXPECT_EQ(GetAssetDatabaseFullSourceRefreshCountForTesting(), 0u);
    EXPECT_EQ(GetAssetDatabasePersistedManifestLoadCountForTesting(), 0u);

    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(
        "Assets/Models/LazyTargetedManifestHero.gltf", targetedDatabaseRoots);
    ASSERT_TRUE(manifest.has_value());
    EXPECT_TRUE(manifest->sourceAssetId.IsValid());
    EXPECT_NE(manifest->FindSubAsset("prefab:LazyTargetedManifestHero"), nullptr);

    const auto artifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
        "Assets/Models/LazyTargetedManifestHero.gltf",
        "prefab:LazyTargetedManifestHero",
        targetedDatabaseRoots);
    EXPECT_FALSE(artifactPath.empty());
    EXPECT_TRUE(std::filesystem::exists(artifactPath));

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count full source refreshes.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportCacheHitAvoidsRecursiveSourceEnumeration)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "EnumerationFastPathHeroA.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "EnumerationFastPathHeroARoot" }]
        })");
    WriteText(
        root / "Assets" / "Models" / "EnumerationFastPathHeroB.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "EnumerationFastPathHeroBRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 2u);
    ASSERT_EQ(firstResult.importedAssetCount, 2u);
    ASSERT_TRUE(std::filesystem::exists(root / "Library" / "Editor" / "StartupAssetPreimport.stamp"));

    ResetStartupAssetPreimportSourceEnumerationCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_TRUE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_EQ(GetStartupAssetPreimportSourceEnumerationCountForTesting(), 0u);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup source enumeration.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupIndexReimportsEditedSceneAndReusesItsNewArtifact)
{
    using namespace NLS::Editor;
    const auto root = MakeEditorAssetTestRoot();
    const auto scenePath = root / "Assets/Scenes/Room.scene";
    const auto fixture = std::filesystem::path(NLS_ROOT_DIR) / "Tests/Fixtures/ObjectGraph/simple_scene.objectgraph.json";
    auto sceneText = ReadText(fixture);
    WriteText(scenePath, sceneText);
    PrepareStandardPbrFreshnessOnlyDependency(root);
    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;
    const auto first = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(first.succeeded) << JoinDiagnosticSummaries(first.diagnostics);
    ASSERT_EQ(first.importedAssetCount, 1u);
    ASSERT_TRUE(RunBlockingStartupAssetPreimport(options).usedCache);

    const auto name = sceneText.find("Main Scene");
    ASSERT_NE(name, std::string::npos);
    sceneText.replace(name, 10u, "Edited Scene");
    WriteText(scenePath, sceneText);
    const auto edited = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(edited.succeeded) << JoinDiagnosticSummaries(edited.diagnostics);
    EXPECT_EQ(edited.plannedAssetCount, 1u);
    EXPECT_EQ(edited.importedAssetCount, 1u);
    EXPECT_TRUE(AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Scenes/Room.scene", false, MakeProjectEditorAssetRoots(root)));
    EXPECT_TRUE(RunBlockingStartupAssetPreimport(options).usedCache);
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupPreimportNegativeCacheSkipsUnchangedFailedSource)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteBinary(root / "Assets" / "Textures" / "Broken.png", {0x00u, 0x01u, 0x02u});
    WriteBinary(root / "Assets" / "Textures" / "Good.png", TinyPng());
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    EXPECT_FALSE(firstResult.succeeded);
    EXPECT_EQ(firstResult.plannedAssetCount, 2u);
    EXPECT_EQ(firstResult.importedAssetCount, 1u);

    // The failed source is retained as a negative-cache entry: the next
    // launch recognizes it as unchanged and does not retry the import.
    const auto secondResult = RunBlockingStartupAssetPreimport(options);
    EXPECT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);

    // Changing the failed source clears its negative-cache entry.
    WriteBinary(root / "Assets" / "Textures" / "Broken.png", TinyPng());
    const auto thirdResult = RunBlockingStartupAssetPreimport(options);
    EXPECT_TRUE(thirdResult.succeeded) << JoinDiagnosticSummaries(thirdResult.diagnostics);
    EXPECT_GE(thirdResult.plannedAssetCount, 1u);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required for startup preimport tests.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportCacheHitAvoidsContentHashReads)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "FingerprintFastPathHeroA.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "FingerprintFastPathHeroARoot" }]
        })");
    WriteText(
        root / "Assets" / "Models" / "FingerprintFastPathHeroB.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "FingerprintFastPathHeroBRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 2u);
    ASSERT_EQ(firstResult.importedAssetCount, 2u);
    ASSERT_TRUE(std::filesystem::exists(root / "Library" / "Editor" / "StartupAssetPreimport.stamp"));

    ResetStartupAssetPreimportContentHashReadCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_TRUE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_EQ(GetStartupAssetPreimportContentHashReadCountForTesting(), 0u);

#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup content hash reads.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportIndexRebuildUsesManifestContentHashes)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "IndexManifestHashHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "IndexManifestHashHeroRoot" }]
        })");
    WriteText(
        root / "Assets" / "Models" / "IndexManifestHashSidekick.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "IndexManifestHashSidekickRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto result = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(result.succeeded) << JoinDiagnosticSummaries(result.diagnostics);
    ASSERT_FALSE(result.usedCache);

    std::unordered_map<std::string, std::string> manifestHashesByArtifactPath;
    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        for (const auto* assetPath : {
            "Assets/Models/IndexManifestHashHero.gltf",
            "Assets/Models/IndexManifestHashSidekick.gltf"})
        {
            const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(assetPath, databaseRoots);
            ASSERT_TRUE(manifest.has_value());
            for (const auto& artifact : manifest->subAssets)
            {
                const auto artifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(assetPath, artifact.subAssetKey, databaseRoots);
                ASSERT_FALSE(artifactPath.empty());
                manifestHashesByArtifactPath.emplace(
                    NLS::Core::NormalizeAssetPath(artifactPath).generic_string(),
                    artifact.contentHash);
            }
        }
    }
    ASSERT_FALSE(manifestHashesByArtifactPath.empty());

    ResetStartupAssetPreimportContentHashReadCountForTesting();
    ASSERT_TRUE(RewriteStartupAssetPreimportIndexForTesting(root));
    ASSERT_TRUE(IsStartupAssetPreimportIndexBinaryForTesting(
        root / "Library" / "Editor" / "StartupAssetPreimport.stamp"));
    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));

    std::ifstream indexInput(root / "Library" / "Editor" / "StartupAssetPreimport.stamp", std::ios::binary);
    ASSERT_TRUE(indexInput);
    std::string line;
    size_t checkedArtifactLines = 0u;
    while (std::getline(indexInput, line))
    {
        std::istringstream stream(line);
        std::string key;
        stream >> key;
        if (key != "artifact")
            continue;

        std::string artifactPath;
        std::string stamp;
        std::string contentHash;
        std::string fingerprint;
        stream >> std::quoted(artifactPath)
            >> std::quoted(stamp)
            >> std::quoted(contentHash)
            >> std::quoted(fingerprint);
        ASSERT_FALSE(stream.fail());
        const auto found = manifestHashesByArtifactPath.find(artifactPath);
        if (found == manifestHashesByArtifactPath.end())
            continue;
        EXPECT_EQ(contentHash, found->second);
        ++checkedArtifactLines;
    }
    EXPECT_EQ(checkedArtifactLines, manifestHashesByArtifactPath.size());

#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup content hash reads.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportIndexRebuildUsesFastArtifactStamps)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "IndexMetadataHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "IndexMetadataHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/IndexMetadataHero.gltf", databaseRoots);
    ASSERT_TRUE(manifest.has_value());

    ResetStartupAssetPreimportFileMetadataQueryCountForTesting();
    ResetStartupAssetPreimportFastFileMetadataQueryCountForTesting();
    ASSERT_TRUE(RewriteStartupAssetPreimportIndexForTesting(root));
    // The rebuilt index also contains built-in shader and dependency artifacts,
    // so its total artifact count is intentionally broader than this model manifest.
    EXPECT_GT(GetStartupAssetPreimportFastFileMetadataQueryCountForTesting(), 0u);
    EXPECT_GT(GetStartupAssetPreimportFileMetadataQueryCountForTesting(), 0u);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup artifact metadata queries.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportMissingIndexSkipsImporterFingerprintComputation)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto result = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(result.succeeded) << JoinDiagnosticSummaries(result.diagnostics);
    EXPECT_EQ(result.cacheValidationProfile.missReason, "index-unavailable");
    EXPECT_EQ(result.cacheValidationProfile.importerFingerprintComputeCount, 0u);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup importer fingerprint computation.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportCacheHitQueriesFileMetadataOncePerEntry)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "MetadataFastPathHeroA.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "MetadataFastPathHeroARoot" }]
        })");
    WriteText(
        root / "Assets" / "Models" / "MetadataFastPathHeroB.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "MetadataFastPathHeroBRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 2u);
    ASSERT_EQ(firstResult.importedAssetCount, 2u);

    ResetStartupAssetPreimportFileMetadataQueryCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_TRUE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    const size_t expectedMetadataQueryUpperBound =
        secondResult.cacheValidationProfile.trackedFileEntryCount +
        secondResult.cacheValidationProfile.sourceDirectoryEntryCount;
    EXPECT_LE(
        GetStartupAssetPreimportFileMetadataQueryCountForTesting(),
        expectedMetadataQueryUpperBound);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup file metadata queries.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportCacheHitReportsValidationProfile)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ProfiledCacheHeroA.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ProfiledCacheHeroARoot" }]
        })");
    WriteText(
        root / "Assets" / "Models" / "ProfiledCacheHeroB.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ProfiledCacheHeroBRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    ResetStartupAssetPreimportFileMetadataQueryCountForTesting();
    ResetStartupAssetPreimportContentHashReadCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    ASSERT_TRUE(secondResult.usedCache);
    // Six sources: the two model assets plus their .meta files, and both built-in
    // ShaderLab sources. SpriteUnlit.shader only participates now that sibling roots
    // sharing a mount path are each tried during resolution.
    EXPECT_EQ(secondResult.cacheValidationProfile.sourceEntryCount, 6u);
    EXPECT_EQ(secondResult.cacheValidationProfile.sourceDirectoryEntryCount, 2u);
    EXPECT_EQ(secondResult.cacheValidationProfile.fileMetadataQueryCount, GetStartupAssetPreimportFileMetadataQueryCountForTesting());
    EXPECT_EQ(secondResult.cacheValidationProfile.contentHashReadCount, GetStartupAssetPreimportContentHashReadCountForTesting());

    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
    const auto indexText = ReadText(root / "Library" / "Editor" / "StartupAssetPreimport.stamp");
    const auto countRows = [&indexText](const std::string_view prefix)
    {
        std::istringstream input(indexText);
        std::string line;
        size_t count = 0u;
        while (std::getline(input, line))
            count += line.starts_with(prefix) ? 1u : 0u;
        return count;
    };
    const auto sourceCount = countRows("source ");
    const auto dependencyCount = countRows("dependency ");
    const auto artifactCount = countRows("artifact ");
    EXPECT_EQ(secondResult.cacheValidationProfile.sourceEntryCount, sourceCount);
    EXPECT_EQ(secondResult.cacheValidationProfile.sourceDirectoryEntryCount, countRows("sourceDirectory "));
    EXPECT_GT(dependencyCount, 0u);
    EXPECT_GE(artifactCount, 6u);
    EXPECT_EQ(secondResult.cacheValidationProfile.dependencyEntryCount, dependencyCount);
    EXPECT_EQ(secondResult.cacheValidationProfile.artifactEntryCount, artifactCount);
    EXPECT_EQ(secondResult.cacheValidationProfile.trackedFileEntryCount,
        sourceCount + dependencyCount + artifactCount);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to report startup cache validation profile counters.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportCacheIndexRebuildSkipsUnchangedShardWrites)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ShardWriteHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ShardWriteHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    EXPECT_GT(GetStartupAssetPreimportShardWriteCountForTesting(), 0u);

    ResetStartupAssetPreimportShardWriteCountForTesting();
    ASSERT_TRUE(RewriteStartupAssetPreimportIndexForTesting(root));
    EXPECT_EQ(GetStartupAssetPreimportShardWriteCountForTesting(), 0u);

    const auto secondResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    ASSERT_TRUE(secondResult.usedCache);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup index shard writes.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportPatchesChangedSourceIndexWhenPlanIsEmpty)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "StampOnlyStartupHero.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StampOnlyStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 1u);
    ASSERT_EQ(firstResult.importedAssetCount, 1u);

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const auto text = ReadText(modelPath);
    WriteText(modelPath, text);

    ResetStartupAssetPreimportFullIndexRebuildCountForTesting();
    ResetStartupAssetPreimportPatchedIndexWriteCountForTesting();
    ResetStartupAssetPreimportContentHashReadCountForTesting();

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_EQ(GetStartupAssetPreimportFullIndexRebuildCountForTesting(), 0u);
    EXPECT_EQ(GetStartupAssetPreimportPatchedIndexWriteCountForTesting(), 1u);
    EXPECT_EQ(GetStartupAssetPreimportContentHashReadCountForTesting(), 1u);

    const auto thirdResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(thirdResult.succeeded) << JoinDiagnosticSummaries(thirdResult.diagnostics);
    EXPECT_TRUE(thirdResult.usedCache);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup index patching.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportPatchesChangedSourceIndexWhenPreviousContentHashIsEmpty)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "StampOnlyStartupHeroMissingHash.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StampOnlyStartupHeroMissingHashRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 1u);
    ASSERT_EQ(firstResult.importedAssetCount, 1u);

    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
    const auto stampPath = root / "Library" / "Editor" / "StartupAssetPreimport.stamp";
    ClearStartupPreimportSourceContentHashForTest(
        stampPath,
        "Assets",
        "Models/StampOnlyStartupHeroMissingHash.gltf");

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const auto text = ReadText(modelPath);
    WriteText(modelPath, text);

    ResetStartupAssetPreimportFullIndexRebuildCountForTesting();
    ResetStartupAssetPreimportPatchedIndexWriteCountForTesting();

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_EQ(GetStartupAssetPreimportFullIndexRebuildCountForTesting(), 0u);
    EXPECT_EQ(GetStartupAssetPreimportPatchedIndexWriteCountForTesting(), 1u);

    const auto thirdResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(thirdResult.succeeded) << JoinDiagnosticSummaries(thirdResult.diagnostics);
    EXPECT_TRUE(thirdResult.usedCache);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup index patching.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportPatchesBuiltInShaderSourceWhenProjectPrefixAlsoMatches)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 0u);
    ASSERT_EQ(firstResult.importedAssetCount, 0u);

    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
    const auto stampPath = root / "Library" / "Editor" / "StartupAssetPreimport.stamp";
    ClearStartupPreimportSourceContentHashForTest(
        stampPath,
        "Assets/Engine/Shaders/ShaderLab",
        "StandardPBR.shader");

    ResetStartupAssetPreimportFullIndexRebuildCountForTesting();
    ResetStartupAssetPreimportPatchedIndexWriteCountForTesting();

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_EQ(GetStartupAssetPreimportFullIndexRebuildCountForTesting(), 0u);
    EXPECT_EQ(GetStartupAssetPreimportPatchedIndexWriteCountForTesting(), 1u);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup index patching.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportTracksBuiltInShaderIncludesOutsideProjectAssets)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Core;
    using namespace NLS::Editor;
    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");
    constexpr const char* includeAssetPath = "Assets/Engine/Shaders/LightGridCommon.hlsli";
    const auto includePath = ResolveEditorAssetPath(MakeProjectEditorAssetRoots(root), includeAssetPath);
    ASSERT_TRUE(std::filesystem::is_regular_file(includePath));
    ASSERT_FALSE(IsPathInsideEditorAssetRoot(includePath, root / "Assets"));
    const auto includeHash = ContentHashForFreshnessOnlyShaderManifest(includePath);
    ASSERT_FALSE(includeHash.empty());
    PrepareStandardPbrFreshnessOnlyDependency(root,
        {{AssetDependencyKind::SourceFileHash, includeAssetPath, includeHash}});

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    const auto initial = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(initial.succeeded) << JoinDiagnosticSummaries(initial.diagnostics);
    EXPECT_EQ(initial.importedAssetCount, 0u);
    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
    const auto index = ReadText(root / "Library" / "Editor" / "StartupAssetPreimport.stamp");
    EXPECT_NE(index.find(includeAssetPath), std::string::npos)
        << "The startup cache must track the physical include behind its logical engine mount.";
    EXPECT_NE(index.find(includeHash), std::string::npos);
    EXPECT_TRUE(RunBlockingStartupAssetPreimport(options).usedCache);
    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to inspect the startup index.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportCacheIndexRecordsPerAssetInputKeys)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ManifestFreshnessKeyHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ManifestFreshnessKeyHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto result = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(result.succeeded) << JoinDiagnosticSummaries(result.diagnostics);
    ASSERT_FALSE(result.usedCache);

#if defined(NLS_ENABLE_TEST_HOOKS)
    ASSERT_TRUE(IsStartupAssetPreimportIndexBinaryForTesting(
        root / "Library" / "Editor" / "StartupAssetPreimport.stamp"));
    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
#endif
    const auto indexText = ReadText(root / "Library" / "Editor" / "StartupAssetPreimport.stamp");
    // INC-01: freshness is keyed per asset, not by one global fingerprint.
    EXPECT_EQ(indexText.find("startup-manifest-freshness-v1"), std::string::npos);
    EXPECT_EQ(indexText.find("importers "), std::string::npos);
    ASSERT_NE(indexText.find("input-fnv1a64:"), std::string::npos);
    // Every source line carries its own input key as the last field.
    {
        std::istringstream input(indexText);
        std::string line;
        size_t sourceLines = 0u;
        while (std::getline(input, line))
        {
            if (!line.starts_with("source "))
                continue;
            ++sourceLines;
            EXPECT_NE(line.find("input-fnv1a64:"), std::string::npos) << line;
        }
        EXPECT_GT(sourceLines, 0u);
    }

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupPreimportCacheHitMigratesLegacyTextIndexToBinary)
{
#if !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to rewrite a legacy startup index.";
#else
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "LegacyIndexMigrationHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "LegacyIndexMigrationHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;
    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);

    const auto stampPath = root / "Library" / "Editor" / "StartupAssetPreimport.stamp";
    ASSERT_TRUE(IsStartupAssetPreimportIndexBinaryForTesting(stampPath));
    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
    ASSERT_FALSE(IsStartupAssetPreimportIndexBinaryForTesting(stampPath));

    ResetStartupAssetPreimportPatchedIndexWriteCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_TRUE(secondResult.usedCache);
    EXPECT_EQ(GetStartupAssetPreimportPatchedIndexWriteCountForTesting(), 1u);
    EXPECT_TRUE(IsStartupAssetPreimportIndexBinaryForTesting(stampPath));

    const auto thirdResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(thirdResult.succeeded) << JoinDiagnosticSummaries(thirdResult.diagnostics);
    EXPECT_TRUE(thirdResult.usedCache);

    std::filesystem::remove_all(root);
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportCacheIgnoresBuiltInShaderTimestampOnlyChanges)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(root / "Assets" / "Models" / "ColdHero.gltf", R"({"asset":{"version":"2.0"}})");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    const auto standardPbrPath =
        std::filesystem::path(NLS_ROOT_DIR) /
        "App" /
        "Assets" /
        "Engine" /
        "Shaders" /
        "ShaderLab" /
        "StandardPBR.shader";
    ASSERT_TRUE(std::filesystem::is_regular_file(standardPbrPath));
    std::error_code error;
    const auto originalWriteTime = std::filesystem::last_write_time(standardPbrPath, error);
    ASSERT_FALSE(error);
    std::filesystem::last_write_time(
        standardPbrPath,
        originalWriteTime + std::chrono::seconds(1),
        error);
    ASSERT_FALSE(error);

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_TRUE(secondResult.usedCache)
        << "Built-in shader timestamp-only changes are build noise and should not force project startup to "
           "replan assets.";
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);

    std::filesystem::last_write_time(standardPbrPath, originalWriteTime, error);
    ASSERT_FALSE(error);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to verify startup cache behavior.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportCacheMissReportsInputHashReason)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "MissReasonHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "MissReasonHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

#if defined(NLS_ENABLE_TEST_HOOKS)
    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
#endif
    const auto indexPath = root / "Library" / "Editor" / "StartupAssetPreimport.stamp";
    auto indexText = ReadText(indexPath);
    ASSERT_EQ(TamperStartupIndexInputHashForSource(indexText, "MissReasonHero.gltf\""), 1u);
    WriteText(indexPath, indexText);

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.cacheValidationProfile.missReason, "input-hash-mismatch");

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupPreimportInputHashMismatchTargetsOnlyStaleShaderSources)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ToolchainOnlyHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ToolchainOnlyHeroRoot" }]
        })");
    WriteBinary(root / "Assets" / "Textures" / "ToolchainOnlyAlbedo.png", TinyPng());
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
    const auto indexPath = root / "Library" / "Editor" / "StartupAssetPreimport.stamp";
    auto indexText = ReadText(indexPath);
    // Simulate a shader toolchain change: only the built-in ShaderLab
    // sources' input keys go stale (both .shader asset entries).
    ASSERT_EQ(TamperStartupIndexInputHashForSource(indexText, ".shader\""), 2u);
    WriteText(indexPath, indexText);

    ResetAssetDatabaseFullSourceRefreshCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.cacheValidationProfile.missReason, "input-hash-mismatch");
    EXPECT_EQ(secondResult.plannedAssetCount, 0u)
        << "Stale shader input keys should not force project model/texture startup assets to replan.";
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_EQ(GetAssetDatabaseFullSourceRefreshCountForTesting(), 0u)
        << "Input-key targeted startup misses should stay on the known-source refresh path.";
    // Both built-in ShaderLab sources (StandardPBR and SpriteUnlit) are startup sources,
    // so a toolchain change has to refresh both. Two was previously reported as one
    // because the SpriteUnlit root could not be resolved -- see the mount-path fix that
    // lets sibling roots sharing a mount path each be tried.
    EXPECT_EQ(GetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting(), 2u)
        << "Shader toolchain freshness should refresh only the affected shader source, not every cached startup source.";

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count targeted refresh behavior.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportInputHashMismatchSkipsValidatedPrefabPayloadProbe)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto assetPath = std::string("Assets/Models/ValidatedPayloadProbeHero.gltf");
    WriteText(
        root / assetPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ValidatedPayloadProbeHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_EQ(firstResult.importedAssetCount, 1u);

    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
    const auto indexPath = root / "Library" / "Editor" / "StartupAssetPreimport.stamp";
    auto indexText = ReadText(indexPath);
    // Simulate a model importer change: only this model's input key is stale.
    ASSERT_EQ(TamperStartupIndexInputHashForSource(indexText, "ValidatedPayloadProbeHero.gltf\""), 1u);
    WriteText(indexPath, indexText);

    ResetAssetDatabaseArtifactManifestCurrentCheckCountForTesting();
    ResetAssetDatabasePrefabArtifactLoadCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.cacheValidationProfile.missReason, "input-hash-mismatch");
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_GT(GetAssetDatabaseArtifactManifestCurrentCheckCountForTesting(), 0u);
    EXPECT_EQ(GetAssetDatabasePrefabArtifactLoadCountForTesting(), 0u)
        << "A cache-validated input-key miss must not deserialize the prefab payload again.";

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to verify startup cache behavior.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportTimestampOnlySourceMismatchSkipsValidatedPrefabPayloadProbe)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "TimestampOnlyPayloadProbeHero.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "TimestampOnlyPayloadProbeHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_EQ(firstResult.importedAssetCount, 1u);

    std::error_code error;
    const auto originalWriteTime = std::filesystem::last_write_time(modelPath, error);
    ASSERT_FALSE(error);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    std::filesystem::last_write_time(modelPath, std::filesystem::file_time_type::clock::now(), error);
    ASSERT_FALSE(error);
    EXPECT_NE(std::filesystem::last_write_time(modelPath, error), originalWriteTime);
    ASSERT_FALSE(error);

    ResetAssetDatabaseArtifactManifestCurrentCheckCountForTesting();
    ResetAssetDatabasePrefabArtifactLoadCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.cacheValidationProfile.missReason, "source-mismatch");
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    const auto roots = MakeProjectEditorAssetRoots(root);
    const bool hasSpriteShader = !NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Engine/Shaders/ShaderLab/SpriteUnlit.shader", roots).empty();
    EXPECT_EQ(GetAssetDatabaseArtifactManifestCurrentCheckCountForTesting(), hasSpriteShader ? 2u : 1u)
        << "Only StandardPBR and the mounted SpriteUnlit dependency should need freshness queries.";
    EXPECT_EQ(GetAssetDatabasePrefabArtifactLoadCountForTesting(), 0u)
        << "A timestamp-only source mismatch must not deserialize an already cache-validated prefab payload.";

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to verify startup cache behavior.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportArtifactDatabaseChangeRevalidatesButDoesNotReimport)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ArtifactStampHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ArtifactStampHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    // Another process committed to the ArtifactDB (its data file changed):
    // with per-asset input keys this alone must not invalidate anything.
    const auto dataFilePath = root / "Library" / "ArtifactDB" / "data.mdb";
    ASSERT_TRUE(std::filesystem::is_regular_file(dataFilePath));
    std::error_code error;
    const auto originalWriteTime = std::filesystem::last_write_time(dataFilePath, error);
    ASSERT_FALSE(error);
    std::filesystem::last_write_time(dataFilePath, originalWriteTime + std::chrono::seconds(1), error);
    ASSERT_FALSE(error);

    ResetAssetDatabaseFullSourceRefreshCountForTesting();
    ResetStartupAssetPreimportFullIndexRebuildCountForTesting();
    ResetStartupAssetPreimportPatchedIndexWriteCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    // The ArtifactDB change is a soft signal: manifests are re-asked per
    // asset, but current assets are neither replanned nor imported.
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.cacheValidationProfile.missReason, "artifact-database-stamp-mismatch");
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_EQ(GetAssetDatabaseFullSourceRefreshCountForTesting(), 0u);
    EXPECT_EQ(GetStartupAssetPreimportFullIndexRebuildCountForTesting(), 0u);
    EXPECT_EQ(GetStartupAssetPreimportPatchedIndexWriteCountForTesting(), 1u);

    const auto thirdResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(thirdResult.succeeded) << JoinDiagnosticSummaries(thirdResult.diagnostics);
    EXPECT_TRUE(thirdResult.usedCache);

    std::filesystem::last_write_time(dataFilePath, originalWriteTime, error);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to verify startup cache index patching.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportDependencyChangeTargetsOnlyOwner)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "DependencyOwnerHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "DependencyOwnerHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.importedAssetCount, 1u);

    // Corrupt one recorded dependency content hash in the index. Which
    // dependency exists depends on the shader fixture mode: with a real
    // compiler the StandardPBR manifest depends on its include files; with
    // the freshness-only fixture the model manifest depends on the shader
    // source itself. Either way exactly one owner must be invalidated.
    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
    const auto indexPath = root / "Library" / "Editor" / "StartupAssetPreimport.stamp";
    const auto tamperDependencyHash =
        [](std::string& indexText, const std::string_view ownerFragment, const std::string_view relativeFragment)
    {
        std::istringstream input(indexText);
        std::ostringstream output;
        std::string line;
        size_t tamperedCount = 0u;
        while (std::getline(input, line))
        {
            if (line.starts_with("dependency ") &&
                line.find(ownerFragment) != std::string::npos &&
                line.find(relativeFragment) != std::string::npos)
            {
                size_t searchFrom = 0u;
                for (int field = 0; field < 4; ++field)
                {
                    const auto open = line.find('"', searchFrom);
                    const auto close = line.find('"', open + 1u);
                    if (open == std::string::npos || close == std::string::npos)
                        break;
                    searchFrom = close + 1u;
                    if (field == 3)
                    {
                        line.replace(open + 1u, close - open - 1u, "fnv1a64:0");
                        ++tamperedCount;
                    }
                }
            }
            output << line << '\n';
        }
        indexText = output.str();
        return tamperedCount;
    };

    auto indexText = ReadText(indexPath);
    size_t tamperedCount = tamperDependencyHash(
        indexText,
        "\"Assets/Engine/Shaders/ShaderLab/StandardPBR.shader\"",
        "\"Assets/Engine/Shaders/CommonTypes.hlsli\"");
    std::filesystem::path dependencyFile;
    if (tamperedCount == 1u)
    {
        dependencyFile = std::filesystem::path(NLS_ROOT_DIR) /
            "App" / "Assets" / "Engine" / "Shaders" / "CommonTypes.hlsli";
    }
    else
    {
        tamperedCount = tamperDependencyHash(
            indexText,
            "DependencyOwnerHero.gltf\"",
            "\"Assets/Engine/Shaders/ShaderLab/StandardPBR.shader\"");
        dependencyFile = std::filesystem::path(NLS_ROOT_DIR) /
            "App" / "Assets" / "Engine" / "Shaders" / "ShaderLab" / "StandardPBR.shader";
    }
    ASSERT_EQ(tamperedCount, 1u);
    WriteText(indexPath, indexText);

    ASSERT_TRUE(std::filesystem::is_regular_file(dependencyFile));
    std::error_code error;
    const auto originalWriteTime = std::filesystem::last_write_time(dependencyFile, error);
    ASSERT_FALSE(error);
    std::filesystem::last_write_time(dependencyFile, originalWriteTime + std::chrono::seconds(1), error);
    ASSERT_FALSE(error);

    ResetAssetDatabaseFullSourceRefreshCountForTesting();
    ResetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.cacheValidationProfile.missReason, "input-hash-mismatch");
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_EQ(GetAssetDatabaseFullSourceRefreshCountForTesting(), 0u);
    EXPECT_GE(GetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting(), 1u);
    EXPECT_LE(GetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting(), 2u);

    const auto thirdResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(thirdResult.succeeded) << JoinDiagnosticSummaries(thirdResult.diagnostics);
    EXPECT_TRUE(thirdResult.usedCache)
        << "The owner-targeted patch must persist the corrected dependency/input-key state.";

    std::filesystem::last_write_time(dependencyFile, originalWriteTime, error);
    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to verify startup cache behavior.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportMetaSettingsChangeInvalidatesOnlyItsAsset)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "SettingsKeyHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "SettingsKeyHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.importedAssetCount, 1u);

    // Byte-level .meta change (parsed settings unchanged): the settings
    // component of the asset's input key must still flag it.
    const auto metaPath = root / "Assets" / "Models" / "SettingsKeyHero.gltf.meta";
    ASSERT_TRUE(std::filesystem::is_regular_file(metaPath));
    WriteText(metaPath, ReadText(metaPath) + "\n");

    ResetAssetDatabaseFullSourceRefreshCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.cacheValidationProfile.missReason, "input-hash-mismatch");
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_EQ(GetAssetDatabaseFullSourceRefreshCountForTesting(), 0u);

    const auto thirdResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(thirdResult.succeeded) << JoinDiagnosticSummaries(thirdResult.diagnostics);
    EXPECT_TRUE(thirdResult.usedCache);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to verify startup cache behavior.";
#endif
}

TEST(EditorAssetDatabaseTests, StartupPreimportDirectoryChangeFallsBackToSourceEnumeration)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "DirectoryStampStableHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "DirectoryStampStableHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 1u);
    ASSERT_EQ(firstResult.importedAssetCount, 1u);

    std::error_code error;
    const auto modelsDirectory = root / "Assets" / "Models";
    const auto originalDirectoryWriteTime = std::filesystem::last_write_time(modelsDirectory, error);
    ASSERT_FALSE(error);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    WriteText(
        modelsDirectory / "DirectoryStampAddedHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "DirectoryStampAddedHeroRoot" }]
        })");
    std::filesystem::last_write_time(modelsDirectory, originalDirectoryWriteTime, error);
    ASSERT_FALSE(error);

    ResetStartupAssetPreimportSourceEnumerationCountForTesting();
    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);
    EXPECT_GT(GetStartupAssetPreimportSourceEnumerationCountForTesting(), 0u);

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to count startup source enumeration.";
#endif
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportCacheIgnoresNonStartupAssetChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "CacheIgnoresTextHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "CacheIgnoresTextHeroRoot" }]
        })");
    WriteText(root / "Assets" / "Docs" / "notes.txt", "startup cache should not track this file\n");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    EXPECT_EQ(firstResult.plannedAssetCount, 1u);
    EXPECT_EQ(firstResult.importedAssetCount, 1u);

    WriteText(root / "Assets" / "Docs" / "notes.txt", "changed non-startup source\n");

    std::vector<std::string> progressMessages;
    const auto secondResult = RunBlockingStartupAssetPreimport(
        options,
        [&progressMessages](const ImportProgressEvent& event)
        {
            progressMessages.push_back(event.message);
        });

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_TRUE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);
    EXPECT_EQ(
        std::find(progressMessages.begin(), progressMessages.end(), "Scanning project assets"),
        progressMessages.end());
    EXPECT_EQ(
        std::find(progressMessages.begin(), progressMessages.end(), "Planning startup asset imports"),
        progressMessages.end());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportInvalidatesCacheWhenAssetChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "InvalidatedStartupHero.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "InvalidatedStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "InvalidatedStartupHeroRootChanged" }]
        })");

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportInvalidatesCacheWhenMetaChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "MetaInvalidatedStartupHero.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "MetaInvalidatedStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    WriteText(modelPath.string() + ".meta", "guid=11111111111111111111111111111111\nimporter=scene-model\nversion=9\n");

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportInvalidatesCacheWhenArtifactPayloadChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "MissingPayloadStartupHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "MissingPayloadStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto artifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
        "Assets/Models/MissingPayloadStartupHero.gltf",
        "prefab:MissingPayloadStartupHero",
        databaseRoots);
    ASSERT_FALSE(artifactPath.empty());
    ASSERT_TRUE(std::filesystem::remove(artifactPath));

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportInvalidatesCacheWhenArtifactPayloadContentChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "CorruptPayloadStartupHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "CorruptPayloadStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto artifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
        "Assets/Models/CorruptPayloadStartupHero.gltf",
        "prefab:CorruptPayloadStartupHero",
        databaseRoots);
    ASSERT_FALSE(artifactPath.empty());
    std::error_code error;
    const auto originalWriteTime = std::filesystem::last_write_time(artifactPath, error);
    ASSERT_FALSE(error);
    const auto originalSize = std::filesystem::file_size(artifactPath, error);
    ASSERT_FALSE(error);
    WriteText(artifactPath, std::string(static_cast<size_t>(originalSize), 'x'));
    std::filesystem::last_write_time(artifactPath, originalWriteTime, error);
    ASSERT_FALSE(error);

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportInvalidatesTruncatedBinaryCacheIndex)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "TruncatedBinaryIndexStartupHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "TruncatedBinaryIndexStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;
    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);

    const auto stampPath = root / "Library" / "Editor" / "StartupAssetPreimport.stamp";
#if defined(NLS_ENABLE_TEST_HOOKS)
    ASSERT_TRUE(IsStartupAssetPreimportIndexBinaryForTesting(stampPath));
#endif
    std::array<char, 12u> truncatedHeader {};
    {
        std::ifstream input(stampPath, std::ios::binary);
        ASSERT_TRUE(input);
        input.read(truncatedHeader.data(), static_cast<std::streamsize>(truncatedHeader.size()));
        ASSERT_EQ(input.gcount(), static_cast<std::streamsize>(truncatedHeader.size()));
    }
    {
        std::ofstream output(stampPath, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(output);
        output.write(truncatedHeader.data(), static_cast<std::streamsize>(truncatedHeader.size()));
    }

    const auto secondResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportInvalidatesTruncatedCacheIndex)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "TruncatedIndexStartupHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "TruncatedIndexStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    WriteText(
        root / "Library" / "Editor" / "StartupAssetPreimport.stamp",
        "version \"3\"\n"
        "projectRoot \"truncated\"\n"
        "importers \"truncated\"\n"
        "artifactDb \"truncated\"\n");

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 0u);
    EXPECT_EQ(secondResult.importedAssetCount, 0u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportRejectsEscapingArtifactPathInCacheIndex)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "EscapingIndexStartupHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "EscapingIndexStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    const auto indexPath = root / "Library" / "Editor" / "StartupAssetPreimport.stamp";
#if defined(NLS_ENABLE_TEST_HOOKS)
    ASSERT_TRUE(RewriteStartupAssetPreimportIndexAsLegacyTextForTesting(root));
#endif
    auto indexText = ReadText(indexPath);
    const auto artifactLine = indexText.find("artifact ");
    ASSERT_NE(artifactLine, std::string::npos);
    const auto artifactLineEnd = indexText.find('\n', artifactLine);
    ASSERT_NE(artifactLineEnd, std::string::npos);
    const auto originalArtifactLine = indexText.substr(artifactLine, artifactLineEnd - artifactLine);

    std::istringstream artifactStream(originalArtifactLine);
    std::string key;
    std::string artifactPath;
    std::string stamp;
    std::string contentHash;
    std::string fingerprint;
    artifactStream >> key
        >> std::quoted(artifactPath)
        >> std::quoted(stamp)
        >> std::quoted(contentHash)
        >> std::quoted(fingerprint);
    ASSERT_FALSE(artifactStream.fail());

    const auto escapedPath = (root / "Library" / "Artifacts" / ".." / "EscapedStartupPayload").lexically_normal();
    std::ostringstream tamperedLineStream;
    tamperedLineStream << "artifact "
        << std::quoted(escapedPath.generic_string()) << ' '
        << std::quoted(stamp) << ' '
        << std::quoted(contentHash) << ' '
        << std::quoted(fingerprint);
    const auto tamperedLine = tamperedLineStream.str();
    indexText.replace(artifactLine, artifactLineEnd - artifactLine, tamperedLine);
    WriteText(indexPath, indexText);

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportFallsBackToFullPlanWhenArtifactPayloadChangesDuringSourceChange)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ChangedSourceStartupHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ChangedSourceStartupHeroRoot" }]
        })");
    WriteText(
        root / "Assets" / "Models" / "MissingPayloadDuringSourceChangeHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "MissingPayloadDuringSourceChangeHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 2u);
    ASSERT_EQ(firstResult.importedAssetCount, 2u);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto artifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
        "Assets/Models/MissingPayloadDuringSourceChangeHero.gltf",
        "prefab:MissingPayloadDuringSourceChangeHero",
        databaseRoots);
    ASSERT_FALSE(artifactPath.empty());
    ASSERT_TRUE(std::filesystem::remove(artifactPath));

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    WriteText(
        root / "Assets" / "Models" / "ChangedSourceStartupHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ChangedSourceStartupHeroRootUpdated" }]
        })");

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 2u);
    EXPECT_EQ(secondResult.importedAssetCount, 2u);

    std::filesystem::remove_all(root);
}

void PrepareTexturedStartupModel(const std::filesystem::path& root)
{
    WriteBinary(root / "Assets/Textures/Albedo.png", TinyPng());
    WriteText(root / "Assets/Models/Hero.gltf", R"({
        "asset": { "version": "2.0" },
        "images": [{ "uri": "../Textures/Albedo.png" }],
        "textures": [{ "source": 0 }],
        "materials": [{ "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } } }],
        "meshes": [{ "primitives": [{ "attributes": {}, "material": 0 }] }],
        "nodes": [{ "mesh": 0 }],
        "scenes": [{ "nodes": [0] }],
        "scene": 0
    })");
    WriteText(root / "Assets/Models/Independent.gltf", R"({
        "asset": { "version": "2.0" },
        "scene": 0, "scenes": [{ "nodes": [0] }], "nodes": [{ "name": "Independent" }]
    })");
    PrepareStandardPbrFreshnessOnlyDependency(root);
}

static void CheckPublishedModelTexture(const std::filesystem::path& root, const NLS::Core::ArtifactManifest& manifest, const NLS::Core::AssetId& textureId)
{
    using namespace NLS::Core;
    ImportedAssetDB db;
    ASSERT_TRUE(db.Load(root / "Library/ArtifactDB"));
    size_t generated = 0u;
    for (const auto& dependency : manifest.dependencies)
    {
        if (dependency.kind != AssetDependencyKind::ImportedArtifact || dependency.hashOrVersion != "texture:main" || dependency.value == textureId.ToString())
            continue;
        const auto texturePlatform = ResolveArtifactTargetPlatform(AssetType::Texture, manifest.targetPlatform);
        const auto child = db.BuildManifestForSource(AssetId(NLS::Guid::Parse(dependency.value)), texturePlatform);
        ASSERT_TRUE(child) << dependency.value;
        EXPECT_EQ(child->importerId, "embedded-texture");
        const auto* artifact = child->FindSubAsset("texture:main");
        ASSERT_NE(artifact, nullptr);
        EXPECT_EQ(artifact->artifactType, ArtifactType::Texture);
        const auto input = std::find_if(manifest.dependencies.begin(), manifest.dependencies.end(), [&](const auto& candidate)
                                        { return candidate.kind == AssetDependencyKind::ArtifactBuildInput && candidate.value == dependency.value + "#texture:main"; });
        ASSERT_NE(input, manifest.dependencies.end());
        EXPECT_EQ(input->hashOrVersion, artifact->contentHash);
        ++generated;
    }
    EXPECT_EQ(generated, 1u);
}

TEST(EditorAssetDatabaseTests, ModelLocalTextureSurvivesPublication)
{
    using namespace NLS::Editor;
    using namespace NLS::Core;
    const auto root = MakeEditorAssetTestRoot();
    PrepareTexturedStartupModel(root);
    const auto roots = MakeProjectEditorAssetRoots(root);
    const auto image = root / "Assets/Textures/Albedo.png";
    auto meta = AssetMeta::CreateForAsset(image);
    meta.settings["TEXTURE_SRGB"] = "false";
    ASSERT_TRUE(meta.Save(GetAssetMetaPath(image)));
    ASSERT_TRUE(AssetDatabase::Refresh(roots));
    ASSERT_TRUE(AssetDatabase::ImportAsset("Assets/Textures/Albedo.png", roots));
    const std::string modelPath = "Assets/Models/Hero.gltf";
    ASSERT_TRUE(AssetDatabase::ImportAsset(modelPath, roots));
    const auto manifest = AssetDatabase::GetArtifactManifestForAssetPath(modelPath, roots);
    ASSERT_TRUE(manifest);
    CheckPublishedModelTexture(root, *manifest, meta.id);
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, StartupUpdatesModelBuildInputsWhenOnlyTextureSettingsChange)
{
    using namespace NLS::Editor;
    const auto root = MakeEditorAssetTestRoot();
    PrepareTexturedStartupModel(root);
    const auto roots = MakeProjectEditorAssetRoots(root);
    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;
    const auto initial = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(initial.succeeded) << JoinDiagnosticSummaries(initial.diagnostics);
    ASSERT_TRUE(AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/Hero.gltf", false, roots));
    const auto textureMeta = root / "Assets/Textures/Albedo.png.meta";
    auto meta = NLS::Core::AssetMeta::Load(textureMeta);
    ASSERT_TRUE(meta);
    meta->settings["TEXTURE_SRGB"] = "false";
    ASSERT_TRUE(meta->Save(textureMeta));

    const auto refreshed = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(refreshed.succeeded) << JoinDiagnosticSummaries(refreshed.diagnostics);
    EXPECT_EQ(refreshed.plannedAssetCount, 2u);
    EXPECT_EQ(refreshed.importedAssetCount, 2u);
    const auto manifest = AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/Hero.gltf", roots);
    ASSERT_TRUE(manifest);
    CheckPublishedModelTexture(root, *manifest, meta->id);
    EXPECT_TRUE(AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/Hero.gltf", false, roots));
    EXPECT_TRUE(RunBlockingStartupAssetPreimport(options).usedCache);
    std::filesystem::remove_all(root);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(EditorAssetDatabaseTests, StartupIndexRejectsOutdatedArtifactBuildInputs)
{
    using namespace NLS::Editor;
    const auto root = MakeEditorAssetTestRoot();
    PrepareTexturedStartupModel(root);
    const auto roots = MakeProjectEditorAssetRoots(root);
    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;
    const auto initial = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(initial.succeeded) << JoinDiagnosticSummaries(initial.diagnostics);

    const std::string path = "Assets/Models/Hero.gltf";
    auto manifest = AssetDatabase::GetArtifactManifestForAssetPath(path, roots);
    ASSERT_TRUE(manifest);
    const auto input = std::find_if(manifest->dependencies.begin(), manifest->dependencies.end(), [](const auto& dependency)
                                    { return dependency.kind == NLS::Core::AssetDependencyKind::ArtifactBuildInput; });
    ASSERT_NE(input, manifest->dependencies.end());
    input->hashOrVersion = "obsolete";
    SaveArtifactManifestForTest(root, *manifest, path);
    EXPECT_FALSE(RewriteStartupAssetPreimportIndexForTesting(root));

    const auto repaired = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(repaired.succeeded) << JoinDiagnosticSummaries(repaired.diagnostics);
    EXPECT_EQ(repaired.plannedAssetCount, 1u);
    EXPECT_EQ(repaired.importedAssetCount, 1u);
    EXPECT_TRUE(AssetDatabase::IsArtifactManifestCurrentForAssetPath(path, false, roots));
    EXPECT_TRUE(RunBlockingStartupAssetPreimport(options).usedCache);
    std::filesystem::remove_all(root);
}
#endif

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportInvalidatesCacheWhenExternalModelDependencyChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(root / "Assets" / "Models" / "ExternalDependencyHero.bin", std::string(64, '\0'));
    WriteText(
        root / "Assets" / "Models" / "ExternalDependencyHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "buffers": [{ "uri": "ExternalDependencyHero.bin", "byteLength": 64 }],
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ExternalDependencyHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 1u);
    ASSERT_EQ(firstResult.importedAssetCount, 1u);

    WriteText(root / "Assets" / "Models" / "ExternalDependencyHero.bin", std::string(64, '\1'));

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);

    std::filesystem::remove_all(root);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(EditorAssetDatabaseTests, StartupIndexCannotHideStaleCookOrReflectionRevisions)
{
    using namespace NLS::Editor;
    const auto root = MakeEditorAssetTestRoot();
    const std::string path = "Assets/Models/Revision.gltf";
    WriteText(root / path, R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"name":"Revision"}]})");
    PrepareStandardPbrFreshnessOnlyDependency(root);
    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;
    const auto first = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(first.succeeded) << JoinDiagnosticSummaries(first.diagnostics);
    const auto roots = MakeProjectEditorAssetRoots(root);
    for (const auto* key : {"nullus-cook", "nullus-reflection-json"})
    {
        ASSERT_TRUE(AssetDatabase::Refresh(roots));
        auto manifest = AssetDatabase::GetArtifactManifestForAssetPath(path, roots);
        ASSERT_TRUE(manifest);
        const auto matches = [&](const auto& dependency)
        {
            return dependency.kind == NLS::Core::AssetDependencyKind::PostprocessorVersion && dependency.value == key;
        };
        const auto entry = std::find_if(manifest->dependencies.begin(), manifest->dependencies.end(), matches);
        ASSERT_NE(entry, manifest->dependencies.end()) << key;
        entry->hashOrVersion = "obsolete";
        SaveArtifactManifestForTest(root, *manifest, path);
        EXPECT_FALSE(RewriteStartupAssetPreimportIndexForTesting(root)) << key;

        const auto repaired = RunBlockingStartupAssetPreimport(options);
        ASSERT_TRUE(repaired.succeeded) << JoinDiagnosticSummaries(repaired.diagnostics);
        EXPECT_FALSE(repaired.usedCache);
        EXPECT_EQ(repaired.plannedAssetCount, 1u);
        EXPECT_EQ(repaired.importedAssetCount, 1u);
        EXPECT_TRUE(AssetDatabase::IsArtifactManifestCurrentForAssetPath(path, false, roots));
        EXPECT_TRUE(RunBlockingStartupAssetPreimport(options).usedCache);
    }
    std::filesystem::remove_all(root);
}
#endif

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportInvalidatesCacheWhenManifestImporterVersionChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto assetPath = std::string("Assets/Models/ManifestVersionStartupHero.gltf");
    WriteText(
        root / assetPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ManifestVersionStartupHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);
    ASSERT_EQ(firstResult.plannedAssetCount, 1u);
    ASSERT_EQ(firstResult.importedAssetCount, 1u);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(assetPath, databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    auto staleManifest = *manifest;
    ++staleManifest.importerVersion;
    for (auto& dependency : staleManifest.dependencies)
    {
        if (dependency.kind == NLS::Core::AssetDependencyKind::ImporterVersion &&
            dependency.value == staleManifest.importerId)
        {
            dependency.hashOrVersion = std::to_string(staleManifest.importerVersion);
        }
    }
    SaveArtifactManifestForTest(root, staleManifest, assetPath);

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportInvalidatesCacheWhenSameSizeAssetContentChanges)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "ContentHashStartupHero.gltf";
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ContentHashStartupHeroA" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;

    const auto firstResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(firstResult.succeeded) << JoinDiagnosticSummaries(firstResult.diagnostics);
    ASSERT_FALSE(firstResult.usedCache);

    std::error_code error;
    const auto originalWriteTime = std::filesystem::last_write_time(modelPath, error);
    ASSERT_FALSE(error);
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ContentHashStartupHeroB" }]
        })");
    std::filesystem::last_write_time(modelPath, originalWriteTime, error);
    ASSERT_FALSE(error);

    const auto secondResult = RunBlockingStartupAssetPreimport(options);

    ASSERT_TRUE(secondResult.succeeded) << JoinDiagnosticSummaries(secondResult.diagnostics);
    EXPECT_FALSE(secondResult.usedCache);
    EXPECT_EQ(secondResult.plannedAssetCount, 1u);
    EXPECT_EQ(secondResult.importedAssetCount, 1u);

    std::filesystem::remove_all(root);
}

NLS_LONG_RUNNING_TEST(EditorAssetDatabaseIntegrationPerformanceTests, BlockingStartupPreimportReimportsLegacyModelMaterialsToTextureArtifacts)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto modelPath = root / "Assets" / "Models" / "LegacyTextureHero.gltf";
    WriteText(root / "Assets" / "Models" / "Hero.bin", "mesh-binary");
    WriteBinary(root / "Assets" / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteText(
        modelPath,
        R"({
            "asset": { "version": "2.0" },
            "buffers": [
                { "uri": "Hero.bin", "byteLength": 11 }
            ],
            "images": [
                { "uri": "../Textures/HeroBaseColor.png", "mimeType": "image/png" }
            ],
            "materials": [
                {
                    "name": "HeroMaterial",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "textures": [
                { "source": 0 }
            ],
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "LegacyTextureHeroRoot", "mesh": 0 }],
            "meshes": [{ "primitives": [{ "attributes": {}, "material": 0 }] }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/LegacyTextureHero.gltf", databaseRoots));
    }

    const auto metaPath = modelPath.string() + ".meta";
    auto metaText = ReadText(metaPath);
    auto version = metaText.find("IMPORTER_VERSION=");
    ASSERT_NE(version, std::string::npos);
    auto valueBegin = version + std::string("IMPORTER_VERSION=").size();
    auto valueEnd = metaText.find('\n', valueBegin);
    metaText.replace(valueBegin, valueEnd - valueBegin, "2");
    WriteText(metaPath, metaText);

    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/LegacyTextureHero.gltf", databaseRoots);
        ASSERT_TRUE(manifest.has_value());
        const auto material = std::find_if(manifest->subAssets.begin(), manifest->subAssets.end(), [](const auto& item)
                                           { return item.artifactType == NLS::Core::ArtifactType::Material; });
        ASSERT_NE(material, manifest->subAssets.end());
        const auto materialPath = AssetDatabase::ResolveArtifactPathAtPath(
            "Assets/Models/LegacyTextureHero.gltf", material->subAssetKey, databaseRoots);
        ASSERT_TRUE(std::filesystem::is_regular_file(materialPath));
        WriteNativeMaterialSource(
            materialPath,
            material->subAssetKey.substr(std::string("material:").size()),
            "shaderLabMaterialVersion=1\n"
            "shader=?\n"
            "property _BaseMap Texture2D Models/../Textures/HeroBaseColor.png\n");
    }

    const auto mounts = MakeProjectEditorAssetRoots(root);
    const auto originalTexture = AssetDatabase::ResolveArtifactPathAtPath("Assets/Textures/HeroBaseColor.png", "texture:main", mounts);
    ASSERT_TRUE(std::filesystem::is_regular_file(originalTexture));
    const auto textureTime = std::filesystem::last_write_time(originalTexture);
    const auto result = RunBlockingStartupAssetPreimport({root});
    ASSERT_TRUE(result.succeeded);
    EXPECT_EQ(result.plannedAssetCount, 1u);
    EXPECT_EQ(result.importedAssetCount, 1u);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/LegacyTextureHero.gltf", false, databaseRoots));

    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/LegacyTextureHero.gltf", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    const auto material = std::find_if(manifest->subAssets.begin(), manifest->subAssets.end(), [](const auto& item)
                                       { return item.artifactType == NLS::Core::ArtifactType::Material; });
    ASSERT_NE(material, manifest->subAssets.end());
    const auto materialPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
        "Assets/Models/LegacyTextureHero.gltf",
        material->subAssetKey,
        databaseRoots);
    ASSERT_FALSE(materialPath.empty());
    const auto materialPayload = ReadArtifactPayloadText(
        materialPath,
        NLS::Core::ArtifactType::Material,
        1u);
    EXPECT_NE(materialPayload.find("Library/Artifacts/"), std::string::npos);
    EXPECT_EQ(materialPayload.find("Textures/HeroBaseColor"), std::string::npos);
    EXPECT_EQ(materialPayload.find("Textures/HeroBaseColor.png"), std::string::npos);

    const auto texturePath = AssetDatabase::ResolveArtifactPathAtPath(
        "Assets/Textures/HeroBaseColor.png", "texture:main", databaseRoots);
    ASSERT_EQ(texturePath, originalTexture);
    EXPECT_EQ(std::filesystem::last_write_time(texturePath), textureTime);
    const auto texturePayload = ReadBinary(texturePath);
    EXPECT_TRUE(NLS::Render::IsNativeTextureArtifact(texturePayload));
    const auto nativeTexture = NLS::Render::DeserializeTextureArtifact(texturePayload);
    ASSERT_TRUE(nativeTexture.has_value());
#if defined(_WIN32) && NLS_HAS_DIRECTXTEX
    EXPECT_EQ(nativeTexture->format, NLS::Render::TextureFormat::BC1);
#else
    EXPECT_EQ(nativeTexture->format, NLS::Render::TextureFormat::RGBA8);
#endif

    std::filesystem::remove_all(root);
}

NLS_LONG_RUNNING_TEST(EditorAssetDatabaseIntegrationPerformanceTests, StartupPreimportIndexRebuildWithManyArtifacts)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    using namespace NLS::Editor;

    constexpr size_t kMaterialCount = 64u;
    const auto root = MakeEditorAssetTestRoot();
    std::ostringstream source;
    source << R"({
        "asset": { "version": "2.0" },
        "scene": 0,
        "scenes": [{ "nodes": [0] }],
        "nodes": [{ "name": "IndexBenchmarkRoot", "mesh": 0 }],
        "materials": [)";
    for (size_t materialIndex = 0u; materialIndex < kMaterialCount; ++materialIndex)
    {
        if (materialIndex != 0u)
            source << ',';
        source << R"({ "name": "IndexBenchmarkMaterial)" << materialIndex << R"(" })";
    }
    source << R"(],
        "meshes": [{ "primitives": [)";
    for (size_t materialIndex = 0u; materialIndex < kMaterialCount; ++materialIndex)
    {
        if (materialIndex != 0u)
            source << ',';
        source << R"({ "attributes": {}, "material": )" << materialIndex << '}';
    }
    source << R"(] }]
    })";
    WriteText(root / "Assets" / "Models" / "IndexBenchmark.gltf", source.str());
    PrepareStandardPbrFreshnessOnlyDependency(root);

    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;
    const auto initialResult = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(initialResult.succeeded) << JoinDiagnosticSummaries(initialResult.diagnostics);
    ASSERT_FALSE(initialResult.usedCache);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/IndexBenchmark.gltf", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    ASSERT_GE(manifest->subAssets.size(), kMaterialCount + 1u);

    constexpr size_t kIndexRebuildMeasurementCount = 5u;
    uint64_t rebuildMilliseconds = 0u;
    size_t redundantFastMetadataQueries = 0u;
    for (size_t measurementIndex = 0u; measurementIndex < kIndexRebuildMeasurementCount; ++measurementIndex)
    {
        ResetStartupAssetPreimportFastFileMetadataQueryCountForTesting();
        const auto rebuildBegin = std::chrono::steady_clock::now();
        ASSERT_TRUE(RewriteStartupAssetPreimportIndexForTesting(root));
        rebuildMilliseconds += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - rebuildBegin).count());
        redundantFastMetadataQueries += GetStartupAssetPreimportFastFileMetadataQueryCountForTesting();
    }
    std::cout << "[StartupAssetPreimportBenchmark] indexRebuildTotalMs=" << rebuildMilliseconds
        << " measurementCount=" << kIndexRebuildMeasurementCount
        << " artifactCount=" << manifest->subAssets.size()
        << " redundantFastMetadataQueries=" << redundantFastMetadataQueries
        << '\n';

    std::filesystem::remove_all(root);
#else
    GTEST_SKIP() << "NLS_ENABLE_TEST_HOOKS is required to measure startup index metadata queries.";
#endif
}

TEST(EditorAssetDatabaseTests, DatabaseArtifactPathAcceptsOnlyExtensionlessContentBlobNameInsideOwnerArtifactRoot)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "ExtensionlessArtifactHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "ExtensionlessArtifactHeroRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/ExtensionlessArtifactHero.gltf", databaseRoots));

        const auto artifactRoot = NLS::Editor::AssetDatabase::GetArtifactRootForAssetPathForTesting(
            "Assets/Models/ExtensionlessArtifactHero.gltf", databaseRoots);
        ASSERT_FALSE(artifactRoot.empty());
        const auto artifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(
            "Assets/Models/ExtensionlessArtifactHero.gltf",
            "prefab:ExtensionlessArtifactHero",
            databaseRoots);
        ASSERT_FALSE(artifactPath.empty());
        ASSERT_EQ(artifactPath.parent_path().parent_path(), artifactRoot);
        ASSERT_EQ(artifactPath.parent_path().filename().generic_string(), artifactPath.filename().generic_string().substr(0u, 2u));
        ASSERT_FALSE(artifactPath.filename().has_extension());
        ASSERT_TRUE(std::filesystem::is_regular_file(artifactPath));

        const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/ExtensionlessArtifactHero.gltf", databaseRoots);
        ASSERT_TRUE(manifest.has_value());
        const auto* prefab = manifest->FindSubAsset("prefab:ExtensionlessArtifactHero");
        ASSERT_NE(prefab, nullptr);
        EXPECT_EQ(prefab->artifactPath.find("Library/Artifacts/"), 0u);
        EXPECT_FALSE(std::filesystem::path(prefab->artifactPath).filename().has_extension());
    }

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupPreimportDoesNotPrewarmRuntimeMeshOrMaterialResources)
{
    using namespace NLS::Editor;

    EnsureEditorAssetDatabaseTestDriver();

    const auto root = MakeEditorAssetTestRoot();
    WriteText(
        root / "Assets" / "Models" / "WarmHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [
                { "nodes": [0] }
            ],
            "buffers": [
                {
                    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIA",
                    "byteLength": 42
                }
            ],
            "bufferViews": [
                { "buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962 },
                { "buffer": 0, "byteOffset": 36, "byteLength": 6, "target": 34963 }
            ],
            "accessors": [
                { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
            ],
            "materials": [
                { "name": "Stone" }
            ],
            "meshes": [
                {
                    "name": "Body",
                    "primitives": [
                        {
                            "attributes": { "POSITION": 0 },
                            "indices": 1,
                            "material": 0
                        }
                    ]
                }
            ],
            "nodes": [
                { "name": "WarmHeroRoot", "mesh": 0 }
            ]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto projectAssetsRoot = (root / "Assets").string() + "/";
    NLS::Core::MeshManager::ProvideAssetPaths(
        projectAssetsRoot,
        "App/Assets/Engine/");
    NLS::Core::MaterialManager::ProvideAssetPaths(
        projectAssetsRoot,
        "App/Assets/Engine/");
    const ScopedShaderManagerAssetPaths shaderAssetPaths(
        projectAssetsRoot,
        "App/Assets/Engine/");
    NLS::Core::TextureManager::ProvideAssetPaths(
        projectAssetsRoot,
        "App/Assets/Engine/");
    NLS::Core::MeshManager meshManager;
    NLS::Core::MaterialManager materialManager;
    NLS::Core::ShaderManager shaderManager;
    NLS::Core::TextureManager textureManager;
    ScopedServiceOverride<NLS::Core::MeshManager> meshManagerScope(meshManager);
    ScopedServiceOverride<NLS::Core::MaterialManager> materialManagerScope(materialManager);
    ScopedServiceOverride<NLS::Core::ShaderManager> shaderManagerScope(shaderManager);
    ScopedServiceOverride<NLS::Core::TextureManager> textureManagerScope(textureManager);

    NLS::Core::ClearArtifactLoadTelemetry();
    const auto result = RunBlockingStartupAssetPreimport({root});
    const auto startupRecords = NLS::Core::SnapshotArtifactLoadTelemetry();

    EXPECT_TRUE(result.succeeded);
    EXPECT_EQ(result.plannedAssetCount, 1u);
    EXPECT_EQ(result.importedAssetCount, 1u);
    EXPECT_EQ(result.preparedPrefabCachePreflightAttemptCount, 0u)
        << "When Library/PreparedPrefabCache does not exist, startup preflight has no L2 entries to load "
           "and should not enumerate model prefabs just to discover cold misses.";
    EXPECT_EQ(result.preparedPrefabCachePreflightCount, 0u);
    EXPECT_EQ(result.prewarmedMaterialArtifactCount, 0u);
    EXPECT_EQ(
        CountArtifactTelemetryStage(
            startupRecords,
            NLS::Core::ArtifactLoadTelemetryStage::DependencyScan),
        0u);
    EXPECT_TRUE(meshManager.GetResources().empty());
    EXPECT_TRUE(materialManager.GetResources().empty());

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/WarmHero.gltf", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    const auto* prefab = manifest->FindPrimaryArtifact();
    ASSERT_NE(prefab, nullptr);
    ASSERT_EQ(prefab->artifactType, NLS::Core::ArtifactType::Prefab);
    ASSERT_FALSE(prefab->artifactPath.empty());

    const auto mesh = std::find_if(
        manifest->subAssets.begin(),
        manifest->subAssets.end(),
        [](const NLS::Core::ImportedArtifact& artifact)
        {
            return artifact.artifactType == NLS::Core::ArtifactType::Mesh;
        });
    ASSERT_NE(mesh, manifest->subAssets.end());
    EXPECT_FALSE(meshManager.IsResourceRegistered(std::filesystem::path(mesh->artifactPath)
        .lexically_relative(root)
        .generic_string()));

    const auto material = std::find_if(
        manifest->subAssets.begin(),
        manifest->subAssets.end(),
        [](const NLS::Core::ImportedArtifact& artifact)
        {
            return artifact.artifactType == NLS::Core::ArtifactType::Material;
        });
    ASSERT_NE(material, manifest->subAssets.end());
    EXPECT_FALSE(materialManager.IsResourceRegistered(std::filesystem::path(material->artifactPath)
        .lexically_relative(root)
        .generic_string()));

    EXPECT_FALSE(std::filesystem::exists(root / "Library" / "PreparedPrefabCache"))
        << "Startup preflight must be cache-only; cold prepared cache generation belongs to the "
           "normal scene/drag loading path so editor startup cannot block on .prefab graph parsing.";

    meshManager.UnloadResources();
    materialManager.UnloadResources();
    shaderManager.UnloadResources();
    textureManager.UnloadResources();
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, BlockingStartupParallelModelImportPublishesResidentThumbnailSnapshots)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto writeRenderableModel = [&root](const std::string& name)
    {
        WriteText(
            root / "Assets" / "Models" / (name + ".gltf"),
            R"({
                "asset": { "version": "2.0" },
                "scene": 0,
                "scenes": [{ "nodes": [0] }],
                "buffers": [{
                    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIA",
                    "byteLength": 42
                }],
                "bufferViews": [
                    { "buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962 },
                    { "buffer": 0, "byteOffset": 36, "byteLength": 6, "target": 34963 }
                ],
                "accessors": [
                    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
                    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
                ],
                "materials": [{ "name": "PreviewMaterial" }],
                "meshes": [{
                    "name": "PreviewMesh",
                    "primitives": [{
                        "attributes": { "POSITION": 0 },
                        "indices": 1,
                        "material": 0
                    }]
                }],
                "nodes": [{ "name": "PreviewRoot", "mesh": 0 }]
            })");
    };
    writeRenderableModel("ParallelPreviewHeroA");
    writeRenderableModel("ParallelPreviewHeroB");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto residentPreviewRegistry = ResidentPrefabPreviewRegistry::Create();
    StartupAssetPreimportOptions options;
    options.projectRoot = root;
    options.maxPreparedPrefabCachePreflightCount = 0u;
    options.residentPrefabPreviewRegistry = residentPreviewRegistry;

    const auto result = RunBlockingStartupAssetPreimport(options);
    ASSERT_TRUE(result.succeeded) << JoinDiagnosticSummaries(result.diagnostics);
    ASSERT_FALSE(result.usedCache);
    ASSERT_EQ(result.plannedAssetCount, 2u);
    ASSERT_EQ(result.importedAssetCount, 2u);
    EXPECT_EQ(residentPreviewRegistry->GetStats().entryCount, 2u);
    EXPECT_GT(residentPreviewRegistry->GetThumbnailWakeRevision(), 0u);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto firstAssetPath = std::string("Assets/Models/ParallelPreviewHeroA.gltf");
    const auto firstAssetId = NLS::Core::AssetId(
        NLS::Guid::Parse(NLS::Editor::AssetDatabase::AssetPathToGUID(firstAssetPath, databaseRoots)));
    const auto secondAssetId = NLS::Core::AssetId(
        NLS::Guid::Parse(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/ParallelPreviewHeroB.gltf", databaseRoots)));
    ASSERT_TRUE(firstAssetId.IsValid());
    ASSERT_TRUE(secondAssetId.IsValid());
    EXPECT_TRUE(residentPreviewRegistry->HasSnapshotForRuntimeCacheIdentity(
        BuildResidentPrefabRuntimeCacheIdentity(
            firstAssetId.ToString(),
            "prefab:ParallelPreviewHeroA")));
    EXPECT_TRUE(residentPreviewRegistry->HasSnapshotForRuntimeCacheIdentity(
        BuildResidentPrefabRuntimeCacheIdentity(
            secondAssetId.ToString(),
            "prefab:ParallelPreviewHeroB")));

    AssetBrowserItem thumbnailItem;
    thumbnailItem.kind = AssetBrowserItemKind::SourceAsset;
    thumbnailItem.type = AssetBrowserItemType::Model;
    thumbnailItem.assetId = firstAssetId;
    thumbnailItem.projectRelativePath = firstAssetPath;
    thumbnailItem.sourceAssetPath = firstAssetPath;
    thumbnailItem.subAssetKey = "model:ParallelPreviewHeroA";
    AssetThumbnailRequestBuildContext thumbnailContext;
    thumbnailContext.assetDatabaseSnapshot = NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots);
    thumbnailContext.residentPrefabPreviewRegistry = residentPreviewRegistry;
    const auto thumbnailRequest = BuildAssetThumbnailRequestForItem(
        root,
        thumbnailItem,
        96u,
        thumbnailContext);
    ASSERT_TRUE(thumbnailRequest.has_value());
    ASSERT_TRUE(thumbnailRequest->residentPrefabPreviewSource.has_value());
    EXPECT_TRUE(thumbnailRequest->residentPrefabPreviewSource->allowArtifactResourceLoading);

    const auto& residentSource = *thumbnailRequest->residentPrefabPreviewSource;
    auto residentLease = residentPreviewRegistry->Acquire(
        residentSource.runtimeCacheIdentity,
        residentSource.freshnessFingerprint,
        true,
        false);
    ASSERT_TRUE(residentLease.has_value());
    ASSERT_NE(residentLease->Snapshot(), nullptr);
    ASSERT_EQ(residentLease->Snapshot()->drawItems.size(), 1u);
    for (const auto& drawItem : residentLease->Snapshot()->drawItems)
    {
        EXPECT_EQ(drawItem.meshAssetId, firstAssetId);
        EXPECT_TRUE(std::filesystem::is_regular_file(root / drawItem.meshPath))
            << "The startup-import snapshot must resolve its mesh to the committed content-addressed artifact.";
        ASSERT_EQ(drawItem.materialPaths.size(), drawItem.materialAssetIds.size());
        for (size_t materialIndex = 0u; materialIndex < drawItem.materialPaths.size(); ++materialIndex)
        {
            EXPECT_EQ(drawItem.materialAssetIds[materialIndex], firstAssetId);
            EXPECT_TRUE(std::filesystem::is_regular_file(root / drawItem.materialPaths[materialIndex]))
                << "The startup-import snapshot must resolve its material to the committed content-addressed artifact.";
        }
    }

    ResetAssetDatabasePrefabArtifactLoadCountForTesting();
    EXPECT_TRUE(ThumbnailPrefabPreparationUsesResidentSnapshotForTesting(*thumbnailRequest));
    EXPECT_EQ(GetAssetDatabasePrefabArtifactLoadCountForTesting(), 0u)
        << "Startup-import thumbnail preparation must reuse the imported snapshot without reopening the Prefab graph.";

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, LegacyProjectRootFacadeDoesNotImportLibraryArtifactsAsSourceAssets)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(root / "Library" / "Artifacts" / "cached" / "670d35a0d13abf40dfcf953b26cff38db2ba16c57287f484aa491e4fcb490772", "cached-prefab");
    WriteText(root / "Library" / "Artifacts" / "cached" / "36eee85124b95361c55a48634e6956a87607d0b6a69bfd04ffcd04f145ffa8d7", "cached-mesh");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    EXPECT_FALSE(std::filesystem::exists(
        root / "Library" / "Artifacts" / "cached" /
            "670d35a0d13abf40dfcf953b26cff38db2ba16c57287f484aa491e4fcb490772.meta"));
    EXPECT_FALSE(std::filesystem::exists(
        root / "Library" / "Artifacts" / "cached" / "36eee85124b95361c55a48634e6956a87607d0b6a69bfd04ffcd04f145ffa8d7.meta"));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::FindAssets("name:prefab", {}, databaseRoots).empty());
    EXPECT_TRUE(NLS::Editor::AssetDatabase::FindAssets("name:mesh", {}, databaseRoots).empty());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, LegacyProjectRootFacadeOnlyGeneratesMetaBelowAssets)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(root / "TestProject.nullus", "name=TestProject\n");
    WriteText(root / "help.txt", "project notes");
    WriteText(root / "Assets" / "Models" / "Hero.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    EXPECT_FALSE(std::filesystem::exists(root / "TestProject.nullus.meta"));
    EXPECT_FALSE(std::filesystem::exists(root / "help.txt.meta"));
    EXPECT_TRUE(std::filesystem::exists(root / "Assets" / "Models" / "Hero.gltf.meta"));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("TestProject.nullus", databaseRoots).empty());
    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("help.txt", databaseRoots).empty());
    EXPECT_FALSE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots).empty());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, ProjectRootWithAssetsChildDoesNotScanSiblingFoldersAsAssets)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    WriteText(root / "Assets" / "Models" / "Hero.gltf", R"({"asset":{"version":"2.0"}})");
    WriteText(root / "Packages" / "Starter" / "Tree.obj", "o Tree");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    EXPECT_TRUE(std::filesystem::exists(root / "Assets" / "Models" / "Hero.gltf.meta"));
    EXPECT_FALSE(std::filesystem::exists(root / "Packages" / "Starter" / "Tree.obj.meta"));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots).empty());
    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("Packages/Starter/Tree.obj", databaseRoots).empty());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, ReadOnlySnapshotSharesLargeObjectReferenceSnapshots)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const auto sourcePath = root / "Assets" / "Models" / "Heavy.gltf";
    WriteText(
        sourcePath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "HeavyRoot" }]
        })");
    PrepareStandardPbrFreshnessOnlyDependency(root);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Heavy.gltf", databaseRoots));

    const auto assetId = AssetId(NLS::Guid::Parse(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Heavy.gltf", databaseRoots)));
    ASSERT_TRUE(assetId.IsValid());

    auto sourceManifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/Heavy.gltf", databaseRoots);
    ASSERT_TRUE(sourceManifest.has_value());
    ASSERT_EQ(sourceManifest->sourceAssetId, assetId);

    constexpr size_t kLargeSnapshotSubAssetCount = 256u;
    const auto existingCount = sourceManifest->subAssets.size();
    sourceManifest->subAssets.reserve(kLargeSnapshotSubAssetCount);
    for (size_t index = existingCount; index < kLargeSnapshotSubAssetCount; ++index)
    {
        const auto subAssetKey = "mesh:Part" + std::to_string(index);
        const auto artifactPath = MakeEditorContentAddressedArtifactPath(
            "Heavy.mesh:" + assetId.ToString() + ":" + std::to_string(index));
        sourceManifest->subAssets.push_back(MakeEditorAssetDatabaseArtifact(
            assetId,
            subAssetKey,
            ArtifactType::Mesh,
            artifactPath));
        WriteText(root / artifactPath, subAssetKey);
    }
    NLS::Editor::AssetDatabase::AddArtifactManifest(std::move(*sourceManifest), databaseRoots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestKnownCurrentForAssetPath("Assets/Models/Heavy.gltf", databaseRoots));

    const auto sourcePublication = NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots);
    ASSERT_TRUE(sourcePublication && sourcePublication->snapshotIndex);
    const auto snapshot = NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots);
    ASSERT_TRUE(snapshot);
    EXPECT_EQ(snapshot->snapshotIndex.get(), sourcePublication->snapshotIndex.get());
    EXPECT_EQ(snapshot->importedAssets.get(), sourcePublication->importedAssets.get());
    const auto* borrowed = AssetDatabase::FindPublishedManifest(*snapshot, "Assets/Models/Heavy.gltf", {});
    ASSERT_NE(borrowed, nullptr);
    const auto record = snapshot->importedAssets->find(borrowed->sourceAssetId);
    ASSERT_NE(record, snapshot->importedAssets->end());
    EXPECT_EQ(borrowed, &record->second.manifest);
    const auto snapshotManifest = AssetDatabase::GetPublishedManifest(*snapshot, "Assets/Models/Heavy.gltf", {});
    ASSERT_TRUE(snapshotManifest.has_value());
    EXPECT_FALSE(snapshot->snapshotIndex->assets.empty());

    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, RetainedSourceAliasesStayBoundToThePublishedCatalogAfterRename)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    const std::string original = "Assets/UI/Original.nxml";
    const std::string renamed = "Assets/UI/Renamed.nxml";
    WriteText(root / original, "<UXML />");
    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto guid = NLS::Editor::AssetDatabase::AssetPathToGUID(original, databaseRoots);
    ASSERT_FALSE(guid.empty());
    const auto first = NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots);
    ASSERT_TRUE(first && first->sources && first->sourceAliases);
    ASSERT_TRUE(first->sourceAliases->contains(original));
    const auto* source = first->sources->FindByPath(first->sourceAliases->at(original));
    ASSERT_NE(source, nullptr);
    EXPECT_EQ(source->id.ToString(), guid);

    ASSERT_TRUE(NLS::Editor::AssetDatabase::MoveAsset(original, renamed, databaseRoots));
    const auto second = NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots);
    ASSERT_TRUE(second && second->sources && second->sourceAliases);
    EXPECT_EQ(NLS::Editor::AssetDatabase::GUIDToAssetPath(guid, databaseRoots), renamed);
    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID(original, databaseRoots).empty());
    EXPECT_FALSE(second->sourceAliases->contains(original));
    EXPECT_TRUE(second->sourceAliases->contains(renamed));
    EXPECT_FALSE(first->sourceAliases->contains(renamed));
    EXPECT_EQ(first->sources->FindById(source->id), source);
    EXPECT_EQ(source->absolutePath, root / original);
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, UnchangedRefreshRetainsPublicationAndStaleInputInvalidatesOnlyTheNewView)
{
    using namespace NLS::Editor;
    const auto root = MakeEditorAssetTestRoot();
    const auto roots = MakeProjectEditorAssetRoots(root);
    const std::string path = "Assets/Text/Stable.nxml";
    WriteText(root / path, R"(<VisualElement name="Stable" />)");
    ASSERT_TRUE(AssetDatabase::Refresh(roots));
    ASSERT_TRUE(AssetDatabase::ImportAsset(path, roots));
    ASSERT_TRUE(AssetDatabase::Refresh(roots));
    const auto first = AssetDatabase::GetPublishedState(roots);
    ASSERT_TRUE(first && first->importedAssets && first->snapshotIndex);
    const auto guid = AssetDatabase::AssetPathToGUID(*first, path);
    ASSERT_FALSE(guid.empty());
    const auto id = NLS::Core::AssetId(NLS::Guid::Parse(guid));
    ASSERT_TRUE(first->importedAssets->contains(id));
    EXPECT_TRUE(AssetDatabase::IsArtifactManifestKnownCurrentForAssetPath(*first, path));

    ASSERT_TRUE(AssetDatabase::Refresh(roots));
    const auto same = AssetDatabase::GetPublishedState(roots);
    EXPECT_EQ(first, same);
    EXPECT_EQ(first->snapshotIndex, same->snapshotIndex);
    EXPECT_EQ(first->importedAssets, same->importedAssets);

    WriteText(root / path, R"(<VisualElement name="Changed" />)");
    ASSERT_TRUE(AssetDatabase::Refresh(roots));
    const auto changed = AssetDatabase::GetPublishedState(roots);
    ASSERT_TRUE(changed);
    EXPECT_NE(first, changed);
    EXPECT_TRUE(AssetDatabase::IsArtifactManifestKnownCurrentForAssetPath(*first, path));
    EXPECT_FALSE(AssetDatabase::IsArtifactManifestKnownCurrentForAssetPath(*changed, path));
    EXPECT_EQ(AssetDatabase::AssetPathToGUID(*changed, path), guid);
    ASSERT_TRUE(AssetDatabase::ImportAsset(path, roots));
    const auto repaired = AssetDatabase::GetPublishedState(roots);
    EXPECT_TRUE(AssetDatabase::IsArtifactManifestKnownCurrentForAssetPath(*repaired, path));
    EXPECT_FALSE(AssetDatabase::IsArtifactManifestKnownCurrentForAssetPath(*changed, path));
    std::filesystem::remove_all(root);
}

TEST(EditorAssetDatabaseTests, EmptyProjectPublishesValidSharedState)
{
    using namespace NLS::Editor;

    const auto root = MakeEditorAssetTestRoot();
    std::filesystem::create_directories(root / "Assets");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    const auto state = NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots);
    ASSERT_NE(state, nullptr);
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots), state);
    ASSERT_NE(state->importedAssets, nullptr);
    ASSERT_NE(state->snapshotIndex, nullptr);
    EXPECT_EQ(state->snapshotIndex->status, EditorAssetSnapshotStatus::Valid);
    EXPECT_TRUE(state->snapshotIndex->diagnostic.Empty());
    EXPECT_TRUE(state->snapshotIndex->assets.empty());
    EXPECT_TRUE(state->snapshotIndex->assetIndexByCanonicalSourcePath.empty());

    const auto snapshot = NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots);
    EXPECT_EQ(snapshot, state);

    WriteText(root / "Assets" / "Models" / "PublishedState.gltf", R"({"asset":{"version":"2.0"}})");
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto sourceAssetId = NLS::Core::AssetId(NLS::Guid::Parse(
        NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/PublishedState.gltf", databaseRoots)));
    ASSERT_TRUE(sourceAssetId.IsValid());

    NLS::Core::ArtifactManifest manifest;
    manifest.sourceAssetId = sourceAssetId;
    NLS::Editor::AssetDatabase::AddArtifactManifest(manifest, databaseRoots);
    const auto changedState = NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots);
    ASSERT_NE(changedState, nullptr);
    EXPECT_NE(changedState, state);
    EXPECT_TRUE(state->importedAssets->empty());
    EXPECT_EQ(changedState->importedAssets->count(manifest.sourceAssetId), 1u);
    EXPECT_EQ(snapshot, state);
    EXPECT_TRUE(snapshot->sources->records.empty());

    std::filesystem::remove_all(root);
}
