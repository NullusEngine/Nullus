#include "Rendering/Assets/TextureFormatResolver.h"

#include <algorithm>
#include <utility>

namespace NLS::Render
{
namespace
{
bool IsFormatAvailable(
    const TextureBackendCapabilities& capabilities,
    const TextureFormat format,
    const TextureColorSpace colorSpace)
{
    const auto found = capabilities.supportedFormats.find(format);
    if (found == capabilities.supportedFormats.end())
        return false;

    const auto& support = found->second;
    if (!support.sampled || !support.upload)
        return false;

    const auto* descriptor = GetTextureFormatDescriptor(format);
    if (colorSpace == TextureColorSpace::SRGB &&
        descriptor != nullptr &&
        descriptor->supportsSrgbView &&
        !support.supportsSrgbView)
    {
        return false;
    }

    return true;
}

bool IsEncoderCompatibleWithFormat(const std::string& encoderId, const TextureFormat format)
{
    if (encoderId == "rgba8-passthrough")
    {
        return format == TextureFormat::RGBA8 ||
            format == TextureFormat::RGBA16F;
    }

    if (encoderId == "directxtex-bc")
    {
        return format == TextureFormat::BC1 ||
            format == TextureFormat::BC3 ||
            format == TextureFormat::BC5 ||
            format == TextureFormat::BC7;
    }

    return false;
}

void ResolveCompatibleEncoder(TextureBuildSettings& resolved)
{
    if (resolved.resolvedFormat == TextureFormat::RGBA8 ||
        resolved.resolvedFormat == TextureFormat::RGBA16F)
    {
        resolved.encoderId = "rgba8-passthrough";
        resolved.encoderVersion = 1u;
    }
}

bool RequiresTinyFallback(
    const TextureBackendCapabilities& capabilities,
    const TextureFormat format,
    const TextureSourceDescriptor& source)
{
    if (!IsTextureFormatCompressed(format))
        return false;

    if (source.width >= 4u && source.height >= 4u)
        return false;

    const auto found = capabilities.supportedFormats.find(format);
    if (found == capabilities.supportedFormats.end())
        return true;

    return !found->second.supportsUnalignedBlockTextures;
}

TextureFormat ResolveExplicitFormat(const std::string& value)
{
    return ParseTextureFormatName(value);
}

std::string EffectiveTextureIntent(const TextureImportSettingsSnapshot& settings)
{
    const std::string intent = settings.textureType.empty() ? "default" : settings.textureType;
    if (intent == "normal" || intent == "normal-map" || intent == "normalmap")
        return "normal";
    if (intent == "mask" || intent == "mask-map" || intent == "maskmap")
        return "mask";
    if (intent == "ui" || intent == "sprite")
        return "ui";
    if (intent == "hdr" || intent == "hdr-color")
        return "hdr";
    return intent;
}

void AddDiagnostic(
    TextureBuildResolveResult& result,
    const TextureSourceDescriptor& source,
    const TextureBackendCapabilities& capabilities,
    const TextureFormat requestedFormat,
    const TextureFormat resolvedFormat,
    std::string reason)
{
    TextureBuildDiagnostic diagnostic;
    diagnostic.assetPath = source.assetPath;
    diagnostic.targetPlatform = capabilities.targetPlatform;
    diagnostic.requestedFormat = requestedFormat;
    diagnostic.resolvedFormat = resolvedFormat;
    diagnostic.reason = std::move(reason);
    result.diagnostics.push_back(std::move(diagnostic));
}

bool ResolveFallbackFormat(
    TextureBuildResolveResult& result,
    TextureBuildSettings& resolved,
    const TextureSourceDescriptor& source,
    const TextureBackendCapabilities& capabilities,
    const TextureFormat preferredFormat,
    const TextureColorSpace preferredColorSpace,
    const char* intentName)
{
    if (IsFormatAvailable(capabilities, preferredFormat, preferredColorSpace) &&
        !RequiresTinyFallback(capabilities, preferredFormat, source))
    {
        resolved.resolvedFormat = preferredFormat;
        return true;
    }

    if (!IsFormatAvailable(capabilities, TextureFormat::RGBA8, resolved.colorSpace))
    {
        AddDiagnostic(
            result,
            source,
            capabilities,
            preferredFormat,
            TextureFormat::Count,
            std::string(intentName) + " preferred format unavailable and RGBA8 fallback unavailable");
        return false;
    }

    resolved.resolvedFormat = TextureFormat::RGBA8;
    AddDiagnostic(
        result,
        source,
        capabilities,
        preferredFormat,
        resolved.resolvedFormat,
        IsFormatAvailable(capabilities, preferredFormat, preferredColorSpace)
            ? std::string(intentName) + " preferred format rejected by top-level block alignment policy"
            : std::string(intentName) + " preferred format unavailable; falling back to RGBA8");
    return true;
}

void ForceLinearColorSpaceWhenFormatRequiresIt(
    TextureBuildResolveResult& result,
    TextureBuildSettings& resolved,
    const TextureSourceDescriptor& source,
    const TextureBackendCapabilities& capabilities)
{
    if (resolved.colorSpace != TextureColorSpace::SRGB)
        return;

    const auto* descriptor = GetTextureFormatDescriptor(resolved.resolvedFormat);
    if (descriptor == nullptr || descriptor->supportsSrgbView)
        return;

    resolved.colorSpace = TextureColorSpace::Linear;
    AddDiagnostic(
        result,
        source,
        capabilities,
        resolved.resolvedFormat,
        resolved.resolvedFormat,
        "resolved texture format does not support sRGB views; forcing linear color space");
}

bool CompleteResolve(
    TextureBuildResolveResult& result,
    TextureBuildSettings& resolved,
    const TextureSourceDescriptor& source,
    const TextureBackendCapabilities& capabilities,
    const bool hasUnknownExplicitFormat,
    const std::string& explicitFormatText)
{
    if (hasUnknownExplicitFormat)
    {
        AddDiagnostic(
            result,
            source,
            capabilities,
            TextureFormat::Count,
            resolved.resolvedFormat,
            "unknown explicit texture format \"" + explicitFormatText + "\"; resolved by texture intent");
    }

    ForceLinearColorSpaceWhenFormatRequiresIt(result, resolved, source, capabilities);
    ResolveCompatibleEncoder(resolved);
    if (!IsEncoderCompatibleWithFormat(resolved.encoderId, resolved.resolvedFormat))
    {
        AddDiagnostic(
            result,
            source,
            capabilities,
            resolved.resolvedFormat,
            TextureFormat::Count,
            "texture encoder \"" + resolved.encoderId + "\" does not support resolved texture format");
        return false;
    }

    result.settings = std::move(resolved);
    return true;
}
}

TextureBuildResolveResult ResolveTextureBuildSettingsWithDiagnostics(
    const TextureImportSettingsSnapshot& settings,
    const std::optional<TexturePlatformOverrideSettings>& platformOverride,
    const TextureSourceDescriptor& source,
    const TextureBackendCapabilities& capabilities,
    std::string encoderId,
    const uint32_t encoderVersion)
{
    TextureBuildResolveResult result;
    if (source.width == 0u || source.height == 0u || capabilities.targetPlatform.empty())
    {
        AddDiagnostic(
            result,
            source,
            capabilities,
            TextureFormat::Count,
            TextureFormat::Count,
            "invalid texture source dimensions or empty target platform");
        return result;
    }
    if (encoderId.empty())
    {
        AddDiagnostic(
            result,
            source,
            capabilities,
            TextureFormat::Count,
            TextureFormat::Count,
            "texture encoder is unavailable for target platform");
        return result;
    }

    TextureBuildSettings resolved;
    resolved.sourceAssetPath = source.assetPath;
    resolved.targetPlatform = capabilities.targetPlatform;
    resolved.textureIntent = EffectiveTextureIntent(settings);
    resolved.mipmapEnabled = platformOverride.has_value() && platformOverride->mipmapEnabled.has_value()
        ? *platformOverride->mipmapEnabled
        : settings.mipmapEnabled;
    resolved.maxTextureSize = platformOverride.has_value() && platformOverride->maxTextureSize != 0u
        ? platformOverride->maxTextureSize
        : settings.maxTextureSize;
    resolved.resizePolicy = platformOverride.has_value() && !platformOverride->resizePolicy.empty()
        ? platformOverride->resizePolicy
        : settings.resizePolicy;
    resolved.colorSpace = settings.srgbTexture
        ? TextureColorSpace::SRGB
        : TextureColorSpace::Linear;
    resolved.encoderId = std::move(encoderId);
    resolved.encoderVersion = encoderVersion;
    resolved.artifactSchemaVersion = 4u;
    resolved.encoderOptionsHash = platformOverride.has_value()
        ? platformOverride->compressionQuality
        : settings.compressionIntent == "quick"
            ? "quick"
            : std::string{};

    const std::string explicitFormatText = platformOverride.has_value() && !platformOverride->format.empty()
        ? platformOverride->format
        : settings.explicitFormat;
    const TextureFormat explicitFormat = ResolveExplicitFormat(explicitFormatText);
    const bool hasUnknownExplicitFormat = !explicitFormatText.empty() && explicitFormat == TextureFormat::Count;
    if (explicitFormat != TextureFormat::Count)
    {
        const auto* descriptor = GetTextureFormatDescriptor(explicitFormat);
        const TextureColorSpace explicitColorSpace =
            resolved.colorSpace == TextureColorSpace::SRGB &&
            descriptor != nullptr &&
            !descriptor->supportsSrgbView
                ? TextureColorSpace::Linear
                : resolved.colorSpace;
        if (!IsFormatAvailable(capabilities, explicitFormat, explicitColorSpace))
        {
            AddDiagnostic(
                result,
                source,
                capabilities,
                explicitFormat,
                TextureFormat::Count,
                "explicit texture format is unavailable for target platform");
            return result;
        }
        resolved.resolvedFormat = explicitFormat;
        if (RequiresTinyFallback(capabilities, resolved.resolvedFormat, source))
        {
            if (!IsFormatAvailable(capabilities, TextureFormat::RGBA8, resolved.colorSpace))
            {
                AddDiagnostic(
                    result,
                    source,
                    capabilities,
                    explicitFormat,
                    TextureFormat::Count,
                    "explicit texture format rejected by top-level block alignment policy and RGBA8 fallback unavailable");
                return result;
            }
            AddDiagnostic(
                result,
                source,
                capabilities,
                explicitFormat,
                TextureFormat::RGBA8,
                "explicit texture format rejected by top-level block alignment policy; falling back to RGBA8");
            resolved.resolvedFormat = TextureFormat::RGBA8;
        }
        CompleteResolve(result, resolved, source, capabilities, false, explicitFormatText);
        return result;
    }

    if (source.isHDR || resolved.textureIntent == "hdr")
    {
        resolved.colorSpace = TextureColorSpace::Linear;
        if (!IsFormatAvailable(capabilities, TextureFormat::RGBA16F, resolved.colorSpace))
        {
            AddDiagnostic(
                result,
                source,
                capabilities,
                TextureFormat::RGBA16F,
                TextureFormat::Count,
                "HDR texture requires RGBA16F fallback, but RGBA16F is unavailable");
            return result;
        }
        resolved.resolvedFormat = TextureFormat::RGBA16F;
        CompleteResolve(result, resolved, source, capabilities, hasUnknownExplicitFormat, explicitFormatText);
        return result;
    }

    if (settings.compressionIntent == "uncompressed")
    {
        if (!IsFormatAvailable(capabilities, TextureFormat::RGBA8, resolved.colorSpace))
        {
            AddDiagnostic(
                result,
                source,
                capabilities,
                TextureFormat::RGBA8,
                TextureFormat::Count,
                "uncompressed RGBA8 texture format is unavailable for target platform");
            return result;
        }
        resolved.resolvedFormat = TextureFormat::RGBA8;
        CompleteResolve(result, resolved, source, capabilities, hasUnknownExplicitFormat, explicitFormatText);
        return result;
    }

    if (resolved.textureIntent == "normal")
    {
        resolved.colorSpace = TextureColorSpace::Linear;
        if (!ResolveFallbackFormat(
                result,
                resolved,
                source,
                capabilities,
                TextureFormat::BC5,
                TextureColorSpace::Linear,
                "normal"))
        {
            return result;
        }
        CompleteResolve(result, resolved, source, capabilities, hasUnknownExplicitFormat, explicitFormatText);
        return result;
    }

    if (resolved.textureIntent == "mask")
    {
        resolved.colorSpace = TextureColorSpace::Linear;
        if (!ResolveFallbackFormat(
                result,
                resolved,
                source,
                capabilities,
                TextureFormat::BC1,
                TextureColorSpace::Linear,
                "mask"))
        {
            return result;
        }
        CompleteResolve(result, resolved, source, capabilities, hasUnknownExplicitFormat, explicitFormatText);
        return result;
    }

    if (resolved.textureIntent == "ui")
    {
        if (!IsFormatAvailable(capabilities, TextureFormat::RGBA8, resolved.colorSpace))
        {
            AddDiagnostic(
                result,
                source,
                capabilities,
                TextureFormat::RGBA8,
                TextureFormat::Count,
                "UI texture requires RGBA8, but RGBA8 is unavailable for target platform");
            return result;
        }
        resolved.resolvedFormat = TextureFormat::RGBA8;
        resolved.mipmapEnabled = false;
        CompleteResolve(result, resolved, source, capabilities, hasUnknownExplicitFormat, explicitFormatText);
        return result;
    }

    const bool hasAlpha = source.hasAlpha || settings.alphaIsTransparency;
    if (hasAlpha)
    {
        if (!ResolveFallbackFormat(
                result,
                resolved,
                source,
                capabilities,
                TextureFormat::BC7,
                resolved.colorSpace,
                "alpha color"))
        {
            return result;
        }
        CompleteResolve(result, resolved, source, capabilities, hasUnknownExplicitFormat, explicitFormatText);
        return result;
    }

    if (!ResolveFallbackFormat(
            result,
            resolved,
            source,
            capabilities,
            TextureFormat::BC1,
            resolved.colorSpace,
            "color"))
    {
        return result;
    }
    CompleteResolve(result, resolved, source, capabilities, hasUnknownExplicitFormat, explicitFormatText);
    return result;
}

std::optional<TextureBuildSettings> ResolveTextureBuildSettings(
    const TextureImportSettingsSnapshot& settings,
    const std::optional<TexturePlatformOverrideSettings>& platformOverride,
    const TextureSourceDescriptor& source,
    const TextureBackendCapabilities& capabilities,
    std::string encoderId,
    const uint32_t encoderVersion)
{
    return ResolveTextureBuildSettingsWithDiagnostics(
        settings,
        platformOverride,
        source,
        capabilities,
        std::move(encoderId),
        encoderVersion).settings;
}
}
