#include "PluginManagerPanel.h"
#include <Plugins/Manifest.h>
#include <Plugins/PluginManager.h>
#include "Packages/RemotePackageSources.h"
#include "Core/EditorTaskProgressService.h"
#include "Jobs/BackgroundJobQueue.h"
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/IdentityScope.h>
#include "Platform/Utils/SystemCalls.h"
#include <Core/Modules/ExtensionRequests.h>
#include <Core/ServiceLocator.h>
#include <algorithm>
#include <array>
#include <mutex>
#include <utility>
#include "Core/Filesystem/FileSystemQuery.h"

namespace NLS::Editor
{
struct PluginManagerPanel::State
{
    std::atomic_bool busy{false}, cancel{false};
    std::mutex mutex;
    std::vector<NLS::Plugins::PluginManifest> rows;
    std::vector<NLS::Plugins::PluginManifest> remote;
    NLS::Plugins::ProjectPluginConfiguration config;
    std::string message;
};
PluginManagerPanel::PluginManagerPanel(NLS::Plugins::PluginManager& manager, NLS::Plugins::PluginHost& host)
    : UI::Panel({"Plugin Manager", "plugin-manager", UI::EPanelDock::Center, false}), m_manager(manager), m_host(host), m_state(std::make_shared<State>())
{
    try { m_packages = std::make_shared<NLS::Packages::PackageManager>(manager.ProjectRoot()); NLS::Packages::ConfigureRemotePackageSources(*m_packages); m_packages->AddSearchRoot(manager.EnginePluginRoot()); Refresh(); }
    catch (const std::exception& e) { m_state->message = e.what(); }
}
PluginManagerPanel::~PluginManagerPanel() { CancelPending(); }
void PluginManagerPanel::CancelPending() { m_state->cancel = true; }
void PluginManagerPanel::Start(const std::string& title, std::function<NLS::Packages::PackageResult()> operation)
{
    if (!m_packages || m_state->busy.exchange(true)) return;
    m_state->cancel = false;
    struct Work
    {
        std::shared_ptr<State> state;
        std::shared_ptr<NLS::Packages::PackageManager> packages;
        std::function<NLS::Packages::PackageResult()> operation;
        EditorTaskHandle task;
        std::filesystem::path engineRoot;
    };
    auto state = m_state;
    auto* work = new Work{state,m_packages,std::move(operation),
        TryBeginEditorTask(title,"Working",std::nullopt,[state] { state->cancel = true; }),m_manager.EnginePluginRoot()};
    NLS::Base::BackgroundJobDesc job;
    job.debugName = "Plugin package operation"; job.userData = work; job.cancelUserData = work;
    job.function = [](void* data) {
        std::unique_ptr<Work> work(static_cast<Work*>(data));
        try
        {
            auto result = work->operation();
            auto rows = work->packages->List();
            auto config = NLS::Plugins::PluginManager::ReadConfiguration(work->packages->Project(),work->engineRoot);
            { std::lock_guard lock(work->state->mutex); work->state->rows = std::move(rows); work->state->config = std::move(config);
              work->state->message = result.succeeded ? "Completed. Code plugin changes take effect after restarting the editor." : result.error; }
            work->task.Finish(result.succeeded ? EditorTaskState::Succeeded : EditorTaskState::Failed,result.error);
        }
        catch (const std::exception& e)
        { std::lock_guard lock(work->state->mutex); work->state->message = e.what(); work->task.Finish(EditorTaskState::Failed,e.what()); }
        work->state->busy = false;
    };
    job.cancelFunction = [](void* data) {
        std::unique_ptr<Work> work(static_cast<Work*>(data)); work->state->cancel = true;
        work->task.Finish(EditorTaskState::Cancelled,"Cancelled"); work->state->busy = false;
    };
    const auto handle = NLS::Base::ScheduleBackgroundJob(job);
    if (!handle.id)
    {
        work->task.Finish(EditorTaskState::Failed,"Background scheduler rejected the operation");
        delete work; m_state->busy = false;
        std::lock_guard lock(m_state->mutex); m_state->message = "Background scheduler is unavailable.";
    }
}
void PluginManagerPanel::Refresh()
{
    Start("Scan plugins",[] { NLS::Packages::PackageResult result; result.succeeded = true; return result; });
}

void PluginManagerPanel::OnOpenChanged(bool opened)
{
    if (!opened)
    {
        m_pendingInstall.reset();
        m_pendingApproval.reset();
    }
}

void PluginManagerPanel::PrepareContent()
{
    ObserveContent(m_state->busy.load(), m_manager.HasPendingProjectSwitch(), m_host.Extensions().Revision());
    ObserveContent(m_manager.Catalog().Diagnostics());
    if (NLS::Core::ServiceLocator::Contains<NLS::Core::ExtensionRequests>())
        ObserveContent(NLS::Core::ServiceLocator::Get<NLS::Core::ExtensionRequests>().Diagnostics());
    for (const auto& plugin : m_manager.Active())
    {
        ObserveContent(plugin.id, plugin.version.String());
        for (const auto& module : plugin.modules)
            ObserveContent(m_host.Modules().State(module.descriptor.id));
    }
}

std::unique_ptr<UI::UIElement> PluginManagerPanel::BuildContent(float width, float height)
{
    std::vector<NLS::Plugins::PluginManifest> rows;
    NLS::Plugins::ProjectPluginConfiguration config;
    std::string message;
    {
        std::lock_guard lock(m_state->mutex);
        rows = m_state->rows;
        config = m_state->config;
        message = m_state->message;
        for (const auto& remote : m_state->remote)
            if (std::none_of(rows.begin(), rows.end(), [&](const auto& local) {
                return local.id == remote.id && local.version == remote.version && local.source == remote.source;
            }))
                rows.push_back(remote);
    }

    UI::IdentityScopeGuard panelIdentity(GetContentIdentity());
    const auto identity = [](std::string_view name) { return UI::IdentityScope::CombineName(name); };
    auto scroll = std::make_unique<UI::ScrollView>("plugin-manager-content");
    scroll->SetIdentity(identity("content"));
    UI::ScrollViewOptions scrollOptions;
    scrollOptions.region.size = {width, height};
    scrollOptions.region.border = false;
    scrollOptions.region.backgroundColor = {0.12f, 0.13f, 0.15f, 1.0f};
    scroll->Synchronize(scrollOptions);
    constexpr float margin = 8;
    float y = margin;
    auto append = [&](std::unique_ptr<UI::UIElement> element, std::string_view id, float rowHeight) {
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.offsetMin = {margin, y};
        layout.size = {(std::max)(1.0f, width - margin * 2), rowHeight};
        layout.clipChildren = true;
        element->SetLayout(layout);
        element->SetIdentity(identity(id));
        scroll->AddChild(std::move(element));
        y += rowHeight + 4;
    };
    auto label = [&](const std::string& id, std::string text) {
        auto element = std::make_unique<UI::Label>(id);
        const auto lines = 1 + std::count(text.begin(), text.end(), '\n');
        element->SetText(std::move(text));
        append(std::move(element), id, 20.0f * static_cast<float>(lines));
    };
    auto button = [&](const std::string& id, std::string text, bool enabled, std::function<void()> action) {
        auto element = std::make_unique<UI::Button>(id);
        element->SetText(std::move(text));
        element->SetEnabled(enabled);
        element->SetBackgroundColor({0.19f, 0.22f, 0.27f, 1.0f});
        if (enabled)
            element->AddEventListener(UI::UIEventType::Click, [this, action = std::move(action)](UI::UIEvent&)
                                      {
                MarkContentDirty();
                action(); });
        append(std::move(element), id, 24);
    };
    auto field = [&](const std::string& id, const char* placeholder, std::string& value, uint32_t maxBytes) {
        auto element = std::make_unique<UI::TextField>(id);
        UI::TextFieldOptions options;
        options.placeholder = placeholder;
        options.filter.maxLengthBytes = maxBytes;
        options.commitMode = UI::ETextFieldCommitMode::Continuous;
        element->Synchronize(value, options);
        element->SetBackgroundColor({0.09f, 0.10f, 0.13f, 1.0f});
        element->AddEventListener(UI::UIEventType::ValueChanged, [this, &value](UI::UIEvent& event)
                                  {
            MarkContentDirty();
            value = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        });
        append(std::move(element), id, 24);
    };

    const bool busy = m_state->busy.load();
    if (busy) label("busy", "Working...");
    if (!message.empty()) label("status", std::move(message));
    if (m_pendingInstall)
    {
        const auto request = *m_pendingInstall;
        label("install-warning", "Install package from " + request.location + "?\nNew plugins stay disabled.");
        if (!request.id.empty()) label("install-package", request.id + " " + request.version);
        if (!request.revision.empty()) label("install-revision", request.revision);
        button("install-confirm", "Install", !busy && m_packages, [this, request] {
            auto packages = m_packages;
            auto state = m_state;
            auto install = request;
            install.cancel = &state->cancel;
            m_pendingInstall.reset();
            Start("Install plugin", [packages, install, state] { return packages->Install(install); });
        });
        button("install-cancel", "Cancel", true, [this] { m_pendingInstall.reset(); });
    }
    else if (m_pendingApproval)
    {
        const auto [id, source] = *m_pendingApproval;
        label("approve-warning", "Allow package build scripts and tools to run?\nContent changes require approval again. Build outputs must be outside the package.");
        label("approve-package", id + "\n" + source);
        button("approve-confirm", "Approve source build", !busy && m_packages, [this, id] {
            auto packages = m_packages;
            m_pendingApproval.reset();
            Start("Approve source build", [packages, id] { return packages->ApproveSourceBuild(id); });
        });
        button("approve-cancel", "Cancel", true, [this] { m_pendingApproval.reset(); });
    }
    else
    {
        field("search", "Search", m_query, 255);
        field("project", "Target project (.nullus or directory)", m_project, 2047);
        button("switch-project", m_projectRestartRequired ? "Restart into project" : "Switch project",
            !busy && !m_project.empty() && !m_manager.HasPendingProjectSwitch(), [this] {
                const auto result = m_manager.RequestProjectSwitch(std::filesystem::u8path(m_project), m_projectRestartRequired);
                m_projectRestartRequired = result == NLS::Plugins::ProjectSwitchResult::RestartRequired;
                std::lock_guard lock(m_state->mutex);
                m_state->message = result == NLS::Plugins::ProjectSwitchResult::Pending
                    ? "Closing the current project at the application boundary." : m_manager.LastError();
            });

        const bool available = !busy && m_packages;
        button("rescan", "Rescan", available, [this] { Refresh(); });
        auto packageOperation = [&](const std::string& id, const char* title, auto method) {
            button(id, title, available, [this, title, method] {
                auto packages = m_packages;
                Start(title, [packages, method] { return ((*packages).*method)(); });
            });
        };
        packageOperation("validate", "Validate plugins", &Packages::PackageManager::Validate);
        packageOperation("restore", "Restore offline", &Packages::PackageManager::RestoreOffline);
        packageOperation("repair", "Repair plugins", &Packages::PackageManager::Repair);

        constexpr std::array sourceNames{"Directory", "ZIP", "Git HTTPS", "Nullus HTTPS Registry"};
        button("source-kind", "Source: " + std::string(sourceNames[static_cast<size_t>(m_sourceKind)]), available, [this, &sourceNames] {
            m_sourceKind = static_cast<Packages::PackageSourceKind>((static_cast<size_t>(m_sourceKind) + 1) % sourceNames.size());
        });
        field("source", "Package location", m_source, 2047);
        if (m_sourceKind == Packages::PackageSourceKind::Git)
            field("commit", "Full commit", m_revision, 64);
        if (m_sourceKind == Packages::PackageSourceKind::Registry)
        {
            field("package", "Package ID", m_packageId, 255);
            field("version", "Version range", m_version, 127);
            button("search-registry", "Search registry", available && !m_source.empty(), [this] {
                auto packages = m_packages;
                auto state = m_state;
                Start("Search Registry", [packages, state, source = m_source, query = m_query] {
                    auto results = packages->SearchRegistry(source, query, &state->cancel);
                    std::lock_guard lock(state->mutex);
                    state->remote = std::move(results);
                    Packages::PackageResult result;
                    result.succeeded = true;
                    return result;
                });
            });
        }
        button("install-review", "Install / Update", available && !m_source.empty(), [this] {
            Packages::PackageRequest request{m_sourceKind, m_source};
            if (m_sourceKind == Packages::PackageSourceKind::Git) request.revision = m_revision;
            if (m_sourceKind == Packages::PackageSourceKind::Registry)
            {
                request.id = m_packageId;
                request.version = m_version;
            }
            m_pendingInstall = std::move(request);
        });

        for (const auto& plugin : rows)
        {
            if (!m_query.empty() && plugin.id.find(m_query) == std::string::npos && plugin.name.find(m_query) == std::string::npos)
                continue;
            const auto version = plugin.version.String();
            const auto key = plugin.id + "@" + version + "|" + plugin.source;
            button("row/" + key, plugin.name + " " + version, !busy, [this, key, source = plugin.source] {
                m_selected = key;
                m_source = source;
            });
            if (m_selected != key) continue;

            label("plugin-id", plugin.id);
            label("description", plugin.description);
            label("metadata", "Author: " + plugin.author + "\nSource: " + plugin.source + "\nEngine: " + plugin.engineVersion);
            for (size_t i = 0; i < plugin.warnings.size(); ++i)
                label("warning/" + std::to_string(i), plugin.warnings[i]);
            if (!NLS::Core::FilesystemQuery::IsRegularFile(plugin.root / "plugin.json").value)
            {
                label("remote", "Available in Registry. TLS and SHA-256 verify transport and content. Publisher signatures are unavailable.");
                button("choose-version", "Use this version", available, [this, id = plugin.id, version] {
                    m_packageId = id;
                    m_version = version;
                    m_sourceKind = Packages::PackageSourceKind::Registry;
                });
                continue;
            }
            const bool desired = config.enabled.contains(plugin.id) && config.enabled.at(plugin.id);
            const auto& activePlugins = m_manager.Active();
            const auto active = std::find_if(activePlugins.begin(), activePlugins.end(), [&](const auto& p) { return p.id == plugin.id; });
            const bool loaded = active != activePlugins.end();
            label("active", std::string("Target: ") + (desired ? "Enabled" : "Disabled") + " | Running: " +
                (loaded ? active->version.String() : "No"));
            if (desired != loaded || (loaded && active->version != plugin.version)) label("restart", "Restart required");
            button("enable", desired ? "Disable" : "Enable", available, [this, id = plugin.id, desired] {
                auto packages = m_packages;
                Start(desired ? "Disable plugin" : "Enable plugin", [packages, id, desired] { return packages->SetEnabled(id, !desired); });
            });
            button("uninstall", "Uninstall", available, [this, id = plugin.id] {
                auto packages = m_packages;
                Start("Uninstall plugin", [packages, id] { return packages->Uninstall(id); });
            });
            button("open-directory", "Open directory", true, [root = plugin.root] { Platform::SystemCalls::OpenFile(root.string()); });
            if (std::any_of(plugin.modules.begin(), plugin.modules.end(), [](const auto& module) { return !module.sourceTarget.empty(); }))
                button("approve-review", "Review source build", available, [this, id = plugin.id, source = plugin.source] {
                    m_pendingApproval.emplace(id, source);
                });
            for (size_t i = 0; i < plugin.modules.size(); ++i)
            {
                const auto& module = plugin.modules[i];
                label("module/" + std::to_string(i), "Module: " + module.name + " (state " +
                    std::to_string(static_cast<int>(m_host.Modules().State(module.descriptor.id))) + ")");
            }
            for (const auto& dependency : plugin.dependencies)
                label("requires/" + dependency.id, "Requires: " + dependency.id + " " + dependency.version);
            for (const auto& other : rows)
                if (std::any_of(other.dependencies.begin(), other.dependencies.end(), [&](const auto& dependency) { return dependency.id == plugin.id; }))
                    label("required-by/" + other.id, "Required by: " + other.id);
        }
        const auto& diagnostics = m_manager.Catalog().Diagnostics();
        for (size_t i = 0; i < diagnostics.size(); ++i)
            label("catalog/" + std::to_string(i), diagnostics[i]);
        if (NLS::Core::ServiceLocator::Contains<NLS::Core::ExtensionRequests>())
        {
            const auto& diagnostics = NLS::Core::ServiceLocator::Get<NLS::Core::ExtensionRequests>().Diagnostics();
            for (size_t i = 0; i < diagnostics.size(); ++i)
                label("extension/" + std::to_string(i), diagnostics[i]);
        }
    }
    scroll->SetContentExtent({width, y + margin});
    return scroll;
}
}
