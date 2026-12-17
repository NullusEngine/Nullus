#pragma once
#include "AutomationProtocol.h"
#include <memory>
#include <thread>

namespace NLS::Editor
{
inline constexpr size_t MaxSceneReadObjects = 2048;
inline constexpr size_t MaxSceneReadComponents = 32;
inline constexpr size_t MaxSceneReadReplyBytes = 24576;

// Cooperative bound around fixed-cost native reads, not preemptive execution.
class SceneReadBudget
{
public:
    SceneReadBudget() : m_end(std::chrono::steady_clock::now() + std::chrono::milliseconds(10)) {}
    void Check() const;
private:
    std::chrono::steady_clock::time_point m_end;
};
// Main-thread-only. Values and generation handles only; no script calls, asset
// loads, project deserialization or raw pointers retained across invocations.
class IEditorSceneReadSource
{
public:
    virtual ~IEditorSceneReadSource() = default;
    virtual std::string CurrentSceneKey() = 0;
    virtual Json CaptureHierarchy(const SceneReadBudget& budget) = 0;
    virtual Json CaptureSelection(const SceneReadBudget& budget) = 0;
    virtual Json ReadObject(std::string_view objectId, const SceneReadBudget& budget) = 0;
};
bool IsSceneReadTool(std::string_view tool);
void ValidateSceneReadParameters(std::string_view tool, const Json& parameters);
void VerifySceneReadResource(std::string_view tool, const Json& target, const Json& parameters);
class EditorSceneQueries
{
public:
    explicit EditorSceneQueries(std::shared_ptr<IEditorSceneReadSource> source);
    Json Query(std::string_view tool, const Json& parameters);
private:
    std::shared_ptr<IEditorSceneReadSource> m_source;
    std::thread::id m_owner;
    std::string m_sceneKey, m_sceneId;
};
}
