#include <gtest/gtest.h>

#include "Assets/AssetImportManager.h"

#include <mutex>
#include <vector>

namespace
{
using Manager = NLS::Core::AssetImportManager;

TEST(AssetImportManagerTests, NestedEditingCoalescesDuplicatesAndPreservesForcedImports)
{
    Manager manager;
    EXPECT_FALSE(manager.StopEditing());
    EXPECT_FALSE(manager.Postpone("Assets/a", false));
    manager.StartEditing();
    manager.StartEditing();
    ASSERT_TRUE(manager.Postpone("Assets/a", false));
    ASSERT_TRUE(manager.Postpone("Assets/a", true));
    ASSERT_TRUE(manager.Postpone("Assets/b", false));
    EXPECT_EQ(manager.QueuedCount(), 2u);
    ASSERT_TRUE(manager.StopEditing());
    EXPECT_TRUE(manager.DefersPublication());
    EXPECT_TRUE(manager.TakeDeferredImports().empty());
    ASSERT_TRUE(manager.StopEditing());
    const auto work = manager.TakeDeferredImports();
    ASSERT_EQ(work.size(), 2u);
    EXPECT_EQ(work.front().path, "Assets/a");
    EXPECT_TRUE(work.front().force);
    EXPECT_FALSE(work.back().force);
    EXPECT_FALSE(manager.DefersPublication());
}

TEST(AssetImportManagerTests, PublicationRetainsOnlyTheCurrentSourceDeltaAndRollsBackCallbacks)
{
    Manager manager;
    const auto id = NLS::Core::AssetId::New();
    Manager::Publication first;
    first.write = true;
    first.manifest.sourceAssetId = id;
    first.manifest.targetPlatform = "editor";
    first.manifest.primarySubAssetKey = "old";
    manager.BeginBatch();
    ASSERT_TRUE(manager.Stage("catalog", {1, "project"}, {first}));
    int callbacks = 0;
    manager.AfterPublication([&]
                             { ++callbacks; });
    const auto nested = manager.Prepare();
    auto second = first;
    second.manifest.primarySubAssetKey = "new";
    ASSERT_TRUE(manager.Stage("catalog", {1, "project"}, {second}));
    EXPECT_FALSE(manager.Stage("catalog", {2, "project"}, {first}));
    EXPECT_FALSE(manager.Stage("catalog", {1, "other"}, {first}));
    manager.AfterPublication([&]
                             { callbacks += 10; });
    EXPECT_FALSE(manager.EndBatch());
    EXPECT_FALSE(manager.FinishPrepared(NLS::Guid::New(), true));
    ASSERT_TRUE(manager.FinishPrepared(nested, false));
    EXPECT_TRUE(manager.TakeBatches().empty());
    ASSERT_TRUE(manager.EndBatch());
    const auto batches = manager.TakeBatches();
    ASSERT_EQ(batches.at("catalog").sources.size(), 1u);
    EXPECT_EQ(batches.at("catalog").sources.front().manifest.primarySubAssetKey, "old");
    manager.FinishPublication(true);
    EXPECT_EQ(callbacks, 1);
    EXPECT_TRUE(manager.PendingManifests("catalog").empty());
}

TEST(AssetImportManagerTests, ScriptPhasePrecedesAllBatchesAndDuplicatesRunOnce)
{
    std::vector<std::string> paths{"last", "code", "a", "b", "c", "d", "e", "f", "g", "h", "code"};
    std::vector<std::vector<std::string>> batches;
    std::mutex mutex;
    size_t checks = 0;
    Manager::Operations ops;
    ops.categorize = [](const std::string& path)
    {
        return Manager::Category{path == "code", path == "last" ? 10 : 1};
    };
    ops.isCurrent = [&]
    { ++checks; return true; };
    ops.refresh = []
    { return false; };
    ops.beginBatch = [&]
    { batches.emplace_back(); };
    ops.importOne = [&](const std::string& path)
    {
        const std::lock_guard lock(mutex);
        batches.back().push_back(path);
        return true;
    };
    ops.endBatch = []
    { return true; };
    EXPECT_EQ(Manager::Run(paths, ops), Manager::Result::Succeeded);
    ASSERT_EQ(batches.size(), 3u);
    EXPECT_EQ(batches.front(), std::vector<std::string>{"code"});
    EXPECT_EQ(batches[1].size(), 8u);
    EXPECT_EQ(batches.back(), std::vector<std::string>{"last"});
    EXPECT_EQ(checks, 3u);
}

TEST(AssetImportManagerTests, CatalogChangesRestartClassificationBeforePostprocessing)
{
    const std::vector<std::string> paths{"texture", "code"};
    size_t checks = 0;
    size_t refreshes = 0;
    size_t classified = 0;
    std::vector<std::string> imported;
    Manager::Operations ops;
    ops.categorize = [&](const std::string& path)
    {
        ++classified;
        return Manager::Category{path == "code", 0};
    };
    ops.isCurrent = [&]
    { return ++checks != 2u; };
    ops.refresh = [&]
    { ++refreshes; return true; };
    ops.beginBatch = [] {};
    ops.importOne = [&](const std::string& path)
    {
        imported.push_back(path);
        return true;
    };
    ops.endBatch = []
    { return true; };
    EXPECT_EQ(Manager::Run(paths, ops), Manager::Result::Succeeded);
    EXPECT_EQ(refreshes, 1u);
    EXPECT_EQ(classified, 4u);
    EXPECT_EQ(imported, (std::vector<std::string>{"code", "code", "texture"}));
}

TEST(AssetImportManagerTests, RepeatedChangesAndFailedPublicationStopThePass)
{
    const std::vector<std::string> paths{"one"};
    size_t refreshes = 0;
    size_t opened = 0;
    size_t closed = 0;
    Manager::Operations ops;
    ops.categorize = [](const std::string&)
    { return Manager::Category{}; };
    ops.isCurrent = []
    { return false; };
    ops.refresh = [&]
    { ++refreshes; return true; };
    ops.beginBatch = [&]
    { ++opened; };
    ops.importOne = [](const std::string&)
    { return true; };
    ops.endBatch = [&]
    { ++closed; return false; };
    EXPECT_EQ(Manager::Run(paths, ops), Manager::Result::CatalogConflict);
    EXPECT_EQ(refreshes, 2u);
    EXPECT_EQ(opened, 0u);
    ops.isCurrent = []
    { return true; };
    EXPECT_EQ(Manager::Run(paths, ops), Manager::Result::Failed);
    EXPECT_EQ(opened, 1u);
    EXPECT_EQ(closed, opened);
}
} // namespace
