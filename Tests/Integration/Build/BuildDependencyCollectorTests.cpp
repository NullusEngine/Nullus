#include <gtest/gtest.h>

#include "Build/BuildDependencyCollector.h"
#include "Build/BuildReport.h"
#include "Cook/CookTypes.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactReader.h"
#include "Assets/AudioWaveform.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/ContentSource.h"
#include "Engine/Assets/AnimationAsset.h"
#include "Engine/Assets/AudioClip.h"
#include "Engine/Assets/ParticleSystemAsset.h"
#include "Engine/Assets/PhysicsAssetCompiler.h"
#include "Engine/Assets/RuntimeManifestSerialization.h"
#include "Engine/Assets/SpriteAsset.h"
#include "Engine/Serialize/PathNamePersistentManager.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Engine/Serialize/ObjectGraphArtifact.h"
#include "VFXCompiler/VfxCompiler.h"
#include "ECS/Core/World.h"
#include "ECS/Serialization/WorldArchive.h"
#include "Engine/ECS/RenderComponents.h"
#include "Tests/Support/TestServiceLocatorOverrides.h"
#include "Assets/AssetMeta.h"
#include "Guid.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace
{
using NLS::Build::BuildDependencyCollector;
using NLS::Build::BuildProfile;
using NLS::Build::BuildReport;
using NLS::Core::ImportedAssetDB;
using NLS::Core::ArtifactManifest;
using NLS::Core::AssetDependencyKind;
using NLS::Core::AssetId;
using NLS::Core::AssetMeta;
using NLS::Core::AssetType;
using NLS::Core::ArtifactType;
using NLS::Core::ImportedArtifact;

struct SyntheticProject
{
    std::filesystem::path root;
    std::filesystem::path assets;
    std::filesystem::path artifactDatabase;
    AssetId sceneId;
    AssetId textureId;
    AssetId materialId;
    AssetId unusedMaterialId;
    std::string sceneArtifactPath;
    std::string textureArtifactPath;
    std::string materialArtifactPath;
    std::string unusedMaterialArtifactPath;

    std::filesystem::path ArtifactHostPath(const std::string& portable) const
    {
        return root / std::filesystem::path(portable);
    }
};

void WriteFile(const std::filesystem::path& path, const std::string& text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << text;
}

std::string ArtifactRelativePath(const AssetId& id)
{
    // Artifact paths must be content-addressed: Library/Artifacts/<shard>/<64 hex>.
    auto name = id.ToString();
    name.erase(std::remove(name.begin(), name.end(), '-'), name.end());
    if (name.size() < 64u)
        name.resize(64u, '0');
    const auto shard = name.substr(0u, 2u);
    return "Library/Artifacts/" + shard + "/" + name;
}

void CreateArtifactFile(const SyntheticProject& project, const std::string& relative, const std::string& bytes)
{
    const auto path = project.ArtifactHostPath(relative);
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << bytes;
}

SyntheticProject BuildSyntheticProject(const std::string& name)
{
    SyntheticProject project;
    project.root = std::filesystem::temp_directory_path() /
        ("nullus-collector-" + name + "-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    project.assets = project.root / "Assets";
    project.artifactDatabase = project.root / "Library" / "ArtifactDB";
    std::filesystem::create_directories(project.assets);
    std::filesystem::create_directories(project.artifactDatabase);

    project.sceneId = AssetId(NLS::Guid::NewDeterministic("scene-" + name));
    project.textureId = AssetId(NLS::Guid::NewDeterministic("texture-" + name));
    project.materialId = AssetId(NLS::Guid::NewDeterministic("material-" + name));
    project.unusedMaterialId = AssetId(NLS::Guid::NewDeterministic("unused-material-" + name));

    // Source assets and their .meta sidecars.
    const auto scenePath = project.assets / "Scenes" / "Main.scene";
    std::ostringstream sceneJson;
    sceneJson
        << "{\n"
        << "  \"documentId\": \"" << NLS::Guid::NewDeterministic("scene-doc-" + name).ToString() << "\",\n"
        << "  \"root\": \"" << NLS::Guid::NewDeterministic("scene-root-" + name).ToString() << "\",\n"
        << "  \"format\": \"Nullus.ObjectGraph.Scene\",\n"
        << "  \"objects\": [\n"
        << "    {\n"
        << "      \"fileID\": 1,\n"
        << "      \"id\": \"" << NLS::Guid::NewDeterministic("scene-object-" + name).ToString() << "\",\n"
        << "      \"type\": \"Test.ReferenceHolder\",\n"
        << "      \"properties\": {\n"
        << "        \"material\": {\n"
        << "          \"fileID\": 12345,\n"
        << "          \"guid\": \"" << project.materialId.ToString() << "\",\n"
        << "          \"type\": 2,\n"
        << "          \"filePath\": \"Assets/Materials/Paint.mat\"\n"
        << "        }\n"
        << "      }\n"
        << "    }\n"
        << "  ]\n"
        << "}\n";
    WriteFile(scenePath, sceneJson.str());
    WriteFile(scenePath.string() + ".meta", "GUID=" + project.sceneId.ToString() + "\nASSET_TYPE=scene\n");
    const auto materialPath = project.assets / "Materials" / "Paint.mat";
    WriteFile(materialPath, "material");
    WriteFile(materialPath.string() + ".meta", "GUID=" + project.materialId.ToString() + "\nASSET_TYPE=material\n");
    const auto texturePath = project.assets / "Textures" / "Paint.png";
    WriteFile(texturePath, "texture");
    WriteFile(texturePath.string() + ".meta", "GUID=" + project.textureId.ToString() + "\nASSET_TYPE=texture\n");
    // Kept explicitly through a keep rule, not referenced by the start scene.
    const auto unusedMaterialPath = project.assets / "Materials" / "Unused.mat";
    WriteFile(unusedMaterialPath, "unused-material");
    WriteFile(
        unusedMaterialPath.string() + ".meta",
        "GUID=" + project.unusedMaterialId.ToString() + "\nASSET_TYPE=material\n");
    WriteFile(project.assets / "Scripts" / "Player.lua", "print('hello')\n");

    ImportedAssetDB database;

    ArtifactManifest sceneManifest;
    sceneManifest.sourceAssetId = project.sceneId;
    sceneManifest.importerId = "scene";
    sceneManifest.targetPlatform = "win64";
    sceneManifest.primarySubAssetKey = "main";
    project.sceneArtifactPath = ArtifactRelativePath(project.sceneId);
    ImportedArtifact sceneArtifact;
    sceneArtifact.sourceAssetId = project.sceneId;
    sceneArtifact.subAssetKey = "main";
    sceneArtifact.artifactType = ArtifactType::Scene;
    sceneArtifact.loaderId = "scene";
    sceneArtifact.targetPlatform = "win64";
    sceneArtifact.artifactPath = project.sceneArtifactPath;
    sceneArtifact.contentHash = "sha256:" + std::filesystem::path(project.sceneArtifactPath).filename().string();
    sceneManifest.subAssets.push_back(sceneArtifact);
    sceneManifest.dependencies.push_back({
        AssetDependencyKind::ImportedArtifact,
        project.materialId.ToString(),
        "main"});
    database.UpsertManifest(sceneManifest, "Assets/Scenes/Main.scene", NLS::Core::ArtifactRecordStatus::UpToDate);

    ArtifactManifest materialManifest;
    materialManifest.sourceAssetId = project.materialId;
    materialManifest.importerId = "material";
    materialManifest.targetPlatform = "win64";
    materialManifest.primarySubAssetKey = "main";
    project.materialArtifactPath = ArtifactRelativePath(project.materialId);
    ImportedArtifact materialArtifact;
    materialArtifact.sourceAssetId = project.materialId;
    materialArtifact.subAssetKey = "main";
    materialArtifact.artifactType = ArtifactType::Material;
    materialArtifact.loaderId = "material";
    materialArtifact.targetPlatform = "win64";
    materialArtifact.artifactPath = project.materialArtifactPath;
    materialArtifact.contentHash = "sha256:" + std::filesystem::path(project.materialArtifactPath).filename().string();
    materialManifest.subAssets.push_back(materialArtifact);
    materialManifest.dependencies.push_back({
        AssetDependencyKind::ImportedArtifact,
        project.textureId.ToString(),
        "main"});
    database.UpsertManifest(materialManifest, "Assets/Materials/Paint.mat", NLS::Core::ArtifactRecordStatus::UpToDate);

    ArtifactManifest textureManifest;
    textureManifest.sourceAssetId = project.textureId;
    textureManifest.importerId = "texture";
    textureManifest.targetPlatform = "win64";
    textureManifest.primarySubAssetKey = "main";
    project.textureArtifactPath = ArtifactRelativePath(project.textureId);
    ImportedArtifact textureArtifact;
    textureArtifact.sourceAssetId = project.textureId;
    textureArtifact.subAssetKey = "main";
    textureArtifact.artifactType = ArtifactType::Texture;
    textureArtifact.loaderId = "texture";
    textureArtifact.targetPlatform = "win64";
    textureArtifact.artifactPath = project.textureArtifactPath;
    textureArtifact.contentHash = "sha256:" + std::filesystem::path(project.textureArtifactPath).filename().string();
    textureManifest.subAssets.push_back(textureArtifact);
    database.UpsertManifest(textureManifest, "Assets/Textures/Paint.png", NLS::Core::ArtifactRecordStatus::UpToDate);

    ArtifactManifest unusedMaterialManifest;
    unusedMaterialManifest.sourceAssetId = project.unusedMaterialId;
    unusedMaterialManifest.importerId = "material";
    unusedMaterialManifest.targetPlatform = "win64";
    unusedMaterialManifest.primarySubAssetKey = "main";
    project.unusedMaterialArtifactPath = ArtifactRelativePath(project.unusedMaterialId);
    ImportedArtifact unusedMaterialArtifact;
    unusedMaterialArtifact.sourceAssetId = project.unusedMaterialId;
    unusedMaterialArtifact.subAssetKey = "main";
    unusedMaterialArtifact.artifactType = ArtifactType::Material;
    unusedMaterialArtifact.loaderId = "material";
    unusedMaterialArtifact.targetPlatform = "win64";
    unusedMaterialArtifact.artifactPath = project.unusedMaterialArtifactPath;
    unusedMaterialArtifact.contentHash =
        "sha256:" + std::filesystem::path(project.unusedMaterialArtifactPath).filename().string();
    unusedMaterialManifest.subAssets.push_back(unusedMaterialArtifact);
    database.UpsertManifest(
        unusedMaterialManifest,
        "Assets/Materials/Unused.mat",
        NLS::Core::ArtifactRecordStatus::UpToDate);

    database.Save(project.artifactDatabase);
    CreateArtifactFile(project, project.sceneArtifactPath, "scene-artifact");
    CreateArtifactFile(project, project.materialArtifactPath, "material-artifact");
    CreateArtifactFile(project, project.textureArtifactPath, "texture-artifact");
    CreateArtifactFile(project, project.unusedMaterialArtifactPath, "unused-material-artifact");
    return project;
}

BuildProfile MakeProfile(const SyntheticProject& project)
{
    BuildProfile profile;
    profile.id = "windows-shipping";
    profile.displayName = "Windows Shipping";
    profile.productName = "CollectorTest";
    profile.executableName = "CollectorTest";
    profile.startScene = "Scenes/Main.scene";
    profile.mode = NLS::Build::BuildMode::Shipping;
    profile.target.platform = NLS::Build::PlatformFamily::Windows;
    profile.target.architecture = NLS::Build::Architecture::X64;
    profile.target.graphicsBackend = NLS::Build::GraphicsBackendKind::DX12;
    profile.target.artifactPlatform = "win64";
    profile.keepAssetPaths = {"Materials/Unused.mat"};
    (void)project;
    return profile;
}

class PlayerTransferTests : public testing::Test
{
protected:
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("nullus-transfer-" + NLS::Guid::New().ToString());
    NLS::Build::DependencyCollectionResult collection;

    void SetUp() override
    {
        collection.manifest.targetPlatform = "win64";
    }

    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::RuntimeAssetDatabase player;
    NLS::Tests::ScopedServiceOverride<NLS::Core::ResourceLifetimeRegistry> leases{lifetime};
    NLS::Tests::ScopedServiceOverride<NLS::Engine::RuntimeAssetDatabase> active{player};
    std::shared_ptr<NLS::Core::DirectoryContentSource> content;

    void MountPlayer()
    {
        using namespace NLS;
        std::string error;
        auto manifest = Engine::DeserializeRuntimeAssetManifest(Engine::SerializeRuntimeAssetManifest(collection.manifest), &error);
        ASSERT_TRUE(manifest) << error;
        player = Engine::RuntimeAssetDatabase(std::move(*manifest));
        ASSERT_NE(player.PlayerFiles(), nullptr);
        std::filesystem::remove_all(root / "Library");
        content = std::make_shared<Core::DirectoryContentSource>(root / "Player");
        Core::ContentSourceTable::Get().Mount((root / "Player").generic_string(), content);
    }

    void TearDown() override
    {
        if (content)
            NLS::Core::ContentSourceTable::Get().Unmount(root / "Player", content.get());
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }

    NLS::Engine::RuntimeAssetManifestEntry Add(
        ArtifactType type, const std::string& path, const std::vector<uint8_t>& payload,
        const std::string& package, NLS::Core::AssetId asset = NLS::Core::AssetId::New(), std::string selector = {},
        const NLS::Core::AudioWaveform* waveform = nullptr)
    {
        NLS::Engine::RuntimeAssetManifestEntry entry;
        entry.assetId = asset;
        entry.primary = selector.empty();
        entry.artifactType = type;
        entry.sourcePath = path;
        entry.loaderId = NLS::Core::ArtifactSchemaName(type);
        entry.codecId = entry.loaderId;
        entry.subAssetKey = selector.empty() ? entry.loaderId + ":main" : selector;
        NLS::Core::SerializedFileMetadata metadata;
        metadata.artifactType = type;
        metadata.schemaName = entry.loaderId;
        metadata.schemaVersion = NLS::Core::ArtifactSchemaVersion(type);
        metadata.sourceAssetId = entry.assetId;
        metadata.subAssetKey = entry.subAssetKey;
        metadata.codecId = entry.codecId;
        metadata.targetPlatform = "win64";
        NLS::Core::ArtifactPayload audio;
        if (waveform)
        {
            audio.artifactType = type;
            audio.subAssetKey = entry.subAssetKey;
            audio.payload.assign(payload.begin(), payload.end());
            if (!NLS::Core::AppendAudioWaveform(audio, entry.assetId, *waveform))
                throw std::runtime_error("Invalid waveform fixture");
            metadata.objects = audio.objects;
            metadata.types.push_back({type, entry.loaderId, metadata.schemaVersion, metadata.codecId, {}});
            metadata.types.push_back(audio.objectTypes.front());
        }
        const auto bytes = NLS::Core::WriteSerializedFile(metadata, waveform ? std::span<const uint8_t>(audio.payload) : std::span<const uint8_t>(payload));
        const auto hash = NLS::Core::BuildArtifactStorageFileName(bytes.data(), bytes.size());
        entry.artifactPath = (std::filesystem::path("Library/Artifacts") / NLS::Core::BuildArtifactStorageRelativePath(hash)).generic_string();
        entry.contentHash = "sha256:" + hash;
        WriteFile(root / entry.artifactPath, std::string(bytes.begin(), bytes.end()));
        collection.artifacts.push_back({entry.assetId.ToString(), path, entry.artifactPath, root / entry.artifactPath, bytes.size(), "test", package});
        collection.manifest.entries.push_back(entry);
        return entry;
    }
};
} // namespace

TEST_F(PlayerTransferTests, AudioTransferPreservesTheEncodedStreamAndRemovesEditorPeaks)
{
    using namespace NLS;
    std::ifstream input(std::filesystem::path(NLS_ROOT_DIR) / "Tests/Fixtures/PlayAudio/tone.wav", std::ios::binary);
    ASSERT_TRUE(input);
    const std::vector<uint8_t> encoded((std::istreambuf_iterator<char>(input)), {});
    std::string error;
    const auto source = Engine::DecodeAudio(encoded, error);
    ASSERT_TRUE(source) << error;
    const auto waveform = Core::BuildAudioWaveform(source->samples, source->channels);
    ASSERT_TRUE(waveform);
    const auto clip = Add(ArtifactType::Audio, "Assets/Clip.wav", encoded, "base", Core::AssetId::New(), {}, &*waveform);
    collection.manifest.roots = {clip.Reference()};
    ASSERT_TRUE(BuildDependencyCollector::SerializeForPlayer(collection, root / "Player", error)) << error;
    ASSERT_EQ(collection.manifest.entries.size(), 1u);
    const auto& entry = collection.manifest.entries.front();
    Core::ArtifactReadOptions options;
    options.requireRuntimeAuthorization = false;
    options.expectedType = ArtifactType::Audio;
    const auto file = Core::ReadArtifactFileChunked(root / "Player" / entry.artifactPath, options, &error, entry.contentHash);
    ASSERT_TRUE(file) << error;
    EXPECT_EQ(file->payload, encoded);
    ASSERT_EQ(file->metadata.objects.size(), 1u);
    EXPECT_EQ(file->metadata.objects.front().localIdentifierInFile, 1);
    EXPECT_EQ(file->metadata.types.size(), 1u);
    EXPECT_EQ(Core::EncodedAudioBytes(*file).size(), encoded.size());

    ASSERT_NO_FATAL_FAILURE(MountPlayer());
    Engine::AssetLoadError failure;
    const auto audio = player.PlayerFiles()->Load<Engine::AudioClip>(entry.Reference(), "clip", failure);
    ASSERT_TRUE(audio) << failure.message;
    const auto& pcm = audio->GetPcm();
    ASSERT_TRUE(pcm);
    EXPECT_EQ(pcm->channels, 1u);
    EXPECT_EQ(pcm->sampleRate, 48000u);
    EXPECT_EQ(pcm->FrameCount(), 4800u);
    EXPECT_EQ(pcm->samples, source->samples);
}

TEST_F(PlayerTransferTests, SpriteRetainsItsTextureDependencyAndTrimmedGeometry)
{
    using namespace NLS;
    Render::TextureArtifactData image;
    image.width = image.height = 8;
    image.format = Render::TextureFormat::RGBA8;
    auto& mip = image.mips.emplace_back();
    mip.width = mip.height = 8;
    mip.rowPitch = 32;
    mip.slicePitch = 256;
    mip.pixels.resize(mip.slicePitch, 255);
    const auto texture = Add(ArtifactType::Texture, "Assets/Atlas.png", Render::SerializeTextureArtifact(image), "base");
    Core::SpriteArtifact sprite;
    sprite.id = Guid::New().ToString();
    sprite.name = "Icon";
    sprite.textureAssetId = texture.assetId;
    sprite.textureSubAssetKey = texture.subAssetKey;
    sprite.sourceWidth = image.width;
    sprite.sourceHeight = image.height;
    sprite.x = 2;
    sprite.y = 1;
    sprite.width = 5;
    sprite.height = 6;
    sprite.pivot = {0.25f, 0.75f};
    sprite.trim = Core::SpritePixelRect{1, 1, 3, 4};
    const auto icon = Add(ArtifactType::Sprite, texture.sourcePath, Core::SerializeSpriteArtifact(sprite), "base", texture.assetId, sprite.SubAssetKey());
    collection.manifest.roots = {icon.Reference()};
    std::string error;
    ASSERT_TRUE(BuildDependencyCollector::SerializeForPlayer(collection, root / "Player", error)) << error;
    ASSERT_NO_FATAL_FAILURE(MountPlayer());
    const auto& manifest = player.GetManifest();
    ASSERT_EQ(manifest.entries.size(), 2u);
    ASSERT_EQ(manifest.roots.size(), 1u);
    const auto* entry = player.Resolve(manifest.roots.front());
    ASSERT_TRUE(entry);
    ASSERT_EQ(entry->dependencies.size(), 1u);
    const auto* atlas = player.Resolve(entry->dependencies.front());
    ASSERT_TRUE(atlas);
    EXPECT_EQ(atlas->artifactType, ArtifactType::Texture);
    EXPECT_TRUE(atlas->primary);
    Engine::AssetLoadError failure;
    const auto asset = player.PlayerFiles()->Load<Engine::SpriteAsset>(entry->Reference(), "icon", failure);
    ASSERT_TRUE(asset) << failure.message;
    const auto& loaded = asset->Capture();
    ASSERT_TRUE(loaded);
    EXPECT_FALSE(loaded->textureAssetId.IsValid());
    EXPECT_EQ(loaded->textureFile, atlas->filePath);
    EXPECT_EQ(loaded->textureSubAssetKey, texture.subAssetKey);
    EXPECT_EQ(loaded->SubAssetKey(), sprite.SubAssetKey());
    EXPECT_EQ(loaded->trim, sprite.trim);
    EXPECT_EQ(loaded->UvRect(), sprite.UvRect());
    EXPECT_EQ(loaded->LocalRect(), sprite.LocalRect());
}

TEST_F(PlayerTransferTests, AnimationClipRestoresTheModelAndSkeletonBinding)
{
    using namespace NLS;
    Animation::Model model;
    model.skeleton.id = "rig";
    model.skeleton.bones = {{"root", "root", Animation::NoBone, {}}};
    auto& clip = model.clips.emplace_back();
    clip.id = "walk";
    clip.name = "Walk";
    clip.skeleton = model.skeleton.id;
    clip.duration = 1.25;
    const auto animation = Add(ArtifactType::AnimationClip, "Assets/Hero.glb", Animation::SerializeModel(model), "base", Core::AssetId::New(), "animation:walk");
    collection.manifest.roots = {animation.Reference()};
    std::string error;
    ASSERT_TRUE(BuildDependencyCollector::SerializeForPlayer(collection, root / "Player", error)) << error;
    ASSERT_NO_FATAL_FAILURE(MountPlayer());
    ASSERT_EQ(player.GetManifest().roots.size(), 1u);
    Engine::AssetLoadError failure;
    const auto asset = player.PlayerFiles()->Load<Engine::AnimationAsset>(player.GetManifest().roots.front(), "walk", failure);
    ASSERT_TRUE(asset) << failure.message;
    ASSERT_TRUE(asset->Model());
    ASSERT_EQ(asset->Model()->clips.size(), 1u);
    const auto& restored = asset->Model()->clips.front();
    EXPECT_EQ(restored.id, clip.id);
    EXPECT_EQ(restored.skeleton, model.skeleton.id);
    EXPECT_DOUBLE_EQ(restored.duration, clip.duration);
    EXPECT_FALSE(asset->Program());
}

TEST_F(PlayerTransferTests, ShapeResolvesCollisionMeshAndMaterialThroughPackagedObjects)
{
    using namespace NLS;
    const auto materialId = Core::AssetId::New();
    const auto meshId = Core::AssetId::New();
    const auto shapeId = Core::AssetId::New();
    const auto compile = [&](auto compiler, Core::AssetType type, Core::AssetId asset, const std::string& path, const std::string& source)
    {
        const auto* descriptor = Core::FindAssetTypeDescriptor(type);
        ASSERT_TRUE(descriptor && descriptor->definition);
        const auto& binding = *descriptor->definition;
        Core::ArtifactPayload output;
        std::string error;
        ASSERT_TRUE(compiler(source, asset, descriptor->Id(), binding.schemaId, binding.schemaVersion, "editor", output, error)) << error;
        Add(output.artifactType, path, {output.payload.begin(), output.payload.end()}, "base", asset);
    };
    constexpr auto surfaceSource = R"({"version":1,"friction2D":0.25})";
    constexpr auto hullSource = R"({"version":1,"kind":"convex","vertices":[[0,0,0],[2,0,0],[0,2,0],[0,0,2]]})";
    ASSERT_NO_FATAL_FAILURE(compile(Engine::CompilePhysicsMaterialDefinition, Core::AssetType::PhysicsMaterial, materialId, "Assets/Surface.physmat", surfaceSource));
    ASSERT_NO_FATAL_FAILURE(compile(Engine::CompileCollisionMeshDefinition, Core::AssetType::CollisionMesh, meshId, "Assets/Hull.collisionmesh", hullSource));
    const auto shape = R"({"version":1,"shapes":[{"id":7,"type":"mesh","mesh":{"guid":")" + meshId.ToString()
                       + R"("},"material":{"type":3,"guid":")" + materialId.ToString() + R"("}}]})";
    ASSERT_NO_FATAL_FAILURE(compile(Engine::CompilePhysicsShapeDefinition, Core::AssetType::PhysicsShape, shapeId, "Assets/Hull.physshape", shape));
    collection.manifest.roots = {collection.manifest.entries.back().Reference()};
    std::string error;
    ASSERT_TRUE(BuildDependencyCollector::SerializeForPlayer(collection, root / "Player", error)) << error;
    ASSERT_NO_FATAL_FAILURE(MountPlayer());
    ASSERT_EQ(player.GetManifest().roots.size(), 1u);
    const auto* owner = player.Resolve(player.GetManifest().roots.front());
    ASSERT_TRUE(owner);
    EXPECT_EQ(owner->dependencies.size(), 2u);
    Engine::AssetLoadError failure;
    const auto* files = player.PlayerFiles();
    const auto asset = files->Load<Engine::PhysicsShapeVersion>(owner->Reference(), "shape", failure);
    ASSERT_TRUE(asset) << failure.message;
    ASSERT_TRUE(asset->data);
    ASSERT_EQ(asset->data->parts.size(), 1u);
    const auto& part = asset->data->parts.front();
    EXPECT_EQ(part.id, 7u);
    EXPECT_FALSE(part.collisionMesh.guid.IsValid());
    EXPECT_FALSE(part.material.guid.IsValid());
    const auto* mesh = player.ResolveObject(part.collisionMesh);
    const auto* surface = player.ResolveObject(part.material);
    ASSERT_TRUE(mesh && surface);
    EXPECT_EQ(mesh->sourcePath, "Assets/Hull.collisionmesh");
    EXPECT_EQ(surface->sourcePath, "Assets/Surface.physmat");
    const auto hull = files->Load<Engine::CollisionMeshVersion>(mesh->Reference(), "mesh", failure);
    ASSERT_TRUE(hull) << failure.message;
    ASSERT_TRUE(hull->mesh);
    const auto material = files->Load<Engine::PhysicsMaterialData>(surface->Reference(), "surface", failure);
    ASSERT_TRUE(material) << failure.message;
    EXPECT_FLOAT_EQ(material->friction2D, 0.25f);
}

TEST_F(PlayerTransferTests, MeshAndMaterialFromOneSourceKeepTheirSubAssetAndPackagedHash)
{
    using namespace NLS;
    const auto model = Core::AssetId::New();
    const auto source = model.ToString();
    const auto mesh = Add(ArtifactType::Mesh, "Assets/Hero.fbx", {1, 3}, "base", model, "mesh:left");
    const auto material = Add(ArtifactType::Material, "Assets/Hero.fbx", {2, 4}, "base", model, "material:blue");
    ECS::World world;
    Engine::RegisterRenderComponents(world);
    const auto entity = world.CreateEntity();
    Engine::MeshRender render;
    render.mesh = {source, mesh.subAssetKey};
    render.material = {source, material.subAssetKey};
    render.sourceObjectKey = source;
    world.AddComponent<Engine::MeshRender>(entity, render);
    world.SetEnabled<Engine::MeshRender>(entity, false);
    auto document = ECS::WorldArchive::CaptureAll(world);
    ASSERT_EQ(document.resources.size(), 2u);
    for (auto& reference : document.resources)
        reference.hashOrVersion = reference.subAssetKey == mesh.subAssetKey ? mesh.contentHash : material.contentHash;
    const auto bytes = ECS::WorldArchive::Encode(document);
    const auto scene = Add(ArtifactType::ECSScene, "Assets/Main.ecsscene", {bytes.begin(), bytes.end()}, "base");
    collection.manifest.roots = {scene.Reference()};
    std::string error;
    ASSERT_TRUE(BuildDependencyCollector::SerializeForPlayer(collection, root / "Player", error)) << error;
    Engine::RuntimeAssetDatabase database(collection.manifest);
    Tests::ScopedServiceOverride<Engine::RuntimeAssetDatabase> publication(database);
    const auto* level = database.Resolve(collection.manifest.roots.front());
    ASSERT_TRUE(level);
    ASSERT_EQ(level->dependencies.size(), 2u);
    Core::ArtifactReadOptions options;
    options.requireRuntimeAuthorization = false;
    options.expectedType = ArtifactType::ECSScene;
    const auto file = Core::ReadArtifactFileChunked(root / "Player" / level->artifactPath, options, &error, level->contentHash);
    ASSERT_TRUE(file) << error;
    auto transferred = ECS::WorldArchive::Parse({reinterpret_cast<const char*>(file->payload.data()), file->payload.size()});
    ASSERT_EQ(transferred.resources.size(), 2u);
    EXPECT_NE(transferred.resources[0].guid, transferred.resources[1].guid);
    ECS::World loaded;
    Engine::RegisterRenderComponents(loaded);
    ECS::ArchiveLoadOptions loadOptions;
    loadOptions.resolveResource = [&](const ECS::ResourceDependency& resource)
    {
        const auto* entry = database.Resolve({{}, {}, resource.guid, 1});
        return entry && entry->subAssetKey == resource.subAssetKey && entry->contentHash == resource.hashOrVersion;
    };
    const auto result = ECS::WorldArchive::Instantiate(loaded, transferred, loadOptions);
    ASSERT_EQ(result.entities.size(), 1u);
    const auto& value = loaded.ReadComponent<Engine::MeshRender>(result.entities.front());
    EXPECT_EQ(value.mesh.subAssetKey, mesh.subAssetKey);
    EXPECT_EQ(value.material.subAssetKey, material.subAssetKey);
    EXPECT_NE(value.mesh.guid, value.material.guid);
    EXPECT_EQ(value.sourceObjectKey, source);
    EXPECT_FALSE(loaded.IsEnabled<Engine::MeshRender>(result.entities.front()));
}

TEST_F(PlayerTransferTests, ReflectedAndNestedPatchReferencesTransferWithoutPriorDependencyRows)
{
    using namespace NLS;
    using Value = Engine::PropertyValue;
    const auto ui = Add(ArtifactType::Audio, "Assets/Hud.wav", {1, 2, 3}, "base");
    const auto second = Add(ArtifactType::Texture, "Assets/Icon.png", {3, 4, 5}, "base");
    const auto resource = Value::Object({{"assetId", Value::String(ui.assetId.ToString())},
                                         {"resourcePath", Value::String(ui.sourcePath)}});
    const auto nested = Value::Object({{"guid", Value::String({})}, {"path", Value::String("Icon.png")}, {"subAssetKey", Value::String(second.subAssetKey)}});
    Engine::ObjectGraphDocument document;
    document.documentId = Guid::New();
    document.root = Engine::ObjectId(Guid::New());
    std::vector<Engine::PropertyRecord> properties{{"document", resource}, {"literal", Value::String("Icon.png")}};
    document.objects.emplace_back(document.root, "Test.ResourceHolder", "Root", "Root", Engine::ObjectRecordState::Alive, properties, 61);
    document.overrides.push_back(Engine::PatchOperation::ReplaceProperty(document.root, "images", Value::Array({nested})));
    std::vector<Core::AssetReference> references;
    document.VisitAssetReferences([](const auto&, const auto*, auto, auto) {},
                                  [&](const auto& reference)
                                  { references.push_back(reference); });
    ASSERT_EQ(references.size(), 2u);
    EXPECT_EQ(references.front().guid, ui.assetId.ToString());
    EXPECT_EQ(references.back().path, "Icon.png");

    Core::ArtifactPayload graph;
    graph.artifactType = ArtifactType::Scene;
    std::string error;
    ASSERT_TRUE(Engine::WriteObjectGraphArtifact(document, graph, error)) << error;
    const auto scene = Add(ArtifactType::Scene, "Assets/Canvas.scene", {graph.payload.begin(), graph.payload.end()}, "base");
    collection.manifest.roots = {scene.Reference()};
    ASSERT_TRUE(BuildDependencyCollector::SerializeForPlayer(collection, root / "Player", error)) << error;
    Engine::RuntimeAssetDatabase database(collection.manifest);
    const auto* level = database.Resolve(collection.manifest.roots.front());
    ASSERT_TRUE(level);
    ASSERT_EQ(level->dependencies.size(), 2u);
    Core::ArtifactReadOptions options;
    options.requireRuntimeAuthorization = false;
    options.expectedType = ArtifactType::Scene;
    const auto file = Core::ReadArtifactFileChunked(root / "Player" / level->artifactPath, options, &error, level->contentHash);
    ASSERT_TRUE(file) << error;
    ASSERT_EQ(file->metadata.externals.size(), 2u);
    const auto result = Engine::ReadObjectGraphArtifact(file->payload);
    ASSERT_TRUE(result);
    ASSERT_EQ(result->objects.size(), 1u);
    ASSERT_EQ(result->objects.front().properties.size(), 2u);
    EXPECT_EQ(result->objects.front().properties.back().value.GetString(), "Icon.png");
    references.clear();
    result->VisitAssetReferences([](const auto&, const auto*, auto, auto) {},
                                 [&](const auto& reference)
                                 { references.push_back(reference); });
    ASSERT_EQ(references.size(), 2u);
    for (size_t i = 0; i < references.size(); ++i)
    {
        EXPECT_TRUE(references[i].guid.empty());
        EXPECT_EQ(references[i].path, level->dependencies[i].filePath);
    }
    EXPECT_EQ(resource.GetObject().front().second.GetString(), ui.assetId.ToString());
}

TEST_F(PlayerTransferTests, PlayerTransferFindsGraphEdgesAndDeduplicatesOpaqueContentAcrossPacks)
{
    using namespace NLS;
    const std::vector<uint8_t> opaque{1, 9, 4, 8, 0, 12};
    const auto texture = Add(ArtifactType::Texture, "Assets/T.png", opaque, "base");
    const auto packed = Add(ArtifactType::Texture, "Assets/Resources/P.png", opaque, "bonus");
    const auto unused = Add(ArtifactType::Audio, "Assets/Unused.wav", opaque, "base");
    Engine::ObjectGraphDocument document;
    document.documentId = Guid::New();
    document.root = Engine::ObjectId(Guid::New());
    const auto local = Engine::MakeLocalIdentifierInFile(texture.assetId.GetGuid(), texture.subAssetKey);
    const auto object = Engine::ObjectIdentifier::Asset(Engine::AssetId(texture.assetId.GetGuid()), local, texture.sourcePath);
    document.objects.emplace_back(document.root, "Test.ReferenceHolder", "Root", "Root", Engine::ObjectRecordState::Alive, std::vector<Engine::PropertyRecord>{{"texture", Engine::PropertyValue::ObjectReference(object)}}, 96);
    Core::ArtifactPayload graph;
    graph.artifactType = ArtifactType::Scene;
    std::string error;
    ASSERT_TRUE(Engine::WriteObjectGraphArtifact(document, graph, error)) << error;
    const auto scene = Add(ArtifactType::Scene, "Assets/Main.scene", {graph.payload.begin(), graph.payload.end()}, "base");
    auto asset = VFX::CreateDefaultSystem();
    asset.emitters.front().sprite.texture = {texture.assetId.ToString(), local};
    asset.emitters.front().ribbon.texture = {unused.assetId.ToString(), 42};
    VFX::CompiledSystem compiled;
    std::vector<VFX::Diagnostic> diagnostics;
    ASSERT_TRUE(VFX::CompileSystem(asset, compiled, diagnostics));
    const auto program = VFX::SerializeCompiledSystem(compiled, false);
    const auto vfx = Add(ArtifactType::VfxSystem, "Assets/Sparks.vfx", {program.begin(), program.end()}, "base");
    collection.manifest.roots = {scene.Reference(), vfx.Reference()};
    collection.manifest.assetPacks.push_back({"bonus", "hd", {{packed.Reference()}}});
    auto broken = collection;
    broken.manifest.entries.front().contentHash = "sha256:invalid";
    EXPECT_FALSE(BuildDependencyCollector::SerializeForPlayer(broken, root / "Player", error));
    EXPECT_EQ(broken.manifest.schemaVersion, 1u);
    EXPECT_EQ(broken.manifest.roots.front(), scene.Reference());

    auto repeated = collection;
    ASSERT_TRUE(BuildDependencyCollector::SerializeForPlayer(collection, root / "Player", error)) << error;
    ASSERT_TRUE(BuildDependencyCollector::SerializeForPlayer(repeated, root / "Player", error)) << error;
    const auto& manifest = collection.manifest;
    EXPECT_EQ(manifest.schemaVersion, Engine::kPathNameManifestVersion);
    ASSERT_EQ(manifest.entries.size(), 4u);
    ASSERT_EQ(collection.artifacts.size(), 3u);
    const auto serialized = Engine::SerializeRuntimeAssetManifest(manifest);
    EXPECT_EQ(Engine::SerializeRuntimeAssetManifest(repeated.manifest), serialized);
    EXPECT_EQ(serialized.find(unused.sourcePath), std::string::npos);
    EXPECT_EQ(serialized.find(texture.assetId.ToString()), std::string::npos);
    ASSERT_NO_FATAL_FAILURE(MountPlayer());
    const auto* level = player.Resolve(manifest.roots.front());
    ASSERT_TRUE(level);
    ASSERT_EQ(level->dependencies.size(), 1u);
    const auto* image = player.Resolve(level->dependencies.front());
    ASSERT_TRUE(image);
    EXPECT_EQ(image->sourcePath, texture.sourcePath);
    ASSERT_EQ(manifest.preloadData.size(), 2u);
    const auto* effect = player.Resolve(manifest.roots.back());
    ASSERT_NE(effect, nullptr);
    EXPECT_EQ(effect->dependencies, level->dependencies);
    Core::ArtifactReadOptions vfxOptions;
    vfxOptions.expectedType = ArtifactType::VfxSystem;
    vfxOptions.requireRuntimeAuthorization = false;
    const auto vfxFile = Core::ReadArtifactFileChunked(root / "Player" / effect->artifactPath, vfxOptions, &error, effect->contentHash);
    ASSERT_TRUE(vfxFile) << error;
    const std::string playerProgram(vfxFile->payload.begin(), vfxFile->payload.end());
    EXPECT_EQ(playerProgram.find(texture.assetId.ToString()), std::string::npos);
    EXPECT_EQ(playerProgram.find(unused.assetId.ToString()), std::string::npos);
    Engine::AssetLoadError failure;
    const auto particles = player.PlayerFiles()->Load<Engine::ParticleSystemAsset>(effect->Reference(), "sparks", failure);
    ASSERT_TRUE(particles) << failure.message;
    const auto& loaded = particles->Program();
    ASSERT_TRUE(loaded && loaded->packaged);
    ASSERT_FALSE(loaded->asset.emitters.empty());
    const auto& emitter = loaded->asset.emitters.front();
    EXPECT_TRUE(emitter.sprite.texture.guid.empty());
    EXPECT_EQ(emitter.sprite.texture.filePath, image->filePath);
    EXPECT_EQ(emitter.sprite.texture.localId, image->localIdentifierInFile);
    EXPECT_TRUE(emitter.ribbon.texture.Empty());
    ASSERT_EQ(manifest.preloadData.front().objects.size(), 2u);
    EXPECT_EQ(manifest.preloadData.front().objects.front(), image->Reference());
    EXPECT_EQ(manifest.preloadData.front().objects.back(), level->Reference());
    ASSERT_EQ(manifest.assetPacks.size(), 1u);
    ASSERT_EQ(manifest.assetPacks.front().entries.size(), 1u);
    const auto* other = player.Resolve(manifest.assetPacks.front().entries.front().reference);
    ASSERT_TRUE(other);
    EXPECT_NE(other->filePath, image->filePath);
    EXPECT_EQ(other->artifactPath, image->artifactPath);
    ASSERT_EQ(collection.packageArtifactPaths.size(), 1u);
    EXPECT_TRUE(collection.packageArtifactPaths.front().second.empty());

    Core::ArtifactReadOptions options;
    options.requireRuntimeAuthorization = false;
    options.expectedType = ArtifactType::Scene;
    const auto file = Core::ReadArtifactFileChunked(root / "Player" / level->artifactPath, options, &error, level->contentHash);
    ASSERT_TRUE(file) << error;
    EXPECT_FALSE(file->metadata.sourceAssetId.IsValid());
    ASSERT_EQ(file->metadata.externals.size(), 1u);
    EXPECT_FALSE(file->metadata.externals.front().assetId.IsValid());
    EXPECT_EQ(file->metadata.externals.front().path, image->filePath);
    ASSERT_TRUE(file->metadata.FindObject(1));
    const auto sceneGraph = Engine::ReadObjectGraphArtifact(file->payload);
    ASSERT_TRUE(sceneGraph);
    ASSERT_EQ(sceneGraph->objects.size(), 1u);
    EXPECT_EQ(sceneGraph->objects.front().localIdentifierInFile, 1);
    const auto& reference = sceneGraph->objects.front().properties.front().value.GetObjectReference();
    EXPECT_FALSE(reference.guid.IsValid());
    EXPECT_EQ(player.ResolveObject(reference), image);
    options.expectedType = ArtifactType::Texture;
    const auto data = Core::ReadArtifactFileChunked(root / "Player" / image->artifactPath, options, &error, image->contentHash);
    ASSERT_TRUE(data) << error;
    EXPECT_EQ(data->payload, opaque);
}

TEST(BuildDependencyCollectorTests, SpriteContentRequiresAndRetainsItsImplicitShader)
{
    const auto project = BuildSyntheticProject("sprite-shader");
    const auto profile = MakeProfile(project);
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(project.artifactDatabase));
    auto spriteManifest = database.BuildManifestForSource(project.materialId, "win64");
    ASSERT_TRUE(spriteManifest.has_value());
    ASSERT_EQ(spriteManifest->subAssets.size(), 1u);
    spriteManifest->subAssets.front().artifactType = ArtifactType::Sprite;
    spriteManifest->subAssets.front().loaderId = "sprite";
    database.UpsertManifest(*spriteManifest, "Assets/Materials/Paint.mat",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(project.artifactDatabase));

    BuildReport missingReport;
    NLS::Build::DependencyCollectionResult missingResult;
    EXPECT_FALSE(BuildDependencyCollector::Collect(project.root, project.assets, profile,
        project.artifactDatabase, missingResult, missingReport));
    EXPECT_NE(missingReport.FormatSummary().find("build-sprite-shader-not-cooked"), std::string::npos);

    const AssetId shaderId(NLS::Cook::MakeEngineAssetGuid("Assets/Engine/Shaders/ShaderLab/SpriteUnlit.shader"));
    ArtifactManifest shaderManifest;
    shaderManifest.sourceAssetId = shaderId;
    shaderManifest.importerId = "shader";
    shaderManifest.targetPlatform = "win64";
    shaderManifest.primarySubAssetKey = "shader:SpriteUnlit";
    ImportedArtifact shader;
    shader.sourceAssetId = shaderId;
    shader.subAssetKey = shaderManifest.primarySubAssetKey;
    shader.artifactType = ArtifactType::Shader;
    shader.loaderId = "shader";
    shader.targetPlatform = "win64";
    shader.artifactPath = ArtifactRelativePath(shaderId);
    shader.contentHash = "sha256:" + std::filesystem::path(shader.artifactPath).filename().string();
    shaderManifest.subAssets.push_back(shader);
    database.UpsertManifest(shaderManifest, "Assets/Engine/Shaders/ShaderLab/SpriteUnlit.shader",
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(project.artifactDatabase));
    CreateArtifactFile(project, shader.artifactPath, "cooked-sprite-shader");

    BuildReport report;
    NLS::Build::DependencyCollectionResult result;
    ASSERT_TRUE(BuildDependencyCollector::Collect(project.root, project.assets, profile,
        project.artifactDatabase, result, report)) << report.FormatSummary();
    const auto found = std::find_if(result.artifacts.begin(), result.artifacts.end(),
        [&shader](const auto& artifact) { return artifact.artifactPath == shader.artifactPath; });
    ASSERT_NE(found, result.artifacts.end());
    EXPECT_EQ(found->reason, "Sprite renderer default shader");
    EXPECT_EQ(result.manifest.entries.size(), 5u);
}

TEST(BuildDependencyCollectorTests, CollectsNestedDependenciesAndRawAssets)
{
    const auto project = BuildSyntheticProject("nested");
    WriteFile(project.assets / "Scenes" / "Main.scene", "Only the cooked graph is used for packaging.");
    const auto profile = MakeProfile(project);

    BuildReport report;
    NLS::Build::DependencyCollectionResult result;
    ASSERT_TRUE(BuildDependencyCollector::Collect(
        project.root,
        project.assets,
        profile,
        project.artifactDatabase,
        result,
        report)) << report.FormatSummary();

    EXPECT_EQ(result.manifest.targetPlatform, "win64");
    EXPECT_EQ(result.manifest.entries.size(), 4u);
    EXPECT_EQ(result.artifacts.size(), 4u);

    const auto hasArtifact = [&result](const std::string& artifactPath)
    {
        return std::any_of(
            result.artifacts.begin(),
            result.artifacts.end(),
            [&artifactPath](const NLS::Build::CollectedArtifact& artifact)
            {
                return artifact.artifactPath == artifactPath;
            });
    };
    EXPECT_TRUE(hasArtifact(project.materialArtifactPath));
    EXPECT_TRUE(hasArtifact(project.sceneArtifactPath));
    EXPECT_TRUE(hasArtifact(project.textureArtifactPath));
    EXPECT_TRUE(hasArtifact(project.unusedMaterialArtifactPath));

    // A keep rule that names an asset by path resolves to the manifest's
    // primary sub-asset and is reported with the rule as its reason.
    const auto unusedReason = std::find_if(
        result.artifacts.begin(),
        result.artifacts.end(),
        [&project](const NLS::Build::CollectedArtifact& artifact)
        {
            return artifact.artifactPath == project.unusedMaterialArtifactPath;
        });
    ASSERT_NE(unusedReason, result.artifacts.end());
    EXPECT_EQ(unusedReason->reason, "keep-rule:Materials/Unused.mat");

    // The scene reference introduces the paint material; the material manifest
    // then introduces the texture.
    const auto materialReason = std::find_if(
        result.artifacts.begin(),
        result.artifacts.end(),
        [&project](const NLS::Build::CollectedArtifact& artifact)
        {
            return artifact.artifactPath == project.materialArtifactPath;
        });
    ASSERT_NE(materialReason, result.artifacts.end());
    EXPECT_EQ(materialReason->reason, "start-scene:reference");

    const auto textureReason = std::find_if(
        result.artifacts.begin(),
        result.artifacts.end(),
        [&project](const NLS::Build::CollectedArtifact& artifact)
        {
            return artifact.artifactPath == project.textureArtifactPath;
        });
    ASSERT_NE(textureReason, result.artifacts.end());
    EXPECT_EQ(textureReason->reason, "dependency-of:main");

    // Explicit raw inputs travel loose. The startup scene travels in the manifest.
    const auto hasRaw = [&result](const std::string& suffix)
    {
        return std::any_of(
            result.rawFiles.begin(),
            result.rawFiles.end(),
            [&suffix](const NLS::Build::CollectedRawFile& file)
            {
                return file.hostPath.generic_string().find(suffix) != std::string::npos;
            });
    };
    EXPECT_TRUE(hasRaw("Scripts/Player.lua"));
    EXPECT_FALSE(hasRaw("Scenes/Main.scene"));

    std::error_code cleanupError;
    std::filesystem::remove_all(project.root, cleanupError);
}

TEST(BuildDependencyCollectorTests, MissingArtifactFailsTheBuild)
{
    auto project = BuildSyntheticProject("missing");
    std::filesystem::remove(project.ArtifactHostPath(project.textureArtifactPath));

    const auto profile = MakeProfile(project);
    BuildReport report;
    NLS::Build::DependencyCollectionResult result;
    EXPECT_FALSE(BuildDependencyCollector::Collect(
        project.root,
        project.assets,
        profile,
        project.artifactDatabase,
        result,
        report));
    EXPECT_TRUE(report.HasErrors());
    EXPECT_NE(report.FormatSummary().find("build-artifact-file-missing"), std::string::npos);

    std::error_code cleanupError;
    std::filesystem::remove_all(project.root, cleanupError);
}

TEST(BuildDependencyCollectorTests, DuplicateGuidFailsTheBuild)
{
    auto project = BuildSyntheticProject("duplicate");
    // Two meta files claiming the same GUID.
    WriteFile(
        project.assets / "Textures" / "Copy.png.meta",
        "GUID=" + project.textureId.ToString() + "\nASSET_TYPE=texture\n");

    const auto profile = MakeProfile(project);
    BuildReport report;
    NLS::Build::DependencyCollectionResult result;
    EXPECT_FALSE(BuildDependencyCollector::Collect(
        project.root,
        project.assets,
        profile,
        project.artifactDatabase,
        result,
        report));
    EXPECT_NE(report.FormatSummary().find("build-duplicate-guid"), std::string::npos);

    std::error_code cleanupError;
    std::filesystem::remove_all(project.root, cleanupError);
}

TEST(BuildDependencyCollectorTests, MissingStartSceneFailsTheBuild)
{
    const auto project = BuildSyntheticProject("scene-missing");
    auto profile = MakeProfile(project);
    profile.startScene = "Scenes/DoesNotExist.scene";

    BuildReport report;
    NLS::Build::DependencyCollectionResult result;
    EXPECT_FALSE(BuildDependencyCollector::Collect(
        project.root,
        project.assets,
        profile,
        project.artifactDatabase,
        result,
        report));
    EXPECT_NE(report.FormatSummary().find("build-start-scene-missing"), std::string::npos);

    std::error_code cleanupError;
    std::filesystem::remove_all(project.root, cleanupError);
}

TEST(BuildDependencyCollectorTests, WildcardKeepRulesAreSupported)
{
    EXPECT_TRUE(BuildDependencyCollector::MatchesWildcard("Scenes/*.scene", "Scenes/Main.scene"));
    EXPECT_TRUE(BuildDependencyCollector::MatchesWildcard("Textures/**", "Textures/UI/Icon.png"));
    EXPECT_FALSE(BuildDependencyCollector::MatchesWildcard("Scenes/*.scene", "Materials/Paint.mat"));
    EXPECT_TRUE(BuildDependencyCollector::MatchesWildcard("*", "anything"));
}
