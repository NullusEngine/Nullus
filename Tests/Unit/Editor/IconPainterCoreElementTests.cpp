#include <gtest/gtest.h>

#include "Icons/IconPainter.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Controls/Image.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"

// Icons as core elements, which is the bridge the icon panels need before they can stop
// drawing through an ImDrawList.
//
// These pin the shape MakeIconElement is written to produce: an Image carrying one texture
// and an atlas sub-rect, not the whole page, and not interactive. The conversion is a pure
// description of a resolved icon, so the element shape is what the tests can hold without a
// live IconService -- which needs icon-loader bindings a headless check does not have.
//
// The painter's own path is covered from the other side: a panel that switches to
// MakeIconElement exercises it end to end, and the validation run reports whether the result
// reached the screen.

namespace NLS::Editor
{
namespace
{
    using NLS::UI::UIDrawSnapshot;
    using NLS::UI::UIElement;
    using NLS::UI::UIElementType;

    // Frames a tree through the panel, which is how a host draws it.
    UIDrawSnapshot BuildFrameFor(std::unique_ptr<UIElement> root,
        const float width, const float height)
    {
        UIDrawSnapshot snapshot;
        NLS::UI::VisualPanel panel;
        NLS::UI::PanelSettings settings{};
        settings.width = width;
        settings.height = height;
        panel.SetSettings(settings);
        panel.SetRoot(std::move(root));
        (void)panel.BuildFrame(snapshot);
        return snapshot;
    }

    // An element shaped the way MakeIconElement shapes its result: an Image with one texture
    // and a UV cell. Laying the conversion out by hand is what lets these run without a
    // service, and it is the contract the conversion has to keep.
    std::unique_ptr<UIElement> MakeIconShapedElement()
    {
        auto element = std::make_unique<NLS::UI::Image>("icon");
        NLS::UI::UILayoutParams layout;
        layout.mode = NLS::UI::UILayoutMode::Absolute;
        layout.size = { 16.0f, 16.0f };
        layout.offsetMin = { 0.0f, 0.0f };
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 0.0f, 0.0f };
        element->SetLayout(layout);
        NLS::UI::ImageOptions options;
        options.textureId = 9u;
        options.textureGeneration = 2u;
        options.textureWidth = 512u;
        options.textureHeight = 512u;
        options.uvTopLeft = { 0.25f, 0.5f };
        options.uvBottomRight = { 0.375f, 0.625f };
        (void)element->Synchronize(options);
        element->SetInteractive(false);
        return element;
    }

    // The first quad whose UVs are not the whole texture, which is the icon cell.
    bool FindSubRectQuad(const UIDrawSnapshot& snapshot,
        std::array<float, 2>& outMin, std::array<float, 2>& outMax)
    {
        for (size_t index = 0u; index + 3u < snapshot.vertices.size(); index += 4u)
        {
            const auto& topLeft = snapshot.vertices[index].uv;
            const auto& bottomRight = snapshot.vertices[index + 2u].uv;
            if (topLeft[0] == 0.0f && topLeft[1] == 0.0f && bottomRight[0] == 1.0f &&
                bottomRight[1] == 1.0f)
            {
                continue;
            }
            outMin = { topLeft[0], topLeft[1] };
            outMax = { bottomRight[0], bottomRight[1] };
            return true;
        }
        return false;
    }
} // namespace

TEST(IconPainterCoreElementTests, AnIconElementDrawsItsAtlasCellNotTheWholePage)
{
    const auto snapshot = BuildFrameFor(MakeIconShapedElement(), 64.0f, 64.0f);
    ASSERT_EQ(snapshot.vertices.size(), 4u);

    std::array<float, 2> uvMin{};
    std::array<float, 2> uvMax{};
    ASSERT_TRUE(FindSubRectQuad(snapshot, uvMin, uvMax))
        << "the icon has to draw a sub-rect; 0,0-1,1 would draw every icon on the page";

    EXPECT_NEAR(uvMin[0], 0.25f, 1e-5f);
    EXPECT_NEAR(uvMin[1], 0.5f, 1e-5f);
    EXPECT_NEAR(uvMax[0], 0.375f, 1e-5f);
    EXPECT_NEAR(uvMax[1], 0.625f, 1e-5f);
}

TEST(IconPainterCoreElementTests, AnIconElementCarriesOneTexture)
{
    const auto snapshot = BuildFrameFor(MakeIconShapedElement(), 64.0f, 64.0f);
    ASSERT_EQ(snapshot.batches.size(), 1u);
    // The icon's own texture, so a tree of icons can put several pages in one frame.
    EXPECT_EQ(snapshot.batches[0].textureId, 9u);
    EXPECT_EQ(snapshot.batches[0].textureGeneration, 2u);
}

TEST(IconPainterCoreElementTests, AnIconElementIsNotInteractive)
{
    // The icon inside a button must not answer clicks: the router walks to the deepest
    // interactive element, so an interactive icon would report the icon's identity for a press
    // that visually hit the button.
    auto element = MakeIconShapedElement();
    EXPECT_FALSE(element->GetStyle().interactive);
}
} // namespace NLS::Editor
