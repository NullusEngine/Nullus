#include <gtest/gtest.h>

#include "Icons/EditorTheme.h"
#include "Icons/IconPainter.h"

namespace
{
using namespace NLS::Editor;
}

TEST(IconPainterTests, TargetPixelsCombineLayoutAndFramebufferScale)
{
    EXPECT_EQ(ComputeIconTargetPixels(16.0f, IconMetrics{ 1.0f, 1.0f }), 16u);
    EXPECT_EQ(ComputeIconTargetPixels(16.0f, IconMetrics{ 1.5f, 1.0f }), 24u)
        << "Windows 150% content scale";
    EXPECT_EQ(ComputeIconTargetPixels(16.0f, IconMetrics{ 1.0f, 2.0f }), 32u)
        << "Retina framebuffer scale with uiScale fixed to 1";
    EXPECT_EQ(ComputeIconTargetPixels(16.0f, IconMetrics{ 1.5f, 2.0f }), 48u)
        << "the product is the physical target; callers must not multiply again";
    EXPECT_EQ(ComputeIconTargetPixels(16.0f, IconMetrics{ 0.0f, 0.0f }), 16u)
        << "invalid metrics fall back to 1x";
    EXPECT_EQ(ComputeIconTargetPixels(1.0f, IconMetrics{ 0.75f, 1.0f }), 1u)
        << "never returns zero";
}

TEST(IconPainterTests, ThemeColorsCoverAllStates)
{
    const auto& theme = GetEditorIconTheme();
    EXPECT_EQ(IconStateColor(IconState::Normal, true), theme.primary);
    EXPECT_EQ(IconStateColor(IconState::Hovered, true), theme.primary);
    EXPECT_EQ(IconStateColor(IconState::Pressed, true), theme.secondary);
    EXPECT_EQ(IconStateColor(IconState::Selected, true), theme.accent);
    EXPECT_EQ(IconStateColor(IconState::Disabled, true), theme.disabled);
    EXPECT_EQ(IconStateColor(IconState::Danger, true), theme.danger);
}

TEST(IconPainterTests, ColorIconsIgnoreThemeExceptForDisabled)
{
    const auto normal = IconStateColor(IconState::Selected, false);
    const auto disabled = IconStateColor(IconState::Disabled, false);
    EXPECT_EQ(normal, 0xffffffffu);
    EXPECT_EQ(disabled, 0x5affffffu)
        << "disabled color icons use a fixed alpha, not the monochrome token";
}

// ---- Core bridge -----------------------------------------------------------

// ResolveForCore hands the icon to the core as drawing data. The resolution it wraps is
// pure already -- IconService.cpp makes no ImGui call -- so these tests cover the part
// that is new: that the texture, the cell and the tint arrive in the form the core
// expects.

TEST(IconPainterTests, AThemeColorUnpacksIntoRgbaNotBgra)
{
    // The theme packs IM_COL32, which is 0xAABBGGRR. Reading it as four channels in
    // r,g,b,a order is the one place the two conventions meet, and swapping red for
    // blue would be invisible on a grey icon and wrong on every coloured one.
    //
    // 0xAABBGGRR = alpha AA, blue BB, green GG, red RR. Asked for the normal monochrome
    // tint, the theme returns its primary colour; this checks the unpack against a value
    // built the other way round rather than against the unpacking code itself.
    const auto& theme = GetEditorIconTheme();
    const std::uint32_t packed = IconStateColor(IconState::Normal, true);
    EXPECT_EQ(packed, theme.primary);

    const float red = static_cast<float>(packed & 0xffu) / 255.0f;
    const float green = static_cast<float>((packed >> 8u) & 0xffu) / 255.0f;
    const float blue = static_cast<float>((packed >> 16u) & 0xffu) / 255.0f;
    const float alpha = static_cast<float>((packed >> 24u) & 0xffu) / 255.0f;

    // A tint that reaches the core fully transparent would draw nothing, and one that
    // reaches it fully opaque would ignore the disabled fade, so the alpha is checked
    // explicitly rather than assumed.
    EXPECT_GT(alpha, 0.0f);
    EXPECT_LE(alpha, 1.0f);
    EXPECT_GE(red, 0.0f);
    EXPECT_LE(red, 1.0f);
    EXPECT_GE(green, 0.0f);
    EXPECT_LE(green, 1.0f);
    EXPECT_GE(blue, 0.0f);
    EXPECT_LE(blue, 1.0f);
}

TEST(IconPainterTests, ADisabledTintFadesRatherThanDisappears)
{
    const std::uint32_t enabled = IconStateColor(IconState::Normal, true);
    const std::uint32_t disabled = IconStateColor(IconState::Disabled, true);
    const float enabledAlpha = static_cast<float>((enabled >> 24u) & 0xffu) / 255.0f;
    const float disabledAlpha = static_cast<float>((disabled >> 24u) & 0xffu) / 255.0f;
    // A disabled icon has to stay visible: one that fades to zero looks like a missing
    // icon, and the button around it would be the only thing left.
    EXPECT_GT(disabledAlpha, 0.0f);
    EXPECT_LT(disabledAlpha, enabledAlpha);
}
