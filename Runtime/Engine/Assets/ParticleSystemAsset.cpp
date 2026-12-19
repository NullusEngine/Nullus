#include "ParticleSystemAsset.h"
#include "Assets/AssetDecoder.h"

#include "Serialize/ObjectReferenceResolver.h"

namespace NLS::Engine
{
namespace
{
const auto kVfxSystemDecoder = AssetDecoder::Declare<ParticleSystemAsset, ReloadAsset<ParticleSystemAsset>>(Core::ArtifactType::VfxSystem);
} // namespace

bool ParticleSystemAsset::Reload(const LoadedArtifact& artifact, std::string hash, std::string& error)
{
    if (artifact.entry.artifactType != Core::ArtifactType::VfxSystem)
    { error = "Runtime artifact is not a VFX system"; return false; }
    auto program = std::make_shared<VFX::CompiledSystem>();
    if (!VFX::DeserializeCompiledSystem(
            std::string_view(reinterpret_cast<const char*>(artifact.container.payload.data()), artifact.container.payload.size()),
            *program,
            error)) return false;
    m_program = std::move(program); m_hash = std::move(hash); return true;
}

std::shared_ptr<ParticleSystemAsset> LoadParticleSystemAsset(const ObjectIdentifier& identifier, std::string& error)
{
    auto handle = LoadReferencedAsset<ParticleSystemAsset>(identifier, error);
    if (!handle) return {};
    auto* asset = handle.Get();
    return {std::make_shared<Core::ResourceHandle<ParticleSystemAsset>>(std::move(handle)), asset};
}
}
