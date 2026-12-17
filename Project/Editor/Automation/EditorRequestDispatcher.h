#pragma once
#include "AutomationProtocol.h"
#include "EditorSceneQueries.h"
#include <functional>
#include <map>
#include <mutex>
#include <thread>

namespace NLS::Editor
{
// A bounded inbox in the existing Editor frame pump, not a task scheduler.
// Wire records own JSON/IDs only; no scene/object pointers cross threads.
class EditorRequestDispatcher
{
public:
    using Handler = std::function<Json(const Json&)>;
    explicit EditorRequestDispatcher(Json trust, std::shared_ptr<EditorSceneQueries> sceneReads = {});
    void Connect(Json identity);
    void Enqueue(Json command, Json snapshot, std::string challenge);
    void Tick(const Json& facts, const Json& manifest); // owner/main thread only
    std::vector<Json> TakeRechecks();
    void Rechecked(const std::string& id, Json snapshot, std::string challenge);
    void Cancel(const std::string& id, std::string code);
    std::vector<Json> TakeCompletions();
    void Disconnect();
    void Stop();
    size_t Pending() const;
    // Explicit dependency injection for native security tests. Production
    // module never installs one; production handlers have a fixed read allowlist.
#ifdef NULLUS_AUTOMATION_TESTING
    void InstallTestHandler(std::string tool, Handler handler);
#endif
private:
    enum class Phase {Queued, Rechecking, Executable};
    struct Entry {Json command, snapshot;std::string challenge;Phase phase=Phase::Queued;};
    void Verify(const Entry& entry, int64_t now, bool consume);
    void Finish(const std::string& id, Json result, std::string code);
    Json m_trust, m_identity;
    std::shared_ptr<EditorSceneQueries> m_sceneReads;
    mutable std::mutex m_mutex;
    std::map<std::string, Entry> m_pending;
    std::vector<Json> m_rechecks, m_completions;
    std::set<std::string> m_consumed;
    std::map<std::string, Handler> m_testHandlers;
    std::thread::id m_owner;
    bool m_online=false,m_stopping=false;
};
Json CapabilityManifest(bool sceneReads = false);
}
