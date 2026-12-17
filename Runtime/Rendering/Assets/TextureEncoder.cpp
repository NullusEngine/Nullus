#include "Rendering/Assets/TextureEncoder.h"

#include <algorithm>
#include <array>
#include <utility>

namespace NLS::Render
{
bool TextureEncoderRegistry::Register(std::shared_ptr<ITextureEncoder> encoder)
{
    if (encoder == nullptr || encoder->GetId().empty())
        return false;

    const auto existing = std::find_if(
        m_encoders.begin(),
        m_encoders.end(),
        [&encoder](const std::shared_ptr<ITextureEncoder>& candidate)
        {
            return candidate != nullptr && candidate->GetId() == encoder->GetId();
        });
    if (existing != m_encoders.end())
        return false;

    m_encoders.push_back(std::move(encoder));
    return true;
}

const ITextureEncoder* TextureEncoderRegistry::Find(const std::string_view encoderId) const
{
    const auto found = std::find_if(
        m_encoders.begin(),
        m_encoders.end(),
        [encoderId](const std::shared_ptr<ITextureEncoder>& candidate)
        {
            return candidate != nullptr && candidate->GetId() == encoderId;
        });
    return found != m_encoders.end() ? found->get() : nullptr;
}

const ITextureEncoder* TextureEncoderRegistry::FindForFormat(const TextureFormat format) const
{
    const auto found = std::find_if(
        m_encoders.begin(),
        m_encoders.end(),
        [format](const std::shared_ptr<ITextureEncoder>& candidate)
        {
            return candidate != nullptr && candidate->SupportsFormat(format);
        });
    return found != m_encoders.end() ? found->get() : nullptr;
}

TextureBackendCapabilities BuildTextureBackendCapabilitiesForEncoder(
    std::string targetPlatform,
    const ITextureEncoder* encoder)
{
    TextureBackendCapabilities capabilities;
    capabilities.targetPlatform = std::move(targetPlatform);
    const auto addFormat = [&capabilities](
        const TextureFormat format,
        const bool supportsSrgbView,
        const bool supportsUnalignedBlockTextures = false)
    {
        TextureFormatCapability capability;
        capability.format = format;
        capability.sampled = true;
        capability.upload = true;
        capability.supportsSrgbView = supportsSrgbView;
        capability.supportsUnalignedBlockTextures = supportsUnalignedBlockTextures;
        capabilities.supportedFormats.emplace(format, std::move(capability));
    };

    addFormat(TextureFormat::RGBA8, true);
    addFormat(TextureFormat::RGBA16F, false);

    if (capabilities.targetPlatform == "win64-dx12" && encoder != nullptr)
    {
        constexpr std::array compressedFormats = {
            TextureFormat::BC1,
            TextureFormat::BC3,
            TextureFormat::BC5,
            TextureFormat::BC7
        };
        for (const auto format : compressedFormats)
        {
            if (!encoder->SupportsFormat(format))
                continue;
            addFormat(format, format != TextureFormat::BC5, true);
        }
    }
    return capabilities;
}
}
