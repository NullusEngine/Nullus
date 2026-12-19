#pragma once
#include "AnimationCompilerDef.h"
#include <Animation/ImportSettings.h>

namespace NLS::AnimationCompiler
{
/**
 * @brief Bind animation tracks and skin joints to an equivalent target skeleton.
 * @param model Source animation model, updated in place.
 * @param target Validated target skeleton.
 * @param error Reason for a failed binding.
 * @return True when all tracks and bind poses match.
 */
NLS_ANIMATION_COMPILER_API bool BindAnimationSkeleton(Animation::Model& model,
                                                      const Animation::Skeleton& target, std::string& error);
} // namespace NLS::AnimationCompiler
