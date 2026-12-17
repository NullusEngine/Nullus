#pragma once
#include "Automation/EditorSceneQueries.h"
#include <thread>
using namespace NLS::Editor;
// Controlled query/transport fixture. No real Scene, Editor UI or integration
// completion claim. Mutation commands are stdin-only test controls.
class ControlledSceneReadSource final : public IEditorSceneReadSource
{
public:
    Json nodes=Json::array({{{"objectId","object:10:1"},{"parentId",nullptr},{"name","Root"},{"nameTruncated",false},{"active",true}},
        {{"objectId","object:11:1"},{"parentId","object:10:1"},{"name","Child"},{"nameTruncated",false},{"active",false}}});
    Json selected=Json::array({"object:10:1","object:11:1"});
    std::string key="controlled-scene-1";bool absent=false,slow=false;size_t hierarchyReads=0,objectReads=0;
    Json value={{"objectId","object:10:1"},{"properties",Json::array({{{"path","name"},{"type","String"},{"value","Root"}},
        {{"path","active"},{"type","Boolean"},{"value",true}},{{"path","tag"},{"type","String"},{"value","Untagged"}},
        {{"path","layer"},{"type","Integer"},{"value",0}}})},{"components",Json::array()},
        {"textTruncated",false},{"coverage","NativeAllowlist"}};
    std::string CurrentSceneKey() override {return absent?std::string():key;}
    Json CaptureHierarchy(const SceneReadBudget&) override {
        ++hierarchyReads;if(slow)std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return absent?Json(nullptr):Json({{"key",key},{"objects",nodes}});
    }
    Json CaptureSelection(const SceneReadBudget&) override {return {{"objectIds",selected},{"activeObjectId",selected.empty()?Json(nullptr):selected.front()}};}
    Json ReadObject(std::string_view id,const SceneReadBudget&) override {
        ++objectReads;for(const auto& node:nodes)if(node.at("objectId").get<std::string>()==id){auto result=value;result["objectId"]=id;return result;}return nullptr;
    }
};
inline Json RunSceneReadFixture(const Json& input)
{
    auto source=std::make_shared<ControlledSceneReadSource>();EditorSceneQueries queries(source);
    Json aliases=Json::object(),results=Json::array();
    auto resolve=[&](Json p){for(auto it=p.begin();it!=p.end();++it)if(it->is_string()){
        const auto key=it->get<std::string>();if(aliases.contains(key))*it=aliases.at(key);}return p;};
    for(const auto& step:input.at("steps")){
        const std::string action=step.value("action",std::string("query"));
        if(action=="rename")source->nodes[0]["name"]=step.at("value");
        else if(action=="property")source->value["properties"][0]["value"]=step.at("value");
        else if(action=="select")source->selected=step.at("value");
        else if(action=="scene")source->key=step.at("value");
        else if(action=="none")source->absent=true;
        else if(action=="slow")source->slow=true;
        else if(action=="oversize")source->value["properties"][0]["value"]=std::string(30000,'x');
        else if(action=="limit")while(source->nodes.size()<=MaxSceneReadObjects)source->nodes.push_back(source->nodes.front());
        else if(action=="delete")source->nodes.erase(source->nodes.begin());
        else if(action=="query"){
            try{
                const auto result=queries.Query(step.at("tool").get<std::string>(),resolve(step.value("parameters",Json::object())));
                for(const auto* name:{"sceneId","revision","objectRevision","selectionRevision"})if(result.contains(name)){
                    const std::string suffix=name;aliases["@last_"+suffix]=result.at(name);
                    if(!aliases.contains("@first_"+suffix))aliases["@first_"+suffix]=result.at(name);
                }
                results.push_back({{"ok",true},{"read",result}});
            }catch(const Failure& error){results.push_back({{"ok",false},{"code",error.code}});}
        }
    }
    return {{"ok",true},{"kind","ControlledSceneReadProbe_NotEditor"},{"results",results},
        {"hierarchyReads",source->hierarchyReads},{"objectReads",source->objectReads}};
}
