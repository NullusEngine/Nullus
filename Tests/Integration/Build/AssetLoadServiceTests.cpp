#include <gtest/gtest.h>

#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/AssetReference.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/ContentSource.h"
#include "Assets/SerializedFile.h"
#include "Assets/NpakArchive.h"
#include "Core/ServiceLocator.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/MeshManager.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ResourceManagement/TextureManager.h"
#include "Engine/Assets/AssetLoadService.h"
#include "Engine/Assets/GpuAssetLoaders.h"
#include "Engine/Serialize/PathNamePersistentManager.h"
#include "Build/BuildDependencyCollector.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Engine/Assets/RuntimeManifestSerialization.h"
#include "Components/UICanvasComponent.h"
#include "Engine/SceneSystem/SceneManager.h"
#include "Engine/Serialize/ObjectGraphSerializer.h"
#include "Engine/Serialize/ObjectGraphWriter.h"
#include "Serialize/Serializer.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Engine/UI/UIDocumentRuntimeResolver.h"
#include "Engine/UI/UIStyleAssetBinding.h"
#include "UI/Styling/UIStyleSheet.h"
#include "UI/Styling/NSSParser.h"
#include "UI/Core/UIElement.h"
#include "Guid.h"
#include "Rendering/Resources/Texture2D.h"
#include "Rendering/Resources/TextureCube.h"
#include "Rendering/Resources/Loaders/TextureLoader.h"
#include "Rendering/Assets/MaterialAsset.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Jobs/JobSystem.h"
#include "Jobs/JobSafety.h"
#include "Jobs/BackgroundJobQueue.h"
#include "Tests/Support/DeterministicTextureRhiDevice.h"
#include "Tests/Support/TestServiceLocatorOverrides.h"
#include "UI/Text/UIFontAtlas.h"
#include "UI/Controls/Image.h"
#include "UI/Documents/UIDocument.h"
#include "UI/Documents/VisualTreeAssetCodec.h"
#include "UI/Text/UILocalizationTable.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <initializer_list>
#include <thread>
#include <vector>

namespace
{
std::filesystem::path WriteContentArtifact(const std::filesystem::path& root, const std::vector<uint8_t>& bytes)
{
    const auto hash = NLS::Core::BuildArtifactStorageFileName(bytes.data(), bytes.size());
    const auto path = root / "Artifacts" / NLS::Core::BuildArtifactStorageRelativePath(hash);
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    EXPECT_TRUE(output.good());
    return path;
}

struct AudioLoadFixture
{
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("NullusAssetLoadConcurrency-" + NLS::Guid::New().ToString());
    NLS::Core::AssetId assetId = NLS::Core::AssetId::New();
    NLS::Engine::RuntimeAssetManifest manifest;

    explicit AudioLoadFixture(std::initializer_list<std::string> subAssets)
    {
        manifest.targetPlatform = "win64";
        for (const auto& key : subAssets)
        {
            NLS::Core::SerializedFileMetadata metadata;
            metadata.artifactType = NLS::Core::ArtifactType::Audio;
            metadata.schemaName = "audio";
            metadata.schemaVersion = NLS::Core::ArtifactSchemaVersion(metadata.artifactType);
            metadata.sourceAssetId = assetId;
            metadata.subAssetKey = key;
            metadata.targetPlatform = manifest.targetPlatform;
            const auto path = WriteContentArtifact(root,
                NLS::Core::WriteSerializedFile(metadata, std::vector<uint8_t> {1u}));
            manifest.entries.push_back({assetId, key, NLS::Core::ArtifactType::Audio, "audio",
                path.generic_string(), "sha256:" + path.filename().generic_string(), {}});
        }
    }

    ~AudioLoadFixture()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
};

struct ScopedRuntimeStyleResolver
{
    ScopedRuntimeStyleResolver() { NLS::Engine::InstallRuntimeUIStyleAssetResolver(); }
    ~ScopedRuntimeStyleResolver()
    {
        NLS::UI::ClearUIStyleAssetResolver();
        NLS::UI::ClearUIDocumentResourceResolver();
    }
};

TEST(AssetLoadServiceTests, EditorPreloadTraversesDependenciesAndReleasesBytesAtTheOuterReadBoundary)
{
    using namespace NLS;
    AudioLoadFixture fixture{"audio:main", "audio:child"};
    const auto root = fixture.manifest.entries.front().Reference();
    const auto child = fixture.manifest.entries.back().Reference();
    fixture.manifest.entries.front().dependencies = {child};
    const Engine::RuntimeAssetDatabase database(fixture.manifest);
    Engine::AssetLoadService service(database, fixture.root);
    Engine::ObjectGraphDocument graph;
    graph.root = Engine::ObjectId(Guid::New());
    const auto reference = Engine::ObjectIdentifier::Asset(Engine::AssetId(fixture.assetId.GetGuid()),
                                                           Engine::MakeLocalIdentifierInFile(fixture.assetId.GetGuid(), root.subAssetKey));
    graph.objects.emplace_back(graph.root, "Test.Holder", "Root", "Root", Engine::ObjectRecordState::Alive, std::vector<Engine::PropertyRecord>{{"first", Engine::PropertyValue::ObjectReference(reference)}, {"second", Engine::PropertyValue::ObjectReference(reference)}}, 1);
    std::string error;
    EXPECT_FALSE(service.PreloadPlayReferences(graph, error));
    ASSERT_TRUE(service.BeginManifestRead());
    ASSERT_TRUE(service.BeginManifestRead());
    ASSERT_TRUE(service.PreloadPlayReferences(graph, error)) << error;
    service.EndManifestRead();
    ASSERT_TRUE(std::filesystem::remove(fixture.manifest.entries.back().artifactPath));
    ASSERT_TRUE(service.PreloadPlayReferences(graph, error)) << error;
    Engine::AssetLoadError failure;
    EXPECT_TRUE(service.LoadArtifact(child, failure)) << failure.message;
    EXPECT_FALSE(service.LoadArtifact(child, failure, Core::ArtifactType::Texture));
    service.EndManifestRead();
    EXPECT_FALSE(service.LoadArtifact(child, failure));
    ASSERT_TRUE(service.BeginManifestRead());
    EXPECT_FALSE(service.PreloadPlayReferences(graph, error));
    EXPECT_NE(error.find("Cannot preload"), std::string::npos);
    service.EndManifestRead();
}

TEST(AssetLoadServiceTests, AuthoredReferencesSelectUniquePrimaryAndConsistentSelectors)
{
    using namespace NLS;
    AudioLoadFixture fixture{"audio:left", "audio:right", "audio:main"};
    for (auto& item : fixture.manifest.entries)
        item.sourcePath = "Assets/Audio/Clip.wav";
    const Core::AssetReference path{{}, {}, "Audio/./Clip.wav"};
    EXPECT_FALSE(Engine::RuntimeAssetDatabase(fixture.manifest).ResolveSourceReference(path));
    fixture.manifest.entries.back().primary = true;
    const Engine::RuntimeAssetDatabase database(fixture.manifest);
    const auto* main = database.ResolveSourceReference(path);
    ASSERT_NE(main, nullptr);
    EXPECT_EQ(main->subAssetKey, "audio:main");
    const auto* left = database.ResolveSourceReference({{}, "audio:left", path.path});
    ASSERT_NE(left, nullptr);
    EXPECT_EQ(left->subAssetKey, "audio:left");
    const auto localId = Engine::MakeLocalIdentifierInFile(fixture.assetId.GetGuid(), "audio:left");
    EXPECT_EQ(database.ResolveSourceReference({fixture.assetId.ToString(), {}, {}, localId}), left);
    EXPECT_FALSE(database.ResolveSourceReference({fixture.assetId.ToString(), "audio:right", {}, localId}));
    EXPECT_FALSE(database.ResolveSourceReference({{}, {}, "../Assets/Audio/Clip.wav"}));
    fixture.manifest.entries.front().primary = true;
    EXPECT_FALSE(Engine::RuntimeAssetDatabase(fixture.manifest).ResolveSourceReference(path));
}

TEST(AssetLoadServiceTests, RuntimeManifestResolvesCanonicalSourcePathByArtifactType)
{
    using namespace NLS;

    const auto sourceAsset = Core::AssetId::New();
    const auto sceneSubAsset = Core::AssetId::New();
    const auto meshSubAsset = Core::AssetId::New();
    Engine::RuntimeAssetManifest manifest;

    Engine::RuntimeAssetManifestEntry scene;
    scene.assetId = sourceAsset;
    scene.subAssetKey = "scene:main";
    scene.artifactType = Core::ArtifactType::Scene;
    scene.sourcePath = "Assets/Scenes/Runtime.scene";
    scene.primary = true;
    manifest.entries.push_back(scene);

    Engine::RuntimeAssetManifestEntry secondaryScene = scene;
    secondaryScene.assetId = sceneSubAsset;
    secondaryScene.subAssetKey = "scene:preview";
    secondaryScene.primary = false;
    manifest.entries.push_back(secondaryScene);

    Engine::RuntimeAssetManifestEntry mesh = scene;
    mesh.assetId = meshSubAsset;
    mesh.subAssetKey = "mesh:main";
    mesh.artifactType = Core::ArtifactType::Mesh;
    mesh.primary = false;
    manifest.entries.push_back(mesh);

    const Engine::RuntimeAssetDatabase database(std::move(manifest));
    const auto* resolvedScene = database.ResolveSourcePath("Assets/Scenes/./Runtime.scene", Core::ArtifactType::Scene);
    ASSERT_NE(resolvedScene, nullptr);
    EXPECT_EQ(resolvedScene->subAssetKey, "scene:main");
    const auto* resolvedMesh = database.ResolveSourcePath("Assets/Scenes/Runtime.scene", Core::ArtifactType::Mesh);
    ASSERT_NE(resolvedMesh, nullptr);
    EXPECT_EQ(resolvedMesh->subAssetKey, "mesh:main");
    EXPECT_EQ(database.ResolveSourcePath("D:/Project/Assets/Scenes/Runtime.scene", Core::ArtifactType::Scene), nullptr);
}

TEST(AssetLoadServiceTests, RuntimeManifestRejectsAmbiguousSourcePathWithoutPrimary)
{
    using namespace NLS;

    Engine::RuntimeAssetManifest manifest;
    for (const auto& subAssetKey : {"scene:first", "scene:second"})
    {
        Engine::RuntimeAssetManifestEntry scene;
        scene.assetId = Core::AssetId::New();
        scene.subAssetKey = subAssetKey;
        scene.artifactType = Core::ArtifactType::Scene;
        scene.sourcePath = "Assets/Scenes/Ambiguous.scene";
        manifest.entries.push_back(std::move(scene));
    }

    const Engine::RuntimeAssetDatabase database(std::move(manifest));
    EXPECT_EQ(database.ResolveSourcePath("Assets/Scenes/Ambiguous.scene", Core::ArtifactType::Scene), nullptr);
}

TEST(AssetLoadServiceTests, LoadsInheritedReflectedMaterialWithoutSourceAssets)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusMaterialLoad-" + Guid::New().ToString());
    const auto parentId = Core::AssetId::New();
    const auto childId = Core::AssetId::New();
    Render::MaterialAsset parent;
    parent.identity = {parentId.ToString(), "material:main", "Assets/Parent.mat"};
    parent.shader.path = "Assets/Shader.shader";
    parent.staticParameters["FEATURE"] = true;
    parent.parameters.push_back({37u, "_Value", Render::UniformType::UNIFORM_FLOAT, 0.25f});
    Render::MaterialAsset child;
    child.identity = {childId.ToString(), "material:main", "Assets/Child.mat"};
    child.parent = parent.identity;
    child.staticParameters["FEATURE"] = false;
    child.parameters.push_back({37u, "_Value", Render::UniformType::UNIFORM_FLOAT, 0.75f});

    const auto publish = [&](const Render::MaterialAsset& asset, Core::AssetId id)
    {
        Core::ArtifactPayload payload;
        std::string error;
        EXPECT_TRUE(Render::EncodeMaterialDefinitionArtifact(asset, id, Core::MakeAssetTypeId("material"),
            "material", Render::MaterialAsset::DefinitionSchemaVersion, payload, error)) << error;
        payload.relativePath = "material";
        Core::ArtifactWriteRequest request;
        request.sourceAssetId = id;
        request.importerId = "material";
        request.targetPlatform = "win64";
        request.primarySubAssetKey = "material:main";
        if (!asset.parent.Empty())
            Core::AddAssetReferenceDependency(request.dependencies, parentId, "material:main");
        request.artifacts.push_back(std::move(payload));
        Core::ArtifactWriter writer(root / "staging", root / "Library" / "Artifacts");
        const auto result = writer.WriteAndCommit(request, nullptr);
        EXPECT_TRUE(result.committed);
        return result.manifest;
    };
    const auto parentManifest = publish(parent, parentId);
    const auto childManifest = publish(child, childId);
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(parentManifest);
    builder.AddArtifactManifest(childManifest);
    const auto built = builder.Build({{childId, "material:main"}}, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    ASSERT_EQ(built.manifest.entries.size(), 2u);
    EXPECT_FALSE(std::filesystem::exists(root / "Assets"));

    Engine::RuntimeAssetDatabase runtime(built.manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(runtime, root, &lifetime);
    Engine::AssetLoadError error;
    const auto first = assets.Load<Render::Material>({childId, "material:main"}, "material-first", error);
    ASSERT_TRUE(first) << error.message;
    const auto second = assets.Load<Render::Material>({childId, "material:main"}, "material-second", error);
    ASSERT_TRUE(second) << error.message;
    EXPECT_EQ(first.Get(), second.Get());
    ASSERT_TRUE(first->GetAssetData());
    EXPECT_EQ(first->GetAssetData()->parent.guid, parentId.ToString());
    const auto& values = first->GetUniformsData();
    ASSERT_TRUE(values.contains("_Value"));
    EXPECT_FLOAT_EQ(std::any_cast<float>(values.at("_Value")), 0.75f);
    const auto keywords = first->GetShaderLabKeywordNames();
    EXPECT_EQ(std::find(keywords.begin(), keywords.end(), "FEATURE"), keywords.end());
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(AssetLoadServiceTests, MaterialTextureReferencesBindByPathGuidAndSubAsset)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusMaterialTextures-" + Guid::New().ToString());
    const auto textureId = Core::AssetId::New();
    Render::TextureArtifactData texture;
    texture.width = texture.height = 1u;
    texture.format = Render::TextureFormat::RGBA8;
    Render::TextureArtifactMip mip;
    mip.width = mip.height = 1u;
    mip.rowPitch = mip.slicePitch = 4u;
    mip.pixels = {255, 128, 64, 255};
    texture.mips.push_back(mip);

    Core::ArtifactWriter writer(root / "staging", root / "Library" / "Artifacts");
    Core::ArtifactWriteRequest textureRequest;
    textureRequest.sourceAssetId = textureId;
    textureRequest.importerId = "texture";
    textureRequest.targetPlatform = "win64";
    textureRequest.primarySubAssetKey = "texture:main";
    textureRequest.artifacts.emplace_back("texture:main", Core::ArtifactType::Texture,
        "texture", "texture", Render::SerializeTextureArtifact(texture));
    auto publishedTexture = writer.WriteAndCommit(textureRequest, nullptr);
    ASSERT_TRUE(publishedTexture.committed);
    publishedTexture.manifest.sourcePath = "Assets/Textures/White.png";

    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(publishedTexture.manifest);
    std::vector<Engine::RuntimeAssetRef> roots;
    const std::array<std::string, 3> textureReferences {
        "Assets/Textures/White.png#texture:main",
        "Textures/White.png#texture:main",
        textureId.ToString() + "#texture:main"
    };
    for (const auto& reference : textureReferences)
    {
        const auto materialId = Core::AssetId::New();
        Render::MaterialAsset definition;
        definition.identity.guid = materialId.ToString();
        definition.shader.path = "Assets/Shader.shader";
        definition.parameters.emplace_back(1u, "_BaseMap", Render::UniformType::UNIFORM_SAMPLER_2D, reference);
        Core::ArtifactPayload payload;
        std::string error;
        ASSERT_TRUE(Render::EncodeMaterialDefinitionArtifact(definition, materialId, Core::MakeAssetTypeId("material"),
            "material", Render::MaterialAsset::DefinitionSchemaVersion, payload, error)) << error;
        payload.relativePath = "material";
        Core::ArtifactWriteRequest request;
        request.sourceAssetId = materialId;
        request.importerId = "material";
        request.targetPlatform = "win64";
        request.primarySubAssetKey = "material:main";
        Core::AddAssetReferenceDependency(request.dependencies, textureId, "texture:main");
        request.artifacts.push_back(std::move(payload));
        auto published = writer.WriteAndCommit(request, nullptr);
        ASSERT_TRUE(published.committed);
        builder.AddArtifactManifest(std::move(published.manifest));
        roots.push_back({materialId, "material:main"});
    }
    const auto built = builder.Build(roots, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    Engine::RuntimeAssetDatabase runtime(built.manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(runtime, root, &lifetime);
    Engine::AssetLoadError error;
    const auto loadedTexture = assets.Load<Render::Texture2D>({textureId, "texture:main"}, "texture", error);
    ASSERT_TRUE(loadedTexture) << error.message;
    for (const auto& reference : roots)
    {
        const auto material = assets.Load<Render::Material>(reference, {}, error);
        ASSERT_TRUE(material) << error.message;
        const auto& uniforms = material->GetUniformsData();
        const auto found = uniforms.find("_BaseMap");
        ASSERT_NE(found, uniforms.end());
        const auto* textureValue = std::any_cast<Render::Texture2D*>(&found->second);
        ASSERT_NE(textureValue, nullptr);
        EXPECT_EQ(*textureValue, loadedTexture.Get());
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(AssetLoadServiceTests, AsyncTextureSharesResourceAndRejectsStaleOrCorruptRequests)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() / ("NullusAsyncTexture-" + Guid::New().ToString());
    struct Cleanup { std::filesystem::path root; ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); } } cleanup{root};
    struct Jobs
    {
        bool owned = false;
        Jobs()
        {
            if (!Base::IsJobSystemInitialized())
            {
                Base::JobSystemConfig config;
                config.workerCount = 1u;
                config.backgroundWorkerCount = 1u;
                owned = Base::TryInitializeJobSystem(config);
            }
        }
        ~Jobs() { if (owned) Base::ShutdownJobSystem(Base::JobSystemShutdownMode::DrainAcceptedWork); }
    } jobs;
    ASSERT_TRUE(Base::IsJobSystemInitialized());

    Render::DriverSettings settings;
    settings.graphicsBackend = Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Render::Driver driver(settings);
    driver.ShutdownThreadedRendering();
    auto device = std::make_shared<Tests::DeterministicTextureRhiDevice>();
    device->createdTextureState = Render::ResourceState::ShaderRead;
    Render::DriverTestAccess::SetExplicitDevice(driver, device);
    Tests::ScopedServiceOverride<Render::Driver> driverOverride(driver);
    Core::TextureManager manager;
    Tests::ScopedServiceOverride<Core::TextureManager> managerOverride(manager);
    Core::ResourceLifetimeRegistry lifetime;

    const auto id = Core::AssetId::New();
    const auto documentId = Core::AssetId::New();
    const auto styleId = Core::AssetId::New();
    const auto source = std::string(R"xml(<?visual-tree-asset version="1" document-id="11111111-1111-4111-8111-111111111111"?>
<Image node-guid="22222222-2222-4222-8222-222222222222" layout-size="32,16" style-opacity="0.625">
  <texture asset-id=")xml") + id.ToString() +
        R"xml(" sub-asset-key="texture:main" />
</Image>)xml";
    Render::TextureArtifactData texture;
    texture.width = texture.height = 1u;
    texture.format = Render::TextureFormat::RGBA8;
    Render::TextureArtifactMip mip;
    mip.width = mip.height = 1u;
    mip.rowPitch = mip.slicePitch = 4u;
    mip.pixels = {12u, 34u, 56u, 255u};
    texture.mips.push_back(mip);
    Core::ArtifactWriteRequest write;
    write.sourceAssetId = id;
    write.importerId = "texture";
    write.targetPlatform = "win64";
    write.primarySubAssetKey = "texture:main";
    write.artifacts.emplace_back("texture:main", Core::ArtifactType::Texture,
        "texture", "texture", Render::SerializeTextureArtifact(texture));
    Core::ArtifactWriter writer(root / "staging", root / "Library/Artifacts");
    const auto published = writer.WriteAndCommit(write, nullptr);
    ASSERT_TRUE(published.committed);

    const auto canonicalStyle = UI::UIStyleSheet::CanonicalizeSource(
        "Image { opacity: var(--icon-opacity, 0.8); } :root { --icon-opacity: 0.25; }");
    ASSERT_TRUE(canonicalStyle);
    EXPECT_NE(canonicalStyle->find("var(--icon-opacity, 0.8)"), std::string::npos);
    Core::ArtifactWriteRequest styleWrite;
    styleWrite.sourceAssetId = styleId;
    styleWrite.importerId = "ui-style-sheet";
    styleWrite.targetPlatform = "win64";
    styleWrite.primarySubAssetKey = "ui-style-sheet:main";
    const auto* styleDescriptor = Core::FindAssetTypeDescriptor(Core::AssetType::UIStyleSheet);
    ASSERT_NE(styleDescriptor, nullptr);
    const auto styleRoute = std::find_if(styleDescriptor->artifactRoutes.begin(), styleDescriptor->artifactRoutes.end(),
        [](const auto& route) { return route.artifactType == Core::ArtifactType::UIStyleSheet; });
    ASSERT_NE(styleRoute, styleDescriptor->artifactRoutes.end());
    styleWrite.artifacts.emplace_back(styleWrite.primarySubAssetKey, styleRoute->artifactType,
        styleRoute->loaderId, "ui-style-sheet",
        std::vector<uint8_t>(canonicalStyle->begin(), canonicalStyle->end()));
    const auto publishedStyle = writer.WriteAndCommit(styleWrite, nullptr);
    ASSERT_TRUE(publishedStyle.committed);

    Core::ArtifactWriteRequest documentWrite;
    documentWrite.sourceAssetId = documentId;
    documentWrite.importerId = "visual-tree-asset";
    documentWrite.targetPlatform = "win64";
    documentWrite.primarySubAssetKey = "ui-document:main";
    Core::AddAssetReferenceDependency(documentWrite.dependencies, id, "texture:main");
    Core::AddAssetReferenceDependency(documentWrite.dependencies, styleId, "ui-style-sheet:main");
    const auto canonicalDocument = UI::UIDocument::CanonicalizeSource(source);
    ASSERT_TRUE(canonicalDocument);
    std::vector<UI::UIDocumentDiagnostic> canonicalDiagnostics;
    const auto sourceRoundTrip = UI::UIDocument::LoadFromSource(*canonicalDocument, &canonicalDiagnostics);
    ASSERT_TRUE(sourceRoundTrip)
        << (canonicalDiagnostics.empty() ? "Canonical UI document did not round-trip."
            : canonicalDiagnostics.front().path + ": " + canonicalDiagnostics.front().message);
    const auto* sourceTree = sourceRoundTrip->GetAsset();
    ASSERT_NE(sourceTree, nullptr);
    const auto* sourceRoot = sourceTree->GetRoot();
    ASSERT_NE(sourceRoot, nullptr);
    EXPECT_EQ(sourceRoot->texture.GetAssetId(), id);
    EXPECT_EQ(sourceRoot->texture.GetSubAssetKey(), "texture:main");
    EXPECT_EQ(sourceRoot->nodeGuid.ToString(), "22222222-2222-4222-8222-222222222222");
    EXPECT_FLOAT_EQ(sourceRoot->layout.size.x, 32.0f);
    EXPECT_FLOAT_EQ(sourceRoot->style.opacity, 0.625f);
    EXPECT_EQ(UI::UIDocument::CanonicalizeSource(*canonicalDocument), canonicalDocument);
    UI::UIDocumentAsset editorAsset;
    editorAsset.name = "Main UI";
    ASSERT_TRUE(editorAsset.Read(source, &canonicalDiagnostics, -1));
    std::string transferError;
    for (const auto format : {NLS::SerializationFormat::JsonText, NLS::SerializationFormat::Cbor, NLS::SerializationFormat::Binary})
    {
        std::vector<uint8_t> encoded;
        ASSERT_TRUE(Core::AssetDefinitionSerializer::SerializeTransfer(
            editorAsset, format, encoded, transferError)) << transferError;
        UI::UIDocumentAsset restored;
        ASSERT_TRUE(Core::AssetDefinitionSerializer::DeserializeTransfer(
            restored, format, encoded.data(), encoded.size(), transferError)) << transferError;
        EXPECT_EQ(restored.name, editorAsset.name);
        const auto restoredTree = UI::VisualTreeAssetCodec::Decode(restored.Source());
        ASSERT_TRUE(restoredTree);
        ASSERT_NE(restoredTree->GetRoot(), nullptr);
        const auto& restoredRoot = *restoredTree->GetRoot();
        EXPECT_EQ(restoredRoot.texture.GetAssetId(), id);
        EXPECT_EQ(restoredRoot.texture.GetSubAssetKey(), "texture:main");
        EXPECT_EQ(restoredRoot.nodeGuid.ToString(), "22222222-2222-4222-8222-222222222222");
        EXPECT_FLOAT_EQ(restoredRoot.layout.size.x, 32.0f);
        EXPECT_FLOAT_EQ(restoredRoot.style.opacity, 0.625f);
    }
    auto cookedTree = sourceRoundTrip->GetAsset()->Clone();
    cookedTree->SetStyleSheets({styleId.ToString()});
    const auto artifactPayload = UI::VisualTreeAssetCodec::Encode(*cookedTree);
    const auto* uiDescriptor = Core::FindAssetTypeDescriptor(Core::AssetType::VisualTreeAsset);
    ASSERT_NE(uiDescriptor, nullptr);
    const auto uiRoute = std::find_if(uiDescriptor->artifactRoutes.begin(), uiDescriptor->artifactRoutes.end(),
        [](const auto& route) { return route.artifactType == Core::ArtifactType::VisualTreeAsset; });
    ASSERT_NE(uiRoute, uiDescriptor->artifactRoutes.end());
    documentWrite.artifacts.emplace_back("ui-document:main", uiRoute->artifactType,
        uiRoute->loaderId, "visual-tree-asset",
        std::vector<uint8_t>(artifactPayload.begin(), artifactPayload.end()));
    const auto publishedDocument = writer.WriteAndCommit(documentWrite, nullptr);
    ASSERT_TRUE(publishedDocument.committed);
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(published.manifest);
    builder.AddArtifactManifest(publishedStyle.manifest);
    builder.AddArtifactManifest(publishedDocument.manifest);
    const auto built = builder.Build({{documentId, "ui-document:main"}}, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    Core::NpakWriter package;
    for (const auto& entry : built.manifest.entries)
        ASSERT_TRUE(package.AddFileFromDisk(entry.artifactPath, root / entry.artifactPath));
    const auto manifestText = Engine::SerializeRuntimeAssetManifest(built.manifest);
    ASSERT_TRUE(package.AddFile("RuntimeManifest.json",
        {reinterpret_cast<const uint8_t*>(manifestText.data()), manifestText.size()}));
    std::filesystem::create_directories(root / "Player");
    std::string packageError;
    const auto packagePath = root / "Player/base.npak";
    ASSERT_TRUE(package.Write(packagePath, {}, &packageError)) << packageError;
    auto archive = Core::NpakArchive::Open(packagePath, &packageError);
    ASSERT_TRUE(archive) << packageError;
    auto mounted = std::make_shared<Core::PackageContentSource>(
        std::make_shared<Core::NpakArchive>(std::move(*archive)));
    struct PackageMount
    {
        std::filesystem::path root;
        const Core::IContentSource* source;
        ~PackageMount() { Core::ContentSourceTable::Get().Unmount(root, source); }
    } mount {root, mounted.get()};
    Core::ContentSourceTable::Get().Mount(root.generic_string(), mounted);
    std::vector<uint8_t> manifestBytes;
    ASSERT_TRUE(Core::ContentSourceTable::Get().ReadAll(root / "RuntimeManifest.json", manifestBytes, &packageError))
        << packageError;
    auto installedManifest = Engine::DeserializeRuntimeAssetManifest(
        std::string(reinterpret_cast<const char*>(manifestBytes.data()), manifestBytes.size()));
    ASSERT_TRUE(installedManifest);
    std::filesystem::remove_all(root / "Library");
    EXPECT_FALSE(std::filesystem::exists(root / "Assets"));
    EXPECT_FALSE(std::filesystem::exists(root / "Library"));
    auto database = std::make_shared<Engine::RuntimeAssetDatabase>(std::move(*installedManifest));
    Engine::AssetLoadService assets(database, root, &lifetime);
    Tests::ScopedServiceOverride<Engine::RuntimeAssetDatabase> databaseOverride(*database);
    Tests::ScopedServiceOverride<Engine::AssetLoadService> assetOverride(assets);
    Engine::AssetLoadError error;
    auto document = assets.Load<UI::UIDocument>({documentId, "ui-document:main"}, "document", error);
    ASSERT_TRUE(document) << error.message;
    Engine::UICanvasComponent canvas;
    canvas.SetDocumentReference(UI::UIDocumentReference(documentId, "Assets/UI/Main.nxml"));
    ASSERT_NE(canvas.GetInstance(), nullptr);
    ASSERT_NE(canvas.GetInstance()->GetRoot(), nullptr);
    EXPECT_FLOAT_EQ(canvas.GetInstance()->GetRoot()->GetStyle().opacity, 0.25f);
    const bool telemetryWasEnabled = Core::IsArtifactLoadTelemetryEnabled();
    struct TelemetryRestore { bool enabled; ~TelemetryRestore() { Core::SetArtifactLoadTelemetryEnabled(enabled); } } telemetry{telemetryWasEnabled};
    Core::SetArtifactLoadTelemetryEnabled(true);
    Core::ClearArtifactLoadTelemetry();
    const auto initialCreates = device->textureCreateCalls;
    auto resolver = Engine::CreateRuntimeUIDocumentResourceResolver();
    struct RestoreResolver
    {
        std::shared_ptr<UI::IUIDocumentResourceResolver> previous;
        ~RestoreResolver() { UI::SetUIDocumentResourceResolver(std::move(previous)); }
    } restoreResolver {UI::GetUIDocumentResourceResolver()};
    UI::SetUIDocumentResourceResolver(resolver);
    const UI::UITextureReference uiReference(id, "texture:main", "Assets/Textures/White.png");
    auto instance = document->Instantiate();
    ASSERT_TRUE(instance && instance->GetRoot());
    auto* image = dynamic_cast<UI::Image*>(instance->GetRoot());
    ASSERT_NE(image, nullptr);
#if defined(NLS_ENABLE_TEST_HOOKS)
    // The first RefreshResources must observe a texture that is still loading. A worker that finishes
    // before that poll makes the texture ready immediately, which is what the assertion below rejects,
    // so hold the worker at the preparation hook instead of relying on its timing.
    struct PreparationGate
    {
        std::promise<void> proceed;
        std::shared_future<void> wait = proceed.get_future().share();
        std::atomic_bool released {false};
        void Release() { if (!released.exchange(true)) proceed.set_value(); }
        ~PreparationGate() { Release(); }
    };
    auto preparationGate = std::make_shared<PreparationGate>();
    Engine::AssetLoadService::SetBeforeTexturePreparationForTesting([preparationGate]
    {
        preparationGate->wait.wait();
    });
    struct ResetPreparationHook
    {
        std::shared_ptr<PreparationGate> gate;
        ~ResetPreparationHook() { gate->Release(); Engine::AssetLoadService::SetBeforeTexturePreparationForTesting({}); }
    } resetPreparationHook {preparationGate};
#endif
    instance->RefreshResources();
    EXPECT_EQ(image->GetOptions().textureId, 0u);
#if defined(NLS_ENABLE_TEST_HOOKS)
    // The worker is held at the hook until here; let it finish so the loop below can observe Ready.
    preparationGate->Release();
#endif
    EXPECT_FALSE(resolver->ResolveTexture(UI::UITextureReference({}, {}, "Assets/Textures/Unregistered.png")));
    auto cancelled = assets.LoadAsync<NLS::Render::Texture2D>({id, "texture:main"}, error, "ui-cancelled");
    auto request = assets.LoadAsync<NLS::Render::Texture2D>({id, "texture:main"}, error, "ui");
    ASSERT_TRUE(cancelled);
    ASSERT_TRUE(request);
    assets.CancelAsync(cancelled);
    Core::ResourceHandle<Render::Texture2D> uiTexture;
    auto status = Engine::AssetAsyncStatus::Pending;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (status == Engine::AssetAsyncStatus::Pending && std::chrono::steady_clock::now() < deadline)
    {
        assets.PumpAsyncLoads(4u);
        status = assets.PollAsync(request, uiTexture, error);
        if (status == Engine::AssetAsyncStatus::Pending)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_EQ(status, Engine::AssetAsyncStatus::Ready) << error.message;
    ASSERT_TRUE(uiTexture);
    ASSERT_NE(uiTexture->GetTextureHandle(), nullptr);
    EXPECT_EQ(device->textureCreateCalls - initialCreates, 1u);
    std::optional<UI::UIResolvedTexture> uiResolved;
    const auto uiDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!uiResolved && std::chrono::steady_clock::now() < uiDeadline)
    {
        instance->RefreshResources();
        uiResolved = resolver->ResolveTexture(uiReference);
        if (!uiResolved)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(uiResolved);
    EXPECT_TRUE(uiResolved->IsValid());
    EXPECT_EQ(uiResolved->width, 1u);
    EXPECT_EQ(uiResolved->height, 1u);
    EXPECT_EQ(image->GetOptions().textureId, uiResolved->id);
    EXPECT_EQ(image->GetOptions().textureGeneration, uiResolved->generation);
    auto sceneTexture = assets.Load<Render::Texture2D>({id, "texture:main"}, "scene", error);
    ASSERT_TRUE(sceneTexture) << error.message;
    EXPECT_EQ(sceneTexture.Get(), uiTexture.Get());
    const auto records = Core::SnapshotArtifactLoadTelemetry();
    EXPECT_EQ(std::count_if(records.begin(), records.end(), [](const auto& record)
        { return record.stage == Core::ArtifactLoadTelemetryStage::CpuDeserialize; }), 1);

    auto stale = assets.LoadAsync<NLS::Render::Texture2D>({id, "texture:main"}, error, "stale");
    ASSERT_TRUE(stale);
    assets.SetManifestSnapshot(std::make_shared<Engine::RuntimeAssetDatabase>(built.manifest));
    Core::ResourceHandle<Render::Texture2D> unused;
    EXPECT_EQ(assets.PollAsync(stale, unused, error), Engine::AssetAsyncStatus::Failed);
    EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::SnapshotChanged);

    instance->RefreshResources();
    const auto refreshedUi = resolver->ResolveTexture(uiReference);
    ASSERT_TRUE(refreshedUi);
    EXPECT_TRUE(refreshedUi->IsValid());
    EXPECT_EQ(image->GetOptions().textureId, refreshedUi->id);
    EXPECT_EQ(device->textureCreateCalls - initialCreates, 1u);

    resolver->Invalidate(uiReference);
    auto pin = uiTexture.Pin();
    ASSERT_TRUE(pin);
    std::weak_ptr<Render::Texture2D> wrapper = pin.Share();
    std::weak_ptr<Render::RHITexture> gpu = pin->GetTextureHandle();
    uiTexture.Reset();
    sceneTexture.Reset();
    manager.UnloadResources();
    EXPECT_FALSE(wrapper.expired());
    pin.Reset();
    assets.PumpAsyncLoads(4u);
    EXPECT_TRUE(wrapper.expired());
    // The UI registry retains the RHI view until its frame retirement point.
    EXPECT_FALSE(gpu.expired());

    // A temporary lack of an upload service must not permanently poison the
    // UI reference: the same document can retry when the manager returns.
    {
        struct RestoreManager
        {
            Core::TextureManager& manager;
            ~RestoreManager() { Core::ServiceLocator::Provide<Core::TextureManager>(manager); }
        } restore {manager};
        Core::ServiceLocator::Remove<Core::TextureManager>();
        EXPECT_FALSE(resolver->ResolveTexture(uiReference));
        auto witness = assets.LoadAsync<NLS::Render::Texture2D>({id, "texture:main"}, error, "unavailable");
        ASSERT_TRUE(witness);
        auto unavailableStatus = Engine::AssetAsyncStatus::Pending;
        const auto unavailableDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (unavailableStatus == Engine::AssetAsyncStatus::Pending &&
            std::chrono::steady_clock::now() < unavailableDeadline)
        {
            unavailableStatus = assets.PollAsync(witness, unused, error);
            if (unavailableStatus == Engine::AssetAsyncStatus::Pending)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_EQ(unavailableStatus, Engine::AssetAsyncStatus::Failed);
        EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::AsyncUnavailable);
        EXPECT_FALSE(resolver->ResolveTexture(uiReference));
        Core::ServiceLocator::Provide<Core::TextureManager>(manager);
        std::optional<UI::UIResolvedTexture> retried;
        const auto retryDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!retried && std::chrono::steady_clock::now() < retryDeadline)
        {
            resolver->Pump();
            retried = resolver->ResolveTexture(uiReference);
            if (!retried)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(retried);
        EXPECT_TRUE(retried->IsValid());
        resolver->Invalidate(uiReference);
        manager.UnloadResources();
        assets.PumpAsyncLoads(4u);
    }

    // A synchronous scene request can arrive while UI preparation is running.
    // It uses the same validated decode and publishes the single shared texture.
    const auto concurrentId = Core::AssetId::New();
    write.sourceAssetId = concurrentId;
    const auto concurrentPublished = writer.WriteAndCommit(write, nullptr);
    ASSERT_TRUE(concurrentPublished.committed);
    Engine::RuntimeManifestBuilder concurrentBuilder;
    concurrentBuilder.AddArtifactManifest(concurrentPublished.manifest);
    const auto concurrentBuilt = concurrentBuilder.Build({{concurrentId, "texture:main"}}, "win64");
    ASSERT_FALSE(concurrentBuilt.diagnostics.HasErrors());
    const auto* concurrentArtifact = concurrentPublished.manifest.FindPrimaryArtifact();
    ASSERT_NE(concurrentArtifact, nullptr);
    ASSERT_TRUE(concurrentArtifact->contentHash.starts_with("sha256:"));
    const auto concurrentPath = root / "Library/Artifacts" /
        Core::BuildArtifactStorageRelativePath(concurrentArtifact->contentHash.substr(7));
    const auto alias = (concurrentPath.parent_path() / "." / concurrentPath.filename()).generic_string();
    auto* existingTexture = Render::TextureLoader::CreateFromArtifact(texture,
        Render::ETextureFilteringMode::LINEAR, Render::ETextureFilteringMode::LINEAR, true);
    ASSERT_NE(existingTexture, nullptr);
    existingTexture->path = alias;
    manager.RegisterResource(alias, existingTexture);
    assets.SetManifestSnapshot(std::make_shared<Engine::RuntimeAssetDatabase>(concurrentBuilt.manifest));
    auto concurrentRequest = assets.LoadAsync<NLS::Render::Texture2D>({concurrentId, "texture:main"}, error, "ui-concurrent");
    ASSERT_TRUE(concurrentRequest);
    auto concurrentScene = assets.Load<Render::Texture2D>({concurrentId, "texture:main"}, "scene-concurrent", error);
    ASSERT_TRUE(concurrentScene) << error.message;
    EXPECT_EQ(concurrentScene.Get(), existingTexture);
    Core::ResourceHandle<Render::Texture2D> concurrentUi;
    EXPECT_EQ(assets.PollAsync(concurrentRequest, concurrentUi, error), Engine::AssetAsyncStatus::Ready) << error.message;
    ASSERT_TRUE(concurrentUi);
    EXPECT_EQ(concurrentUi.Get(), concurrentScene.Get());
    EXPECT_EQ(device->textureCreateCalls - initialCreates, 3u);
    const auto concurrentRecords = Core::SnapshotArtifactLoadTelemetry();
    EXPECT_EQ(std::count_if(concurrentRecords.begin(), concurrentRecords.end(), [](const auto& record)
        { return record.stage == Core::ArtifactLoadTelemetryStage::CpuDeserialize; }), 4);
    concurrentUi.Reset();
    concurrentScene.Reset();
    manager.UnloadResources();
    assets.PumpAsyncLoads(4u);

    // A background worker must not wait for another job queued behind it.
    const auto workerId = Core::AssetId::New();
    write.sourceAssetId = workerId;
    const auto workerPublished = writer.WriteAndCommit(write, nullptr);
    ASSERT_TRUE(workerPublished.committed);
    Engine::RuntimeManifestBuilder workerBuilder;
    workerBuilder.AddArtifactManifest(workerPublished.manifest);
    const auto workerBuilt = workerBuilder.Build({{workerId, "texture:main"}}, "win64");
    ASSERT_FALSE(workerBuilt.diagnostics.HasErrors());
    assets.SetManifestSnapshot(std::make_shared<Engine::RuntimeAssetDatabase>(workerBuilt.manifest));
    struct Gate
    {
        std::promise<void> promise;
        bool released = false;
        void Release() { if (!released) { released = true; promise.set_value(); } }
        ~Gate() { Release(); }
    } gate;
    struct Worker
    {
        Engine::AssetLoadService* assets = nullptr;
        Core::AssetId id;
        std::shared_future<void> gate;
        std::promise<void> started;
        std::promise<Core::ResourceHandle<Render::Texture2D>> result;
    };
    auto worker = std::make_unique<Worker>();
    worker->assets = &assets;
    worker->id = workerId;
    worker->gate = gate.promise.get_future().share();
    auto started = worker->started.get_future();
    auto workerResult = worker->result.get_future();
    Base::BackgroundJobDesc workerDesc;
    workerDesc.userData = worker.get();
    workerDesc.function = [](void* data)
    {
        std::unique_ptr<Worker> work(static_cast<Worker*>(data));
        work->started.set_value();
        work->gate.wait();
        Engine::AssetLoadError failure;
        work->result.set_value(work->assets->Load<Render::Texture2D>({work->id, "texture:main"}, "worker", failure));
    };
    workerDesc.cancelUserData = worker.get();
    workerDesc.cancelFunction = [](void* data) { delete static_cast<Worker*>(data); };
    workerDesc.debugName = "AsyncTextureSingleWorkerTest";
    ASSERT_NE(Base::ScheduleBackgroundJob(workerDesc).id, 0u);
    (void)worker.release();
    ASSERT_EQ(started.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    auto workerRequest = assets.LoadAsync<NLS::Render::Texture2D>({workerId, "texture:main"}, error, "ui-worker");
    ASSERT_TRUE(workerRequest);
    gate.Release();
    ASSERT_EQ(workerResult.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    auto workerScene = workerResult.get();
    ASSERT_TRUE(workerScene);
    Core::ResourceHandle<Render::Texture2D> workerUi;
    EXPECT_EQ(assets.PollAsync(workerRequest, workerUi, error), Engine::AssetAsyncStatus::Ready) << error.message;
    ASSERT_TRUE(workerUi);
    EXPECT_EQ(workerUi.Get(), workerScene.Get());
    EXPECT_EQ(device->textureCreateCalls - initialCreates, 4u);
    const auto workerRecords = Core::SnapshotArtifactLoadTelemetry();
    EXPECT_EQ(std::count_if(workerRecords.begin(), workerRecords.end(), [](const auto& record)
        { return record.stage == Core::ArtifactLoadTelemetryStage::CpuDeserialize; }), 5);
    workerUi.Reset();
    workerScene.Reset();
    manager.UnloadResources();
    assets.PumpAsyncLoads(4u);

    auto corruptManifest = built.manifest;
    const auto corruptEntry = std::find_if(corruptManifest.entries.begin(), corruptManifest.entries.end(),
        [&](const auto& entry) { return entry.assetId == id; });
    ASSERT_NE(corruptEntry, corruptManifest.entries.end());
    corruptEntry->contentHash = "sha256:" + std::string(64u, '0');
    assets.SetManifestSnapshot(std::make_shared<Engine::RuntimeAssetDatabase>(std::move(corruptManifest)));
    auto corrupt = assets.LoadAsync<NLS::Render::Texture2D>({id, "texture:main"}, error, "corrupt");
    ASSERT_TRUE(corrupt);
    status = Engine::AssetAsyncStatus::Pending;
    const auto corruptDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (status == Engine::AssetAsyncStatus::Pending && std::chrono::steady_clock::now() < corruptDeadline)
    {
        assets.PumpAsyncLoads(4u);
        status = assets.PollAsync(corrupt, unused, error);
        if (status == Engine::AssetAsyncStatus::Pending)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(status, Engine::AssetAsyncStatus::Failed);
    EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::CorruptArtifact);
    EXPECT_EQ(device->textureCreateCalls - initialCreates, 4u);
    assets.PumpAsyncLoads(4u);

    assets.SetManifestSnapshot(std::make_shared<Engine::RuntimeAssetDatabase>(built.manifest));
    auto lastInterest = assets.LoadAsync<NLS::Render::Texture2D>({id, "texture:main"}, error, "cancel-last");
    ASSERT_TRUE(lastInterest);
    assets.CancelAsync(lastInterest);
    canvas.SetDocumentReference({});
    instance.reset();
    document.Reset();
    resolver->Invalidate(uiReference);
    std::string closeError;
    bool closed = false;
    const auto closeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!closed && std::chrono::steady_clock::now() < closeDeadline)
    {
        assets.PumpAsyncLoads(4u);
        closed = assets.TryCloseForReload(closeError);
        if (!closed)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_TRUE(closed) << closeError;
    EXPECT_EQ(device->textureCreateCalls - initialCreates, 4u);
}

TEST(AssetLoadServiceTests, TexturePreparationDoesNotDecodeTwiceWhenWaitingIsDisallowed)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() / ("NullusTextureNoWait-" + Guid::New().ToString());
    struct Cleanup { std::filesystem::path root; ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); } } cleanup{root};
    struct Jobs
    {
        bool owned = false;
        Jobs()
        {
            if (!Base::IsJobSystemInitialized())
            {
                Base::JobSystemConfig config;
                config.workerCount = 1u;
                config.backgroundWorkerCount = 1u;
                owned = Base::TryInitializeJobSystem(config);
            }
        }
        ~Jobs() { if (owned) Base::ShutdownJobSystem(Base::JobSystemShutdownMode::DrainAcceptedWork); }
    } jobs;
    ASSERT_TRUE(Base::IsJobSystemInitialized());

    Render::TextureArtifactData texture;
    texture.width = texture.height = 1u;
    texture.format = Render::TextureFormat::RGBA8;
    Render::TextureArtifactMip mip;
    mip.width = mip.height = 1u;
    mip.rowPitch = mip.slicePitch = 4u;
    mip.pixels = {1u, 2u, 3u, 255u};
    texture.mips.push_back(mip);
    const auto id = Core::AssetId::New();
    Core::ArtifactWriteRequest write;
    write.sourceAssetId = id;
    write.importerId = "texture";
    write.targetPlatform = "win64";
    write.primarySubAssetKey = "texture:main";
    write.artifacts.emplace_back("texture:main", Core::ArtifactType::Texture,
        "texture", "texture", Render::SerializeTextureArtifact(texture));
    Core::ArtifactWriter writer(root / "staging", root / "Library/Artifacts");
    const auto published = writer.WriteAndCommit(write, nullptr);
    ASSERT_TRUE(published.committed);
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(published.manifest);
    const auto built = builder.Build({{id, "texture:main"}}, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(std::make_shared<Engine::RuntimeAssetDatabase>(built.manifest), root, &lifetime);

    struct Gate
    {
        std::promise<void> entered;
        std::promise<void> proceed;
        std::shared_future<void> wait = proceed.get_future().share();
        std::atomic_bool released {false};
        void Release() { if (!released.exchange(true)) proceed.set_value(); }
        ~Gate() { Release(); }
    };
    auto gate = std::make_shared<Gate>();
    auto entered = gate->entered.get_future();
    Engine::AssetLoadService::SetBeforeTexturePreparationForTesting([gate]
    {
        gate->entered.set_value();
        gate->wait.wait();
    });
    struct ResetHook
    {
        std::shared_ptr<Gate> gate;
        ~ResetHook() { gate->Release(); Engine::AssetLoadService::SetBeforeTexturePreparationForTesting({}); }
    } reset {gate};

    const bool telemetryWasEnabled = Core::IsArtifactLoadTelemetryEnabled();
    struct TelemetryRestore { bool enabled; ~TelemetryRestore() { Core::SetArtifactLoadTelemetryEnabled(enabled); } } telemetry{telemetryWasEnabled};
    Core::SetArtifactLoadTelemetryEnabled(true);
    Core::ClearArtifactLoadTelemetry();
    Engine::AssetLoadError error;
    auto request = assets.LoadAsync<NLS::Render::Texture2D>({id, "texture:main"}, error);
    ASSERT_TRUE(request) << error.message;
    ASSERT_EQ(entered.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    {
        Base::DisallowJobSyncWaitScope noWait;
        auto synchronous = assets.Load<Render::Texture2D>({id, "texture:main"}, "no-wait", error);
        EXPECT_FALSE(synchronous);
        EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::AsyncUnavailable);
    }
    const auto beforeRelease = Core::SnapshotArtifactLoadTelemetry();
    EXPECT_EQ(std::count_if(beforeRelease.begin(), beforeRelease.end(), [](const auto& record)
        { return record.stage == Core::ArtifactLoadTelemetryStage::CpuDeserialize; }), 0);
    gate->Release();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    size_t decodeCount = 0u;
    while (decodeCount == 0u && std::chrono::steady_clock::now() < deadline)
    {
        const auto records = Core::SnapshotArtifactLoadTelemetry();
        decodeCount = static_cast<size_t>(std::count_if(records.begin(), records.end(), [](const auto& record)
            { return record.stage == Core::ArtifactLoadTelemetryStage::CpuDeserialize; }));
        if (decodeCount == 0u)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(decodeCount, 1u);
    assets.CancelAsync(request);
}

TEST(AssetLoadServiceTests, TextureUploadWaitingForTheRenderThreadKeepsOneActiveRequest)
{
    using namespace NLS;
    Render::DriverSettings settings;
    settings.graphicsBackend = Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Render::Driver driver(settings);
    Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<Tests::DeterministicTextureRhiDevice>();
    device->EnableThreadedUploadFixture();
    Render::DriverTestAccess::SetExplicitDevice(driver, device);
    Tests::ScopedServiceOverride<Render::Driver> driverOverride(driver);
    ASSERT_TRUE(Render::DriverRendererAccess::IsThreadedRenderingEnabled(driver));

    Core::TextureManager manager;
    const auto path = (std::filesystem::temp_directory_path() / ("NullusTexturePendingUpload-" + Guid::New().ToString())).generic_string();
    Render::TextureArtifactData texture;
    texture.width = texture.height = 1u;
    texture.format = Render::TextureFormat::RGBA8;
    Render::TextureArtifactMip mip;
    mip.width = mip.height = 1u;
    mip.rowPitch = mip.slicePitch = 4u;
    mip.pixels = {1u, 2u, 3u, 255u};
    texture.mips.push_back(mip);

    const auto before = Render::DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver);
    const auto requests = Core::TextureManager::GetAsyncArtifactRequestDiagnostics();
    ASSERT_TRUE(manager.SubmitPreparedArtifact(path, texture, true));
    manager.PumpAsyncLoads(1u);
    for (int frame = 0; frame < 5; ++frame)
    {
        manager.PumpAsyncLoads(1u);
        const auto current = Core::TextureManager::GetAsyncArtifactRequestDiagnostics();
        EXPECT_TRUE(manager.IsAsyncArtifactLoadPending(path));
        EXPECT_EQ(current.activeRequests, requests.activeRequests + 1u);
        EXPECT_EQ(current.queuedRequests, requests.queuedRequests);
        EXPECT_EQ(Render::DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).requestedCount, before.requestedCount + 1u);
    }
    manager.CancelAsyncArtifact(path, true);
    EXPECT_FALSE(manager.IsAsyncArtifactLoadPending(path));
    EXPECT_EQ(Render::DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).pendingRequestCount, before.pendingRequestCount);
}

TEST(AssetLoadServiceTests, CancelTextureDuringUploadHandoffRemovesTheRequest)
{
    using namespace NLS;
    Render::DriverSettings settings;
    settings.graphicsBackend = Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Render::Driver driver(settings);
    Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<Tests::DeterministicTextureRhiDevice>();
    device->EnableThreadedUploadFixture();
    Render::DriverTestAccess::SetExplicitDevice(driver, device);
    Tests::ScopedServiceOverride<Render::Driver> driverOverride(driver);
    ASSERT_TRUE(Render::DriverRendererAccess::IsThreadedRenderingEnabled(driver));

    Core::TextureManager manager;
    const auto path = (std::filesystem::temp_directory_path() /
        ("NullusTextureUploadCancel-" + Guid::New().ToString())).generic_string();
    Render::TextureArtifactData texture;
    texture.width = texture.height = 1u;
    texture.format = Render::TextureFormat::RGBA8;
    Render::TextureArtifactMip mip;
    mip.width = mip.height = 1u;
    mip.rowPitch = mip.slicePitch = 4u;
    mip.pixels = {1u, 2u, 3u, 255u};
    texture.mips.push_back(mip);

    bool cancelledDuringHandoff = false;
    Core::TextureManager::SetAfterTextureUploadRequestedForTesting([&]
    {
        cancelledDuringHandoff = true;
        manager.CancelAsyncArtifact(path, true);
    });
    struct ResetHook
    {
        ~ResetHook() { Core::TextureManager::SetAfterTextureUploadRequestedForTesting({}); }
    } reset;
    const auto before = Render::DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver);
    ASSERT_TRUE(manager.SubmitPreparedArtifact(path, texture, true));
    manager.PumpAsyncLoads(1u);
    const auto after = Render::DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver);
    EXPECT_TRUE(cancelledDuringHandoff);
    EXPECT_EQ(after.requestedCount, before.requestedCount + 1u);
    EXPECT_EQ(after.pendingRequestCount, before.pendingRequestCount);
    EXPECT_FALSE(manager.IsAsyncArtifactLoadPending(path));
    EXPECT_FALSE(manager.IsAsyncArtifactLoadFailed(path));
    EXPECT_EQ(manager.GetArtifactResource(path, false), nullptr);
}

TEST(AssetLoadServiceTests, TextureAliasPinsSurviveConcurrentReplacement)
{
    using namespace NLS;
    Core::TextureManager manager;
    const auto path = std::filesystem::temp_directory_path() /
        ("NullusTextureAlias-" + Guid::New().ToString()) / "texture";
    const auto canonical = path.generic_string();
    const auto alias = (path.parent_path() / "." / path.filename()).generic_string();
    const auto publish = [&]
    {
        auto texture = Render::Texture2D::WrapExternal({}, 1u, 1u);
        texture->path = alias;
        manager.RegisterResource(alias, texture.release());
    };
    publish();
    std::atomic_bool stop {false};
    std::atomic_bool invalid {false};
    std::atomic_size_t pins {0u};
    std::thread reader([&]
    {
        while (!stop.load(std::memory_order_acquire))
        {
            if (auto pin = manager.PinArtifactResource(canonical))
            {
                if (pin->path != alias)
                    invalid.store(true, std::memory_order_release);
                pins.fetch_add(1u, std::memory_order_relaxed);
            }
        }
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (pins.load(std::memory_order_acquire) == 0u && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
    for (size_t i = 0u; i < 1000u; ++i)
    {
        manager.UnloadResource(alias);
        publish();
        std::this_thread::yield();
    }
    stop.store(true, std::memory_order_release);
    reader.join();
    manager.UnloadResources();
    EXPECT_GT(pins.load(), 0u);
    EXPECT_FALSE(invalid.load());
}

TEST(AssetLoadServiceTests, PackagedGpuBindingsDelegateOnlyBuiltInHlslToTheShaderManager)
{
    NLS::Core::MeshManager meshes;
    NLS::Core::MaterialManager materials;
    NLS::Core::TextureManager textures;
    NLS::Core::ShaderManager shaders;
    NLS::Engine::BindPublishedGpuAssets({}, meshes, materials, textures, shaders, NLS::Engine::PublishedArtifactMissPolicy::RequirePublishedArtifact);

    EXPECT_FALSE(shaders.LoadPublishedArtifact(":Shaders/SwapchainOutput.hlsl").has_value());
    for (const auto* path : {"Assets/Project.hlsl", ":Shaders/../Project.hlsl", ":Shaders/ShaderLab/StandardPBR.shader", ":Materials/Project.hlsl"})
    {
        const auto result = shaders.LoadPublishedArtifact(path);
        ASSERT_TRUE(result.has_value()) << path;
        EXPECT_EQ(*result, nullptr) << path;
    }
    const auto texture = textures.LoadPublishedArtifact(":Shaders/SwapchainOutput.hlsl");
    ASSERT_TRUE(texture.has_value());
    EXPECT_EQ(*texture, nullptr);
}

TEST(AssetLoadServiceTests, PlayerLoadsTypedUiAndTexturesFromNpakWithoutDevelopmentServices)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() / ("NullusTypedPlayer-" + Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup()
        {
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        }
    } cleanup{root};
    Render::DriverSettings settings;
    settings.graphicsBackend = Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Render::Driver driver(settings);
    driver.ShutdownThreadedRendering();
    auto device = std::make_shared<Tests::DeterministicTextureRhiDevice>();
    device->createdTextureState = Render::ResourceState::ShaderRead;
    Render::DriverTestAccess::SetExplicitDevice(driver, device);
    Tests::ScopedServiceOverride<Render::Driver> driverOverride(driver);
    Core::TextureManager textures;
    Tests::ScopedServiceOverride<Core::TextureManager> texturesOverride(textures);
    Core::ResourceLifetimeRegistry lifetime;
    Tests::ScopedServiceOverride<Core::ResourceLifetimeRegistry> lifetimeOverride(lifetime);
    ASSERT_FALSE(Core::ServiceLocator::Contains<Engine::AssetLoadService>());

    Build::DependencyCollectionResult build;
    build.manifest.targetPlatform = "win64";
    Core::ArtifactWriter writer(root / "staging", root / "Library/Artifacts");
    const auto add = [&](Core::ArtifactType type, const std::string& path, const std::string& key, const std::vector<uint8_t>& data)
    {
        Core::ArtifactWriteRequest request;
        request.sourceAssetId = Core::AssetId::New();
        request.importerId = Core::ArtifactSchemaName(type);
        request.targetPlatform = "win64";
        request.primarySubAssetKey = key;
        request.artifacts.emplace_back(key, type, request.importerId, request.importerId, data);
        auto result = writer.WriteAndCommit(request, nullptr);
        if (!result.committed)
            throw std::runtime_error("Cannot publish player fixture.");
        const auto* artifact = result.manifest.FindPrimaryArtifact();
        Engine::RuntimeAssetManifestEntry entry;
        entry.assetId = request.sourceAssetId;
        entry.subAssetKey = key;
        entry.sourcePath = path;
        entry.primary = true;
        entry.artifactType = type;
        entry.artifactPath = artifact->artifactPath;
        entry.contentHash = artifact->contentHash;
        build.manifest.entries.push_back(entry);
        build.artifacts.push_back({key, path, entry.artifactPath, root / entry.artifactPath, data.size(), "test", "base"});
        return entry;
    };
    Render::TextureArtifactData texture;
    texture.width = texture.height = 1;
    texture.format = Render::TextureFormat::RGBA8;
    Render::TextureArtifactMip mip;
    mip.width = mip.height = 1;
    mip.rowPitch = mip.slicePitch = 4;
    mip.pixels = {11, 22, 33, 255};
    texture.mips.push_back(mip);
    const auto image = add(Core::ArtifactType::Texture, "Assets/Image.png", "texture:main", Render::SerializeTextureArtifact(texture));
    const std::string style = "Image { opacity: 0.25; }";
    const auto sheet = add(Core::ArtifactType::UIStyleSheet, "Assets/Panel.nss", "ui-style-sheet:main", {style.begin(), style.end()});
    auto source = UI::UIDocument::LoadFromSource("<Image name=\"Icon\" />");
    ASSERT_TRUE(source && source->GetAsset());
    auto tree = source->GetAsset()->Clone();
    tree->GetRoot()->texture = UI::UITextureReference(image.assetId, image.subAssetKey, {});
    tree->SetStyleSheets({sheet.assetId.ToString()});
    const auto encoded = UI::VisualTreeAssetCodec::Encode(*tree);
    const auto document = add(Core::ArtifactType::VisualTreeAsset, "Assets/Panel.nxml", "visual-tree-asset:main", {encoded.begin(), encoded.end()});
    build.manifest.roots = {document.Reference()};
    std::string error;
    ASSERT_TRUE(Build::BuildDependencyCollector::SerializeForPlayer(build, root / "Library/Packaged", error)) << error;
    ASSERT_EQ(build.manifest.entries.size(), 3u);
    Core::NpakWriter npak;
    for (const auto& file : build.artifacts)
        ASSERT_TRUE(npak.AddFileFromDisk(file.artifactPath, file.hostPath, &error)) << error;
    ASSERT_TRUE(npak.Write(root / "base.npak", {}, &error)) << error;
    auto archive = Core::NpakArchive::Open(root / "base.npak", &error);
    ASSERT_TRUE(archive) << error;
    auto mounted = std::make_shared<Core::PackageContentSource>(std::make_shared<Core::NpakArchive>(std::move(*archive)));
    struct Unmount
    {
        std::filesystem::path root;
        const Core::IContentSource* source;
        ~Unmount() { Core::ContentSourceTable::Get().Unmount(root, source); }
    } unmount{root, mounted.get()};
    Core::ContentSourceTable::Get().Mount(root.generic_string(), mounted);
    std::filesystem::remove_all(root / "Library");
    const auto manifest = Engine::DeserializeRuntimeAssetManifest(Engine::SerializeRuntimeAssetManifest(build.manifest), &error);
    ASSERT_TRUE(manifest) << error;
    Engine::RuntimeAssetDatabase database(*manifest);
    Tests::ScopedServiceOverride<Engine::RuntimeAssetDatabase> databaseOverride(database);
    const auto* files = database.PlayerFiles();
    ASSERT_TRUE(files);
    Engine::AssetLoadError failure;
    const auto page = files->Load<UI::UIDocument>(manifest->roots.front(), "page", failure);
    ASSERT_TRUE(page) << failure.message;
    const auto* rootNode = page->GetAsset()->GetRoot();
    ASSERT_TRUE(rootNode);
    EXPECT_FALSE(rootNode->texture.GetAssetId().IsValid());
    const auto* pixel = database.ResolveSourcePath(rootNode->texture.GetResourcePath(), Core::ArtifactType::Texture);
    ASSERT_TRUE(pixel);
    EXPECT_EQ(pixel->sourcePath, image.sourcePath);
    EXPECT_FALSE(files->Load<UI::UIStyleSheet>(pixel->Reference(), {}, failure));
    EXPECT_EQ(failure.code, Engine::AssetLoadErrorCode::TypeMismatch);
    auto first = files->Load<Render::Texture2D>(pixel->Reference(), "first", failure);
    ASSERT_TRUE(first) << failure.message;
    auto second = files->Load<Render::Texture2D>(pixel->Reference(), "second", failure);
    ASSERT_TRUE(second);
    EXPECT_EQ(first.Get(), second.Get());
    EXPECT_EQ(first->width, 1u);
    const auto stored = files->Read(pixel->Reference(), Core::ArtifactType::Texture, error);
    ASSERT_TRUE(stored) << error;
    const auto decoded = Render::DecodeTextureArtifact(*stored);
    ASSERT_TRUE(decoded);
    ASSERT_EQ(decoded->mips.size(), 1u);
    EXPECT_EQ(decoded->mips.front().pixels, mip.pixels);
    Engine::UICanvasComponent canvas;
    canvas.SetDocumentReference(UI::UIDocumentReference({}, document.sourcePath));
    ASSERT_TRUE(canvas.GetInstance() && canvas.GetInstance()->GetRoot());
    EXPECT_FLOAT_EQ(canvas.GetInstance()->GetRoot()->GetStyle().opacity, 0.25f);
    auto resolver = Engine::CreateRuntimeUIDocumentResourceResolver();
    const auto resolved = resolver->ResolveTexture(rootNode->texture);
    ASSERT_TRUE(resolved);
    EXPECT_EQ(resolved->width, 1u);
    EXPECT_EQ(resolved->height, 1u);
}

TEST(AssetLoadServiceTests, UiStyleBackgroundPathResolvesThroughRuntimeManifest)
{
    using namespace NLS;
    struct Jobs
    {
        bool owned = false;
        Jobs()
        {
            if (!Base::IsJobSystemInitialized())
            {
                Base::JobSystemConfig config;
                config.workerCount = 1u;
                config.backgroundWorkerCount = 1u;
                owned = Base::TryInitializeJobSystem(config);
            }
        }
        ~Jobs() { if (owned) Base::ShutdownJobSystem(Base::JobSystemShutdownMode::DrainAcceptedWork); }
    } jobs;

    const auto root = std::filesystem::temp_directory_path() /
        ("NullusUiStyleTexture-" + Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};

    const auto textureId = Core::AssetId::New();
    Render::TextureArtifactData texture;
    texture.width = texture.height = 1u;
    texture.format = Render::TextureFormat::RGBA8;
    Render::TextureArtifactMip mip;
    mip.width = mip.height = 1u;
    mip.rowPitch = mip.slicePitch = 4u;
    mip.pixels = { 255, 128, 64, 255 };
    texture.mips.push_back(mip);
    Core::ArtifactWriter writer(root / "staging", root / "Library" / "Artifacts");
    Core::ArtifactWriteRequest request;
    request.sourceAssetId = textureId;
    request.importerId = "texture";
    request.targetPlatform = "win64";
    request.primarySubAssetKey = "texture:main";
    request.artifacts.emplace_back("texture:main", Core::ArtifactType::Texture,
        "texture", "texture", Render::SerializeTextureArtifact(texture));
    const auto published = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(published.committed);
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(published.manifest);
    auto built = builder.Build({ { textureId, "texture:main" } }, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    ASSERT_EQ(built.manifest.entries.size(), 1u);
    built.manifest.entries.front().sourcePath = "Assets/Textures/White.png";
    built.manifest.entries.front().artifactPath =
        (root / built.manifest.entries.front().artifactPath).generic_string();

    Render::DriverSettings settings;
    settings.graphicsBackend = Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Render::Driver driver(settings);
    driver.ShutdownThreadedRendering();
    auto device = std::make_shared<Tests::DeterministicTextureRhiDevice>();
    device->createdTextureState = Render::ResourceState::ShaderRead;
    Render::DriverTestAccess::SetExplicitDevice(driver, device);
    Tests::ScopedServiceOverride<Render::Driver> driverOverride(driver);
    Core::TextureManager manager;
    Tests::ScopedServiceOverride<Core::TextureManager> managerOverride(manager);
    Core::ResourceLifetimeRegistry lifetime;

    auto database = std::make_shared<Engine::RuntimeAssetDatabase>(std::move(built.manifest));
    Engine::AssetLoadService assets(database, root, &lifetime);
    Tests::ScopedServiceOverride<Engine::AssetLoadService> assetOverride(assets);
    ScopedRuntimeStyleResolver resolver;
    auto sheet = UI::NSSParser::Parse(".image { background-image: url(\"Assets/Textures/White.png\"); }");
    ASSERT_TRUE(sheet.has_value());
    UI::UIElement element(UI::UIElementType::Panel, "image");
    element.AddClass("image");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (element.GetStyle().backgroundImageTextureId == 0u && std::chrono::steady_clock::now() < deadline)
    {
        assets.PumpAsyncLoads(4u);
        sheet->Apply(element);
        if (element.GetStyle().backgroundImageTextureId == 0u)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_NE(element.GetStyle().backgroundImageTextureId, 0u);
    EXPECT_EQ(element.GetStyle().backgroundImageWidth, 1.0f);
}

#endif

TEST(AssetLoadServiceTests, MaterialDefaultCubemapLoadsWithoutSourceAssets)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusMaterialCube-" + Guid::New().ToString());
    const auto materialId = Core::AssetId::New();
    Render::MaterialAsset definition;
    definition.identity.guid = materialId.ToString();
    definition.shader.path = "Assets/Shader.shader";
    definition.parameters.emplace_back(1u, "_Cube", Render::UniformType::UNIFORM_SAMPLER_CUBE,
        std::string("white"));
    Core::ArtifactPayload payload;
    std::string message;
    ASSERT_TRUE(Render::EncodeMaterialDefinitionArtifact(definition, materialId, Core::MakeAssetTypeId("material"),
        "material", Render::MaterialAsset::DefinitionSchemaVersion, payload, message)) << message;
    payload.relativePath = "material";
    Core::ArtifactWriteRequest request;
    request.sourceAssetId = materialId;
    request.importerId = "material";
    request.targetPlatform = "win64";
    request.primarySubAssetKey = "material:main";
    request.artifacts.push_back(std::move(payload));
    Core::ArtifactWriter writer(root / "staging", root / "Library" / "Artifacts");
    const auto published = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(published.committed);
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(published.manifest);
    const auto built = builder.Build({{materialId, "material:main"}}, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    Engine::RuntimeAssetDatabase runtime(built.manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(runtime, root, &lifetime);
    Engine::AssetLoadError error;
    const auto material = assets.Load<Render::Material>({materialId, "material:main"}, "cube", error);
    ASSERT_TRUE(material) << error.message;
    const auto& uniforms = material->GetUniformsData();
    const auto found = uniforms.find("_Cube");
    ASSERT_NE(found, uniforms.end());
    const auto* cube = std::any_cast<Render::TextureCube*>(&found->second);
    ASSERT_NE(cube, nullptr);
    EXPECT_NE(*cube, nullptr);
    EXPECT_FALSE(std::filesystem::exists(root / "Assets"));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(AssetLoadServiceTests, InheritedMaterialSharesPublishedCubemapWithoutSourceAssets)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusMaterialCubeAsset-" + Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};

#if defined(NLS_ENABLE_TEST_HOOKS)
    Render::DriverSettings settings;
    settings.graphicsBackend = Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    Render::Driver driver(settings);
    auto device = std::make_shared<Tests::DeterministicTextureRhiDevice>();
    device->createdTextureState = Render::ResourceState::ShaderRead;
    Render::DriverTestAccess::SetExplicitDevice(driver, device);
    Tests::ScopedServiceOverride<Render::Driver> driverOverride(driver);
#endif

    const auto textureId = Core::AssetId::New();
    const auto parentId = Core::AssetId::New();
    const auto childId = Core::AssetId::New();
    Render::TextureArtifactData cube;
    cube.width = cube.height = 2u;
    cube.dimension = Render::TextureDimension::TextureCube;
    cube.arrayLayers = 6u;
    for (uint32_t level = 0u; level < 2u; ++level)
    {
        for (uint32_t face = 0u; face < 6u; ++face)
        {
            Render::TextureArtifactMip mip;
            mip.level = level;
            mip.width = mip.height = 2u >> level;
            mip.rowPitch = mip.width * 4u;
            mip.slicePitch = mip.rowPitch * mip.height;
            mip.pixels.assign(mip.slicePitch, static_cast<uint8_t>(face + level));
            cube.mips.push_back(mip);
            Render::TextureArtifactSubresource subresource;
            subresource.level = level;
            subresource.arrayLayer = face;
            subresource.face = static_cast<Render::TextureArtifactCubeFace>(face + 1u);
            subresource.width = mip.width;
            subresource.height = mip.height;
            subresource.rowPitch = mip.rowPitch;
            subresource.slicePitch = mip.slicePitch;
            cube.subresources.push_back(subresource);
        }
    }

    Core::ArtifactWriter writer(root / "staging", root / "Library" / "Artifacts");
    Core::ArtifactWriteRequest textureRequest;
    textureRequest.sourceAssetId = textureId;
    textureRequest.importerId = "texture";
    textureRequest.targetPlatform = "win64";
    textureRequest.primarySubAssetKey = "texture:sky";
    textureRequest.artifacts.emplace_back("texture:sky", Core::ArtifactType::Texture,
        "texture", "texture", Render::SerializeTextureArtifact(cube));
    auto textureManifest = writer.WriteAndCommit(textureRequest, nullptr);
    ASSERT_TRUE(textureManifest.committed);

    Render::MaterialAsset parent;
    parent.identity = {parentId.ToString(), "material:main", "Assets/Parent.mat"};
    parent.shader.path = "Assets/Shader.shader";
    parent.parameters.emplace_back(1u, "_Cube", Render::UniformType::UNIFORM_SAMPLER_CUBE,
        textureId.ToString() + "#texture:sky");
    Render::MaterialAsset child;
    child.identity = {childId.ToString(), "material:main", "Assets/Child.mat"};
    child.parent = parent.identity;
    const auto publishMaterial = [&](const Render::MaterialAsset& asset, Core::AssetId id,
                                     Core::AssetId dependency, const char* subAsset)
    {
        Core::ArtifactPayload payload;
        std::string error;
        EXPECT_TRUE(Render::EncodeMaterialDefinitionArtifact(asset, id, Core::MakeAssetTypeId("material"),
            "material", Render::MaterialAsset::DefinitionSchemaVersion, payload, error)) << error;
        payload.relativePath = "material";
        Core::ArtifactWriteRequest request;
        request.sourceAssetId = id;
        request.importerId = "material";
        request.targetPlatform = "win64";
        request.primarySubAssetKey = "material:main";
        Core::AddAssetReferenceDependency(request.dependencies, dependency, subAsset);
        request.artifacts.push_back(std::move(payload));
        return writer.WriteAndCommit(request, nullptr);
    };
    const auto parentManifest = publishMaterial(parent, parentId, textureId, "texture:sky");
    const auto childManifest = publishMaterial(child, childId, parentId, "material:main");
    ASSERT_TRUE(parentManifest.committed);
    ASSERT_TRUE(childManifest.committed);

    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(textureManifest.manifest);
    builder.AddArtifactManifest(parentManifest.manifest);
    builder.AddArtifactManifest(childManifest.manifest);
    const auto built = builder.Build({{childId, "material:main"}}, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    EXPECT_FALSE(std::filesystem::exists(root / "Assets"));
    Engine::RuntimeAssetDatabase runtime(built.manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(runtime, root, &lifetime);
    Engine::AssetLoadError error;

    auto direct = assets.Load<Render::TextureCube>({textureId, "texture:sky"}, "direct", error);
    ASSERT_TRUE(direct) << error.message;
#if defined(NLS_ENABLE_TEST_HOOKS)
    ASSERT_TRUE(direct->GetTextureHandle());
    EXPECT_EQ(direct->GetTextureHandle()->GetDesc().dimension, Render::TextureDimension::TextureCube);
    EXPECT_EQ(direct->GetTextureHandle()->GetDesc().mipLevels, 2u);
#endif
    auto material = assets.Load<Render::Material>({childId, "material:main"}, "child", error);
    ASSERT_TRUE(material) << error.message;
    const auto found = material->GetUniformsData().find("_Cube");
    ASSERT_NE(found, material->GetUniformsData().end());
    const auto* bound = std::any_cast<Render::TextureCube*>(&found->second);
    ASSERT_NE(bound, nullptr);
    EXPECT_EQ(*bound, direct.Get());

    auto shared = direct.Pin().Share();
    std::weak_ptr<Render::TextureCube> weak = shared;
    direct.Reset();
    shared.reset();
    EXPECT_FALSE(weak.expired());
    material.Reset();
    EXPECT_TRUE(weak.expired());

    EXPECT_FALSE(assets.Load<Render::Texture2D>({textureId, "texture:sky"}, "wrong-type", error));
    EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::DecodeFailed);
}

TEST(AssetLoadServiceTests, MaterialRejectsCubemapMissingFromManifest)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusMissingCube-" + Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};
    const auto materialId = Core::AssetId::New();
    Render::MaterialAsset definition;
    definition.identity.guid = materialId.ToString();
    definition.shader.path = "Assets/Shader.shader";
    definition.parameters.emplace_back(1u, "_Cube", Render::UniformType::UNIFORM_SAMPLER_CUBE,
        Core::AssetId::New().ToString() + "#texture:sky");
    Core::ArtifactPayload payload;
    std::string message;
    ASSERT_TRUE(Render::EncodeMaterialDefinitionArtifact(definition, materialId, Core::MakeAssetTypeId("material"),
        "material", Render::MaterialAsset::DefinitionSchemaVersion, payload, message)) << message;
    payload.relativePath = "material";
    Core::ArtifactWriteRequest request;
    request.sourceAssetId = materialId;
    request.importerId = "material";
    request.targetPlatform = "win64";
    request.primarySubAssetKey = "material:main";
    request.artifacts.push_back(std::move(payload));
    Core::ArtifactWriter writer(root / "staging", root / "Library" / "Artifacts");
    const auto published = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(published.committed);
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(published.manifest);
    const auto built = builder.Build({{materialId, "material:main"}}, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    Engine::RuntimeAssetDatabase runtime(built.manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(runtime, root, &lifetime);
    Engine::AssetLoadError error;
    EXPECT_FALSE(assets.Load<Render::Material>({materialId, "material:main"}, "cube", error));
    EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::MissingDependency);
    EXPECT_NE(error.message.find("_Cube"), std::string::npos);
}

TEST(AssetLoadServiceTests, ValidatesEnvelopeBeforeDispatchingCodec)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusAssetLoadService-" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    const auto cleanup = [&]()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    };

    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Audio;
    metadata.schemaName = "audio";
    metadata.schemaVersion = NLS::Core::ArtifactSchemaVersion(metadata.artifactType);
    metadata.sourceAssetId = assetId;
    metadata.subAssetKey = "audio:main";
    metadata.targetPlatform = "win64";
    const std::vector<uint8_t> payload {'o', 'k'};
    const auto bytes = NLS::Core::WriteSerializedFile(metadata, payload);
    const auto artifactPath = WriteContentArtifact(root, bytes);

    NLS::Engine::RuntimeAssetManifest manifest;
    manifest.targetPlatform = "win64";
    manifest.entries.push_back({
        assetId,
        "audio:main",
        NLS::Core::ArtifactType::Audio,
        "audio",
        artifactPath.generic_string(),
        {},
        {}});
    NLS::Engine::RuntimeAssetDatabase database(std::move(manifest));
    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::AssetLoadService service(database, root / "Assets", &lifetime);
    NLS::Engine::AssetLoadError error;
    const auto artifact = service.LoadArtifact(
        {assetId, "audio:main"},
        error,
        NLS::Core::ArtifactType::Audio,
        "audio");

    ASSERT_TRUE(artifact.has_value()) << error.message;
    EXPECT_EQ(artifact->container.payload, payload);
    EXPECT_EQ(artifact->container.metadata.sourceAssetId, assetId);

    NLS::Engine::AssetLoadError loaderRegistrationError;
    ASSERT_TRUE(service.Register<int>(
        NLS::Core::ArtifactType::Audio,
        "audio",
        NLS::Core::ResourceLifetimeResourceType::GenericAsset,
        [](const NLS::Engine::LoadedArtifact&, NLS::Engine::AssetLoadError&)
        {
            return std::make_shared<int>(7);
        },
        [](const int&) { return size_t(4u); },
        &loaderRegistrationError)) << loaderRegistrationError.message;
    const auto handle = service.Load<int>({assetId, "audio:main"}, "asset-load-test", error);
    ASSERT_TRUE(handle) << error.message;
    ASSERT_TRUE(handle.HasOwnerKeepAlive());
    ASSERT_NE(handle.Get(), nullptr);
    EXPECT_EQ(*handle.Get(), 7);
    auto byGuid = service.Load<int>({assetId, {}}, "primary-alias", error);
    ASSERT_TRUE(byGuid) << error.message;
    EXPECT_EQ(byGuid.Get(), handle.Get());
    std::string reason;
    EXPECT_FALSE(service.TryCloseForReload(reason));
    EXPECT_FALSE(reason.empty());

    ASSERT_TRUE(service.Register<float>(NLS::Core::ArtifactType::Audio, "audio",
        NLS::Core::ResourceLifetimeResourceType::GenericAsset,
        [](const NLS::Engine::LoadedArtifact&, NLS::Engine::AssetLoadError& failure) -> std::shared_ptr<float>
        {
            failure = {NLS::Engine::AssetLoadErrorCode::DecodeFailed, "invalid PCM format"};
            return {};
        }, [](const float& value) { return sizeof(value); }));
    EXPECT_FALSE(service.Load<float>({assetId, {}}, "failed-producer", error));
    EXPECT_EQ(error.code, NLS::Engine::AssetLoadErrorCode::DecodeFailed);
    EXPECT_EQ(error.message, "invalid PCM format");

    cleanup();
}

TEST(AssetLoadServiceTests, RejectsManifestHashMismatchBeforeTypedDecode)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusArtifactHash-" + Guid::New().ToString());
    const auto assetId = Core::AssetId::New();
    Core::SerializedFileMetadata metadata;
    metadata.artifactType = Core::ArtifactType::Audio;
    metadata.schemaName = "audio";
    metadata.schemaVersion = Core::ArtifactSchemaVersion(metadata.artifactType);
    metadata.sourceAssetId = assetId;
    metadata.subAssetKey = "audio:main";
    metadata.targetPlatform = "win64";
    const auto original = Core::WriteSerializedFile(metadata, std::vector<uint8_t>{1u});
    const auto replacement = Core::WriteSerializedFile(metadata, std::vector<uint8_t>{2u});
    const auto path = WriteContentArtifact(root, original);

    Engine::RuntimeAssetManifest manifest;
    manifest.targetPlatform = "win64";
    manifest.entries.push_back({assetId, "audio:main", Core::ArtifactType::Audio, "audio",
        path.generic_string(), "sha256:" + path.filename().generic_string(), {}});
    Engine::RuntimeAssetDatabase database(manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService service(database, root, &lifetime);
    std::atomic_size_t decodeCount{0u};
    Engine::AssetLoadError error;
    ASSERT_TRUE(service.Register<int>(Core::ArtifactType::Audio, "audio",
        Core::ResourceLifetimeResourceType::GenericAsset,
        [&decodeCount](const Engine::LoadedArtifact& artifact, Engine::AssetLoadError&)
        {
            ++decodeCount;
            return std::make_shared<int>(artifact.container.payload.front());
        }, {}, &error)) << error.message;

    const auto write = [&](const std::vector<uint8_t>& bytes)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(output.good());
    };
    write(replacement); // A valid container with the same identity but different content.
    EXPECT_FALSE(service.LoadArtifact({assetId, "audio:main"}, error));
    EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::CorruptArtifact);
    EXPECT_NE(error.message.find("content hash"), std::string::npos);
    EXPECT_FALSE(service.Load<int>({assetId, "audio:main"}, {}, error));
    EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::CorruptArtifact);
    EXPECT_EQ(decodeCount.load(), 0u);

    write(original);
    const auto loaded = service.Load<int>({assetId, "audio:main"}, {}, error);
    ASSERT_TRUE(loaded) << error.message;
    EXPECT_EQ(*loaded.Get(), 1);
    EXPECT_EQ(decodeCount.load(), 1u);

    manifest.entries.front().contentHash = "sha256:invalid";
    service.SetManifestSnapshot(std::make_shared<Engine::RuntimeAssetDatabase>(std::move(manifest)));
    EXPECT_FALSE(service.LoadArtifact({assetId, "audio:main"}, error));
    EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::CorruptArtifact);
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(AssetLoadServiceTests, DeduplicatesConcurrentTypedDecode)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusAssetLoadServiceInFlight-" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    const auto cleanup = [&]()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    };

    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Audio;
    metadata.schemaName = "audio";
    metadata.schemaVersion = NLS::Core::ArtifactSchemaVersion(metadata.artifactType);
    metadata.sourceAssetId = assetId;
    metadata.subAssetKey = "audio:main";
    metadata.targetPlatform = "win64";
    const std::vector<uint8_t> payload {'i', 'n', 'f', 'l', 'i', 'g', 'h', 't'};
    const auto bytes = NLS::Core::WriteSerializedFile(metadata, payload);
    const auto artifactPath = WriteContentArtifact(root, bytes);

    NLS::Engine::RuntimeAssetManifest manifest;
    manifest.targetPlatform = "win64";
    NLS::Engine::RuntimeAssetManifestEntry entry;
    entry.assetId = assetId;
    entry.subAssetKey = "audio:main";
    entry.artifactType = NLS::Core::ArtifactType::Audio;
    entry.loaderId = "audio";
    entry.artifactPath = artifactPath.generic_string();
    entry.contentHash = "sha256:" + artifactPath.filename().generic_string();
    manifest.entries.push_back(std::move(entry));

    NLS::Engine::RuntimeAssetDatabase database(std::move(manifest));
    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::AssetLoadService service(database, root, &lifetime);
    std::atomic_size_t decodeCount {0u};
    NLS::Engine::AssetLoadError registrationError;
    ASSERT_TRUE(service.Register<int>(
        NLS::Core::ArtifactType::Audio,
        "audio",
        NLS::Core::ResourceLifetimeResourceType::GenericAsset,
        [&decodeCount](const NLS::Engine::LoadedArtifact&, NLS::Engine::AssetLoadError&)
        {
            ++decodeCount;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            return std::make_shared<int>(42);
        },
        {},
        &registrationError)) << registrationError.message;

    constexpr size_t requestCount = 8u;
    std::vector<std::thread> workers;
    std::vector<NLS::Core::ResourceHandle<int>> handles(requestCount);
    std::vector<NLS::Engine::AssetLoadError> errors(requestCount);
    workers.reserve(requestCount);
    for (size_t index = 0u; index < requestCount; ++index)
    {
        workers.emplace_back([&, index]()
        {
            handles[index] = service.Load<int>(
                {assetId, "audio:main"},
                "in-flight-owner-" + std::to_string(index),
                errors[index]);
        });
    }
    for (auto& worker : workers)
        worker.join();

    EXPECT_EQ(decodeCount.load(), 1u);
    for (size_t index = 0u; index < requestCount; ++index)
    {
        ASSERT_TRUE(handles[index]) << errors[index].message;
        ASSERT_NE(handles[index].Get(), nullptr);
        EXPECT_EQ(*handles[index].Get(), 42);
    }
    cleanup();
}

TEST(AssetLoadServiceTests, RecursiveTypedLoadReturnsDependencyCycle)
{
    using namespace NLS;
    AudioLoadFixture fixture {"audio:main"};
    Engine::RuntimeAssetDatabase database(fixture.manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService service(database, fixture.root, &lifetime);
    size_t decodeCount = 0u;
    ASSERT_TRUE(service.Register<int>(Core::ArtifactType::Audio, "audio",
        Core::ResourceLifetimeResourceType::GenericAsset,
        [&](const Engine::LoadedArtifact&, Engine::AssetLoadError& error) -> std::shared_ptr<int>
        {
            ++decodeCount;
            auto nested = service.Load<int>({fixture.assetId, "audio:main"}, {}, error);
            return nested ? std::make_shared<int>(*nested.Get()) : nullptr;
        }));

    Engine::AssetLoadError error;
    EXPECT_FALSE(service.Load<int>({fixture.assetId, "audio:main"}, {}, error));
    EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::DependencyCycle);
    EXPECT_EQ(decodeCount, 1u);
}

TEST(AssetLoadServiceTests, GenericAsyncLoadSharesPreparationAndTypedDecode)
{
    using namespace NLS;
    struct Jobs
    {
        bool owned = false;
        Jobs()
        {
            if (!Base::IsJobSystemInitialized())
            {
                Base::JobSystemConfig config;
                config.workerCount = 1u;
                config.backgroundWorkerCount = 1u;
                owned = Base::TryInitializeJobSystem(config);
            }
        }
        ~Jobs() { if (owned) Base::ShutdownJobSystem(Base::JobSystemShutdownMode::DrainAcceptedWork); }
    } jobs;
    ASSERT_TRUE(Base::IsJobSystemInitialized());

    AudioLoadFixture fixture {"audio:main"};
    Engine::RuntimeAssetDatabase database(fixture.manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService service(database, fixture.root, &lifetime);
    std::atomic_size_t decodeCount {0u};
    ASSERT_TRUE(service.Register<int>(Core::ArtifactType::Audio, "audio",
        Core::ResourceLifetimeResourceType::GenericAsset,
        [&decodeCount](const Engine::LoadedArtifact& artifact, Engine::AssetLoadError&)
        {
            ++decodeCount;
            return std::make_shared<int>(artifact.container.payload.front());
        }));

    Engine::AssetLoadError error;
    auto cancelled = service.LoadAsync<int>({fixture.assetId, "audio:main"}, error, "cancelled-interest");
    auto request = service.LoadAsync<int>({fixture.assetId, "audio:main"}, error, "remaining-interest");
    ASSERT_TRUE(cancelled) << error.message;
    ASSERT_TRUE(request) << error.message;
    service.CancelAsync(cancelled);

    Core::ResourceHandle<int> result;
    auto status = Engine::AssetAsyncStatus::Pending;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (status == Engine::AssetAsyncStatus::Pending && std::chrono::steady_clock::now() < deadline)
    {
        service.PumpAsyncLoads(1u);
        status = service.PollAsync(request, result, error);
        if (status == Engine::AssetAsyncStatus::Pending)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(status, Engine::AssetAsyncStatus::Ready) << error.message;
    ASSERT_TRUE(result);
    EXPECT_EQ(*result.Get(), 1);
    EXPECT_EQ(decodeCount.load(), 1u);
    service.PumpAsyncLoads(1u);
}

TEST(AssetLoadServiceTests, ConcurrentTypedLoadCycleReturnsInsteadOfDeadlocking)
{
    using namespace NLS;
    AudioLoadFixture fixture {"audio:a", "audio:b"};
    Engine::RuntimeAssetDatabase database(fixture.manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService service(database, fixture.root, &lifetime);
    std::barrier bothDecoders(2);
    ASSERT_TRUE(service.Register<int>(Core::ArtifactType::Audio, "audio",
        Core::ResourceLifetimeResourceType::GenericAsset,
        [&](const Engine::LoadedArtifact& artifact, Engine::AssetLoadError& error) -> std::shared_ptr<int>
        {
            bothDecoders.arrive_and_wait();
            const auto* other = artifact.entry.subAssetKey == "audio:a" ? "audio:b" : "audio:a";
            auto dependency = service.Load<int>({fixture.assetId, other}, {}, error);
            return dependency ? std::make_shared<int>(*dependency.Get()) : nullptr;
        }));

    std::array<Engine::AssetLoadError, 2> errors;
    std::array<Core::ResourceHandle<int>, 2> handles;
    std::thread first([&] { handles[0] = service.Load<int>({fixture.assetId, "audio:a"}, {}, errors[0]); });
    std::thread second([&] { handles[1] = service.Load<int>({fixture.assetId, "audio:b"}, {}, errors[1]); });
    first.join();
    second.join();
    for (size_t i = 0u; i < handles.size(); ++i)
    {
        EXPECT_FALSE(handles[i]);
        EXPECT_EQ(errors[i].code, Engine::AssetLoadErrorCode::DependencyCycle);
    }
}

TEST(AssetLoadServiceTests, NoWaitTypedLoadCanRetryAfterConcurrentCreation)
{
    using namespace NLS;
    AudioLoadFixture fixture {"audio:main"};
    Engine::RuntimeAssetDatabase database(fixture.manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService service(database, fixture.root, &lifetime);
    std::promise<void> entered;
    std::promise<void> release;
    auto enteredFuture = entered.get_future();
    auto releaseFuture = release.get_future().share();
    std::atomic_size_t decodeCount {0u};
    ASSERT_TRUE(service.Register<int>(Core::ArtifactType::Audio, "audio",
        Core::ResourceLifetimeResourceType::GenericAsset,
        [&](const Engine::LoadedArtifact&, Engine::AssetLoadError&)
        {
            ++decodeCount;
            entered.set_value();
            releaseFuture.wait();
            return std::make_shared<int>(42);
        }));

    Engine::AssetLoadError producerError;
    Core::ResourceHandle<int> produced;
    std::thread producer([&] { produced = service.Load<int>({fixture.assetId, "audio:main"}, {}, producerError); });
    const auto startStatus = enteredFuture.wait_for(std::chrono::seconds(5));
    if (startStatus != std::future_status::ready)
    {
        release.set_value();
        producer.join();
        FAIL() << "The resource producer did not enter the loader.";
        return;
    }

    std::promise<Engine::AssetLoadError> waitingResult;
    auto waitingFuture = waitingResult.get_future();
    std::thread waiter([&]
    {
        Base::DisallowJobSyncWaitScope noWait;
        Engine::AssetLoadError error;
        auto handle = service.Load<int>({fixture.assetId, "audio:main"}, {}, error);
        if (handle)
            error.message = "The no-wait request unexpectedly returned a resource.";
        waitingResult.set_value(std::move(error));
    });
    const auto waitStatus = waitingFuture.wait_for(std::chrono::seconds(5));
    release.set_value();
    producer.join();
    waiter.join();

    ASSERT_EQ(waitStatus, std::future_status::ready);
    const auto failure = waitingFuture.get();
    EXPECT_EQ(failure.code, Engine::AssetLoadErrorCode::AsyncUnavailable) << failure.message;
    ASSERT_TRUE(produced) << producerError.message;
    Engine::AssetLoadError retryError;
    auto retry = service.Load<int>({fixture.assetId, "audio:main"}, {}, retryError);
    ASSERT_TRUE(retry) << retryError.message;
    EXPECT_EQ(retry.Get(), produced.Get());
    EXPECT_EQ(decodeCount.load(), 1u);
}

TEST(AssetLoadServiceTests, SelectsTypedLoaderByManifestRoute)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusAssetLoadServiceRoutes-" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    const auto cleanup = [&]()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    };

    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    const auto writeArtifact = [&](const char* subAssetKey, const uint8_t value)
    {
        NLS::Core::SerializedFileMetadata metadata;
        metadata.artifactType = NLS::Core::ArtifactType::Audio;
        metadata.schemaName = "audio";
        metadata.schemaVersion = NLS::Core::ArtifactSchemaVersion(metadata.artifactType);
        metadata.sourceAssetId = assetId;
        metadata.subAssetKey = subAssetKey;
        metadata.targetPlatform = "win64";
        const std::array<uint8_t, 1u> payload {value};
        const auto bytes = NLS::Core::WriteSerializedFile(metadata, payload);
        return WriteContentArtifact(root, bytes);
    };

    const auto primaryPath = writeArtifact("audio:primary", 7u);
    const auto alternatePath = writeArtifact("audio:alternate", 9u);

    NLS::Engine::RuntimeAssetManifest manifest;
    manifest.targetPlatform = "win64";
    manifest.entries.push_back({assetId, "audio:primary", NLS::Core::ArtifactType::Audio,
        "audio", primaryPath.generic_string(), "sha256:" + primaryPath.filename().generic_string(), {}, {}});
    manifest.entries.push_back({assetId, "audio:alternate", NLS::Core::ArtifactType::Audio,
        "audio-alt", alternatePath.generic_string(), "sha256:" + alternatePath.filename().generic_string(), {}, "audio"});
    NLS::Engine::RuntimeAssetDatabase database(std::move(manifest));
    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::AssetLoadService service(database, root, &lifetime);
    NLS::Engine::AssetLoadError registrationError;
    ASSERT_TRUE(service.Register<int>(
        NLS::Core::ArtifactType::Audio,
        "audio",
        NLS::Core::ResourceLifetimeResourceType::GenericAsset,
        [](const NLS::Engine::LoadedArtifact& artifact, NLS::Engine::AssetLoadError&)
        {
            return std::make_shared<int>(artifact.container.payload.front());
        },
        {},
        &registrationError)) << registrationError.message;
    ASSERT_TRUE(service.Register<int>(
        NLS::Core::ArtifactType::Audio,
        "audio-alt",
        NLS::Core::ResourceLifetimeResourceType::GenericAsset,
        [](const NLS::Engine::LoadedArtifact& artifact, NLS::Engine::AssetLoadError&)
        {
            return std::make_shared<int>(artifact.container.payload.front() + 100);
        },
        {},
        &registrationError)) << registrationError.message;

    NLS::Engine::AssetLoadError error;
    const auto primary = service.Load<int>({assetId, "audio:primary"}, "primary-owner", error);
    ASSERT_TRUE(primary) << error.message;
    EXPECT_EQ(*primary.Get(), 7);
    const auto alternate = service.Load<int>({assetId, "audio:alternate"}, "alternate-owner", error);
    ASSERT_TRUE(alternate) << error.message;
    EXPECT_EQ(*alternate.Get(), 109);

    auto snapshot = database.GetManifest();
    snapshot.entries[0].dependencies.push_back({assetId, "audio:alternate"});
    const auto publish = [&] { service.SetManifestSnapshot(std::make_shared<NLS::Engine::RuntimeAssetDatabase>(snapshot)); };
    publish();
    auto withDependency = service.Load<int>({assetId, "audio:primary"}, {}, error);
    ASSERT_TRUE(withDependency) << error.message;
    publish();
    EXPECT_EQ(service.Load<int>({assetId, "audio:primary"}).Get(), withDependency.Get());
    snapshot.entries[1].contentHash = "sha256:" + std::string(64u, 'a');
    publish();
    auto updated = service.Load<int>({assetId, "audio:primary"}, {}, error);
    ASSERT_TRUE(updated) << error.message;
    EXPECT_NE(updated.Get(), withDependency.Get());
    snapshot.entries[1].dependencies.push_back({assetId, "audio:primary"});
    publish();
    EXPECT_FALSE(service.Load<int>({assetId, "audio:primary"}, {}, error));
    EXPECT_EQ(error.code, NLS::Engine::AssetLoadErrorCode::DependencyCycle);
    snapshot.entries.pop_back();
    publish();
    EXPECT_FALSE(service.Load<int>({assetId, "audio:primary"}, {}, error));
    EXPECT_EQ(error.code, NLS::Engine::AssetLoadErrorCode::MissingDependency);
    cleanup();
}

TEST(AssetLoadServiceTests, RegistersBuiltInGpuRoutesWithLifetimeService)
{
    NLS::Engine::RuntimeAssetDatabase database;
    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::AssetLoadService service(database, {}, &lifetime);
    NLS::Engine::AssetLoadError error;
    EXPECT_FALSE(service.Register<NLS::Render::Texture2D>(
        NLS::Core::ArtifactType::Texture,
        "texture",
        NLS::Core::ResourceLifetimeResourceType::Texture,
        [](const NLS::Engine::LoadedArtifact&, NLS::Engine::AssetLoadError&)
        {
            return std::shared_ptr<NLS::Render::Texture2D> {};
        },
        {},
        &error));
    EXPECT_NE(error.message.find("already registered"), std::string::npos);
}

TEST(AssetLoadServiceTests, SceneActivationUsesSharedServiceAndPinsItsManifest)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusSceneLoad-" + Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};

    const auto sceneId = Core::AssetId::New();
    Engine::Scene source;
    source.CreateGameObject("Cooked object");
    const auto graph = Engine::ObjectGraphWriter::Write(Engine::ObjectGraphSerializer::SerializeScene(source));
    Core::ArtifactWriteRequest request;
    request.sourceAssetId = sceneId;
    request.importerId = "scene";
    request.targetPlatform = "win64";
    request.primarySubAssetKey = "scene:main";
    request.artifacts.emplace_back("scene:main", Core::ArtifactType::Scene, "scene", "scene",
        std::vector<uint8_t>(graph.begin(), graph.end()));
    Core::ArtifactWriter writer(root / "staging", root / "Library" / "Artifacts");
    const auto published = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(published.committed);

    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(published.manifest);
    auto built = builder.Build({{sceneId, "scene:main"}}, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    auto current = std::make_shared<Engine::RuntimeAssetDatabase>(std::move(built.manifest));
    Engine::RuntimeAssetManifest replacementManifest;
    replacementManifest.targetPlatform = "win64";
    auto replacement = std::make_shared<Engine::RuntimeAssetDatabase>(std::move(replacementManifest));
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(current, root, &lifetime);
    Engine::SceneManager scenes;
    bool refreshRequested = false;
    ASSERT_TRUE(scenes.LoadSceneAsset(assets, {sceneId, {}}, [&](const auto&)
    {
        if (refreshRequested)
            return;
        refreshRequested = true;
        assets.SetManifestSnapshot(replacement);
        EXPECT_EQ(assets.CurrentManifestSnapshot(), current);
        std::string reason;
        EXPECT_FALSE(assets.TryCloseForReload(reason));
    }));
    EXPECT_TRUE(refreshRequested);
    EXPECT_EQ(assets.CurrentManifestSnapshot(), replacement);
    ASSERT_EQ(scenes.GetCurrentScene()->GetGameObjects().size(), 1u);
    EXPECT_EQ(scenes.GetCurrentScene()->GetGameObjects().front()->GetName(), "Cooked object");
    EXPECT_EQ(scenes.GetCurrentSceneSourcePath(), "artifact:" + sceneId.ToString() + "/scene:main");
    EXPECT_FALSE(std::filesystem::exists(root / "Assets"));

    std::string reason;
    ASSERT_TRUE(assets.TryCloseForReload(reason)) << reason;
    EXPECT_FALSE(scenes.LoadSceneAsset(assets, {sceneId, "scene:main"}));
}

TEST(AssetLoadServiceTests, UiFontResolverUsesThePublishedServiceSnapshot)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusUiFontLoad-" + Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};
    std::ifstream input(std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf", std::ios::binary);
    ASSERT_TRUE(input);
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    ASSERT_FALSE(bytes.empty());

    const auto fontId = Core::AssetId::New();
    Core::ArtifactWriteRequest request;
    request.sourceAssetId = fontId;
    request.importerId = "font";
    request.targetPlatform = "win64";
    request.primarySubAssetKey = "font:main";
    request.artifacts.emplace_back("font:main", Core::ArtifactType::Font, "font", "font", bytes);
    Core::ArtifactWriter writer(root / "staging", root / "Library" / "Artifacts");
    const auto published = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(published.committed);
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(published.manifest);
    auto built = builder.Build({{fontId, "font:main"}}, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    ASSERT_EQ(built.manifest.entries.size(), 1u);
    built.manifest.entries.front().artifactPath =
        (root / built.manifest.entries.front().artifactPath).generic_string();
    const auto fallbackPath = built.manifest.entries.front().artifactPath;

    Engine::RuntimeAssetManifest empty;
    empty.targetPlatform = "win64";
    auto first = std::make_shared<Engine::RuntimeAssetDatabase>(std::move(empty));
    auto next = std::make_shared<Engine::RuntimeAssetDatabase>(std::move(built.manifest));
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(first, root, &lifetime);
    auto* oldDatabase = Core::ServiceLocator::Contains<Engine::RuntimeAssetDatabase>()
        ? &Core::ServiceLocator::Get<Engine::RuntimeAssetDatabase>() : nullptr;
    auto* oldService = Core::ServiceLocator::Contains<Engine::AssetLoadService>()
        ? &Core::ServiceLocator::Get<Engine::AssetLoadService>() : nullptr;
    struct RestoreServices
    {
        Engine::RuntimeAssetDatabase* database;
        Engine::AssetLoadService* service;
        ~RestoreServices()
        {
            if (service) Core::ServiceLocator::Provide(*service);
            else Core::ServiceLocator::Remove<Engine::AssetLoadService>();
            if (database) Core::ServiceLocator::Provide(*database);
            else Core::ServiceLocator::Remove<Engine::RuntimeAssetDatabase>();
        }
    } restore{oldDatabase, oldService};
    Core::ServiceLocator::Provide(*next);
    Core::ServiceLocator::Remove<Engine::AssetLoadService>();
    auto resolver = Engine::CreateRuntimeUIDocumentResourceResolver();
    const UI::UIFontReference reference(fontId, "font:main", fallbackPath);
    EXPECT_FALSE(resolver->ResolveFont(reference));
    Core::ServiceLocator::Provide(*first);
    Core::ServiceLocator::Provide(assets);
    assets.SetManifestSnapshot(next);
    const auto resolved = resolver->ResolveFont(reference);
    ASSERT_TRUE(resolved);
    EXPECT_TRUE(UI::GetSharedUIFontAtlas().HasFace(*resolved));
    resolver->Invalidate(reference);
    EXPECT_FALSE(UI::GetSharedUIFontAtlas().HasFace(*resolved));
}

TEST(AssetLoadServiceTests, ClosedSessionRejectsReadsAndRegistration)
{
    NLS::Engine::RuntimeAssetDatabase database;
    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::AssetLoadService service(database, {}, &lifetime);
    std::string reason;
    ASSERT_TRUE(service.TryCloseForReload(reason)) << reason;

    NLS::Engine::AssetLoadError error;
    EXPECT_FALSE(service.LoadArtifact({}, error));
    EXPECT_EQ(error.code, NLS::Engine::AssetLoadErrorCode::SessionClosed);
    EXPECT_FALSE(service.Register<int>(NLS::Core::ArtifactType::Audio, "audio",
        NLS::Core::ResourceLifetimeResourceType::GenericAsset,
        [](const auto&, auto&) { return std::make_shared<int>(0); }, {}, &error));
    EXPECT_EQ(error.code, NLS::Engine::AssetLoadErrorCode::SessionClosed);
}

TEST(AssetLoadServiceTests, UiStyleAssetPathResolvesThroughRuntimeManifest)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusUiStyleFontLoad-" + Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};
    std::ifstream input(std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf", std::ios::binary);
    ASSERT_TRUE(input);
    const std::vector<uint8_t> bytes{ std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
    ASSERT_FALSE(bytes.empty());

    const auto fontId = Core::AssetId::New();
    Core::ArtifactWriteRequest request;
    request.sourceAssetId = fontId;
    request.importerId = "font";
    request.targetPlatform = "win64";
    request.primarySubAssetKey = "font:main";
    request.artifacts.emplace_back("font:main", Core::ArtifactType::Font, "font", "font", bytes);
    Core::ArtifactWriter writer(root / "staging", root / "Library" / "Artifacts");
    const auto published = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(published.committed);
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(published.manifest);
    auto built = builder.Build({ { fontId, "font:main" } }, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    ASSERT_EQ(built.manifest.entries.size(), 1u);
    built.manifest.entries.front().sourcePath = "Assets/Fonts/Ruda-Bold.ttf";
    built.manifest.entries.front().artifactPath =
        (root / built.manifest.entries.front().artifactPath).generic_string();

    auto database = std::make_shared<Engine::RuntimeAssetDatabase>(std::move(built.manifest));
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(database, root, &lifetime);
    Tests::ScopedServiceOverride<Engine::AssetLoadService> assetOverride(assets);
    ScopedRuntimeStyleResolver resolver;

    auto sheet = UI::NSSParser::Parse(".font { font-asset: url(\"Assets/Fonts/Ruda-Bold.ttf\"); }");
    ASSERT_TRUE(sheet.has_value());
    UI::UIElement element(UI::UIElementType::Text, "font");
    element.AddClass("font");
    sheet->Apply(element);

    EXPECT_FALSE(element.GetStyle().fontAssetPath.empty());
    EXPECT_NE(UI::EnsureUIDocumentResourceResolver(), nullptr);
    const uint64_t resolved = element.GetFontAssetId();
    ASSERT_NE(resolved, 0u);
    EXPECT_TRUE(UI::GetSharedUIFontAtlas().HasFace(resolved));
}

TEST(AssetLoadServiceTests, LoadsLocalizationTableFromStructuredArtifactPayload)
{
    using namespace NLS;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusLocalizationLoad-" + Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};

    const auto id = Core::AssetId::New();
    constexpr auto source = R"({"version":1,"locale":"zh","fallbackLocale":"en","entries":{"start":"开始"}})";
    std::vector<uint8_t> payload;
    std::string compileError;
    ASSERT_TRUE(UI::UILocalizationTable::Compile(source, id, payload, compileError)) << compileError;

    Core::ArtifactWriteRequest request;
    request.sourceAssetId = id;
    request.importerId = "localization";
    request.targetPlatform = "win64";
    request.primarySubAssetKey = "localization:main";
    request.artifacts.emplace_back("localization:main", Core::ArtifactType::LocalizationTable,
        "localization", "localization", std::move(payload));
    Core::ArtifactWriter writer(root / "staging", root / "Library" / "Artifacts");
    const auto published = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(published.committed);

    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(published.manifest);
    auto built = builder.Build({{id, "localization:main"}}, "win64");
    ASSERT_FALSE(built.diagnostics.HasErrors());
    auto database = std::make_shared<Engine::RuntimeAssetDatabase>(std::move(built.manifest));
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(database, root, &lifetime);

    Engine::AssetLoadError error;
    auto table = assets.Load<UI::UILocalizationTable>({id, "localization:main"}, "localization-test", error);
    ASSERT_TRUE(table) << error.message;
    EXPECT_EQ(table->GetLocale(), "zh");
    EXPECT_EQ(table->GetFallbackLocale(), "en");
    EXPECT_EQ(table->Format("start"), "开始");
}
}
