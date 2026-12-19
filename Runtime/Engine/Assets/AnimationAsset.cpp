#include "AnimationAsset.h"
#include "Assets/AssetDecoder.h"
#include <AnimationCompiler/AnimationCompiler.h>
#include "Serialize/ObjectReferenceResolver.h"

namespace NLS::Engine
{
namespace
{
const auto kAnimationGraphDecoder = AssetDecoder::Declare<AnimationAsset, ReloadAsset<AnimationAsset>>(Core::ArtifactType::AnimationGraph);
const auto kAnimationClipDecoder = AssetDecoder::Declare<AnimationAsset, ReloadAsset<AnimationAsset>>(Core::ArtifactType::AnimationClip);
const auto kSkeletonDecoder = AssetDecoder::Declare<AnimationAsset, ReloadAsset<AnimationAsset>>(Core::ArtifactType::Skeleton);
const auto kSkinDecoder = AssetDecoder::Declare<AnimationAsset, ReloadAsset<AnimationAsset>>(Core::ArtifactType::Skin);
const auto kSkeletalMeshDecoder = AssetDecoder::Declare<AnimationAsset, ReloadAsset<AnimationAsset>>(Core::ArtifactType::SkeletalMesh);
} // namespace

bool AnimationAsset::Reload(const LoadedArtifact& artifact,Core::ArtifactType type,std::string hash,std::string& error)
{
    if (artifact.entry.artifactType != type)
    { error = "Animation artifact type does not match its manifest entry"; return false; }
    if(type==Core::ArtifactType::AnimationGraph)
    {auto program=AnimationCompiler::DeserializeProgram(artifact.container.payload,error);if(!program)return false;m_program=std::move(program);m_model.reset();}
    else
    {auto model=Animation::DeserializeModel(artifact.container.payload,error);if(!model)return false;m_model=std::move(model);m_program.reset();}
    m_hash=std::move(hash);return true;
}
Core::ResourceHandle<AnimationAsset> LoadAnimationAsset(const ObjectIdentifier& identifier, std::string& error)
{
    return LoadReferencedAsset<AnimationAsset>(identifier, error);
}
}
