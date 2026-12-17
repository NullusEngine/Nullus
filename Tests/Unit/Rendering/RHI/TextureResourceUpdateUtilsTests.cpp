#include <gtest/gtest.h>

#include "Rendering/Resources/TextureResourceUpdateUtils.h"

namespace
{
    NLS::Render::RHITextureDesc MakeExistingDesc(
        uint32_t width,
        uint32_t height,
        NLS::Render::TextureFormat format)
    {
        NLS::Render::RHITextureDesc desc;
        desc.extent.width = width;
        desc.extent.height = height;
        desc.extent.depth = 1;
        desc.dimension = NLS::Render::TextureDimension::Texture2D;
        desc.format = format;
        return desc;
    }
}

TEST(TextureResourceUpdateUtilsTests, DoesNotRecreateWhenDescriptorAlreadyMatchesAndNoInitialDataIsProvided)
{
    const auto existingDesc = MakeExistingDesc(1, 1, NLS::Render::TextureFormat::RGBA8);

    EXPECT_FALSE(NLS::Render::ShouldRecreateRHITexture(
        existingDesc,
        1,
        1,
        NLS::Render::TextureFormat::RGBA8,
        nullptr));
    EXPECT_FALSE(NLS::Render::CanUpdateRHITextureInPlace(
        existingDesc,
        1,
        1,
        NLS::Render::TextureFormat::RGBA8,
        nullptr));
}

TEST(TextureResourceUpdateUtilsTests, UsesInPlaceUpdateWhenInitialDataIsProvidedAndDescriptorMatches)
{
    const auto existingDesc = MakeExistingDesc(1, 1, NLS::Render::TextureFormat::RGBA8);
    const uint32_t whitePixel = 0xFFFFFFFFu;

    EXPECT_FALSE(NLS::Render::ShouldRecreateRHITexture(
        existingDesc,
        1,
        1,
        NLS::Render::TextureFormat::RGBA8,
        &whitePixel));
    EXPECT_TRUE(NLS::Render::CanUpdateRHITextureInPlace(
        existingDesc,
        1,
        1,
        NLS::Render::TextureFormat::RGBA8,
        &whitePixel));
}

TEST(TextureResourceUpdateUtilsTests, RecreatesWhenFormatChangesEvenIfDimensionsMatch)
{
    const auto existingDesc = MakeExistingDesc(1, 1, NLS::Render::TextureFormat::RGBA8);

    EXPECT_TRUE(NLS::Render::ShouldRecreateRHITexture(
        existingDesc,
        1,
        1,
        NLS::Render::TextureFormat::RGBA16F,
        nullptr));
}

TEST(TextureResourceUpdateUtilsTests, RecreatesWhenDimensionsChange)
{
    const auto existingDesc = MakeExistingDesc(1, 1, NLS::Render::TextureFormat::RGBA8);

    EXPECT_TRUE(NLS::Render::ShouldRecreateRHITexture(
        existingDesc,
        2,
        1,
        NLS::Render::TextureFormat::RGBA8,
        nullptr));
}
