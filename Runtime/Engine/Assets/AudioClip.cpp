#include "AudioClip.h"
#include "Assets/AssetLoadService.h"
#include "Assets/AudioWaveform.h"
#include "Serialize/ObjectReferenceResolver.h"
namespace NLS::Engine
{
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
