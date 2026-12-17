#include <gtest/gtest.h>

#include "Assets/ArtifactWriter.h"
#include "Assets/SerializedFile.h"

#include <filesystem>
#include <iostream>
#include <fstream>
#include <iterator>
#include <string>

namespace
{
namespace fs = std::filesystem;
using namespace NLS::Core;

class ScopedTree
{
public:
    ScopedTree()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_artifact_rollback_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        fs::create_directories(m_root);
    }

    ~ScopedTree()
    {
        std::error_code ignored;
        fs::remove_all(m_root, ignored);
    }

    ScopedTree(const ScopedTree&) = delete;
    ScopedTree& operator=(const ScopedTree&) = delete;

    [[nodiscard]] const fs::path& Root() const { return m_root; }

private:
    fs::path m_root;
};

/// Cancels only from the Nth query onward, so the first publish completes and there is something to roll back.
class DelayedCancellation final : public IArtifactWriteCancellation
{
public:
    explicit DelayedCancellation(const int allowFirst) : m_remaining(allowFirst) {}

    bool IsCancellationRequested() const override
    {
        if (m_remaining > 0)
        {
            --m_remaining;
            return false;
        }
        return true;
    }

    [[nodiscard]] int QueriesSoFar() const { return m_queries; }

private:
    mutable int m_remaining;
    mutable int m_queries = 0;
};

ArtifactWriteRequest MakeRequest(const std::string& tag)
{
    ArtifactWriteRequest request;
    // sourceAssetId is REQUIRED. Without it the container serializer refuses the payload and the writer
    // reports artifact-container-write-failed -- which a bare committed==false does not reveal. The
    // diagnostics vector carries the reason, and that is how this was found.
    request.sourceAssetId = AssetId::New();
    request.importerId = "rollback-test";
    request.importerVersion = 1u;
    request.targetPlatform = "win64";

    ArtifactPayload payload;
    payload.subAssetKey = tag;
    // A concrete type, not Unknown: the container schema name and version are derived from ArtifactType,
    // and Unknown has no serialisable schema.
    payload.artifactType = ArtifactType::Texture;
    payload.loaderId = "test-loader";
    payload.relativePath = fs::path(tag) / "artifact.bin";
    payload.payload = { 1u, 2u, 3u, static_cast<uint8_t>(tag.size()) };
    request.artifacts.push_back(payload);
    request.primarySubAssetKey = tag;
    return request;
}
} // namespace

TEST(ArtifactRollbackTests, ACancelledSecondWriteLeavesTheFirstArtifactIntact)
{
    // The assertion the old error.clear() could defeat: after a rollback, the previous published artifact must
    // still be there. A rollback that silently failed would leave nothing while reporting a clean unwind.
    ScopedTree tree;
    const fs::path stagingRoot = tree.Root() / "staging";
    const fs::path committedRoot = tree.Root() / "committed";

    ArtifactWriter writer(stagingRoot, committedRoot);

    // ---- first write succeeds with no cancellation at all
    const ArtifactWriteResult first = writer.WriteAndCommit(MakeRequest("first"), nullptr, nullptr);
    // "committed == false" assertion says nothing about it.
    for (const auto& diagnostic : first.diagnostics)
    {
        std::cerr << "DIAG " << diagnostic.code << ": " << diagnostic.message
                  << " [" << diagnostic.path.string() << "]\n";
    }
    ASSERT_TRUE(first.committed) << "the setup publish must succeed, or there is nothing to roll back";
    ASSERT_TRUE(fs::exists(committedRoot)) << "the first publish produced no committed root";

    const auto artifactCountAfterFirst =
        std::distance(fs::recursive_directory_iterator(committedRoot),
            fs::recursive_directory_iterator());
    ASSERT_GT(artifactCountAfterFirst, 0) << "the first publish committed no files";

    // ---- second write is cancelled, so its commit plans unwind
    DelayedCancellation cancellation(1);
    const ArtifactWriteResult second =
        writer.WriteAndCommit(MakeRequest("second"), nullptr, &cancellation);

    EXPECT_FALSE(second.committed)
        << "a cancelled write must not report success";

    // The first artifact must still be present and readable. Counting is the coarse check; the root existing at
    // all is the one the old code could violate by moving the previous artifact aside and failing to restore it.
    ASSERT_TRUE(fs::exists(committedRoot))
        << "the committed root vanished across the rollback -- the previous artifact was not restored";

    const auto artifactCountAfterCancel =
        std::distance(fs::recursive_directory_iterator(committedRoot),
            fs::recursive_directory_iterator());
    EXPECT_GE(artifactCountAfterCancel, 1)
        << "the rollback left no artifact behind, so the previous publish was lost";
}

TEST(ArtifactRollbackTests, ANonCancelledWriteOverAnExistingArtifactSucceeds)
{
    // A positive control: the rollback assertions must not be satisfiable by an implementation that refuses
    // everything. A second, uncancelled write over the first must commit.
    ScopedTree tree;
    const fs::path stagingRoot = tree.Root() / "staging";
    const fs::path committedRoot = tree.Root() / "committed";

    ArtifactWriter writer(stagingRoot, committedRoot);

    const ArtifactWriteResult first = writer.WriteAndCommit(MakeRequest("first"), nullptr, nullptr);
    for (const auto& diagnostic : first.diagnostics)
        std::cerr << "DIAG " << diagnostic.code << ": " << diagnostic.message << "\n";
    ASSERT_TRUE(first.committed);

    const ArtifactWriteResult second = writer.WriteAndCommit(MakeRequest("replacement"), nullptr, nullptr);
    EXPECT_TRUE(second.committed)
        << "an uncancelled write over an existing artifact must commit";

    ASSERT_TRUE(fs::exists(committedRoot));
}

TEST(ArtifactRollbackTests, LongStagingRootPublishesAndRepairsContentAddressedArtifacts)
{
    ScopedTree tree;
    ASSERT_LT(tree.Root().native().size(), 216u);
    const fs::path stagingRoot = tree.Root() / std::string(216u - tree.Root().native().size(), 's');
    const fs::path committedRoot = tree.Root() / "committed";
    auto request = MakeRequest("first");
    request.artifacts.push_back(MakeRequest("second").artifacts.front());

    const auto originalStagingPath = stagingRoot /
        BuildContentAddressedArtifactRelativePath(request, request.artifacts.front());
    ASSERT_GT(originalStagingPath.native().size(), 259u);

    ArtifactWriter writer(stagingRoot, committedRoot);
    const auto first = writer.WriteAndCommit(request, nullptr);
    if (!first.committed && !first.diagnostics.empty())
        ADD_FAILURE() << first.diagnostics.front().code << ": " << first.diagnostics.front().message
            << " [" << first.diagnostics.front().path.string() << "]";
    ASSERT_TRUE(first.committed);
    ASSERT_EQ(first.manifest.subAssets.size(), request.artifacts.size());

    const auto verifyPayloads = [&](const ArtifactManifest& manifest)
    {
        ASSERT_EQ(manifest.subAssets.size(), request.artifacts.size());
        for (size_t index = 0; index < request.artifacts.size(); ++index)
        {
            SCOPED_TRACE(request.artifacts[index].subAssetKey);
            const auto path = committedRoot / manifest.subAssets[index].artifactPath;
            std::ifstream input(path, std::ios::binary);
            ASSERT_TRUE(input.is_open()) << path.string();
            const std::vector<uint8_t> bytes(
                (std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            const auto container = ReadSerializedFile(
                bytes, ArtifactType::Texture, ArtifactSchemaVersion(ArtifactType::Texture));
            ASSERT_TRUE(container.has_value());
            EXPECT_EQ(container->payload, request.artifacts[index].payload);
        }
    };
    verifyPayloads(first.manifest);

    // Replacing a corrupt existing blob exercises the backup path as well as staging.
    const auto firstArtifactPath = committedRoot / first.manifest.subAssets.front().artifactPath;
    {
        std::ofstream corrupt(firstArtifactPath, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(corrupt.is_open());
        corrupt << "corrupt";
    }
    const auto repaired = writer.WriteAndCommit(request, &first.manifest);
    if (!repaired.committed && !repaired.diagnostics.empty())
        ADD_FAILURE() << repaired.diagnostics.front().code << ": " << repaired.diagnostics.front().message
            << " [" << repaired.diagnostics.front().path.string() << "]";
    ASSERT_TRUE(repaired.committed);
    verifyPayloads(repaired.manifest);
    EXPECT_EQ(first.manifest.subAssets.front().artifactPath, repaired.manifest.subAssets.front().artifactPath);
}

TEST(ArtifactRollbackTests, ACancellationBeforeAnyPublishDoesNotCreateACommittedRoot)
{
    // Cancelling on the FIRST query means nothing was ever published, so the rollback has nothing to restore.
    // This pins down that the rollback is a no-op rather than a destructive operation on an empty state.
    ScopedTree tree;
    const fs::path stagingRoot = tree.Root() / "staging";
    const fs::path committedRoot = tree.Root() / "committed";

    ArtifactWriter writer(stagingRoot, committedRoot);

    DelayedCancellation cancellation(0);
    const ArtifactWriteResult result = writer.WriteAndCommit(MakeRequest("never"), nullptr, &cancellation);

    EXPECT_FALSE(result.committed);
    EXPECT_FALSE(fs::exists(committedRoot) && !fs::is_empty(committedRoot))
        << "a cancelled-from-the-start write must not leave partial content in the committed root";
}
