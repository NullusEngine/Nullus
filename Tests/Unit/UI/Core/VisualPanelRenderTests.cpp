#include "UI/Core/VisualPanel.h"
#include "UI/Core/UIElement.h"

#include <gtest/gtest.h>

#include <memory>

namespace
{
using namespace NLS::UI;

TEST(VisualPanelRenderTests, LateReaderGetsLatestGeometryAndHeldReferenceTracksChanges)
{
    VisualPanel panel;
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "background");
    panel.SetRoot(std::move(root));
    const auto paint = [&](uint64_t id, float red)
    {
        panel.GetRoot()->SetBackgroundColor({red, 0.2f, 0.5f, 1.0f});
        panel.SetSettings({96.0f, 48.0f, 1.0f, id});
        UIDrawSnapshot frame;
        ASSERT_TRUE(panel.BuildFrame(frame));
    };

    paint(1u, 0.1f);
    paint(2u, 0.3f);
    const auto& tree = static_cast<const VisualPanel&>(panel).GetRenderTree();
    ASSERT_EQ(tree.GetCommandCount(), 1u);
    EXPECT_EQ(tree.GetFrameId(), 2u);
    EXPECT_FLOAT_EQ(tree.GetCommands().GetCommands().front().vertices.front().color[0], 0.3f);
    paint(3u, 0.7f);
    EXPECT_EQ(tree.GetFrameId(), 3u);
    EXPECT_FLOAT_EQ(tree.GetCommands().GetCommands().front().vertices.front().color[0], 0.7f);
}

TEST(VisualPanelRenderTests, BuildFrameProducesOwnedCommandsAndReusesUntilTheContentChanges)
{
    VisualPanel panel;
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->SetBackgroundColor({ 0.2f, 0.2f, 0.2f, 1.0f });
    UILayoutParams layout;
    layout.size = { 120.0f, 80.0f };
    root->SetLayout(layout);
    panel.SetRoot(std::move(root));
    panel.SetSettings({ 120.0f, 80.0f, 1.0f, 1u });

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));
    EXPECT_GE(panel.GetRenderTree().GetCommandCount(), 1u);
    EXPECT_EQ(panel.GetRenderTree().GetVersion(), 1u);
    EXPECT_GE(panel.GetRenderTree().GetDevice().GetPageCount(), 1u);

    UIDrawSnapshot secondSnapshot;
    ASSERT_TRUE(panel.BuildFrame(secondSnapshot));
    EXPECT_EQ(panel.GetRenderTree().GetVersion(), 1u);
    EXPECT_FALSE(panel.GetRenderTree().ProcessChanges());

    // A new frame id with identical geometry reuses the retained stream. Changing the geometry is what requires
    // a rebuild, so the test changes the root colour as well as the frame id.
    panel.SetSettings({ 120.0f, 80.0f, 1.0f, 2u });
    panel.GetRoot()->SetBackgroundColor({ 0.8f, 0.2f, 0.2f, 1.0f });
    UIDrawSnapshot thirdSnapshot;
    ASSERT_TRUE(panel.BuildFrame(thirdSnapshot));
    EXPECT_EQ(panel.GetRenderTree().GetVersion(), 2u);
}
}
