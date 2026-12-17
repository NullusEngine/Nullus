#include <gtest/gtest.h>

#include "Assets/AssetThumbnailService.h"
#include "Assets/ThumbnailRendererRegistry.h"
#include "Guid.h"

#include <filesystem>
#include <fstream>
#include <memory>

namespace
{
using namespace NLS::Editor;

class ReadbackRenderer final : public IEditorThumbnailPreviewRenderer
{
public:
    explicit ReadbackRenderer(const bool independent)
        : m_independent(independent)
    {
    }

    bool Supports(const AssetThumbnailRequest& request) const override
    {
        return request.kind != AssetThumbnailKind::Icon;
    }

    bool SupportsAsynchronousReadbackPolling() const override
    {
        return m_independent;
    }

    EditorThumbnailPreviewResult Render(const AssetThumbnailRequest&) override
    {
        ++submissions;
        EditorThumbnailPreviewResult preview;
        preview.diagnostic = "thumbnail-gpu-preview-readback-pending";
        return preview;
    }

    std::vector<EditorThumbnailPreviewCompletedReadback> PollCompletedReadbacks(size_t) override
    {
        ++polls;
        return {};
    }

    void ReleaseCompletedPreviewResources(const AssetThumbnailRequest& request) override
    {
        ++releases;
        releasedRevision = request.requestRevision;
    }

    size_t submissions = 0;
    size_t polls = 0;
    size_t releases = 0;
    uint64_t releasedRevision = 0;

private:
    bool m_independent;
};

TEST(ThumbnailRendererRegistryTests, ResolvesPollingPolicyByKindWhenRenderersAreMixed)
{
    ThumbnailRendererRegistry registry;
    const auto gpu = std::make_shared<ReadbackRenderer>(true);
    const auto script = std::make_shared<ReadbackRenderer>(false);
    registry.Register(AssetThumbnailKind::MaterialSphere, gpu);
    registry.Register(AssetThumbnailKind::ModelPreview, gpu);
    registry.Register(AssetThumbnailKind::GenericPreview, script);

    EXPECT_TRUE(registry.SupportsAsynchronousReadbackPolling());
    EXPECT_TRUE(registry.SupportsAsynchronousReadbackPollingFor(AssetThumbnailKind::MaterialSphere));
    EXPECT_FALSE(registry.SupportsAsynchronousReadbackPollingFor(AssetThumbnailKind::GenericPreview));
    EXPECT_FALSE(registry.SupportsAsynchronousReadbackPollingFor(AssetThumbnailKind::PrefabPreview));

    registry.Register(AssetThumbnailKind::ModelPreview, script);
    EXPECT_FALSE(registry.SupportsAsynchronousReadbackPollingFor(AssetThumbnailKind::ModelPreview));
    registry.Unregister(AssetThumbnailKind::MaterialSphere);
    EXPECT_FALSE(registry.SupportsAsynchronousReadbackPolling());
}

TEST(ThumbnailRendererRegistryTests, SharedRendererIsPolledOnceAndReleasesOnlyItsOwnInputs)
{
    ThumbnailRendererRegistry registry;
    const auto owner = std::make_shared<ReadbackRenderer>(true);
    const auto other = std::make_shared<ReadbackRenderer>(true);
    registry.Register(AssetThumbnailKind::PrefabPreview, owner);
    registry.Register(AssetThumbnailKind::ModelPreview, owner);
    registry.Register(AssetThumbnailKind::MaterialSphere, other);

    registry.PollCompletedReadbacks(3u);
    EXPECT_EQ(owner->polls, 1u);
    EXPECT_EQ(other->polls, 1u);

    AssetThumbnailRequest request;
    request.kind = AssetThumbnailKind::PrefabPreview;
    request.requestRevision = 25u;
    registry.ReleaseCompletedPreviewResources(request);
    registry.Clear();
    registry.ReleaseCompletedPreviewResources(request);

    EXPECT_EQ(owner->releases, 1u);
    EXPECT_EQ(owner->releasedRevision, 25u);
    EXPECT_EQ(other->releases, 0u);
}

TEST(ThumbnailRendererRegistryTests, PendingFenceAllowsAnotherKindToSubmitAndRetry)
{
    const auto root = std::filesystem::current_path() / "tmp" / NLS::Guid::New().ToString();
    std::filesystem::create_directories(root / "Assets");

    AssetThumbnailRequest material;
    material.projectRoot = root;
    material.assetId = NLS::Core::AssetId(NLS::Guid::New());
    material.sourceAssetPath = "Assets/First.mat";
    material.kind = AssetThumbnailKind::MaterialSphere;
    material.previewRendererVersion = "registry-test";
    material.settingsFingerprint = "registry-test";
    material.priority = ThumbnailRequestPriority::Visible;
    auto mesh = material;
    mesh.assetId = NLS::Core::AssetId(NLS::Guid::New());
    mesh.kind = AssetThumbnailKind::ModelPreview;
    mesh.sourceAssetPath = "Assets/Second.fbx";
    mesh.artifactPath = "Library/Artifacts/Second.nmesh";
    mesh.subAssetKey = "mesh:Second";
    std::filesystem::create_directories((root / mesh.artifactPath).parent_path());
    std::ofstream(root / mesh.artifactPath, std::ios::binary).put('M');

    ThumbnailRendererRegistry registry;
    const auto asyncRenderer = std::make_shared<ReadbackRenderer>(true);
    const auto legacyRenderer = std::make_shared<ReadbackRenderer>(false);
    registry.Register(material.kind, asyncRenderer);
    registry.Register(mesh.kind, legacyRenderer);
    AssetThumbnailService service;
    EXPECT_EQ(service.GetThumbnail(material).status, AssetThumbnailServiceStatus::Pending);
    (void)service.GenerateNextThumbnail(registry);
    EXPECT_EQ(asyncRenderer->submissions, 1u);

    EXPECT_EQ(service.GetThumbnail(mesh).status, AssetThumbnailServiceStatus::Pending);
    (void)service.GenerateNextThumbnail(registry);
    EXPECT_EQ(legacyRenderer->submissions, 1u);
    (void)service.GenerateNextThumbnail(registry);
    EXPECT_EQ(legacyRenderer->submissions, 2u);
    EXPECT_EQ(asyncRenderer->submissions, 1u);
    service.Shutdown();
    std::filesystem::remove_all(root);
}
} // namespace
