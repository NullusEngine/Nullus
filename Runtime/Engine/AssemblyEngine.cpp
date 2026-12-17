#include "AssemblyEngine.h"
#include "Components/Component.h"
#include "Components/TransformComponent.h"
#include "Components/CameraComponent.h"
#include "Components/LightComponent.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Components/SkyBoxComponent.h"
#include "GameObject.h"
#include "Gen/MetaGenerated.h"
#include "SceneSystem/Scene.h"
#include "Serialize/ExternalReflection.h"
#include "Reflection/ReflectionModule.h"
#include <mutex>

namespace NLS::Engine
{
namespace
{
    void DeclareEngineTypeKinds(NLS::meta::ReflectionDatabase &db)
    {
        using NLS::meta::TypeKind;
        db.DeclareTypeKind(NLS_TYPEIDOF(NLS::Engine::AnimationCurve), TypeKind::AnimationCurve);
        db.DeclareTypeKind(NLS_TYPEIDOF(NLS::Engine::Gradient), TypeKind::Gradient);
        db.DeclareTypeKind(NLS_TYPEIDOF(NLS::Engine::ExposedReference), TypeKind::ExposedReference);
    }

    struct EngineTypeKindRegistrar
    {
        EngineTypeKindRegistrar()
        {
            NLS::meta::ReflectionModuleRegistry::AddKindDeclarations(&DeclareEngineTypeKinds);
        }
    };

    const EngineTypeKindRegistrar gEngineTypeKindRegistrar;
}

void AssemblyEngine::Initialize()
{
    static std::once_flag initialized;
    std::call_once(initialized, []
    {
        NLS_META_GENERATED_LINK_FUNCTION();
    });
}
} // namespace NLS::Engine
