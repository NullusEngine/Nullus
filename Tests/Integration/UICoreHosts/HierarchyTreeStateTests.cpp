#include "Panels/HierarchyTreeState.h"

#include <gtest/gtest.h>

namespace NLS::Editor
{
TEST(HierarchyTreeStateTests, SearchAndExpansionPersist)
{
    HierarchyTreeState state;
    state.SetSearch("Cube");
    state.SetExpanded(42u, true);

    EXPECT_EQ(state.searchString, "Cube");
    EXPECT_TRUE(state.IsExpanded(42u));
}

TEST(HierarchyTreeStateTests, ShiftSelectionUsesVisibleDepthFirstRows)
{
    HierarchyTreeState state;
    const std::vector<uint64_t> rows {1u, 2u, 3u, 4u, 5u};
    const auto selection = state.SelectRange(rows, 4u, 2u);
    EXPECT_EQ(selection, (std::vector<uint64_t>{2u, 3u, 4u}));
}

TEST(HierarchyTreeStateTests, KeyboardMovementTracksLastClickedRow)
{
    HierarchyTreeState state;
    const std::vector<uint64_t> rows {10u, 20u, 30u};
    state.lastClickedId = 20u;

    EXPECT_TRUE(state.MoveSelection(rows, 1));
    EXPECT_EQ(state.lastClickedId, 30u);
    EXPECT_EQ(state.selectedIds, (std::vector<uint64_t>{30u}));
    EXPECT_TRUE(state.MoveSelection(rows, -100));
    EXPECT_EQ(state.lastClickedId, 10u);
}

TEST(HierarchyTreeStateTests, CollapsedBranchesDoNotContributeNavigableRows)
{
    HierarchyTreeState state;
    const std::vector<HierarchyTreeItem> objects {
        {101u, 0u, "Root", true}, {102u, 1u, "Child", true}, {103u, 2u, "Grandchild"},
        {104u, 1u, "Sibling"}, {105u, 0u, "Other root"}};
    state.SetExpanded(101u, true);

    const auto rows = state.ProjectRows(objects);
    ASSERT_EQ(rows.size(), 4u);
    EXPECT_EQ(rows[1].itemIndex, 1u);
    EXPECT_EQ(rows[1].depth, 1u);
    EXPECT_TRUE(rows[1].hasChildren);
    EXPECT_FALSE(rows[1].expanded);
    EXPECT_EQ(rows[2].itemIndex, 3u);
    EXPECT_EQ(rows[3].itemIndex, 4u);

    state.expandedIds.clear();
    const auto collapsed = state.ProjectRows(objects);
    ASSERT_EQ(collapsed.size(), 2u);
    EXPECT_EQ(collapsed[0].itemIndex, 0u);
    EXPECT_EQ(collapsed[1].itemIndex, 4u);
}

TEST(HierarchyTreeStateTests, SearchProjectsFlatResultsThroughCollapsedAncestors)
{
    HierarchyTreeState state;
    const std::vector<HierarchyTreeItem> objects {
        {1u, 0u, "Group", true}, {2u, 1u, "Zebra Camera"}, {3u, 1u, "Light"},
        {4u, 0u, "Alpha camera", true}, {5u, 1u, "Mesh"}};
    state.SetSearch("CAMERA");
    const auto matches = state.ProjectRows(objects);
    ASSERT_EQ(matches.size(), 2u);
    EXPECT_EQ(matches[0].itemIndex, 3u);
    EXPECT_EQ(matches[1].itemIndex, 1u);
    for (const auto& row : matches)
    {
        EXPECT_EQ(row.depth, 0u);
        EXPECT_FALSE(row.hasChildren);
    }
    EXPECT_TRUE(state.expandedIds.empty());
    state.SetSearch({});
    EXPECT_EQ(state.ProjectRows(objects).size(), 2u);
}

TEST(HierarchyTreeStateTests, SearchResultsSortNamesNaturally)
{
    HierarchyTreeState state;
    const std::vector<HierarchyTreeItem> objects {
        {10u, 0u, "Object 10"}, {2u, 0u, "Object 2"}, {1u, 0u, "Object 1"}};
    state.SetSearch("object");

    const auto rows = state.ProjectRows(objects);
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(objects[rows[0].itemIndex].name, "Object 1");
    EXPECT_EQ(objects[rows[1].itemIndex].name, "Object 2");
    EXPECT_EQ(objects[rows[2].itemIndex].name, "Object 10");
}

TEST(HierarchyTreeStateTests, TypeFiltersAndQuotedNameTermsCompose)
{
    HierarchyTreeState state;
    const std::vector<HierarchyTreeItem> objects {
        {1u, 0u, "New Enemy Camera", false, {"NLS::Engine::GameObject", "NLS::Engine::CameraComponent"}},
        {2u, 0u, "New Enemy Light", false, {"NLS::Engine::GameObject", "NLS::Engine::LightComponent"}},
        {3u, 0u, "New Player Camera", false, {"NLS::Engine::GameObject", "NLS::Engine::CameraComponent"}}};
    state.SetSearch("\"new enemy\" T:camera");

    const auto rows = state.ProjectRows(objects);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows.front().itemIndex, 0u);
    EXPECT_EQ(rows.front().depth, 0u);
    EXPECT_FALSE(rows.front().hasChildren);
}

TEST(HierarchyTreeStateTests, MultipleFreeTextTermsMustAllMatch)
{
    HierarchyTreeState state;
    const std::vector<HierarchyTreeItem> objects {
        {1u, 0u, "Directional Light"}, {2u, 0u, "Directional Camera"}, {3u, 0u, "Point Light"}};
    state.SetSearch("LIGHT, directional");

    const auto rows = state.ProjectRows(objects);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows.front().itemIndex, 0u);
}

TEST(HierarchyTreeStateTests, SceneHeadersKeepIndependentGroupsAndSearchResults)
{
    HierarchyTreeState state;
    std::vector<HierarchyTreeItem> items {
        {100u, 0u, "Scene A", true, {}, 100u, true, true},
        {1u, 1u, "Camera 10"}, {2u, 1u, "Camera 2"},
        {200u, 0u, "Scene B", true, {}, 200u, true, true},
        {3u, 1u, "Camera 1"}};

    const auto expanded = state.ProjectRows(items);
    ASSERT_EQ(expanded.size(), 5u);
    EXPECT_TRUE(items[expanded[0].itemIndex].isSceneHeader);
    EXPECT_TRUE(items[expanded[3].itemIndex].isSceneHeader);

    items[0].sceneExpanded = false;
    const auto collapsed = state.ProjectRows(items);
    ASSERT_EQ(collapsed.size(), 3u);
    EXPECT_EQ(collapsed[0].itemIndex, 0u);
    EXPECT_EQ(collapsed[1].itemIndex, 3u);
    EXPECT_EQ(collapsed[2].itemIndex, 4u);

    state.SetSearch("camera");
    const auto matches = state.ProjectRows(items);
    ASSERT_EQ(matches.size(), 5u);
    EXPECT_EQ(matches[0].itemIndex, 0u);
    EXPECT_EQ(matches[1].itemIndex, 2u);
    EXPECT_EQ(matches[2].itemIndex, 1u);
    EXPECT_EQ(matches[3].itemIndex, 3u);
    EXPECT_EQ(matches[4].itemIndex, 4u);
}

TEST(HierarchyTreeStateTests, NameModeTreatsFilterSyntaxAsLiteralText)
{
    HierarchyTreeState state;
    const std::vector<HierarchyTreeItem> objects {
        {1u, 0u, "t:Camera"}, {2u, 0u, "Camera"}};
    state.SetSearchMode(HierarchySearchMode::Name);
    state.SetSearch("t:Camera");

    const auto rows = state.ProjectRows(objects);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows.front().itemIndex, 0u);
}

TEST(HierarchyTreeStateTests, TypeModeImplicitlyFiltersByComponentType)
{
    HierarchyTreeState state;
    const std::vector<HierarchyTreeItem> objects {
        {1u, 0u, "Rig", false, {"NLS::Engine::GameObject", "NLS::Engine::CameraComponent"}},
        {2u, 0u, "Light", false, {"NLS::Engine::GameObject", "NLS::Engine::LightComponent"}}};
    state.SetSearchMode(HierarchySearchMode::Type);
    state.SetSearch("Camera");

    const auto rows = state.ProjectRows(objects);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows.front().itemIndex, 0u);
}

TEST(HierarchyTreeStateTests, FirstDownSelectsTheFirstVisibleRowWithFullIdentity)
{
    HierarchyTreeState state;
    constexpr uint64_t first = 0x200000001ull;
    EXPECT_EQ(state.OffsetIdentity({first, 0x300000001ull}, 1), first);
    EXPECT_EQ(state.lastClickedId, 0u);
}

TEST(HierarchyTreeStateTests, SelectAllAndClearSelectionRoundTrip)
{
    HierarchyTreeState state;
    const std::vector<uint64_t> rows {3u, 7u};
    state.SelectAll(rows);
    EXPECT_EQ(state.selectedIds, rows);
    EXPECT_EQ(state.lastClickedId, 3u);
    state.ClearSelection();
    EXPECT_TRUE(state.selectedIds.empty());
    EXPECT_EQ(state.lastClickedId, 0u);
}
}
