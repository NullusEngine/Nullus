#pragma once
#include "EngineDef.h"
#include "Reflection/Object.h"
#include "Reflection/Macros.h"
#include "Serialize/ObjectRef.h"
#include <Core/ResourceManagement/ResourceHandle.h>
#include "Audio/AudioDevice.h"
#include "Assets/AudioClip.generated.h"
#include <memory>

namespace NLS::Engine
{ struct LoadedArtifact;
CLASS(NLS_ENGINE_API AudioClip) : public NLS::Object
{
public:
    GENERATED_BODY()
    const std::shared_ptr<const AudioPcm>& GetPcm() const { return m_pcm; }
    const std::string& ContentHash() const { return m_hash; }
    bool Reload(const LoadedArtifact& artifact,std::string hash,std::string& error);
private:
    std::shared_ptr<const AudioPcm> m_pcm;
    std::string m_hash;
};
NLS_ENGINE_API Core::ResourceHandle<AudioClip> LoadAudioClip(const ObjectIdentifier& identifier,std::string& error);
}
