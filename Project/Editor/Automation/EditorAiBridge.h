#pragma once
#include "EditorRequestDispatcher.h"
#include <atomic>
#include <condition_variable>
#include <memory>

namespace NLS::Editor
{
// Transport has no Editor/Scene dependency. Only Tick is called by the main
// thread; worker owns socket/authentication and immutable wire records.
class EditorAiBridge
{
public:
    EditorAiBridge(Json configuration,Json identity,std::shared_ptr<EditorSceneQueries> sceneReads = {});
    ~EditorAiBridge();
    EditorAiBridge(const EditorAiBridge&)=delete;
    EditorAiBridge& operator=(const EditorAiBridge&)=delete;
    void Tick(Json readiness);
    void Stop();
    bool Connected() const {return m_connected.load();}
    Json Identity() const;
private:
    void Run();
    Json m_config,m_identity,m_facts;
    const bool m_hasSceneReads;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    EditorRequestDispatcher m_dispatcher;
    std::thread m_worker;
    std::atomic<bool> m_stopping=false,m_connected=false;
    uint64_t m_heartbeat=0;
};
Json ReadBridgeConfiguration(const std::string& path);
Json ProcessIdentity(std::string projectId); // file/process facts, no trusted BuildId claim
}
