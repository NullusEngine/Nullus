#include "AssemblyCore.h"
#include "Serialize/Serializer.h"
#include "Serialize/CommonSerialize.h"
#include "MetaGenerated.h"
#include "Assets/AssetTypeRegistry.h"
#include <Input/InputDef.h>
#include <Math/AssemblyMath.h>
#include <mutex>

namespace NLS
{
void AssemblyCore::Initialize()
{
    static std::once_flag initialized;
    std::call_once(initialized, []
    {
        AssemblyMath::Initialize();
        Input::InitializeReflection();
        NLS_META_GENERATED_LINK_FUNCTION();
        Core::AssetTypeRegistry::RegisterReflectedTypes();
        Serializer::Instance()->AddHandler<CommonValueHandler>();
    });
}
}
