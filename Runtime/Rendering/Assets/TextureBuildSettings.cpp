#include "Rendering/Assets/TextureBuildSettings.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <sstream>
#include <string_view>
#include <utility>

namespace NLS::Render
{
namespace
{
std::string SettingValue(
    const std::map<std::string, std::string>& settings,
    const char* key,
    const std::string& fallback)
{
    const auto found = settings.find(key);
    return found == settings.end() ? fallback : found->second;
}

bool ParseSettingBool(const std::string& value, const bool fallback)
{
    std::string normalized = value;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](const unsigned char character)
    {
        return static_cast<char>(std::tolower(character));
    });
    if (normalized == "true" || normalized == "1")
        return true;
    if (normalized == "false" || normalized == "0")
        return false;
    return fallback;
}

uint32_t ParseSettingUInt(const std::string& value, const uint32_t fallback)
{
    try
    {
        const auto parsed = std::stoull(value);
        return parsed <= (std::numeric_limits<uint32_t>::max)()
            ? static_cast<uint32_t>(parsed)
            : fallback;
    }
    catch (...)
    {
        return fallback;
    }
}
}

std::string BuildTextureBuildIdentity(const TextureBuildSettings& settings)
{
    std::ostringstream stream;
    stream
        << "sourcePath=" << settings.sourceAssetPath
        << "|sourceId=" << settings.sourceAssetIdentity
        << "|sourceHash=" << settings.sourceContentHash
        << "|settings=" << settings.normalizedSettingsHash
        << "|override=" << settings.platformOverrideHash
        << "|importer=" << settings.importerVersion
        << "|post=" << settings.postprocessorVersion
        << "|deps=" << settings.dependencyHash
        << "|target=" << settings.targetPlatform
        << "|intent=" << settings.textureIntent
        << "|format=" << static_cast<uint32_t>(settings.resolvedFormat)
        << "|mips=" << (settings.mipmapEnabled ? 1u : 0u)
        << "|maxSize=" << settings.maxTextureSize
        << "|resize=" << settings.resizePolicy
        << "|colorSpace=" << static_cast<uint32_t>(settings.colorSpace)
        << "|encoder=" << settings.encoderId
        << "|encoderVersion=" << settings.encoderVersion
        << "|encoderOptions=" << settings.encoderOptionsHash
        << "|toolVersion=" << settings.toolVersion
        << "|schema=" << settings.artifactSchemaVersion;
    return stream.str();
}

std::string BuildTextureImportSettingsIdentity(const TextureImportSettingsSnapshot& settings)
{
    std::ostringstream stream;
    stream
        << "type=" << settings.textureType
        << "|srgb=" << (settings.srgbTexture ? 1u : 0u)
        << "|alphaTransparency=" << (settings.alphaIsTransparency ? 1u : 0u)
        << "|mips=" << (settings.mipmapEnabled ? 1u : 0u)
        << "|maxSize=" << settings.maxTextureSize
        << "|resize=" << settings.resizePolicy
        << "|compression=" << settings.compressionIntent
        << "|explicit=" << settings.explicitFormat;
    return stream.str();
}

TextureImportSettingsSnapshot ReadTextureImportSettingsSnapshot(
    const std::map<std::string, std::string>& serializedSettings,
    TextureImportSettingsSnapshot defaults)
{
    defaults.textureType = SettingValue(serializedSettings, "TEXTURE_TYPE", defaults.textureType);
    defaults.srgbTexture = ParseSettingBool(
        SettingValue(serializedSettings, "TEXTURE_SRGB", defaults.srgbTexture ? "true" : "false"),
        defaults.srgbTexture);
    defaults.alphaIsTransparency = ParseSettingBool(
        SettingValue(
            serializedSettings,
            "TEXTURE_ALPHA_IS_TRANSPARENCY",
            defaults.alphaIsTransparency ? "true" : "false"),
        defaults.alphaIsTransparency);
    defaults.mipmapEnabled = ParseSettingBool(
        SettingValue(serializedSettings, "TEXTURE_MIPMAP_ENABLED", defaults.mipmapEnabled ? "true" : "false"),
        defaults.mipmapEnabled);
    defaults.maxTextureSize = ParseSettingUInt(
        SettingValue(serializedSettings, "TEXTURE_MAX_SIZE", std::to_string(defaults.maxTextureSize)),
        defaults.maxTextureSize);
    defaults.resizePolicy = SettingValue(serializedSettings, "TEXTURE_RESIZE_POLICY", defaults.resizePolicy);
    defaults.compressionIntent = SettingValue(
        serializedSettings,
        "TEXTURE_COMPRESSION_INTENT",
        defaults.compressionIntent);
    defaults.explicitFormat = SettingValue(serializedSettings, "TEXTURE_EXPLICIT_FORMAT", defaults.explicitFormat);

    constexpr std::string_view platformPrefix = "TEXTURE_PLATFORM.";
    for (const auto& [key, value] : serializedSettings)
    {
        if (!key.starts_with(platformPrefix))
            continue;
        if (auto platform = DeserializeTexturePlatformOverride(key.substr(platformPrefix.size()), value))
            defaults.platformOverrides.push_back(std::move(*platform));
    }
    std::sort(defaults.platformOverrides.begin(), defaults.platformOverrides.end(), [](const auto& lhs, const auto& rhs)
    {
        return lhs.platform < rhs.platform;
    });
    return defaults;
}

std::string SerializeTexturePlatformOverride(const TexturePlatformOverrideSettings& settings)
{
    std::string serialized =
        std::to_string(settings.maxTextureSize) + "|" +
        settings.format + "|" +
        settings.compressionQuality;
    if (!settings.resizePolicy.empty() || settings.mipmapEnabled.has_value())
    {
        serialized += "|" + settings.resizePolicy + "|";
        if (settings.mipmapEnabled.has_value())
            serialized += *settings.mipmapEnabled ? "true" : "false";
    }
    return serialized;
}

std::optional<TexturePlatformOverrideSettings> DeserializeTexturePlatformOverride(
    const std::string& platform,
    const std::string& serialized)
{
    std::stringstream stream(serialized);
    std::string maxSizeText;
    TexturePlatformOverrideSettings settings;
    std::string mipmapEnabled;
    if (!std::getline(stream, maxSizeText, '|') ||
        !std::getline(stream, settings.format, '|') ||
        !std::getline(stream, settings.compressionQuality, '|'))
    {
        return std::nullopt;
    }

    if (stream.good())
    {
        std::getline(stream, settings.resizePolicy, '|');
        std::getline(stream, mipmapEnabled);
    }

    try
    {
        const auto parsed = std::stoull(maxSizeText);
        if (parsed > (std::numeric_limits<uint32_t>::max)())
            return std::nullopt;
        settings.maxTextureSize = static_cast<uint32_t>(parsed);
    }
    catch (...)
    {
        return std::nullopt;
    }
    if (!mipmapEnabled.empty())
        settings.mipmapEnabled = ParseSettingBool(mipmapEnabled, false);
    settings.platform = platform;
    return settings;
}
}
