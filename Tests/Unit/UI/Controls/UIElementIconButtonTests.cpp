#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Controls/Image.h"
#include "UI/Controls/PanelTreeBuilders.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"

#include <gtest/gtest.h>

// A tool button that draws an icon cell out of an atlas.
//
// Why the shape is asserted and not just the return value: the icon is a child Image
// rather than the button's own texture, because an element draws its texture only when
// it is an Image or a NineSlice. A button holding the texture directly would look right
// in a "did it build" test and draw an empty face on screen, which is the failure these
// tests exist to catch.

namespace NLS::UI
{
namespace
{
    IconButtonSpec MakeIconSpec()
    {
        IconButtonSpec spec;
        spec.textureId = 11u;
        spec.textureGeneration = 4u;
        spec.textureWidth = 512u;
        spec.textureHeight = 512u;
        // One cell of an 8x8 atlas.
        spec.uvMin = { 0.25f, 0.0f };
        spec.uvMax = { 0.375f, 0.125f };
        return spec;
    }

    // Frames a tree through the panel, which is how a host draws it.
    UIDrawSnapshot BuildFrameFor(std::unique_ptr<UIElement> root, const float width, const float height)
    {
        UIDrawSnapshot snapshot;
        VisualPanel panel;
        PanelSettings settings{};
        settings.width = width;
        settings.height = height;
        panel.SetSettings(settings);
        panel.SetRoot(std::move(root));
        (void)panel.BuildFrame(snapshot);
        return snapshot;
    }

    // The first textured quad in the frame, which is the icon.
    struct TexturedQuad
    {
        std::array<float, 2> topLeftUv{};
        std::array<float, 2> bottomRightUv{};
        uint64_t textureId = 0u;
        bool found = false;
    };

    TexturedQuad FirstTexturedQuad(const UIDrawSnapshot& snapshot)
    {
        TexturedQuad result{};
        for (size_t i = 0u; i + 3u < snapshot.vertices.size(); i += 4u)
        {
            if (snapshot.vertices[i].uv[0] == 0.0f && snapshot.vertices[i].uv[1] == 0.0f &&
                snapshot.vertices[i + 2u].uv[0] == 1.0f && snapshot.vertices[i + 2u].uv[1] == 1.0f)
            {
                // The whole-texture quad is the button's own background fill, not the icon.
                continue;
            }
            result.topLeftUv[0] = snapshot.vertices[i].uv[0];
            result.topLeftUv[1] = snapshot.vertices[i].uv[1];
            result.bottomRightUv[0] = snapshot.vertices[i + 2u].uv[0];
            result.bottomRightUv[1] = snapshot.vertices[i + 2u].uv[1];
            result.found = true;
            return result;
        }
        return result;
    }
} // namespace

// ---- Shape -----------------------------------------------------------------

TEST(UIElementIconButtonTests, TheIconIsAChildImageOfTheButton)
{
    auto button = BuildIconButton("tool", { 24.0f, 24.0f }, { 0.0f, 0.0f }, MakeIconSpec(), false, true);
    ASSERT_NE(button, nullptr);

    EXPECT_EQ(button->GetElementType(), UIElementType::Button);
    ASSERT_EQ(button->GetChildren().size(), 1u);

    const auto* icon = dynamic_cast<const Image*>(button->GetChildren().front().get());
    ASSERT_NE(icon, nullptr);
    EXPECT_EQ(icon->GetOptions().textureId, 11u);
    EXPECT_EQ(icon->GetOptions().textureGeneration, 4u);
    EXPECT_EQ(icon->GetOptions().uvTopLeft, MakeIconSpec().uvMin);
}

TEST(UIElementIconButtonTests, AZeroTextureIsRefusedRatherThanDrawnBlank)
{
    IconButtonSpec spec = MakeIconSpec();
    spec.textureId = 0u;
    // A blank button and a broken icon look the same on screen, so the builder refuses
    // instead of handing back something the caller cannot diagnose.
    EXPECT_EQ(BuildIconButton("tool", { 24.0f, 24.0f }, { 0.0f, 0.0f }, spec, false, true), nullptr);
}

TEST(UIElementIconButtonTests, AZeroSizedButtonIsRefused)
{
    EXPECT_EQ(BuildIconButton("tool", { 0.0f, 0.0f }, { 0.0f, 0.0f }, MakeIconSpec(), false, true), nullptr);
    EXPECT_EQ(BuildIconButton("tool", { 0.0f, 24.0f }, { 0.0f, 0.0f }, MakeIconSpec(), false, true), nullptr);
}

// ---- Route ----------------------------------------------------------------

TEST(UIElementIconButtonTests, TheButtonIsInteractiveAndTheIconIsNot)
{
    auto button = BuildIconButton("tool", { 24.0f, 24.0f }, { 0.0f, 0.0f }, MakeIconSpec(), false, true);
    ASSERT_NE(button, nullptr);
    ASSERT_EQ(button->GetChildren().size(), 1u);

    // The button answers the click; the icon must not, or the router would report the
    // child's identity for a press that visually hit the button.
    EXPECT_TRUE(button->GetStyle().interactive);
    EXPECT_FALSE(button->GetChildren().front()->GetStyle().interactive);
}

TEST(UIElementIconButtonTests, ADisabledButtonIsNotInteractive)
{
    auto button = BuildIconButton("tool", { 24.0f, 24.0f }, { 0.0f, 0.0f }, MakeIconSpec(), false, false);
    ASSERT_NE(button, nullptr);
    EXPECT_FALSE(button->GetStyle().interactive);
}

// ---- Drawing ---------------------------------------------------------------

TEST(UIElementIconButtonTests, TheIconCellReachesTheDrawnQuad)
{
    auto button = BuildIconButton("tool", { 24.0f, 24.0f }, { 0.0f, 0.0f }, MakeIconSpec(), false, true);
    ASSERT_NE(button, nullptr);

    const auto snapshot = BuildFrameFor(std::move(button), 64.0f, 64.0f);
    const auto quad = FirstTexturedQuad(snapshot);
    ASSERT_TRUE(quad.found)
        << "the icon is a child Image, so its cell has to appear as a textured quad";

    // The atlas cell, not the whole page: 0,0-1,1 would mean the UV never reached the
    // draw path and the button is showing the entire atlas.
    EXPECT_NEAR(quad.topLeftUv[0], 0.25f, 1e-5f);
    EXPECT_NEAR(quad.topLeftUv[1], 0.0f, 1e-5f);
    EXPECT_NEAR(quad.bottomRightUv[0], 0.375f, 1e-5f);
    EXPECT_NEAR(quad.bottomRightUv[1], 0.125f, 1e-5f);
}

TEST(UIElementIconButtonTests, ASelectedButtonCarriesItsOwnFill)
{
    auto selected = BuildIconButton("tool", { 24.0f, 24.0f }, { 0.0f, 0.0f }, MakeIconSpec(), true, true);
    auto plain = BuildIconButton("tool", { 24.0f, 24.0f }, { 0.0f, 0.0f }, MakeIconSpec(), false, true);
    ASSERT_NE(selected, nullptr);
    ASSERT_NE(plain, nullptr);

    // The selected state is the button's background, which is why the icon is a child
    // rather than the button's texture: a button drawing the icon itself would have no
    // face left for this fill.
    EXPECT_GT(selected->GetStyle().backgroundColor.a, 0.0f);
    EXPECT_FLOAT_EQ(plain->GetStyle().backgroundColor.a, 0.0f);
}
} // namespace NLS::UI
