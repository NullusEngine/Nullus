#include "SortingGroupCapture.h"
#include "Assets/SpriteProjectSettings.h"
#include "Components/SortingGroupComponent.h"
#include "Components/TransformComponent.h"
#include "GameObject.h"
#include "SceneSystem/Scene.h"
#include <Math/Vector4.h>

namespace NLS::Engine
{
SortingGroupCaptureContext::SortingGroupCaptureContext(std::shared_ptr<const Core::SpriteSortingLayers> layers)
    :m_layers(layers?std::move(layers):CaptureSpriteSortingLayers()) {}
Render::SpriteSortingScopesPtr SortingGroupCaptureContext::Capture(GameObject& owner)
{
    std::vector<GameObject*> chain;Render::SpriteSortingScopesPtr result;
    for(auto* object=&owner;object;object=object->GetParent())
    {
        if(const auto found=m_captured.find(uint64_t(object->GetInstanceID()));found!=m_captured.end())
        {result=found->second;break;}
        chain.push_back(object);
        if(const auto* group=object->GetComponent<SortingGroupComponent>();
            group&&group->IsActiveAndEnabled()&&group->GetSortAtRoot())break;
    }
    for(auto it=chain.rbegin();it!=chain.rend();++it)
    {
        auto* object=*it;
        if(const auto* group=object->GetComponent<SortingGroupComponent>();group&&group->IsActiveAndEnabled())
        {
            auto path=std::make_shared<Render::SpriteSortingScopes>();if(result)*path=*result;
            auto world=object->GetTransform()->GetWorldMatrix();
            if(const auto* scene=object->GetScene();scene&&scene->IsPlaying()&&scene->GetPhysicsSettings().interpolate)
                world=scene->CapturePhysicsPresentationTransform(*object).worldMatrix;
            const auto position=world*Maths::Vector4(0,0,0,1);
            path->push_back({m_layers->ResolveRank(group->GetSortingLayer()),group->GetOrderInLayer(),
                uint64_t(group->GetInstanceID()),{position.x,position.y,position.z}});
            result=std::move(path);
        }
        m_captured[uint64_t(object->GetInstanceID())]=result;
    }
    return result;
}
}
