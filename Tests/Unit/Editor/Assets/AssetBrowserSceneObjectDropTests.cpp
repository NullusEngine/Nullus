#include <gtest/gtest.h>

#include "Panels/AssetBrowser.h"

namespace NLS::Tests
{
namespace
{
// The drop decision is what the browser reports while a Hierarchy object hovers a project folder.
// Refusing early is what keeps a connected instance from being silently forked into a second
// source Prefab, so each refusal reason must be independent.
bool CanDrop(bool undo, bool connected, bool scope)
{
    return NLS::Editor::CanSaveHierarchyObjectAsNewPrefab(undo, connected, scope);
}
} // namespace

TEST(AssetBrowserSceneObjectDropTests, UnconnectedObjectWithScopeCanBecomeAPrefab)
{
    EXPECT_TRUE(CanDrop(true, false, true));
}

TEST(AssetBrowserSceneObjectDropTests, MissingUndoContextRefusesTheDrop)
{
    EXPECT_FALSE(CanDrop(false, false, true));
}

// An object already connected to a Prefab owns a source asset. Saving it as a new Prefab would
// fork the instance, so the drop must be refused instead of renamed.
TEST(AssetBrowserSceneObjectDropTests, ConnectedPrefabInstanceRefusesTheDrop)
{
    EXPECT_FALSE(CanDrop(true, true, true));
}

TEST(AssetBrowserSceneObjectDropTests, ObjectWithoutStableSceneScopeRefusesTheDrop)
{
    EXPECT_FALSE(CanDrop(true, false, false));
}
} // namespace NLS::Tests
