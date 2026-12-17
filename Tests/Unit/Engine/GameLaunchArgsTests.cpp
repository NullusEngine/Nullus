#include <gtest/gtest.h>

#include "LaunchArgs.h"
#include "RuntimeAssetManifestStartup.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/AssetReference.h"
#include "Assets/SerializedFile.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ServiceLocator.h"
#include "Engine/Assets/AssetLoadService.h"
#include "Guid.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Resources/Material.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Platform/Process/Process.h"

namespace
{
    constexpr const char* kHeroArtifactHash = "db7ffec2d25e80c7b075bc30a992e27e5f392f809146715c3cdf514a6fba8beb";

    NLS::Game::ParsedGameLaunchArgs Parse(std::initializer_list<const char*> args)
    {
        std::vector<char*> argv;
        argv.reserve(args.size());
        for (const char* arg : args)
            argv.push_back(const_cast<char*>(arg));
        return NLS::Game::ParseGameArgs(static_cast<int>(argv.size()), argv.data());
    }

    std::string ContentHashForArtifactPath(const std::string& path)
    {
        return "sha256:" + std::filesystem::path(path).filename().generic_string();
    }

    std::string RuntimeArtifactPath(const std::string& hash)
    {
        return (std::filesystem::path("Artifacts") /
            NLS::Core::BuildArtifactStorageRelativePath(hash)).generic_string();
    }

    std::string LibraryArtifactPath(const std::string& hash)
    {
        return (std::filesystem::path("Library") / "Artifacts" /
            NLS::Core::BuildArtifactStorageRelativePath(hash)).generic_string();
    }

    class GameLaunchArgsTests : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            ResetRuntimeArtifactAuthorization();
        }

        void TearDown() override
        {
            ResetRuntimeArtifactAuthorization();
            NLS::Core::ShaderManager::ProvideAssetPaths({}, {});
        }

    private:
        static void ResetRuntimeArtifactAuthorization()
        {
            NLS::Core::ClearRuntimeArtifactAuthorization();
            NLS::Core::SetRuntimeArtifactAuthorizationEnabled(false);
        }
    };
}

TEST_F(GameLaunchArgsTests, RejectsNonPlatformBackendOverrideDuringPhase1)
{
    const auto unsupportedBackend = []()
    {
        using NLS::Render::EGraphicsBackend;
        for (const auto backend : { EGraphicsBackend::DX12, EGraphicsBackend::DX11,
                                    EGraphicsBackend::VULKAN, EGraphicsBackend::OPENGL,
                                    EGraphicsBackend::METAL })
        {
            if (!NLS::Render::IsBackendSelectableForPhase1(backend))
                return backend;
        }
        return EGraphicsBackend::NONE;
    }();
    const char* unsupportedBackendName = NLS::Render::ToString(unsupportedBackend);
    const auto parsed = Parse({"Game.exe", "--backend", unsupportedBackendName, "TestProject.nullus"});

    EXPECT_TRUE(parsed.hasError);
    EXPECT_FALSE(parsed.showHelp);
}

TEST_F(GameLaunchArgsTests, ParsesShortBackendFlagAndRenderDocCaptureOptions)
{
    const auto parsed = Parse({"Game.exe", "-b", "dx12", "--capture-after-frames", "42", "TestProject"});

    if (NLS::Render::IsBackendSelectableForPhase1(NLS::Render::EGraphicsBackend::DX12))
        EXPECT_FALSE(parsed.hasError);
    else
        EXPECT_TRUE(parsed.hasError);
    ASSERT_TRUE(parsed.backendOverride.has_value());
    EXPECT_EQ(parsed.backendOverride.value(), NLS::Render::EGraphicsBackend::DX12);

    if (NLS::Render::IsBackendSelectableForPhase1(NLS::Render::EGraphicsBackend::DX12))
    {
        EXPECT_TRUE(parsed.renderDocSettings.enabled);
        EXPECT_EQ(parsed.renderDocSettings.startupCaptureAfterFrames, 42u);
        EXPECT_TRUE(parsed.hasRenderDocOverride);
        ASSERT_TRUE(parsed.projectPathOverride.has_value());
        EXPECT_EQ(parsed.projectPathOverride.value(), "TestProject");
    }
    else
    {
        EXPECT_FALSE(parsed.renderDocSettings.enabled);
        EXPECT_EQ(parsed.renderDocSettings.startupCaptureAfterFrames, 0u);
        EXPECT_FALSE(parsed.projectPathOverride.has_value());
    }
}

TEST_F(GameLaunchArgsTests, RejectsRemovedThreadedRenderingFlag)
{
    const auto parsed = Parse({"Game.exe", "--threaded-rendering", "TestProject"});

    EXPECT_TRUE(parsed.hasError);
}

TEST_F(GameLaunchArgsTests, RejectsUnknownBackendName)
{
    const auto parsed = Parse({"Game.exe", "--backend", "mystery"});

    EXPECT_TRUE(parsed.hasError);
    EXPECT_FALSE(parsed.showHelp);
    EXPECT_FALSE(parsed.backendOverride.has_value());
}

TEST_F(GameLaunchArgsTests, ReturnsHelpWithoutTreatingItAsAnError)
{
    const auto parsed = Parse({"Game.exe", "--help"});

    EXPECT_FALSE(parsed.hasError);
    EXPECT_TRUE(parsed.showHelp);
    EXPECT_FALSE(parsed.backendOverride.has_value());
    EXPECT_FALSE(parsed.projectPathOverride.has_value());
}

TEST_F(GameLaunchArgsTests, ParsesMaterialValidationEvidenceOptions)
{
    const auto parsed = Parse({
        "Game.exe",
        "--material-validation-output",
        "Evidence/T189.png",
        "--material-validation-summary",
        "Evidence/T189.txt",
        "--material-validation-after-frames",
        "42",
        "Build/T189MaterialValidation/T189MaterialValidation.nullus"
    });

    ASSERT_FALSE(parsed.hasError);
    ASSERT_TRUE(parsed.materialValidation.has_value());
    EXPECT_EQ(parsed.materialValidation->outputPath, "Evidence/T189.png");
    EXPECT_EQ(parsed.materialValidation->summaryPath, "Evidence/T189.txt");
    EXPECT_EQ(parsed.materialValidation->captureAfterFrames, 42u);
    ASSERT_TRUE(parsed.projectPathOverride.has_value());
}

TEST_F(GameLaunchArgsTests, RejectsInvalidMaterialValidationFrameCount)
{
    const auto parsed = Parse({
        "Game.exe",
        "--material-validation-output",
        "Evidence/T189.png",
        "--material-validation-after-frames",
        "not-a-number"
    });

    EXPECT_TRUE(parsed.hasError);
}

TEST_F(GameLaunchArgsTests, SwapchainEvidenceOptionPreservesSettingsInEitherArgumentOrder)
{
    for (const auto arguments : {
        std::initializer_list<const char*> { "Game.exe", "--material-validation-swapchain", "--material-validation-output", "output.png" },
        std::initializer_list<const char*> { "Game.exe", "--material-validation-output", "output.png", "--material-validation-swapchain" } })
    {
        const auto parsed = Parse(arguments);
        ASSERT_FALSE(parsed.hasError);
        ASSERT_TRUE(parsed.materialValidation.has_value());
        EXPECT_TRUE(parsed.materialValidation->captureSwapchain);
        EXPECT_EQ(parsed.materialValidation->outputPath, "output.png");
    }
    EXPECT_FALSE(Parse({ "Game.exe", "--material-validation-output", "output.png" })
        .materialValidation->captureSwapchain);
}

TEST_F(GameLaunchArgsTests, LoadsRuntimeAssetDatabaseFromProjectArtifactDB)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_game_runtime_artifact_db_" + NLS::Guid::New().ToString());

    const auto assetId = NLS::Guid::New();
    NLS::Core::ArtifactManifest manifest;
    manifest.sourceAssetId = NLS::Core::AssetId(assetId);
    manifest.importerId = "scene-model";
    manifest.importerVersion = 1u;
    manifest.targetPlatform = NLS::Platform::CurrentArtifactPlatformTag();
    manifest.primarySubAssetKey = "mesh:Body";
    manifest.subAssets.push_back({
        manifest.sourceAssetId,
        "mesh:Body",
        NLS::Core::ArtifactType::Mesh,
        "mesh",
        NLS::Platform::CurrentArtifactPlatformTag(),
        RuntimeArtifactPath(kHeroArtifactHash),
        "sha256:" + std::string(kHeroArtifactHash),
        "Body"
    });

    NLS::Core::ImportedAssetDB artifactDatabase;
    artifactDatabase.UpsertManifest(
        manifest,
        "Assets/Models/Hero.gltf",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(artifactDatabase.Save(root / "Library" / "ArtifactDB"));

    const auto runtimeDatabase =
        NLS::Game::LoadRuntimeAssetDatabaseForProjectSettings(root / "TestProject.nullus");

    ASSERT_TRUE(runtimeDatabase.has_value());
    const auto* entry = runtimeDatabase->Resolve(
        NLS::Core::AssetId(assetId),
        "mesh:Body");
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->artifactPath, RuntimeArtifactPath(kHeroArtifactHash));
    EXPECT_EQ(entry->loaderId, "mesh");

    std::filesystem::remove_all(root);
}

TEST_F(GameLaunchArgsTests, RuntimeAssetDatabaseLoadedFromArtifactDbUsesArtifactSourceAssetId)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_game_runtime_artifact_db_subasset_identity_" + NLS::Guid::New().ToString());

    const auto modelId = NLS::Core::AssetId(NLS::Guid::New());
    const auto materialId = NLS::Core::AssetId(NLS::Guid::New());

    NLS::Core::ArtifactManifest manifest;
    manifest.sourceAssetId = modelId;
    manifest.importerId = "scene-model";
    manifest.importerVersion = 1u;
    manifest.targetPlatform = NLS::Platform::CurrentArtifactPlatformTag();
    manifest.primarySubAssetKey = "prefab:Hero";
    manifest.subAssets.push_back({
        modelId,
        "prefab:Hero",
        NLS::Core::ArtifactType::Prefab,
        "prefab",
        NLS::Platform::CurrentArtifactPlatformTag(),
        RuntimeArtifactPath(kHeroArtifactHash),
        "sha256:" + std::string(kHeroArtifactHash),
        "Hero"
    });
    constexpr const char* kMaterialArtifactHash = "abababababababababababababababababababababababababababababababab";
    manifest.subAssets.push_back({
        materialId,
        "material:Body",
        NLS::Core::ArtifactType::Material,
        "material",
        NLS::Platform::CurrentArtifactPlatformTag(),
        RuntimeArtifactPath(kMaterialArtifactHash),
        "sha256:" + std::string(kMaterialArtifactHash),
        "Body"
    });

    NLS::Core::ImportedAssetDB artifactDatabase;
    artifactDatabase.UpsertManifest(
        manifest,
        "Assets/Models/Hero.gltf",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(artifactDatabase.Save(root / "Library" / "ArtifactDB"));

    const auto runtimeDatabase =
        NLS::Game::LoadRuntimeAssetDatabaseForProjectSettings(root / "TestProject.nullus");

    ASSERT_TRUE(runtimeDatabase.has_value());
    EXPECT_NE(runtimeDatabase->Resolve(modelId, "prefab:Hero"), nullptr);
    EXPECT_NE(runtimeDatabase->Resolve(materialId, "material:Body"), nullptr);
    EXPECT_EQ(runtimeDatabase->Resolve(modelId, "material:Body"), nullptr);

    std::filesystem::remove_all(root);
}

TEST_F(GameLaunchArgsTests, DevelopmentManifestPreservesSubAssetDependenciesAndCustomRoutes)
{
    using namespace NLS::Core;
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_game_runtime_subasset_routes_" + NLS::Guid::New().ToString());
    const auto cleanup = std::shared_ptr<void>(nullptr, [root](void*) { std::filesystem::remove_all(root); });
    const auto id = AssetId::New();
    const auto platform = NLS::Platform::CurrentArtifactPlatformTag();
    ArtifactManifest manifest;
    manifest.sourceAssetId = id;
    manifest.importerId = "texture";
    manifest.targetPlatform = platform;
    manifest.primarySubAssetKey = "texture:main";
    const auto add = [&](std::string key, ArtifactType type, std::string loader, char hash)
    {
        const std::string digest(64u, hash);
        manifest.subAssets.push_back({id, std::move(key), type, std::move(loader), platform,
            RuntimeArtifactPath(digest), "sha256:" + digest});
    };
    add("texture:main", ArtifactType::Texture, "texture", 'a');
    add("sprite:hero", ArtifactType::Sprite, "sprite", 'b');
    add("structured:inventory", ArtifactType::Structured, "game.inventory", 'c');
    AddAssetReferenceDependency(*manifest.subAssets[1].dependencies, id, "texture:main");
    ImportedAssetDB database;
    database.UpsertManifest(manifest, "Assets/Hero.png", ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(root / "Library/ArtifactDB"));

    const auto runtime = NLS::Game::LoadRuntimeAssetDatabaseForProjectSettings(root / "Game.nullus");
    ASSERT_TRUE(runtime);
    const auto* sprite = runtime->Resolve({id, "sprite:hero"});
    ASSERT_NE(sprite, nullptr);
    EXPECT_EQ(sprite->dependencies, (std::vector<NLS::Engine::RuntimeAssetRef> {{id, "texture:main"}}));
    const auto* custom = runtime->Resolve({id, "structured:inventory"});
    ASSERT_NE(custom, nullptr);
    EXPECT_EQ(custom->loaderId, "game.inventory");
}

TEST_F(GameLaunchArgsTests, LoadsRuntimeAssetDatabaseByIgnoringEditorTargetRecords)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_game_runtime_artifact_db_mixed_targets_" + NLS::Guid::New().ToString());

    const auto winAssetId = NLS::Core::AssetId(NLS::Guid::New());
    NLS::Core::ArtifactManifest winManifest;
    winManifest.sourceAssetId = winAssetId;
    winManifest.importerId = "scene-model";
    winManifest.importerVersion = 1u;
    winManifest.targetPlatform = NLS::Platform::CurrentArtifactPlatformTag();
    winManifest.primarySubAssetKey = "mesh:Body";
    winManifest.subAssets.push_back({
        winAssetId,
        "mesh:Body",
        NLS::Core::ArtifactType::Mesh,
        "mesh",
        NLS::Platform::CurrentArtifactPlatformTag(),
        RuntimeArtifactPath(kHeroArtifactHash),
        "sha256:" + std::string(kHeroArtifactHash),
        "Body"
    });

    const auto editorHash = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const auto editorAssetId = NLS::Core::AssetId(NLS::Guid::New());
    NLS::Core::ArtifactManifest editorManifest;
    editorManifest.sourceAssetId = editorAssetId;
    editorManifest.importerId = "scene-model";
    editorManifest.importerVersion = 1u;
    editorManifest.targetPlatform = "editor";
    editorManifest.primarySubAssetKey = "mesh:Preview";
    editorManifest.subAssets.push_back({
        editorAssetId,
        "mesh:Preview",
        NLS::Core::ArtifactType::Mesh,
        "mesh",
        "editor",
        RuntimeArtifactPath(editorHash),
        "sha256:" + std::string(editorHash),
        "Preview"
    });

    NLS::Core::ImportedAssetDB artifactDatabase;
    artifactDatabase.UpsertManifest(
        winManifest,
        "Assets/Models/Hero.gltf",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    artifactDatabase.UpsertManifest(
        editorManifest,
        "Assets/Models/Preview.gltf",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(artifactDatabase.Save(root / "Library" / "ArtifactDB"));

    const auto runtimeDatabase =
        NLS::Game::LoadRuntimeAssetDatabaseForProjectSettings(root / "TestProject.nullus");

    ASSERT_TRUE(runtimeDatabase.has_value())
        << "Runtime startup should ignore editor-only records in the unified project ArtifactDB "
           "instead of rejecting the entire database.";
    EXPECT_NE(runtimeDatabase->Resolve(winAssetId, "mesh:Body"), nullptr);
    EXPECT_EQ(runtimeDatabase->Resolve(editorAssetId, "mesh:Preview"), nullptr);

    std::filesystem::remove_all(root);
}

TEST_F(GameLaunchArgsTests, RejectsEditorOnlyRuntimeArtifactDatabase)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_game_runtime_artifact_db_editor_only_" + NLS::Guid::New().ToString());

    const auto editorAssetId = NLS::Core::AssetId(NLS::Guid::New());
    NLS::Core::ArtifactManifest manifest;
    manifest.sourceAssetId = editorAssetId;
    manifest.importerId = "scene-model";
    manifest.importerVersion = 1u;
    manifest.targetPlatform = "editor";
    manifest.primarySubAssetKey = "mesh:Preview";
    manifest.subAssets.push_back({
        editorAssetId,
        "mesh:Preview",
        NLS::Core::ArtifactType::Mesh,
        "mesh",
        "editor",
        RuntimeArtifactPath(kHeroArtifactHash),
        "sha256:" + std::string(kHeroArtifactHash),
        "Preview"
    });

    NLS::Core::ImportedAssetDB artifactDatabase;
    artifactDatabase.UpsertManifest(
        manifest,
        "Assets/Models/Preview.gltf",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(artifactDatabase.Save(root / "Library" / "ArtifactDB"));

    const auto runtimeDatabase =
        NLS::Game::LoadRuntimeAssetDatabaseForProjectSettings(root / "TestProject.nullus");

    EXPECT_FALSE(runtimeDatabase.has_value())
        << "Runtime startup must reject editor target artifacts even when every record uses that same target.";
    EXPECT_FALSE(NLS::Core::IsRuntimeArtifactAuthorizationEnabled());

    std::filesystem::remove_all(root);
}

TEST_F(GameLaunchArgsTests, RejectsMissingRuntimeArtifactDatabase)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_game_runtime_artifact_db_missing_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root / "Library");

    NLS::Core::ClearRuntimeArtifactAuthorization();
    NLS::Core::RegisterRuntimeAuthorizedArtifactPath(RuntimeArtifactPath(kHeroArtifactHash));
    NLS::Core::SetRuntimeArtifactAuthorizationEnabled(true);

    const auto runtimeDatabase =
        NLS::Game::LoadRuntimeAssetDatabaseForProjectSettings(root / "TestProject.nullus");

    EXPECT_FALSE(runtimeDatabase.has_value());
    EXPECT_FALSE(NLS::Core::IsRuntimeArtifactAuthorizationEnabled());

    std::filesystem::remove_all(root);
}

TEST_F(GameLaunchArgsTests, MismatchedRuntimeLoaderIsRejectedByAssetLoadService)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_game_runtime_artifact_db_metadata_reject_" + NLS::Guid::New().ToString());

    const auto assetId = NLS::Guid::New();
    NLS::Core::ArtifactManifest manifest;
    manifest.sourceAssetId = NLS::Core::AssetId(assetId);
    manifest.importerId = "material";
    manifest.importerVersion = 1u;
    manifest.targetPlatform = NLS::Platform::CurrentArtifactPlatformTag();
    manifest.primarySubAssetKey = "material:Hero";
    manifest.subAssets.push_back({
        manifest.sourceAssetId,
        "material:Hero",
        NLS::Core::ArtifactType::Material,
        "shader",
        NLS::Platform::CurrentArtifactPlatformTag(),
        RuntimeArtifactPath(kHeroArtifactHash),
        "sha256:" + std::string(kHeroArtifactHash),
        "Hero"
    });

    NLS::Core::ImportedAssetDB artifactDatabase;
    artifactDatabase.UpsertManifest(
        manifest,
        "Assets/Materials/Hero.mat",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(artifactDatabase.Save(root / "Library" / "ArtifactDB"));

    const auto runtimeDatabase =
        NLS::Game::LoadRuntimeAssetDatabaseForProjectSettings(root / "TestProject.nullus");

    ASSERT_TRUE(runtimeDatabase.has_value());
    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::AssetLoadService assets(*runtimeDatabase, root, &lifetime);
    NLS::Engine::AssetLoadError error;
    EXPECT_FALSE(assets.Load<NLS::Render::Material>({manifest.sourceAssetId, "material:Hero"}, {}, error));
    EXPECT_EQ(error.code, NLS::Engine::AssetLoadErrorCode::CodecUnavailable);

    std::filesystem::remove_all(root);
}

TEST_F(GameLaunchArgsTests, RuntimeMaterialPrewarmSelectsMaterialEntriesFromRootClosure)
{
    const auto materialId = NLS::Core::AssetId(NLS::Guid::New());
    const auto meshId = NLS::Core::AssetId(NLS::Guid::New());

    NLS::Engine::RuntimeAssetManifest manifest;
    manifest.roots.push_back({materialId, "material:Body"});
    manifest.entries.push_back({
        materialId,
        "material:Body",
        NLS::Core::ArtifactType::Material,
        "material",
        LibraryArtifactPath("47b24ab4b128645b99328e0a68370de1202b0ba370eafc30e8bb0b0b7cf8b5ae"),
        "sha256:material",
        {}
    });
    manifest.entries.push_back({
        meshId,
        "mesh:Body",
        NLS::Core::ArtifactType::Mesh,
        "mesh",
        LibraryArtifactPath("eab993d3e507e9b6427246cc0f936120bbb30a9cbc60e1c782e8eda361f75f3b"),
        "sha256:mesh",
        {}
    });

    NLS::Engine::RuntimeAssetDatabase runtimeDatabase(std::move(manifest));
    EXPECT_EQ(
        NLS::Game::CollectRuntimeMaterialPrewarmTargets(runtimeDatabase),
        (std::vector<NLS::Engine::RuntimeAssetRef> {{materialId, "material:Body"}}));
}

TEST_F(GameLaunchArgsTests, RuntimeMaterialPrewarmTargetsOnlyMaterialArtifactsInRootClosure)
{
    const auto materialId = NLS::Core::AssetId(NLS::Guid::New());
    const auto shaderId = NLS::Core::AssetId(NLS::Guid::New());
    NLS::Engine::RuntimeAssetManifest manifest;
    manifest.roots.push_back({materialId, "material:Runtime"});
    manifest.entries.push_back({materialId, "material:Runtime", NLS::Core::ArtifactType::Material,
        "material", "Library/Artifacts/material", "sha256:material", {{shaderId, "shader:Runtime"}}});
    manifest.entries.push_back({shaderId, "shader:Runtime", NLS::Core::ArtifactType::Shader,
        "shader", "Library/Artifacts/shader", "sha256:shader", {}});

    const NLS::Engine::RuntimeAssetDatabase runtimeDatabase(std::move(manifest));
    EXPECT_EQ(
        NLS::Game::CollectRuntimeMaterialPrewarmTargets(runtimeDatabase),
        (std::vector<NLS::Engine::RuntimeAssetRef> {{materialId, "material:Runtime"}}));
}
TEST_F(GameLaunchArgsTests, RuntimeShaderManagerRejectsUnmanifestedContentArtifactPaths)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_game_runtime_manifest_unlisted_artifact_reject_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root / "Project" / "Assets");
    NLS::Core::ShaderManager shaderManager;
    shaderManager.ProvideAssetPaths(
        (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator),
        (root / "App" / "Assets" / "Engine").string() + std::string(1, std::filesystem::path::preferred_separator));

    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Shader;
    metadata.schemaName = "shader";
    metadata.schemaVersion = 1u;
    metadata.sourceAssetId = NLS::Core::AssetId(NLS::Guid::New());
    metadata.subAssetKey = "shader:Unlisted";
    metadata.displayName = "Unlisted";
    metadata.importerId = "shader";
    metadata.importerVersion = 1u;
    metadata.targetPlatform = "editor";
    const std::vector<uint8_t> payload{'s', 'h', 'a', 'd', 'e', 'r'};
    const auto stored = NLS::Core::WriteSerializedFile(metadata, payload);
    const auto artifactName = NLS::Core::BuildArtifactStorageFileName(stored.data(), stored.size());
    const auto portableArtifactPath = LibraryArtifactPath(artifactName);
    const auto artifactPath = root / portableArtifactPath;
    {
        std::filesystem::create_directories(artifactPath.parent_path());
        std::ofstream output(artifactPath, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(stored.data()), static_cast<std::streamsize>(stored.size()));
    }

    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    const auto listedHash = std::string(64u, 'a');
    NLS::Core::ArtifactManifest manifest;
    manifest.sourceAssetId = assetId;
    manifest.importerId = "shader";
    manifest.importerVersion = 1u;
    manifest.targetPlatform = NLS::Platform::CurrentArtifactPlatformTag();
    manifest.primarySubAssetKey = "shader:Listed";
    manifest.subAssets.push_back({
        assetId,
        "shader:Listed",
        NLS::Core::ArtifactType::Shader,
        "shader",
        NLS::Platform::CurrentArtifactPlatformTag(),
        LibraryArtifactPath(listedHash),
        "sha256:" + listedHash,
        "Listed"
    });

    NLS::Core::ImportedAssetDB artifactDatabase;
    artifactDatabase.UpsertManifest(
        manifest,
        "Assets/Shaders/Listed.shader",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(artifactDatabase.Save(root / "Library" / "ArtifactDB"));
    const auto runtimeDatabase =
        NLS::Game::LoadRuntimeAssetDatabaseForProjectSettings(root / "TestProject.nullus");
    ASSERT_TRUE(runtimeDatabase.has_value());

    auto* shader = shaderManager.GetResource(
        portableArtifactPath,
        true);

    EXPECT_EQ(shader, nullptr);

    shaderManager.UnloadResources();
    std::filesystem::remove_all(root);
}

TEST_F(GameLaunchArgsTests, RuntimeDirectShaderArtifactLoadRequiresManifestAuthorization)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_game_runtime_direct_shader_artifact_auth_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root / "Library" / "Artifacts");

    NLS::Render::ShaderArtifact artifact;
    artifact.sourcePath = "Assets/Shaders/Direct.shader";
    artifact.subAssetKey = "shader:Direct";
    artifact.targetPlatform = "editor";
    const auto stored = NLS::Render::SerializeShaderArtifact(artifact);
    ASSERT_TRUE(NLS::Render::DeserializeShaderArtifact(stored));
    const auto artifactName = NLS::Core::BuildArtifactStorageFileName(stored.data(), stored.size());
    const auto portablePath = LibraryArtifactPath(artifactName);
    const auto artifactPath = root / portablePath;
    {
        std::filesystem::create_directories(artifactPath.parent_path());
        std::ofstream output(artifactPath, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(stored.data()), static_cast<std::streamsize>(stored.size()));
    }

    NLS::Core::ClearRuntimeArtifactAuthorization();
    NLS::Core::SetRuntimeArtifactAuthorizationEnabled(true);
    EXPECT_FALSE(NLS::Render::LoadShaderArtifact(artifactPath).has_value());

    NLS::Core::RegisterRuntimeAuthorizedArtifactPath(portablePath);
    const auto loaded = NLS::Render::LoadShaderArtifact(artifactPath);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->subAssetKey, artifact.subAssetKey);

    NLS::Core::ClearRuntimeArtifactAuthorization();
    NLS::Core::SetRuntimeArtifactAuthorizationEnabled(false);
    std::filesystem::remove_all(root);
}

TEST_F(GameLaunchArgsTests, RuntimeMaterialPrewarmSelectsRootDependencyClosureAndSelectedPacks)
{
    const auto rootId = NLS::Core::AssetId(NLS::Guid::New());
    const auto dependencyId = NLS::Core::AssetId(NLS::Guid::New());
    const auto inactiveId = NLS::Core::AssetId(NLS::Guid::New());
    const auto selectedPackId = NLS::Core::AssetId(NLS::Guid::New());
    const auto inactivePackId = NLS::Core::AssetId(NLS::Guid::New());

    NLS::Engine::RuntimeAssetManifest manifest;
    manifest.roots.push_back({rootId, "prefab:Hero"});
    manifest.entries.push_back({
        rootId,
        "prefab:Hero",
        NLS::Core::ArtifactType::Prefab,
        "prefab",
        "Library/Artifacts/root/670d35a0d13abf40dfcf953b26cff38db2ba16c57287f484aa491e4fcb490772",
        "sha256:root",
        {{dependencyId, "material:Body"}}
    });
    manifest.entries.push_back({
        dependencyId,
        "material:Body",
        NLS::Core::ArtifactType::Material,
        "material",
        "Library/Artifacts/dependency/47b24ab4b128645b99328e0a68370de1202b0ba370eafc30e8bb0b0b7cf8b5ae",
        "sha256:dependency",
        {}
    });
    manifest.entries.push_back({
        inactiveId,
        "material:Unused",
        NLS::Core::ArtifactType::Material,
        "material",
        "Library/Artifacts/inactive/c71f9ced4ae9d79ba056ed893c377e4e95db4821ada21be6ffe5efcda5643098",
        "sha256:inactive",
        {}
    });
    manifest.entries.push_back({
        selectedPackId,
        "material:SelectedPack",
        NLS::Core::ArtifactType::Material,
        "material",
        "Library/Artifacts/pack/adb91de731a17ce4ca8979427a445db48a46097ff1a5251f9059d84649c2acac",
        "sha256:selected",
        {}
    });
    manifest.entries.push_back({
        inactivePackId,
        "material:InactivePack",
        NLS::Core::ArtifactType::Material,
        "material",
        "Library/Artifacts/pack/08ef9a3a7fd5a9f1a40d3cf084d219d1cb50ba0080a2d46a1d89c07499769a21",
        "sha256:inactive-pack",
        {}
    });
    manifest.assetPacks.push_back({
        "characters",
        "hd",
        {{
            {selectedPackId, "material:SelectedPack"},
            NLS::Core::ArtifactType::Material,
            "material",
            "Library/Artifacts/pack/adb91de731a17ce4ca8979427a445db48a46097ff1a5251f9059d84649c2acac",
            "sha256:selected",
            {}
        }}
    });
    manifest.assetPacks.push_back({
        "characters",
        "sd",
        {{
            {inactivePackId, "material:InactivePack"},
            NLS::Core::ArtifactType::Material,
            "material",
            "Library/Artifacts/pack/08ef9a3a7fd5a9f1a40d3cf084d219d1cb50ba0080a2d46a1d89c07499769a21",
            "sha256:inactive-pack",
            {}
        }}
    });

    NLS::Engine::RuntimeAssetDatabase runtimeDatabase(std::move(manifest));
    NLS::Game::RuntimeMaterialPrewarmOptions options;
    options.assetPacks.push_back({"characters", "hd"});

    EXPECT_EQ(
        NLS::Game::CollectRuntimeMaterialPrewarmTargets(runtimeDatabase, options),
        (std::vector<NLS::Engine::RuntimeAssetRef> {{selectedPackId, "material:SelectedPack"}}));
}

TEST_F(GameLaunchArgsTests, RuntimeAssetDatabaseLoadedFromArtifactDbPreservesDependencyClosure)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_runtime_artifactdb_dependency_closure_" + NLS::Guid::New().ToString());
    const auto prefabId = NLS::Core::AssetId(NLS::Guid::New());
    const auto materialId = NLS::Core::AssetId(NLS::Guid::New());
    const auto prefabHash = "670d35a0d13abf40dfcf953b26cff38db2ba16c57287f484aa491e4fcb490772";
    const auto materialHash = "47b24ab4b128645b99328e0a68370de1202b0ba370eafc30e8bb0b0b7cf8b5ae";
    const auto prefabArtifactPath = LibraryArtifactPath(prefabHash);
    const auto materialArtifactPath = LibraryArtifactPath(materialHash);

    NLS::Core::ArtifactManifest prefabManifest;
    prefabManifest.sourceAssetId = prefabId;
    prefabManifest.importerId = "prefab";
    prefabManifest.importerVersion = 1u;
    prefabManifest.targetPlatform = NLS::Platform::CurrentArtifactPlatformTag();
    prefabManifest.primarySubAssetKey = "prefab:Hero";
    prefabManifest.subAssets.push_back({
        prefabId,
        "prefab:Hero",
        NLS::Core::ArtifactType::Prefab,
        "prefab",
        NLS::Platform::CurrentArtifactPlatformTag(),
        prefabArtifactPath,
        "sha256:" + std::string(prefabHash),
        "Hero"
    });
    prefabManifest.dependencies.push_back({
        NLS::Core::AssetDependencyKind::ImportedArtifact,
        materialId.ToString(),
        "material:Body"
    });

    NLS::Core::ArtifactManifest materialManifest;
    materialManifest.sourceAssetId = materialId;
    materialManifest.importerId = "material";
    materialManifest.importerVersion = 1u;
    materialManifest.targetPlatform = NLS::Platform::CurrentArtifactPlatformTag();
    materialManifest.primarySubAssetKey = "material:Body";
    materialManifest.subAssets.push_back({
        materialId,
        "material:Body",
        NLS::Core::ArtifactType::Material,
        "material",
        NLS::Platform::CurrentArtifactPlatformTag(),
        materialArtifactPath,
        "sha256:" + std::string(materialHash),
        "Body"
    });

    NLS::Core::ImportedAssetDB artifactDatabase;
    artifactDatabase.UpsertManifest(
        prefabManifest,
        "Assets/Prefabs/Hero.prefab",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    artifactDatabase.UpsertManifest(
        materialManifest,
        "Assets/Materials/Body.mat",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(artifactDatabase.Save(root / "Library" / "ArtifactDB"));

    const auto runtimeDatabase =
        NLS::Game::LoadRuntimeAssetDatabaseForProjectSettings(root / "TestProject.nullus");
    ASSERT_TRUE(runtimeDatabase.has_value());
    const auto* prefabEntry = runtimeDatabase->Resolve({prefabId, "prefab:Hero"});
    ASSERT_NE(prefabEntry, nullptr);
    ASSERT_EQ(prefabEntry->dependencies.size(), 1u);
    EXPECT_EQ(prefabEntry->dependencies.front().assetId, materialId);
    EXPECT_EQ(prefabEntry->dependencies.front().subAssetKey, "material:Body");

    NLS::Game::RuntimeMaterialPrewarmOptions options;
    options.roots.push_back({prefabId, "prefab:Hero"});
    EXPECT_EQ(
        NLS::Game::CollectRuntimeMaterialPrewarmTargets(*runtimeDatabase, options),
        (std::vector<NLS::Engine::RuntimeAssetRef> {{materialId, "material:Body"}}));

    std::filesystem::remove_all(root);
}

TEST_F(GameLaunchArgsTests, RuntimeMaterialPrewarmTargetsCombineExplicitRootsWithSelectedPacks)
{
    const auto rootId = NLS::Core::AssetId(NLS::Guid::New());
    const auto dependencyId = NLS::Core::AssetId(NLS::Guid::New());
    const auto selectedPackId = NLS::Core::AssetId(NLS::Guid::New());

    NLS::Engine::RuntimeAssetManifest manifest;
    manifest.roots.push_back({rootId, "prefab:Hero"});
    manifest.entries.push_back({
        rootId,
        "prefab:Hero",
        NLS::Core::ArtifactType::Prefab,
        "prefab",
        "Library/Artifacts/root/670d35a0d13abf40dfcf953b26cff38db2ba16c57287f484aa491e4fcb490772",
        "sha256:root",
        {{dependencyId, "material:Body"}}
    });
    manifest.entries.push_back({
        dependencyId,
        "material:Body",
        NLS::Core::ArtifactType::Material,
        "material",
        "Library/Artifacts/dependency/47b24ab4b128645b99328e0a68370de1202b0ba370eafc30e8bb0b0b7cf8b5ae",
        "sha256:dependency",
        {}
    });
    manifest.entries.push_back({
        selectedPackId,
        "material:SelectedPack",
        NLS::Core::ArtifactType::Material,
        "material",
        "Library/Artifacts/pack/adb91de731a17ce4ca8979427a445db48a46097ff1a5251f9059d84649c2acac",
        "sha256:selected",
        {}
    });
    manifest.assetPacks.push_back({
        "characters",
        "hd",
        {{
            {selectedPackId, "material:SelectedPack"},
            NLS::Core::ArtifactType::Material,
            "material",
            "Library/Artifacts/pack/adb91de731a17ce4ca8979427a445db48a46097ff1a5251f9059d84649c2acac",
            "sha256:selected",
            {}
        }}
    });

    NLS::Engine::RuntimeAssetDatabase runtimeDatabase(std::move(manifest));
    NLS::Game::RuntimeMaterialPrewarmOptions options;
    options.roots.push_back({rootId, "prefab:Hero"});
    options.assetPacks.push_back({"characters", "hd"});

    EXPECT_EQ(
        NLS::Game::CollectRuntimeMaterialPrewarmTargets(runtimeDatabase, options),
        (std::vector<NLS::Engine::RuntimeAssetRef> {
            {selectedPackId, "material:SelectedPack"},
            {dependencyId, "material:Body"}
        }));
}
