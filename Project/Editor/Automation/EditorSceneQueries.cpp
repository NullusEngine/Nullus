#include "EditorSceneQueries.h"
#include <algorithm>
#include <regex>

namespace NLS::Editor
{
namespace
{
void BoundedInteger(const Json& value, size_t maximum)
{
    Require(value.is_number_integer() && value >= 0 && value <= maximum,
        "InvalidSchema", "Query integer is out of range");
}
void String(const Json& value, size_t maximum)
{
    Require(value.is_string() && !value.get_ref<const std::string&>().empty() &&
        value.get_ref<const std::string&>().size() <= maximum, "InvalidSchema", "Query string is invalid");
}
Json Page(const Json& values, const Json& parameters)
{
    const size_t offset=parameters.at("offset"), limit=parameters.at("limit");
    Require(offset<=values.size(),"InvalidSchema","Query offset is outside the snapshot");
    const auto end=(std::min)(offset+limit,values.size());Json page=Json::array();
    for(auto i=offset;i<end;++i)page.push_back(values.at(i));
    return {{"items",std::move(page)},{"total",values.size()},
        {"nextOffset",end<values.size()?Json(end):Json(nullptr)}};
}
}
void SceneReadBudget::Check() const
{
    Require(std::chrono::steady_clock::now()<m_end,"QueryBudgetExceeded","Scene read budget exhausted");
}
bool IsSceneReadTool(std::string_view tool)
{
    return tool=="editor_get_scene" || tool=="editor_get_scene_hierarchy" ||
        tool=="editor_get_selection" || tool=="editor_get_object";
}
void ValidateSceneReadParameters(std::string_view tool,const Json& p)
{
    Require(IsSceneReadTool(tool),"PermissionDenied","Unknown scene read");
    if(tool=="editor_get_scene"){ObjectKeys(p,{});return;}
    if(tool=="editor_get_object")ObjectKeys(p,{"sceneId","expectedRevision","objectId","expectedObjectRevision"});
    else if(tool=="editor_get_selection")ObjectKeys(p,{"sceneId","expectedRevision","offset","limit","expectedSelectionRevision"});
    else ObjectKeys(p,{"sceneId","expectedRevision","offset","limit"});
    String(p.at("sceneId"),36);String(p.at("expectedRevision"),71);
    static const std::regex id("^[0-9a-f]{8}-[0-9a-f]{4}-[1-5][0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$"),
        hash("^sha256:[0-9a-f]{64}$"),object("^object:-?[0-9]{1,10}:[0-9]{1,10}$");
    Require(std::regex_match(p.at("sceneId").get<std::string>(),id)&&std::regex_match(p.at("expectedRevision").get<std::string>(),hash),
        "InvalidSchema","Invalid scene identity or revision");
    if(tool=="editor_get_object"){
        String(p.at("objectId"),96);
        Require(std::regex_match(p.at("objectId").get<std::string>(),object),"InvalidSchema","Invalid object identity");
        if(!p.at("expectedObjectRevision").is_null()){String(p.at("expectedObjectRevision"),71);
            Require(std::regex_match(p.at("expectedObjectRevision").get<std::string>(),hash),"InvalidSchema","Invalid object revision");}
    }else{
        BoundedInteger(p.at("offset"),MaxSceneReadObjects);BoundedInteger(p.at("limit"),32);
        Require(p.at("limit")>=1,"InvalidSchema","Query page cannot be empty");
        if(tool=="editor_get_selection"){
            if(!p.at("expectedSelectionRevision").is_null()){String(p.at("expectedSelectionRevision"),71);
                Require(std::regex_match(p.at("expectedSelectionRevision").get<std::string>(),hash),"InvalidSchema","Invalid selection revision");}
            Require(p.at("offset")==0 || !p.at("expectedSelectionRevision").is_null(),
                "InvalidSchema","Selection pagination requires its exact revision");
        }
    }
}
void VerifySceneReadResource(std::string_view tool,const Json& target,const Json& p)
{
    ValidateSceneReadParameters(tool,p);const auto& resource=target.at("resource");
    const bool overview=tool=="editor_get_scene";
    Require(resource.at("kind")== (overview?"EditorInstance":"Scene") &&
        resource.at("resourceId")== (overview?target.at("editorInstanceId"):p.at("sceneId")),
        "ScopeMismatch","Scene read resource differs from its signed target");
}
EditorSceneQueries::EditorSceneQueries(std::shared_ptr<IEditorSceneReadSource> source)
    :m_source(std::move(source)),m_owner(std::this_thread::get_id()){}
Json EditorSceneQueries::Query(std::string_view tool,const Json& p)
{
    Require(std::this_thread::get_id()==m_owner,"StateConflict","Scene reads require their owner thread");
    ValidateSceneReadParameters(tool,p);Require(m_source!=nullptr,"SceneUnavailable","Scene source unavailable");
    SceneReadBudget budget;const auto currentKey=m_source->CurrentSceneKey();budget.Check();
    if(!currentKey.empty() && currentKey!=m_sceneKey){m_sceneKey=currentKey;m_sceneId=NewId();}
    // An approved old Scene cannot trigger enumeration of a replacement scene.
    if(tool!="editor_get_scene"){
        Require(!currentKey.empty(),"SceneUnavailable","No current scene");
        Require(p.at("sceneId")==m_sceneId,"SceneChanged","Current scene identity changed");
    }
    auto snapshot=m_source->CaptureHierarchy(budget);budget.Check();
    Json data={{"contentTrust","UntrustedProjectData"},{"propertyPolicyVersion",1}};
    if(snapshot.is_null()){
        m_sceneKey.clear();m_sceneId.clear();
        Require(tool=="editor_get_scene","SceneUnavailable","No current scene");
        data.update({{"sceneId",nullptr},{"revision",nullptr},{"objectCount",0}});return data;
    }
    Require(snapshot.at("objects").is_array() && snapshot.at("objects").size()<=MaxSceneReadObjects,
        "QueryLimitExceeded","Scene object limit exceeded");
    const std::string key=snapshot.at("key");
    Require(key==currentKey,"SceneChanged","Scene changed during capture");
    // Internal revision material is bounded separately from signed wire frames.
    // Hash small canonical rows instead of increasing the protocol payload cap.
    std::string fingerprint=m_sceneId;
    for(const auto& node:snapshot.at("objects")){budget.Check();fingerprint+=HashJson(node);}
    const auto revision=Sha256(fingerprint);budget.Check();
    data.update({{"sceneId",m_sceneId},{"revision",revision}});
    if(tool=="editor_get_scene")data["objectCount"]=snapshot.at("objects").size();
    else{
        Require(p.at("sceneId")==m_sceneId,"SceneChanged","Current scene identity changed");
        Require(p.at("expectedRevision")==revision,"RevisionConflict","Hierarchy snapshot changed");
        if(tool=="editor_get_scene_hierarchy")data.update(Page(snapshot.at("objects"),p));
        else if(tool=="editor_get_selection"){
            auto selection=m_source->CaptureSelection(budget);budget.Check();
            Require(selection.at("objectIds").size()<=MaxSceneReadObjects,"QueryLimitExceeded","Selection limit exceeded");
            const auto selectionRevision=Sha256(selection.dump());
            Require(p.at("expectedSelectionRevision").is_null() || p.at("expectedSelectionRevision")==selectionRevision,
                "RevisionConflict","Selection snapshot changed");
            data.update(Page(selection.at("objectIds"),p));data["selectionRevision"]=selectionRevision;
            data["activeObjectId"]=selection.at("activeObjectId");
        }else{
            auto object=m_source->ReadObject(p.at("objectId").get<std::string>(),budget);budget.Check();
            Require(!object.is_null(),"ObjectUnavailable","Object is deleted or outside the current scene");
            Require(object.dump().size()<=MaxSceneReadReplyBytes,"QueryLimitExceeded","Object response byte limit exceeded");
            const auto objectRevision=HashJson(object);
            Require(p.at("expectedObjectRevision").is_null() || p.at("expectedObjectRevision")==objectRevision,
                "RevisionConflict","Object property snapshot changed");
            data["objectRevision"]=objectRevision;data["object"]=std::move(object);
        }
    }
    budget.Check();Require(data.dump().size()<=MaxSceneReadReplyBytes,"QueryLimitExceeded","Scene response byte limit exceeded");
    return data;
}
}
