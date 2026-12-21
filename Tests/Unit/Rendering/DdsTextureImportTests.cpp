#include "Rendering/Assets/TextureMipGenerator.h"

#include <gtest/gtest.h>

#include <cstring>

#if NLS_HAS_DIRECTXTEX
namespace
{
using namespace NLS::Render;

std::vector<uint8_t> MakeDdsBlock(const char (&fourCC)[5], std::initializer_list<uint8_t> block, uint32_t size = 4u)
{
    std::vector<uint8_t> bytes(128u);
    const auto setWord = [&](size_t offset, uint32_t value)
    {
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    };
    std::memcpy(bytes.data(), "DDS ", 4u);
    setWord(4, 124);
    setWord(8, 0x81007);
    setWord(12, size);
    setWord(16, size);
    setWord(20, static_cast<uint32_t>(block.size()));
    setWord(76, 32);
    setWord(80, 4);
    std::memcpy(bytes.data() + 84, fourCC, 4u);
    setWord(108, 0x1000);
    bytes.insert(bytes.end(), block);
    return bytes;
}

TEST(DdsTextureImportTests, Dxt1HonorsRowFlipAndMipSettings)
{
    const auto bytes = MakeDdsBlock("DXT1", {0, 248, 224, 7, 0, 0, 85, 85});
    TextureMipGeneratorSettings settings;
    settings.mipmapEnabled = false;
    const auto image = DecodeTextureArtifactFromEncodedImage(bytes.data(), bytes.size(), settings, true);
    ASSERT_TRUE(image);
    ASSERT_EQ(image->mips.size(), 1u);
    const auto& pixels = image->mips.front().pixels;
    ASSERT_EQ(pixels.size(), 64u);
    EXPECT_EQ(pixels[0], 0u);
    EXPECT_EQ(pixels[1], 255u);
    EXPECT_EQ(pixels[48], 255u);
    EXPECT_EQ(pixels[49], 0u);
}

TEST(DdsTextureImportTests, Dxt5PreservesAlphaAndColorSpace)
{
    const auto bytes = MakeDdsBlock("DXT5", {96, 0, 0, 0, 0, 0, 0, 0, 31, 0, 0, 0, 0, 0, 0, 0});
    const auto image = DecodeTextureArtifactFromEncodedImage(bytes.data(), bytes.size(), TextureArtifactColorSpace::Srgb, false);
    ASSERT_TRUE(image);
    EXPECT_EQ(image->colorSpace, TextureArtifactColorSpace::Srgb);
    ASSERT_EQ(image->mips.size(), 3u);
    EXPECT_EQ(image->mips.back().pixels, (std::vector<uint8_t>{0, 0, 255, 96}));
}

TEST(DdsTextureImportTests, Ati2ReconstructsZOnlyForNormalMaps)
{
    const auto bytes = MakeDdsBlock("ATI2", {128, 0, 0, 0, 0, 0, 0, 0, 128, 0, 0, 0, 0, 0, 0, 0}, 1u);
    TextureMipGeneratorSettings settings;
    settings.intent = TextureMipIntent::Normal;
    const auto normal = DecodeTextureArtifactFromEncodedImage(bytes.data(), bytes.size(), settings, false);
    ASSERT_TRUE(normal);
    ASSERT_EQ(normal->mips.size(), 1u);
    EXPECT_EQ(normal->mips.front().pixels, (std::vector<uint8_t>{128, 128, 255, 255}));

    settings.intent = TextureMipIntent::Mask;
    const auto mask = DecodeTextureArtifactFromEncodedImage(bytes.data(), bytes.size(), settings, false);
    ASSERT_TRUE(mask);
    ASSERT_EQ(mask->mips.size(), 1u);
    EXPECT_EQ(mask->mips.front().pixels, (std::vector<uint8_t>{128, 128, 0, 255}));
}

TEST(DdsTextureImportTests, RejectsTruncatedBaseLevel)
{
    auto bytes = MakeDdsBlock("DXT1", {0, 248, 224, 7, 0, 0, 85, 85});
    bytes.pop_back();
    EXPECT_FALSE(DecodeTextureArtifactFromEncodedImage(bytes.data(), bytes.size(), TextureArtifactColorSpace::Linear, false));
}
} // namespace
#endif
