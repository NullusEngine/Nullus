#include "AssemblyRender.h"
#include "ExternalReflection.h"
#include "Gen/MetaGenerated.h"
#include <mutex>

namespace NLS
{
    void AssemblyRender::Initialize()
    {
        static std::once_flag initialized;
        std::call_once(initialized, []
        {
            NLS_META_GENERATED_LINK_FUNCTION();
        });
    }
}
