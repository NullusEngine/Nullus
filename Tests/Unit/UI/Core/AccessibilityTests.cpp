#include "UI/Accessibility/UIAccessibilityTree.h"
#include "UI/Core/UIElement.h"
#include "UI/Accessibility/VisualTreeAccessibilityUpdater.h"
#include "UI/Accessibility/AccessibilityBridgeHost.h"

#include <gtest/gtest.h>

#include <memory>

namespace
{
using namespace NLS::UI;

TEST(AccessibilityTreeTests, BuildsFlatParentLinkedSnapshot)
{
    UIElement root(UIElementType::Panel, "root");
    root.SetAccessibilityRole(UIAccessibilityRole::Group);
    root.SetAccessibilityLabel("Root");

    auto button = std::make_unique<UIElement>(UIElementType::Button, "button");
    button->SetAccessibilityRole(UIAccessibilityRole::Button);
    button->SetAccessibilityLabel("OK");
    auto* buttonRaw = button.get();

    auto hidden = std::make_unique<UIElement>(UIElementType::Panel, "hidden");
    hidden->SetVisible(false);
    hidden->SetAccessibilityRole(UIAccessibilityRole::Panel);
    hidden->SetAccessibilityLabel("Hidden");

    root.AddChild(std::move(button));
    root.AddChild(std::move(hidden));

    UIAccessibilityTree tree;
    tree.Build(root);
    EXPECT_EQ(tree.GetNodeCount(), 2u);
    ASSERT_NE(tree.GetNode(0), nullptr);
    EXPECT_EQ(tree.GetNode(0)->role, UIAccessibilityRole::Group);
    ASSERT_NE(tree.GetNode(1), nullptr);
    EXPECT_EQ(tree.GetNode(1)->element, buttonRaw);
    EXPECT_EQ(tree.GetNode(1)->parent, 0u);
    ASSERT_EQ(tree.GetNode(0)->children.size(), 1u);
}

TEST(AccessibilityTreeTests, UnlabelledParentsDoNotBreakTheChain)
{
    UIElement root(UIElementType::Panel, "root");
    root.SetAccessibilityRole(UIAccessibilityRole::Group);
    auto wrapper = std::make_unique<UIElement>(UIElementType::Panel, "wrapper");
    auto field = std::make_unique<UIElement>(UIElementType::TextField, "field");
    field->SetAccessibilityRole(UIAccessibilityRole::TextField);
    field->SetAccessibilityLabel("Name");
    wrapper->AddChild(std::move(field));
    root.AddChild(std::move(wrapper));

    UIAccessibilityTree tree;
    tree.Build(root);
    ASSERT_EQ(tree.GetNodeCount(), 2u);
    EXPECT_EQ(tree.GetNode(1)->parent, 0u);
    EXPECT_EQ(tree.GetNode(0)->children.size(), 1u);
}
}

TEST(AccessibilityTreeTests, UpdaterRebuildsOnlyWhenDirty)
{
    UIElement root(UIElementType::Panel, "root");
    root.SetAccessibilityRole(UIAccessibilityRole::Group);
    root.SetAccessibilityLabel("Root");
    VisualTreeAccessibilityUpdater updater;
    EXPECT_TRUE(updater.Update(root));
    EXPECT_EQ(updater.GetVersion(), 1u);
    EXPECT_FALSE(updater.Update(root));

    updater.SetFocused(&root);
    EXPECT_TRUE(updater.IsDirty());
    EXPECT_TRUE(updater.Update(root));
    EXPECT_EQ(updater.GetVersion(), 2u);
    EXPECT_EQ(updater.GetFocused(), &root);
    EXPECT_EQ(updater.GetTree().GetNodeCount(), 1u);
}

namespace
{
struct RecordingAccessibilityBridge final : IAccessibilityBridge
{
    int treeUpdates = 0;
    int focusUpdates = 0;
    UIElement* lastFocused = nullptr;

    void OnTreeUpdated(const UIAccessibilityTree&) override { ++treeUpdates; }
    void OnFocusChanged(UIElement* value) override { ++focusUpdates; lastFocused = value; }
};
}

TEST(AccessibilityTreeTests, BridgeHostForwardsOnlyRealChanges)
{
    UIElement root(UIElementType::Panel, "root");
    root.SetAccessibilityRole(UIAccessibilityRole::Group);
    root.SetAccessibilityLabel("Root");
    auto button = std::make_unique<UIElement>(UIElementType::Button, "button");
    button->SetAccessibilityRole(UIAccessibilityRole::Button);
    button->SetAccessibilityLabel("OK");
    auto* buttonRaw = button.get();
    root.AddChild(std::move(button));

    RecordingAccessibilityBridge bridge;
    AccessibilityBridgeHost host;
    host.SetBridge(&bridge);

    EXPECT_TRUE(host.Sync(root, nullptr));
    EXPECT_EQ(bridge.treeUpdates, 1);
    EXPECT_EQ(bridge.focusUpdates, 0);

    EXPECT_FALSE(host.Sync(root, nullptr));
    EXPECT_TRUE(host.Sync(root, buttonRaw));
    EXPECT_EQ(bridge.focusUpdates, 1);
    EXPECT_EQ(bridge.lastFocused, buttonRaw);
    EXPECT_EQ(bridge.treeUpdates, 2);
}
