#include <gtest/gtest.h>

#include "Panels/AssetBrowser.h"
#include "Assets/PrefabEditorWorkflow.h"

namespace NLS::Tests
{
using NLS::Editor::CanSaveHierarchyObjectAsNewPrefab;

TEST(AssetBrowserSceneObjectDropTests, UnconnectedObjectWithScopeCanBecomeAPrefab)
{
    EXPECT_TRUE(CanSaveHierarchyObjectAsNewPrefab(true, nullptr, true));
}

TEST(AssetBrowserSceneObjectDropTests, MissingUndoContextRefusesTheDrop)
{
    EXPECT_FALSE(CanSaveHierarchyObjectAsNewPrefab(false, nullptr, true));
}

TEST(AssetBrowserSceneObjectDropTests, ConnectedPrefabInstanceRefusesTheDrop)
{
    NLS::Editor::PrefabInstanceRecord instance;
    instance.prefabAssetId = NLS::Core::AssetId::New();
    EXPECT_FALSE(CanSaveHierarchyObjectAsNewPrefab(true, &instance, true));
}

TEST(AssetBrowserSceneObjectDropTests, UnpackedRootRetainedForUndoCanBecomeANewPrefab)
{
    NLS::Editor::PrefabInstanceRecord instance;
    instance.unpacked = true;
    EXPECT_TRUE(CanSaveHierarchyObjectAsNewPrefab(true, &instance, true));
}

TEST(AssetBrowserSceneObjectDropTests, DisconnectedRecordWithoutSourceIdentityCanBecomeANewPrefab)
{
    NLS::Editor::PrefabInstanceRecord instance;
    EXPECT_TRUE(CanSaveHierarchyObjectAsNewPrefab(true, &instance, true));
}

TEST(AssetBrowserSceneObjectDropTests, ObjectWithoutStableSceneScopeRefusesTheDrop)
{
    EXPECT_FALSE(CanSaveHierarchyObjectAsNewPrefab(true, nullptr, false));
}
} // namespace NLS::Tests
