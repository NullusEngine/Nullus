#pragma once
#include <memory>
namespace NLS::Editor {class Context;}
namespace NLS::Editor
{
class EditorAiBridge;
class EditorAutomationModule
{
public:
    static std::unique_ptr<EditorAutomationModule> CreateIfEnabled(Context& context);
    ~EditorAutomationModule();
    void Tick();
private:
    explicit EditorAutomationModule(Context& context);
    Context& m_context;
    std::unique_ptr<EditorAiBridge> m_bridge;
};
}
