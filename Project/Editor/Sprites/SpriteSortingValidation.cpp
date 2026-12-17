#include "SpriteSortingValidation.h"

#if defined(NLS_ENABLE_TEST_HOOKS)
#include "Core/EditorActions.h"
#include "Serialization/SerializedObject.h"
#include "Serialization/NativeReflectionSerializedBackend.h"
#include "Scripting/ManagedScriptDebugSession.h"
#include <Filesystem/FileSystem.h>
#include <Engine/Components/SortingGroupComponent.h>
#include <Engine/Components/SpriteRendererComponent.h>
#include <Engine/Components/CameraComponent.h>
#include <Engine/Rendering/SpriteSceneRenderer.h>
#include <Engine/Rendering/SortingGroupCapture.h>
#include <Engine/Rendering/SceneProxySourceRegistry.h>
#include <Json/json.hpp>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

namespace NLS::Editor
{
namespace
{
namespace C=NLS::Engine;
struct Workflow
{
    std::filesystem::path output;
    std::string originalScene;
    Maths::Vector3 initialPosition;
    std::unique_ptr<Engine::SceneProxySourceRegistry> registry;
    int phase=0,frames=0;
    bool finished=false;
    std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
    nlohmann::json checks=nlohmann::json::array();
    Workflow(){if(const auto* path=std::getenv("NLS_SPRITE_SORTING_VALIDATION_OUTPUT");path&&*path)output=path;}
    void Require(bool value,const char* error){if(!value)throw std::runtime_error(error);}
    void Advance(const char* name)
    {checks.push_back({{"phase",phase},{"check",name}});++phase;frames=0;start=std::chrono::steady_clock::now();}
    void Finish(bool success,std::string error={})
    {
        finished=true;registry.reset();auto pending=output;pending+=".pending";
        {std::ofstream file(pending);file<<nlohmann::json{{"success",success},{"phase",phase},{"error",error},
            {"checks",checks},{"desktopInputInjected",false}}.dump(2)<<'\n';}
        // Fail-fast preserved: the throwing rename aborted Finish; the rewrite still does.
        std::string moveDiagnostics;
        if (!NLS::Core::GetFileSystem().Move(pending.string(), output.string(), &moveDiagnostics))
            throw std::runtime_error("validation report could not be published: " +
                pending.string() + " (" + moveDiagnostics + ")");
    }
    Engine::GameObject* Find(EditorActions& actions,const char* name)
    {auto* scene=actions.GetContext().sceneManager.GetCurrentScene();if(scene)for(auto* object:scene->GetGameObjects())if(object->GetName()==name)return object;return nullptr;}
    void Edit(NLS::Object& object,const char* path,const meta::Variant& value)
    {
        SerializedTargetSet targets;
        targets.targets.push_back(InspectorTargetHandle::FromObject(object,InspectorTargetKind::NativeObject));targets.Normalize();
        SerializedObject serialized(targets,NativeReflectionSerializedBackend::Create());
        Require(serialized.IsValid(),"Native serialized Inspector target unavailable.");
        Require(NativeReflectionSerializedBackend::Resolve(targets.targets.front())==&object,"Inspector resolved a different object from the active Play target.");
        auto edit=serialized.BeginEditSession(path);Require(edit.Preview(value),"Inspector preview failed.");
        if(!edit.Commit())throw std::runtime_error(std::string("Inspector commit failed for ")+path+": "+serialized.GetLastError());
    }
    void Tick(EditorActions& actions)
    {
        if(output.empty()||finished)return;
        if(std::chrono::steady_clock::now()-start>std::chrono::seconds(120))
        {Finish(false,"Sorting Editor workflow stopped making progress. "+actions.GetPlayModeController().GetError());return;}
        auto& manager=actions.GetContext().sceneManager;
        auto& undo=NLS_SERVICE(EditorUndoService);
        if(undo.IsPending())return;
        if(phase==0)
        {
            if(++frames<8)return;
            Require(actions.GetCurrentEditorMode()==EditorActions::EEditorMode::EDIT,"Start from Edit mode.");
            originalScene=manager.GetCurrentSceneSourcePath();
            actions.LoadSceneFromDisk("Scenes/SortingValidation.scene");Advance("opened existing sorting scene");return;
        }
        auto* object=Find(actions,"Group In Front With Prefab Overrides");
        if(phase!=6&&!object)return;
        auto* group=object?object->GetComponent<C::SortingGroupComponent>():nullptr;
        if(phase!=6)Require(group!=nullptr,"Sorting Group component missing after load.");
        if(phase==1)
        {
            if(HasBlockingSceneLoadRendererResourceResolution())return;
            const auto proxies=Engine::CaptureSpriteRenderProxies(manager.GetCurrentScene()->GetFastAccessComponents().sprites);
            size_t count=0;for(const auto& proxy:proxies)count+=bool(proxy);
            if(count!=11)return;
            Require(group->GetSortAtRoot()&&group->GetOrderInLayer()==0,"Prefab group overrides were lost.");
            initialPosition=object->GetTransform()->GetLocalPosition();actions.SelectGameObject(*object);
            auto* marker=Find(actions,"Cyan Runtime Marker");Require(marker!=nullptr,"Scene-only Sprite marker missing.");
            if(marker->GetParent()!=object)
            {
                const auto position=marker->GetTransform()->GetWorldPosition();
                marker->SetParent(*object);marker->GetTransform()->SetWorldPosition(position);
            }
            registry=std::make_unique<Engine::SceneProxySourceRegistry>();
            const auto originalProxies=registry->CaptureSprites(*manager.GetCurrentScene());
            Edit(*group,"root.orderInLayer",meta::Variant(17));Require(group->GetOrderInLayer()==17,"Group Inspector edit did not apply.");
            const auto groupedOrder=[&](const auto& values,int expected)
            {
                bool found=false;
                for(const auto& proxy:values)if(proxy->sortingGroups&&!proxy->sortingGroups->empty()&&proxy->sortingGroups->back().stableId==uint64_t(group->GetInstanceID()))
                {found=true;Require(proxy->sortingGroups->back().order==expected,"Cached Sprite group order did not change.");}
                Require(found,"Expected grouped Sprite proxies are missing.");
            };
            groupedOrder(registry->CaptureSprites(*manager.GetCurrentScene()),17);groupedOrder(originalProxies,0);
            auto* center=Find(actions,"Red Center Sort Point");Require(center!=nullptr,"Sort point Sprite missing.");
            auto* renderer=center->GetComponent<C::SpriteRendererComponent>();Require(renderer!=nullptr,"Sprite renderer missing.");
            renderer->SetSortPointValue(1);renderer->SetDrawModeValue(1);renderer->SetSize({2,3});
            bool cacheVerified=false;
            for(const auto& proxy:registry->CaptureSprites(*manager.GetCurrentScene()))if(proxy->ownerId==uint64_t(center->GetInstanceID()))
            {Require(proxy->sortFromPivot&&proxy->sliced&&proxy->size==Maths::Vector2(2,3),"Cached Sprite sort point/draw mode/size did not change.");cacheVerified=true;}
            Require(cacheVerified,"Cached Sprite property snapshot missing.");
            renderer->SetSortPointValue(0);renderer->SetDrawModeValue(0);renderer->SetSize({1,1});
            Require(undo.RequestUndo().Succeeded()&&group->GetOrderInLayer()==0,"Group Undo did not restore the value.");
            Require(undo.RequestRedo().Succeeded()&&group->GetOrderInLayer()==17,"Group Redo did not restore the value.");
            Require(undo.RequestUndo().Succeeded()&&group->GetOrderInLayer()==0,"Final Undo did not restore the baseline.");
            Require(actions.SaveCurrentSceneTo(manager.GetCurrentSceneSourcePath()),"Cannot save Sorting Group Prefab scene.");
            actions.LoadSceneFromDisk("Scenes/SortingValidation.scene");Advance("live Inspector edit Undo Redo save and reopen");return;
        }
        if(phase==2)
        {
            if(HasBlockingSceneLoadRendererResourceResolution()||++frames<5)return;
            if(const auto& build=actions.GetContext().managedScriptDebugSession)
            {
                if(build->HasPendingBuild())return;
                if(!build->GetLastStatus().Succeeded())throw std::runtime_error(build->GetLastStatus().message);
            }
            Require(group->GetSortAtRoot()&&group->GetOrderInLayer()==0,"Saved group fields changed after reopening.");
            Require(Find(actions,"Cyan Runtime Marker")&&Find(actions,"Cyan Runtime Marker")->GetParent()==object,"Scene-only Sprite child did not survive Prefab save/reopen.");
            auto* view=Find(actions,"Sorting Axis Camera");Require(view!=nullptr,"Sorting Camera missing.");
            Require(view->GetComponent<C::CameraComponent>()->GetTransparencySortModeValue()==1,"Camera axis mode lost on disk.");
            actions.StartPlaying();Advance("saved scene reopened with group and camera fields");return;
        }
        if(phase==3)
        {
            if(actions.GetPlayModeController().GetState()==PlaySessionState::Edit&&!actions.GetPlayModeController().GetError().empty())
                throw std::runtime_error(actions.GetPlayModeController().GetError());
            if(actions.GetCurrentEditorMode()!=EditorActions::EEditorMode::PLAY||++frames<8)return;
            actions.SelectGameObject(*object);Edit(*group,"root.orderInLayer",meta::Variant(-9));
            auto moved=initialPosition;moved.y+=.3f;
            Edit(*object->GetTransform(),"root.localPosition",meta::Variant(moved));
            Advance("Inspector group and Transform edits committed during Play");return;
        }
        if(phase==4)
        {
            if(++frames<8)return;
            Require(group->GetOrderInLayer()==-9,"Play edit was overwritten.");
            Require(std::abs(object->GetTransform()->GetLocalPosition().y-initialPosition.y-.3f)<.0001f,"Play Transform edit did not persist.");
            Require(undo.RequestUndo().Succeeded(),"Play Transform Undo failed.");
            Require(std::abs(object->GetTransform()->GetLocalPosition().y-initialPosition.y)<.0001f,"Play Transform Undo did not restore position.");
            Require(undo.RequestUndo().Succeeded()&&group->GetOrderInLayer()==0,"Play Group Undo failed.");
            Require(undo.RequestRedo().Succeeded()&&group->GetOrderInLayer()==-9,"Play Group Redo failed.");
            Require(undo.RequestRedo().Succeeded(),"Play Transform Redo failed.");
            Require(std::abs(object->GetTransform()->GetLocalPosition().y-initialPosition.y-.3f)<.0001f,"Play Transform Redo did not restore position.");
            Engine::SortingGroupCaptureContext capture;const auto scopes=capture.Capture(*object);
            Require(scopes&&scopes->size()==1&&scopes->back().order==-9,"Play group render snapshot did not change.");
            Require(std::abs(scopes->back().worldPosition[1]-initialPosition.y-.3f)<.0001f,"Play render Transform snapshot did not change.");
            actions.StopPlaying();Advance("Play Undo Redo and immutable render capture passed; Stop was requested");return;
        }
        if(phase==5)
        {
            if(actions.GetCurrentEditorMode()!=EditorActions::EEditorMode::EDIT||++frames<5)return;
            Require(group->GetOrderInLayer()==0&&group->GetSortAtRoot(),"Stop did not restore Edit group state.");
            Require(std::abs(object->GetTransform()->GetLocalPosition().y-initialPosition.y)<.0001f,"Stop did not restore Edit Transform.");
            Require(!manager.IsPlaySandboxActive(),"Play sandbox survived Stop.");
            actions.LoadSceneFromDisk(originalScene,true);Advance("Stop restored Edit scene; original scene reopened");return;
        }
        if(phase==6)
        {
            if(manager.GetCurrentSceneSourcePath()!=originalScene||HasBlockingSceneLoadRendererResourceResolution()||++frames<5)return;
            Finish(true);
        }
    }
};
}
void TickSpriteSortingValidation(EditorActions& actions)
{
    static Workflow workflow;
    try{workflow.Tick(actions);}catch(const std::exception& error){workflow.Finish(false,error.what());}
}
}
#endif
