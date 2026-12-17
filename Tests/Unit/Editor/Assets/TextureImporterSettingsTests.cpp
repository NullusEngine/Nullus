#include "Assets/AssetImporterSettings.h"
#include "Assets/ImporterConfigSettings.h"

#include <gtest/gtest.h>

#include <string>

namespace A = NLS::Editor;

TEST(TextureImporterSettingsTests, ReflectedFieldsMapToTextureImporterSettings)
{
    A::TextureImporter importer;
    importer.textureType = A::TextureImporterType::NormalMap;
    importer.srgbTexture = false;
    importer.alphaIsTransparency = true;
    importer.wrapMode = "clamp";
    importer.filterMode = "point";
    importer.mipmapEnabled = false;
    importer.maxTextureSize = 1024u;
    importer.resizePolicy = "stretch";
    importer.compressionIntent = "quality";
    importer.explicitFormat = "BC7";

    const auto settings = importer.ToTextureImporterSettings();
    EXPECT_EQ(settings.textureType, "normal-map");
    EXPECT_FALSE(settings.srgbTexture);
    EXPECT_TRUE(settings.alphaIsTransparency);
    EXPECT_EQ(settings.wrapMode, "clamp");
    EXPECT_EQ(settings.filterMode, "point");
    EXPECT_FALSE(settings.mipmapEnabled);
    EXPECT_EQ(settings.maxTextureSize, 1024u);
    EXPECT_EQ(settings.resizePolicy, "stretch");
    EXPECT_EQ(settings.compressionIntent, "quality");
    EXPECT_EQ(settings.explicitFormat, "BC7");
}

TEST(TextureImporterSettingsTests, EveryTextureTypeUsesItsHistoricalToken)
{
    // The legacy settings struct and .meta both store these spellings; keeping
    // them identical is what makes the importer-owned path a drop-in replacement.
    struct Case
    {
        A::TextureImporterType type;
        const char* token;
    };
    const Case cases[] {
        {A::TextureImporterType::Default, "default"},
        {A::TextureImporterType::Sprite, "sprite"},
        {A::TextureImporterType::NormalMap, "normal-map"},
        {A::TextureImporterType::Mask, "mask"},
    };
    for (const auto& entry : cases)
    {
        A::TextureImporter importer;
        importer.textureType = entry.type;
        EXPECT_EQ(importer.ToTextureImporterSettings().textureType, entry.token);
    }
}

TEST(TextureImporterSettingsTests, DefaultsMatchTheReflectedFieldDefaults)
{
    const A::TextureImporter importer;
    const auto settings = importer.ToTextureImporterSettings();
    EXPECT_EQ(settings.textureType, "default");
    EXPECT_TRUE(settings.srgbTexture);
    EXPECT_FALSE(settings.alphaIsTransparency);
    EXPECT_EQ(settings.wrapMode, "repeat");
    EXPECT_EQ(settings.filterMode, "bilinear");
    EXPECT_TRUE(settings.mipmapEnabled);
    EXPECT_EQ(settings.maxTextureSize, 2048u);
    EXPECT_EQ(settings.resizePolicy, "keep");
    EXPECT_EQ(settings.compressionIntent, "quick");
    EXPECT_TRUE(settings.explicitFormat.empty());
}
