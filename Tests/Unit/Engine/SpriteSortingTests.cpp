#include <gtest/gtest.h>
#include <Rendering/Sprites/SpriteSorting.h>
#include <Rendering/Entities/Camera.h>
#include <Rendering/FrameGraph/ExternalResourceBridge.h>
#include <Engine/Rendering/SortingGroupCapture.h>
#include <Engine/Rendering/SceneProxySourceRegistry.h>
#include <Engine/Components/MeshRenderer.h>
#include <Engine/Components/SortingGroupComponent.h>
#include <Engine/Components/SpriteRendererComponent.h>
#include <Engine/Components/CameraComponent.h>
#include <Engine/GameObject.h>
#include <Engine/SceneSystem/Scene.h>
#include <Engine/Serialize/ObjectGraphSerializer.h>
#include <Engine/Serialize/ObjectGraphInstantiator.h>
#include <Math/Transform.h>
#include <limits>

namespace
{
namespace S=NLS::Render;
namespace E=NLS::Engine;
S::SpriteSortingScopesPtr Group(int order,uint64_t id,float y=0)
{return std::make_shared<const S::SpriteSortingScopes>(S::SpriteSortingScopes{{0,order,id,{0,y,0}}});}
TEST(SpriteSorting, GroupsRemainAtomicWhileChildrenKeepTheirOwnLayerOrderAndStableTies)
{
    NLS::Maths::Transform pose;NLS::Render::Camera camera(&pose);camera.CacheMatrices(100,100);
    const auto a=Group(0,100),b=Group(1,200);
    std::vector<S::SpriteBatchItem> input{
        {S::BuildSpriteSortKey({0,100,999,11},a,camera),{},0},
        {S::BuildSpriteSortKey({0,-100,-999,22},b,camera),{},1},
        {S::BuildSpriteSortKey({0,-100,-999,12},a,camera),{},2},
        {S::BuildSpriteSortKey({0,-100,10,10},a,camera),{},3}};
    const auto result=S::BuildSpriteBatches(input);ASSERT_EQ(result.sorted.size(),4);
    EXPECT_EQ(result.sorted[0].sourceIndex,3);EXPECT_EQ(result.sorted[1].sourceIndex,2);
    EXPECT_EQ(result.sorted[2].sourceIndex,0);EXPECT_EQ(result.sorted[3].sourceIndex,1);
    EXPECT_EQ(result.batches.size(),1);
}
TEST(SpriteSorting, NestedGroupsAndForeignMembersSplitAtTheirHierarchicalPosition)
{
    NLS::Maths::Transform pose;NLS::Render::Camera camera(&pose);camera.CacheMatrices(100,100);
    const auto root=Group(0,100);
    auto nested=std::make_shared<S::SpriteSortingScopes>(*root);nested->push_back({0,1,200,{0,99,0}});
    const auto first=S::BuildSpriteSortKey({0,0,0,1},root,camera);
    const auto middle=S::BuildSpriteSortKey({0,0,0,2},nested,camera);
    const auto last=S::BuildSpriteSortKey({0,2,0,3},root,camera);
    std::vector<S::SpriteBatchItem> items{{last,{},0},{first,{},1}};
    const std::array barriers{middle};const auto result=S::BuildSpriteBatches(items,16384,barriers);
    ASSERT_EQ(result.batches.size(),2);EXPECT_EQ(result.orderingBreaks,1);
    EXPECT_TRUE(S::SpriteSortLess(first,middle));EXPECT_TRUE(S::SpriteSortLess(middle,last));
    const auto nestedChild=S::BuildSpriteSortKey({0,10000,-100,4},nested,camera);
    EXPECT_TRUE(S::SpriteSortLess(nestedChild,last));
}
TEST(SpriteSorting, InvalidInternalDistancesAreRejectedBeforeSortAndExternalBarrierProcessing)
{
    S::SpriteSortKey invalid{0,0,1,5};invalid.members=std::make_shared<const std::vector<S::SpriteSortNode>>(
        std::vector<S::SpriteSortNode>{{0,0,std::numeric_limits<float>::quiet_NaN(),9}});
    std::vector<S::SpriteBatchItem> items{{invalid,{},0},{{0,0,1,1},{},1}};
    const std::array barriers{invalid};const auto result=S::BuildSpriteBatches(items,100,barriers);
    EXPECT_EQ(result.culled,1);ASSERT_EQ(result.sorted.size(),1);EXPECT_EQ(result.sorted[0].sourceIndex,1);
}
TEST(SpriteSorting, CameraCustomAxisNormalizesRejectsInvalidInputAndKeepsHistoricalDefault)
{
    NLS::Maths::Transform pose;NLS::Render::Camera camera(&pose);camera.CacheMatrices(100,100);
    EXPECT_EQ(camera.GetTransparencySortMode(),0);
    const NLS::Maths::Vector3 p{1,2,-3};const auto old=camera.GetViewMatrix()*NLS::Maths::Vector4(p.x,p.y,p.z,1);
    EXPECT_FLOAT_EQ(camera.GetTransparencySortDistance(p),-old.z);
    camera.SetTransparencySortAxis({0,2,0});camera.SetTransparencySortMode(1);
    EXPECT_FLOAT_EQ(camera.GetTransparencySortDistance(p),2);
    camera.SetTransparencySortAxis({0,0,0});camera.SetTransparencySortAxis({0,std::numeric_limits<float>::infinity(),0});
    camera.SetTransparencySortMode(99);EXPECT_EQ(camera.GetTransparencySortMode(),1);
    EXPECT_FLOAT_EQ(camera.GetTransparencySortDistance(p),2);
    const S::SpriteSortKey top{0,0,camera.GetTransparencySortDistance({0,3,0}),1};
    const S::SpriteSortKey bottom{0,0,camera.GetTransparencySortDistance({0,1,0}),2};
    EXPECT_TRUE(S::SpriteSortLess(top,bottom));
    NLS::Render::FrameDescriptor frame;frame.camera=&camera;frame.renderWidth=frame.renderHeight=100;
    const auto frozen=NLS::Render::FreezeFrameDescriptor(frame);
    camera.SetTransparencySortMode(0);camera.SetTransparencySortAxis({1,0,0});
    EXPECT_EQ(frozen.descriptor.camera->GetTransparencySortMode(),1);
    EXPECT_FLOAT_EQ(frozen.descriptor.camera->GetTransparencySortDistance(p),2);
    EXPECT_EQ(frozen.descriptor.camera,frozen.camera.get());
}
TEST(SpriteSorting, CaptureHonorsNestedRootOverridesDisableReparentAndImmutableOldValues)
{
    E::Scene scene;auto& root=scene.CreateGameObject("Group");
    root.GetTransform()->SetLocalPosition({0,3,0});auto* outer=root.AddComponent<E::SortingGroupComponent>();outer->SetOrderInLayer(7);
    auto& child=scene.CreateGameObject("Nested");child.SetParent(root);auto* inner=child.AddComponent<E::SortingGroupComponent>();inner->SetOrderInLayer(2);
    auto& leaf=scene.CreateGameObject("Leaf");leaf.SetParent(child);
    E::SortingGroupCaptureContext initial;const auto before=initial.Capture(leaf);ASSERT_TRUE(before);ASSERT_EQ(before->size(),2);
    EXPECT_EQ((*before)[0].order,7);EXPECT_EQ((*before)[1].order,2);EXPECT_FLOAT_EQ((*before)[0].worldPosition[1],3);
    inner->SetSortAtRoot(true);E::SortingGroupCaptureContext detached;
    const auto onlyInner=detached.Capture(leaf);ASSERT_TRUE(onlyInner);ASSERT_EQ(onlyInner->size(),1);EXPECT_EQ(onlyInner->front().order,2);
    inner->SetEnabled(false);E::SortingGroupCaptureContext disabled;
    const auto onlyOuter=disabled.Capture(leaf);ASSERT_TRUE(onlyOuter);ASSERT_EQ(onlyOuter->size(),1);EXPECT_EQ(onlyOuter->front().order,7);
    leaf.DetachFromParent();E::SortingGroupCaptureContext reparented;EXPECT_FALSE(reparented.Capture(leaf));
    EXPECT_EQ(before->size(),2);EXPECT_EQ((*before)[0].order,7);EXPECT_EQ((*before)[1].order,2);
}
TEST(SpriteSorting, GroupEditsRefreshCachedMeshPayloadsAndRetainOldImmutableMembership)
{
    E::Scene scene;auto& root=scene.CreateGameObject("Group");
    auto* group=root.AddComponent<E::SortingGroupComponent>();
    auto& child=scene.CreateGameObject("Mesh member");child.SetParent(root);child.AddComponent<E::MeshRenderer>();
    E::SceneProxySourceRegistry registry;
    const auto initial=registry.Collect(scene,{});ASSERT_EQ(initial.commands.size(),1u);
    const auto old=initial.commands.front().payload.sortingGroups;ASSERT_TRUE(old);ASSERT_EQ(old->size(),1u);
    EXPECT_TRUE(registry.Collect(scene,{}).Empty());
    group->SetOrderInLayer(7);const auto changed=registry.Collect(scene,{});ASSERT_EQ(changed.commands.size(),1u);
    EXPECT_EQ(changed.commands.front().kind,E::SceneProxyCommandKind::UpdatePayload);
    ASSERT_TRUE(changed.commands.front().payload.sortingGroups);EXPECT_EQ(changed.commands.front().payload.sortingGroups->front().order,7);
    EXPECT_EQ(old->front().order,0);
    root.GetTransform()->SetLocalPosition({0,3,0});const auto moved=registry.Collect(scene,{});ASSERT_EQ(moved.commands.size(),1u);
    ASSERT_TRUE(moved.commands.front().payload.sortingGroups);EXPECT_FLOAT_EQ(moved.commands.front().payload.sortingGroups->front().worldPosition[1],3);
    EXPECT_FLOAT_EQ(old->front().worldPosition[1],0);
    group->SetEnabled(false);const auto disabled=registry.Collect(scene,{});ASSERT_EQ(disabled.commands.size(),1u);
    EXPECT_FALSE(disabled.commands.front().payload.sortingGroups);
}
TEST(SpriteSorting, ReflectedGroupSortPointAndCameraRoundTripWithoutChangingLegacyDefaults)
{
    E::Scene scene;auto& root=scene.CreateGameObject("Group");auto* group=root.AddComponent<E::SortingGroupComponent>();
    group->SetOrderInLayer(13);group->SetSortAtRoot(true);
    auto& object=scene.CreateGameObject("Sprite");object.SetParent(root);auto* sprite=object.AddComponent<E::SpriteRendererComponent>();
    EXPECT_EQ(sprite->GetSortPointValue(),0);sprite->SetSortPointValue(1);sprite->SetSortPointValue(99);EXPECT_EQ(sprite->GetSortPointValue(),1);
    auto& view=scene.CreateGameObject("View");auto* camera=view.AddComponent<E::CameraComponent>();
    camera->SetTransparencySortModeValue(1);camera->SetTransparencySortAxis({0,4,0});
    auto restored=E::ObjectGraphInstantiator::InstantiateScene(E::ObjectGraphSerializer::SerializeScene(scene));ASSERT_TRUE(restored);
    bool foundGroup=false,foundSprite=false,foundCamera=false;
    for(const auto& entry:restored->GetGameObjects())
    {
        if(auto* item=entry->GetComponent<E::SortingGroupComponent>()){foundGroup=true;EXPECT_EQ(item->GetOrderInLayer(),13);EXPECT_TRUE(item->GetSortAtRoot());}
        if(auto* item=entry->GetComponent<E::SpriteRendererComponent>()){foundSprite=true;EXPECT_EQ(item->GetSortPointValue(),1);}
        if(auto* item=entry->GetComponent<E::CameraComponent>()){foundCamera=true;EXPECT_EQ(item->GetTransparencySortModeValue(),1);EXPECT_FLOAT_EQ(item->GetTransparencySortAxis().y,1);}
    }
    EXPECT_TRUE(foundGroup);EXPECT_TRUE(foundSprite);EXPECT_TRUE(foundCamera);
}
}
