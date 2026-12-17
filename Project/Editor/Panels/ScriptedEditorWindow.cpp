#include "Panels/ScriptedEditorWindow.h"
#include "Panels/EditorPanelPrimitives.h"

#include <exception>
#include <utility>

#include "Scripting/EditorScriptGuiFrame.h"

namespace NLS::Editor
{
namespace
{
constexpr int32_t kFailureThreshold = 3;
} // namespace

ScriptedEditorWindow::ScriptedEditorWindow(
    const std::string& p_title,
    std::string editorTypeName)
    : UI::Panel({.name = p_title, .identity = "script-window/" + editorTypeName, .dock = UI::EPanelDock::Center,
          .persistLayout = false}), m_editorTypeName(std::move(editorTypeName)), m_guiEvents(std::make_shared<ScriptGuiEvents>())
{
}

ScriptedEditorWindow::~ScriptedEditorWindow()
{
    ReleaseManagedInstance();
}

void ScriptedEditorWindow::EnsureManagedInstance()
{
    if (m_handle != 0u || m_disabled)
        return;

    auto& host = EditorScriptHost::Get();
    const auto* api = host.GetManagedApi();
    if (api == nullptr || api->createWindow == nullptr)
        return;

    const auto handle = host.RegisterTarget(*this);
    try
    {
        api->createWindow(handle, m_editorTypeName.c_str());
        if (api->onWindowEnable != nullptr)
            api->onWindowEnable(handle);
    }
    catch (const std::exception& exception)
    {
        host.UnregisterTarget(handle);
        m_lastError = exception.what();
        m_disabled = true;
        return;
    }
    catch (...)
    {
        host.UnregisterTarget(handle);
        m_lastError = "Unknown managed editor window error.";
        m_disabled = true;
        return;
    }
    m_handle = handle;
}

void ScriptedEditorWindow::ReleaseManagedInstance()
{
    if (m_handle == 0u)
        return;

    auto& host = EditorScriptHost::Get();
    const auto* api = host.GetManagedApi();
    if (api != nullptr)
    {
        try
        {
            if (api->onWindowDisable != nullptr)
                api->onWindowDisable(m_handle);
            if (api->destroyWindow != nullptr)
                api->destroyWindow(m_handle);
        }
        catch (...)
        {
            // Teardown must always release the native slot.
        }
    }
    host.UnregisterTarget(m_handle);
    MarkContentDirty();
    m_handle = 0u;
    m_guiEvents->edits.clear();
}

void ScriptedEditorWindow::ReportScriptError(std::string_view message)
{
    m_lastError = std::string(message);
}

void ScriptedEditorWindow::PrepareContent()
{
    const auto* api = EditorScriptHost::Get().GetManagedApi();
    ObserveContent(api, m_disabled, m_lastError);
    if (!m_disabled && api && api->onWindowGUI && (m_handle || api->createWindow))
        MarkContentDirty();
}

std::unique_ptr<UI::UIElement> ScriptedEditorWindow::BuildContent(float width, float height)
{
    if (!m_disabled) EnsureManagedInstance();
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, GetIdentity());
    UI::UILayoutParams layout;
    layout.size = {width, height};
    root->SetLayout(layout);
    ApplyPanelSurface(*root);
    EditorScriptGuiFrame frame(m_handle, *root, m_guiEvents);
    const auto* api = EditorScriptHost::Get().GetManagedApi();
    if (m_disabled || !api || !api->onWindowGUI || !m_handle)
    {
        frame.Label("Scripted window unavailable: " + (m_lastError.empty() ? m_editorTypeName : m_lastError));
        return root;
    }
    bool succeeded = false;
    try { succeeded = api->onWindowGUI(m_handle) != 0; }
    catch (const std::exception& error) { m_lastError = error.what(); }
    catch (...) { m_lastError = "Unknown managed editor window exception."; }
    if (succeeded) m_failureCount = 0;
    else
    {
        frame.Label(m_lastError, {0.90f, 0.38f, 0.34f, 1});
        if (++m_failureCount >= kFailureThreshold) m_disabled = true;
    }
    return root;
}
}
