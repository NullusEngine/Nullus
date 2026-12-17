#include "Assets/ImporterConfigCodec.h"
#include "Assets/ImporterConfigSettings.h"
#include "Assets/SpriteSheet.h"

#include <Reflection/Field.h>
#include <Reflection/Variant.h>

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace A = NLS::Editor;
namespace CA = NLS::Core;

TEST(ImporterConfigCodecTests, ResolvesConfigTypeFromPersistedImporterId)
{
    EXPECT_EQ(A::ResolveImporterConfigType("scene-model"), NLS_TYPEOF(A::ModelImporter));
    EXPECT_EQ(A::ResolveImporterConfigType("texture"), NLS_TYPEOF(A::TextureImporter));
    // Unknown/plugin importers keep an editable generic surface.
    EXPECT_EQ(A::ResolveImporterConfigType("plugin:org.example.importer"), NLS_TYPEOF(A::GenericImporter));
    EXPECT_EQ(A::ResolveImporterConfigType(""), NLS_TYPEOF(A::GenericImporter));
}

TEST(ImporterConfigCodecTests, DefaultsAreNotPersistedIntoMeta)
{
    const auto type = NLS_TYPEOF(A::ModelImporter);
    auto defaults = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(defaults.IsValid());

    std::map<std::string, std::string> settings;
    ASSERT_TRUE(A::EncodeImporterConfig(type, defaults.view, settings));
    // A pristine configuration writes no reflected keys: defaults live in C++.
    for (const auto& entry : A::EnumerateImporterConfigFields(type))
        for (const auto& key : entry.metaKeys)
            EXPECT_EQ(settings.find(key), settings.end()) << key;
}

TEST(ImporterConfigCodecTests, MetaKeysKeepHistoricalSpellingAndRoundTrip)
{
    const auto type = NLS_TYPEOF(A::ModelImporter);
    auto config = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(config.IsValid());
    const auto field = type.GetField("modelScale");
    ASSERT_TRUE(field.IsValid());
    ASSERT_TRUE(field.SetValue(config.view, NLS::meta::Variant(2.5)));

    std::map<std::string, std::string> settings;
    ASSERT_TRUE(A::EncodeImporterConfig(type, config.view, settings));
    // Field name is modelScale; the persisted key must remain MODEL_GLOBAL_SCALE.
    EXPECT_EQ(settings.at("MODEL_GLOBAL_SCALE"), "2.5");
    EXPECT_EQ(settings.find("modelScale"), settings.end());

    auto decoded = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(decoded.IsValid());
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, decoded.view));
    EXPECT_DOUBLE_EQ(field.GetValue(decoded.view).GetValue<double>(), 2.5);
}

TEST(ImporterConfigCodecTests, UnknownKeysSurviveEncodeAndDecode)
{
    const auto type = NLS_TYPEOF(A::ModelImporter);
    auto config = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(config.IsValid());

    // Explicitly author a non-default reflected value so its key survives the
    // minimal-override encode, alongside two unknown extension keys.
    const auto scale = type.GetField("modelScale");
    ASSERT_TRUE(scale.IsValid());
    ASSERT_TRUE(scale.SetValue(config.view, NLS::meta::Variant(2.0)));

    std::map<std::string, std::string> settings {
        {"MODEL_GLOBAL_SCALE", "2.0"},
        {"LEGACY_PLUGIN_SETTING", "opaque-value"},
        {"MODEL_TEXTURE_REMAP.body.BaseColor", "some-remap"}};
    ASSERT_TRUE(A::EncodeImporterConfig(type, config.view, settings));
    EXPECT_EQ(settings.at("LEGACY_PLUGIN_SETTING"), "opaque-value");
    EXPECT_EQ(settings.at("MODEL_TEXTURE_REMAP.body.BaseColor"), "some-remap");
    EXPECT_EQ(settings.at("MODEL_GLOBAL_SCALE"), "2.0");

    // Decoding keeps the same extension keys and honors the reflected override.
    auto decoded = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(decoded.IsValid());
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, decoded.view));
    EXPECT_DOUBLE_EQ(scale.GetValue(decoded.view).GetValue<double>(), 2.0);
}

TEST(ImporterConfigCodecTests, EnumTokensUseHistoricalHyphenatedSpelling)
{
    const auto type = NLS_TYPEOF(A::ModelImporter);
    auto config = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(config.IsValid());
    const auto field = type.GetField("fbxReader");
    ASSERT_TRUE(field.IsValid());

    std::map<std::string, std::string> settings {{"MODEL_FBX_READER", "assimp"}};
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, config.view));
    EXPECT_EQ(field.GetValue(config.view).GetValue<NLS::Animation::FbxReaderSelection>(),
        NLS::Animation::FbxReaderSelection::Assimp);

    ASSERT_TRUE(field.SetValue(config.view,
        NLS::meta::Variant(NLS::Animation::FbxReaderSelection::AutodeskWithAssimpFallback)));
    ASSERT_TRUE(A::EncodeImporterConfig(type, config.view, settings));
    // Back at the C++ default the override key is removed: .meta stores only
    // authored deviations.
    EXPECT_EQ(settings.find("MODEL_FBX_READER"), settings.end());
    settings.clear();
    ASSERT_TRUE(field.SetValue(config.view, NLS::meta::Variant(NLS::Animation::FbxReaderSelection::Assimp)));
    ASSERT_TRUE(A::EncodeImporterConfig(type, config.view, settings));
    EXPECT_EQ(settings.at("MODEL_FBX_READER"), "assimp");
}

TEST(ImporterConfigCodecTests, TextureTypeAndSpriteModeUseReflectedEnums)
{
    const auto type = NLS_TYPEOF(A::TextureImporter);
    auto config = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(config.IsValid());
    std::map<std::string, std::string> settings {
        {"TEXTURE_TYPE", "normal-map"},
        {"SPRITE_MODE", "multiple"}};
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, config.view));

    const auto textureType = type.GetField("textureType");
    const auto spriteMode = type.GetField("spriteMode");
    ASSERT_TRUE(textureType.IsValid());
    ASSERT_TRUE(spriteMode.IsValid());
    EXPECT_EQ(textureType.GetValue(config.view).GetValue<A::TextureImporterType>(),
        A::TextureImporterType::NormalMap);
    EXPECT_EQ(spriteMode.GetValue(config.view).GetValue<A::SpriteImporterMode>(),
        A::SpriteImporterMode::Multiple);

    ASSERT_TRUE(A::EncodeImporterConfig(type, config.view, settings));
    EXPECT_EQ(settings.at("TEXTURE_TYPE"), "normal-map");
    EXPECT_EQ(settings.at("SPRITE_MODE"), "multiple");
}

TEST(ImporterConfigCodecTests, SpritePivotMapsToOneVector2OverTwoMetaKeys)
{
    const auto type = NLS_TYPEOF(A::TextureImporter);
    auto config = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(config.IsValid());

    std::map<std::string, std::string> settings {
        {"SPRITE_PIVOT_X", "0.25"},
        {"SPRITE_PIVOT_Y", "0.75"}};
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, config.view));
    const auto pivot = type.GetField("spritePivot");
    ASSERT_TRUE(pivot.IsValid());
    ASSERT_EQ(pivot.GetType(), NLS_TYPEOF(NLS::Maths::Vector2));
    const auto value = pivot.GetValue(config.view).GetValue<NLS::Maths::Vector2>();
    EXPECT_FLOAT_EQ(value.x, 0.25f);
    EXPECT_FLOAT_EQ(value.y, 0.75f);

    // Encoding back preserves the two historical component keys, never a
    // comma-joined "SPRITE_PIVOT" value.
    ASSERT_TRUE(A::EncodeImporterConfig(type, config.view, settings));
    EXPECT_EQ(settings.at("SPRITE_PIVOT_X"), "0.25");
    EXPECT_EQ(settings.at("SPRITE_PIVOT_Y"), "0.75");
    EXPECT_EQ(settings.find("SPRITE_PIVOT"), settings.end());
}

TEST(ImporterConfigCodecTests, PartialCompositeKeysMergeWithDefaults)
{
    // A legacy file may only set X; Y must keep the C++ default rather than
    // failing the whole decode.
    const auto type = NLS_TYPEOF(A::TextureImporter);
    auto config = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(config.IsValid());
    std::map<std::string, std::string> settings {{"SPRITE_PIVOT_X", "0.1"}};
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, config.view));
    const auto value = type.GetField("spritePivot").GetValue(config.view).GetValue<NLS::Maths::Vector2>();
    EXPECT_FLOAT_EQ(value.x, 0.1f);
    EXPECT_FLOAT_EQ(value.y, 0.5f);
}

TEST(ImporterConfigCodecTests, UnsignedLodFieldsKeepWidthAndRejectNegativeValues)
{
    const auto type = NLS_TYPEOF(A::ModelImporter);
    auto config = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(config.IsValid());
    const auto minLod = type.GetField("minLod");
    ASSERT_TRUE(minLod.IsValid());
    EXPECT_EQ(minLod.GetType(), NLS_TYPEOF(uint32_t));

    std::map<std::string, std::string> settings {{"MIN_LOD", "2"}};
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, config.view));
    EXPECT_EQ(minLod.GetValue(config.view).GetValue<uint32_t>(), 2u);

    // Negative values cannot be represented by the declared unsigned field and
    // are ignored instead of silently wrapping around.
    settings["MIN_LOD"] = "-3";
    auto other = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(other.IsValid());
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, other.view));
    EXPECT_EQ(minLod.GetValue(other.view).GetValue<uint32_t>(), 0u);
}

TEST(ImporterConfigCodecTests, RestoringFieldToDefaultRemovesItsMetaKey)
{
    const auto type = NLS_TYPEOF(A::ModelImporter);
    auto config = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(config.IsValid());
    const auto field = type.GetField("importNormals");
    ASSERT_TRUE(field.IsValid());

    std::map<std::string, std::string> settings {{"MODEL_IMPORT_NORMALS", "false"}};
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, config.view));
    EXPECT_FALSE(field.GetValue(config.view).ToBool());

    // Back to the C++ default (true): the override key disappears.
    ASSERT_TRUE(field.SetValue(config.view, NLS::meta::Variant(true)));
    ASSERT_TRUE(A::EncodeImporterConfig(type, config.view, settings));
    EXPECT_EQ(settings.find("MODEL_IMPORT_NORMALS"), settings.end());
}
