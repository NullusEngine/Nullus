#include "Automation/EditorAiBridge.h"
#include <iostream>
#include <atomic>
#include "SceneReadFixture.h"
using namespace NLS::Editor;
// Transport/lifecycle fixture only. It deliberately advertises Degraded and
// never claims to initialize a Nullus Editor, scene, UI or rendering service.
int main(int argc,char**argv)
{
    if(argc!=3 && !(argc==4&&std::string_view(argv[3])=="--scene-fixture"))return 2;
    const bool sceneFixture=argc==4;
    try
    {
        const auto config=ReadBridgeConfiguration(argv[1]);auto identity=ProcessIdentity(argv[2]);
        auto source=sceneFixture?std::make_shared<ControlledSceneReadSource>():nullptr;
        auto queries=source?std::make_shared<EditorSceneQueries>(source):nullptr;
        std::cout<<identity.dump()<<std::endl;EditorAiBridge bridge(config,identity,queries);
        std::atomic<bool> done=false;std::atomic<int64_t> stalledUntil=0;
        std::thread input([&]{std::string line;while(std::getline(std::cin,line)){if(line=="stop")break;if(line=="stall")stalledUntil=UtcMillis()+3500;if(line=="stall-short")stalledUntil=UtcMillis()+700;}done=true;});
        while(!done.load())
        {
            if(UtcMillis()>=stalledUntil.load())bridge.Tick({{"state","Degraded"},{"projectLoaded",sceneFixture},{"servicesReady",sceneFixture},{"sceneLoaded",sceneFixture},{"rendererAvailable",false},{"resourcesReady",false},{"windowShown",false},{"pendingResources",0},{"reasons",Json::array({sceneFixture?"ControlledSceneReadProbe_NotEditor":"ControlledTransportProbe_NotEditor"})}});
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        bridge.Stop();input.join();return 0;
    }catch(const Failure&error){std::cerr<<error.code<<std::endl;return 1;}catch(...){return 1;}
}
