#include "Icons/ComponentIcons.h"

#include <atomic>
#include <set>
#include <vector>

#include <Components/CameraComponent.h>
#include <Components/LightComponent.h>
#include <Components/TransformComponent.h>
#include <GameObject.h>
#include <Reflection/MetaManager.h>
#include <Reflection/RuntimeMetaProperties.h>
#include <Scripting/ScriptTypes.h>
#include <Scripting/ScriptComponent.h>

#include "Icons/Generated/IconIds.generated.h"

namespace NLS::Editor
{
namespace
{
std::atomic_uint64_t iconRevision{0};
}

void SetGameObjectIcon(Engine::GameObject& object, const std::string& id)
{
    if (object.GetIconId() == id)
        return;
    object.SetIconId(id);
    iconRevision.fetch_add(1, std::memory_order_relaxed);
}

uint64_t GetGameObjectIconRevision()
{
    return iconRevision.load(std::memory_order_relaxed);
}

IconId ResolveGameObjectIcon(const Engine::GameObject& object)
{
    if (IconRegistry::IsValidId(object.GetIconId()))
        return IconId::FromRuntime(object.GetIconId());
    if (object.GetComponent<Engine::CameraComponent>())
        return ToolbarCamera;
    if (const auto* light = object.GetComponent<Engine::LightComponent>())
    {
        switch (light->GetLightType())
        {
            case Render::ELightType::POINT:
                return SceneLightPoint;
            case Render::ELightType::DIRECTIONAL:
                return SceneLightDirectional;
            case Render::ELightType::SPOT:
                return SceneLightSpot;
            case Render::ELightType::AMBIENT_BOX:
                return SceneLightAmbientBox;
            case Render::ELightType::AMBIENT_SPHERE:
                return SceneLightAmbientSphere;
        }
    }
    for (const auto& component : object.GetComponents())
    {
        if (!component || component.get() == object.GetTransform())
            continue;
        const auto icon = ResolveComponentIcon(*component);
        if (icon != AssetDefault)
            return icon;
    }
    return AssetDefault;
}

IconId ResolveComponentIcon(const Engine::Component& component)
{
    const NLS::Scripting::ScriptTypeDescriptor* scriptType = nullptr;
    if (const auto* script = dynamic_cast<const NLS::Scripting::ScriptComponent*>(&component))
    {
        scriptType = script->GetScriptTypeDescriptor();
        if (const auto* runtime = script->GetRuntime())
            if (const auto* backend = runtime->GetBackend(script->GetScriptAsset().language))
                if (const auto* concreteType = backend->FindScriptType(script->GetScriptAsset().scriptType);
                    concreteType != nullptr && !concreteType->iconId.empty())
                    scriptType = concreteType;
    }
    return ResolveComponentIcon(component.GetType(), scriptType);
}

IconId ResolveComponentIcon(const meta::Type& componentType, const NLS::Scripting::ScriptTypeDescriptor* scriptType)
{
    if (scriptType != nullptr && IconRegistry::IsValidId(scriptType->iconId))
        return IconId::FromRuntime(scriptType->iconId);

    // The reflection table owns the base graph, so this no longer keeps its own
    // pending/visited walk. Nearest declaration wins: the component itself,
    // then its bases breadth-first.
    std::vector<meta::Type> candidates {componentType};
    const auto bases = componentType.GetBaseTypes(true);
    candidates.insert(candidates.end(), bases.begin(), bases.end());

    for (const auto& type : candidates)
    {
        if (!type.IsValid())
            continue;
        if (const auto* icon = type.GetMeta().GetProperty<meta::Icon>();
            icon != nullptr && IconRegistry::IsValidId(icon->value))
            return IconId::FromRuntime(icon->value);
    }
    return AssetDefault;
}
} // namespace NLS::Editor
