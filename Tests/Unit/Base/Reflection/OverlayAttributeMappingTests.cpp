#include "Overlays/Overlay.h"

#include <gtest/gtest.h>

using namespace NLS;
using namespace NLS::Editor;

TEST(OverlayAttributeMappingTests, AttributeDockZoneValuesMapToEditorDocks)
{
    EXPECT_EQ(OverlayDockFromAttribute(0), SceneViewOverlayDock::LeftToolbar);
    EXPECT_EQ(OverlayDockFromAttribute(1), SceneViewOverlayDock::RightToolbar);
    EXPECT_EQ(OverlayDockFromAttribute(2), SceneViewOverlayDock::TopToolbar);
    EXPECT_EQ(OverlayDockFromAttribute(3), SceneViewOverlayDock::BottomToolbar);
    EXPECT_EQ(OverlayDockFromAttribute(4), SceneViewOverlayDock::LeftColumn);
    EXPECT_EQ(OverlayDockFromAttribute(5), SceneViewOverlayDock::RightColumn);
    EXPECT_EQ(OverlayDockFromAttribute(6), SceneViewOverlayDock::Floating);
    EXPECT_EQ(OverlayDockFromAttribute(7), SceneViewOverlayDock::LeftDynamicPanel);
    EXPECT_EQ(OverlayDockFromAttribute(8), SceneViewOverlayDock::RightDynamicPanel);
}

TEST(OverlayAttributeMappingTests, AttributeLayoutValuesMapToEditorLayouts)
{
    EXPECT_EQ(OverlayLayoutFromAttribute(1), SceneViewOverlayLayoutMode::HorizontalToolbar);
    EXPECT_EQ(OverlayLayoutFromAttribute(2), SceneViewOverlayLayoutMode::VerticalToolbar);
    EXPECT_EQ(OverlayLayoutFromAttribute(4), SceneViewOverlayLayoutMode::Panel);
    EXPECT_EQ(OverlayLayoutFromAttribute(7), SceneViewOverlayLayoutMode::Panel);
}

TEST(OverlayAttributeMappingTests, MissingAttributeKeepsTheOverlaySpecificDescriptor)
{
    const OverlayDescriptor specific{
        .id = "camera-preview",
        .displayName = "Camera Preview",
        .collapsedLabel = "Camera",
        .preferredSize = {250.0f, 180.0f},
        .headerHeight = 20.0f,
        .drawFrame = true,
        .resizable = true};
    const auto descriptor = MakeOverlayDescriptor(nullptr, specific);
    EXPECT_EQ(descriptor.id, "camera-preview");
    EXPECT_EQ(descriptor.displayName, "Camera Preview");
    EXPECT_FLOAT_EQ(descriptor.preferredSize.x, 250.0f);
    EXPECT_FLOAT_EQ(descriptor.preferredSize.y, 180.0f);
    EXPECT_FLOAT_EQ(descriptor.headerHeight, 20.0f);
    EXPECT_TRUE(descriptor.drawFrame);
    EXPECT_TRUE(descriptor.resizable);
}
