#include <gtest/gtest.h>

#include "Assets/AssetBrowserPresentation.h"
#include "Assets/AssetThumbnailCache.h"
#include "Assets/AssetThumbnailService.h"
#include "Assets/ThumbnailRendererRegistry.h"
#include "Image.h"
#include "Scripting/EditorScriptHost.h"
#include "Scripting/StaticPreviewThumbnailRenderer.h"
#include "Tests/Unit/ECS/JobTestSupport.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>

namespace
{
int32_t FakeRenderStaticPreview(
    const char*,
    const char* sourcePath,
    const char*,
    const char*,
    int32_t,
    uint8_t* buffer,
    int32_t bufferCapacity,
    int32_t* outWidth,
    int32_t* outHeight,
    char* diagnostic,
    int32_t diagnosticCapacity)
{
    if (diagnostic != nullptr && diagnosticCapacity > 0)
        diagnostic[0] = '\0';
    constexpr int32_t kWidth = 2;
    constexpr int32_t kHeight = 2;
    constexpr int32_t kNeeded = kWidth * kHeight * 4;
    if (buffer == nullptr || bufferCapacity < kNeeded)
        return -1;
    for (int32_t pixel = 0; pixel < kWidth * kHeight; ++pixel)
    {
        buffer[pixel * 4 + 0] = std::strcmp(sourcePath, "Assets/Black.custom") == 0 ? 0u : 255u;
        buffer[pixel * 4 + 1] = 0u;
        buffer[pixel * 4 + 2] = 0u;
        buffer[pixel * 4 + 3] = 255u;
    }
    *outWidth = kWidth;
    *outHeight = kHeight;
    return kNeeded;
}

struct ScriptPreviewProject
{
    ECSTest::JobSystemScope jobSystem;
    const std::filesystem::path root = std::filesystem::current_path() / "tmp" / ("nullus-script-preview-" + NLS::Guid::New().ToString());

    ScriptPreviewProject()
    {
        std::filesystem::create_directories(root / "Assets");
        std::ofstream(root / "Assets/Thing.custom") << "preview";
        std::ofstream(root / "Assets/Black.custom") << "black";
    }

    ~ScriptPreviewProject()
    {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
};

struct ScopedScriptPreviewProvider
{
    NLS::Editor::ManagedEditorScriptApiTable table {};

    ScopedScriptPreviewProvider()
    {
        table.renderStaticPreview = &FakeRenderStaticPreview;
        auto& host = NLS::Editor::EditorScriptHost::Get();
        host.ClearRegistrations();
        host.SetManagedApi(&table);
        std::string error;
        const bool registered = host.RegisterStaticPreviewProvider(
            NLS::Editor::EditorScriptStaticPreviewProvider {
                "Test.StaticPreviewProvider",
                {".custom"}},
            error);
        EXPECT_TRUE(registered) << error;
    }

    ~ScopedScriptPreviewProvider()
    {
        auto& host = NLS::Editor::EditorScriptHost::Get();
        host.SetManagedApi(nullptr);
        host.ClearRegistrations();
    }
};

NLS::Editor::AssetThumbnailRequest MakeScriptPreviewRequest(
    const std::filesystem::path& root,
    const std::string& sourceAssetPath)
{
    NLS::Editor::AssetThumbnailRequest request;
    request.projectRoot = root;
    request.assetId = NLS::Core::AssetId(NLS::Guid::Parse("a1010101-0101-4101-8101-010101010101"));
    request.sourceAssetPath = sourceAssetPath;
    request.kind = NLS::Editor::AssetThumbnailKind::GenericPreview;
    request.requestedSize = 128u;
    return request;
}
}

TEST(AssetThumbnailScriptPreviewTests, AdapterRendersViaManagedProvider)
{
    using namespace NLS::Editor;

    ScopedScriptPreviewProvider scoped;
    const auto root = std::filesystem::temp_directory_path() / "nullus-script-preview-adapter";
    const auto request = MakeScriptPreviewRequest(root, "Assets/Thing.custom");

    StaticPreviewThumbnailRenderer renderer;
    ASSERT_TRUE(renderer.Supports(request));
    const auto result = renderer.Render(request);
    EXPECT_EQ(result.status, ThumbnailRenderStatus::Ready);
    EXPECT_EQ(result.width, 2u);
    EXPECT_EQ(result.height, 2u);
    ASSERT_EQ(result.rgbaPixels.size(), 16u);
    EXPECT_EQ(result.rgbaPixels[0], 255u);
    EXPECT_EQ(result.rgbaPixels[3], 255u);
}

TEST(AssetThumbnailScriptPreviewTests, AdapterUnsupportedWithoutProvider)
{
    using namespace NLS::Editor;

    EditorScriptHost::Get().ClearRegistrations();
    const auto root = std::filesystem::temp_directory_path() / "nullus-script-preview-none";
    const auto request = MakeScriptPreviewRequest(root, "Assets/Thing.custom");

    StaticPreviewThumbnailRenderer renderer;
    EXPECT_FALSE(renderer.Supports(request));
    const auto result = renderer.Render(request);
    EXPECT_EQ(result.status, ThumbnailRenderStatus::Unsupported);
    EXPECT_EQ(result.diagnostic, "script-static-preview-unavailable");
}

TEST(AssetThumbnailScriptPreviewTests, ObjectTypeOverridesTheFileProviderForMatchingChildrenOnly)
{
    using namespace NLS::Editor;
    using NLS::Core::ArtifactType;

    ScopedScriptPreviewProvider scoped;
    auto& host = EditorScriptHost::Get();
    std::string error;
    ASSERT_TRUE(host.RegisterStaticPreviewProvider({"Test.MeshProvider", {}, {ArtifactType::Mesh}}, error)) << error;
    EXPECT_FALSE(host.RegisterStaticPreviewProvider({"Test.Duplicate", {}, {ArtifactType::Mesh}}, error));

    const auto root = std::filesystem::temp_directory_path() / "nullus-script-preview-builder";
    AssetBrowserItem item;
    item.sourceAssetPath = "Assets/Hero.custom";
    item.projectRelativePath = "Assets/Hero.custom::mesh:Body";
    item.kind = AssetBrowserItemKind::GeneratedSubAsset;
    item.type = AssetBrowserItemType::Mesh;
    item.artifactType = ArtifactType::Mesh;
    item.subAssetKey = "mesh:Body";
    item.assetId = NLS::Core::AssetId(NLS::Guid::New());
    const auto mesh = BuildAssetThumbnailRequestForItem(root, item, 128u);
    ASSERT_TRUE(mesh.has_value());
    EXPECT_EQ(mesh->kind, AssetThumbnailKind::GenericPreview);
    EXPECT_NE(mesh->previewRendererVersion.find("Test.MeshProvider"), std::string::npos);
    EXPECT_EQ(mesh->artifactType, ArtifactType::Mesh);
    EXPECT_EQ(StaticPreviewThumbnailRenderer().Render(*mesh).status, ThumbnailRenderStatus::Ready);

    item.projectRelativePath = "Assets/Hero.custom::material:Body";
    item.subAssetKey = "material:Body";
    item.type = AssetBrowserItemType::Material;
    item.artifactType = ArtifactType::Material;
    const auto material = BuildAssetThumbnailRequestForItem(root, item, 128u);
    ASSERT_TRUE(material.has_value());
    EXPECT_NE(material->previewRendererVersion.find("Test.StaticPreviewProvider"), std::string::npos);
    EXPECT_NE(BuildAssetThumbnailCacheKey(*mesh), BuildAssetThumbnailCacheKey(*material));
}

TEST(AssetThumbnailScriptPreviewTests, BrowserSkipsNonPreviewableAssetsBeforeCallingScriptProviders)
{
    using namespace NLS::Editor;
    ScopedScriptPreviewProvider scoped;
    AssetBrowserItem item;
    item.kind = AssetBrowserItemKind::GeneratedSubAsset;
    item.type = AssetBrowserItemType::Other;
    item.sourceAssetPath = "Assets/Thing.custom";
    item.projectRelativePath = "Assets/Thing.custom::clip";
    item.artifactType = NLS::Core::ArtifactType::AnimationClip;
    EXPECT_FALSE(CanGenerateAssetBrowserThumbnail(item));
    item.artifactType = NLS::Core::ArtifactType::Mesh;
    item.type = AssetBrowserItemType::Mesh;
    EXPECT_TRUE(CanGenerateAssetBrowserThumbnail(item));
    item.sourceAssetPath = "Assets/Thing.VFX";
    EXPECT_FALSE(CanGenerateAssetBrowserThumbnail(item));
    item.sourceAssetPath = "Assets/Thing.index";
    EXPECT_FALSE(CanGenerateAssetBrowserThumbnail(item));
}

TEST(AssetThumbnailScriptPreviewTests, BuilderRoutesCustomExtensionToScriptPreview)
{
    using namespace NLS::Editor;

    ScopedScriptPreviewProvider scoped;
    const auto root = std::filesystem::temp_directory_path() / "nullus-script-preview-builder";

    AssetBrowserItem item;
    item.displayName = "Thing.custom";
    item.projectRelativePath = "Assets/Thing.custom";
    item.sourceAssetPath = "Assets/Thing.custom";
    item.kind = AssetBrowserItemKind::SourceAsset;
    item.type = AssetBrowserItemType::Other;
    item.assetId = NLS::Core::AssetId(NLS::Guid::Parse("a1010101-0101-4101-8101-010101010101"));

    EXPECT_TRUE(CanGenerateAssetBrowserThumbnail(item));
    const auto request = BuildAssetThumbnailRequestForItem(root, item, 128u);
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(request->kind, AssetThumbnailKind::GenericPreview);
    EXPECT_NE(request->previewRendererVersion.find("Test.StaticPreviewProvider"), std::string::npos);
}

TEST(AssetThumbnailScriptPreviewTests, BrowserQueueInvokesProviderAndReopensThePersistedImage)
{
    using namespace NLS::Editor;

    ScriptPreviewProject project;
    ScopedScriptPreviewProvider scoped;
    AssetBrowserItem item;
    item.kind = AssetBrowserItemKind::SourceAsset;
    item.type = AssetBrowserItemType::Other;
    item.sourceAssetPath = "Assets/Thing.custom";
    item.projectRelativePath = item.sourceAssetPath;
    item.assetId = NLS::Core::AssetId(NLS::Guid::New());
    auto request = BuildAssetThumbnailRequestForItem(project.root, item, 128u);
    ASSERT_TRUE(request.has_value());
    request->priority = ThumbnailRequestPriority::Visible;
    ThumbnailRendererRegistry registry;
    registry.Register(AssetThumbnailKind::GenericPreview, std::make_shared<StaticPreviewThumbnailRenderer>());
    AssetThumbnailFeatureConfig config;
    config.explicitLanes = false;
    config.readbackRing = false;
    {
        AssetThumbnailService service(config);
        ASSERT_EQ(service.RequestAssetPreview(*request).status, AssetThumbnailServiceStatus::Pending);
        EXPECT_EQ(service.RequestAssetPreview(*request).status, AssetThumbnailServiceStatus::Pending);
        EXPECT_EQ(service.GetQueuedRequestCount(), 1u);
        EXPECT_FALSE(service.HasQueuedNonGpuThumbnailWork());
        ASSERT_FALSE(service.StartNextThumbnailGeneration());
        EXPECT_FALSE(service.GenerateNextThumbnail().has_value());
        const auto rendered = service.GenerateNextThumbnail(registry, false);
        ASSERT_TRUE(rendered.has_value());
        ASSERT_EQ(rendered->status, AssetThumbnailServiceStatus::Pending) << rendered->diagnostic;
        EXPECT_EQ(service.GetQueuedRequestCount(), 0u);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        auto completed = service.ConsumeCompletedThumbnail();
        while (!completed && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::yield();
            completed = service.ConsumeCompletedThumbnail();
        }
        ASSERT_TRUE(completed.has_value());
        ASSERT_EQ(completed->status, AssetThumbnailServiceStatus::Fresh) << completed->diagnostic;
    }

    AssetThumbnailService reopened(config);
    const auto cached = reopened.RequestAssetPreview(*request);
    ASSERT_EQ(cached.status, AssetThumbnailServiceStatus::Fresh) << cached.diagnostic;
    EXPECT_EQ(reopened.GetQueuedRequestCount(), 0u);
    ASSERT_TRUE(cached.cacheEntry.has_value());
    std::vector<uint8_t> bytes;
    ASSERT_TRUE(ReadAssetThumbnailPackEntryBlob(cached.cacheEntry->metadataPath, cached.cacheEntry->cacheKey, bytes));
    const NLS::Image image(bytes.data(), bytes.size(), false);
    ASSERT_EQ(image.GetWidth(), 2);
    ASSERT_EQ(image.GetHeight(), 2);
    ASSERT_GE(image.GetChannels(), 3);
    ASSERT_NE(image.GetData(), nullptr);
    EXPECT_EQ(image.GetData()[0], 255u);
    EXPECT_EQ(image.GetData()[1], 0u);
    EXPECT_EQ(image.GetData()[2], 0u);
}

TEST(AssetThumbnailScriptPreviewTests, SolidBlackProviderImageIsAcceptedForPersistence)
{
    using namespace NLS::Editor;

    ScriptPreviewProject project;
    ScopedScriptPreviewProvider scoped;
    ThumbnailRendererRegistry registry;
    registry.Register(AssetThumbnailKind::GenericPreview, std::make_shared<StaticPreviewThumbnailRenderer>());
    AssetThumbnailService service;
    const auto request = MakeScriptPreviewRequest(project.root, "Assets/Black.custom");
    ASSERT_EQ(service.RequestAssetPreview(request).status, AssetThumbnailServiceStatus::Pending);
    const auto result = service.GenerateNextThumbnail(registry, false);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->status, AssetThumbnailServiceStatus::Pending) << result->diagnostic;
    EXPECT_TRUE(service.HasInFlightRequest());
    EXPECT_EQ(service.GetQueuedRequestCount(), 0u);
}

TEST(AssetThumbnailScriptPreviewTests, ProviderRemovedWhileQueuedFallsBackWithoutStalling)
{
    using namespace NLS::Editor;

    ScriptPreviewProject project;
    ScopedScriptPreviewProvider scoped;
    ThumbnailRendererRegistry registry;
    registry.Register(AssetThumbnailKind::GenericPreview, std::make_shared<StaticPreviewThumbnailRenderer>());
    AssetThumbnailService service;
    const auto request = MakeScriptPreviewRequest(project.root, "Assets/Thing.custom");
    ASSERT_EQ(service.RequestAssetPreview(request).status, AssetThumbnailServiceStatus::Pending);
    EditorScriptHost::Get().ClearRegistrations();
    const auto result = service.GenerateNextThumbnail(registry, false);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->status, AssetThumbnailServiceStatus::Fallback);
    EXPECT_FALSE(result->fallbackIcon.empty());
    EXPECT_FALSE(service.IsLoadingAssetPreview(request));
    EXPECT_EQ(service.GetQueuedRequestCount(), 0u);
}
