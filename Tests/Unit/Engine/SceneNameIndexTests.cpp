#include <gtest/gtest.h>

#include "Engine/GameObject.h"
#include "Engine/SceneSystem/Scene.h"


using namespace NLS::Engine;
namespace NLS::Tests
{
// Name lookup used to scan the scene linearly. It now goes through an index that
// is rebuilt lazily, so the two things that can silently break it are a rename
// that does not mark it dirty and a destroyed object that stays discoverable.
TEST(SceneNameIndexTests, FindsByCurrentNameAfterRename)
{
    Scene scene;
    auto& object = scene.CreateGameObject("Original");

    EXPECT_EQ(scene.FindGameObjectByName("Original"), &object);
    EXPECT_EQ(scene.FindGameObjectByName("Renamed"), nullptr);

    object.SetName("Renamed");

    EXPECT_EQ(scene.FindGameObjectByName("Renamed"), &object);
    EXPECT_EQ(scene.FindGameObjectByName("Original"), nullptr)
        << "a rename must retire the old name";
}

TEST(SceneNameIndexTests, ReturnsEveryObjectSharingAName)
{
    Scene scene;
    auto& first = scene.CreateGameObject("Twin");
    auto& second = scene.CreateGameObject("Twin");
    ASSERT_NE(&first, &second);

    // The singular lookup returns the earliest match, as the linear scan did.
    EXPECT_EQ(scene.FindGameObjectByName("Twin"), &first);

    const auto all = scene.FindGameObjectsByName("Twin");
    ASSERT_EQ(all.size(), 2u);
    EXPECT_EQ(&all[0].get(), &first);
    EXPECT_EQ(&all[1].get(), &second);
}

TEST(SceneNameIndexTests, DestroyedObjectsAreNotFoundByName)
{
    Scene scene;
    auto& doomed = scene.CreateGameObject("Doomed");
    ASSERT_EQ(scene.FindGameObjectByName("Doomed"), &doomed);

    // Marked for destruction but not collected yet: the index must already
    // stop offering it, matching what a caller can safely use.
    doomed.MarkAsDestroy();

    EXPECT_EQ(scene.FindGameObjectByName("Doomed"), nullptr);
}

TEST(SceneNameIndexTests, IndexReleasesTheNameWhenTheObjectIsCollected)
{
    Scene scene;
    auto& doomed = scene.CreateGameObject("Doomed");
    doomed.MarkAsDestroy();
    scene.CollectGarbages();

    auto& replacement = scene.CreateGameObject("Doomed");
    EXPECT_EQ(scene.FindGameObjectByName("Doomed"), &replacement)
        << "the name has to become available again once the old owner is gone";
}
} // namespace NLS::Tests
