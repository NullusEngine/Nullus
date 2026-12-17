#include "Automation/AutomationProtocol.h"
#include "Automation/EditorRequestDispatcher.h"
#include "Automation/EditorAiBridge.h"
#include "Automation/EditorReadiness.h"
#include "SceneReadFixture.h"
#include <fstream>
#include <iostream>
#include <iterator>
using namespace NLS::Editor;
static Json Verify(const Json& input)
{
    const int64_t now=input.at("now");EditorGrantVerifier verifier(input.at("trust"),input.at("target"));
    verifier.ApplyRevocation(input.at("snapshot"),input.at("snapshot").at("challenge").get<std::string>(),now);
    if(input.contains("grant"))verifier.VerifyGrant(input.at("grant"),now);
    if(input.value("disconnect",false))verifier.Disconnect();
    verifier.VerifyInvocation(input.at("permit"),input.at("parameters"),now);
    if(input.value("replay",false))verifier.VerifyInvocation(input.at("permit"),input.at("parameters"),now);
    return {{"ok",true}};
}
static Json Run(const Json& input)
{
    try
    {
        const auto command=input.value("command",std::string("verify"));
        if(command=="scene_queries")return RunSceneReadFixture(input);
        if(command=="readiness"){
            const auto&f=input.at("facts");
            return {{"ok",true},{"readiness",BuildEditorReadiness({f.at("connected"),f.at("projectLoaded"),f.at("servicesReady"),f.at("sceneLoaded"),f.at("rendererAvailable"),f.at("windowShown"),f.at("hasPendingResources"),f.at("hasBlockingResources"),f.at("uiFontAtlasReady"),f.at("pendingResources")})}};
        }
        if(command=="canonical")return {{"ok",true},{"canonical",CanonicalJson(input.at("value"))},{"hash",HashJson(input.at("value"))}};
        if(command=="sign")return {{"ok",true},{"signature",Sign(input.at("credential"),input.at("domain").get<std::string>(),input.at("payload"))}};
        if(command=="configuration"){const auto config=ReadBridgeConfiguration(input.at("path").get<std::string>());return {{"ok",true},{"port",config.at("port")}};}
        if(command=="dispatch")
        {
            auto sceneSource=std::make_shared<ControlledSceneReadSource>();
            auto sceneQueries=input.value("sceneReads",false)?std::make_shared<EditorSceneQueries>(sceneSource):nullptr;
            EditorRequestDispatcher dispatcher(input.at("trust"),sceneQueries);int effects=0;
            dispatcher.InstallTestHandler("test_write",[&](const Json&){++effects;return Json(effects);});
            dispatcher.Connect(input.at("identity"));
            dispatcher.Enqueue(input.at("delivery"),input.at("snapshot"),input.at("snapshot").at("challenge").get<std::string>());
            if(input.value("overflow",false))
            {
                std::string rejected;for(int i=1;i<=8;++i){auto extra=input.at("delivery");extra["deliveryId"]=NewId();try{dispatcher.Enqueue(extra,input.at("snapshot"),input.at("snapshot").at("challenge").get<std::string>());}catch(const Failure&error){rejected=error.code;}}
                const auto count=dispatcher.Pending();dispatcher.Stop();return {{"ok",true},{"effects",effects},{"pendingBeforeStop",count},{"pending",dispatcher.Pending()},{"rejected",rejected}};
            }
            if(input.value("wrongThread",false))
            {
                std::string code;std::thread other([&]{try{dispatcher.Tick({{"heartbeat",1}},CapabilityManifest());}catch(const Failure&e){code=e.code;}});other.join();dispatcher.Stop();return {{"ok",true},{"effects",effects},{"rejected",code}};
            }
            Json facts={{"heartbeat",1},{"readiness",{{"projectLoaded",true},{"servicesReady",true},{"sceneLoaded",true},{"resourcesReady",false},{"pendingResources",2}}}};dispatcher.Tick(facts,CapabilityManifest());auto checks=dispatcher.TakeRechecks();
            Require(checks.size()==1,"InternalError","Expected an asynchronous main-thread recheck");
            if(input.value("expireQueued",false))std::this_thread::sleep_for(std::chrono::milliseconds(200));
            const std::string id=input.at("delivery").at("deliveryId");
            if(input.value("cancel",false))dispatcher.Cancel(id,"Cancelled");
            else if(input.value("disconnect",false))dispatcher.Disconnect();
            else if(input.value("stop",false))dispatcher.Stop();
            else
            {
                const auto status=input.value("finalSnapshot",input.at("snapshot"));
                dispatcher.Rechecked(id,status,status.at("challenge").get<std::string>());
                dispatcher.Tick(facts,CapabilityManifest());
            }
            auto completions=dispatcher.TakeCompletions();std::string replay;
            if(input.value("replay",false))try{dispatcher.Enqueue(input.at("delivery"),input.at("snapshot"),input.at("snapshot").at("challenge").get<std::string>());}catch(const Failure&error){replay=error.code;}
            return {{"ok",true},{"effects",effects},{"pending",dispatcher.Pending()},{"completions",completions},{"replay",replay},{"sceneReads",sceneSource->hierarchyReads}};
        }
        return Verify(input);
    }
    catch(const Failure& error){return {{"ok",false},{"code",error.code}};}
    catch(...){return {{"ok",false},{"code","InvalidSchema"}};}
}
int main(int argc,char**argv)
{
    if(argc==3&&std::string_view(argv[1])=="--vectors")
    {
        std::ifstream file(argv[2],std::ios::binary);const std::string text{std::istreambuf_iterator<char>(file),{}};
        const auto vectors=Json::parse(text);int passed=0;
        for(auto item:vectors.at("cases"))
        {
            item["trust"]=vectors.at("trust");const auto result=Run(item);
            const bool ok=item.at("expectedError").is_null()?result.value("ok",false):!result.value("ok",true)&&result.value("code",std::string())==item.at("expectedError").get<std::string>();
            std::cout<<item.at("name").get<std::string>()<<": "<<(ok?"PASS":"FAIL")<<" "<<result.dump()<<'\n';if(ok)++passed;
        }
        std::cout<<"vectors "<<passed<<"/"<<vectors.at("cases").size()<<'\n';return passed==static_cast<int>(vectors.at("cases").size())?0:1;
    }
    std::string line;while(std::getline(std::cin,line))
    {
        try{std::cout<<Run(ParseMessage(line)).dump()<<'\n';}
        catch(const Failure& error){std::cout<<Json({{"ok",false},{"code",error.code}}).dump()<<'\n';}
        catch(...){std::cout<<"{\"ok\":false,\"code\":\"InvalidSchema\"}\n";}
    }
}
