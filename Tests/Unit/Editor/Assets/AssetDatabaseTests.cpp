#include <gtest/gtest.h>

#include <sstream>


#ifndef NLS_HAS_ASSIMP_FBX_IMPORTER
    #define NLS_HAS_ASSIMP_FBX_IMPORTER 0
#endif

#ifndef NLS_HAS_AUTODESK_FBX_SDK
#define NLS_HAS_AUTODESK_FBX_SDK 0
#endif

#ifndef NLS_HAS_DIRECTXTEX
#define NLS_HAS_DIRECTXTEX 0
#endif

#ifndef NLS_ASSIMP_TEST_MODELS
#define NLS_ASSIMP_TEST_MODELS ""
#endif

#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactGarbageCollector.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/AssetPipelineVersions.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetBrowserPresentation.h"
#include "Assets/AssetDragDropWorkflow.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/EditorAssetDatabase.h"
#include "Assets/EditorThumbnailPreviewRenderer.h"
#include "Assets/ModelTextureReferenceResolver.h"
#include "Assets/PrefabEditorWorkflow.h"
#include "Assets/ResidentPrefabPreviewRegistry.h"
#include "Assets/AssetThumbnailService.h"
#include "Jobs/JobSystem.h"
#include "Core/ServiceLocator.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "GameObject.h"
#include "Guid.h"
#include "Assets/SerializedFile.h"
#include "Profiling/PerformanceStageStats.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Assets/MaterialAsset.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/Resources/Loaders/TextureLoader.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Resources/Texture2D.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/Settings/EGraphicsBackend.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"
#include "Inspector/ModelImporterSupport.h"
#include "SceneSystem/Scene.h"
#include "Serialize/ObjectRef.h"
#include "Tests/Support/CompiledShaderTestFixture.h"
#include "Tests/Support/ModelTestFixtures.h"

#include <Json/json.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace
{
using NLS::Tests::HasExecutableShaderCompilerForTests;

std::filesystem::path MakeAssetDatabaseRoot()
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_asset_database_facade_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root / "Assets");
    return root;
}

void WriteTextFile(const std::filesystem::path& path, const std::string& contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << (path.extension() == ".gltf"
        ? NLS::Tests::NormalizeModelGltfFixture(contents)
        : contents);
}

void WriteMinimalStandardPbr(const std::filesystem::path& root)
{
    WriteTextFile(root / NLS::Tests::kTestStandardPbrPath, NLS::Tests::kMinimalStandardPbrSource);
}

void WriteBinaryFile(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(
        reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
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

std::string ReadTextFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return std::string(
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>());
}

std::vector<uint8_t> ReadBinaryFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>()
    };
}

std::string StableArtifactBlobFileName(
    const NLS::Core::AssetId owner,
    const std::string& subAssetKey)
{
    return NLS::Core::BuildArtifactStorageFileName(owner.ToString() + ":" + subAssetKey);
}

std::string FileStamp(const std::filesystem::path& path)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error)
        return {};

    error.clear();
    const auto writeTime = std::filesystem::last_write_time(path, error);
    if (error)
        return {};

    const auto writeTimeTicks = static_cast<std::intmax_t>(writeTime.time_since_epoch().count());
    return std::to_string(size) + ":" + std::to_string(writeTimeTicks);
}

std::string SourceFileContentHash(const std::filesystem::path& path)
{
    const auto bytes = ReadBinaryFile(path);
    if (bytes.empty() && !std::filesystem::is_regular_file(path))
        return {};
    return NLS::Core::ComputeSerializedFilePayloadHash(bytes);
}

NLS::Core::ImportedArtifact MakeArtifact(
    NLS::Core::AssetId owner,
    std::string subAssetKey,
    NLS::Core::ArtifactType type,
    std::string loaderId,
    std::string artifactPath = {},
    std::string contentHash = {},
    std::string targetPlatform = "editor")
{
    if (artifactPath.empty())
        artifactPath = (std::filesystem::path("Library") /
            "Artifacts" /
            NLS::Core::BuildArtifactStorageRelativePath(StableArtifactBlobFileName(owner, subAssetKey))).generic_string();
    if (contentHash.empty())
        contentHash = "sha256:" + owner.ToString() + ":" + subAssetKey;

    return {
        owner,
        std::move(subAssetKey),
        type,
        std::move(loaderId),
        std::move(targetPlatform),
        std::move(artifactPath),
        std::move(contentHash)
    };
}

void WriteManifestArtifactFiles(
    const std::filesystem::path& root,
    const NLS::Core::ArtifactManifest& manifest)
{
    for (const auto& artifact : manifest.subAssets)
        WriteTextFile(root / artifact.artifactPath, artifact.subAssetKey);
}

std::string ContentStorageArtifactPath(
    const NLS::Core::AssetId owner,
    const std::string& subAssetKey)
{
    return (std::filesystem::path("Library") /
        "Artifacts" /
        NLS::Core::BuildArtifactStorageRelativePath(
            StableArtifactBlobFileName(owner, subAssetKey))).generic_string();
}

std::string TextureArtifactTargetPlatformForTest()
{
#if defined(_WIN32)
    return "win64-dx12";
#else
    return "editor";
#endif
}

void AddCurrentExternalTextureBuildPipelineDependency(NLS::Core::ArtifactManifest& manifest)
{
    manifest.dependencies.push_back({
        NLS::Core::AssetDependencyKind::PostprocessorVersion,
        NLS::Core::kExternalTextureBuildPipelineDependencyName,
        std::to_string(NLS::Core::kExternalTextureBuildPipelineVersion)
    });
}

void WritePersistedArtifactManifest(
    const std::filesystem::path& root,
    const NLS::Core::ArtifactManifest& manifest)
{
    NLS::Core::ImportedAssetDB database;
    const auto databasePath = root / "Library" / "ArtifactDB";
    if (std::filesystem::exists(databasePath))
        (void)database.Load(databasePath);

    database.UpsertManifest(
        manifest,
        manifest.sourcePath.empty() ? (std::filesystem::path("Assets") / manifest.sourceAssetId.ToString()).generic_string() : manifest.sourcePath,
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(databasePath));
}

TEST(AssetDatabaseTests, ArtifactDatabaseRoundTripPreservesSubAssetSourceAssetIds)
{
    using namespace NLS::Core;

    const auto root = MakeAssetDatabaseRoot();
    const auto modelAssetId = AssetId(NLS::Guid::Parse("83000000-0000-4000-8000-000000000001"));
    const auto meshAssetId = AssetId(NLS::Guid::Parse("83000000-0000-4000-8000-000000000002"));
    const auto materialAssetId = AssetId(NLS::Guid::Parse("83000000-0000-4000-8000-000000000003"));

    ArtifactManifest manifest;
    manifest.sourceAssetId = modelAssetId;
    manifest.importerId = "AssimpModelImporter";
    manifest.importerVersion = 12u;
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = "prefab:Hero";
    manifest.dependencies.push_back({
        AssetDependencyKind::SourceFileHash,
        "Assets/Models/Hero.gltf",
        "stamp"
    });
    manifest.subAssets.push_back(MakeArtifact(
        modelAssetId,
        "prefab:Hero",
        ArtifactType::Prefab,
        "PrefabLoader"));
    manifest.subAssets.push_back(MakeArtifact(
        meshAssetId,
        "mesh:/0/primitive/0",
        ArtifactType::Mesh,
        "MeshLoader"));
    manifest.subAssets.push_back(MakeArtifact(
        materialAssetId,
        "material:/0",
        ArtifactType::Material,
        "MaterialLoader"));

    WritePersistedArtifactManifest(root, manifest);

    ImportedAssetDB loaded;
    ASSERT_TRUE(loaded.Load(root / "Library" / "ArtifactDB")) << loaded.GetLastError();
    const auto rebuilt = loaded.BuildManifestForSource(modelAssetId, "editor");
    ASSERT_TRUE(rebuilt.has_value());

    const auto* prefab = rebuilt->FindSubAsset("prefab:Hero");
    const auto* mesh = rebuilt->FindSubAsset("mesh:/0/primitive/0");
    const auto* material = rebuilt->FindSubAsset("material:/0");
    ASSERT_NE(prefab, nullptr);
    ASSERT_NE(mesh, nullptr);
    ASSERT_NE(material, nullptr);
    EXPECT_TRUE(prefab->sourceAssetId == modelAssetId);
    EXPECT_TRUE(mesh->sourceAssetId == meshAssetId);
    EXPECT_TRUE(material->sourceAssetId == materialAssetId);

    std::filesystem::remove_all(root);
}

void AddCurrentSourceDependencies(
    const std::filesystem::path& root,
    NLS::Core::ArtifactManifest& manifest,
    const std::string& assetPath)
{
    manifest.sourcePath = assetPath;
    const auto hasTextureArtifact = std::any_of(
        manifest.subAssets.begin(),
        manifest.subAssets.end(),
        [](const NLS::Core::ImportedArtifact& artifact)
        {
            return artifact.artifactType == NLS::Core::ArtifactType::Texture;
        });
    const auto sourcePath = root / std::filesystem::path(assetPath);
    const auto metaPath = NLS::Core::GetAssetMetaPath(sourcePath);
    const auto meta = NLS::Core::AssetMeta::Load(metaPath);
    manifest.dependencies.push_back({
        NLS::Core::AssetDependencyKind::SourceFileHash,
        assetPath,
        SourceFileContentHash(sourcePath)
    });
    manifest.dependencies.push_back({
        NLS::Core::AssetDependencyKind::PathToGuidMapping,
        assetPath + ".meta",
        meta && meta->assetType == NLS::Core::AssetType::ModelScene
            ? NLS::Core::ComputeModelImportSettingsFingerprint(*meta) : FileStamp(metaPath)
    });
    manifest.dependencies.push_back({
        NLS::Core::AssetDependencyKind::ImporterVersion,
        manifest.importerId,
        std::to_string(manifest.importerVersion)
    });
    manifest.dependencies.push_back({
        NLS::Core::AssetDependencyKind::BuildTarget,
        manifest.targetPlatform,
        manifest.targetPlatform
    });
    if (hasTextureArtifact)
    {
        manifest.dependencies.push_back({
            NLS::Core::AssetDependencyKind::PostprocessorVersion,
            NLS::Core::kExternalTextureBuildPipelineDependencyName,
            std::to_string(NLS::Core::kExternalTextureBuildPipelineVersion)
        });
    }
}

void RegisterCurrentMaterialManifestForMetaFallbackTest(
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& sourcePath,
    const std::string& assetPath)
{
    using namespace NLS::Core;

    // A source the database refused to index -- a meta symlink escaping its root, for one -- has no
    // GUID to parse. The caller's assertion is that the manifest is not current, which holds without
    // a manifest at all, so leave the database untouched instead of throwing on empty text.
    const auto guid = NLS::Editor::AssetDatabase::AssetPathToGUID(assetPath, databaseRoots);
    if (guid.empty())
        return;
    const auto assetId = AssetId(NLS::Guid::Parse(guid));
    ASSERT_TRUE(assetId.IsValid());

    ArtifactManifest manifest;
    manifest.sourceAssetId = assetId;
    manifest.importerId = "material";
    manifest.importerVersion = GetCurrentImporterVersion(AssetType::Material);
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = "material:main";
    manifest.subAssets.push_back(MakeArtifact(
        assetId,
        manifest.primarySubAssetKey,
        ArtifactType::Material,
        "material"));

    const auto metaPath = GetAssetMetaPath(sourcePath);
    const auto metaStamp = FileStamp(metaPath);
    manifest.dependencies = {
        {AssetDependencyKind::SourceFileHash, assetPath, SourceFileContentHash(sourcePath)},
        {
            AssetDependencyKind::PathToGuidMapping,
            assetPath + ".meta",
            metaStamp.empty() ? "guid:" + assetId.ToString() : metaStamp
        },
        {AssetDependencyKind::ImporterVersion, manifest.importerId, std::to_string(manifest.importerVersion)},
        {AssetDependencyKind::BuildTarget, manifest.targetPlatform, manifest.targetPlatform}
    };

    WriteManifestArtifactFiles(projectRoot, manifest);
    NLS::Editor::AssetDatabase::AddArtifactManifest(std::move(manifest), databaseRoots);
}

NLS::Core::AssetId ParseAssetId(const std::string& guid)
{
    return NLS::Core::AssetId(NLS::Guid::Parse(guid));
}

NLS::Render::ShaderArtifactStage MakeFreshnessOnlyShaderStageForFacadeTests(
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

void RegisterStandardPbrFreshnessOnlyDependency(
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    const std::filesystem::path& projectRoot)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    constexpr const char* standardPbrAssetPath =
        "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader";
    const auto roots = MakeProjectEditorAssetRoots(projectRoot);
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

    if (HasExecutableShaderCompilerForTests())
    {
        std::string error;
        const bool installed = NLS::Tests::InstallCompiledShaderTestFixture(projectRoot, databaseRoots, error);
        ASSERT_TRUE(installed || error.empty()) << error;
        if (installed)
            return;
    }

    const auto shaderId = ParseAssetId(
        NLS::Editor::AssetDatabase::AssetPathToGUID(standardPbrAssetPath, databaseRoots));
    ASSERT_TRUE(shaderId.IsValid());

    NLS::Render::ShaderArtifact shaderArtifact;
    shaderArtifact.sourcePath = standardPbrAssetPath;
    shaderArtifact.subAssetKey = "shader:StandardPBR/Forward#0";
    shaderArtifact.stages = {
        MakeFreshnessOnlyShaderStageForFacadeTests(NLS::Render::ShaderTargetPlatform::DXIL),
        MakeFreshnessOnlyShaderStageForFacadeTests(NLS::Render::ShaderTargetPlatform::SPIRV),
        MakeFreshnessOnlyShaderStageForFacadeTests(NLS::Render::ShaderTargetPlatform::GLSL)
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
    const auto metaStamp = FileStamp(shaderMetaPath);
    const auto sourceContentHash = SourceFileContentHash(shaderSourcePath);
    ASSERT_FALSE(sourceContentHash.empty());
    request.dependencies = {
        {AssetDependencyKind::SourceFileHash, standardPbrAssetPath, sourceContentHash},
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

    ArtifactWriter writer(
        projectRoot / "Library" / "ArtifactStaging" / shaderId.ToString(),
        projectRoot / "Library" / "Artifacts");
    const auto writeResult = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(writeResult.committed);
    ASSERT_TRUE(writeResult.diagnostics.empty());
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

template <typename T>
NLS::Engine::ObjectRef<T> MakeObjectRef(const NLS::Engine::ObjectIdentifier& identifier)
{
    return NLS::Engine::ObjectRef<T>(
        NLS::Engine::PersistentManager::Instance().ObjectIdentifierToInstanceID(identifier));
}

const NLS::Engine::RuntimeAssetPack* FindPack(
    const NLS::Engine::RuntimeAssetManifest& manifest,
    const std::string& packName,
    const std::string& packVariant)
{
    const auto found = std::find_if(
        manifest.assetPacks.begin(),
        manifest.assetPacks.end(),
        [&packName, &packVariant](const NLS::Engine::RuntimeAssetPack& pack)
        {
            return pack.packName == packName && pack.packVariant == packVariant;
        });
    return found != manifest.assetPacks.end() ? &(*found) : nullptr;
}

const NLS::Engine::RuntimeAssetPackEntry* FindPackEntry(
    const NLS::Engine::RuntimeAssetPack& pack,
    NLS::Core::AssetId assetId,
    const std::string& subAssetKey)
{
    const auto found = std::find_if(
        pack.entries.begin(),
        pack.entries.end(),
        [&assetId, &subAssetKey](const NLS::Engine::RuntimeAssetPackEntry& entry)
        {
            return entry.reference.assetId == assetId && entry.reference.subAssetKey == subAssetKey;
        });
    return found != pack.entries.end() ? &(*found) : nullptr;
}

bool ContainsDependency(
    const std::vector<NLS::Engine::RuntimeAssetRef>& dependencies,
    NLS::Core::AssetId assetId,
    const std::string& subAssetKey)
{
    return std::any_of(
        dependencies.begin(),
        dependencies.end(),
        [&assetId, &subAssetKey](const NLS::Engine::RuntimeAssetRef& dependency)
        {
            return dependency.assetId == assetId && dependency.subAssetKey == subAssetKey;
        });
}

bool ContainsAssetDiagnosticCode(
    const NLS::Core::AssetDiagnostics& diagnostics,
    const std::string& code)
{
    return std::any_of(
        diagnostics.begin(),
        diagnostics.end(),
        [&code](const NLS::Core::AssetDiagnostic& diagnostic)
        {
            return diagnostic.code == code;
        });
}

std::string FormatAssetDiagnostics(const NLS::Core::AssetDiagnostics& diagnostics)
{
    std::ostringstream output;
    for (const auto& diagnostic : diagnostics)
        output << diagnostic.code << ": " << diagnostic.message << '\n';
    return output.str();
}

bool ContainsManifestDependency(
    const nlohmann::json& manifest,
    const std::string& kind,
    const std::string& value)
{
    const auto dependencies = manifest.find("dependencies");
    if (dependencies == manifest.end() || !dependencies->is_array())
        return false;

    return std::any_of(
        dependencies->begin(),
        dependencies->end(),
        [&kind, &value](const nlohmann::json& dependency)
        {
            return dependency.is_object() &&
                dependency.value("kind", std::string {}) == kind &&
                dependency.value("value", std::string {}) == value &&
                !dependency.value("hashOrVersion", std::string {}).empty();
            });
}

bool ContainsManifestDependency(
    const NLS::Core::ArtifactManifest& manifest,
    const NLS::Core::AssetDependencyKind kind,
    const std::string& value)
{
    return std::any_of(
        manifest.dependencies.begin(),
        manifest.dependencies.end(),
        [&](const NLS::Core::AssetDependencyRecord& dependency)
        {
            return dependency.kind == kind &&
                dependency.value == value &&
                !dependency.hashOrVersion.empty();
        });
}

std::optional<NLS::Core::ArtifactManifest> LoadPersistedArtifactManifest(
    const std::filesystem::path& root,
    const NLS::Core::AssetId sourceAssetId)
{
    NLS::Core::ImportedAssetDB database;
    if (!database.Load(root / "Library" / "ArtifactDB"))
        return std::nullopt;
    return database.BuildManifestForSource(sourceAssetId);
}

void RemovePersistedArtifactDependency(
    const std::filesystem::path& root,
    const NLS::Core::AssetId sourceAssetId,
    const NLS::Core::AssetDependencyKind kind,
    const std::string& value,
    const std::string& targetPlatform = {})
{
    const auto databasePath = root / "Library" / "ArtifactDB";
    NLS::Core::ImportedAssetDB database;
    ASSERT_TRUE(database.Load(databasePath));
    auto manifest = targetPlatform.empty()
        ? database.BuildManifestForSource(sourceAssetId)
        : database.BuildManifestForSource(sourceAssetId, targetPlatform);
    ASSERT_TRUE(manifest.has_value());
    const auto originalCount = manifest->dependencies.size();
    manifest->dependencies.erase(
        std::remove_if(
            manifest->dependencies.begin(),
            manifest->dependencies.end(),
            [&](const NLS::Core::AssetDependencyRecord& dependency)
            {
                return dependency.kind == kind && dependency.value == value;
            }),
        manifest->dependencies.end());
    ASSERT_LT(manifest->dependencies.size(), originalCount);
    database.UpsertManifest(
        *manifest,
        manifest->sourcePath,
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(databasePath));
}

class TextureReimportTestAdapter final : public NLS::Render::RHIAdapter
{
public:
    std::string_view GetDebugName() const override { return "TextureReimportTestAdapter"; }
    NLS::Render::NativeBackendType GetBackendType() const override { return NLS::Render::NativeBackendType::DX12; }
    std::string_view GetVendor() const override { return "TestVendor"; }
    std::string_view GetHardware() const override { return "TestHardware"; }
};

class TextureReimportTestTexture final : public NLS::Render::RHITexture
{
public:
    explicit TextureReimportTestTexture(NLS::Render::RHITextureDesc desc)
        : m_desc(std::move(desc))
    {
    }

    std::string_view GetDebugName() const override { return m_desc.debugName; }
    const NLS::Render::RHITextureDesc& GetDesc() const override { return m_desc; }
    NLS::Render::ResourceState GetState() const override { return NLS::Render::ResourceState::Unknown; }

private:
    NLS::Render::RHITextureDesc m_desc {};
};

class TextureReimportTestTextureView final : public NLS::Render::RHITextureView
{
public:
    TextureReimportTestTextureView(
        std::shared_ptr<NLS::Render::RHITexture> texture,
        NLS::Render::RHITextureViewDesc desc)
        : m_texture(std::move(texture))
        , m_desc(std::move(desc))
    {
    }

    std::string_view GetDebugName() const override { return m_desc.debugName; }
    const NLS::Render::RHITextureViewDesc& GetDesc() const override { return m_desc; }
    const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override { return m_texture; }

private:
    std::shared_ptr<NLS::Render::RHITexture> m_texture;
    NLS::Render::RHITextureViewDesc m_desc {};
};

class TextureReimportTestCommandBuffer final : public NLS::Render::RHICommandBuffer
{
public:
    explicit TextureReimportTestCommandBuffer(std::string debugName)
        : m_debugName(std::move(debugName))
    {
    }

    std::string_view GetDebugName() const override { return m_debugName; }
    void Begin() override { m_recording = true; m_closed = false; }
    void End() override { m_recording = false; m_closed = true; }
    void Reset() override { m_recording = false; m_closed = false; }
    bool IsRecording() const override { return m_recording; }
    bool IsClosedForSubmission() const override { return m_closed; }
    NLS::Render::NativeHandle GetNativeCommandBuffer() const override { return {}; }
    void BeginRenderPass(const NLS::Render::RHIRenderPassDesc&) override {}
    void EndRenderPass() override {}
    void SetViewport(const NLS::Render::RHIViewport&) override {}
    void SetScissor(const NLS::Render::RHIRect2D&) override {}
    void BindGraphicsPipeline(const std::shared_ptr<NLS::Render::RHIGraphicsPipeline>&) override {}
    void BindComputePipeline(const std::shared_ptr<NLS::Render::RHIComputePipeline>&) override {}
    void BindBindingSet(uint32_t, const std::shared_ptr<NLS::Render::RHIBindingSet>&) override {}
    void PushConstants(NLS::Render::ShaderStageMask, uint32_t, uint32_t, const void*) override {}
    void BindVertexBuffer(uint32_t, const NLS::Render::RHIVertexBufferView&) override {}
    void BindIndexBuffer(const NLS::Render::RHIIndexBufferView&) override {}
    void Draw(uint32_t, uint32_t, uint32_t, uint32_t) override {}
    void DrawIndexed(uint32_t, uint32_t, uint32_t, int32_t, uint32_t) override {}
    void Dispatch(uint32_t, uint32_t, uint32_t) override {}
    void CopyBuffer(
        const std::shared_ptr<NLS::Render::RHIBuffer>&,
        const std::shared_ptr<NLS::Render::RHIBuffer>&,
        const NLS::Render::RHIBufferCopyRegion&) override {}
    void CopyBufferToTexture(const NLS::Render::RHIBufferToTextureCopyDesc&) override {}
    void CopyTexture(const NLS::Render::RHITextureCopyDesc&) override {}
    void Barrier(const NLS::Render::RHIBarrierDesc&) override {}

private:
    std::string m_debugName;
    bool m_recording = false;
    bool m_closed = false;
};

class TextureReimportTestCommandPool final : public NLS::Render::RHICommandPool
{
public:
    TextureReimportTestCommandPool(NLS::Render::QueueType queueType, std::string debugName)
        : m_queueType(queueType)
        , m_debugName(std::move(debugName))
    {
    }

    std::string_view GetDebugName() const override { return m_debugName; }
    NLS::Render::QueueType GetQueueType() const override { return m_queueType; }
    std::shared_ptr<NLS::Render::RHICommandBuffer> CreateCommandBuffer(std::string debugName = {}) override
    {
        return std::make_shared<TextureReimportTestCommandBuffer>(std::move(debugName));
    }
    void Reset() override {}

private:
    NLS::Render::QueueType m_queueType = NLS::Render::QueueType::Graphics;
    std::string m_debugName;
};

class TextureReimportTestFence final : public NLS::Render::RHIFence
{
public:
    explicit TextureReimportTestFence(std::string debugName)
        : m_debugName(std::move(debugName))
    {
    }

    std::string_view GetDebugName() const override { return m_debugName; }
    bool IsSignaled() const override { return m_signaled; }
    void Reset() override { m_signaled = false; }
    bool Wait(uint64_t = 0u) override
    {
        m_signaled = true;
        return true;
    }

private:
    std::string m_debugName;
    bool m_signaled = true;
};

class TextureReimportTestSemaphore final : public NLS::Render::RHISemaphore
{
public:
    explicit TextureReimportTestSemaphore(std::string debugName)
        : m_debugName(std::move(debugName))
    {
    }

    std::string_view GetDebugName() const override { return m_debugName; }
    bool IsSignaled() const override { return false; }
    void Reset() override {}

private:
    std::string m_debugName;
};

class TextureReimportTestDevice final : public NLS::Render::RHIDevice
{
public:
    TextureReimportTestDevice()
        : m_adapter(std::make_shared<TextureReimportTestAdapter>())
    {
        m_nativeDeviceInfo.backend = NLS::Render::NativeBackendType::DX12;
        m_capabilities.backendReady = true;
        m_capabilities.supportsGraphics = true;
        m_capabilities.supportsCurrentSceneRenderer = true;
        for (const auto& descriptor : NLS::Render::kTextureFormatDescriptors)
        {
            m_capabilities.SetTextureFormatCapability(
                descriptor.format,
                {
                    descriptor.format,
                    descriptor.sampled,
                    descriptor.supportsUpload,
                    descriptor.colorAttachment,
                    descriptor.storage,
                    descriptor.supportsSrgbView,
                    descriptor.requiresAlignedTopLevelBlocks,
                    true,
                    {}
                });
        }
    }

    std::string_view GetDebugName() const override { return "TextureReimportTestDevice"; }
    const std::shared_ptr<NLS::Render::RHIAdapter>& GetAdapter() const override { return m_adapter; }
    const NLS::Render::RHIDeviceCapabilities& GetCapabilities() const override { return m_capabilities; }
    NLS::Render::NativeRenderDeviceInfo GetNativeDeviceInfo() const override { return m_nativeDeviceInfo; }
    bool IsBackendReady() const override { return true; }
    std::shared_ptr<NLS::Render::RHIQueue> GetQueue(NLS::Render::QueueType) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHISwapchain> CreateSwapchain(const NLS::Render::SwapchainDesc&) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHIBuffer> CreateBuffer(
        const NLS::Render::RHIBufferDesc&,
        const NLS::Render::RHIBufferUploadDesc&) override
    {
        return nullptr;
    }
    std::shared_ptr<NLS::Render::RHITexture> CreateTexture(
        const NLS::Render::RHITextureDesc& desc,
        const NLS::Render::RHITextureUploadDesc& uploadDesc) override
    {
        ++textureCreateCalls;
        lastTextureDesc = desc;
        lastTextureUploadDesc = uploadDesc;
        return std::make_shared<TextureReimportTestTexture>(desc);
    }
    std::shared_ptr<NLS::Render::RHITextureView> CreateTextureView(
        const std::shared_ptr<NLS::Render::RHITexture>& texture,
        const NLS::Render::RHITextureViewDesc& desc) override
    {
        lastTextureViewDesc = desc;
        return std::make_shared<TextureReimportTestTextureView>(texture, desc);
    }
    std::shared_ptr<NLS::Render::RHISampler> CreateSampler(const NLS::Render::SamplerDesc&, std::string = {}) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHIBindingLayout> CreateBindingLayout(const NLS::Render::RHIBindingLayoutDesc&) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHIBindingSet> CreateBindingSet(const NLS::Render::RHIBindingSetDesc&) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHIPipelineLayout> CreatePipelineLayout(const NLS::Render::RHIPipelineLayoutDesc&) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHIShaderModule> CreateShaderModule(const NLS::Render::RHIShaderModuleDesc&) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHIGraphicsPipeline> CreateGraphicsPipeline(const NLS::Render::RHIGraphicsPipelineDesc&) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHIComputePipeline> CreateComputePipeline(const NLS::Render::RHIComputePipelineDesc&) override { return nullptr; }
    std::shared_ptr<NLS::Render::RHICommandPool> CreateCommandPool(
        NLS::Render::QueueType queueType,
        std::string debugName = {}) override
    {
        return std::make_shared<TextureReimportTestCommandPool>(queueType, std::move(debugName));
    }
    std::shared_ptr<NLS::Render::RHIFence> CreateFence(std::string debugName = {}) override
    {
        return std::make_shared<TextureReimportTestFence>(std::move(debugName));
    }
    std::shared_ptr<NLS::Render::RHISemaphore> CreateSemaphore(std::string debugName = {}) override
    {
        return std::make_shared<TextureReimportTestSemaphore>(std::move(debugName));
    }
    void ReadPixels(
        const std::shared_ptr<NLS::Render::RHITexture>&,
        uint32_t,
        uint32_t,
        uint32_t,
        uint32_t,
        NLS::Render::EPixelDataFormat,
        NLS::Render::EPixelDataType,
        void*) override {}

    size_t textureCreateCalls = 0u;
    NLS::Render::RHITextureDesc lastTextureDesc {};
    NLS::Render::RHITextureUploadDesc lastTextureUploadDesc {};
    NLS::Render::RHITextureViewDesc lastTextureViewDesc {};

private:
    std::shared_ptr<NLS::Render::RHIAdapter> m_adapter;
    NLS::Render::NativeRenderDeviceInfo m_nativeDeviceInfo {};
    NLS::Render::RHIDeviceCapabilities m_capabilities {};
};

class ScopedAssetDatabaseDriverService final
{
public:
    explicit ScopedAssetDatabaseDriverService(NLS::Render::Driver& driver)
    {
        NLS::Core::ServiceLocator::Provide(driver);
    }

    ~ScopedAssetDatabaseDriverService()
    {
        NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();
    }
};

NLS::Render::Driver& EnsureAssetDatabaseTestDriver()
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
}

TEST(AssetDatabaseTests, GuidPathAndMainSubAssetQueriesMatchEditorWorkflow)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "Hero.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto guid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots);
    ASSERT_FALSE(guid.empty());
    EXPECT_EQ(NLS::Editor::AssetDatabase::GUIDToAssetPath(guid, databaseRoots), "Assets/Models/Hero.gltf");
    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Missing.gltf", databaseRoots).empty());

    const auto modelId = ParseAssetId(guid);
    ArtifactManifest manifest;
    manifest.sourceAssetId = modelId;
    manifest.importerId = "scene-model";
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = "model:Hero";
    manifest.subAssets.push_back(MakeArtifact(modelId, "model:Hero", ArtifactType::Model, "model"));
    manifest.subAssets.push_back(MakeArtifact(modelId, "mesh:Body", ArtifactType::Mesh, "mesh"));
    manifest.subAssets.push_back(MakeArtifact(modelId, "material:Body", ArtifactType::Material, "material"));
    NLS::Editor::AssetDatabase::AddArtifactManifest(manifest, databaseRoots);

    const auto mainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Models/Hero.gltf", databaseRoots);
    ASSERT_TRUE(mainAsset.has_value());
    EXPECT_EQ(mainAsset->assetId, modelId);
    EXPECT_EQ(mainAsset->subAssetKey, "model:Hero");
    EXPECT_EQ(mainAsset->artifactType, ArtifactType::Model);
    EXPECT_TRUE(mainAsset->mainAsset);

    const auto allAssets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/Hero.gltf", databaseRoots);
    ASSERT_EQ(allAssets.size(), 3u);
    EXPECT_EQ(allAssets[0].subAssetKey, "model:Hero");
    EXPECT_EQ(allAssets[1].subAssetKey, "mesh:Body");
    EXPECT_EQ(allAssets[2].subAssetKey, "material:Body");

    const auto mesh = NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/Hero.gltf", "mesh:Body", databaseRoots);
    ASSERT_TRUE(mesh.has_value());
    EXPECT_EQ(mesh->artifactType, ArtifactType::Mesh);
    EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/Hero.gltf", "mesh:Missing", databaseRoots).has_value());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ManifestQueriesExposeOnlyContentStorageArtifactPayloads)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "Hero.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto modelId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots));
    ArtifactManifest manifest;
    manifest.sourceAssetId = modelId;
    manifest.importerId = "scene-model";
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = "material:Body";
    manifest.subAssets.push_back(MakeArtifact(
        modelId,
        "mesh:Body",
        ArtifactType::Mesh,
        "mesh",
        "Library/Artifacts/" + modelId.ToString() + "/meshes/not-a-content-addressed-blob"));
    manifest.subAssets.push_back(MakeArtifact(
        modelId,
        "material:Body",
        ArtifactType::Material,
        "material"));

    NLS::Editor::AssetDatabase::AddArtifactManifest(manifest, databaseRoots);

    const auto allAssets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/Hero.gltf", databaseRoots);
    ASSERT_EQ(allAssets.size(), 1u);
    EXPECT_EQ(allAssets[0].subAssetKey, "material:Body");
    EXPECT_EQ(allAssets[0].artifactType, ArtifactType::Material);
    EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/Hero.gltf", "mesh:Body", databaseRoots).has_value());
    EXPECT_TRUE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/Hero.gltf", "material:Body", databaseRoots).has_value());

    NLS::Core::ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    EXPECT_EQ(artifactDatabase.Find(modelId, "mesh:Body", "editor"), nullptr);
    EXPECT_NE(artifactDatabase.Find(modelId, "material:Body", "editor"), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ManifestPublicationKeepsCommittedArtifactWhenSourceChangesDuringBatch)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto sourcePath = root / "Assets" / "Models" / "Hero.gltf";
    WriteTextFile(sourcePath, R"({"asset":{"version":"2.0"}})");
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto assetId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots));
    ASSERT_TRUE(assetId.IsValid());

    ArtifactWriteRequest request;
    request.sourceAssetId = assetId;
    request.importerId = "scene-model";
    request.targetPlatform = "editor";
    request.primarySubAssetKey = "mesh:original";
    request.dependencies.push_back({AssetDependencyKind::SourceFileHash,
        "Assets/Models/Hero.gltf", BuildArtifactStorageFileNameFromFile(sourcePath)});
    request.artifacts.push_back({"mesh:original", ArtifactType::Mesh, "mesh", "mesh", {1u}});
    ArtifactWriter writer(root / "Library" / "ArtifactStaging" / "publication-test",
        root / "Library" / "Artifacts");
    const auto original = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(original.committed);
    NLS::Editor::AssetDatabase::AddArtifactManifest(original.manifest, databaseRoots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/Hero.gltf", "mesh:original", databaseRoots).has_value());

    request.primarySubAssetKey = "mesh:replacement";
    request.artifacts.clear();
    request.artifacts.push_back({"mesh:replacement", ArtifactType::Mesh, "mesh", "mesh", {2u}});
    const auto replacement = writer.WriteAndCommit(request, &original.manifest);
    ASSERT_TRUE(replacement.committed);
    NLS::Editor::AssetDatabase::StartAssetEditing(databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(replacement.manifest, databaseRoots);
    EXPECT_TRUE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/Hero.gltf", "mesh:original", databaseRoots).has_value());
    EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/Hero.gltf", "mesh:replacement", databaseRoots).has_value());

    WriteTextFile(sourcePath, R"({"asset":{"version":"2.0"},"changed":true})");
    EXPECT_FALSE(NLS::Editor::AssetDatabase::StopAssetEditing(databaseRoots));
    EXPECT_TRUE(ContainsAssetDiagnosticCode(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots), "assetdatabase-import-stale"));
    const auto published = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/Hero.gltf", databaseRoots);
    ASSERT_TRUE(published.has_value());
    EXPECT_NE(published->FindSubAsset("mesh:original"), nullptr);
    EXPECT_EQ(published->FindSubAsset("mesh:replacement"), nullptr);

    ImportedAssetDB persisted;
    ASSERT_TRUE(persisted.Load(root / "Library" / "ArtifactDB"));
    EXPECT_NE(persisted.Find(assetId, "mesh:original", "editor"), nullptr);
    EXPECT_EQ(persisted.Find(assetId, "mesh:replacement", "editor"), nullptr);
    std::filesystem::remove_all(root);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(AssetDatabaseTests, DependencyMetaChangeBeforeCommitRejectsTheWholeImport)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    struct ResetHook
    {
        ~ResetHook() { SetArtifactDatabaseBeforeCommitForTesting({}); }
    } resetHook;
    for (const bool batched : {false, true})
    {
        SCOPED_TRACE(batched ? "batched" : "immediate");
        const auto root = MakeAssetDatabaseRoot();
        const auto texturePath = root / "Assets" / "Textures" / "Icon.png";
        const auto uiPath = root / "Assets" / "UI" / "Panel.nxml";
        WriteBinaryFile(texturePath, TinyPng());
        auto textureMeta = AssetMeta::CreateForAsset(texturePath);
        ASSERT_TRUE(textureMeta.Save(GetAssetMetaPath(texturePath)));
        const std::string ui =
            "<VisualElement name=\"Panel\"><Image><texture asset-id=\"" +
            textureMeta.id.ToString() + "\" sub-asset-key=\"texture:main\" /></Image></VisualElement>";
        WriteTextFile(uiPath, ui);

        const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        if (batched)
        {
            NLS::Editor::AssetDatabase::StartAssetEditing(databaseRoots);
            ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/UI/Panel.nxml", databaseRoots));
        }
        SetArtifactDatabaseBeforeCommitForTesting([&]
        {
            textureMeta.settings["TEXTURE_SRGB"] = "false";
            EXPECT_TRUE(textureMeta.Save(GetAssetMetaPath(texturePath)));
        });
        const auto imported = batched ? NLS::Editor::AssetDatabase::StopAssetEditing(databaseRoots) : NLS::Editor::AssetDatabase::ImportAsset("Assets/UI/Panel.nxml", databaseRoots);
        EXPECT_FALSE(imported);
        EXPECT_TRUE(ContainsAssetDiagnosticCode(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots), "assetdatabase-import-stale"));
        EXPECT_FALSE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/UI/Panel.nxml", databaseRoots).has_value());
        SetArtifactDatabaseBeforeCommitForTesting({});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/UI/Panel.nxml", databaseRoots));
        EXPECT_TRUE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/UI/Panel.nxml", databaseRoots).has_value());
        std::filesystem::remove_all(root);
    }
}
#endif

TEST(AssetDatabaseTests, RefreshScansAllConfiguredAssetRoots)
{
    using namespace NLS::Editor;

    const auto projectRoot = MakeAssetDatabaseRoot();
    const auto engineRoot =
        std::filesystem::temp_directory_path() /
        ("nullus_asset_database_engine_root_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(engineRoot / "EngineAssets");
    WriteTextFile(projectRoot / "Assets" / "Models" / "Hero.gltf", R"({"asset":{"version":"2.0"}})");
    WriteTextFile(engineRoot / "EngineAssets" / "Materials" / "Default.mat", "material");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({projectRoot, engineRoot});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    EXPECT_FALSE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots).empty());
    const auto engineMaterialGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("EngineAssets/Materials/Default.mat", databaseRoots);
    ASSERT_FALSE(engineMaterialGuid.empty());
    EXPECT_EQ(NLS::Editor::AssetDatabase::GUIDToAssetPath(engineMaterialGuid, databaseRoots), "EngineAssets/Materials/Default.mat");

    std::filesystem::remove_all(projectRoot);
    std::filesystem::remove_all(engineRoot);
}

TEST(AssetDatabaseTests, FileOperationsPreserveOrRegenerateMetaIdentity)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Materials" / "Hero.mat", "material");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto originalGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/Hero.mat", databaseRoots);
    ASSERT_FALSE(originalGuid.empty());

    ASSERT_TRUE(NLS::Editor::AssetDatabase::MoveAsset("Assets/Materials/Hero.mat", "Assets/Materials/RenamedHero.mat", databaseRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/RenamedHero.mat", databaseRoots), originalGuid);

    ASSERT_TRUE(NLS::Editor::AssetDatabase::RenameAsset("Assets/Materials/RenamedHero.mat", "FinalHero.mat", databaseRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/FinalHero.mat", databaseRoots), originalGuid);

    ASSERT_TRUE(NLS::Editor::AssetDatabase::CopyAsset("Assets/Materials/FinalHero.mat", "Assets/Materials/CopyHero.mat", databaseRoots));
    const auto copyGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/CopyHero.mat", databaseRoots);
    ASSERT_FALSE(copyGuid.empty());
    EXPECT_NE(copyGuid, originalGuid);

    ASSERT_TRUE(NLS::Editor::AssetDatabase::DeleteAsset("Assets/Materials/CopyHero.mat", databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/CopyHero.mat", databaseRoots).empty());
    EXPECT_TRUE(NLS::Editor::AssetDatabase::GUIDToAssetPath(copyGuid, databaseRoots).empty());

    EXPECT_EQ(NLS::Editor::AssetDatabase::CreateFolder("Assets", "Prefabs", databaseRoots), "Assets/Prefabs");
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsValidFolder("Assets/Prefabs", databaseRoots));
    WriteTextFile(root / "Assets" / "Prefabs" / "Lamp.prefab", "{}");
    EXPECT_EQ(NLS::Editor::AssetDatabase::GenerateUniqueAssetPath("Assets/Prefabs/Lamp.prefab", databaseRoots), "Assets/Prefabs/Lamp 1.prefab");

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, FileOperationsRejectPathsOutsideAssetRoots)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto outside = root.parent_path() / ("outside_" + NLS::Guid::New().ToString() + ".mat");
    const auto movedName = "MovedHero_" + NLS::Guid::New().ToString() + ".mat";
    const auto escapedFolder = "Escaped_" + NLS::Guid::New().ToString();
    const auto escapedRename = "EscapedHero_" + NLS::Guid::New().ToString() + ".mat";
    const auto nestedRename = "NestedHero_" + NLS::Guid::New().ToString() + ".mat";
    const auto nestedFolder = "NestedFolder_" + NLS::Guid::New().ToString();
    WriteTextFile(root / "Assets" / "Materials" / "Hero.mat", "material");
    WriteTextFile(outside, "outside");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    EXPECT_FALSE(NLS::Editor::AssetDatabase::CopyAsset("../" + outside.filename().generic_string(), "Assets/Materials/Stolen.mat", databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::MoveAsset("Assets/Materials/Hero.mat", "../" + movedName, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::DeleteAsset("../" + outside.filename().generic_string(), databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::DeleteAsset("", databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::DeleteAsset(".", databaseRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::CreateFolder("..", escapedFolder, databaseRoots), "");
    EXPECT_FALSE(NLS::Editor::AssetDatabase::RenameAsset("Assets/Materials/Hero.mat", "../" + escapedRename, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::RenameAsset("Assets/Materials/Hero.mat", "Nested/" + nestedRename, databaseRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::CreateFolder("Assets", "../" + escapedFolder, databaseRoots), "");
    EXPECT_EQ(NLS::Editor::AssetDatabase::CreateFolder("Assets", "Nested/" + nestedFolder, databaseRoots), "");
    EXPECT_FALSE(std::filesystem::exists(root.parent_path() / movedName));
    EXPECT_FALSE(std::filesystem::exists(root.parent_path() / escapedFolder));
    EXPECT_FALSE(std::filesystem::exists(root / "Assets" / escapedRename));
    EXPECT_FALSE(std::filesystem::exists(root / "Assets" / "Materials" / "Nested" / nestedRename));
    EXPECT_FALSE(std::filesystem::exists(root / escapedFolder));
    EXPECT_FALSE(std::filesystem::exists(root / "Assets" / "Nested" / nestedFolder));
    EXPECT_TRUE(std::filesystem::exists(outside));
    EXPECT_TRUE(std::filesystem::exists(root));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/Hero.mat", databaseRoots).empty());

    std::filesystem::remove_all(outside);
    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, FileOperationsRejectReadOnlyRootsAndPathAliases)
{
    using namespace NLS::Editor;

    const auto projectRoot = MakeAssetDatabaseRoot();
    const auto packageRoot =
        std::filesystem::temp_directory_path() /
        ("nullus_asset_database_readonly_root_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(packageRoot / "Assets" / "Shared");
    std::filesystem::create_directories(packageRoot / "Packages" / "Starter");
    WriteTextFile(projectRoot / "Assets" / "Shared" / "Hero.mat", "project");
    WriteTextFile(packageRoot / "Assets" / "Shared" / "Hero.mat", "package");
    WriteTextFile(packageRoot / "Packages" / "Starter" / "ReadOnly.mat", "readonly");

    const auto databaseRoots = std::vector<NLS::Editor::EditorAssetRoot>{
        {projectRoot, false},
        {packageRoot, true}};
    EXPECT_FALSE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_TRUE(ContainsAssetDiagnosticCode(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots), "assetdatabase-editor-path-alias"));

    EXPECT_FALSE(NLS::Editor::AssetDatabase::DeleteAsset("Packages/Starter/ReadOnly.mat", databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::CreateTextAsset("new", "Packages/Starter/NewReadonly.mat", {}, databaseRoots));
    EXPECT_TRUE(std::filesystem::exists(packageRoot / "Packages" / "Starter" / "ReadOnly.mat"));
    EXPECT_FALSE(std::filesystem::exists(packageRoot / "Packages" / "Starter" / "NewReadonly.mat"));

    std::filesystem::remove_all(projectRoot);
    std::filesystem::remove_all(packageRoot);
}

TEST(AssetDatabaseTests, MetadataOperationsRejectNestedReadOnlyRoots)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    std::filesystem::create_directories(root / "Packages" / "Starter");
    WriteTextFile(root / "Packages" / "Starter" / "ReadOnly.mat", "readonly");

    const auto databaseRoots = std::vector<NLS::Editor::EditorAssetRoot>{
        {root, false, {}},
        {root / "Packages", true, "Packages"}};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    EXPECT_FALSE(NLS::Editor::AssetDatabase::DeleteAsset("Packages/Starter/ReadOnly.mat", databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::SetLabels("Packages/Starter/ReadOnly.mat", {"locked"}, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::SetAssetPackNameAndVariant("Packages/Starter/ReadOnly.mat", "locked", "", databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::CreateTextAsset("new", "Packages/Starter/New.mat", {}, databaseRoots));
    EXPECT_TRUE(std::filesystem::exists(root / "Packages" / "Starter" / "ReadOnly.mat"));
    EXPECT_FALSE(std::filesystem::exists(root / "Packages" / "Starter" / "New.mat"));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, EmptyOrFilesystemRootConfiguredRootsAreRejected)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Materials" / "Hero.mat", "material");

    const auto databaseRoots = std::vector<EditorAssetRoot>{
        {{}, false, {}},
        {root.root_path(), false, {}},
        {root, false, {}}};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    EXPECT_FALSE(NLS::Editor::AssetDatabase::DeleteAsset("", databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::DeleteAsset(".", databaseRoots));
    EXPECT_TRUE(std::filesystem::exists(root));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/Hero.mat", databaseRoots).empty());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, FileOperationsRejectSymlinkEscapesWhenSupported)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto outside =
        std::filesystem::temp_directory_path() /
        ("nullus_asset_database_symlink_outside_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root / "Assets");
    std::filesystem::create_directories(outside);
    WriteTextFile(outside / "Outside.mat", "outside");

    std::error_code error;
    std::filesystem::create_directory_symlink(outside, root / "Assets" / "LinkedOutside", error);
    if (error)
    {
        std::filesystem::remove_all(root);
        std::filesystem::remove_all(outside);
        GTEST_SKIP() << "Directory symlink creation is not available in this environment.";
    }

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    EXPECT_FALSE(NLS::Editor::AssetDatabase::DeleteAsset("Assets/LinkedOutside/Outside.mat", databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::CreateTextAsset("new", "Assets/LinkedOutside/New.mat", {}, databaseRoots));
    EXPECT_TRUE(std::filesystem::exists(outside / "Outside.mat"));
    EXPECT_FALSE(std::filesystem::exists(outside / "New.mat"));

    std::filesystem::remove_all(root);
    std::filesystem::remove_all(outside);
}

TEST(AssetDatabaseTests, FileOperationsCreateNewAssetsInMatchingNonPrimaryRoot)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto projectRoot = MakeAssetDatabaseRoot();
    const auto engineRoot =
        std::filesystem::temp_directory_path() /
        ("nullus_asset_database_engine_write_root_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(engineRoot / "EngineAssets");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({projectRoot, engineRoot});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto assetId = ParseAssetId("e2020202-0202-4202-8202-020202020202");
    ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateTextAsset("generated", "EngineAssets/Generated/Tool.asset", assetId, databaseRoots));

    EXPECT_TRUE(std::filesystem::exists(engineRoot / "EngineAssets" / "Generated" / "Tool.asset"));
    EXPECT_FALSE(std::filesystem::exists(projectRoot / "EngineAssets" / "Generated" / "Tool.asset"));
    EXPECT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID("EngineAssets/Generated/Tool.asset", databaseRoots), assetId.ToString());

    WriteTextFile(projectRoot / "Assets" / "Materials" / "Hero.mat", "material");
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::CopyAsset("Assets/Materials/Hero.mat", "EngineAssets/Materials/HeroCopy.mat", databaseRoots));

    EXPECT_TRUE(std::filesystem::exists(engineRoot / "EngineAssets" / "Materials" / "HeroCopy.mat"));
    EXPECT_FALSE(std::filesystem::exists(projectRoot / "EngineAssets" / "Materials" / "HeroCopy.mat"));

    std::filesystem::remove_all(projectRoot);
    std::filesystem::remove_all(engineRoot);
}

TEST(AssetDatabaseTests, OnDemandUsesLiveObjectsAndNeverImportsThroughDirectoryOrSnapshotQueries)
{
    using namespace NLS::Editor;
    const auto root = MakeAssetDatabaseRoot();
    const auto roots = MakeEditorAssetRoots({root});
    const std::string first = "Assets/First.png";
    const std::string second = "Assets/Second.png";
    WriteBinaryFile(root / first, TinyPng());
    WriteBinaryFile(root / second, TinyPng());
    ASSERT_TRUE(AssetDatabase::Refresh(roots));
    EXPECT_EQ(AssetDatabase::GetImportMode(roots), AssetDatabase::ImportMode::Eager);
    AssetDatabase::SetImportMode(AssetDatabase::ImportMode::OnDemand, roots);

    const auto snapshot = AssetDatabase::GetPublishedState(roots);
    ASSERT_TRUE(snapshot);
    const auto guid = NLS::Guid::Parse(AssetDatabase::AssetPathToGUID(first, roots));
    ASSERT_TRUE(guid.IsValid());
    EXPECT_EQ(AssetDatabase::GUIDToAssetPath(guid.ToString(), roots), first);
    ASSERT_TRUE(AssetDatabase::LoadMainAssetAtPath(*snapshot, first));
    EXPECT_TRUE(AssetDatabase::LoadMainAssetAtPath(*snapshot, first)->artifactPath.empty());
    EXPECT_TRUE(AssetDatabase::ResolveArtifactPathAtPath(*snapshot, first, {}).empty());
    EXPECT_FALSE(AssetDatabase::GetArtifactManifestForAssetPath(first, roots));
    EXPECT_EQ(AssetDatabase::GetCompletedImportCount(roots), 0u);

    const auto manager = NLS::Engine::PersistentManager::Acquire();
    const auto identifier = NLS::Engine::ObjectIdentifier::Asset(NLS::Engine::AssetId(guid), 7);
    const auto checkpoint = manager->ReservationMark();
    const auto reserved = manager->RegisterObjectIdentifier(identifier);
    ASSERT_NE(reserved, NLS::InstanceID_None);
    EXPECT_EQ(NLS::Object::IDToPointerThreadSafe(reserved), nullptr);
    AssetPreimportScheduler scheduler;
    AssetPreimportRequest request;
    request.candidateAssetPaths = {first, second};
    EXPECT_TRUE(scheduler.BuildPlan(roots, request).assetPaths.empty());
    manager->ReleaseReservationsSince(checkpoint);
    {
        NLS::NamedObject object;
        ASSERT_NE(manager->BindObjectIdentifier(object, identifier), NLS::InstanceID_None);
        EXPECT_EQ(scheduler.BuildPlan(roots, request).assetPaths, std::vector<std::string>{first});
    }
    EXPECT_TRUE(scheduler.BuildPlan(roots, request).assetPaths.empty());
    {
        auto resource = std::make_shared<int>(42);
        manager->TrackLoadedResource(guid, resource);
        EXPECT_EQ(scheduler.BuildPlan(roots, request).assetPaths, std::vector<std::string>{first});
    }
    EXPECT_TRUE(scheduler.BuildPlan(roots, request).assetPaths.empty());
    request.forceRebuildAll = true;
    EXPECT_EQ(scheduler.BuildPlan(roots, request).assetPaths.size(), 2u);

    AssetDatabase::StartAssetEditing(roots);
    EXPECT_TRUE(AssetDatabase::LoadAllAssetsAtPath(first, roots).front().artifactPath.empty());
    ASSERT_TRUE(AssetDatabase::StopAssetEditing(roots));
    EXPECT_EQ(AssetDatabase::GetCompletedImportCount(roots), 0u);
    const auto imported = AssetDatabase::LoadMainAssetAtPath(first, roots);
    ASSERT_TRUE(imported) << FormatAssetDiagnostics(AssetDatabase::GetDiagnostics(roots));
    EXPECT_EQ(imported->artifactType, NLS::Core::ArtifactType::Texture);
    EXPECT_EQ(AssetDatabase::GetCompletedImportCount(roots), 1u);
    EXPECT_TRUE(AssetDatabase::LoadSubAssetAtPath(first, imported->subAssetKey, roots));
    EXPECT_FALSE(AssetDatabase::ResolveArtifactPathAtPath(first, imported->subAssetKey, roots).empty());
    EXPECT_EQ(AssetDatabase::GetCompletedImportCount(roots), 1u);
    EXPECT_TRUE(AssetDatabase::LoadMainAssetAtPath(*snapshot, first)->artifactPath.empty());
    EXPECT_FALSE(AssetDatabase::GetArtifactManifestForAssetPath(second, roots));

    auto meta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(root / first));
    ASSERT_TRUE(meta);
    meta->settings["SRGB_TEXTURE"] = "false";
    ASSERT_TRUE(meta->Save(NLS::Core::GetAssetMetaPath(root / first)));
    ASSERT_TRUE(AssetDatabase::Refresh(roots));
    EXPECT_FALSE(AssetDatabase::ResolveArtifactPathAtPath(first, imported->subAssetKey, roots).empty());
    EXPECT_EQ(AssetDatabase::GetCompletedImportCount(roots), 2u);
    AssetDatabase::SetImportMode(AssetDatabase::ImportMode::Eager, roots);
    EXPECT_TRUE(AssetDatabase::LoadMainAssetAtPath(second, roots)->artifactPath.empty());
    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, EditingOnlyPublishesAtTheOutermostStopAndRetainsNestedPreparation)
{
    using namespace NLS::Editor;
    const auto root = MakeAssetDatabaseRoot();
    const auto roots = MakeProjectEditorAssetRoots(root);
    const std::string first = "Assets/Textures/First.png";
    const std::string second = "Assets/Textures/Second.png";
    WriteBinaryFile(root / first, TinyPng());
    WriteBinaryFile(root / second, TinyPng());
    ASSERT_TRUE(AssetDatabase::Refresh(roots));
    AssetDatabase::StartAssetEditing(roots);
    AssetDatabase::StartAssetEditing(roots);
    ASSERT_TRUE(AssetDatabase::ImportAsset(first, roots));
    ASSERT_TRUE(AssetDatabase::ReimportAsset(first, roots));
    ASSERT_EQ(AssetDatabase::GetQueuedImportCount(roots), 1u);
    AssetDatabase::PreparedAssetImport prepared;
    ASSERT_TRUE(AssetDatabase::PrepareAssetImport(second, prepared, roots));
    ASSERT_TRUE(AssetDatabase::CommitPreparedAssetImport(prepared, roots));
    ASSERT_TRUE(AssetDatabase::StopAssetEditing(roots));
    EXPECT_FALSE(AssetDatabase::GetArtifactManifestForAssetPath(first, roots));
    EXPECT_FALSE(AssetDatabase::GetArtifactManifestForAssetPath(second, roots));
    EXPECT_FALSE(std::filesystem::exists(root / "Library" / "ArtifactDB"));
    ASSERT_TRUE(AssetDatabase::StopAssetEditing(roots));
    EXPECT_TRUE(AssetDatabase::GetArtifactManifestForAssetPath(first, roots));
    EXPECT_TRUE(AssetDatabase::GetArtifactManifestForAssetPath(second, roots));
    EXPECT_FALSE(AssetDatabase::StopAssetEditing(roots));
    EXPECT_TRUE(AssetDatabase::Close(roots));
    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RefreshAndImportBatchingQueueWorkUntilStopAssetEditing)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Textures" / "Existing.png", "png");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_FALSE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/Existing.png", databaseRoots).empty());

    NLS::Editor::AssetDatabase::StartAssetEditing(databaseRoots);
    WriteTextFile(
        root / "Assets" / "Models" / "Queued.obj",
        R"(
o Queued
v 0 0 0
v 1 0 0
v 0 1 0
f 1 2 3
)");
    EXPECT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Queued.obj", databaseRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetQueuedImportCount(databaseRoots), 1u);
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 0u);
    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Queued.obj", databaseRoots).empty());

    EXPECT_TRUE(NLS::Editor::AssetDatabase::StopAssetEditing(databaseRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetQueuedImportCount(databaseRoots), 0u);
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetCompletedImportCount(databaseRoots), 1u);
    EXPECT_FALSE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Queued.obj", databaseRoots).empty());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ImportModelSceneWritesInternalArtifactsAndGeneratedPrefabSubAsset)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Models" / "Hero.gltf",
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
                {
                    "name": "HeroMaterial",
                    "pbrMetallicRoughness": {
                        "baseColorFactor": [0.8, 0.7, 0.6, 1.0],
                        "metallicFactor": 0.25,
                        "roughnessFactor": 0.5
                    }
                }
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
                { "name": "HeroRoot", "mesh": 0 }
            ]
        })");

    const auto residentPreviewRegistry = ResidentPrefabPreviewRegistry::Create();
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    NLS::Editor::AssetDatabase::SetResidentPrefabPreviewRegistry(residentPreviewRegistry, databaseRoots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Hero.gltf", databaseRoots));

    const auto importedModelAssetId = ParseAssetId(
        NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots));
    EXPECT_GT(residentPreviewRegistry->GetThumbnailWakeRevision(), 0u);
    EXPECT_TRUE(residentPreviewRegistry->HasSnapshotForRuntimeCacheIdentity(
        BuildResidentPrefabRuntimeCacheIdentity(
            importedModelAssetId.ToString(),
            "prefab:Hero")));
    EXPECT_EQ(residentPreviewRegistry->GetStats().entryCount, 1u);

    const auto allAssets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/Hero.gltf", databaseRoots);
    ASSERT_EQ(allAssets.size(), 4u);

    const auto findSubAsset = [&allAssets](ArtifactType type)
    {
        const auto found = std::find_if(allAssets.begin(), allAssets.end(),
            [type](const AssetDatabaseRecord& record) { return record.artifactType == type; });
        return found == allAssets.end() ? static_cast<const AssetDatabaseRecord*>(nullptr) : &*found;
    };

    ASSERT_NE(findSubAsset(ArtifactType::Material), nullptr);
    ASSERT_NE(findSubAsset(ArtifactType::Mesh), nullptr);
    ASSERT_NE(findSubAsset(ArtifactType::Prefab), nullptr);

    const auto mainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Models/Hero.gltf", databaseRoots);
    ASSERT_TRUE(mainAsset.has_value());
    EXPECT_EQ(mainAsset->subAssetKey, "prefab:Hero");
    EXPECT_EQ(mainAsset->artifactType, ArtifactType::Prefab);

    AssetBrowserItem thumbnailItem;
    thumbnailItem.kind = AssetBrowserItemKind::SourceAsset;
    thumbnailItem.type = AssetBrowserItemType::Model;
    thumbnailItem.assetId = importedModelAssetId;
    thumbnailItem.projectRelativePath = "Assets/Models/Hero.gltf";
    thumbnailItem.sourceAssetPath = thumbnailItem.projectRelativePath;
    thumbnailItem.subAssetKey = "model:Hero";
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
    ResetAssetDatabasePrefabArtifactLoadCountForTesting();
    EXPECT_TRUE(ThumbnailPrefabPreparationUsesResidentSnapshotForTesting(*thumbnailRequest));
    EXPECT_EQ(GetAssetDatabasePrefabArtifactLoadCountForTesting(), 0u)
        << "Import-time preview topology must avoid reopening the committed Prefab graph.";

    const auto prefabRecord = NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/Hero.gltf", "prefab:Hero", databaseRoots);
    ASSERT_TRUE(prefabRecord.has_value());
    EXPECT_TRUE(std::filesystem::exists(prefabRecord->artifactPath));
    EXPECT_FALSE(std::filesystem::path(prefabRecord->artifactPath).filename().has_extension());
    const auto prefabContainer = ReadSerializedFile(
        ReadBinaryFile(prefabRecord->artifactPath),
        ArtifactType::Prefab,
        1u);
    ASSERT_TRUE(prefabContainer.has_value());
    const auto validationProof = NLS::Engine::FindPrefabValidationProofFingerprint(
        prefabContainer->metadata.dependencies,
        "prefab:Hero");
    EXPECT_FALSE(validationProof.empty())
        << "Generated model prefab containers should carry importer validation proof metadata for safe fast loads.";
    const auto meshRecordAsset = NLS::Editor::AssetDatabase::LoadSubAssetAtPath(
        "Assets/Models/Hero.gltf", findSubAsset(ArtifactType::Mesh)->subAssetKey, databaseRoots);
    ASSERT_TRUE(meshRecordAsset.has_value());
    const auto meshArtifactPath = std::filesystem::path(meshRecordAsset->artifactPath);
    EXPECT_TRUE(std::filesystem::exists(meshArtifactPath));
    EXPECT_FALSE(meshArtifactPath.filename().has_extension());
    const auto materialRecordAsset = NLS::Editor::AssetDatabase::LoadSubAssetAtPath(
        "Assets/Models/Hero.gltf", findSubAsset(ArtifactType::Material)->subAssetKey, databaseRoots);
    ASSERT_TRUE(materialRecordAsset.has_value());
    EXPECT_TRUE(std::filesystem::exists(materialRecordAsset->artifactPath));
    EXPECT_FALSE(std::filesystem::path(materialRecordAsset->artifactPath).filename().has_extension());

    const auto meshArtifact = NLS::Render::LoadMeshArtifact(meshArtifactPath);
    ASSERT_TRUE(meshArtifact.has_value());
    EXPECT_EQ(meshArtifact->vertices.size(), 3u);
    EXPECT_EQ(meshArtifact->indices.size(), 3u);
    EXPECT_EQ(meshArtifact->materialIndex, 0u);
    EXPECT_FLOAT_EQ(meshArtifact->vertices[1].position[0], 1.0f);
    EXPECT_FLOAT_EQ(meshArtifact->vertices[2].position[1], 1.0f);

    NLS::Core::ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    const auto sourceId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots));
    const auto* meshRecord = artifactDatabase.Find(sourceId, meshRecordAsset->subAssetKey, "editor");
    ASSERT_NE(meshRecord, nullptr);
    EXPECT_EQ(meshRecord->sourcePath, "Assets/Models/Hero.gltf");
    EXPECT_EQ(meshRecord->artifactPath, std::filesystem::path(meshRecordAsset->artifactPath).lexically_relative(root).generic_string());
    EXPECT_EQ(meshRecord->loaderId, "mesh");
    EXPECT_EQ(meshRecord->status, NLS::Core::ArtifactRecordStatus::UpToDate);
    EXPECT_EQ(artifactDatabase.FindBySource(sourceId).size(), allAssets.size());

    // A folded model must be usable before its first preview is requested.
    const auto mainArtifactFull = std::filesystem::path(prefabRecord->artifactPath).is_absolute()
        ? std::filesystem::path(prefabRecord->artifactPath)
        : root / prefabRecord->artifactPath;
    const auto mainPackPath = mainArtifactFull.generic_string() + ".info";
    EXPECT_FALSE(std::filesystem::exists(mainPackPath));
    AssetBrowserItem meshItem;
    meshItem.displayName = findSubAsset(ArtifactType::Mesh)->displayName;
    meshItem.projectRelativePath = "Assets/Models/Hero.gltf::" + findSubAsset(ArtifactType::Mesh)->subAssetKey;
    meshItem.sourceAssetPath = "Assets/Models/Hero.gltf";
    meshItem.kind = AssetBrowserItemKind::GeneratedSubAsset;
    meshItem.type = AssetBrowserItemType::Mesh;
    meshItem.assetId = importedModelAssetId;
    meshItem.subAssetKey = findSubAsset(ArtifactType::Mesh)->subAssetKey;
    meshItem.artifactPath = meshRecordAsset->artifactPath;
    meshItem.generatedReadOnly = true;
    const auto meshRequest = BuildAssetThumbnailRequestForItem(root, meshItem, 128u, thumbnailContext);
    ASSERT_TRUE(meshRequest.has_value());
    const auto meshEntry = ResolveAssetThumbnailCacheEntry(*meshRequest);
    ASSERT_TRUE(meshEntry.has_value());
    EXPECT_EQ(meshEntry->metadataPath, std::filesystem::path(mainPackPath).lexically_normal());
    EXPECT_NE(EvaluateAssetThumbnailCache(*meshRequest).status, AssetThumbnailCacheStatus::Fresh);
    EXPECT_FALSE(std::filesystem::exists(mainPackPath));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ProjectLibraryArtifactDatabaseStoresModelMaterialAndTexturePathsRelativeToProject)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "Hero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "materials": [
                { "name": "Body" }
            ],
            "meshes": [
                {
                    "name": "HeroMesh",
                    "primitives": [
                        { "attributes": {}, "material": 0 }
                    ]
                }
            ],
            "nodes": [
                { "name": "HeroRoot", "mesh": 0 }
            ]
        })");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Hero.gltf", databaseRoots));

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    const auto sourceId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots));
    const auto records = artifactDatabase.FindBySource(sourceId);
    ASSERT_FALSE(records.empty());

    bool sawMaterial = false;
    bool sawMesh = false;
    bool sawPrefab = false;
    for (const auto* record : records)
    {
        ASSERT_NE(record, nullptr);
        EXPECT_FALSE(std::filesystem::path(record->artifactPath).is_absolute()) << record->artifactPath;
        EXPECT_TRUE(IsContentStorageArtifactPath(record->artifactPath)) << record->artifactPath;
        EXPECT_EQ(record->artifactPath.find("Library/Artifacts/"), 0u) << record->artifactPath;
        const auto blobName = std::filesystem::path(record->artifactPath).filename().generic_string();
        EXPECT_TRUE(IsArtifactStorageFileName(blobName)) << record->artifactPath;
        EXPECT_EQ(std::filesystem::path(record->artifactPath).parent_path().filename().generic_string(), blobName.substr(0u, 2u))
            << record->artifactPath;
        EXPECT_EQ(record->artifactPath.find('\\'), std::string::npos) << record->artifactPath;

        sawMaterial = sawMaterial || record->artifactType == ArtifactType::Material;
        sawMesh = sawMesh || record->artifactType == ArtifactType::Mesh;
        sawPrefab = sawPrefab || record->artifactType == ArtifactType::Prefab;
    }

    EXPECT_TRUE(sawMaterial);
    EXPECT_TRUE(sawMesh);
    EXPECT_TRUE(sawPrefab);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ImportedModelMaterialReferencesAuthoritativeShaderLabSource)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Engine" / "Shaders" / "ShaderLab" / "StandardPBR.shader",
        R"(
Shader "Nullus/StandardPBR"
{
    Properties
    {
        _BaseColor("Base Color", Color) = (1, 1, 1, 1)
    }

    SubShader
    {
        Pass
        {
            Name "Forward"
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
}
)");
    WriteTextFile(root / "Assets" / "Models" / "Hero.gltf",
                  R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "materials": [{ "name": "Body" }],
            "meshes": [{ "name": "HeroMesh", "primitives": [{ "attributes": {}, "material": 0 }] }],
            "nodes": [{ "name": "HeroRoot", "mesh": 0 }]
        })");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots));
    const auto shaderPath = root / "Assets" / "Engine" / "Shaders" / "ShaderLab" / "StandardPBR.shader";
    WriteTextFile(shaderPath, ReadTextFile(shaderPath) + "\n");
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Hero.gltf", databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", false, databaseRoots));

    const auto modelId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots));
    const auto modelManifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/Hero.gltf", databaseRoots);
    ASSERT_TRUE(modelManifest.has_value());
    const auto materialArtifact = std::find_if(modelManifest->subAssets.begin(), modelManifest->subAssets.end(), [](const auto& artifact)
                                               { return artifact.artifactType == NLS::Core::ArtifactType::Material; });
    ASSERT_NE(materialArtifact, modelManifest->subAssets.end());
    const auto materialBytes = ReadBinaryFile(root / materialArtifact->artifactPath);
    const auto materialContainer = NLS::Core::ReadSerializedFile(
        materialBytes, NLS::Core::ArtifactType::Material, 1u);
    ASSERT_TRUE(materialContainer);
    NLS::Render::MaterialAsset material;
    std::string materialError;
    ASSERT_TRUE(NLS::Render::DecodeMaterialArtifact(materialContainer->payload, modelId, material, materialError))
        << materialError;
    const auto shaderId = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots);
    ASSERT_FALSE(shaderId.empty());
    EXPECT_TRUE(std::any_of(modelManifest->dependencies.begin(), modelManifest->dependencies.end(), [&](const auto& dependency)
                            { return dependency.kind == NLS::Core::AssetDependencyKind::ImportedArtifact && dependency.value == shaderId && dependency.hashOrVersion == "shader:StandardPBR"; }));
    EXPECT_TRUE(ContainsManifestDependency(*modelManifest, NLS::Core::AssetDependencyKind::PathToGuidMapping, "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader"));
    EXPECT_EQ(material.shader.path, "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader");

    const auto shaderMetaPath = root / "Assets" / "Engine" / "Shaders" / "ShaderLab" / "StandardPBR.shader.meta";
    auto shaderMeta = NLS::Core::AssetMeta::Load(shaderMetaPath);
    ASSERT_TRUE(shaderMeta);
    shaderMeta->id = NLS::Core::AssetId::New();
    ASSERT_TRUE(shaderMeta->Save(shaderMetaPath));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/Hero.gltf", false, databaseRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, PathConstructorMountsBuiltInShaderRootForAssetsOnlyProjectRoots)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "Built-in ShaderLab artifact import requires an executable DXC compiler.";

    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    EXPECT_FALSE(AssetDatabase::AssetPathToGUID(NLS::Tests::kTestStandardPbrPath, databaseRoots).empty());
    constexpr auto spriteShaderPath = "Assets/Engine/Shaders/ShaderLab/SpriteUnlit.shader";
    ASSERT_TRUE(AssetDatabase::ImportAsset(spriteShaderPath, databaseRoots))
        << "Project-root path construction must mount the read-only built-in shader root even "
           "when lightweight test projects do not have a .nullus file.";
    EXPECT_TRUE(AssetDatabase::GetArtifactManifestForAssetPath(spriteShaderPath, databaseRoots).has_value());
    EXPECT_FALSE(std::filesystem::exists(root / "Assets" / "Engine"))
        << "Built-in ShaderLab source must stay mounted read-only instead of being copied into project Assets.";

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, BuiltInShaderImportSharesTheProjectCompilerCache)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "Shader artifact import requires an executable DXC compiler.";

    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto engineRoot = root.parent_path() / (root.filename().string() + "-engine");
    const auto engineShaders = engineRoot / "Shaders";
    const auto shader = engineShaders / "ShaderLab" / "StandardPBR.shader";
    WriteTextFile(shader, R"(Shader "Test/Builtin" {
SubShader { Pass { Name "Forward" Tags { "LightMode" = "Forward" }
HLSLPROGRAM
#pragma vertex VSMain
#pragma fragment PSMain
float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
ENDHLSL
} } })");
    const std::vector<EditorAssetRoot> roots {
        {root / "Assets", false, "Assets", root / "Library"},
        {engineShaders, true, "Assets/Engine/Shaders", root / "Library",
            "nullus-engine-asset:Assets/Engine/Shaders/"}
    };
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));

    auto meta = AssetMeta::CreateForAsset(shader);
    meta.id = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots));
    ImportedAssetDB artifacts;
    ASSERT_TRUE(artifacts.Load(root / "Library" / "ArtifactDB"));
    const auto options = AssetDatabase::MakeEditorCookOptions(roots.front(), meta, root / "Library" / "Artifacts", root / "Library" / "ArtifactStaging", root / "Library" / "ArtifactDB");
    const auto reused = NLS::Cook::AssetCompiler::CookAsset(options, shader, meta, artifacts, false);
    ASSERT_TRUE(reused.Succeeded()) << reused.FormatSummary();
    EXPECT_EQ(reused.skipped, 1u) << reused.FormatSummary();
    EXPECT_EQ(reused.cooked, 0u);
    std::filesystem::remove_all(root);
    std::filesystem::remove_all(engineRoot);
}

TEST(AssetDatabaseTests, ImportShaderSourceWritesShaderArtifactManifestAndCentralIndex)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "Shader artifact import success requires an executable DXC compiler.";

    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Shaders" / "HeroSurface.shader",
        R"(Shader "Tests/HeroSurface"
{
    SubShader
    {
        Pass
        {
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
})");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/HeroSurface.shader", databaseRoots));

    const auto sourceId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Shaders/HeroSurface.shader", databaseRoots));
    ASSERT_TRUE(sourceId.IsValid());

    const auto mainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Shaders/HeroSurface.shader", databaseRoots);
    ASSERT_TRUE(mainAsset.has_value());
    EXPECT_EQ(mainAsset->subAssetKey, "shader:HeroSurface");
    EXPECT_EQ(mainAsset->artifactType, ArtifactType::Shader);
    EXPECT_TRUE(mainAsset->mainAsset);
    EXPECT_TRUE(std::filesystem::exists(mainAsset->artifactPath));
    EXPECT_FALSE(std::filesystem::path(mainAsset->artifactPath).filename().has_extension());

    const auto artifactPayload = ReadTextFile(mainAsset->artifactPath);
    ASSERT_FALSE(artifactPayload.empty());
    EXPECT_NE(artifactPayload.find("NULLUS_IMPORTED_SHADER_ARTIFACT=2"), std::string::npos);
    EXPECT_NE(artifactPayload.find("SOURCE=Assets/Shaders/HeroSurface.shader"), std::string::npos);
    EXPECT_NE(artifactPayload.find("SUB_ASSET=shader:HeroSurface"), std::string::npos);
    EXPECT_NE(artifactPayload.find("ENTRY=VSMain"), std::string::npos);
    EXPECT_NE(artifactPayload.find("ENTRY=PSMain"), std::string::npos);
    EXPECT_NE(artifactPayload.find("TARGET=DXIL"), std::string::npos);
    EXPECT_NE(artifactPayload.find("PROFILE=vs_6_0"), std::string::npos);
    EXPECT_NE(artifactPayload.find("PROFILE=ps_6_0"), std::string::npos);

    const auto shaderArtifact = NLS::Render::LoadShaderArtifact(mainAsset->artifactPath);
    ASSERT_TRUE(shaderArtifact.has_value());
    EXPECT_TRUE(std::any_of(
        shaderArtifact->stages.begin(),
        shaderArtifact->stages.end(),
        [](const NLS::Render::ShaderArtifactStage& stage)
        {
            return stage.stage == NLS::Render::ShaderCompilationStage::Vertex &&
                stage.targetPlatform == NLS::Render::ShaderTargetPlatform::DXIL &&
                stage.output.status == NLS::Render::ShaderCompilationStatus::Succeeded &&
                !stage.output.bytecode.empty();
        }));
    EXPECT_TRUE(std::any_of(
        shaderArtifact->stages.begin(),
        shaderArtifact->stages.end(),
        [](const NLS::Render::ShaderArtifactStage& stage)
        {
            return stage.stage == NLS::Render::ShaderCompilationStage::Pixel &&
                stage.targetPlatform == NLS::Render::ShaderTargetPlatform::DXIL &&
                stage.output.status == NLS::Render::ShaderCompilationStatus::Succeeded &&
                !stage.output.bytecode.empty();
        }));

    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Shaders/HeroSurface.shader", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    EXPECT_EQ(manifest->sourceAssetId, sourceId);
    EXPECT_EQ(manifest->importerId, "shader");
    EXPECT_EQ(manifest->primarySubAssetKey, "shader:HeroSurface");
    ASSERT_NE(manifest->FindSubAsset("shader:HeroSurface"), nullptr);
    EXPECT_EQ(manifest->FindSubAsset("shader:HeroSurface")->artifactPath.find("Library/Artifacts/"), 0u);
    EXPECT_FALSE(std::filesystem::path(manifest->FindSubAsset("shader:HeroSurface")->artifactPath).is_absolute());
    EXPECT_TRUE(std::any_of(
        manifest->dependencies.begin(),
        manifest->dependencies.end(),
        [](const AssetDependencyRecord& dependency)
        {
            return dependency.kind == AssetDependencyKind::BuildTarget &&
                dependency.value == "editor";
        }));
    EXPECT_TRUE(std::any_of(
        manifest->dependencies.begin(),
        manifest->dependencies.end(),
        [](const AssetDependencyRecord& dependency)
        {
            return dependency.kind == AssetDependencyKind::PostprocessorVersion &&
                dependency.value == "shader-compiler-toolchain" &&
                !dependency.hashOrVersion.empty();
        }));

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    const auto* record = artifactDatabase.Find(sourceId, "shader:HeroSurface", "editor");
    ASSERT_NE(record, nullptr);
    EXPECT_EQ(record->sourcePath, "Assets/Shaders/HeroSurface.shader");
    EXPECT_EQ(record->artifactType, ArtifactType::Shader);
    EXPECT_EQ(record->loaderId, "shader");
    EXPECT_EQ(record->artifactPath, std::filesystem::path(mainAsset->artifactPath).lexically_relative(root).generic_string());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ShaderArtifactManifestCurrentRejectsMissingCompilerToolchainDependency)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "Shader artifact import success requires an executable DXC compiler.";

    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Shaders" / "ToolchainFreshness.shader",
        R"(Shader "Tests/ToolchainFreshness"
{
    SubShader
    {
        Pass
        {
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
})");

    const auto importerRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(importerRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/ToolchainFreshness.shader", importerRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Shaders/ToolchainFreshness.shader", false, importerRoots));

    RemovePersistedArtifactDependency(
        root,
        ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Shaders/ToolchainFreshness.shader", importerRoots)),
        NLS::Core::AssetDependencyKind::PostprocessorVersion,
        "shader-compiler-toolchain");

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Close(importerRoots));
    const auto restartedRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(restartedRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Shaders/ToolchainFreshness.shader", false, restartedRoots));

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Close(restartedRoots));
    std::error_code cleanupError;
    std::filesystem::remove_all(root, cleanupError);
}

TEST(AssetDatabaseTests, ShaderLabImportWritesMultiCompileAndMaterialFeatureVariants)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "ShaderLab import success requires an executable DXC compiler.";

    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Shaders" / "KeywordCombo.shader",
        R"(Shader "Tests/KeywordCombo"
{
    SubShader
    {
        Pass
        {
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            #pragma shader_feature _ALPHATEST_ON
            #pragma multi_compile _ MAIN_LIGHT_SHADOWS
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target
            {
                float4 color = float4(1, 1, 1, 1);
            #if defined(_ALPHATEST_ON)
                color.r = 0.5;
            #endif
            #if defined(MAIN_LIGHT_SHADOWS)
                color.g = 0.25;
            #endif
                return color;
            }
            ENDHLSL
        }
    }
}
)");

    const auto database = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(database));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/KeywordCombo.shader", database));

    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Shaders/KeywordCombo.shader", database);
    ASSERT_TRUE(manifest.has_value());
    const auto* shaderArtifact = manifest->FindPrimaryArtifact();
    ASSERT_NE(shaderArtifact, nullptr);
    const auto artifact = NLS::Render::LoadShaderArtifact(root / shaderArtifact->artifactPath);
    ASSERT_TRUE(artifact.has_value());

    NLS::Render::ShaderLabKeywordSet combination;
    combination.Enable("MAIN_LIGHT_SHADOWS");
    const auto multiCompileHash = combination.Hash();
    NLS::Render::ShaderLabKeywordSet materialFeature;
    materialFeature.Enable("_ALPHATEST_ON");
    const auto materialFeatureHash = materialFeature.Hash();

    const auto hasMultiCompilePixelStage = std::any_of(
        artifact->stages.begin(),
        artifact->stages.end(),
        [multiCompileHash](const NLS::Render::ShaderArtifactStage& stage)
        {
            return stage.stage == NLS::Render::ShaderCompilationStage::Pixel &&
                stage.targetPlatform == NLS::Render::ShaderTargetPlatform::DXIL &&
                stage.keywordHash == multiCompileHash &&
                stage.output.status == NLS::Render::ShaderCompilationStatus::Succeeded;
        });
    EXPECT_TRUE(hasMultiCompilePixelStage);

    const auto hasMaterialFeaturePixelStage = std::any_of(
        artifact->stages.begin(),
        artifact->stages.end(),
        [materialFeatureHash](const NLS::Render::ShaderArtifactStage& stage)
        {
            return stage.stage == NLS::Render::ShaderCompilationStage::Pixel &&
                stage.keywordHash == materialFeatureHash;
        });
    EXPECT_TRUE(hasMaterialFeaturePixelStage);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ShaderLabImportReflectionIncludesVariantOnlyResources)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "ShaderLab import success requires an executable DXC compiler.";

    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Shaders" / "KeywordResource.shader",
        R"(Shader "Tests/KeywordResource"
{
    SubShader
    {
        Pass
        {
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            #pragma multi_compile _ MAIN_LIGHT_SHADOWS

            struct Attributes { float3 positionOS : POSITION; };
            struct Varyings { float4 positionCS : SV_POSITION; };

            Texture2D _BaseMap : register(t0, space2);
            SamplerState sampler_BaseMap : register(s0, space2);

            #if defined(MAIN_LIGHT_SHADOWS)
            Texture2D _ShadowMap : register(t1, space2);
            SamplerState sampler_ShadowMap : register(s1, space2);
            #endif

            Varyings VSMain(Attributes input)
            {
                Varyings output;
                output.positionCS = float4(input.positionOS, 1.0);
                return output;
            }

            float4 PSMain(Varyings input) : SV_Target
            {
                float4 color = _BaseMap.Sample(sampler_BaseMap, float2(0.0, 0.0));
            #if defined(MAIN_LIGHT_SHADOWS)
                color *= _ShadowMap.Sample(sampler_ShadowMap, float2(0.0, 0.0));
            #endif
                return color;
            }
            ENDHLSL
        }
    }
}
)");

    const auto database = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(database));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/KeywordResource.shader", database));

    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Shaders/KeywordResource.shader", database);
    ASSERT_TRUE(manifest.has_value());
    const auto* shaderArtifact = manifest->FindPrimaryArtifact();
    ASSERT_NE(shaderArtifact, nullptr);
    const auto artifact = NLS::Render::LoadShaderArtifact(root / shaderArtifact->artifactPath);
    ASSERT_TRUE(artifact.has_value());

    const auto hasTexture =
        [](const NLS::Render::ShaderReflection& reflection,const std::string& name)
    {
        return std::any_of(
            reflection.properties.begin(),
            reflection.properties.end(),
            [&name](const NLS::Render::ShaderPropertyDesc& property)
            {
                return property.name == name;
            });
    };

    EXPECT_TRUE(hasTexture(artifact->reflection,"_BaseMap"));
    EXPECT_FALSE(hasTexture(artifact->reflection,"_ShadowMap"));

    NLS::Render::ShaderLabKeywordSet shadows;
    shadows.Enable("MAIN_LIGHT_SHADOWS");
    const auto shadowKeywordHash = shadows.Hash();
    const auto variant=std::find_if(artifact->variantReflections.begin(),artifact->variantReflections.end(),[&](const auto& layout)
        {return layout.keywordHash==shadowKeywordHash && layout.targetPlatform==NLS::Render::ShaderTargetPlatform::DXIL;});
    ASSERT_NE(variant,artifact->variantReflections.end());
    EXPECT_TRUE(hasTexture(variant->reflection,"_ShadowMap"));
    EXPECT_TRUE(std::any_of(
        artifact->stages.begin(),
        artifact->stages.end(),
        [shadowKeywordHash](const NLS::Render::ShaderArtifactStage& stage)
        {
            return stage.stage == NLS::Render::ShaderCompilationStage::Pixel &&
                stage.targetPlatform == NLS::Render::ShaderTargetPlatform::DXIL &&
                stage.keywordHash == shadowKeywordHash &&
                stage.output.status == NLS::Render::ShaderCompilationStatus::Succeeded;
        }));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ShaderLabImportWritesLightModePassSubAssets)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "ShaderLab artifact import success requires an executable DXC compiler.";

    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Shaders" / "MultiPass.shader",
        R"(Shader "Tests/MultiPass"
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
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
        Pass
        {
            Name "DepthOnly"
            Tags { "LightMode" = "DepthOnly" }
            ZWrite On
            ZTest LessEqual
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
})");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/MultiPass.shader", databaseRoots));

    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Shaders/MultiPass.shader", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    EXPECT_EQ(manifest->primarySubAssetKey, "shader:MultiPass");
    ASSERT_NE(manifest->FindSubAsset("shader:MultiPass"), nullptr);
    const auto* depthOnly = manifest->FindSubAsset("shader:MultiPass/DepthOnly#1");
    ASSERT_NE(depthOnly, nullptr);
    EXPECT_EQ(depthOnly->artifactType, NLS::Core::ArtifactType::Shader);
    EXPECT_EQ(depthOnly->artifactPath.find("Library/Artifacts/"), 0u);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ShaderLabImportDisambiguatesDuplicateLightModePassSubAssets)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "ShaderLab artifact import success requires an executable DXC compiler.";

    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Shaders" / "DuplicateForward.shader",
        R"(Shader "Tests/DuplicateForward"
{
    SubShader
    {
        Pass
        {
            Name "ForwardOpaque"
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 0, 0, 1); }
            ENDHLSL
        }
        Pass
        {
            Name "ForwardAlphaTest"
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(0, 1, 0, 1); }
            ENDHLSL
        }
    }
})");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/DuplicateForward.shader", databaseRoots))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));

    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Shaders/DuplicateForward.shader", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    EXPECT_NE(manifest->FindSubAsset("shader:DuplicateForward"), nullptr);
    EXPECT_NE(manifest->FindSubAsset("shader:DuplicateForward/ForwardAlphaTest#1"), nullptr);
    EXPECT_EQ(manifest->subAssets.size(), 2u);

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Close(databaseRoots));
    std::error_code cleanupError;
    std::filesystem::remove_all(root, cleanupError);
}

TEST(AssetDatabaseTests, ShaderLabImportGeneratedSourcePathIncludesAssetPathToAvoidSameStemCollisions)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "ShaderLab artifact import success requires an executable DXC compiler.";

    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto shaderSource = [](const char* name, const char* red)
    {
        std::ostringstream stream;
        stream << "Shader \"Tests/" << name << R"("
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
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4()" << red << R"(, 0, 0, 1); }
            ENDHLSL
        }
    }
})";
        return stream.str();
    };

    WriteTextFile(root / "Assets" / "Shaders" / "A" / "Foo.shader", shaderSource("A/Foo", "0.25"));
    WriteTextFile(root / "Assets" / "Shaders" / "B" / "Foo.shader", shaderSource("B/Foo", "0.75"));

    const auto database = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(database));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/A/Foo.shader", database));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/B/Foo.shader", database));

    const auto shaderCacheRoot = root / "Library" / "ShaderCache" / "Cook";
    std::vector<std::filesystem::path> generatedFooSources;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(shaderCacheRoot))
    {
        if (!entry.is_regular_file())
            continue;
        if (entry.path().extension() == ".hlsl")
            generatedFooSources.push_back(entry.path());
    }

    ASSERT_GE(generatedFooSources.size(), 2u);
    std::unordered_set<std::string> generatedNames;
    bool foundA = false;
    bool foundB = false;
    for (const auto& generatedPath : generatedFooSources)
    {
        generatedNames.insert(generatedPath.generic_string());
        const auto generatedText = ReadTextFile(generatedPath);
        foundA = foundA || generatedText.find("Assets/Shaders/A/Foo.shader") != std::string::npos;
        foundB = foundB || generatedText.find("Assets/Shaders/B/Foo.shader") != std::string::npos;
    }

    EXPECT_EQ(generatedNames.size(), generatedFooSources.size());
    EXPECT_TRUE(foundA);
    EXPECT_TRUE(foundB);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ShaderArtifactRoundTripsDependencyPathsWithSemicolons)
{
    NLS::Render::ShaderArtifact artifact;
    artifact.sourcePath = "Assets/Shaders/HeroSurface.hlsl";
    artifact.subAssetKey = "shader:HeroSurface";

    NLS::Render::ShaderArtifactStage stage;
    stage.stage = NLS::Render::ShaderCompilationStage::Pixel;
    stage.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
    stage.entryPoint = "PSMain";
    stage.targetProfile = "ps_6_0";
    stage.output.status = NLS::Render::ShaderCompilationStatus::Succeeded;
    stage.output.bytecode = {1u, 2u, 3u, 4u};
    stage.output.dependencyPaths = {
        "C:/Project/Assets/Shaders/Shared;Lighting.hlsli",
        "C:/Project/Assets/Shaders/Common.hlsli"
    };
    artifact.stages.push_back(std::move(stage));

    const auto serialized = NLS::Render::SerializeShaderArtifact(artifact);
    const auto restored = NLS::Render::DeserializeShaderArtifact(serialized);
    ASSERT_TRUE(restored.has_value());
    ASSERT_EQ(restored->stages.size(), 1u);
    EXPECT_EQ(restored->stages.front().output.dependencyPaths, artifact.stages.front().output.dependencyPaths);
}

TEST(AssetDatabaseTests, StartupPreimportPlanIncludesShaderSourceAssetsAndSkipsWarmShaderArtifacts)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "Warm shader artifact preimport requires an executable DXC compiler.";

    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Shaders" / "Warmup.shader",
        R"(Shader "Tests/Warmup"
{
    SubShader
    {
        Pass
        {
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
})");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    AssetPreimportScheduler scheduler;
    auto coldPlan = scheduler.BuildPlan(databaseRoots, AssetPreimportReason::EditorStartup);
    EXPECT_NE(
        std::find(coldPlan.assetPaths.begin(), coldPlan.assetPaths.end(), "Assets/Shaders/Warmup.shader"),
        coldPlan.assetPaths.end());

    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup));
    auto warmPlan = scheduler.BuildPlan(databaseRoots, AssetPreimportReason::EditorStartup);
    EXPECT_EQ(
        std::find(warmPlan.assetPaths.begin(), warmPlan.assetPaths.end(), "Assets/Shaders/Warmup.shader"),
        warmPlan.assetPaths.end());
    AssetPreimportRequest forcedWarmRequest;
    forcedWarmRequest.reason = AssetPreimportReason::EditorStartup;
    forcedWarmRequest.forceRebuildAll = true;
    const auto forcedWarmPlan = scheduler.BuildPlan(databaseRoots, forcedWarmRequest);
    EXPECT_NE(
        std::find(
            forcedWarmPlan.assetPaths.begin(),
            forcedWarmPlan.assetPaths.end(),
            "Assets/Shaders/Warmup.shader"),
        forcedWarmPlan.assetPaths.end())
        << "Explicit prewarm must rebuild current artifacts when forced.";

    WriteTextFile(
        root / "Assets" / "Shaders" / "Warmup.shader",
        R"(Shader "Tests/Warmup"
{
    SubShader
    {
        Pass
        {
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(1, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(0, 1, 0, 1); }
            ENDHLSL
        }
    }
})");
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    auto changedPlan = scheduler.BuildPlan(databaseRoots, {AssetPreimportReason::FileWatcherChanged, {root / "Assets" / "Shaders" / "Warmup.shader"}});
    EXPECT_NE(
        std::find(changedPlan.assetPaths.begin(), changedPlan.assetPaths.end(), "Assets/Shaders/Warmup.shader"),
        changedPlan.assetPaths.end());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, StartupPreimportPlanReimportsShaderArtifactsWithoutUsableStages)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Shaders" / "Broken.shader", R"(Shader "Tests/Broken"
{
    SubShader
    {
        Pass
        {
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            float4 NotAnEntry() : SV_Target { return 0; }
            ENDHLSL
        }
    }
})");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/Broken.shader", databaseRoots));
    const auto sourceRecord = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Shaders/Broken.shader", databaseRoots);
    ASSERT_TRUE(sourceRecord.has_value());
    EXPECT_TRUE(sourceRecord->artifactPath.empty());
    EXPECT_FALSE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Shaders/Broken.shader", databaseRoots).has_value());

    AssetPreimportScheduler scheduler;
    auto plan = scheduler.BuildPlan(databaseRoots, AssetPreimportReason::EditorStartup);
    EXPECT_NE(
        std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Shaders/Broken.shader"),
        plan.assetPaths.end());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ShaderLabParseFailureDoesNotPublishFailedArtifactOrFallbackCompileWholeShaderSource)
{
    using namespace NLS::Editor;

    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "ShaderLab import success requires an executable DXC compiler.";

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Shaders" / "Malformed.shader", R"(Shader "Tests/Malformed"
{
    SubShader
    {
        Pass
        {
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            struct Attributes { float3 positionOS : POSITION; };
            struct Varyings { float4 positionCS : SV_POSITION; };
            Varyings VSMain(Attributes input)
            {
                Varyings output;
                output.positionCS = float4(input.positionOS, 1);
                return output;
            }
            float4 PSMain(Varyings input) : SV_Target0 { return 1.xxxx; }
            ENDHLSL
        }
    }
})");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/Malformed.shader", databaseRoots));

    const auto previousMainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Shaders/Malformed.shader", databaseRoots);
    ASSERT_TRUE(previousMainAsset.has_value());
    const auto previousArtifactPath = previousMainAsset->artifactPath;

    WriteTextFile(root / "Assets" / "Shaders" / "Malformed.shader", R"(Shader "Tests/Malformed"
{
    SubShader
    {
        Pass
        {
            HLSLPROGRAM
            float4 PSMain() : SV_Target0 { return 1.xxxx; }
        }
    }
})");

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/Malformed.shader", databaseRoots));

    const auto mainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Shaders/Malformed.shader", databaseRoots);
    ASSERT_TRUE(mainAsset.has_value());
    EXPECT_EQ(mainAsset->artifactPath, previousArtifactPath);
    const auto artifact = NLS::Render::LoadShaderArtifact(mainAsset->artifactPath);
    ASSERT_TRUE(artifact.has_value());
    EXPECT_TRUE(NLS::Render::HasUsableShaderArtifactStage(*artifact));
    const auto diagnostics = NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots);
    const auto foundMissingEndHlsl = std::find_if(
        diagnostics.begin(),
        diagnostics.end(),
        [](const NLS::Core::AssetDiagnostic& diagnostic)
        {
            return diagnostic.message.find("missing ENDHLSL") != std::string::npos;
        });
    EXPECT_NE(foundMissingEndHlsl, diagnostics.end());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ShaderLabImportUsesFirstLightModePassWhenForwardIsMissing)
{
    using namespace NLS::Editor;

    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "ShaderLab import success requires an executable DXC compiler.";

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Shaders" / "DepthOnly.shader", R"(Shader "Tests/DepthOnly"
{
    SubShader
    {
        Pass
        {
            Name "DepthOnly"
            Tags { "LightMode" = "DepthOnly" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
})");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/DepthOnly.shader", databaseRoots));

    const auto mainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Shaders/DepthOnly.shader", databaseRoots);
    ASSERT_TRUE(mainAsset.has_value());
    const auto artifact = NLS::Render::LoadShaderArtifact(mainAsset->artifactPath);
    ASSERT_TRUE(artifact.has_value());
    EXPECT_TRUE(NLS::Render::HasUsableShaderArtifactStage(*artifact));
    ASSERT_TRUE(artifact->shaderLabPassState.has_value());
    EXPECT_TRUE(artifact->shaderLabPassState->depthWrite);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, StartupPreimportPlanReimportsShaderArtifactsMissingEditorStages)
{
    using namespace NLS::Editor;

    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "ShaderLab import success requires an executable DXC compiler.";

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Shaders" / "LegacyWarm.shader",
        R"(Shader "Tests/LegacyWarm"
{
    SubShader
    {
        Pass
        {
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
})");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Shaders/LegacyWarm.shader", databaseRoots));

    const auto mainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Shaders/LegacyWarm.shader", databaseRoots);
    ASSERT_TRUE(mainAsset.has_value());
    auto shaderArtifact = NLS::Render::LoadShaderArtifact(mainAsset->artifactPath);
    ASSERT_TRUE(shaderArtifact.has_value());
    shaderArtifact->stages.erase(
        std::remove_if(
            shaderArtifact->stages.begin(),
            shaderArtifact->stages.end(),
            [](const NLS::Render::ShaderArtifactStage& stage)
            {
                return stage.targetPlatform == NLS::Render::ShaderTargetPlatform::DXIL;
            }),
        shaderArtifact->stages.end());
    const auto serializedShaderArtifact = NLS::Render::SerializeShaderArtifact(*shaderArtifact);
    WriteTextFile(
        mainAsset->artifactPath,
        std::string(serializedShaderArtifact.begin(), serializedShaderArtifact.end()));

    AssetPreimportScheduler scheduler;
    auto plan = scheduler.BuildPlan(databaseRoots, AssetPreimportReason::EditorStartup);
    EXPECT_NE(
        std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Shaders/LegacyWarm.shader"),
        plan.assetPaths.end());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactDatabaseKeepsConcurrentManifestRecords)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "HeroA.gltf", R"({"asset":{"version":"2.0"}})");
    WriteTextFile(root / "Assets" / "Models" / "HeroB.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto heroAId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroA.gltf", databaseRoots));
    const auto heroBId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroB.gltf", databaseRoots));
    ASSERT_TRUE(heroAId.IsValid());
    ASSERT_TRUE(heroBId.IsValid());

    ArtifactManifest heroA;
    heroA.sourceAssetId = heroAId;
    heroA.importerId = "scene-model";
    heroA.targetPlatform = "editor";
    heroA.primarySubAssetKey = "model:HeroA";
    heroA.subAssets.push_back(MakeArtifact(heroAId, "model:HeroA", ArtifactType::Model, "model"));

    ArtifactManifest heroB;
    heroB.sourceAssetId = heroBId;
    heroB.importerId = "scene-model";
    heroB.targetPlatform = "editor";
    heroB.primarySubAssetKey = "model:HeroB";
    heroB.subAssets.push_back(MakeArtifact(heroBId, "model:HeroB", ArtifactType::Model, "model"));

    auto first = std::async(std::launch::async, [&databaseRoots, heroA]()
                            { NLS::Editor::AssetDatabase::AddArtifactManifest(heroA, databaseRoots); });
    auto second = std::async(std::launch::async, [&databaseRoots, heroB]()
                             { NLS::Editor::AssetDatabase::AddArtifactManifest(heroB, databaseRoots); });
    first.get();
    second.get();

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    EXPECT_NE(artifactDatabase.Find(heroAId, "model:HeroA", "editor"), nullptr);
    EXPECT_NE(artifactDatabase.Find(heroBId, "model:HeroB", "editor"), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactDatabaseBatchUpsertsDoNotReloadCentralIndexPerManifest)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "HeroA.gltf", R"({"asset":{"version":"2.0"}})");
    WriteTextFile(root / "Assets" / "Models" / "HeroB.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto heroAId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroA.gltf", databaseRoots));
    const auto heroBId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroB.gltf", databaseRoots));

    ArtifactManifest heroA;
    heroA.sourceAssetId = heroAId;
    heroA.importerId = "scene-model";
    heroA.targetPlatform = "editor";
    heroA.primarySubAssetKey = "model:HeroA";
    heroA.subAssets.push_back(MakeArtifact(heroAId, "model:HeroA", ArtifactType::Model, "model"));

    ArtifactManifest heroB;
    heroB.sourceAssetId = heroBId;
    heroB.importerId = "scene-model";
    heroB.targetPlatform = "editor";
    heroB.primarySubAssetKey = "model:HeroB";
    heroB.subAssets.push_back(MakeArtifact(heroBId, "model:HeroB", ArtifactType::Model, "model"));

    NLS::Editor::AssetDatabase::AddArtifactManifest(heroA, databaseRoots);
    WriteTextFile(root / "Library" / "ArtifactDB", "corrupted central index\n");
    NLS::Editor::AssetDatabase::AddArtifactManifest(heroB, databaseRoots);

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    EXPECT_NE(artifactDatabase.Find(heroAId, "model:HeroA", "editor"), nullptr);
    EXPECT_NE(artifactDatabase.Find(heroBId, "model:HeroB", "editor"), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactDatabaseBatchUpsertsFlushCentralIndexOnceOnStopAssetEditing)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "HeroA.gltf", R"({"asset":{"version":"2.0"}})");
    WriteTextFile(root / "Assets" / "Models" / "HeroB.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto heroAId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroA.gltf", databaseRoots));
    const auto heroBId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroB.gltf", databaseRoots));

    ArtifactManifest heroA;
    heroA.sourceAssetId = heroAId;
    heroA.importerId = "scene-model";
    heroA.targetPlatform = "editor";
    heroA.primarySubAssetKey = "model:HeroA";
    heroA.subAssets.push_back(MakeArtifact(heroAId, "model:HeroA", ArtifactType::Model, "model"));

    ArtifactManifest heroB;
    heroB.sourceAssetId = heroBId;
    heroB.importerId = "scene-model";
    heroB.targetPlatform = "editor";
    heroB.primarySubAssetKey = "model:HeroB";
    heroB.subAssets.push_back(MakeArtifact(heroBId, "model:HeroB", ArtifactType::Model, "model"));

    NLS::Editor::AssetDatabase::StartAssetEditing(databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(heroA, databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(heroB, databaseRoots);
    EXPECT_FALSE(std::filesystem::exists(root / "Library" / "ArtifactDB"));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::StopAssetEditing(databaseRoots));

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    EXPECT_NE(artifactDatabase.Find(heroAId, "model:HeroA", "editor"), nullptr);
    EXPECT_NE(artifactDatabase.Find(heroBId, "model:HeroB", "editor"), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, AutoImportedTextureManifestSurvivesDeferredArtifactDatabaseFlush)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "ShaderLab import success requires an executable DXC compiler.";

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Engine" / "Shaders" / "ShaderLab" / "StandardPBR.shader",
        R"(
Shader "Nullus/StandardPBR"
{
    Properties
    {
        _BaseColor("Base Color", Color) = (1, 1, 1, 1)
    }

    SubShader
    {
        Pass
        {
            Name "Forward"
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
}
)");
    WriteBinaryFile(root / "Assets" / "Textures" / "AutoAlbedo.png", TinyPng());
    WriteTextFile(root / "Assets" / "Models" / "AutoTextureHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "images": [
                { "uri": "../Textures/AutoAlbedo.png", "mimeType": "image/png" }
            ],
            "textures": [
                { "source": 0 }
            ],
            "materials": [
                {
                    "name": "Body",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "meshes": [{ "name": "BodyMesh", "primitives": [{ "attributes": {}, "material": 0 }] }],
            "nodes": [{ "name": "Root", "mesh": 0 }]
        })");

    const auto database = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(database));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", database));

    const auto modelId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/AutoTextureHero.gltf", database));
    ASSERT_TRUE(modelId.IsValid());
    ArtifactManifest dirtyModelManifest;
    dirtyModelManifest.sourceAssetId = modelId;
    dirtyModelManifest.importerId = "scene-model";
    dirtyModelManifest.targetPlatform = "editor";
    dirtyModelManifest.primarySubAssetKey = "model:Dirty";
    dirtyModelManifest.subAssets.push_back(MakeArtifact(modelId, "model:Dirty", ArtifactType::Model, "model"));

    auto textureMeta = AssetMeta::Load(root / "Assets" / "Textures" / "AutoAlbedo.png.meta")
        .value_or(AssetMeta::CreateForAsset(root / "Assets" / "Textures" / "AutoAlbedo.png"));
    textureMeta.assetType = AssetType::Texture;
    textureMeta.importerId = "texture";
    ASSERT_TRUE(textureMeta.Save(root / "Assets" / "Textures" / "AutoAlbedo.png.meta"));

    auto modelMeta = AssetMeta::Load(root / "Assets" / "Models" / "AutoTextureHero.gltf.meta");
    ASSERT_TRUE(modelMeta.has_value());
    ModelTextureResolutionSettings settings;
    settings.autoImportMissingTextureFiles = true;
    StoreModelTextureResolutionSettings(*modelMeta, settings);
    ASSERT_TRUE(modelMeta->Save(root / "Assets" / "Models" / "AutoTextureHero.gltf.meta"));

    NLS::Editor::AssetDatabase::StartAssetEditing(database);
    NLS::Editor::AssetDatabase::AddArtifactManifest(dirtyModelManifest, database);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/AutoTextureHero.gltf", database));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::StopAssetEditing(database)) << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(database));

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    EXPECT_NE(artifactDatabase.Find(modelId, "prefab:AutoTextureHero", "editor"), nullptr);
    EXPECT_NE(artifactDatabase.Find(textureMeta.id, "texture:main", TextureArtifactTargetPlatformForTest()), nullptr)
        << "Facade-level ArtifactDB cache flush must not overwrite auto-imported dependency manifests.";

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseNamespaceTests, FreeFunctionsDriveImportAndTwoPhase
)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto texturePath = root / "Assets" / "Textures" / "Icon.png";
    const auto uiPath = root / "Assets" / "UI" / "Panel.nxml";
    WriteBinaryFile(texturePath, TinyPng());
    auto textureMeta = AssetMeta::CreateForAsset(texturePath);
    ASSERT_TRUE(textureMeta.Save(GetAssetMetaPath(texturePath)));
    WriteTextFile(uiPath,
        "<VisualElement name=\"Panel\"><Image><texture asset-id=\"" +
        textureMeta.id.ToString() + "\" sub-asset-key=\"texture:main\" /></Image></VisualElement>");

    EXPECT_FALSE(AssetDatabase::IsInitialized());
    EXPECT_FALSE(AssetDatabase::ImportAsset("Assets/UI/Panel.nxml"));
    ASSERT_TRUE(AssetDatabase::Initialize(MakeProjectEditorAssetRoots(root)));
    EXPECT_TRUE(AssetDatabase::IsInitialized());

    AssetDatabase::PreparedAssetImport prepared;
    ASSERT_TRUE(AssetDatabase::PrepareAssetImport("Assets/UI/Panel.nxml", prepared));
    EXPECT_FALSE(AssetDatabase::GetArtifactManifestForAssetPath("Assets/UI/Panel.nxml").has_value())
        << "Prepared imports must not publish before commit.";
    ASSERT_TRUE(AssetDatabase::AbortPreparedAssetImport(prepared));
    EXPECT_FALSE(AssetDatabase::GetArtifactManifestForAssetPath("Assets/UI/Panel.nxml").has_value());

    ASSERT_TRUE(AssetDatabase::PrepareAssetImport("Assets/UI/Panel.nxml", prepared));
    ASSERT_TRUE(AssetDatabase::CommitPreparedAssetImport(prepared));
    EXPECT_TRUE(AssetDatabase::GetArtifactManifestForAssetPath("Assets/UI/Panel.nxml").has_value());
    EXPECT_TRUE(AssetDatabase::Refresh());

    AssetDatabase::Shutdown();
    EXPECT_FALSE(AssetDatabase::IsInitialized());
    EXPECT_FALSE(AssetDatabase::ImportAsset("Assets/UI/Panel.nxml"));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseNamespaceTests, ExplicitMountsKeepTheCurrentProjectAndPendingWorkIsolated)
{
    using namespace NLS::Editor;
    const auto root = MakeAssetDatabaseRoot();
    const auto other = MakeAssetDatabaseRoot();
    const auto first = MakeProjectEditorAssetRoots(root);
    const auto second = MakeProjectEditorAssetRoots(other);
    const std::string path = "Assets/Textures/Icon.png";
    WriteBinaryFile(root / path, TinyPng());
    WriteBinaryFile(other / path, TinyPng());
    AssetDatabase::Shutdown();
    EXPECT_FALSE(AssetDatabase::Initialize({}));
    EXPECT_FALSE(AssetDatabase::IsInitialized());
    ASSERT_TRUE(AssetDatabase::Initialize(first));
    AssetDatabase::PreparedAssetImport prepared;
    ASSERT_TRUE(AssetDatabase::PrepareAssetImport(path, prepared));
    EXPECT_FALSE(AssetDatabase::Close(first));
    ASSERT_TRUE(AssetDatabase::Refresh(second));
    ASSERT_TRUE(AssetDatabase::ImportAsset(path, second));
    EXPECT_FALSE(AssetDatabase::GetArtifactManifestForAssetPath(path));
    EXPECT_FALSE(AssetDatabase::Initialize({}));
    EXPECT_TRUE(AssetDatabase::IsInitialized());
    EXPECT_FALSE(AssetDatabase::IsInitialized(std::vector<EditorAssetRoot>{}));
    EXPECT_FALSE(AssetDatabase::IsInitialized(first, AssetDatabaseAccessMode::Runtime));
    EXPECT_FALSE(AssetDatabase::Refresh(first, AssetDatabaseAccessMode::Runtime));
    ASSERT_TRUE(AssetDatabase::Initialize(second));
    EXPECT_FALSE(AssetDatabase::CommitPreparedAssetImport(prepared));
    auto alias = first;
    alias.front().path = root / "." / "Assets";
    ASSERT_TRUE(AssetDatabase::CommitPreparedAssetImport(prepared, alias));
    const auto a = AssetDatabase::GetArtifactManifestForAssetPath(path, first);
    const auto b = AssetDatabase::GetArtifactManifestForAssetPath(path);
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    EXPECT_NE(a->sourceAssetId, b->sourceAssetId);
    alias.front().readOnly = true;
    EXPECT_FALSE(AssetDatabase::IsInitialized(alias));
    alias = first;
    alias.front().identityNamespace = "other";
    EXPECT_FALSE(AssetDatabase::IsInitialized(alias));
    AssetDatabase::Shutdown();
    EXPECT_FALSE(AssetDatabase::IsInitialized(first));
    EXPECT_FALSE(AssetDatabase::IsInitialized(second));
    std::filesystem::remove_all(root);
    std::filesystem::remove_all(other);
}

TEST(AssetDatabaseTests, FailedPreparationDoesNotDeferTheNextImport)
{
    using namespace NLS::Editor;
    const auto root = MakeAssetDatabaseRoot();
    const auto path = root / "Assets" / "Textures" / "Icon.png";
    WriteTextFile(path, "invalid texture");
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    AssetDatabase::PreparedAssetImport handle;
    EXPECT_FALSE(NLS::Editor::AssetDatabase::PrepareAssetImport("Assets/Textures/Icon.png", handle, databaseRoots));
    EXPECT_FALSE(handle.prepared);
    WriteBinaryFile(path, TinyPng());
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Textures/Icon.png", databaseRoots));
    const auto observerRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(observerRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Textures/Icon.png", observerRoots).has_value());
    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, NestedAbortPreservesOuterWorkAndRejectsForeignOrConsumedHandles)
{
    using namespace NLS::Editor;
    const auto root = MakeAssetDatabaseRoot();
    const auto otherRoot = MakeAssetDatabaseRoot();
    const std::string outerPath = "Assets/Textures/Outer.png";
    const std::string innerPath = "Assets/Textures/Inner.png";
    WriteBinaryFile(root / outerPath, TinyPng());
    WriteBinaryFile(root / innerPath, TinyPng());
    WriteBinaryFile(otherRoot / outerPath, TinyPng());
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    const auto otherRoots = NLS::Editor::MakeEditorAssetRoots({otherRoot});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(otherRoots));
    AssetDatabase::PreparedAssetImport outer;
    AssetDatabase::PreparedAssetImport inner;
    AssetDatabase::PreparedAssetImport foreign;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::PrepareAssetImport(outerPath, outer, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::PrepareAssetImport(outerPath, foreign, otherRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::CommitPreparedAssetImport(foreign, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::AbortPreparedAssetImport(outer, otherRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::AbortPreparedAssetImport(foreign, otherRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::PrepareAssetImport(innerPath, inner, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::CommitPreparedAssetImport(outer, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(databaseRoots));
    auto stale = inner;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::AbortPreparedAssetImport(inner, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::PrepareAssetImport(innerPath, inner, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::CommitPreparedAssetImport(stale, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::AbortPreparedAssetImport(inner, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::CommitPreparedAssetImport(outer, databaseRoots));
    const auto observerRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(observerRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(outerPath, observerRoots).has_value());
    EXPECT_FALSE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(innerPath, observerRoots).has_value());
    std::filesystem::remove_all(root);
    std::filesystem::remove_all(otherRoot);
}

TEST(AssetDatabaseTests, PrepareCommitPublishesOnlyOnCommit)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto texturePath = root / "Assets" / "Textures" / "Icon.png";
    const auto uiPath = root / "Assets" / "UI" / "Panel.nxml";
    WriteBinaryFile(texturePath, TinyPng());
    auto textureMeta = AssetMeta::CreateForAsset(texturePath);
    ASSERT_TRUE(textureMeta.Save(GetAssetMetaPath(texturePath)));
    WriteTextFile(uiPath,
        "<VisualElement name=\"Panel\"><Image><texture asset-id=\"" +
        textureMeta.id.ToString() + "\" sub-asset-key=\"texture:main\" /></Image></VisualElement>");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    AssetDatabase::PreparedAssetImport prepared;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::PrepareAssetImport("Assets/UI/Panel.nxml", prepared, databaseRoots));
    ASSERT_TRUE(prepared.prepared);

    {
        const auto observerRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(observerRoots));
        EXPECT_FALSE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/UI/Panel.nxml", observerRoots).has_value())
            << "Prepared imports must not publish before commit.";
    }

    ASSERT_TRUE(NLS::Editor::AssetDatabase::CommitPreparedAssetImport(prepared, databaseRoots));
    EXPECT_FALSE(prepared.prepared);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/UI/Panel.nxml", databaseRoots).has_value());
    {
        ImportedAssetDB persisted;
        ASSERT_TRUE(persisted.Load(root / "Library" / "ArtifactDB"));
        const auto persistedManifest = persisted.BuildManifestForSource(
            ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/UI/Panel.nxml", databaseRoots)), "editor");
        ASSERT_TRUE(persistedManifest.has_value());
        EXPECT_NE(persistedManifest->FindPrimaryArtifact(), nullptr);
    }

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, PrepareAbortKeepsPreviouslyPublishedManifest)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto texturePath = root / "Assets" / "Textures" / "Icon.png";
    const auto uiPath = root / "Assets" / "UI" / "Panel.nxml";
    WriteBinaryFile(texturePath, TinyPng());
    auto textureMeta = AssetMeta::CreateForAsset(texturePath);
    ASSERT_TRUE(textureMeta.Save(GetAssetMetaPath(texturePath)));
    const auto writePanel = [&uiPath, &textureMeta](const char* name)
    {
        WriteTextFile(uiPath,
            std::string("<VisualElement name=\"") + name +
            "\"><Image><texture asset-id=\"" + textureMeta.id.ToString() +
            "\" sub-asset-key=\"texture:main\" /></Image></VisualElement>");
    };
    writePanel("PanelV1");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/UI/Panel.nxml", databaseRoots));
    const auto firstManifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/UI/Panel.nxml", databaseRoots);
    ASSERT_TRUE(firstManifest.has_value());
    const auto firstPrimary = firstManifest->FindPrimaryArtifact();
    ASSERT_NE(firstPrimary, nullptr);
    const auto firstHash = firstPrimary->contentHash;

    writePanel("PanelV2LongerName");
    AssetDatabase::PreparedAssetImport prepared;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::PrepareAssetImport("Assets/UI/Panel.nxml", prepared, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::AbortPreparedAssetImport(prepared, databaseRoots));
    EXPECT_FALSE(prepared.prepared);

    const auto preserved = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/UI/Panel.nxml", databaseRoots);
    ASSERT_TRUE(preserved.has_value());
    const auto* preservedPrimary = preserved->FindPrimaryArtifact();
    ASSERT_NE(preservedPrimary, nullptr);
    EXPECT_EQ(preservedPrimary->contentHash, firstHash)
        << "Aborted prepares must keep the previously published manifest.";

    ASSERT_TRUE(NLS::Editor::AssetDatabase::PrepareAssetImport("Assets/UI/Panel.nxml", prepared, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::CommitPreparedAssetImport(prepared, databaseRoots));
    const auto committed = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/UI/Panel.nxml", databaseRoots);
    ASSERT_TRUE(committed.has_value());
    const auto* committedPrimary = committed->FindPrimaryArtifact();
    ASSERT_NE(committedPrimary, nullptr);
    EXPECT_NE(committedPrimary->contentHash, firstHash);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ExternalModelAutoImportedTextureManifestsFlushArtifactDatabaseOnce)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Engine" / "Shaders" / "ShaderLab" / "StandardPBR.shader",
        R"(
Shader "Nullus/StandardPBR"
{
    Properties
    {
        _BaseColor("Base Color", Color) = (1, 1, 1, 1)
    }

    SubShader
    {
        Pass
        {
            Name "Forward"
            Tags { "LightMode" = "Forward" }
            HLSLPROGRAM
            #pragma vertex VSMain
            #pragma fragment PSMain
            float4 VSMain() : SV_Position { return float4(0, 0, 0, 1); }
            float4 PSMain() : SV_Target { return float4(1, 1, 1, 1); }
            ENDHLSL
        }
    }
}
)");
    WriteBinaryFile(root / "Assets" / "Textures" / "AutoAlbedoA.png", TinyPng());
    WriteBinaryFile(root / "Assets" / "Textures" / "AutoAlbedoB.png", TinyPng());
    WriteTextFile(root / "Assets" / "Models" / "BatchTextureHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "images": [
                { "uri": "../Textures/AutoAlbedoA.png", "mimeType": "image/png" },
                { "uri": "../Textures/AutoAlbedoB.png", "mimeType": "image/png" }
            ],
            "textures": [
                { "source": 0 },
                { "source": 1 }
            ],
            "materials": [
                {
                    "name": "BodyA",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                },
                {
                    "name": "BodyB",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 1 }
                    }
                }
            ],
            "scene": 0,
            "scenes": [{ "nodes": [0, 1] }],
            "meshes": [
                { "name": "BodyMeshA", "primitives": [{ "attributes": {}, "material": 0 }] },
                { "name": "BodyMeshB", "primitives": [{ "attributes": {}, "material": 1 }] }
            ],
            "nodes": [
                { "name": "RootA", "mesh": 0 },
                { "name": "RootB", "mesh": 1 }
            ]
        })");

    const auto database = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(database));
    const auto shaderId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", database));
    ASSERT_TRUE(shaderId.IsValid());
    ArtifactManifest shaderManifest;
    shaderManifest.sourceAssetId = shaderId;
    shaderManifest.importerId = "shaderlab";
    shaderManifest.targetPlatform = "editor";
    shaderManifest.primarySubAssetKey = "shader:StandardPBR/Forward#0";
    shaderManifest.subAssets.push_back(MakeArtifact(
        shaderId,
        "shader:StandardPBR/Forward#0",
        ArtifactType::Shader,
        "shader"));
    NLS::Editor::AssetDatabase::AddArtifactManifest(shaderManifest, database);

    for (const auto* textureName : {"AutoAlbedoA.png", "AutoAlbedoB.png"})
    {
        const auto texturePath = root / "Assets" / "Textures" / textureName;
        const auto textureMetaPath = texturePath.generic_string() + ".meta";
        auto textureMeta = AssetMeta::Load(textureMetaPath)
            .value_or(AssetMeta::CreateForAsset(texturePath));
        textureMeta.assetType = AssetType::Texture;
        textureMeta.importerId = "texture";
        ASSERT_TRUE(textureMeta.Save(textureMetaPath));
    }

    auto modelMeta = AssetMeta::Load(root / "Assets" / "Models" / "BatchTextureHero.gltf.meta");
    ASSERT_TRUE(modelMeta.has_value());
    ModelTextureResolutionSettings settings;
    settings.autoImportMissingTextureFiles = true;
    StoreModelTextureResolutionSettings(*modelMeta, settings);
    ASSERT_TRUE(modelMeta->Save(root / "Assets" / "Models" / "BatchTextureHero.gltf.meta"));

    struct ResetSaveFailure
    {
        ~ResetSaveFailure() { SetArtifactDatabaseFailSaveAttemptForTesting(0u); }
    } resetSaveFailure;
    ResetArtifactDatabaseSaveAttemptCountForTesting();
    SetArtifactDatabaseFailSaveAttemptForTesting(2u);
    ResetAssetDatabaseArtifactManifestCurrentCheckCountForTesting();
    ImportProgressTracker importProgress;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAssetFromCurrentDatabase(
        "Assets/Models/BatchTextureHero.gltf",
        importProgress,
        1u,
        database))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(database));
    EXPECT_EQ(GetArtifactDatabaseSaveAttemptCountForTesting(), 1u)
        << "The model and all dependencies must publish together.";
    EXPECT_EQ(GetAssetDatabaseArtifactManifestCurrentCheckCountForTesting(), 0u)
        << "Freshly imported model and texture manifests should publish as known-current without rehashing sources.";

    const auto textureAId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/AutoAlbedoA.png", database));
    const auto textureBId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/AutoAlbedoB.png", database));
    ASSERT_TRUE(textureAId.IsValid());
    ASSERT_TRUE(textureBId.IsValid());

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    const auto modelId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/BatchTextureHero.gltf", database));
    EXPECT_NE(artifactDatabase.Find(modelId, "prefab:BatchTextureHero", "editor"), nullptr);
    EXPECT_NE(artifactDatabase.Find(textureAId, "texture:main", TextureArtifactTargetPlatformForTest()), nullptr);
    EXPECT_NE(artifactDatabase.Find(textureBId, "texture:main", TextureArtifactTargetPlatformForTest()), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, FailedExternalModelDeferredArtifactDatabaseFlushRestoresDirtyCache)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteMinimalStandardPbr(root);
    WriteBinaryFile(root / "Assets" / "Textures" / "RollbackAlbedo.png", TinyPng());
    WriteTextFile(root / "Assets" / "Models" / "RollbackHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "images": [
                { "uri": "../Textures/RollbackAlbedo.png", "mimeType": "image/png" }
            ],
            "textures": [
                { "source": 0 }
            ],
            "materials": [
                {
                    "name": "Body",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "meshes": [
                { "name": "BodyMesh", "primitives": [{ "attributes": {}, "material": 0 }] }
            ],
            "nodes": [
                { "name": "Root", "mesh": 0 }
            ]
        })");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto shaderId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots));
    ASSERT_TRUE(shaderId.IsValid());
    ArtifactManifest shaderManifest;
    shaderManifest.sourceAssetId = shaderId;
    shaderManifest.importerId = "shaderlab";
    shaderManifest.targetPlatform = "editor";
    shaderManifest.primarySubAssetKey = "shader:StandardPBR/Forward#0";
    shaderManifest.subAssets.push_back(MakeArtifact(
        shaderId,
        "shader:StandardPBR/Forward#0",
        ArtifactType::Shader,
        "shader"));
    NLS::Editor::AssetDatabase::AddArtifactManifest(shaderManifest, databaseRoots);

    const auto texturePath = root / "Assets" / "Textures" / "RollbackAlbedo.png";
    const auto textureMetaPath = texturePath.generic_string() + ".meta";
    auto textureMeta = AssetMeta::Load(textureMetaPath)
        .value_or(AssetMeta::CreateForAsset(texturePath));
    textureMeta.assetType = AssetType::Texture;
    textureMeta.importerId = "texture";
    ASSERT_TRUE(textureMeta.Save(textureMetaPath));

    auto modelMeta = AssetMeta::Load(root / "Assets" / "Models" / "RollbackHero.gltf.meta");
    ASSERT_TRUE(modelMeta.has_value());
    ModelTextureResolutionSettings settings;
    settings.autoImportMissingTextureFiles = true;
    StoreModelTextureResolutionSettings(*modelMeta, settings);
    ASSERT_TRUE(modelMeta->Save(root / "Assets" / "Models" / "RollbackHero.gltf.meta"));

    const auto modelId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/RollbackHero.gltf", databaseRoots));
    const auto textureId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/RollbackAlbedo.png", databaseRoots));
    ASSERT_TRUE(modelId.IsValid());
    ASSERT_TRUE(textureId.IsValid());

    ResetArtifactDatabaseSaveAttemptCountForTesting();
    SetArtifactDatabaseFailNextSaveForTesting(true);
    ImportProgressTracker importProgress;
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ImportAssetFromCurrentDatabase(
        "Assets/Models/RollbackHero.gltf",
        importProgress,
        1u,
        databaseRoots));
    SetArtifactDatabaseFailNextSaveForTesting(false);
    EXPECT_EQ(GetArtifactDatabaseSaveAttemptCountForTesting(), 1u)
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));

    NLS::Editor::AssetDatabase::AddArtifactManifest(shaderManifest, databaseRoots);

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    EXPECT_EQ(artifactDatabase.Find(modelId, "prefab:RollbackHero", "editor"), nullptr)
        << "A failed deferred model import must not leak its prefab manifest into a later ArtifactDB flush.";
    EXPECT_EQ(artifactDatabase.Find(textureId, "texture:main", TextureArtifactTargetPlatformForTest()), nullptr)
        << "A failed deferred model import must not leak auto-imported texture manifests into a later ArtifactDB flush.";

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, FailedCrossRootModelImportDoesNotPublishDependencyArtifacts)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto textureRoot = root / "MountedTextures";
    WriteMinimalStandardPbr(root);
    WriteBinaryFile(textureRoot / "Textures" / "CrossDbAlbedo.png", TinyPng());
    WriteTextFile(root / "Assets" / "Models" / "CrossDbHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "images": [
                { "uri": "../../MountedTextures/Textures/CrossDbAlbedo.png", "mimeType": "image/png" }
            ],
            "textures": [
                { "source": 0 }
            ],
            "materials": [
                {
                    "name": "Body",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "meshes": [
                { "name": "BodyMesh", "primitives": [{ "attributes": {}, "material": 0 }] }
            ],
            "nodes": [
                { "name": "Root", "mesh": 0 }
            ]
        })");

    std::vector<EditorAssetRoot> roots {{
        root / "Assets",
        false,
        "Assets",
        root / "Library"
    }, {
        textureRoot,
        false,
        "MountedTextures",
        root / "TextureLibrary"
    }};
    const auto databaseRoots = std::move(roots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto shaderId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots));
    ASSERT_TRUE(shaderId.IsValid());
    ArtifactManifest shaderManifest;
    shaderManifest.sourceAssetId = shaderId;
    shaderManifest.importerId = "shaderlab";
    shaderManifest.targetPlatform = "editor";
    shaderManifest.primarySubAssetKey = "shader:StandardPBR/Forward#0";
    shaderManifest.subAssets.push_back(MakeArtifact(
        shaderId,
        "shader:StandardPBR/Forward#0",
        ArtifactType::Shader,
        "shader"));
    NLS::Editor::AssetDatabase::AddArtifactManifest(shaderManifest, databaseRoots);

    const auto texturePath = textureRoot / "Textures" / "CrossDbAlbedo.png";
    const auto textureMetaPath = texturePath.generic_string() + ".meta";
    auto textureMeta = AssetMeta::Load(textureMetaPath)
        .value_or(AssetMeta::CreateForAsset(texturePath));
    textureMeta.assetType = AssetType::Texture;
    textureMeta.importerId = "texture";
    ASSERT_TRUE(textureMeta.Save(textureMetaPath));

    auto modelMeta = AssetMeta::Load(root / "Assets" / "Models" / "CrossDbHero.gltf.meta");
    ASSERT_TRUE(modelMeta.has_value());
    ModelTextureResolutionSettings settings;
    settings.autoImportMissingTextureFiles = true;
    StoreModelTextureResolutionSettings(*modelMeta, settings);
    ASSERT_TRUE(modelMeta->Save(root / "Assets" / "Models" / "CrossDbHero.gltf.meta"));

    const auto modelId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/CrossDbHero.gltf", databaseRoots));
    const auto textureId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("MountedTextures/Textures/CrossDbAlbedo.png", databaseRoots));
    ASSERT_TRUE(modelId.IsValid());
    ASSERT_TRUE(textureId.IsValid());

    ResetArtifactDatabaseSaveAttemptCountForTesting();
    SetArtifactDatabaseFailSaveAttemptForTesting(1u);
    ImportProgressTracker importProgress;
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ImportAssetFromCurrentDatabase(
        "Assets/Models/CrossDbHero.gltf",
        importProgress,
        1u,
        databaseRoots));
    SetArtifactDatabaseFailSaveAttemptForTesting(0u);
    EXPECT_EQ(GetArtifactDatabaseSaveAttemptCountForTesting(), 1u)
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));

    ImportedAssetDB modelDatabase;
    ASSERT_TRUE(modelDatabase.Load(root / "Library" / "ArtifactDB"));
    EXPECT_EQ(modelDatabase.Find(modelId, "prefab:CrossDbHero", "editor"), nullptr)
        << "A failed import must not persist the model manifest.";
    EXPECT_EQ(modelDatabase.Find(textureId, "texture:main", TextureArtifactTargetPlatformForTest()), nullptr)
        << "A failed import must not persist its dependency in the project ArtifactDB.";

    const auto textureDatabasePath = root / "TextureLibrary" / "ArtifactDB";
    if (std::filesystem::exists(textureDatabasePath))
    {
        ImportedAssetDB textureDatabase;
        ASSERT_TRUE(textureDatabase.Load(textureDatabasePath));
        EXPECT_EQ(textureDatabase.Find(textureId, "texture:main", TextureArtifactTargetPlatformForTest()), nullptr)
            << "A failed import must not publish the dependency through its mounted root either.";
    }

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, FailedExternalModelAutoImportRestoresDependencySourceIndexes)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Engine" / "Shaders" / "ShaderLab" / "StandardPBR.shader",
        R"(Shader "Nullus/StandardPBR" {})");
    WriteTextFile(root / "Assets" / "Models" / "SourceRollbackHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "images": [
                { "uri": "../Textures/AutoCreatedRollback.png", "mimeType": "image/png" }
            ],
            "textures": [
                { "source": 0 }
            ],
            "materials": [
                {
                    "name": "Body",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "meshes": [
                { "name": "BodyMesh", "primitives": [{ "attributes": {}, "material": 0 }] }
            ],
            "nodes": [
                { "name": "Root", "mesh": 0 }
            ]
        })");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto shaderId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots));
    ASSERT_TRUE(shaderId.IsValid());
    ArtifactManifest shaderManifest;
    shaderManifest.sourceAssetId = shaderId;
    shaderManifest.importerId = "shaderlab";
    shaderManifest.targetPlatform = "editor";
    shaderManifest.primarySubAssetKey = "shader:StandardPBR/Forward#0";
    shaderManifest.subAssets.push_back(MakeArtifact(
        shaderId,
        "shader:StandardPBR/Forward#0",
        ArtifactType::Shader,
        "shader"));
    NLS::Editor::AssetDatabase::AddArtifactManifest(shaderManifest, databaseRoots);

    WriteBinaryFile(root / "Assets" / "Textures" / "AutoCreatedRollback.png", TinyPng());
    auto modelMeta = AssetMeta::Load(root / "Assets" / "Models" / "SourceRollbackHero.gltf.meta");
    ASSERT_TRUE(modelMeta.has_value());
    ModelTextureResolutionSettings settings;
    settings.autoImportMissingTextureFiles = true;
    StoreModelTextureResolutionSettings(*modelMeta, settings);
    ASSERT_TRUE(modelMeta->Save(root / "Assets" / "Models" / "SourceRollbackHero.gltf.meta"));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/AutoCreatedRollback.png", databaseRoots).empty());

    SetArtifactDatabaseFailNextSaveForTesting(true);
    ImportProgressTracker importProgress;
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ImportAssetFromCurrentDatabase(
        "Assets/Models/SourceRollbackHero.gltf",
        importProgress,
        1u,
        databaseRoots));
    SetArtifactDatabaseFailNextSaveForTesting(false);

    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/AutoCreatedRollback.png", databaseRoots).empty())
        << "Failed auto-import cleanup must also remove the dependency from the in-memory source/path indexes.";
    EXPECT_FALSE(std::filesystem::exists(root / "Assets" / "Textures" / "AutoCreatedRollback.png.meta"));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RefreshKnownSourceAssetsRejectsOnlyMetaPathsWithoutClearingDatabase)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "Hero.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto heroGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots);
    ASSERT_FALSE(heroGuid.empty());

    const std::vector<std::filesystem::path> paths {
        root / "Assets" / "Models" / "Hero.gltf.meta"
    };
    EXPECT_FALSE(NLS::Editor::AssetDatabase::RefreshKnownSourceAssets(std::span<const std::filesystem::path>(
                                                                          paths.data(),
                                                                          paths.size()),
                                                                      databaseRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots), heroGuid)
        << "Rejected targeted refresh input must not replace the existing source database with an empty one.";

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, FailedCatalogOpenDoesNotFallBackToWritingSourceMetadata)
{
    using namespace NLS::Editor;
    const auto root = MakeAssetDatabaseRoot();
    const auto source = root / "Assets" / "Textures" / "Icon.png";
    WriteBinaryFile(source, TinyPng());
    WriteTextFile(root / "Library" / "SourceAssetDB", "not a directory");
    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    EXPECT_FALSE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_FALSE(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots).empty());
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots).front().code, "source-db-open-failed");
    EXPECT_FALSE(std::filesystem::exists(NLS::Core::GetAssetMetaPath(source)));
    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, TargetedRefreshDoesNotExposeOtherCachedSourcesToNewSessions)
{
    using namespace NLS::Editor;
    const auto root = MakeAssetDatabaseRoot();
    const auto first = root / "Assets" / "First.txt";
    const auto second = root / "Assets" / "Second.txt";
    WriteTextFile(first, "first");
    WriteTextFile(second, "second");
    const auto initialRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(initialRoots));
    const auto firstId = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/First.txt", initialRoots);
    const auto secondId = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Second.txt", initialRoots);
    ASSERT_FALSE(firstId.empty());
    ASSERT_FALSE(secondId.empty());

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Close(initialRoots));
    const auto targetedRoots = NLS::Editor::MakeEditorAssetRoots({root});
    const std::vector<std::filesystem::path> paths{first};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::RefreshKnownSourceAssets(paths, targetedRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/First.txt", targetedRoots), firstId);
    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Second.txt", targetedRoots).empty());
    EXPECT_TRUE(NLS::Editor::AssetDatabase::GUIDToAssetPath(secondId, targetedRoots).empty());
    const auto catalog = AssetDatabase::RefreshSources(MakeProjectEditorAssetRoots(root), paths);
    ASSERT_TRUE(catalog.ok);
    EXPECT_NE(catalog.FindByPath(second), nullptr);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(targetedRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Second.txt", targetedRoots), secondId);
    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RefreshKnownSourceAssetsPreservesUntouchedSourceRecords)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "HeroA.gltf", R"({"asset":{"version":"2.0"}})");
    WriteTextFile(root / "Assets" / "Models" / "HeroB.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto heroAGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroA.gltf", databaseRoots);
    const auto heroBGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroB.gltf", databaseRoots);
    ASSERT_FALSE(heroAGuid.empty());
    ASSERT_FALSE(heroBGuid.empty());

    WriteTextFile(root / "Assets" / "Models" / "HeroA.gltf", R"({"asset":{"version":"2.0"},"scene":0})");
    const std::vector<std::filesystem::path> paths {
        root / "Assets" / "Models" / "HeroA.gltf"
    };
    ASSERT_TRUE(NLS::Editor::AssetDatabase::RefreshKnownSourceAssets(std::span<const std::filesystem::path>(
                                                                         paths.data(),
                                                                         paths.size()),
                                                                     databaseRoots));

    EXPECT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroA.gltf", databaseRoots), heroAGuid);
    EXPECT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroB.gltf", databaseRoots), heroBGuid)
        << "Targeted refresh of a visible/changed subset must not replace the source database with that subset.";

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RefreshKnownSourceAssetsRejectsOutsideRootWithoutFlushingDeferredArtifactDatabase)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "Hero.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto heroId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots));
    ASSERT_TRUE(heroId.IsValid());

    ArtifactManifest manifest;
    manifest.sourceAssetId = heroId;
    manifest.importerId = "scene-model";
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = "model:Hero";
    manifest.subAssets.push_back(MakeArtifact(heroId, "model:Hero", ArtifactType::Model, "model"));

    NLS::Editor::AssetDatabase::StartAssetEditing(databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(manifest, databaseRoots);
    ResetArtifactDatabaseSaveAttemptCountForTesting();

    const std::vector<std::filesystem::path> paths {
        root / "Outside.gltf"
    };
    EXPECT_FALSE(NLS::Editor::AssetDatabase::RefreshKnownSourceAssets(std::span<const std::filesystem::path>(
                                                                          paths.data(),
                                                                          paths.size()),
                                                                      databaseRoots));
    EXPECT_EQ(GetArtifactDatabaseSaveAttemptCountForTesting(), 0u)
        << "Rejected targeted refresh input must not flush StartAssetEditing-deferred ArtifactDB changes.";
    EXPECT_FALSE(std::filesystem::exists(root / "Library" / "ArtifactDB"));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, StopAssetEditingReportsArtifactDatabaseSaveFailure)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "Hero.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto heroId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots));

    ArtifactManifest manifest;
    manifest.sourceAssetId = heroId;
    manifest.importerId = "scene-model";
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = "model:Hero";
    manifest.subAssets.push_back(MakeArtifact(heroId, "model:Hero", ArtifactType::Model, "model"));

    NLS::Editor::AssetDatabase::StartAssetEditing(databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(manifest, databaseRoots);

    const auto databasePath = root / "Library" / "ArtifactDB";
    std::filesystem::create_directories(databasePath.parent_path());
    WriteTextFile(databasePath, "blocked by file\n");

    EXPECT_FALSE(NLS::Editor::AssetDatabase::StopAssetEditing(databaseRoots));
    EXPECT_TRUE(std::filesystem::is_regular_file(databasePath));
    ASSERT_FALSE(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots).empty());
    EXPECT_NE(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots).back().message.find("ArtifactDB could not be saved"), std::string::npos);
    EXPECT_NE(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots).back().message.find("not a directory"), std::string::npos);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RefreshDoesNotWarnWhenCentralArtifactDatabaseIsMissing)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Prefabs" / "Fresh.prefab", "Prefab \"Fresh\" {}\n");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto diagnosticsSnapshot = NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots);
    const auto hasArtifactDbReadFailure = std::any_of(
        diagnosticsSnapshot.begin(),
        diagnosticsSnapshot.end(),
        [](const NLS::Core::AssetDiagnostic& diagnostic)
        {
            return diagnostic.code == "assetdatabase-artifactdb-read-failed";
        });
    EXPECT_FALSE(hasArtifactDbReadFailure)
        << "A missing ArtifactDB is normal for a fresh Library and should not be reported as corruption.";

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RefreshReportsStaleArtifactDatabaseSchemaForReimport)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Prefabs" / "Stale.prefab", "Prefab \"Stale\" {}\n");
    std::filesystem::create_directories(root / "Library" / "ArtifactDB");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    NLS::Core::ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Save(root / "Library" / "ArtifactDB"));
    WriteTextFile(root / "Library" / "ArtifactDB" / "data.mdb", "stale artifact database schema\n");

    const auto reloadRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(reloadRoots));

    const auto diagnosticsSnapshot = NLS::Editor::AssetDatabase::GetDiagnostics(reloadRoots);
    const auto foundDiagnostic = std::find_if(
        diagnosticsSnapshot.begin(),
        diagnosticsSnapshot.end(),
        [](const NLS::Core::AssetDiagnostic& diagnostic)
        {
            return diagnostic.code == "assetdatabase-artifactdb-read-failed" &&
                diagnostic.message.find("reimport source assets") != std::string::npos;
        });
    ASSERT_NE(foundDiagnostic, diagnosticsSnapshot.end());
    EXPECT_NE(foundDiagnostic->message.find("ArtifactDB could not be read"), std::string::npos);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactDatabaseRefreshPreservesDeferredCentralIndexUntilStopAssetEditing)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "HeroA.gltf", R"({"asset":{"version":"2.0"}})");
    WriteTextFile(root / "Assets" / "Models" / "HeroB.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto heroAId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroA.gltf", databaseRoots));
    const auto heroBId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/HeroB.gltf", databaseRoots));

    ArtifactManifest heroA;
    heroA.sourceAssetId = heroAId;
    heroA.importerId = "scene-model";
    heroA.targetPlatform = "editor";
    heroA.primarySubAssetKey = "model:HeroA";
    heroA.subAssets.push_back(MakeArtifact(heroAId, "model:HeroA", ArtifactType::Model, "model"));

    ArtifactManifest heroB;
    heroB.sourceAssetId = heroBId;
    heroB.importerId = "scene-model";
    heroB.targetPlatform = "editor";
    heroB.primarySubAssetKey = "model:HeroB";
    heroB.subAssets.push_back(MakeArtifact(heroBId, "model:HeroB", ArtifactType::Model, "model"));

    NLS::Editor::AssetDatabase::StartAssetEditing(databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(heroA, databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(heroB, databaseRoots);
    EXPECT_FALSE(std::filesystem::exists(root / "Library" / "ArtifactDB"));

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_FALSE(std::filesystem::exists(root / "Library" / "ArtifactDB"));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::StopAssetEditing(databaseRoots));

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    EXPECT_NE(artifactDatabase.Find(heroAId, "model:HeroA", "editor"), nullptr);
    EXPECT_NE(artifactDatabase.Find(heroBId, "model:HeroB", "editor"), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ImportedModelManifestReloadsInFreshFacadeAfterRefresh)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Models" / "Hero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "buffers": [{
                "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIA",
                "byteLength": 42
            }],
            "bufferViews": [
                { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
                { "buffer": 0, "byteOffset": 36, "byteLength": 6 }
            ],
            "accessors": [
                { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
            ],
            "meshes": [
                {
                    "name": "Body",
                    "primitives": [
                        { "attributes": { "POSITION": 0 }, "indices": 1 }
                    ]
                }
            ],
            "nodes": [
                { "name": "HeroRoot", "mesh": 0 }
            ]
        })");

    {
        const auto importerRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(importerRoots));
        RegisterStandardPbrFreshnessOnlyDependency(importerRoots, root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Hero.gltf", importerRoots));
    }

    const auto reloadedRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(reloadedRoots));

    const auto allAssets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/Hero.gltf", reloadedRoots);
    const auto hasGeneratedPrefab = std::any_of(
        allAssets.begin(),
        allAssets.end(),
        [](const AssetDatabaseRecord& record)
        {
            return record.subAssetKey == "prefab:Hero" &&
                record.artifactType == ArtifactType::Prefab &&
                !record.artifactPath.empty();
        });
    EXPECT_TRUE(hasGeneratedPrefab);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentRejectsStaleImporterMetadata)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Models" / "StaleManifestHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "StaleManifestHeroRoot" }]
        })");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/StaleManifestHero.gltf", databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/StaleManifestHero.gltf", false, databaseRoots));

    auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/StaleManifestHero.gltf", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    manifest->importerVersion += 1u;
    ImportedAssetDB persisted;
    ASSERT_TRUE(persisted.Load(root / "Library" / "ArtifactDB"));
    persisted.UpsertManifest(*manifest, "Assets/Models/StaleManifestHero.gltf", ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(persisted.Save(root / "Library" / "ArtifactDB"));

    const auto reloadedRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(reloadedRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/StaleManifestHero.gltf", false, reloadedRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentRejectsPreDx12TextureBuildModelImporterVersion)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Models" / "LegacyTextureBuildHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "LegacyTextureBuildHeroRoot" }]
        })");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/LegacyTextureBuildHero.gltf", databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/LegacyTextureBuildHero.gltf", false, databaseRoots));

    auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/LegacyTextureBuildHero.gltf", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    manifest->importerVersion = 5u;
    ImportedAssetDB persisted;
    ASSERT_TRUE(persisted.Load(root / "Library" / "ArtifactDB"));
    persisted.UpsertManifest(*manifest, "Assets/Models/LegacyTextureBuildHero.gltf", ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(persisted.Save(root / "Library" / "ArtifactDB"));

    const auto reloadedRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(reloadedRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/LegacyTextureBuildHero.gltf", false, reloadedRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentRejectsReadOnlyMetaBelowCurrentImporterVersion)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto packageRoot = root / "Packages";
    WriteTextFile(
        packageRoot / "Models" / "LegacyReadOnlyHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "LegacyReadOnlyHeroRoot" }]
        })");

    auto meta = AssetMeta::CreateForAsset(packageRoot / "Models" / "LegacyReadOnlyHero.gltf");
    meta.importerVersion = 5u;
    ASSERT_TRUE(meta.Save(packageRoot / "Models" / "LegacyReadOnlyHero.gltf.meta"));

    auto writableRoots = MakeProjectEditorAssetRoots(root);
    writableRoots.push_back({packageRoot, false, "Packages", root / "Library"});
    const auto importerRoots = writableRoots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(importerRoots));
    RegisterStandardPbrFreshnessOnlyDependency(importerRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Packages/Models/LegacyReadOnlyHero.gltf", importerRoots));
    {
        const auto sourceId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Packages/Models/LegacyReadOnlyHero.gltf", importerRoots));
        const auto databasePath = root / "Library" / "ArtifactDB";
        ImportedAssetDB artifactDatabase;
        ASSERT_TRUE(artifactDatabase.Load(databasePath));
        auto manifest = artifactDatabase.BuildManifestForSource(sourceId);
        ASSERT_TRUE(manifest.has_value());
        manifest->importerVersion = 5u;
        artifactDatabase.UpsertManifest(
            *manifest,
            "Packages/Models/LegacyReadOnlyHero.gltf",
            ArtifactRecordStatus::UpToDate);
        ASSERT_TRUE(artifactDatabase.Save(databasePath));
    }

    auto readOnlyRoots = MakeProjectEditorAssetRoots(root);
    readOnlyRoots.push_back({packageRoot, true, "Packages", root / "Library"});
    const auto readOnlyDatabaseRoots = readOnlyRoots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(readOnlyDatabaseRoots));

    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Packages/Models/LegacyReadOnlyHero.gltf", false, readOnlyDatabaseRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentUsesGuidFallbackForMissingReadOnlyPrimaryMeta)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto packageRoot = root / "Packages";
    const auto sourcePath = packageRoot / "Materials" / "MissingMeta.mat";
    WriteTextFile(sourcePath, "material");

    auto roots = MakeProjectEditorAssetRoots(root);
    roots.push_back({packageRoot, true, "Packages", root / "Library"});
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterCurrentMaterialManifestForMetaFallbackTest(
        databaseRoots,
        root,
        sourcePath,
        "Packages/Materials/MissingMeta.mat");

    const auto restartedRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(restartedRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Packages/Materials/MissingMeta.mat", false, restartedRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentAcceptsContainedReadOnlyPrimaryMeta)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto packageRoot = root / "Packages";
    const auto sourcePath = packageRoot / "Materials" / "ContainedMeta.mat";
    WriteTextFile(sourcePath, "material");
    auto meta = AssetMeta::CreateForAsset(sourcePath);
    meta.id = ParseAssetId("a1111111-1111-4111-8111-111111111111");
    ASSERT_TRUE(meta.Save(GetAssetMetaPath(sourcePath)));

    auto roots = MakeProjectEditorAssetRoots(root);
    roots.push_back({packageRoot, true, "Packages", root / "Library"});
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterCurrentMaterialManifestForMetaFallbackTest(
        databaseRoots,
        root,
        sourcePath,
        "Packages/Materials/ContainedMeta.mat");

    const auto restartedRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(restartedRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Packages/Materials/ContainedMeta.mat", false, restartedRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentRejectsReadOnlyPrimaryMetaSymlinkEscape)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto packageRoot = root / "Packages";
    const auto outside = std::filesystem::temp_directory_path() /
        ("nullus_readonly_meta_symlink_outside_" + NLS::Guid::New().ToString());
    const auto sourcePath = packageRoot / "Materials" / "EscapingMeta.mat";
    const auto outsideMetaPath = outside / "EscapingMeta.mat.meta";
    WriteTextFile(sourcePath, "material");
    auto meta = AssetMeta::CreateForAsset(sourcePath);
    meta.id = ParseAssetId("a2222222-2222-4222-8222-222222222222");
    ASSERT_TRUE(meta.Save(outsideMetaPath));

    std::error_code error;
    std::filesystem::create_symlink(outsideMetaPath, GetAssetMetaPath(sourcePath), error);
    if (error)
    {
        std::filesystem::remove_all(root);
        std::filesystem::remove_all(outside);
        GTEST_SKIP() << "File symlink creation is not available in this environment.";
    }

    auto roots = MakeProjectEditorAssetRoots(root);
    roots.push_back({packageRoot, true, "Packages", root / "Library"});
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterCurrentMaterialManifestForMetaFallbackTest(
        databaseRoots,
        root,
        sourcePath,
        "Packages/Materials/EscapingMeta.mat");

    const auto restartedRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(restartedRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Packages/Materials/EscapingMeta.mat", false, restartedRoots));

    std::filesystem::remove_all(root);
    std::filesystem::remove_all(outside);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentRejectsMissingWritablePrimaryMeta)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto sourcePath = root / "Assets" / "Materials" / "WritableMissingMeta.mat";
    WriteTextFile(sourcePath, "material");

    const auto roots = MakeProjectEditorAssetRoots(root);
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterCurrentMaterialManifestForMetaFallbackTest(
        databaseRoots,
        root,
        sourcePath,
        "Assets/Materials/WritableMissingMeta.mat");
    ASSERT_TRUE(std::filesystem::remove(GetAssetMetaPath(sourcePath)));

    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Materials/WritableMissingMeta.mat", false, databaseRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentRejectsTextureMissingTexturePipelineDependency)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteBinaryFile(root / "Assets" / "Textures" / "HeroDiffuse.png", TinyPng());
    WriteTextFile(
        root / "Assets" / "Models" / "Hero.mtl",
        R"(
newmtl HeroMaterial
map_Kd ../Textures/HeroDiffuse.png
)");
    WriteTextFile(
        root / "Assets" / "Models" / "TexturePipelineHero.obj",
        R"(
mtllib Hero.mtl
o Hero
v 0 0 0
v 1 0 0
v 0 1 0
vt 0 0
vt 1 0
vt 0 1
vn 0 0 1
usemtl HeroMaterial
f 1/1/1 2/2/1 3/3/1
)");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/TexturePipelineHero.obj", databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/TexturePipelineHero.obj", false, databaseRoots));

    RemovePersistedArtifactDependency(
        root,
        ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/HeroDiffuse.png", databaseRoots)),
        NLS::Core::AssetDependencyKind::PostprocessorVersion,
        "external-texture-build-pipeline",
        TextureArtifactTargetPlatformForTest());

    const auto restartedDatabaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(restartedDatabaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Textures/HeroDiffuse.png", false, restartedDatabaseRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentRejectsRenamedSourceWithSameContents)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;
    const auto root = MakeAssetDatabaseRoot();
    const auto original = root / "Assets" / "Textures" / "Original.png";
    const auto renamed = original.parent_path() / "Renamed.png";
    WriteBinaryFile(original, TinyPng());
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Textures/Original.png", databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Textures/Original.png", false, databaseRoots));
    const auto guid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/Original.png", databaseRoots);
    ASSERT_FALSE(guid.empty());
    std::filesystem::rename(original, renamed);
    std::filesystem::rename(GetAssetMetaPath(original), GetAssetMetaPath(renamed));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/Renamed.png", databaseRoots), guid);
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Textures/Renamed.png", false, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Textures/Renamed.png", databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Textures/Renamed.png", false, databaseRoots));
    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentRejectsStaleModelTextureNameSearchCandidateSet)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto textureId = ParseAssetId("81818181-8181-4181-8181-818181818181");
    const auto modelId = ParseAssetId("82828282-8282-4282-8282-828282828282");
    WriteBinaryFile(root / "Assets" / "Textures" / "SharedWood.png", TinyPng());
    auto textureMeta = AssetMeta::CreateForAsset(root / "Assets" / "Textures" / "SharedWood.png");
    textureMeta.id = textureId;
    textureMeta.assetType = AssetType::Texture;
    ASSERT_TRUE(textureMeta.Save(root / "Assets" / "Textures" / "SharedWood.png.meta"));

    WriteTextFile(
        root / "Assets" / "Models" / "NameSearchHero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "name": "Root", "mesh": 0 }]
        })");
    auto modelMeta = AssetMeta::CreateForAsset(root / "Assets" / "Models" / "NameSearchHero.gltf");
    modelMeta.id = modelId;
    modelMeta.assetType = AssetType::ModelScene;
    modelMeta.importerId = "scene-model";
    modelMeta.importerVersion = GetCurrentImporterVersion(AssetType::ModelScene);
    ASSERT_TRUE(modelMeta.Save(root / "Assets" / "Models" / "NameSearchHero.gltf.meta"));

    ArtifactManifest textureManifest;
    textureManifest.sourceAssetId = textureId;
    textureManifest.importerId = "texture";
    textureManifest.importerVersion = GetCurrentImporterVersion(AssetType::Texture);
    textureManifest.targetPlatform = "editor";
    textureManifest.primarySubAssetKey = "texture:main";
    textureManifest.subAssets.push_back({
        textureId,
        "texture:main",
        ArtifactType::Texture,
        "texture",
        "editor",
        ContentStorageArtifactPath(textureId, "texture:main"),
        "hash:shared-wood",
        "SharedWood"
    });
    WritePersistedArtifactManifest(root, textureManifest);
    WriteManifestArtifactFiles(root, textureManifest);

    std::vector<ModelTextureAssetCandidate> candidates;
    candidates.push_back({
        textureId,
        "texture:main",
        "Assets/Textures/SharedWood.png",
        ContentStorageArtifactPath(textureId, "texture:main"),
        "SharedWood",
        AssetType::Texture,
        true,
        0u,
        "hash:shared-wood",
        "SharedWood"
    });

    ArtifactManifest modelManifest;
    modelManifest.sourceAssetId = modelId;
    modelManifest.importerId = modelMeta.importerId;
    modelManifest.importerVersion = modelMeta.importerVersion;
    modelManifest.targetPlatform = "editor";
    modelManifest.primarySubAssetKey = "prefab:NameSearchHero";
    modelManifest.subAssets.push_back(MakeArtifact(
        modelId,
        "prefab:NameSearchHero",
        ArtifactType::Prefab,
        "prefab"));
    AddCurrentSourceDependencies(root, modelManifest, "Assets/Models/NameSearchHero.gltf");
    AddCurrentExternalTextureBuildPipelineDependency(modelManifest);
    modelManifest.dependencies.push_back({
        AssetDependencyKind::PathToGuidMapping,
        MakeModelTextureMappingDependencyValue("SharedWood", "name-search"),
        BuildModelTextureMappingFingerprint(candidates)
    });
    WritePersistedArtifactManifest(root, modelManifest);
    WriteManifestArtifactFiles(root, modelManifest);

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/NameSearchHero.gltf", false, databaseRoots));

    WriteBinaryFile(root / "Assets" / "Textures" / "sharedwood.png", TinyPng());
    auto secondTextureMeta = AssetMeta::CreateForAsset(root / "Assets" / "Textures" / "sharedwood.png");
    secondTextureMeta.id = ParseAssetId("83838383-8383-4383-8383-838383838383");
    secondTextureMeta.assetType = AssetType::Texture;
    ASSERT_TRUE(secondTextureMeta.Save(root / "Assets" / "Textures" / "sharedwood.png.meta"));

    ArtifactManifest secondTextureManifest;
    secondTextureManifest.sourceAssetId = secondTextureMeta.id;
    secondTextureManifest.importerId = "texture";
    secondTextureManifest.importerVersion = GetCurrentImporterVersion(AssetType::Texture);
    secondTextureManifest.targetPlatform = "editor";
    secondTextureManifest.primarySubAssetKey = "texture:main";
    secondTextureManifest.subAssets.push_back({
        secondTextureMeta.id,
        "texture:main",
        ArtifactType::Texture,
        "texture",
        "editor",
        ContentStorageArtifactPath(secondTextureMeta.id, "texture:main"),
        "hash:shared-wood-2",
        "sharedwood"
    });
    WritePersistedArtifactManifest(root, secondTextureManifest);
    WriteManifestArtifactFiles(root, secondTextureManifest);

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/NameSearchHero.gltf", false, databaseRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentMatchesNameSearchCandidatesCaseInsensitively)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto textureId = ParseAssetId("84848484-8484-4484-8484-848484848484");
    const auto modelId = ParseAssetId("85858585-8585-4585-8585-858585858585");

    WriteBinaryFile(root / "Assets" / "Textures" / "SharedWood.png", TinyPng());
    auto textureMeta = AssetMeta::CreateForAsset(root / "Assets" / "Textures" / "SharedWood.png");
    textureMeta.id = textureId;
    textureMeta.assetType = AssetType::Texture;
    ASSERT_TRUE(textureMeta.Save(root / "Assets" / "Textures" / "SharedWood.png.meta"));

    WriteTextFile(root / "Assets" / "Models" / "NameSearchCaseHero.gltf", R"({
        "asset": { "version": "2.0" },
        "scene": 0,
        "scenes": [{ "nodes": [0] }],
        "nodes": [{ "name": "Root", "mesh": 0 }]
    })");
    auto modelMeta = AssetMeta::CreateForAsset(root / "Assets" / "Models" / "NameSearchCaseHero.gltf");
    modelMeta.id = modelId;
    modelMeta.assetType = AssetType::ModelScene;
    modelMeta.importerId = "scene-model";
    modelMeta.importerVersion = GetCurrentImporterVersion(AssetType::ModelScene);
    ASSERT_TRUE(modelMeta.Save(root / "Assets" / "Models" / "NameSearchCaseHero.gltf.meta"));

    ArtifactManifest textureManifest;
    textureManifest.sourceAssetId = textureId;
    textureManifest.importerId = "texture";
    textureManifest.importerVersion = GetCurrentImporterVersion(AssetType::Texture);
    textureManifest.targetPlatform = "editor";
    textureManifest.primarySubAssetKey = "texture:main";
    textureManifest.subAssets.push_back({
        textureId,
        "texture:main",
        ArtifactType::Texture,
        "texture",
        "editor",
        ContentStorageArtifactPath(textureId, "texture:main"),
        "hash:shared-wood",
        "SharedWood"
    });
    WritePersistedArtifactManifest(root, textureManifest);
    WriteManifestArtifactFiles(root, textureManifest);

    ArtifactManifest modelManifest;
    modelManifest.sourceAssetId = modelId;
    modelManifest.importerId = modelMeta.importerId;
    modelManifest.importerVersion = modelMeta.importerVersion;
    modelManifest.targetPlatform = "editor";
    modelManifest.primarySubAssetKey = "prefab:NameSearchCaseHero";
    modelManifest.subAssets.push_back(MakeArtifact(
        modelId,
        "prefab:NameSearchCaseHero",
        ArtifactType::Prefab,
        "prefab"));
    AddCurrentSourceDependencies(root, modelManifest, "Assets/Models/NameSearchCaseHero.gltf");
    AddCurrentExternalTextureBuildPipelineDependency(modelManifest);
    modelManifest.dependencies.push_back({
        AssetDependencyKind::PathToGuidMapping,
        MakeModelTextureMappingDependencyValue("SHAREDWOOD", "name-search"),
        BuildModelTextureMappingFingerprint({
            {
                textureId,
                "texture:main",
                "Assets/Textures/SharedWood.png",
                ContentStorageArtifactPath(textureId, "texture:main"),
                "SharedWood",
                AssetType::Texture,
                true,
                0u,
                "hash:shared-wood",
                "SharedWood"
            }
        })
    });
    WritePersistedArtifactManifest(root, modelManifest);
    WriteManifestArtifactFiles(root, modelManifest);

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/NameSearchCaseHero.gltf", false, databaseRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactManifestCurrentKeepsUnimportedTextureMappingCandidates)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto textureId = ParseAssetId("86868686-8686-4686-8686-868686868686");
    const auto modelId = ParseAssetId("87878787-8787-4787-8787-878787878787");

    WriteBinaryFile(root / "Assets" / "Textures" / "MissingArtifactAlbedo.png", TinyPng());
    auto textureMeta = AssetMeta::CreateForAsset(root / "Assets" / "Textures" / "MissingArtifactAlbedo.png");
    textureMeta.id = textureId;
    textureMeta.assetType = AssetType::Texture;
    textureMeta.importerId = "texture";
    textureMeta.importerVersion = GetCurrentImporterVersion(AssetType::Texture);
    ASSERT_TRUE(textureMeta.Save(root / "Assets" / "Textures" / "MissingArtifactAlbedo.png.meta"));

    WriteTextFile(root / "Assets" / "Models" / "MissingArtifactHero.gltf", R"({
        "asset": { "version": "2.0" },
        "scene": 0,
        "scenes": [{ "nodes": [0] }],
        "nodes": [{ "name": "Root", "mesh": 0 }]
    })");
    auto modelMeta = AssetMeta::CreateForAsset(root / "Assets" / "Models" / "MissingArtifactHero.gltf");
    modelMeta.id = modelId;
    modelMeta.assetType = AssetType::ModelScene;
    modelMeta.importerId = "scene-model";
    modelMeta.importerVersion = GetCurrentImporterVersion(AssetType::ModelScene);
    ASSERT_TRUE(modelMeta.Save(root / "Assets" / "Models" / "MissingArtifactHero.gltf.meta"));

    ArtifactManifest textureManifest;
    textureManifest.sourceAssetId = textureId;
    textureManifest.importerId = "texture";
    textureManifest.importerVersion = GetCurrentImporterVersion(AssetType::Texture);
    textureManifest.targetPlatform = "editor";
    textureManifest.primarySubAssetKey = "texture:main";

    ArtifactManifest modelManifest;
    modelManifest.sourceAssetId = modelId;
    modelManifest.importerId = modelMeta.importerId;
    modelManifest.importerVersion = modelMeta.importerVersion;
    modelManifest.targetPlatform = "editor";
    modelManifest.primarySubAssetKey = "prefab:MissingArtifactHero";
    modelManifest.subAssets.push_back(MakeArtifact(
        modelId,
        "prefab:MissingArtifactHero",
        ArtifactType::Prefab,
        "prefab"));
    AddCurrentSourceDependencies(root, modelManifest, "Assets/Models/MissingArtifactHero.gltf");
    AddCurrentExternalTextureBuildPipelineDependency(modelManifest);
    modelManifest.dependencies.push_back({
        AssetDependencyKind::PathToGuidMapping,
        MakeModelTextureMappingDependencyValue("Assets/Textures/MissingArtifactAlbedo.png", "source-path"),
        BuildModelTextureMappingFingerprint({
            {
                textureId,
                {},
                "Assets/Textures/MissingArtifactAlbedo.png",
                {},
                "MissingArtifactAlbedo",
                AssetType::Texture,
                false,
                0u
            }
        })
    });
    WritePersistedArtifactManifest(root, modelManifest);
    WriteManifestArtifactFiles(root, modelManifest);

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/MissingArtifactHero.gltf", false, databaseRoots));

    textureManifest.subAssets.push_back({
        textureId,
        "texture:main",
        ArtifactType::Texture,
        "texture",
        "editor",
        ContentStorageArtifactPath(textureId, "texture:main"),
        "hash:now-imported",
        "MissingArtifactAlbedo"
    });
    WritePersistedArtifactManifest(root, textureManifest);
    WriteManifestArtifactFiles(root, textureManifest);

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/MissingArtifactHero.gltf", false, databaseRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ImportedModelManifestRecordsExternalSourceDependencies)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    std::vector<uint8_t> geometry(42u, 0u);
    geometry[14] = geometry[30] = 0x80;
    geometry[15] = geometry[31] = 0x3f;
    geometry[38] = 1u;
    geometry[40] = 2u;
    WriteBinaryFile(root / "Assets" / "Models" / "Hero.bin", geometry);
    WriteBinaryFile(root / "Assets" / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteTextFile(
        root / "Assets" / "Models" / "Hero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "buffers": [
                { "uri": "Hero.bin", "byteLength": 42 }
            ],
            "bufferViews": [
                { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
                { "buffer": 0, "byteOffset": 36, "byteLength": 6 }
            ],
            "accessors": [
                { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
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
            "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 }] }],
            "nodes": [{ "mesh": 0 }],
            "scenes": [{ "nodes": [0] }],
            "scene": 0
        })");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Hero.gltf", databaseRoots));

    const auto sourceId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots));
    const auto manifest = LoadPersistedArtifactManifest(root, sourceId);
    ASSERT_TRUE(manifest.has_value());
    EXPECT_TRUE(ContainsManifestDependency(*manifest, NLS::Core::AssetDependencyKind::SourceFileHash, "Assets/Models/Hero.gltf"));
    EXPECT_TRUE(ContainsManifestDependency(*manifest, NLS::Core::AssetDependencyKind::SourceFileHash, "Assets/Models/Hero.bin"));
    EXPECT_TRUE(ContainsManifestDependency(*manifest, NLS::Core::AssetDependencyKind::SourceFileHash, "Assets/Textures/HeroBaseColor.png"));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/Hero.gltf", false, databaseRoots));
    geometry[0] = 1u;
    WriteBinaryFile(root / "Assets" / "Models" / "Hero.bin", geometry);
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/Hero.gltf", false, databaseRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ImportedObjManifestRecordsMtlAndTextureDependencies)
{
    using namespace NLS::Editor;

    EnsureAssetDatabaseTestDriver();
    const auto root = MakeAssetDatabaseRoot();
    WriteBinaryFile(root / "Assets" / "Textures" / "HeroDiffuse.png", TinyPng());
    WriteBinaryFile(root / "Assets" / "Textures" / "HeroNormal.png", TinyPng());
    WriteTextFile(
        root / "Assets" / "Models" / "Hero.mtl",
        R"(
newmtl HeroMaterial
Kd 1.0 1.0 1.0
map_Kd -s 1 1 1 ../Textures/HeroDiffuse.png
)");
    WriteTextFile(
        root / "Assets" / "Models" / "HeroExtra.mtl",
        R"(
newmtl HeroMaterialExtra
map_Bump ../Textures/HeroNormal.png
)");
    WriteTextFile(
        root / "Assets" / "Models" / "Hero.obj",
        R"(
        mtllib Hero.mtl
        mtllib HeroExtra.mtl
o Hero
v 0 0 0
v 1 0 0
v 0 1 0
vt 0 0
vt 1 0
vt 0 1
vn 0 0 1
usemtl HeroMaterial
f 1/1/1 2/2/1 3/3/1
)");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Hero.obj", databaseRoots));

    const auto sourceId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.obj", databaseRoots));
    const auto manifest = LoadPersistedArtifactManifest(root, sourceId);
    ASSERT_TRUE(manifest.has_value());
    EXPECT_TRUE(ContainsManifestDependency(*manifest, NLS::Core::AssetDependencyKind::SourceFileHash, "Assets/Models/Hero.obj"));
    EXPECT_TRUE(ContainsManifestDependency(*manifest, NLS::Core::AssetDependencyKind::SourceFileHash, "Assets/Models/Hero.mtl"));
    EXPECT_TRUE(ContainsManifestDependency(*manifest, NLS::Core::AssetDependencyKind::SourceFileHash, "Assets/Models/HeroExtra.mtl"));
    EXPECT_TRUE(ContainsManifestDependency(*manifest, NLS::Core::AssetDependencyKind::SourceFileHash, "Assets/Textures/HeroDiffuse.png"));
    EXPECT_TRUE(ContainsManifestDependency(*manifest, NLS::Core::AssetDependencyKind::SourceFileHash, "Assets/Textures/HeroNormal.png"));

    std::filesystem::remove_all(root);
}

#if NLS_HAS_ASSIMP_FBX_IMPORTER || NLS_HAS_AUTODESK_FBX_SDK
namespace
{
void VerifyFbxTextureDependencies(const char* reader)
{
    using namespace NLS::Editor;

    EnsureAssetDatabaseTestDriver();
    const auto assimpModels = std::filesystem::path(NLS_ASSIMP_TEST_MODELS);
    ASSERT_FALSE(assimpModels.empty()) << "The configured Assimp test fixture directory is unavailable.";
    const auto sourceRoot = assimpModels.parent_path() / "models-nonbsd" / "FBX" / "2013_ASCII";
    const auto sourceFbx = sourceRoot / "jeep1.fbx";
    ASSERT_TRUE(std::filesystem::is_regular_file(sourceFbx)) << sourceFbx;
    const auto root = MakeAssetDatabaseRoot();
    const auto model = root / "Assets/Models/jeep1.fbx";
    auto source = ReadTextFile(sourceFbx);
    ASSERT_NE(source.find("jeep1.jpg"), std::string::npos);
    for (auto offset = source.find("jeep1.jpg"); offset != std::string::npos; offset = source.find("jeep1.jpg", offset + 9))
        source.replace(offset, 9, "jeep1.png");
    WriteTextFile(model, source);
    WriteBinaryFile(model.parent_path() / "jeep1.png", TinyPng());
    auto meta = NLS::Core::AssetMeta::CreateForAsset(model);
    meta.settings["MODEL_FBX_READER"] = reader;
    ASSERT_TRUE(meta.Save(NLS::Core::GetAssetMetaPath(model)));

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ImportProgressTracker tracker;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/jeep1.fbx", tracker, databaseRoots));

    const auto sourceId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/jeep1.fbx", databaseRoots));
    const auto manifest = LoadPersistedArtifactManifest(root, sourceId);
    ASSERT_TRUE(manifest.has_value());
    EXPECT_TRUE(ContainsManifestDependency(*manifest, NLS::Core::AssetDependencyKind::SourceFileHash, "Assets/Models/jeep1.fbx"));
    EXPECT_TRUE(ContainsManifestDependency(*manifest, NLS::Core::AssetDependencyKind::SourceFileHash, "Assets/Models/jeep1.png"));

    const auto allAssets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/jeep1.fbx", databaseRoots);
    const auto meshAsset = std::find_if(
        allAssets.begin(),
        allAssets.end(),
        [](const AssetDatabaseRecord& asset)
        {
            return asset.artifactType == NLS::Core::ArtifactType::Mesh;
        });
    ASSERT_NE(meshAsset, allAssets.end());
    const auto meshArtifact = NLS::Render::LoadMeshArtifact(meshAsset->artifactPath);
    ASSERT_TRUE(meshArtifact.has_value());
    EXPECT_GT(meshArtifact->vertices.size(), 0u);
    EXPECT_GT(meshArtifact->indices.size(), 0u);

    std::filesystem::remove_all(root);
}

} // namespace
#endif

#if NLS_HAS_ASSIMP_FBX_IMPORTER
TEST(AssetDatabaseTests, ImportedAssimpModelManifestRecordsParserTextureDependencies)
{
    VerifyFbxTextureDependencies("assimp");
}
#endif

#if NLS_HAS_AUTODESK_FBX_SDK
TEST(AssetDatabaseTests, ImportedAutodeskModelManifestRecordsParserTextureDependencies)
{
    VerifyFbxTextureDependencies("autodesk");
}
#endif

TEST(AssetDatabaseTests, FailedAssimpModelImportDoesNotCommitEmptyArtifacts)
{
    using namespace NLS::Editor;

    EnsureAssetDatabaseTestDriver();
    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "Broken.fbx", "not a valid fbx model");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ImportProgressTracker tracker;
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Broken.fbx", tracker, databaseRoots));

    NLS::Core::ImportedAssetDB artifactDatabase;
    if (artifactDatabase.Load(root / "Library" / "ArtifactDB"))
    {
        const auto sourceId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Broken.fbx", databaseRoots));
        EXPECT_FALSE(artifactDatabase.BuildManifestForSource(sourceId).has_value());
    }
    EXPECT_FALSE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Models/Broken.fbx", databaseRoots).has_value());

    bool reportedFailure = false;
    for (const auto& event : tracker.GetEvents({1u}))
    {
        if (event.terminalStatus == ImportJobTerminalStatus::Failed)
            reportedFailure = true;
    }
    EXPECT_TRUE(reportedFailure);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ImportedModelMeshArtifactKeepsStaticPrimitivesAsSections)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Models" / "TwoTriangles.gltf",
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [
                { "nodes": [0] }
            ],
            "buffers": [
                {
                    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAAAAAAAAAAAAIA/AAAAPwAAgD8AAAAAAAAAPwAAAAAAAIA/AAABAAIA",
                    "byteLength": 84
                }
            ],
            "bufferViews": [
                { "buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962 },
                { "buffer": 0, "byteOffset": 36, "byteLength": 6, "target": 34963 },
                { "buffer": 0, "byteOffset": 42, "byteLength": 36, "target": 34962 },
                { "buffer": 0, "byteOffset": 78, "byteLength": 6, "target": 34963 }
            ],
            "accessors": [
                { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" },
                { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR" }
            ],
            "meshes": [
                {
                    "name": "Double",
                    "primitives": [
                        { "attributes": { "POSITION": 0 }, "indices": 1 },
                        { "attributes": { "POSITION": 2 }, "indices": 3 }
                    ]
                }
            ],
            "nodes": [
                { "name": "DoubleRoot", "mesh": 0 }
            ]
        })");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/TwoTriangles.gltf", databaseRoots));

    const auto importedAssets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/TwoTriangles.gltf", databaseRoots);
    std::vector<const AssetDatabaseRecord*> meshRecords;
    for (const auto& record : importedAssets)
        if (record.artifactType == NLS::Core::ArtifactType::Mesh)
            meshRecords.push_back(&record);
    ASSERT_EQ(meshRecords.size(), 1u);
    const auto meshArtifact = NLS::Render::LoadMeshArtifact(meshRecords.front()->artifactPath);
    ASSERT_TRUE(meshArtifact.has_value());
    EXPECT_EQ(meshArtifact->vertices.size(), 6u);
    EXPECT_EQ(meshArtifact->indices.size(), 6u);
    ASSERT_EQ(meshArtifact->subMeshes.size(), 2u);
    for (uint32_t i = 0; i < 2; ++i)
    {
        EXPECT_EQ(meshArtifact->subMeshes[i].firstIndex, 3u * i);
        EXPECT_EQ(meshArtifact->subMeshes[i].indexCount, 3u);
        EXPECT_EQ(meshArtifact->subMeshes[i].materialIndex, i);
    }

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ReimportAssetRefreshesStaleNativeMeshArtifact)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto assetPath = root / "Assets" / "Models" / "Reimported.gltf";
    WriteTextFile(
        assetPath,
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
            "meshes": [
                {
                    "name": "Single",
                    "primitives": [
                        { "attributes": { "POSITION": 0 }, "indices": 1 }
                    ]
                }
            ],
            "nodes": [
                { "name": "SingleRoot", "mesh": 0 }
            ]
        })");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Reimported.gltf", databaseRoots));
    const auto initialMeshRecords = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/Reimported.gltf", databaseRoots);
    const auto initialMesh = std::find_if(initialMeshRecords.begin(), initialMeshRecords.end(),
        [](const AssetDatabaseRecord& record)
        {
            return record.artifactType == NLS::Core::ArtifactType::Mesh &&
                record.subAssetKey.find("/primitive/") == std::string::npos;
        });
    ASSERT_NE(initialMesh, initialMeshRecords.end());
    auto meshRecord = NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/Reimported.gltf", initialMesh->subAssetKey, databaseRoots);
    ASSERT_TRUE(meshRecord.has_value());
    const auto meshPath = std::filesystem::path(meshRecord->artifactPath);
    auto meshArtifact = NLS::Render::LoadMeshArtifact(meshPath);
    ASSERT_TRUE(meshArtifact.has_value());
    EXPECT_EQ(meshArtifact->vertices.size(), 3u);

    WriteTextFile(
        assetPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [
                { "nodes": [0] }
            ],
            "buffers": [
                {
                    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAAAAAAAAAAAAIA/AAAAPwAAgD8AAAAAAAAAPwAAAAAAAIA/AAABAAIA",
                    "byteLength": 84
                }
            ],
            "bufferViews": [
                { "buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962 },
                { "buffer": 0, "byteOffset": 36, "byteLength": 6, "target": 34963 },
                { "buffer": 0, "byteOffset": 42, "byteLength": 36, "target": 34962 },
                { "buffer": 0, "byteOffset": 78, "byteLength": 6, "target": 34963 }
            ],
            "accessors": [
                { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" },
                { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR" }
            ],
            "meshes": [
                {
                    "name": "Double",
                    "primitives": [
                        { "attributes": { "POSITION": 0 }, "indices": 1 },
                        { "attributes": { "POSITION": 2 }, "indices": 3 }
                    ]
                }
            ],
            "nodes": [
                { "name": "DoubleRoot", "mesh": 0 }
            ]
        })");

    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Models/Reimported.gltf", databaseRoots));
    const auto reimportedAssets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/Reimported.gltf", databaseRoots);
    std::vector<const AssetDatabaseRecord*> reimportedMeshes;
    for (const auto& record : reimportedAssets)
        if (record.artifactType == NLS::Core::ArtifactType::Mesh)
            reimportedMeshes.push_back(&record);
    // A static mesh keeps one artifact for the whole mesh, refreshed in place by the reimport. Only
    // skinned or morph meshes split into one artifact per primitive.
    ASSERT_EQ(reimportedMeshes.size(), 1u);
    {
        const auto reimportedMeshRecord = NLS::Editor::AssetDatabase::LoadSubAssetAtPath(
            "Assets/Models/Reimported.gltf", reimportedMeshes.front()->subAssetKey, databaseRoots);
        ASSERT_TRUE(reimportedMeshRecord.has_value());
        const auto reimportedMeshArtifact = NLS::Render::LoadMeshArtifact(reimportedMeshRecord->artifactPath);
        ASSERT_TRUE(reimportedMeshArtifact.has_value());
        EXPECT_EQ(reimportedMeshArtifact->vertices.size(), 6u);
        EXPECT_EQ(reimportedMeshArtifact->indices.size(), 6u);
    }

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ReimportAssetRefreshesNativeTextureArtifactsAndCentralIndex)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteMinimalStandardPbr(root);
    const auto assetPath = root / "Assets" / "Models" / "Textured.gltf";
    WriteBinaryFile(root / "Assets" / "Textures" / "HeroBaseColor.png", TinyPng());
    WriteTextFile(
        assetPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "buffers": [{
                "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIA",
                "byteLength": 42
            }],
            "bufferViews": [
                { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
                { "buffer": 0, "byteOffset": 36, "byteLength": 6 }
            ],
            "accessors": [
                { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
            ],
            "images": [
                { "uri": "../Textures/HeroBaseColor.png", "mimeType": "image/png" }
            ],
            "textures": [
                { "source": 0 }
            ],
            "materials": [
                {
                    "name": "HeroMaterial",
                    "pbrMetallicRoughness": {
                        "baseColorTexture": { "index": 0 }
                    }
                }
            ],
            "meshes": [
                {
                    "name": "HeroMesh",
                    "primitives": [
                        { "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 }
                    ]
                }
            ],
            "nodes": [
                { "name": "HeroRoot", "mesh": 0 }
            ]
        })");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Textured.gltf", databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Models/Textured.gltf", databaseRoots));

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(root / "Library" / "ArtifactDB"));
    const auto sourceId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Textured.gltf", databaseRoots));
    const auto textureAssetId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/HeroBaseColor.png", databaseRoots));
    const auto* textureRecord = artifactDatabase.Find(textureAssetId, "texture:main", "win64-dx12");
    if (textureRecord == nullptr)
        textureRecord = artifactDatabase.Find(textureAssetId, "texture:main", "editor");
    ASSERT_NE(textureRecord, nullptr);
    EXPECT_EQ(textureRecord->artifactType, ArtifactType::Texture);
    EXPECT_EQ(textureRecord->loaderId, "texture");
    EXPECT_FALSE(std::filesystem::path(textureRecord->artifactPath).is_absolute());
    EXPECT_TRUE(IsContentStorageArtifactPath(textureRecord->artifactPath)) << textureRecord->artifactPath;
    EXPECT_EQ(textureRecord->artifactPath.find("Library/Artifacts/"), 0u) << textureRecord->artifactPath;

    const auto texturePath = root / textureRecord->artifactPath;
    EXPECT_TRUE(std::filesystem::exists(texturePath));

    const auto textureManifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Textures/HeroBaseColor.png", databaseRoots);
    ASSERT_TRUE(textureManifest.has_value());
    ASSERT_NE(textureManifest->FindSubAsset("texture:main"), nullptr);
    EXPECT_EQ(textureManifest->targetPlatform, textureRecord->targetPlatform);

    const auto textureSubAsset = NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Textures/HeroBaseColor.png", "texture:main", databaseRoots);
    ASSERT_TRUE(textureSubAsset.has_value());
    EXPECT_EQ(textureSubAsset->artifactType, ArtifactType::Texture);
    EXPECT_TRUE(std::filesystem::equivalent(textureSubAsset->artifactPath, texturePath))
        << "Editor lookup: " << textureSubAsset->artifactPath << "; ArtifactDB: " << texturePath;

#if defined(_WIN32)
    // Model compilation reuses the standalone win64-dx12 texture artifact
    // directly (no separate editor-target variant is cooked), and a deferred
    // rebuild of the model must not disturb that central record.
    EXPECT_EQ(artifactDatabase.Find(textureAssetId, "texture:main", "editor"), nullptr);
    NLS::Editor::AssetDatabase::StartAssetEditing(databaseRoots);
    ImportProgressTracker batchProgress;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAssetFromCurrentDatabase("Assets/Models/Textured.gltf", batchProgress, 1u, databaseRoots))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::StopAssetEditing(databaseRoots)) << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));
    const auto batchTexture = NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Textures/HeroBaseColor.png", "texture:main", databaseRoots);
    ASSERT_TRUE(batchTexture.has_value());
    EXPECT_TRUE(std::filesystem::equivalent(batchTexture->artifactPath, texturePath))
        << "Deferred editor lookup: " << batchTexture->artifactPath << "; ArtifactDB: " << texturePath;
    ImportedAssetDB batchDatabase;
    ASSERT_TRUE(batchDatabase.Load(root / "Library" / "ArtifactDB"));
    const auto* batchTextureRecord = batchDatabase.Find(textureAssetId, "texture:main", "win64-dx12");
    ASSERT_NE(batchTextureRecord, nullptr);
    EXPECT_EQ(batchTextureRecord->artifactPath, textureRecord->artifactPath);
#endif

    const auto artifact = NLS::Render::LoadTextureArtifact(texturePath);
    ASSERT_TRUE(artifact.has_value());
    ASSERT_FALSE(artifact->mips.empty());
    EXPECT_EQ(artifact->width, 1u);
    EXPECT_EQ(artifact->height, 1u);
    EXPECT_FALSE(artifact->targetPlatform.empty());
    EXPECT_FALSE(artifact->encoderId.empty());
#if defined(_WIN32) && NLS_HAS_DIRECTXTEX
    EXPECT_EQ(artifact->targetPlatform, "win64-dx12");
    EXPECT_EQ(artifact->format, NLS::Render::TextureFormat::BC1);
    EXPECT_EQ(artifact->encoderId, "directxtex-bc");
#else
    EXPECT_EQ(artifact->format, NLS::Render::TextureFormat::RGBA8);
    EXPECT_EQ(artifact->encoderId, "rgba8-passthrough");
#endif

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.framesInFlight = 1u;
    NLS::Render::Driver driver(settings);
    const ScopedAssetDatabaseDriverService driverService(driver);
    auto explicitDevice = std::make_shared<TextureReimportTestDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    auto* texture = NLS::Render::TextureLoader::Create(
        texturePath.string(),
        NLS::Render::ETextureFilteringMode::LINEAR,
        NLS::Render::ETextureFilteringMode::LINEAR,
        false);
    ASSERT_NE(texture, nullptr);
    EXPECT_EQ(texture->width, artifact->width);
    EXPECT_EQ(texture->height, artifact->height);
    EXPECT_EQ(texture->isMimapped, artifact->mips.size() > 1u);
    EXPECT_EQ(texture->path, texturePath.string());
    EXPECT_GE(explicitDevice->textureCreateCalls, 1u);
    EXPECT_EQ(explicitDevice->lastTextureDesc.format, artifact->format);
    EXPECT_EQ(explicitDevice->lastTextureDesc.mipLevels, artifact->mips.size());
    EXPECT_GT(explicitDevice->lastTextureUploadDesc.dataSize, 0u);

    EXPECT_TRUE(NLS::Render::TextureLoader::Destroy(texture));
    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, StandaloneTextureImportReportsProgressAndInvalidatesWhenPipelineChanges)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteBinaryFile(root / "Assets" / "Textures" / "HeroBaseColor.png", TinyPng());

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    ImportProgressTracker progress;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Textures/HeroBaseColor.png", progress, databaseRoots));
    const auto events = progress.GetEvents({1u});
    for (const auto phase : {ImportPhase::SourceParse, ImportPhase::ArtifactWrite, ImportPhase::Commit})
    {
        EXPECT_TRUE(std::any_of(events.begin(), events.end(), [phase](const auto& event)
            { return event.phase == phase; }));
    }
    ASSERT_FALSE(events.empty());
    EXPECT_EQ(events.back().terminalStatus, ImportJobTerminalStatus::Succeeded);

    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Textures/HeroBaseColor.png", databaseRoots);
    ASSERT_TRUE(manifest.has_value());
    EXPECT_TRUE(std::any_of(
        manifest->dependencies.begin(),
        manifest->dependencies.end(),
        [](const AssetDependencyRecord& dependency)
        {
            return dependency.kind == AssetDependencyKind::PostprocessorVersion &&
                dependency.value == NLS::Core::kExternalTextureBuildPipelineDependencyName &&
                dependency.hashOrVersion ==
                    std::to_string(NLS::Core::kExternalTextureBuildPipelineVersion);
        }))
        << "Standalone texture manifests must carry the same global texture-pipeline version as model textures.";
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Textures/HeroBaseColor.png", false, databaseRoots));

    RemovePersistedArtifactDependency(
        root,
        ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/HeroBaseColor.png", databaseRoots)),
        AssetDependencyKind::PostprocessorVersion,
        NLS::Core::kExternalTextureBuildPipelineDependencyName,
        manifest->targetPlatform);

    const auto restartedRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(restartedRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Textures/HeroBaseColor.png", false, restartedRoots));
    AssetPreimportScheduler scheduler;
    const auto plan = scheduler.BuildPlan(restartedRoots, AssetPreimportReason::EditorStartup);
    EXPECT_NE(
        std::find(plan.assetPaths.begin(), plan.assetPaths.end(), "Assets/Textures/HeroBaseColor.png"),
        plan.assetPaths.end())
        << "A missing texture-pipeline dependency must make the standalone texture startup-dirty.";
    const auto* artifact = manifest->FindPrimaryArtifact();
    ASSERT_NE(artifact, nullptr);
    EXPECT_EQ(artifact->artifactType, ArtifactType::Texture);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, StartupPreimportForcedRebuildIncludesCurrentTextureArtifact)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteBinaryFile(root / "Assets" / "Textures" / "ForceWarm.png", TinyPng());

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Textures/ForceWarm.png", databaseRoots));

    AssetPreimportScheduler scheduler;
    const auto warmPlan = scheduler.BuildPlan(databaseRoots, AssetPreimportReason::EditorStartup);
    EXPECT_EQ(
        std::find(warmPlan.assetPaths.begin(), warmPlan.assetPaths.end(), "Assets/Textures/ForceWarm.png"),
        warmPlan.assetPaths.end());

    AssetPreimportRequest forcedRequest;
    forcedRequest.reason = AssetPreimportReason::EditorStartup;
    forcedRequest.forceRebuildAll = true;
    const auto forcedPlan = scheduler.BuildPlan(databaseRoots, forcedRequest);
    EXPECT_NE(
        std::find(
            forcedPlan.assetPaths.begin(),
            forcedPlan.assetPaths.end(),
            "Assets/Textures/ForceWarm.png"),
        forcedPlan.assetPaths.end());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, FailedReimportKeepsPreviousNativeMeshArtifact)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto assetPath = root / "Assets" / "Models" / "Stable.gltf";
    WriteTextFile(
        assetPath,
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
            "meshes": [
                {
                    "name": "StableMesh",
                    "primitives": [
                        { "attributes": { "POSITION": 0 }, "indices": 1 }
                    ]
                }
            ],
            "nodes": [
                { "name": "StableRoot", "mesh": 0 }
            ]
        })");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Stable.gltf", databaseRoots));
    const auto assets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/Stable.gltf", databaseRoots);
    const auto meshRecord = std::find_if(assets.begin(), assets.end(), [](const auto& asset)
        { return asset.artifactType == NLS::Core::ArtifactType::Mesh; });
    ASSERT_NE(meshRecord, assets.end());
    const auto meshPath = std::filesystem::path(meshRecord->artifactPath);
    auto meshArtifact = NLS::Render::LoadMeshArtifact(meshPath);
    ASSERT_TRUE(meshArtifact.has_value());
    EXPECT_EQ(meshArtifact->vertices.size(), 3u);

    std::filesystem::remove(assetPath);

    EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Models/Stable.gltf", databaseRoots));
    meshArtifact = NLS::Render::LoadMeshArtifact(meshPath);
    ASSERT_TRUE(meshArtifact.has_value());
    EXPECT_EQ(meshArtifact->vertices.size(), 3u);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, FailedReimportRollsBackCommittedArtifactsWhenManifestCannotBeSaved)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto assetPath = root / "Assets" / "Models" / "Transactional.gltf";
    WriteTextFile(
        assetPath,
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
            "meshes": [
                {
                    "name": "StableMesh",
                    "primitives": [
                        { "attributes": { "POSITION": 0 }, "indices": 1 }
                    ]
                }
            ],
            "nodes": [
                { "name": "StableRoot", "mesh": 0 }
            ]
        })");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Transactional.gltf", databaseRoots));
    const auto assets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/Transactional.gltf", databaseRoots);
    const auto meshRecord = std::find_if(assets.begin(), assets.end(), [](const auto& asset)
        { return asset.artifactType == NLS::Core::ArtifactType::Mesh; });
    ASSERT_NE(meshRecord, assets.end());
    const auto meshPath = std::filesystem::path(meshRecord->artifactPath);
    const auto databasePath = root / "Library" / "ArtifactDB";
    auto meshArtifact = NLS::Render::LoadMeshArtifact(meshPath);
    ASSERT_TRUE(meshArtifact.has_value());
    ASSERT_EQ(meshArtifact->vertices.size(), 3u);
    const auto originalMeshBytes = std::filesystem::file_size(meshPath);

    WriteTextFile(
        assetPath,
        R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [
                { "nodes": [0] }
            ],
            "buffers": [
                {
                    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAAAAAAAAAAAAIA/AAAAPwAAgD8AAAAAAAAAPwAAAAAAAIA/AAABAAIA",
                    "byteLength": 84
                }
            ],
            "bufferViews": [
                { "buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962 },
                { "buffer": 0, "byteOffset": 36, "byteLength": 6, "target": 34963 },
                { "buffer": 0, "byteOffset": 42, "byteLength": 36, "target": 34962 },
                { "buffer": 0, "byteOffset": 78, "byteLength": 6, "target": 34963 }
            ],
            "accessors": [
                { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" },
                { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR" }
            ],
            "meshes": [
                {
                    "name": "DoubleMesh",
                    "primitives": [
                        { "attributes": { "POSITION": 0 }, "indices": 1 },
                        { "attributes": { "POSITION": 2 }, "indices": 3 }
                    ]
                }
            ],
            "nodes": [
                { "name": "DoubleRoot", "mesh": 0 }
            ]
        })");

    std::filesystem::remove_all(databasePath);
    WriteTextFile(databasePath, "not an lmdb environment\n");

    EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Models/Transactional.gltf", databaseRoots));
    EXPECT_TRUE(std::filesystem::is_regular_file(databasePath));
    EXPECT_EQ(std::filesystem::file_size(meshPath), originalMeshBytes);

    meshArtifact = NLS::Render::LoadMeshArtifact(meshPath);
    ASSERT_TRUE(meshArtifact.has_value());
    EXPECT_EQ(meshArtifact->vertices.size(), 3u);
    EXPECT_EQ(meshArtifact->indices.size(), 3u);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, FailedPrefabReimportRollsBackCommittedPayloadWhenManifestCannotBeSaved)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto assetPath = root / "Assets" / "Prefabs" / "Transactional.prefab";
    NLS::Engine::GameObject stable("Stable", "Prefab");
    auto stablePrefab = PrefabEditorWorkflow().CreatePrefabFromSelection({
        &stable,
        {},
        ParseAssetId("11111111-1111-4111-8111-111111111111"),
        "Assets/Prefabs/Transactional.prefab"
    });
    ASSERT_EQ(stablePrefab.status, PrefabEditorOperationStatus::Committed);
    WriteTextFile(assetPath, stablePrefab.prefabSourceText);

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Prefabs/Transactional.prefab", databaseRoots));

    const auto prefabRecord = NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Prefabs/Transactional.prefab", "prefab:Transactional", databaseRoots);
    ASSERT_TRUE(prefabRecord.has_value());
    const auto prefabPayloadPath = std::filesystem::path(prefabRecord->artifactPath);
    const auto databasePath = root / "Library" / "ArtifactDB";
    ASSERT_TRUE(std::filesystem::exists(prefabPayloadPath));
    ASSERT_TRUE(std::filesystem::exists(databasePath));
    const auto originalPayloadBytes = std::filesystem::file_size(prefabPayloadPath);

    NLS::Engine::GameObject changed("ChangedWithLongerPayload", "UpdatedPrefabTag");
    auto changedPrefab = PrefabEditorWorkflow().CreatePrefabFromSelection({
        &changed,
        {},
        ParseAssetId("22222222-2222-4222-8222-222222222222"),
        "Assets/Prefabs/Transactional.prefab"
    });
    ASSERT_EQ(changedPrefab.status, PrefabEditorOperationStatus::Committed);
    WriteTextFile(assetPath, changedPrefab.prefabSourceText);
    std::filesystem::remove_all(databasePath);
    WriteTextFile(databasePath, "not an lmdb environment\n");

    EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Prefabs/Transactional.prefab", databaseRoots));
    EXPECT_TRUE(std::filesystem::is_regular_file(databasePath));
    EXPECT_EQ(std::filesystem::file_size(prefabPayloadPath), originalPayloadBytes);

    auto prefab = NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(
        "Assets/Prefabs/Transactional.prefab",
        "prefab:Transactional",
        databaseRoots);
    EXPECT_FALSE(prefab.has_value());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RefreshClearsWarmPrefabStateWhenPersistedManifestCannotBeRead)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto assetPath = root / "Assets" / "Prefabs" / "BrokenManifest.prefab";
    NLS::Engine::GameObject stable("Stable", "Prefab");
    auto stablePrefab = PrefabEditorWorkflow().CreatePrefabFromSelection({
        &stable,
        {},
        ParseAssetId("33333333-3333-4333-8333-333333333333"),
        "Assets/Prefabs/BrokenManifest.prefab"
    });
    ASSERT_EQ(stablePrefab.status, PrefabEditorOperationStatus::Committed);
    WriteTextFile(assetPath, stablePrefab.prefabSourceText);

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Prefabs/BrokenManifest.prefab", databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath("Assets/Prefabs/BrokenManifest.prefab", "prefab:BrokenManifest", databaseRoots)
                    .has_value());

    const auto databasePath = root / "Library" / "ArtifactDB";
    std::filesystem::remove_all(databasePath);
    std::filesystem::create_directories(databasePath);

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath("Assets/Prefabs/BrokenManifest.prefab", "prefab:BrokenManifest", databaseRoots)
                     .has_value());
    ASSERT_FALSE(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots).empty());
    EXPECT_NE(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots).back().message.find("ArtifactDB could not be read"), std::string::npos);
    EXPECT_NE(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots).back().message.find("mdb_env_open"), std::string::npos);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ImportsSameStemGltfAndFbxIntoSeparateGuidArtifactRoots)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Models" / "Sponza.gltf",
        R"({
            "asset": { "version": "2.0" },
            "meshes": [
                {
                    "name": "GltfBody",
                    "primitives": [
                        { "attributes": { "POSITION": 0 } }
                    ]
                }
            ],
            "nodes": [
                { "name": "SponzaGltfRoot", "mesh": 0 }
            ]
        })");
    WriteTextFile(root / "Assets" / "Models" / "Sponza.fbx", "placeholder fbx");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto gltfGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Sponza.gltf", databaseRoots);
    const auto fbxGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Sponza.fbx", databaseRoots);
    ASSERT_FALSE(gltfGuid.empty());
    ASSERT_FALSE(fbxGuid.empty());
    ASSERT_NE(gltfGuid, fbxGuid);

    const auto gltfRoot = NLS::Editor::AssetDatabase::GetArtifactRootForAssetPathForTesting("Assets/Models/Sponza.gltf", databaseRoots);
    const auto fbxRoot = NLS::Editor::AssetDatabase::GetArtifactRootForAssetPathForTesting("Assets/Models/Sponza.fbx", databaseRoots);
    EXPECT_EQ(gltfRoot, root / "Library" / "Artifacts");
    EXPECT_EQ(fbxRoot, root / "Library" / "Artifacts");
    EXPECT_EQ(gltfRoot, fbxRoot);
    EXPECT_NE(gltfRoot, root / "Library" / "Artifacts" / "Sponza");
    EXPECT_NE(fbxRoot, root / "Library" / "Artifacts" / "Sponza");

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, AssetBrowserHidesImportedModelGeneratedPrefabSubAsset)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Models" / "Hero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "meshes": [
                {
                    "name": "Body",
                    "primitives": [
                        { "attributes": { "POSITION": 0 } }
                    ]
                }
            ],
            "nodes": [
                { "name": "HeroRoot", "mesh": 0 }
            ]
        })");

    {
        const auto importerRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(importerRoots));
        RegisterStandardPbrFreshnessOnlyDependency(importerRoots, root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Hero.gltf", importerRoots));
    }

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto entries = BuildAssetBrowserSubAssetEntries(*NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots), "Assets/Models/Hero.gltf");
    EXPECT_TRUE(std::none_of(
        entries.begin(),
        entries.end(),
        [](const AssetBrowserSubAssetEntry& entry)
        {
            return entry.artifactType == ArtifactType::Prefab || entry.subAssetKey.rfind("prefab:", 0) == 0;
        }));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, InspectorModelLODSettingsExposeHlodProxyToggle)
{
    using namespace NLS::Editor;

    // Default: offline HLOD proxy generation is on so enableHLOD works out of the
    // box. The Inspector view must surface the toggle and persist it.
    auto view = BuildModelLODInspectorView({});
    EXPECT_TRUE(view.generateHlodProxies);

    std::map<std::string, std::string> serialized;
    view.generateHlodProxies = false;
    StoreModelLODInspectorSettings(serialized, view);
    ASSERT_TRUE(serialized.contains("GENERATE_HLOD_PROXIES"));
    EXPECT_EQ(serialized.at("GENERATE_HLOD_PROXIES"), "false");

    // Round-trips back through the model importer settings and the scene settings.
    const auto settings = NLS::Editor::ModelImporterSettingsFromSerialized(serialized);
    EXPECT_FALSE(settings.generateHlodProxies);
    const auto sceneSettings = NLS::Editor::ToSceneImportSettings(serialized);
    EXPECT_FALSE(sceneSettings.generateHlodProxies);

    // A missing key defaults to enabled rather than silently disabling proxies.
    const auto missing = BuildModelLODInspectorView({});
    EXPECT_TRUE(missing.generateHlodProxies);
    const auto missingSettings = NLS::Editor::ModelImporterSettingsFromSerialized({});
    EXPECT_TRUE(missingSettings.generateHlodProxies);
}

TEST(AssetDatabaseTests, AssetBrowserExposesImportedModelReferenceableSubAssetsForInspectorDrag)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Models" / "Hero.gltf", R"({"asset":{"version":"2.0"}})");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto modelId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Hero.gltf", databaseRoots));
    ArtifactManifest manifest;
    manifest.sourceAssetId = modelId;
    manifest.importerId = "scene-model";
    manifest.importerVersion = NLS::Core::GetCurrentImporterVersion(NLS::Core::AssetType::ModelScene);
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = "model:Hero";
    auto makeSafeArtifact = [modelId](
        const std::string& subAssetKey,
        const ArtifactType artifactType,
        const std::string& loaderId)
    {
        return MakeArtifact(modelId, subAssetKey, artifactType, loaderId);
    };
    manifest.subAssets.push_back(makeSafeArtifact("model:Hero", ArtifactType::Model, "model"));
    manifest.subAssets.push_back(makeSafeArtifact("prefab:Hero", ArtifactType::Prefab, "prefab"));
    manifest.subAssets.push_back(makeSafeArtifact("mesh:Body", ArtifactType::Mesh, "mesh"));
    manifest.subAssets.push_back(makeSafeArtifact("material:Body", ArtifactType::Material, "material"));
    manifest.subAssets.push_back(makeSafeArtifact("texture:Albedo", ArtifactType::Texture, "texture"));
    manifest.subAssets.push_back(makeSafeArtifact("shader:HeroSurface", ArtifactType::Shader, "shader"));
    manifest.subAssets.push_back(makeSafeArtifact("distance-field:Body", ArtifactType::MeshDistanceField, "mesh-distance-field"));
    WriteManifestArtifactFiles(root, manifest);
    AddCurrentSourceDependencies(root, manifest, "Assets/Models/Hero.gltf");
    AddCurrentExternalTextureBuildPipelineDependency(manifest);
    NLS::Editor::AssetDatabase::AddArtifactManifest(manifest, databaseRoots);

    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Models/Hero.gltf", false, databaseRoots));
    ASSERT_EQ(NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/Hero.gltf", databaseRoots).size(), 7u);
    const auto entries = BuildAssetBrowserSubAssetEntries(*NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots), "Assets/Models/Hero.gltf");
    ASSERT_EQ(entries.size(), 4u);

    EXPECT_EQ(entries[0].displayName, "Body");
    EXPECT_EQ(entries[0].sourceAssetPath, "Assets/Models/Hero.gltf");
    EXPECT_EQ(entries[0].subAssetKey, "mesh:Body");
    EXPECT_EQ(entries[0].dragResourcePath, "Assets/Models/Hero.gltf");
    EXPECT_EQ(entries[0].assetId, modelId);
    EXPECT_EQ(entries[0].artifactType, ArtifactType::Mesh);
    EXPECT_TRUE(entries[0].generatedReadOnly);

    EXPECT_EQ(entries[1].displayName, "Body");
    EXPECT_EQ(entries[1].subAssetKey, "material:Body");
    EXPECT_EQ(entries[1].artifactType, ArtifactType::Material);

    EXPECT_EQ(entries[2].displayName, "Albedo");
    EXPECT_EQ(entries[2].subAssetKey, "texture:Albedo");
    EXPECT_EQ(entries[2].artifactType, ArtifactType::Texture);

    EXPECT_EQ(entries[3].displayName, "HeroSurface");
    EXPECT_EQ(entries[3].subAssetKey, "shader:HeroSurface");
    EXPECT_EQ(entries[3].artifactType, ArtifactType::Shader);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ImportedModelGeneratedPrefabLoadsAndInstantiatesThroughDragDropWorkflow)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(
        root / "Assets" / "Models" / "Hero.gltf",
        R"({
            "asset": { "version": "2.0" },
            "materials": [
                {
                    "name": "HeroMaterial",
                    "pbrMetallicRoughness": {
                        "baseColorFactor": [1.0, 0.2, 0.1, 1.0]
                    }
                }
            ],
            "meshes": [
                {
                    "name": "Body",
                    "primitives": [
                        {
                            "attributes": { "POSITION": 0 },
                            "material": 0
                        }
                    ]
                }
            ],
            "nodes": [
                { "name": "HeroRoot", "mesh": 0 }
            ]
        })");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Hero.gltf", databaseRoots));

    auto prefab = NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath("Assets/Models/Hero.gltf", "prefab:Hero", databaseRoots);
    ASSERT_TRUE(prefab.has_value());
    EXPECT_TRUE(prefab->generatedModelPrefab);
    EXPECT_FALSE(prefab->Validate().HasErrors());

    NLS::Engine::Scene scene;
    AssetDragDropWorkflow workflow;
    const auto sceneId = ParseAssetId("e4040404-0404-4404-8404-040404040404");
    const auto result = workflow.Execute({
        {DragPayloadKind::GeneratedModelPrefabAsset, prefab->assetId, "prefab:Hero", &*prefab},
        {DropTargetKind::Hierarchy, &scene, nullptr, 0u, false},
        sceneId
    });

    ASSERT_EQ(result.status, DragDropOperationStatus::Committed);
    ASSERT_TRUE(result.instance.has_value());
    ASSERT_NE(result.instance->instanceRoot, nullptr);
    EXPECT_EQ(result.instance->instanceRoot->GetName(), "HeroRoot");
    ASSERT_EQ(scene.GetGameObjects().size(), 1u);
    EXPECT_EQ(scene.GetGameObjects().front(), result.instance->instanceRoot);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, EditorDragDropBridgeInstantiatesPreimportedModelGeneratedPrefab)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const std::string bridgeHeroGltf = R"({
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
            "meshes": [
                {
                    "name": "Body",
                    "primitives": [
                        {
                            "attributes": { "POSITION": 0 },
                            "indices": 1
                        }
                    ]
                }
            ],
            "nodes": [
                { "name": "BridgeHeroRoot", "mesh": 0 }
            ]
        })";
    WriteTextFile(
        root / "Assets" / "Models" / "BridgeHero.gltf",
        bridgeHeroGltf);

    NLS::Engine::Scene scene;
    EditorAssetDragDropBridge bridge(root / "Assets");
    {
        const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/BridgeHero.gltf", databaseRoots));
    }
    const auto result = bridge.DropModelAssetIntoHierarchy("Models/BridgeHero.gltf", scene);

    ASSERT_TRUE(result.handled);
    ASSERT_EQ(result.dragDrop.status, DragDropOperationStatus::Committed);
    ASSERT_EQ(scene.GetGameObjects().size(), 1u);
    EXPECT_EQ(scene.GetGameObjects().front()->GetName(), "BridgeHeroRoot");
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto prefabRecord = NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Models/BridgeHero.gltf", "prefab:BridgeHero", databaseRoots);
    ASSERT_TRUE(prefabRecord.has_value());
    EXPECT_TRUE(std::filesystem::exists(prefabRecord->artifactPath));
    EXPECT_FALSE(std::filesystem::path(prefabRecord->artifactPath).filename().has_extension());
    EXPECT_TRUE(std::filesystem::exists(root / "Library" / "ArtifactDB"));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, EditorDragDropBridgeInstantiatesGeneratedPrefabSubAssetResource)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const std::string bridgeHeroGltf = R"({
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
            "meshes": [
                {
                    "name": "Body",
                    "primitives": [
                        {
                            "attributes": { "POSITION": 0 },
                            "indices": 1
                        }
                    ]
                }
            ],
            "nodes": [
                { "name": "BridgeHeroRoot", "mesh": 0 }
            ]
        })";
    WriteTextFile(
        root / "Assets" / "Models" / "BridgeHero.gltf",
        bridgeHeroGltf);

    {
        const auto importerRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(importerRoots));
        RegisterStandardPbrFreshnessOnlyDependency(importerRoots, root);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/BridgeHero.gltf", importerRoots));
    }

    NLS::Engine::Scene scene;
    EditorAssetDragDropBridge bridge(root / "Assets");
    const auto result = bridge.DropModelAssetIntoHierarchy(
        "Assets/Models/BridgeHero.gltf#prefab:BridgeHero.prefab",
        scene);

    ASSERT_TRUE(result.handled);
    ASSERT_EQ(result.dragDrop.status, DragDropOperationStatus::Committed);
    ASSERT_EQ(scene.GetGameObjects().size(), 1u);
    EXPECT_EQ(scene.GetGameObjects().front()->GetName(), "BridgeHeroRoot");

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, EditorDragDropBridgeInstantiatesPreimportedPrefabSource)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    NLS::Engine::GameObject gameObject("Lamp", "Prefab");
    const auto created = NLS::Editor::PrefabEditorWorkflow().CreatePrefabFromSelection({
        &gameObject,
        {},
        ParseAssetId("e7070707-0707-4707-8707-070707070707"),
        "Assets/Prefabs/Lamp.prefab"
    });
    ASSERT_EQ(created.status, NLS::Editor::PrefabEditorOperationStatus::Committed);

    {
        const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateTextAsset(
            created.prefabSourceText,
            "Assets/Prefabs/Lamp.prefab",
            ParseAssetId("e8080808-0808-4808-8808-080808080808"),
            databaseRoots));
    }

    NLS::Engine::Scene scene;
    EditorAssetDragDropBridge bridge(root / "Assets");
    {
        const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Prefabs/Lamp.prefab", databaseRoots));
    }
    const auto result = bridge.DropModelAssetIntoHierarchy("Assets/Prefabs/Lamp.prefab", scene);

    ASSERT_TRUE(result.handled);
    ASSERT_EQ(result.dragDrop.status, DragDropOperationStatus::Committed)
        << (result.dragDrop.diagnostics.empty() ? std::string{} : result.dragDrop.diagnostics.front().message);
    ASSERT_EQ(scene.GetGameObjects().size(), 1u);
    EXPECT_EQ(scene.GetGameObjects().front()->GetName(), "Lamp");

    WriteTextFile(root / "Assets" / "Prefabs" / "Lamp.prefab", created.prefabSourceText + "\n");
    NLS::Engine::Scene staleScene;
    const auto stale = bridge.DropModelAssetIntoHierarchy("Assets/Prefabs/Lamp.prefab", staleScene);
    EXPECT_NE(stale.dragDrop.status, DragDropOperationStatus::Committed);
    EXPECT_TRUE(staleScene.GetGameObjects().empty());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, StartupPreimportRepairsCorruptedPrefabArtifact)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    NLS::Engine::GameObject object("Lamp", "Prefab");
    const auto created = PrefabEditorWorkflow().CreatePrefabFromSelection({
        &object, {}, ParseAssetId("e7070707-0707-4707-8707-070707070707"), "Assets/Prefabs/Lamp.prefab"});
    ASSERT_EQ(created.status, PrefabEditorOperationStatus::Committed);
    WriteTextFile(root / "Assets" / "Prefabs" / "Lamp.prefab", created.prefabSourceText);

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Prefabs/Lamp.prefab", databaseRoots));
    const auto path = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath("Assets/Prefabs/Lamp.prefab", "prefab:Lamp", databaseRoots);
    ASSERT_FALSE(path.empty());
    WriteTextFile(path, "corrupt prefab artifact");
    ASSERT_FALSE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath("Assets/Prefabs/Lamp.prefab", "prefab:Lamp", databaseRoots));

    ImportProgressTracker tracker;
    ASSERT_TRUE(AssetPreimportScheduler().Run(databaseRoots, tracker, AssetPreimportReason::EditorStartup))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath("Assets/Prefabs/Lamp.prefab", "prefab:Lamp", databaseRoots));
    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, DependencyQueriesReturnDirectAndRecursiveAssetPaths)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Prefabs" / "Hero.prefab", "{}");
    WriteTextFile(root / "Assets" / "Materials" / "Body.mat", "material");
    WriteTextFile(root / "Assets" / "Textures" / "Body.png", "texture");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto prefabId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Prefabs/Hero.prefab", databaseRoots));
    const auto materialId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/Body.mat", databaseRoots));
    const auto textureId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/Body.png", databaseRoots));

    ArtifactManifest prefabManifest;
    prefabManifest.sourceAssetId = prefabId;
    prefabManifest.targetPlatform = "editor";
    prefabManifest.primarySubAssetKey = "prefab:Hero";
    prefabManifest.subAssets.push_back(MakeArtifact(prefabId, "prefab:Hero", ArtifactType::Prefab, "prefab"));
    prefabManifest.dependencies.push_back({AssetDependencyKind::ImportedArtifact, materialId.ToString(), "material:Body"});

    ArtifactManifest materialManifest;
    materialManifest.sourceAssetId = materialId;
    materialManifest.targetPlatform = "editor";
    materialManifest.primarySubAssetKey = "material:Body";
    materialManifest.subAssets.push_back(MakeArtifact(materialId, "material:Body", ArtifactType::Material, "material"));
    materialManifest.dependencies.push_back({AssetDependencyKind::ImportedArtifact, textureId.ToString(), "texture:Body"});

    NLS::Editor::AssetDatabase::AddArtifactManifest(prefabManifest, databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(materialManifest, databaseRoots);

    EXPECT_EQ(
        NLS::Editor::AssetDatabase::GetDependencies("Assets/Prefabs/Hero.prefab", false, databaseRoots),
        std::vector<std::string>({"Assets/Materials/Body.mat"}));

    EXPECT_EQ(
        NLS::Editor::AssetDatabase::GetDependencies("Assets/Prefabs/Hero.prefab", true, databaseRoots),
        std::vector<std::string>({"Assets/Materials/Body.mat", "Assets/Textures/Body.png"}));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, SearchFiltersUseNameTypeLabelFolderAndDeterministicOrdering)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Characters" / "Hero.prefab", "{}");
    WriteTextFile(root / "Assets" / "Characters" / "Hero.mat", "material");
    WriteTextFile(root / "Assets" / "Environment" / "HeroRock.prefab", "{}");
    WriteTextFile(root / "Assets" / "Characters" / "Villain.prefab", "{}");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::SetLabels("Assets/Characters/Hero.prefab", {"character", "player"}, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::SetLabels("Assets/Environment/HeroRock.prefab", {"environment"}, databaseRoots));

    EXPECT_EQ(
        NLS::Editor::AssetDatabase::FindAssets("name:Hero type:prefab label:character", {"Assets/Characters"}, databaseRoots),
        std::vector<std::string>({"Assets/Characters/Hero.prefab"}));

    EXPECT_EQ(
        NLS::Editor::AssetDatabase::FindAssets("type:prefab", {}, databaseRoots),
        std::vector<std::string>({"Assets/Characters/Hero.prefab",
                                  "Assets/Characters/Villain.prefab",
                                  "Assets/Environment/HeroRock.prefab"}));

    EXPECT_EQ(
        NLS::Editor::AssetDatabase::GetLabels("Assets/Characters/Hero.prefab", databaseRoots),
        std::vector<std::string>({"character", "player"}));
    EXPECT_EQ(
        NLS::Editor::AssetDatabase::GetAllLabels(databaseRoots),
        std::vector<std::string>({"character", "environment", "player"}));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, BundleMetadataMapsToRuntimeAssetPacks)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;
    using namespace NLS::Engine;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Prefabs" / "Hero.prefab", "{}");
    WriteTextFile(root / "Assets" / "Materials" / "Hero.mat", "material");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::SetAssetPackNameAndVariant("Assets/Prefabs/Hero.prefab", "characters", "hd", databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::SetAssetPackNameAndVariant("Assets/Materials/Hero.mat", "characters", "hd", databaseRoots));

    const auto prefabId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Prefabs/Hero.prefab", databaseRoots));
    const auto materialId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/Hero.mat", databaseRoots));

    ArtifactManifest prefabManifest;
    prefabManifest.sourceAssetId = prefabId;
    prefabManifest.targetPlatform = "win64";
    prefabManifest.primarySubAssetKey = "prefab:Hero";
    prefabManifest.subAssets.push_back(MakeArtifact(prefabId, "prefab:Hero", ArtifactType::Prefab, "prefab", {}, {}, "win64"));

    ArtifactManifest materialManifest;
    materialManifest.sourceAssetId = materialId;
    materialManifest.targetPlatform = "win64";
    materialManifest.primarySubAssetKey = "material:Hero";
    materialManifest.subAssets.push_back(MakeArtifact(materialId, "material:Hero", ArtifactType::Material, "material", {}, {}, "win64"));

    NLS::Editor::AssetDatabase::AddArtifactManifest(prefabManifest, databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(materialManifest, databaseRoots);

    const auto packInfo = NLS::Editor::AssetDatabase::GetAssetPackNameAndVariant("Assets/Prefabs/Hero.prefab", databaseRoots);
    ASSERT_TRUE(packInfo.has_value());
    EXPECT_EQ(packInfo->name, "characters");
    EXPECT_EQ(packInfo->variant, "hd");

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(prefabManifest);
    builder.AddArtifactManifest(materialManifest);
    const auto result = builder.BuildAssetPacks(NLS::Editor::AssetDatabase::GetAssetPackBuildInputs(databaseRoots), "win64");

    ASSERT_FALSE(result.diagnostics.HasErrors());
    ASSERT_EQ(result.manifest.assetPacks.size(), 1u);
    EXPECT_EQ(result.manifest.assetPacks[0].packName, "characters");
    EXPECT_EQ(result.manifest.assetPacks[0].packVariant, "hd");
    EXPECT_EQ(result.manifest.assetPacks[0].entries.size(), 2u);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, AssetPacksIncludeDependencyClosureLoaderHashesAndVariants)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;
    using namespace NLS::Engine;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Prefabs" / "Hero.prefab", "{}");
    WriteTextFile(root / "Assets" / "Prefabs" / "Villain.prefab", "{}");
    WriteTextFile(root / "Assets" / "Materials" / "Body.mat", "material");
    WriteTextFile(root / "Assets" / "Textures" / "Body.png", "texture");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::SetAssetPackNameAndVariant("Assets/Prefabs/Hero.prefab", "characters", "hd", databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::SetAssetPackNameAndVariant("Assets/Materials/Body.mat", "characters", "hd", databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::SetAssetPackNameAndVariant("Assets/Prefabs/Villain.prefab", "characters", "sd", databaseRoots));

    const auto prefabId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Prefabs/Hero.prefab", databaseRoots));
    const auto villainId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Prefabs/Villain.prefab", databaseRoots));
    const auto materialId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/Body.mat", databaseRoots));
    const auto textureId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Textures/Body.png", databaseRoots));

    ArtifactManifest prefabManifest;
    prefabManifest.sourceAssetId = prefabId;
    prefabManifest.targetPlatform = "win64";
    prefabManifest.primarySubAssetKey = "prefab:Hero";
    prefabManifest.subAssets.push_back(MakeArtifact(
        prefabId,
        "prefab:Hero",
        ArtifactType::Prefab,
        "prefab",
        "Artifacts/11/1111111111111111111111111111111111111111111111111111111111111111",
        "sha256:hero-prefab",
        "win64"));
    prefabManifest.dependencies.push_back({AssetDependencyKind::ImportedArtifact, materialId.ToString(), "material:Body"});

    ArtifactManifest materialManifest;
    materialManifest.sourceAssetId = materialId;
    materialManifest.targetPlatform = "win64";
    materialManifest.primarySubAssetKey = "material:Body";
    materialManifest.subAssets.push_back(MakeArtifact(
        materialId,
        "material:Body",
        ArtifactType::Material,
        "material",
        "Artifacts/22/2222222222222222222222222222222222222222222222222222222222222222",
        "sha256:body-material",
        "win64"));
    materialManifest.dependencies.push_back({AssetDependencyKind::ImportedArtifact, textureId.ToString(), "texture:Body"});

    ArtifactManifest textureManifest;
    textureManifest.sourceAssetId = textureId;
    textureManifest.targetPlatform = "win64";
    textureManifest.primarySubAssetKey = "texture:Body";
    textureManifest.subAssets.push_back(MakeArtifact(
        textureId,
        "texture:Body",
        ArtifactType::Texture,
        "texture",
        "Artifacts/33/3333333333333333333333333333333333333333333333333333333333333333",
        "sha256:body-texture",
        "win64"));

    ArtifactManifest villainManifest;
    villainManifest.sourceAssetId = villainId;
    villainManifest.targetPlatform = "win64";
    villainManifest.primarySubAssetKey = "prefab:Villain";
    villainManifest.subAssets.push_back(MakeArtifact(
        villainId,
        "prefab:Villain",
        ArtifactType::Prefab,
        "prefab",
        "Artifacts/44/4444444444444444444444444444444444444444444444444444444444444444",
        "sha256:villain-prefab",
        "win64"));

    NLS::Editor::AssetDatabase::AddArtifactManifest(prefabManifest, databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(materialManifest, databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(textureManifest, databaseRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(villainManifest, databaseRoots);

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(prefabManifest);
    builder.AddArtifactManifest(materialManifest);
    builder.AddArtifactManifest(textureManifest);
    builder.AddArtifactManifest(villainManifest);

    const auto result = builder.BuildAssetPacks(NLS::Editor::AssetDatabase::GetAssetPackBuildInputs(databaseRoots), "win64");

    ASSERT_FALSE(result.diagnostics.HasErrors());
    ASSERT_EQ(result.manifest.assetPacks.size(), 2u);

    const auto* hdPack = FindPack(result.manifest, "characters", "hd");
    ASSERT_NE(hdPack, nullptr);
    ASSERT_EQ(hdPack->entries.size(), 3u);

    const auto* prefabEntry = FindPackEntry(*hdPack, prefabId, "prefab:Hero");
    ASSERT_NE(prefabEntry, nullptr);
    EXPECT_EQ(prefabEntry->artifactType, ArtifactType::Prefab);
    EXPECT_EQ(prefabEntry->loaderId, "prefab");
    EXPECT_EQ(prefabEntry->artifactPath, "Artifacts/11/1111111111111111111111111111111111111111111111111111111111111111");
    EXPECT_EQ(prefabEntry->contentHash, "sha256:hero-prefab");
    EXPECT_TRUE(ContainsDependency(prefabEntry->dependencies, materialId, "material:Body"));

    const auto* materialEntry = FindPackEntry(*hdPack, materialId, "material:Body");
    ASSERT_NE(materialEntry, nullptr);
    EXPECT_EQ(materialEntry->loaderId, "material");
    EXPECT_EQ(materialEntry->contentHash, "sha256:body-material");
    EXPECT_TRUE(ContainsDependency(materialEntry->dependencies, textureId, "texture:Body"));

    const auto* textureEntry = FindPackEntry(*hdPack, textureId, "texture:Body");
    ASSERT_NE(textureEntry, nullptr);
    EXPECT_EQ(textureEntry->loaderId, "texture");
    EXPECT_EQ(textureEntry->contentHash, "sha256:body-texture");
    EXPECT_TRUE(textureEntry->dependencies.empty());

    const auto* sdPack = FindPack(result.manifest, "characters", "sd");
    ASSERT_NE(sdPack, nullptr);
    ASSERT_EQ(sdPack->entries.size(), 1u);
    EXPECT_NE(FindPackEntry(*sdPack, villainId, "prefab:Villain"), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RuntimeLoadsPackagedAssetsFromManifestAndRejectsEditorOnlyApis)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;
    using namespace NLS::Engine;

    const auto root = MakeAssetDatabaseRoot();
    WriteTextFile(root / "Assets" / "Prefabs" / "Hero.prefab", "{}");

    const auto prefabId = NLS::Core::AssetId::New();
    RuntimeAssetManifest manifest;
    manifest.targetPlatform = "win64";
    manifest.entries.push_back({
        prefabId,
        "prefab:Hero",
        ArtifactType::Prefab,
        "prefab",
        (std::filesystem::path("Artifacts") /
            NLS::Core::BuildArtifactStorageRelativePath(
                "1111111111111111111111111111111111111111111111111111111111111111")).generic_string(),
        "sha256:hero-prefab",
        {}
    });

    RuntimeAssetDatabase runtimeDatabase(manifest);
    const auto* entry = runtimeDatabase.Resolve({prefabId, "prefab:Hero"});
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->loaderId, "prefab");
    EXPECT_EQ(entry->contentHash, "sha256:hero-prefab");
    EXPECT_TRUE(IsRuntimePackagedAssetPath(entry->artifactPath));

    EXPECT_TRUE(IsRuntimeAssetApiAvailable("RuntimeAssetDatabase.Resolve"));
    EXPECT_FALSE(IsRuntimeAssetApiAvailable("AssetDatabase.Refresh"));
    EXPECT_FALSE(IsRuntimeAssetApiAvailable("AssetDatabase.ImportAsset"));
    EXPECT_FALSE(IsRuntimeAssetApiAvailable("AssetImporter.SaveAndReimport"));
    EXPECT_FALSE(IsRuntimeAssetApiAvailable("ModelImporter.SaveAndReimport"));
    EXPECT_FALSE(IsRuntimeAssetApiAvailable("TextureImporter.SaveAndReimport"));

    const auto runtimeRoots = NLS::Editor::MakeEditorAssetRoots({root});
    EXPECT_FALSE(NLS::Editor::AssetDatabase::Refresh(runtimeRoots, NLS::Editor::AssetDatabaseAccessMode::Runtime));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Prefabs/Hero.prefab", runtimeRoots, NLS::Editor::AssetDatabaseAccessMode::Runtime));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Prefabs/Hero.prefab", runtimeRoots, NLS::Editor::AssetDatabaseAccessMode::Runtime).empty());
    EXPECT_FALSE(NLS::Editor::AssetDatabase::SetAssetPackNameAndVariant("Assets/Prefabs/Hero.prefab", "characters", "hd", runtimeRoots, NLS::Editor::AssetDatabaseAccessMode::Runtime));
    EXPECT_TRUE(ContainsAssetDiagnosticCode(
        NLS::Editor::AssetDatabase::GetDiagnostics(runtimeRoots, NLS::Editor::AssetDatabaseAccessMode::Runtime),
        "assetdatabase-editor-api-unavailable-at-runtime"));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, CreateAddExtractAndContainmentUseAssetObjectSemantics)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);
    AssetObjectRecord material;
    material.name = "HeroMaterial";
    material.artifactType = ArtifactType::Material;
    material.loaderId = "material";
    material.serializedPayload = "shaderLabMaterialVersion=1\n"
                                 "shader=Assets/Engine/Shaders/ShaderLab/StandardPBR.shader\n"
                                 "property _BaseColor Color 1 1 1 1\n";

    ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateAsset(material, "Assets/Materials/Hero.mat", databaseRoots));
    const auto materialSourcePath = root / "Assets" / "Materials" / "Hero.mat";
    ASSERT_TRUE(std::filesystem::exists(materialSourcePath));
    const auto materialSourceBytes = ReadBinaryFile(materialSourcePath);
    const auto materialSourceContainer = ReadSerializedFile(
        materialSourceBytes,
        ArtifactType::Material,
        1u);
    ASSERT_TRUE(materialSourceContainer.has_value());
    EXPECT_EQ(materialSourceContainer->metadata.schemaName, "material");
    EXPECT_EQ(materialSourceContainer->metadata.subAssetKey, "material:HeroMaterial");
    EXPECT_EQ(materialSourceContainer->metadata.displayName, "HeroMaterial");
    EXPECT_EQ(
        std::string(materialSourceContainer->payload.begin(), materialSourceContainer->payload.end()),
        material.serializedPayload);
    const auto materialGuid = NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Materials/Hero.mat", databaseRoots);
    ASSERT_FALSE(materialGuid.empty());
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Materials/Hero.mat", false, databaseRoots));

    const auto mainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Materials/Hero.mat", databaseRoots);
    ASSERT_TRUE(mainAsset.has_value());
    EXPECT_EQ(mainAsset->artifactType, ArtifactType::Material);
    EXPECT_TRUE(NLS::Editor::AssetDatabase::Contains(*mainAsset, databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsMainAsset(*mainAsset, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsSubAsset(*mainAsset, databaseRoots));
    EXPECT_FALSE(std::filesystem::path(mainAsset->artifactPath).filename().has_extension());

    const auto materialManifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Materials/Hero.mat", databaseRoots);
    ASSERT_TRUE(materialManifest.has_value());
    EXPECT_TRUE(std::any_of(
        materialManifest->dependencies.begin(),
        materialManifest->dependencies.end(),
        [&](const AssetDependencyRecord& dependency)
        {
            return dependency.kind == AssetDependencyKind::SourceFileHash && dependency.value == "Assets/Materials/Hero.mat.meta" && dependency.hashOrVersion == BuildArtifactStorageFileNameFromFile(GetAssetMetaPath(materialSourcePath));
        }));
    EXPECT_TRUE(std::any_of(
        materialManifest->dependencies.begin(),
        materialManifest->dependencies.end(),
        [](const AssetDependencyRecord& dependency)
        {
            return dependency.kind == AssetDependencyKind::ImporterVersion &&
                dependency.value == "material" &&
                !dependency.hashOrVersion.empty();
        }));

    AssetObjectRecord embeddedTexture;
    embeddedTexture.name = "EmbeddedMask";
    embeddedTexture.artifactType = ArtifactType::Texture;
    embeddedTexture.loaderId = "texture";
    const auto png = TinyPng();
    embeddedTexture.serializedPayload.assign(png.begin(), png.end());
    auto supplied = std::make_shared<AssetThumbnailComposedImage>();
    supplied->width = 2u;
    supplied->height = 2u;
    supplied->pixels.assign(16u, 255u);
    embeddedTexture.thumbnail = supplied;

    ASSERT_TRUE(NLS::Editor::AssetDatabase::AddObjectToAsset(embeddedTexture, "Assets/Materials/Hero.mat", databaseRoots));
    auto allAssets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Materials/Hero.mat", databaseRoots);
    ASSERT_EQ(allAssets.size(), 2u);
    const auto reloadedMainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Materials/Hero.mat", databaseRoots);
    ASSERT_TRUE(reloadedMainAsset.has_value());
    const auto imported = ReadSerializedFile(ReadBinaryFile(reloadedMainAsset->artifactPath), ArtifactType::Material, 1u);
    ASSERT_TRUE(imported);
    NLS::Render::MaterialAsset decoded;
    std::string error;
    ASSERT_TRUE(NLS::Render::DecodeMaterialArtifact(imported->payload, mainAsset->assetId, decoded, error)) << error;
    EXPECT_EQ(decoded.identity.guid, materialGuid);
    EXPECT_EQ(decoded.shader.path, "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader");
    const auto subAsset = NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Materials/Hero.mat", "texture:EmbeddedMask", databaseRoots);
    ASSERT_TRUE(subAsset.has_value());
    EXPECT_TRUE(NLS::Editor::AssetDatabase::Contains(*subAsset, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsMainAsset(*subAsset, databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsSubAsset(*subAsset, databaseRoots));

    AssetBrowserItem item;
    item.kind = AssetBrowserItemKind::GeneratedSubAsset;
    item.type = AssetBrowserItemType::Texture;
    item.assetId = subAsset->assetId;
    item.sourceAssetPath = subAsset->assetPath;
    item.projectRelativePath = subAsset->assetPath + "::" + subAsset->subAssetKey;
    item.artifactPath = subAsset->artifactPath;
    item.artifactType = subAsset->artifactType;
    item.subAssetKey = subAsset->subAssetKey;
    AssetThumbnailRequestBuildContext previewContext;
    previewContext.assetDatabaseSnapshot = NLS::Editor::AssetDatabase::GetPublishedState(databaseRoots);
    const auto preview = BuildAssetThumbnailRequestForItem(root, item, 128u, previewContext);
    ASSERT_TRUE(preview.has_value());
    const auto cached = EvaluateAssetThumbnailCache(*preview);
    ASSERT_EQ(cached.status, AssetThumbnailCacheStatus::Fresh) << cached.diagnostic;
    ASSERT_TRUE(cached.entry.has_value());
    std::vector<uint8_t> stored;
    EXPECT_TRUE(ReadAssetThumbnailPackEntryBlob(cached.entry->metadataPath, cached.entry->cacheKey, stored));
    EXPECT_NE(stored, png);

    const auto uniquePath = NLS::Editor::AssetDatabase::GenerateUniqueAssetPath("Assets/Materials/Hero.mat", databaseRoots);
    EXPECT_EQ(uniquePath, "Assets/Materials/Hero 1.mat");

    EXPECT_FALSE(AssetDatabase::ExtractAsset(*subAsset, "Assets/Materials/Hero.mat", databaseRoots));
    EXPECT_FALSE(AssetDatabase::ExtractAsset(*subAsset, "Assets/Textures/Invalid.mat", databaseRoots));
    EXPECT_TRUE(AssetDatabase::Contains(*subAsset, databaseRoots));
    EXPECT_FALSE(std::filesystem::exists(root / "Assets/Textures/Invalid.mat"));

    const auto beforeExtraction = ReadBinaryFile(subAsset->artifactPath);
    ASSERT_FALSE(beforeExtraction.empty());
    auto corrupted = beforeExtraction;
    corrupted.back() ^= 1u;
    WriteBinaryFile(subAsset->artifactPath, corrupted);
    EXPECT_FALSE(AssetDatabase::ExtractAsset(*subAsset, "Assets/Textures/Corrupt.png", databaseRoots));
    EXPECT_TRUE(AssetDatabase::Contains(*subAsset, databaseRoots));
    EXPECT_FALSE(std::filesystem::exists(root / "Assets/Textures/Corrupt.png"));
    WriteBinaryFile(subAsset->artifactPath, beforeExtraction);
    AssetDatabase::BeginArtifactDatabaseFlushBatch(databaseRoots);
    ASSERT_TRUE(AssetDatabase::ExtractAsset(*subAsset, "Assets/Textures/ExtractedMask.png", databaseRoots))
        << FormatAssetDiagnostics(AssetDatabase::GetDiagnostics(databaseRoots));
    EXPECT_TRUE(AssetDatabase::Contains(*subAsset, databaseRoots));
    EXPECT_FALSE(AssetDatabase::GetArtifactManifestForAssetPath("Assets/Textures/ExtractedMask.png", databaseRoots));
    ASSERT_TRUE(AssetDatabase::EndArtifactDatabaseFlushBatch(databaseRoots))
        << FormatAssetDiagnostics(AssetDatabase::GetDiagnostics(databaseRoots));
    EXPECT_EQ(ReadBinaryFile(root / "Assets/Textures/ExtractedMask.png"), png);
    EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Materials/Hero.mat", "texture:EmbeddedMask", databaseRoots).has_value());
    const auto extracted = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Textures/ExtractedMask.png", databaseRoots);
    ASSERT_TRUE(extracted.has_value());
    EXPECT_EQ(extracted->artifactType, ArtifactType::Texture);
    EXPECT_TRUE(NLS::Editor::AssetDatabase::Contains(*extracted, databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsNativeAsset(*extracted, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsForeignAsset(*extracted, databaseRoots));

    AssetDatabaseRecord foreign;
    foreign.assetId = AssetId::New();
    foreign.assetPath = "Packages/External/Foreign.mat";
    foreign.subAssetKey = "material:Foreign";
    foreign.artifactType = ArtifactType::Material;
    foreign.mainAsset = true;
    EXPECT_FALSE(NLS::Editor::AssetDatabase::Contains(foreign, databaseRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsForeignAsset(foreign, databaseRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, AddingSubAssetPreservesExistingArtifactDependencies)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;
    const auto root = MakeAssetDatabaseRoot();
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {root};
    const std::string path = "Assets/Materials/Dependency.mat";
    AssetId assetId;
    {
        const auto editorRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(editorRoots));
        AssetObjectRecord material;
        material.name = "Material";
        material.artifactType = ArtifactType::Material;
        material.loaderId = "material";
        RegisterStandardPbrFreshnessOnlyDependency(editorRoots, root);
        material.serializedPayload = "shaderLabMaterialVersion=1\nshader=Assets/Engine/Shaders/ShaderLab/StandardPBR.shader\n";
        ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateAsset(material, path, editorRoots));
        const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(path, editorRoots);
        ASSERT_TRUE(manifest);
        assetId = manifest->sourceAssetId;
    }

    const AssetDependencyRecord dependency {AssetDependencyKind::ImportedArtifact,
        AssetId::New().ToString(), "texture:main"};
    ImportedAssetDB stored;
    const auto databasePath = root / "Library/ArtifactDB";
    ASSERT_TRUE(stored.Load(databasePath)) << stored.GetLastError();
    auto manifest = stored.BuildManifestForSource(assetId, "editor");
    ASSERT_TRUE(manifest);
    ASSERT_TRUE(manifest->subAssets.front().dependencies);
    manifest->subAssets.front().dependencies->push_back(dependency);
    stored.UpsertManifest(*manifest, path, ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(stored.Save(databasePath)) << stored.GetLastError();

    const auto editorRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(editorRoots));
    AssetObjectRecord subAsset;
    subAsset.name = "Child";
    subAsset.artifactType = ArtifactType::Texture;
    subAsset.loaderId = "texture";
    subAsset.serializedPayload = "texture-data";
    ASSERT_TRUE(NLS::Editor::AssetDatabase::AddObjectToAsset(subAsset, path, editorRoots));
    const auto updated = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(path, editorRoots);
    ASSERT_TRUE(updated);
    const auto* original = updated->FindSubAsset(manifest->primarySubAssetKey);
    ASSERT_NE(original, nullptr);
    ASSERT_TRUE(original->dependencies);
    EXPECT_EQ(*original->dependencies, *manifest->subAssets.front().dependencies);
    EXPECT_NE(std::find(original->dependencies->begin(), original->dependencies->end(), dependency), original->dependencies->end());
}

TEST(AssetDatabaseTests, CreationPreservesExistingMetadataAndRollsBackFailedPublication)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;
    const auto root = MakeAssetDatabaseRoot();
    const auto roots = MakeEditorAssetRoots({root});
    ASSERT_TRUE(AssetDatabase::Refresh(roots));
    const std::string path = "Assets/Textures/Created.png";
    const auto metaPath = GetAssetMetaPath(root / path);
    const auto meta = AssetMeta::CreateForAsset(root / path);
    ASSERT_TRUE(meta.Save(metaPath));
    const auto original = ReadBinaryFile(metaPath);
    AssetObjectRecord texture{"Created", ArtifactType::Texture, "texture", "invalid"};
    EXPECT_FALSE(AssetDatabase::CreateAsset(texture, path, roots));
    EXPECT_FALSE(std::filesystem::exists(root / path));
    EXPECT_EQ(ReadBinaryFile(metaPath), original);
    EXPECT_TRUE(AssetDatabase::AssetPathToGUID(path, roots).empty());
    const auto png = TinyPng();
    texture.serializedPayload.assign(png.begin(), png.end());
    AssetDatabase::StartAssetEditing(roots);
    AssetDatabase::StartAssetEditing(roots);
    ASSERT_TRUE(AssetDatabase::CreateAsset(texture, path, roots)) << FormatAssetDiagnostics(AssetDatabase::GetDiagnostics(roots));
    EXPECT_EQ(AssetDatabase::AssetPathToGUID(path, roots), meta.id.ToString());
    ASSERT_TRUE(AssetDatabase::StopAssetEditing(roots));
    EXPECT_FALSE(AssetDatabase::GetArtifactManifestForAssetPath(path, roots));
    ASSERT_TRUE(AssetDatabase::StopAssetEditing(roots));
    ASSERT_TRUE(AssetDatabase::GetArtifactManifestForAssetPath(path, roots));
    EXPECT_EQ(ReadBinaryFile(metaPath), original);

    const std::string rejected = "Assets/Textures/Rejected.png";
    AssetDatabase::BeginArtifactDatabaseFlushBatch(roots);
    ASSERT_TRUE(AssetDatabase::CreateAsset(texture, rejected, roots));
    auto changed = AssetMeta::Load(GetAssetMetaPath(root / rejected));
    ASSERT_TRUE(changed);
    changed->settings["changed"] = "outside transaction";
    ASSERT_TRUE(changed->Save(GetAssetMetaPath(root / rejected)));
    EXPECT_FALSE(AssetDatabase::EndArtifactDatabaseFlushBatch(roots));
    EXPECT_FALSE(AssetDatabase::GetArtifactManifestForAssetPath(rejected, roots));
    EXPECT_FALSE(std::filesystem::exists(root / rejected));
    EXPECT_EQ(AssetMeta::Load(GetAssetMetaPath(root / rejected)), changed);
    EXPECT_TRUE(AssetDatabase::GetArtifactManifestForAssetPath(path, roots));
    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, StandaloneMaterialImportUsesNativePayloadAndRejectsLegacyTextPayload)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    RegisterStandardPbrFreshnessOnlyDependency(databaseRoots, root);

    AssetObjectRecord material;
    material.name = "HeroMaterial";
    material.artifactType = ArtifactType::Material;
    material.loaderId = "material";
    material.serializedPayload =
        "shaderLabMaterialVersion=1\n"
        "shader=Assets/Engine/Shaders/ShaderLab/StandardPBR.shader\n"
        "property _BaseColor Color 1 1 1 1\n";

    ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateAsset(material, "Assets/Materials/Hero.mat", databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Materials/Hero.mat", databaseRoots));

    const auto mainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Materials/Hero.mat", databaseRoots);
    ASSERT_TRUE(mainAsset.has_value());
    const auto canonicalArtifactBytes = ReadBinaryFile(mainAsset->artifactPath);
    const auto canonicalArtifact = ReadSerializedFile(
        canonicalArtifactBytes, ArtifactType::Material, 1u);
    ASSERT_TRUE(canonicalArtifact.has_value());
    NLS::Render::MaterialAsset canonicalMaterial;
    std::string materialDiagnostic;
    ASSERT_TRUE(NLS::Render::DecodeMaterialArtifact(
        canonicalArtifact->payload, mainAsset->assetId, canonicalMaterial, materialDiagnostic))
        << materialDiagnostic;
    EXPECT_EQ(canonicalMaterial.identity.guid, mainAsset->assetId.ToString());
    EXPECT_EQ(canonicalMaterial.shader.path, "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader");

    const auto legacyPath = root / "Assets" / "Materials" / "Legacy.mat";
    WriteTextFile(
        legacyPath,
        "NULLUS_NATIVE_ASSET=1\n"
        "NAME=Legacy\n"
        "SUB_ASSET_KEY=material:Legacy\n"
        "LOADER_ID=material\n"
        "PAYLOAD=<root><shader>?</shader></root>\n");
    auto legacyMeta = AssetMeta::CreateForAsset(legacyPath);
    legacyMeta.importerId = "material";
    ASSERT_TRUE(legacyMeta.Save(GetAssetMetaPath(legacyPath)));

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Materials/Legacy.mat", databaseRoots));
    const auto legacyMainAsset = NLS::Editor::AssetDatabase::LoadMainAssetAtPath("Assets/Materials/Legacy.mat", databaseRoots);
    ASSERT_TRUE(legacyMainAsset.has_value());
    EXPECT_EQ(legacyMainAsset->artifactType, ArtifactType::Unknown);
    EXPECT_TRUE(legacyMainAsset->artifactPath.empty());
    EXPECT_TRUE(ContainsAssetDiagnosticCode(
        NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots),
        "cook-failed"));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ForcedMaterialReimportOnlyRebuildsStaleShaderDependencies)
{
    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "Shader dependency compilation requires an executable DXC compiler.";

    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteMinimalStandardPbr(root);
    const std::string shaderPath = "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader";
    const std::string materialPath = "Assets/Materials/Reimport.mat";
    const auto shaderSource = root / shaderPath;

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset(shaderPath, databaseRoots)) << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));
    AssetObjectRecord material;
    material.name = "Reimport";
    material.artifactType = ArtifactType::Material;
    material.loaderId = "material";
    material.serializedPayload = "shaderLabMaterialVersion=1\nshader=" + shaderPath + "\n";
    ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateAsset(material, materialPath, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset(materialPath, databaseRoots)) << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));

    const auto writeCount = [](const ImportProgressTracker& tracker)
    {
        const auto events = tracker.GetEvents({1u});
        return std::count_if(events.begin(), events.end(), [](const ImportProgressEvent& event)
        {
            return event.phase == ImportPhase::ArtifactWrite;
        });
    };

    ImportProgressTracker currentProgress;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset(materialPath, currentProgress, databaseRoots))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));
    EXPECT_EQ(writeCount(currentProgress), 1)
        << "A forced material reimport must reuse an unchanged shader dependency.";

    WriteTextFile(shaderSource, ReadTextFile(shaderSource) + "\n// changed shader input\n");
    ImportProgressTracker changedProgress;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset(materialPath, changedProgress, databaseRoots))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));
    EXPECT_EQ(writeCount(changedProgress), 2)
        << "A changed shader dependency must still be rebuilt.";

    const auto shader = NLS::Editor::AssetDatabase::LoadMainAssetAtPath(shaderPath, databaseRoots);
    ASSERT_TRUE(shader);
    WriteBinaryFile(shader->artifactPath, {0x00u, 0x01u, 0x02u});
    ImportProgressTracker corruptProgress;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset(materialPath, corruptProgress, databaseRoots))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));
    EXPECT_EQ(writeCount(corruptProgress), 2)
        << "A corrupt shader dependency must not be reused.";
    const auto repaired = NLS::Editor::AssetDatabase::LoadMainAssetAtPath(shaderPath, databaseRoots);
    ASSERT_TRUE(repaired);
    EXPECT_TRUE(ReadSerializedFile(ReadBinaryFile(repaired->artifactPath),
        ArtifactType::Shader, ArtifactSchemaVersion(ArtifactType::Shader)).has_value());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, CreateTextAssetWritesSourceAndPreservesRequestedGuid)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));

    const auto prefabId = ParseAssetId("d1010101-0101-4101-8101-010101010101");
    ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateTextAsset(
        "{\n  \"format\": \"Nullus.ObjectGraph.Prefab\"\n}\n",
        "Assets/Prefabs/TextCreated.prefab",
        prefabId,
        databaseRoots));

    EXPECT_TRUE(std::filesystem::exists(root / "Assets" / "Prefabs" / "TextCreated.prefab"));
    EXPECT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Prefabs/TextCreated.prefab", databaseRoots), prefabId.ToString());
    const auto loaded = AssetMeta::Load(root / "Assets" / "Prefabs" / "TextCreated.prefab.meta");
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->assetType, AssetType::Prefab);
    EXPECT_EQ(loaded->importerId, "prefab");

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ImportPrefabSourceAssetBuildsLoadablePrefabArtifact)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    NLS::Engine::GameObject gameObject("Lamp", "Prefab");
    const auto created = NLS::Editor::PrefabEditorWorkflow().CreatePrefabFromSelection({
        &gameObject,
        {},
        ParseAssetId("e5050505-0505-4505-8505-050505050505"),
        "Assets/Prefabs/Lamp.prefab"
    });
    ASSERT_EQ(created.status, NLS::Editor::PrefabEditorOperationStatus::Committed);
    ASSERT_FALSE(created.prefabSourceText.empty());

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateTextAsset(
        created.prefabSourceText,
        "Assets/Prefabs/Lamp.prefab",
        ParseAssetId("e6060606-0606-4606-8606-060606060606"),
        databaseRoots));

    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Prefabs/Lamp.prefab", databaseRoots));

    const auto allAssets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Prefabs/Lamp.prefab", databaseRoots);
    ASSERT_EQ(allAssets.size(), 1u);
    EXPECT_TRUE(allAssets.front().mainAsset);
    EXPECT_EQ(allAssets.front().subAssetKey, "prefab:Lamp");
    EXPECT_EQ(allAssets.front().artifactType, ArtifactType::Prefab);

    auto prefab = NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath("Assets/Prefabs/Lamp.prefab", "prefab:Lamp", databaseRoots);
    ASSERT_TRUE(prefab.has_value());
    EXPECT_FALSE(prefab->generatedModelPrefab);
    EXPECT_FALSE(prefab->Validate().HasErrors());
    EXPECT_EQ(prefab->graph.root.GetGuid().ToString(), created.artifact->graph.root.GetGuid().ToString());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, LoadsPersistedPrefabArtifactByAssetIdWhenSourcePathIndexIsMissing)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    NLS::Engine::GameObject gameObject("SceneOnlyLamp", "Prefab");
    const auto prefabId = ParseAssetId("e6161616-1616-4616-8616-161616161616");
    const auto created = NLS::Editor::PrefabEditorWorkflow().CreatePrefabFromSelection({
        &gameObject,
        {},
        prefabId,
        "Assets/Prefabs/SceneOnlyLamp.prefab"
    });
    ASSERT_EQ(created.status, NLS::Editor::PrefabEditorOperationStatus::Committed);
    ASSERT_FALSE(created.prefabSourceText.empty());

    {
        const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateTextAsset(
            created.prefabSourceText,
            "Assets/Prefabs/SceneOnlyLamp.prefab",
            prefabId,
            databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Prefabs/SceneOnlyLamp.prefab", databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(
                        "Assets/Prefabs/SceneOnlyLamp.prefab",
                        "prefab:SceneOnlyLamp",
                        databaseRoots)
                        .has_value());
    }

    std::filesystem::remove(root / "Assets" / "Prefabs" / "SceneOnlyLamp.prefab");
    std::filesystem::remove(root / "Assets" / "Prefabs" / "SceneOnlyLamp.prefab.meta");

    {
        const auto manifest = LoadPersistedArtifactManifest(root, prefabId);
        ASSERT_TRUE(manifest.has_value());
        ASSERT_FALSE(manifest->subAssets.empty());
        const auto persistedArtifactPath = manifest->subAssets[0].artifactPath;
        ASSERT_TRUE(NLS::Core::IsContentStorageArtifactPath(persistedArtifactPath));
        ASSERT_EQ(persistedArtifactPath.find("Library/Artifacts/"), 0u);
        ASSERT_FALSE(std::filesystem::path(persistedArtifactPath).is_absolute());
        ASSERT_FALSE(std::filesystem::path(persistedArtifactPath).filename().has_extension());
        ASSERT_TRUE(std::filesystem::is_regular_file(root / persistedArtifactPath));
    }

    const auto freshDatabaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(freshDatabaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::GUIDToAssetPath(prefabId.ToString(), freshDatabaseRoots).empty());

    auto prefab = NLS::Editor::AssetDatabase::LoadPrefabArtifactByAssetId(prefabId, "prefab:SceneOnlyLamp", freshDatabaseRoots);
    ASSERT_TRUE(prefab.has_value());
    EXPECT_EQ(prefab->assetId, prefabId);
    EXPECT_FALSE(prefab->generatedModelPrefab);
    EXPECT_FALSE(prefab->Validate().HasErrors());
    EXPECT_EQ(prefab->graph.root.GetGuid(), created.artifact->graph.root.GetGuid());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, LoadsPersistedPrefabArtifactByAssetIdWithRelativeArtifactPath)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto prefabId = ParseAssetId("e7171717-1717-4717-8717-171717171717");
    const std::string subAssetKey = "prefab:RelativeArtifact";
    NLS::Engine::GameObject gameObject("RelativeArtifact", "Prefab");
    const auto created = NLS::Editor::PrefabEditorWorkflow().CreatePrefabFromSelection({
        &gameObject,
        {},
        prefabId,
        "Assets/Prefabs/RelativeArtifact.prefab"
    });
    ASSERT_EQ(created.status, NLS::Editor::PrefabEditorOperationStatus::Committed);
    ASSERT_FALSE(created.prefabSourceText.empty());

    ArtifactManifest manifest;
    manifest.sourceAssetId = prefabId;
    manifest.importerId = "prefab";
    manifest.importerVersion = GetCurrentImporterVersion(AssetType::Prefab);
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = subAssetKey;
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Prefab;
    metadata.schemaName = "prefab";
    metadata.schemaVersion = 1u;
    metadata.sourceAssetId = prefabId;
    metadata.subAssetKey = subAssetKey;
    metadata.importerId = "prefab";
    metadata.importerVersion = GetCurrentImporterVersion(AssetType::Prefab);
    metadata.targetPlatform = "editor";
    const auto payload = WriteSerializedFile(
        std::move(metadata),
        std::vector<uint8_t>(created.prefabSourceText.begin(), created.prefabSourceText.end()));
    const auto artifactPath = (std::filesystem::path("Library") /
        "Artifacts" /
        BuildArtifactStorageRelativePath(BuildArtifactStorageFileName(payload.data(), payload.size()))).generic_string();
    manifest.subAssets.push_back(MakeArtifact(
        prefabId,
        subAssetKey,
        ArtifactType::Prefab,
        "prefab",
        artifactPath));
    WritePersistedArtifactManifest(root, manifest);
    WriteBinaryFile(root / artifactPath, payload);

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::GUIDToAssetPath(prefabId.ToString(), databaseRoots).empty());

    auto prefab = NLS::Editor::AssetDatabase::LoadPrefabArtifactByAssetId(prefabId, subAssetKey, databaseRoots);
    ASSERT_TRUE(prefab.has_value());
    EXPECT_EQ(prefab->assetId, prefabId);
    EXPECT_FALSE(prefab->Validate().HasErrors());
    EXPECT_EQ(prefab->graph.root.GetGuid(), created.artifact->graph.root.GetGuid());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, TargetedRefreshImportReusesPersistedArtifact)
{
    using namespace NLS::Base;
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto prefabPath = root / "Assets" / "Prefabs" / "CachedReuse.prefab";
    const std::string editorAssetPath = "Assets/Prefabs/CachedReuse.prefab";

    NLS::Engine::GameObject gameObject("CachedReuse", "Prefab");
    const auto created = NLS::Editor::PrefabEditorWorkflow().CreatePrefabFromSelection({
        &gameObject,
        {},
        ParseAssetId("e9191919-1919-4919-8919-191919191919"),
        editorAssetPath
    });
    ASSERT_EQ(created.status, NLS::Editor::PrefabEditorOperationStatus::Committed);
    ASSERT_FALSE(created.prefabSourceText.empty());
    WriteTextFile(prefabPath, created.prefabSourceText);

    std::string previousArtifactPath;
    {
        const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset(editorAssetPath, databaseRoots));
        const auto previous = NLS::Editor::AssetDatabase::LoadSubAssetAtPath(editorAssetPath, "prefab:CachedReuse", databaseRoots);
        ASSERT_TRUE(previous);
        previousArtifactPath = previous->artifactPath;
    }

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    const std::vector<std::filesystem::path> refreshPaths {prefabPath};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::RefreshKnownSourceAssets(refreshPaths, databaseRoots));

    PerformanceStageStats stats;
    {
        PerformanceStageStatsCapture capture(stats);
        NLS::Editor::ImportProgressTracker importProgress;
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAssetFromCurrentDatabase(editorAssetPath, importProgress, 1u, databaseRoots));
    }

    const auto snapshot = stats.Snapshot();
    const auto stage = std::find_if(
        snapshot.stages.begin(),
        snapshot.stages.end(),
        [](const PerformanceStageEntry& entry)
        {
            return entry.domain == PerformanceStageDomain::Prefab &&
                entry.stageName == "WriteAndCommitArtifactPayloads";
        });
    EXPECT_EQ(stage, snapshot.stages.end())
        << "An unchanged asset should reuse the persisted compiler result without writing artifacts.";
    const auto current = NLS::Editor::AssetDatabase::LoadSubAssetAtPath(editorAssetPath, "prefab:CachedReuse", databaseRoots);
    ASSERT_TRUE(current);
    EXPECT_EQ(current->artifactPath, previousArtifactPath);

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RejectsPersistedPrefabArtifactOutsidePhysicalArtifactRoot)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto prefabId = ParseAssetId("e6262626-2626-4626-8626-262626262626");
    const std::string subAssetKey = "prefab:Escaped";
    NLS::Engine::GameObject gameObject("Escaped", "Prefab");
    const auto created = NLS::Editor::PrefabEditorWorkflow().CreatePrefabFromSelection({
        &gameObject,
        {},
        prefabId,
        "Assets/Prefabs/Escaped.prefab"
    });
    ASSERT_EQ(created.status, NLS::Editor::PrefabEditorOperationStatus::Committed);
    ASSERT_FALSE(created.prefabSourceText.empty());

    WriteTextFile(root / "Assets" / "Prefabs" / "Escaped.prefab", created.prefabSourceText);
    auto meta = AssetMeta::CreateForAsset(root / "Assets" / "Prefabs" / "Escaped.prefab");
    meta.id = prefabId;
    ASSERT_TRUE(meta.Save(root / "Assets" / "Prefabs" / "Escaped.prefab.meta"));

    ArtifactManifest manifest;
    manifest.sourceAssetId = prefabId;
    manifest.importerId = "prefab";
    manifest.importerVersion = GetCurrentImporterVersion(AssetType::Prefab);
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = subAssetKey;
    manifest.subAssets.push_back(MakeArtifact(
        prefabId,
        subAssetKey,
        ArtifactType::Prefab,
        "prefab",
        "Assets/Escaped.prefab"));
    WritePersistedArtifactManifest(root, manifest);

    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Prefab;
    metadata.schemaName = "prefab-artifact";
    metadata.schemaVersion = 1u;
    metadata.sourceAssetId = prefabId;
    metadata.subAssetKey = subAssetKey;
    metadata.importerId = "prefab";
    metadata.importerVersion = GetCurrentImporterVersion(AssetType::Prefab);
    metadata.targetPlatform = "editor";
    WriteBinaryFile(
        root / "Assets" / "Escaped.prefab",
        WriteSerializedFile(
            std::move(metadata),
            std::vector<uint8_t>(created.prefabSourceText.begin(), created.prefabSourceText.end())));

    std::filesystem::remove(root / "Assets" / "Prefabs" / "Escaped.prefab");
    std::filesystem::remove(root / "Assets" / "Prefabs" / "Escaped.prefab.meta");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::GUIDToAssetPath(prefabId.ToString(), databaseRoots).empty());
    EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadPrefabArtifactByAssetId(prefabId, subAssetKey, databaseRoots).has_value());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RejectsPersistedPrefabArtifactUnderArbitraryRelativeHashDirectory)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto prefabId = ParseAssetId("e6262626-2727-4627-8627-262626262627");
    const std::string subAssetKey = "prefab:RelativeEscape";
    const std::string blobName =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    NLS::Engine::GameObject gameObject("RelativeEscape", "Prefab");
    const auto created = NLS::Editor::PrefabEditorWorkflow().CreatePrefabFromSelection({
        &gameObject,
        {},
        prefabId,
        "Assets/Prefabs/RelativeEscape.prefab"
    });
    ASSERT_EQ(created.status, NLS::Editor::PrefabEditorOperationStatus::Committed);
    ASSERT_FALSE(created.prefabSourceText.empty());

    WriteTextFile(root / "Assets" / "Prefabs" / "RelativeEscape.prefab", created.prefabSourceText);
    auto meta = AssetMeta::CreateForAsset(root / "Assets" / "Prefabs" / "RelativeEscape.prefab");
    meta.id = prefabId;
    ASSERT_TRUE(meta.Save(root / "Assets" / "Prefabs" / "RelativeEscape.prefab.meta"));

    ArtifactManifest manifest;
    manifest.sourceAssetId = prefabId;
    manifest.importerId = "prefab";
    manifest.importerVersion = GetCurrentImporterVersion(AssetType::Prefab);
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = subAssetKey;
    manifest.subAssets.push_back(MakeArtifact(
        prefabId,
        subAssetKey,
        ArtifactType::Prefab,
        "prefab",
        "foo/" + blobName));
    WritePersistedArtifactManifest(root, manifest);

    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Prefab;
    metadata.schemaName = "prefab-artifact";
    metadata.schemaVersion = 1u;
    metadata.sourceAssetId = prefabId;
    metadata.subAssetKey = subAssetKey;
    metadata.importerId = "prefab";
    metadata.importerVersion = GetCurrentImporterVersion(AssetType::Prefab);
    metadata.targetPlatform = "editor";
    WriteBinaryFile(
        root / "foo" / blobName,
        WriteSerializedFile(
            std::move(metadata),
            std::vector<uint8_t>(created.prefabSourceText.begin(), created.prefabSourceText.end())));

    std::filesystem::remove(root / "Assets" / "Prefabs" / "RelativeEscape.prefab");
    std::filesystem::remove(root / "Assets" / "Prefabs" / "RelativeEscape.prefab.meta");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::GUIDToAssetPath(prefabId.ToString(), databaseRoots).empty());
    EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadPrefabArtifactByAssetId(prefabId, subAssetKey, databaseRoots).has_value());

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, RejectsPersistedPrefabArtifactSymlinkInsidePhysicalArtifactRoot)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto outside =
        std::filesystem::temp_directory_path() /
        ("nullus_prefab_artifact_symlink_outside_" + NLS::Guid::New().ToString());
    const auto prefabId = ParseAssetId("e6363636-3636-4636-8636-363636363636");
    const std::string subAssetKey = "prefab:LinkedEscape";
    NLS::Engine::GameObject gameObject("LinkedEscape", "Prefab");
    const auto created = NLS::Editor::PrefabEditorWorkflow().CreatePrefabFromSelection({
        &gameObject,
        {},
        prefabId,
        "Assets/Prefabs/LinkedEscape.prefab"
    });
    ASSERT_EQ(created.status, NLS::Editor::PrefabEditorOperationStatus::Committed);
    ASSERT_FALSE(created.prefabSourceText.empty());

    WriteTextFile(root / "Assets" / "Prefabs" / "LinkedEscape.prefab", created.prefabSourceText);
    auto meta = AssetMeta::CreateForAsset(root / "Assets" / "Prefabs" / "LinkedEscape.prefab");
    meta.id = prefabId;
    ASSERT_TRUE(meta.Save(root / "Assets" / "Prefabs" / "LinkedEscape.prefab.meta"));

    ArtifactManifest manifest;
    manifest.sourceAssetId = prefabId;
    manifest.importerId = "prefab";
    manifest.importerVersion = GetCurrentImporterVersion(AssetType::Prefab);
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = subAssetKey;
    manifest.subAssets.push_back(MakeArtifact(
        prefabId,
        subAssetKey,
        ArtifactType::Prefab,
        "prefab",
        "Library/Artifacts/" + prefabId.ToString() + "/5d4b4d6c2b6c4a6c9b91d90753df2a8d5d4b4d6c2b6c4a6c9b91d90753df2a8d"));
    WritePersistedArtifactManifest(root, manifest);

    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Prefab;
    metadata.schemaName = "prefab-artifact";
    metadata.schemaVersion = 1u;
    metadata.sourceAssetId = prefabId;
    metadata.subAssetKey = subAssetKey;
    metadata.importerId = "prefab";
    metadata.importerVersion = GetCurrentImporterVersion(AssetType::Prefab);
    metadata.targetPlatform = "editor";
    WriteBinaryFile(
        outside / "5d4b4d6c2b6c4a6c9b91d90753df2a8d5d4b4d6c2b6c4a6c9b91d90753df2a8d",
        WriteSerializedFile(
            std::move(metadata),
            std::vector<uint8_t>(created.prefabSourceText.begin(), created.prefabSourceText.end())));

    const auto linkPath = root / "Library" / "Artifacts" / prefabId.ToString() / "5d4b4d6c2b6c4a6c9b91d90753df2a8d5d4b4d6c2b6c4a6c9b91d90753df2a8d";
    std::filesystem::create_directories(linkPath.parent_path());
    std::error_code error;
    std::filesystem::create_symlink(outside / "5d4b4d6c2b6c4a6c9b91d90753df2a8d5d4b4d6c2b6c4a6c9b91d90753df2a8d", linkPath, error);
    if (error)
    {
        std::filesystem::remove_all(root);
        std::filesystem::remove_all(outside);
        GTEST_SKIP() << "File symlink creation is not available in this environment.";
    }

    std::filesystem::remove(root / "Assets" / "Prefabs" / "LinkedEscape.prefab");
    std::filesystem::remove(root / "Assets" / "Prefabs" / "LinkedEscape.prefab.meta");

    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::GUIDToAssetPath(prefabId.ToString(), databaseRoots).empty());
    EXPECT_FALSE(NLS::Editor::AssetDatabase::LoadPrefabArtifactByAssetId(prefabId, subAssetKey, databaseRoots).has_value());

    std::filesystem::remove_all(root);
    std::filesystem::remove_all(outside);
}

TEST(AssetDatabaseTests, FileWatcherPreimportImportsSavedPrefabWithExternalAssetReferences)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;
    using namespace NLS::Engine;

    if (!HasExecutableShaderCompilerForTests())
        GTEST_SKIP() << "Importing the model material requires an executable DXC compiler.";

    const auto root = MakeAssetDatabaseRoot();
    WriteMinimalStandardPbr(root);
    WriteTextFile(root / "Assets" / "Models" / "Cube.gltf", R"({
        "asset": { "version": "2.0" },
        "materials": [{ "name": "CubeMaterial" }],
        "meshes": [{ "name": "CubeMesh", "primitives": [{ "attributes": {}, "material": 0 }] }],
        "nodes": [{ "name": "Cube", "mesh": 0 }],
        "scenes": [{ "nodes": [0] }],
        "scene": 0
    })");

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader", databaseRoots))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Models/Cube.gltf", databaseRoots))
        << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));

    const auto modelAssetId = ParseAssetId(NLS::Editor::AssetDatabase::AssetPathToGUID("Assets/Models/Cube.gltf", databaseRoots));
    ASSERT_TRUE(modelAssetId.IsValid());
    const auto modelAssets = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath("Assets/Models/Cube.gltf", databaseRoots);
    const auto findSubAsset = [&modelAssets](const ArtifactType type)
    {
        return std::find_if(modelAssets.begin(), modelAssets.end(),
            [type](const AssetDatabaseRecord& record) { return record.artifactType == type; });
    };
    const auto mesh = findSubAsset(ArtifactType::Mesh);
    const auto material = findSubAsset(ArtifactType::Material);
    ASSERT_NE(mesh, modelAssets.end());
    ASSERT_NE(material, modelAssets.end());
    ASSERT_TRUE(std::filesystem::is_regular_file(mesh->artifactPath));
    ASSERT_TRUE(std::filesystem::is_regular_file(material->artifactPath));

    NLS::Engine::GameObject gameObject("RenderableCube", "Prefab");
    auto* meshFilter = gameObject.AddComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = gameObject.AddComponent<NLS::Engine::MeshRenderer>();

    const auto meshReference = ObjectIdentifier::Asset(
        NLS::Engine::AssetId(modelAssetId.GetGuid()),
        MakeLocalIdentifierInFile(modelAssetId.GetGuid(), mesh->subAssetKey),
        mesh->subAssetKey);
    const auto materialReference = ObjectIdentifier::Asset(
        NLS::Engine::AssetId(modelAssetId.GetGuid()),
        MakeLocalIdentifierInFile(modelAssetId.GetGuid(), material->subAssetKey),
        material->subAssetKey);
    meshFilter->SetMeshReference(MakeObjectRef<NLS::Render::Mesh>(meshReference));
    meshRenderer->SetMaterialReferences({
        MakeObjectRef<NLS::Render::Material>(materialReference)
    });

    const auto prefabId = ParseAssetId("e9090909-0909-4909-8909-090909090909");
    const auto created = PrefabEditorWorkflow().CreatePrefabFromSelection({
        &gameObject,
        {},
        prefabId,
        "Assets/Prefabs/RenderableCube.prefab"
    });
    ASSERT_EQ(created.status, PrefabEditorOperationStatus::Committed);
    ASSERT_TRUE(created.artifact.has_value());
    ASSERT_FALSE(created.artifact->Validate().HasErrors());

    ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateTextAsset(
        created.prefabSourceText,
        "Assets/Prefabs/RenderableCube.prefab",
        prefabId,
        databaseRoots));

    AssetPreimportScheduler scheduler;
    ImportProgressTracker tracker;
    ASSERT_TRUE(scheduler.Run(databaseRoots, tracker, {AssetPreimportReason::FileWatcherChanged, {root / "Assets" / "Prefabs" / "RenderableCube.prefab"}})) << FormatAssetDiagnostics(NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));

    auto prefab = NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(
        "Assets/Prefabs/RenderableCube.prefab",
        "prefab:RenderableCube",
        databaseRoots);
    ASSERT_TRUE(prefab.has_value());
    EXPECT_FALSE(prefab->Validate().HasErrors());
    const auto references = CollectPrefabAssetReferences(prefab->graph);
    EXPECT_NE(std::find(references.begin(), references.end(), meshReference), references.end());
    EXPECT_NE(std::find(references.begin(), references.end(), materialReference), references.end());
    for (const auto* asset : {&*mesh, &*material})
    {
        EXPECT_TRUE(std::any_of(prefab->resolvedAssets.begin(), prefab->resolvedAssets.end(),
            [&](const PrefabResolvedAsset& resolved)
            {
                return resolved.assetId == modelAssetId && resolved.subAssetKey == asset->subAssetKey;
            })) << asset->subAssetKey;
    }

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, PrefabWithBuiltInPrimitiveReferenceImportsWithoutSourceAsset)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;
    using namespace NLS::Engine;

    const auto root = MakeAssetDatabaseRoot();
    GameObject gameObject("Cube", "Prefab");
    auto* meshFilter = gameObject.AddComponent<MeshFilter>();
    const auto builtinId = ParseAssetId("921ffe28-e1da-4522-9131-7233e25b685c");
    const auto builtinMeshPath = std::string("builtin:Primitive/Cube");
    const auto meshReference = ObjectIdentifier::Asset(
        NLS::Engine::AssetId(builtinId.GetGuid()),
        MakeLocalIdentifierInFile(builtinId.GetGuid(), builtinMeshPath),
        builtinMeshPath);
    meshFilter->SetMeshReference(MakeObjectRef<NLS::Render::Mesh>(meshReference));

    const auto prefabId = ParseAssetId("e9191919-0909-4919-8909-090909090909");
    const auto created = PrefabEditorWorkflow().CreatePrefabFromSelection({&gameObject,
                                                                           {},
                                                                           prefabId,
                                                                           "Assets/Prefabs/BuiltinCube.prefab"});
    ASSERT_EQ(created.status, PrefabEditorOperationStatus::Committed);

    const auto databaseRoots = MakeProjectEditorAssetRoots(root);
    ASSERT_TRUE(AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(AssetDatabase::CreateTextAsset(
        created.prefabSourceText,
        "Assets/Prefabs/BuiltinCube.prefab",
        prefabId,
        databaseRoots));
    ASSERT_TRUE(AssetDatabase::ImportAsset("Assets/Prefabs/BuiltinCube.prefab", databaseRoots))
        << FormatAssetDiagnostics(AssetDatabase::GetDiagnostics(databaseRoots));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ArtifactGarbageCollectorDeletesOnlyOldOrphans)
{
    using namespace NLS::Core;

    const auto root = MakeAssetDatabaseRoot();
    const auto artifactRoot = root / "Library" / "Artifacts";
    const auto referencedPath = artifactRoot / "aa" / std::string(64u, 'a');
    const auto orphanOldPath = artifactRoot / "bb" / std::string(64u, 'b');
    const auto orphanYoungPath = artifactRoot / "cc" / std::string(64u, 'c');
    WriteBinaryFile(referencedPath, {0x01u});
    WriteBinaryFile(orphanOldPath, {0x02u, 0x03u});
    WriteBinaryFile(orphanYoungPath, {0x04u});

    ImportedAssetDB database;
    ArtifactManifest manifest;
    manifest.sourceAssetId = AssetId(NLS::Guid::NewDeterministic("artifact-gc-test"));
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = "texture:main";
    ImportedArtifact artifact;
    artifact.sourceAssetId = manifest.sourceAssetId;
    artifact.subAssetKey = "texture:main";
    artifact.artifactType = ArtifactType::Texture;
    artifact.targetPlatform = "editor";
    artifact.artifactPath = "Library/Artifacts/aa/" + std::string(64u, 'a');
    artifact.contentHash = "sha256:" + std::string(64u, 'a');
    manifest.subAssets.push_back(artifact);
    database.UpsertManifest(manifest, "Assets/GcProbe.png", ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(root / "Library" / "ArtifactDB"));

    std::error_code error;
    std::filesystem::last_write_time(
        orphanOldPath,
        std::filesystem::file_time_type::clock::now() - std::chrono::hours {48},
        error);
    ASSERT_FALSE(error);

    const auto dryRun = CollectOrphanedArtifacts(
        artifactRoot, root / "Library" / "ArtifactDB", std::chrono::hours {24}, true);
    EXPECT_TRUE(dryRun.error.empty()) << dryRun.error;
    EXPECT_EQ(dryRun.deletedFiles, 1u);
    EXPECT_TRUE(std::filesystem::exists(orphanOldPath));

    const auto report = CollectOrphanedArtifacts(
        artifactRoot, root / "Library" / "ArtifactDB", std::chrono::hours {24}, false);
    EXPECT_TRUE(report.error.empty()) << report.error;
    EXPECT_EQ(report.scannedFiles, 3u);
    EXPECT_EQ(report.referencedFiles, 1u);
    EXPECT_EQ(report.deletedFiles, 1u);
    EXPECT_EQ(report.skippedYoungFiles, 1u);
    EXPECT_EQ(report.freedBytes, 2u);
    EXPECT_TRUE(std::filesystem::exists(referencedPath));
    EXPECT_FALSE(std::filesystem::exists(orphanOldPath));
    EXPECT_TRUE(std::filesystem::exists(orphanYoungPath));

    std::filesystem::remove_all(root);
}

TEST(AssetDatabaseTests, ImportActivityLogRecordsCompletedImports)
{
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    WriteBinaryFile(root / "Assets" / "Textures" / "Icon.png", TinyPng());

    {
        const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Textures/Icon.png", databaseRoots));
    }

    const auto activityPath = root / "Library" / "Editor" / "import-activity.jsonl";
    ASSERT_TRUE(std::filesystem::exists(activityPath));
    std::ifstream input(activityPath, std::ios::binary);
    std::stringstream contents;
    contents << input.rdbuf();
    EXPECT_NE(contents.str().find("Assets/Textures/Icon.png"), std::string::npos);
    EXPECT_NE(contents.str().find("\"ok\":true"), std::string::npos);

    for (int attempt = 0; attempt < 10; ++attempt)
    {
        std::error_code removeError;
        std::filesystem::remove_all(root, removeError);
        if (!removeError)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

TEST(AssetDatabaseTests, SharedArtifactCacheRestoresDeletedArtifactOnReimport)
{
    using namespace NLS::Core;
    using namespace NLS::Editor;

    const auto root = MakeAssetDatabaseRoot();
    const auto cacheRoot = root / "Library" / "SharedCache";
    SetArtifactCacheDirectoryForTesting(cacheRoot);
    struct CacheReset
    {
        ~CacheReset() { SetArtifactCacheDirectoryForTesting({}); }
    } cacheReset;

    WriteBinaryFile(root / "Assets" / "Textures" / "Icon.png", TinyPng());
    std::filesystem::path artifactPath;
    {
        const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Textures/Icon.png", databaseRoots));
        const auto subAsset = NLS::Editor::AssetDatabase::LoadSubAssetAtPath("Assets/Textures/Icon.png", "texture:main", databaseRoots);
        ASSERT_TRUE(subAsset.has_value());
        artifactPath = root / subAsset->artifactPath;
        ASSERT_TRUE(std::filesystem::exists(artifactPath));
        const auto cachedPath = cacheRoot /
            std::filesystem::path(subAsset->artifactPath).lexically_relative("Library/Artifacts");
        EXPECT_TRUE(std::filesystem::exists(cachedPath)) << cachedPath;
        ASSERT_TRUE(std::filesystem::remove(artifactPath));
    }

    NLS::Base::PerformanceStageStats stats;
    uint64_t cacheHits = 0u;
    {
        NLS::Base::PerformanceStageStatsCapture capture(stats);
        const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Textures/Icon.png", databaseRoots));
    }
    const auto snapshot = stats.Snapshot();
    for (const auto& stage : snapshot.stages)
    {
        if (stage.domain == NLS::Base::PerformanceStageDomain::Prefab &&
            stage.stageName == "WriteAndCommitArtifactPayloads")
        {
            const auto found = stage.counters.find("artifactCacheHitCount");
            if (found != stage.counters.end())
                cacheHits = found->second;
        }
    }
    EXPECT_TRUE(std::filesystem::exists(artifactPath));
    EXPECT_GE(cacheHits, 1u);

    for (int attempt = 0; attempt < 10; ++attempt)
    {
        std::error_code removeError;
        std::filesystem::remove_all(root, removeError);
        if (!removeError)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}
