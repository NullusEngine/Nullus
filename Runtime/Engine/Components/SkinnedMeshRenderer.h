#pragma once
#include "Components/Component.h"
#include "Components/AnimatorComponent.h"
#include <Rendering/Animation/SkinnedMeshRenderProxy.h>
#include "Components/SkinnedMeshRenderer.generated.h"
#include <memory>

namespace NLS::Engine
{
CLASS(NLS_ENGINE_API SkinnedMeshRenderer,ComponentMenu("Animation/Skinned Mesh Renderer"),Tag("DisallowMultipleComponent"),Icon("editor.icon.asset.mesh"),
    RequireComponent("NLS::Engine::MeshFilter"),RequireComponent("NLS::Engine::MeshRenderer")):public Component
{
public:
    GENERATED_BODY()
    SkinnedMeshRenderer();
    ~SkinnedMeshRenderer()override;
    void OnCreate()override;
    void OnDestroy()override;
    FUNCTION()
    ObjectRef<AnimationAsset> GetMeshReference()const;
    FUNCTION()
    void SetMeshReference(ObjectRef<AnimationAsset> reference);
    FUNCTION()
    ObjectRef<Component> GetAnimatorReference()const;
    FUNCTION()
    void SetAnimatorReference(ObjectRef<Component> reference);
    bool SetModel(std::shared_ptr<const Animation::Model> model,size_t mesh,std::string& error);
    void PublishPose();
    const std::string& LastError()const{return m_error;}
private:
    PROPERTY(DisplayName("Skinned Mesh"),Getter(GetMeshReference),Setter(SetMeshReference))
    ObjectRef<AnimationAsset> mesh;
    PROPERTY(DisplayName("Animator"),Getter(GetAnimatorReference),Setter(SetAnimatorReference))
    ObjectRef<Component> animator;
    Core::ResourceHandle<AnimationAsset> m_asset;
    std::shared_ptr<const Animation::Model> m_model;
    std::unique_ptr<Render::SkinnedMeshRenderProxy> m_proxy;
    uint64_t m_revision=0;
    size_t m_meshIndex=0;
    std::string m_error;
    std::string m_loadedHash;
};
}
