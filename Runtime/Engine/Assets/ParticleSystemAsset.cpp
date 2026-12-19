#include "ParticleSystemAsset.h"
#include "Assets/AssetDecoder.h"

#include "Serialize/ObjectReferenceResolver.h"

namespace NLS::Engine
{
namespace
{
void TransferVfx(Core::SerializedFile& file, const PlayerTransferContext& context)
{
    VFX::CompiledSystem system;
    std::string error;
    if (!VFX::DeserializeCompiledSystem({reinterpret_cast<const char*>(file.payload.data()), file.payload.size()}, system, error))
        throw std::invalid_argument(error);
    if (system.packaged)
        throw std::invalid_argument("Expected a development VFX program.");
    for (auto& emitter : system.asset.emitters)
    {
        VFX::VisitRendererReferences(emitter, [&](VFX::AssetReference& reference, bool active)
                                     {
            if (!active)
                reference = {};
            if (reference.Empty())
                return;
            const auto target = context.reference({reference.guid, {}, {}, reference.localId});
            reference = {{}, target.localId, target.path}; });
    }
    system.packaged = true;
    const auto bytes = VFX::SerializeCompiledSystem(system, false);
    file.payload.assign(bytes.begin(), bytes.end());
    file.metadata.objects.clear();
}

const ArtifactCodec kVfxSystemCodec{{Core::ArtifactType::VfxSystem}, {AssetDecoder::Declare<ParticleSystemAsset, ReloadAsset<ParticleSystemAsset>>()}, {TransferVfx}};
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
