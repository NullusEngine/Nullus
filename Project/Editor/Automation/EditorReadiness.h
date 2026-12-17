#pragma once
#include "AutomationProtocol.h"

namespace NLS::Editor
{
// Main-thread facts only. No renderer work or native object is retained here.
struct EditorReadinessInputs
{
    bool connected=false,projectLoaded=false,servicesReady=false,sceneLoaded=false;
    bool rendererAvailable=false,windowShown=false,hasPendingResources=false,hasBlockingResources=false,uiFontAtlasReady=false;
    uint64_t pendingResources=0;
};
inline Json BuildEditorReadiness(const EditorReadinessInputs& input)
{
    const bool ready=!input.hasPendingResources&&!input.hasBlockingResources&&input.uiFontAtlasReady;
    Json reasons=Json::array();
    if(!input.projectLoaded)reasons.push_back("ProjectUnavailable");
    if(!input.servicesReady)reasons.push_back("ServicesUnavailable");
    if(!input.sceneLoaded)reasons.push_back("SceneNotLoaded");
    if(!input.windowShown)reasons.push_back("StartupInProgress");
    if(!input.rendererAvailable)reasons.push_back("RendererUnavailable");
    if(input.hasPendingResources||input.hasBlockingResources)reasons.push_back(input.hasBlockingResources?"ResourcesLoading":"ResourcesDegradedOpen");
    if(input.windowShown&&input.servicesReady&&input.rendererAvailable&&!input.uiFontAtlasReady)reasons.push_back("UiFontAtlasUnavailable");
    const std::string state=!input.connected?"Starting":!input.projectLoaded||!input.servicesReady||!input.windowShown||!input.sceneLoaded||input.hasBlockingResources?"Loading":!ready||!input.rendererAvailable?"Degraded":"Ready";
    return {{"state",state},{"projectLoaded",input.projectLoaded},{"servicesReady",input.servicesReady},{"sceneLoaded",input.sceneLoaded},{"rendererAvailable",input.rendererAvailable},{"resourcesReady",ready},{"windowShown",input.windowShown},{"pendingResources",input.pendingResources},{"reasons",reasons}};
}
}
