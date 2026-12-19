#include "SkeletonBinding.h"
#include <cmath>

namespace NLS::AnimationCompiler
{
using namespace Animation;
bool BindAnimationSkeleton(Model& model, const Skeleton& target, std::string& error)
{
    if (!target.Validate(error))
        return false;
    std::vector<BoneIndex> map(model.skeleton.bones.size(), NoBone);
    for (size_t i = 0; i < map.size(); ++i)
    {
        const auto& bone = model.skeleton.bones[i];
        map[i] = target.Find(bone.id);
        if (map[i] == NoBone)
            map[i] = target.Find(bone.name);
        if (map[i] == NoBone)
        {
            error = "Target skeleton has no unique match for bone: " + bone.id;
            return false;
        }
        if (bone.parent != NoBone && target.bones[map[i]].parent != map[bone.parent])
        {
            error = "Animation hierarchy differs from target skeleton at: " + bone.id;
            return false;
        }
        const auto sourceReference = ToMatrix(bone.reference), targetReference = ToMatrix(target.bones[map[i]].reference);
        for (size_t k = 0; k < 16; ++k)
            if (std::abs(sourceReference.data[k] - targetReference.data[k]) > 1e-3f * (1 + std::abs(targetReference.data[k])))
            {
                error = "Animation reference pose or bone proportions differ from the target skeleton at: " + bone.id;
                return false;
            }
    }
    for (auto& clip : model.clips)
    {
        for (auto& track : clip.tracks)
        {
            auto i = model.skeleton.Find(track.bone);
            if (i == NoBone)
            {
                error = "Animation track has no source bone";
                return false;
            }
            track.bone = target.bones[map[i]].id;
        }
        clip.skeleton = target.id;
    }
    for (auto& skin : model.skins)
    {
        for (auto& joint : skin.joints)
            joint = map.at(joint);
        skin.skeleton = target.id;
    }
    model.skeleton = target;
    return model.Validate(error);
}
} // namespace NLS::AnimationCompiler
