#include "NativeSceneReadSource.h"
#include <GameObject.h>
#include <SceneSystem/Scene.h>
#include <Components/TransformComponent.h>
#include <Reflection/Type.h>
#include <cmath>
#include <algorithm>
#include <utility>
#include <unordered_set>

namespace NLS::Editor
{
namespace
{
std::string Token(const NLS::Object& object,std::string_view kind)
{
    const auto handle=object.GetHandle();
    return std::string(kind)+":"+std::to_string(handle.instanceID)+":"+std::to_string(handle.generation);
}
std::string Text(std::string_view value,size_t maximum=256)
{
    size_t end=(std::min)(value.size(),maximum);
    // Avoid cutting a UTF-8 scalar in half. Invalid source strings are rejected
    // by canonical wire serialization, never interpreted as commands.
    while(end<value.size() && end>0 && (static_cast<unsigned char>(value[end])&0xc0)==0x80)--end;
    return std::string(value.substr(0,end));
}
Json Property(std::string_view path,std::string_view type,Json value)
{
    return {{"path",path},{"type",type},{"value",std::move(value)}};
}
Json Vector(const Maths::Vector3& value)
{
    Require(std::isfinite(value.x)&&std::isfinite(value.y)&&std::isfinite(value.z),
        "ObjectUnavailable","Native value is not finite");
    return Json::array({value.x,value.y,value.z});
}
Json Rotation(const Maths::Quaternion& value)
{
    Require(std::isfinite(value.x)&&std::isfinite(value.y)&&std::isfinite(value.z)&&std::isfinite(value.w),
        "ObjectUnavailable","Native value is not finite");
    return Json::array({value.x,value.y,value.z,value.w});
}
}
NativeSceneReadSource::NativeSceneReadSource(SceneReader scene,SelectionReader selection)
    :m_sceneReader(std::move(scene)),m_selectionReader(std::move(selection)){}
std::string NativeSceneReadSource::CurrentSceneKey()
{
    const auto* scene=m_sceneReader?m_sceneReader():nullptr;return scene?Token(*scene,"scene"):std::string();
}
Engine::Scene* NativeSceneReadSource::Current() const
{
    auto* scene=m_sceneReader?m_sceneReader():nullptr;
    Require(scene && scene->GetHandle()==m_scene,"SceneChanged","Current scene changed");
    return scene;
}
Json NativeSceneReadSource::CaptureHierarchy(const SceneReadBudget& budget)
{
    budget.Check();m_objects.clear();auto* scene=m_sceneReader?m_sceneReader():nullptr;
    if(!scene){m_scene={};return nullptr;}
    m_scene=scene->GetHandle();const auto& objects=std::as_const(*scene).GetGameObjects();
    Require(objects.size()<=MaxSceneReadObjects,"QueryLimitExceeded","Scene object limit exceeded");
    for(const auto* object:objects){
        budget.Check();if(object && object->IsAlive() && !object->IsEditorTransient() && object->GetScene()==scene)
            m_objects.emplace(Token(*object,"object"),object->GetHandle());
    }
    Json nodes=Json::array();
    for(const auto* object:objects){
        budget.Check();if(!object || !m_objects.count(Token(*object,"object")))continue;
        auto* parent=object->GetParent();Json parentId=nullptr;
        if(parent && parent->GetScene()==scene){const auto id=Token(*parent,"object");if(m_objects.count(id))parentId=id;}
        const auto name=Text(object->GetName());
        nodes.push_back({{"objectId",Token(*object,"object")},{"parentId",parentId},{"name",name},
            {"nameTruncated",name.size()!=object->GetName().size()},{"active",object->IsSelfActive()}});
    }
    return {{"key",Token(*scene,"scene")},{"objects",std::move(nodes)}};
}
Json NativeSceneReadSource::CaptureSelection(const SceneReadBudget& budget)
{
    budget.Check();const auto* scene=Current();auto selection=m_selectionReader?m_selectionReader():EditorReadSelection{};
    Require(selection.objects.size()<=MaxSceneReadObjects,"QueryLimitExceeded","Selection object limit exceeded");
    Json ids=Json::array();std::unordered_set<std::string> seen;
    for(const auto* object:selection.objects){
        budget.Check();if(!object || object->GetScene()!=scene || !object->IsAlive())continue;
        const auto id=Token(*object,"object");if(m_objects.count(id) && seen.insert(id).second)ids.push_back(id);
    }
    Json active=nullptr;
    if(selection.active && selection.active->GetScene()==scene){
        const auto id=Token(*selection.active,"object");if(seen.count(id))active=id;
    }
    return {{"objectIds",std::move(ids)},{"activeObjectId",active}};
}
Json NativeSceneReadSource::ReadObject(std::string_view objectId,const SceneReadBudget& budget)
{
    budget.Check();auto* scene=Current();const auto found=m_objects.find(std::string(objectId));
    if(found==m_objects.end())return nullptr;
    const auto* object=dynamic_cast<Engine::GameObject*>(Object::HandleToPointer(found->second));
    if(!object || object->GetScene()!=scene || !object->IsAlive() || object->IsEditorTransient())return nullptr;
    const auto& components=object->GetComponents();
    Require(components.size()<=MaxSceneReadComponents,"QueryLimitExceeded","Object component limit exceeded");
    Json rows=Json::array();
    for(const auto& component:components){
        budget.Check();if(!component)continue;
        const auto rawType=component->GetType().GetName();const auto type=Text(rawType,128);
        Json properties=Json::array();properties.push_back(Property("enabled","Boolean",component->IsSelfEnabled()));
        // Only these audited native getters are allowed. Never enumerate or
        // invoke arbitrary reflection fields, script properties or custom editors.
        if(const auto* transform=dynamic_cast<const Engine::TransformComponent*>(component.get())){
            properties.push_back(Property("localPosition","Vector3",Vector(transform->GetLocalPosition())));
            properties.push_back(Property("localRotation","Quaternion",Rotation(transform->GetLocalRotation())));
            properties.push_back(Property("localScale","Vector3",Vector(transform->GetLocalScale())));
        }
        Json componentRow={{"componentId",Token(*component,"component")},{"typeName",type},
            {"typeNameTruncated",type.size()!=rawType.size()},{"properties",std::move(properties)}};rows.push_back(std::move(componentRow));
    }
    Json objectProperties=Json::array();objectProperties.push_back(Property("name","String",Text(object->GetName())));objectProperties.push_back(Property("active","Boolean",object->IsSelfActive()));objectProperties.push_back(Property("tag","String",Text(object->GetTag())));objectProperties.push_back(Property("layer","Integer",object->GetLayer()));
    return {{"objectId",std::string(objectId)},{"properties",std::move(objectProperties)},{"components",std::move(rows)},
        {"textTruncated",object->GetName().size()>256 || object->GetTag().size()>256},
        {"coverage","NativeAllowlist"}};
}
}
