#include "AudioClip.h"
#include "Assets/AssetDecoder.h"
#include "Assets/AudioWaveform.h"
#include "Serialize/ObjectReferenceResolver.h"
namespace NLS::Engine
{
namespace
{
void TransferAudio(Core::SerializedFile& file, const PlayerTransferContext&)
{
    if (file.metadata.objects.size() > 1u)
    {
        const auto stream = Core::EncodedAudioBytes(file);
        if (stream.empty())
            throw std::invalid_argument("Invalid audio object table.");
        file.payload.resize(stream.size());
        file.metadata.types.resize(1u);
    }
    file.metadata.objects.clear();
}

const ArtifactCodec kAudioCodec{{Core::ArtifactType::Audio}, {AssetDecoder::Declare<AudioClip, ReloadAsset<AudioClip>>()}, {TransferAudio}};
} // namespace

bool AudioClip::Reload(const LoadedArtifact& artifact,std::string hash,std::string& error)
{
    if (artifact.entry.artifactType != Core::ArtifactType::Audio)
    { error = "Runtime artifact is not Audio"; return false; }
    auto pcm = DecodeAudio(Core::EncodedAudioBytes(artifact.container), error);
    if (!pcm) return false;
    m_pcm=std::move(pcm);m_hash=std::move(hash);return true;
}
Core::ResourceHandle<AudioClip> LoadAudioClip(const ObjectIdentifier& identifier, std::string& error)
{
    return LoadReferencedAsset<AudioClip>(identifier, error);
}
}
