#include "AssemblyAnimation.h"

#include "Gen/MetaGenerated.h"

#include <mutex>

namespace NLS::Animation
{
void AssemblyAnimation::Initialize()
{
    static std::once_flag initialized;
    std::call_once(initialized, []
    {
        NLS_META_GENERATED_LINK_FUNCTION();
    });
}
}
