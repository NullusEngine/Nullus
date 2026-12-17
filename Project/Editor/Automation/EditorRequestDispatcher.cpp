#include "EditorRequestDispatcher.h"

namespace NLS::Editor
{
Json CapabilityManifest(bool sceneReads)
{
    Json tools=Json::array();for(const char* id:{"editor_get_status","editor_get_capabilities","editor_get_readiness"})tools.push_back({{"toolId",id},{"permissionClass","ReadOnly"},{"requires","MainThread"}});
    if(sceneReads)for(const char* id:{"editor_get_scene","editor_get_scene_hierarchy","editor_get_selection","editor_get_object"})tools.push_back({{"toolId",id},{"permissionClass","ReadOnly"},{"requires","MainThread"}});
    return {{"schemaVersion",2},{"version",2},{"tools",tools}};
}
EditorRequestDispatcher::EditorRequestDispatcher(Json trust,std::shared_ptr<EditorSceneQueries> sceneReads):m_trust(std::move(trust)),m_sceneReads(std::move(sceneReads)),m_owner(std::this_thread::get_id()){}
void EditorRequestDispatcher::Connect(Json identity)
{
    std::lock_guard lock(m_mutex);Require(!m_stopping,"Cancelled","Dispatcher stopped");m_pending.clear();m_rechecks.clear();m_completions.clear();m_consumed.clear();m_identity=std::move(identity);m_online=true;
}
void EditorRequestDispatcher::Verify(const Entry& e,int64_t now,bool consume)
{
    Require(m_online&&!m_stopping,"PermissionDenied","Online authorization required");const auto&c=e.command;
    ObjectKeys(c,{"deliveryId","deadline","target","grant","permit","parameters"});Deadline(c.at("deadline"),now);
    const auto&target=c.at("target");
    for(const auto*key:{"projectId","workspaceId","sessionGeneration"})Require(target.at(key)==m_identity.at(key),"ScopeMismatch","Editor binding changed");
    Require(target.at("editorInstanceId")==m_identity.at("instanceId"),"ScopeMismatch","Editor instance changed");
    Require(c.at("permit").at("scope")==c.at("grant").at("scope"),"ScopeMismatch","Permit/Grant scope differs");
    EditorGrantVerifier verifier(m_trust,target);verifier.ApplyRevocation(e.snapshot,e.challenge,now);verifier.VerifyGrant(c.at("grant"),now);verifier.VerifyInvocation(c.at("permit"),c.at("parameters"),now);
    const std::string tool=target.at("toolId");const bool sceneRead=IsSceneReadTool(tool);
    const bool read=tool=="editor_get_status"||tool=="editor_get_capabilities"||tool=="editor_get_readiness"||(sceneRead&&m_sceneReads!=nullptr);
    if(sceneRead)VerifySceneReadResource(tool,target,c.at("parameters"));
    Require((read&&c.at("grant").at("scope").at("permissionClass")=="ReadOnly")||m_testHandlers.count(tool),"PermissionDenied","No production write handler");
    const std::string permit=c.at("permit").at("permitId"),operation=target.at("operationId");
    Require(!m_consumed.count(permit)&&!m_consumed.count(operation),"ReplayDetected","Replay detected");
    Require(m_consumed.size()<2048,"HostBusy","Replay ledger full; reconnect required");if(consume){m_consumed.insert(permit);m_consumed.insert(operation);}
}
void EditorRequestDispatcher::Enqueue(Json command,Json snapshot,std::string challenge)
{
    std::lock_guard lock(m_mutex);Require(m_pending.size()<8&&m_completions.size()<16,"QueueFull","Main-thread inbox full");
    Entry e{std::move(command),std::move(snapshot),std::move(challenge)};Verify(e,UtcMillis(),false);const std::string id=e.command.at("deliveryId");Require(!m_pending.count(id),"ReplayDetected","Duplicate delivery");m_pending.emplace(id,std::move(e));
}
void EditorRequestDispatcher::Finish(const std::string&id,Json result,std::string code)
{
    m_completions.push_back({{"deliveryId",id},{"outcome",{{"ok",code.empty()},{"result",std::move(result)},{"error",code.empty()?Json(nullptr):StructuredError(code)}}}});
}
void EditorRequestDispatcher::Tick(const Json&facts,const Json&manifest)
{
    Require(std::this_thread::get_id()==m_owner,"StateConflict","Dispatcher must execute on its owner thread");
    const auto start=std::chrono::steady_clock::now();std::lock_guard lock(m_mutex);size_t count=0;
    for(auto it=m_pending.begin();it!=m_pending.end()&&count<4;)
    {
        if(std::chrono::steady_clock::now()-start>std::chrono::microseconds(500))break;
        auto&e=it->second;const auto id=it->first;
        try
        {
            Deadline(e.command.at("deadline"),UtcMillis());Require(m_online&&!m_stopping,"Cancelled","Connection closed");
            if(e.phase==Phase::Queued){Verify(e,UtcMillis(),false);e.phase=Phase::Rechecking;m_rechecks.push_back({{"deliveryId",id},{"challenge",RandomHex(32)}});++it;continue;}
            if(e.phase==Phase::Rechecking){++it;continue;}
            Verify(e,UtcMillis(),true);const std::string tool=e.command.at("target").at("toolId");
            Json result={{"source","EditorMainThread"},{"instanceId",m_identity.at("instanceId")},{"sessionGeneration",m_identity.at("sessionGeneration")},{"heartbeat",facts.at("heartbeat")},{"observedAt",Timestamp(UtcMillis())}};
            if(tool=="editor_get_status")result["readiness"]=facts.at("readiness");
            else if(tool=="editor_get_readiness")result["readiness"]=facts.at("readiness");
            else if(tool=="editor_get_capabilities")result["manifest"]=manifest;
            else if(IsSceneReadTool(tool)){
                Require(m_sceneReads!=nullptr,"PermissionDenied","Scene reads unavailable");
                Require(facts.at("readiness").at("projectLoaded")==true&&facts.at("readiness").at("servicesReady")==true,
                    "SceneUnavailable","Project services are not ready");
                result["read"]=m_sceneReads->Query(tool,e.command.at("parameters"));
                result["resourcesReady"]=facts.at("readiness").at("resourcesReady");
                result["pendingResources"]=facts.at("readiness").at("pendingResources");
            }
            else result["testResult"]=m_testHandlers.at(tool)(e.command.at("parameters"));
            Finish(id,std::move(result),{});
        }catch(const Failure&error){
            Finish(id,nullptr,error.code);
        }catch(...){Finish(id,nullptr,"InvalidSchema");}
        it=m_pending.erase(it);++count;
    }
}
std::vector<Json> EditorRequestDispatcher::TakeRechecks(){std::lock_guard lock(m_mutex);std::vector<Json> out;out.swap(m_rechecks);return out;}
void EditorRequestDispatcher::Rechecked(const std::string&id,Json snapshot,std::string challenge){std::lock_guard lock(m_mutex);const auto it=m_pending.find(id);if(it==m_pending.end())return;it->second.snapshot=std::move(snapshot);it->second.challenge=std::move(challenge);it->second.phase=Phase::Executable;}
void EditorRequestDispatcher::Cancel(const std::string&id,std::string code){std::lock_guard lock(m_mutex);if(m_pending.erase(id))Finish(id,nullptr,std::move(code));}
std::vector<Json> EditorRequestDispatcher::TakeCompletions(){std::lock_guard lock(m_mutex);std::vector<Json> out;out.swap(m_completions);return out;}
void EditorRequestDispatcher::Disconnect(){std::lock_guard lock(m_mutex);m_online=false;m_pending.clear();m_rechecks.clear();m_completions.clear();}
void EditorRequestDispatcher::Stop(){Disconnect();std::lock_guard lock(m_mutex);m_stopping=true;m_identity=Json();}
size_t EditorRequestDispatcher::Pending()const{std::lock_guard lock(m_mutex);return m_pending.size();}
#ifdef NULLUS_AUTOMATION_TESTING
void EditorRequestDispatcher::InstallTestHandler(std::string tool,Handler handler){std::lock_guard lock(m_mutex);Require(!m_online,"StateConflict","Test handler registration is construction-only");m_testHandlers.emplace(std::move(tool),std::move(handler));}
#endif
}
