#include "ApplicationPlugins.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include <cstdio>

namespace NLS::Plugins
{
using namespace Core;
namespace
{
class PluginDirectorySource final : public Core::IContentSource
{
public:
    PluginDirectorySource(const std::filesystem::path& root,std::shared_ptr<const void> contentLease)
        : m_directory(root),m_contentLease(std::move(contentLease))
    {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
        {
            if (entry.is_symlink()) throw std::runtime_error("plugin content symbolic link is unsupported");
            if (!entry.is_regular_file()) continue;
            const auto utf8=entry.path().lexically_relative(root).generic_u8string();
            const std::string physical(reinterpret_cast<const char*>(utf8.data()),utf8.size());
            const auto logical=Core::NormalizePluginAssetPath(physical);
            if (!m_aliases.emplace(logical,physical).second) throw std::runtime_error("plugin content normalization conflict");
        }
    }
    const char* GetTypeName() const override { return "plugin-directory"; }
    bool Exists(std::string_view path) const override { return m_directory.Exists(Resolve(path)); }
    std::optional<uint64_t> GetSize(std::string_view path) const override { return m_directory.GetSize(Resolve(path)); }
    bool ReadAt(std::string_view path,uint64_t offset,void* output,size_t size,std::string* diagnostics) const override
    { return m_directory.ReadAt(Resolve(path),offset,output,size,diagnostics); }
private:
    std::string Resolve(std::string_view path) const
    {
        const auto normalized=Core::NormalizePluginAssetPath(path);
        const auto found=m_aliases.find(normalized); return found==m_aliases.end() ? normalized : found->second;
    }
    Core::DirectoryContentSource m_directory;
    std::shared_ptr<const void> m_contentLease;
    std::map<std::string,std::string> m_aliases;
};
}
ApplicationPlugins::ApplicationPlugins(HostKind kind, const std::filesystem::path& project,
    const std::filesystem::path& enginePlugins, bool player, std::function<void(PluginManager&)> registerSources)
    : m_host(kind), m_manager(m_host, kind), m_runtime(m_host.Extensions()), m_requests(m_host.Extensions())
{
    if (Core::ServiceLocator::Contains<PluginHost>()) throw std::logic_error("a process plugin host is already bound");
    m_host.SetLog([](const std::string& text) { std::fprintf(stderr, "[Plugin] %s\n", text.c_str()); });
    if (registerSources) registerSources(m_manager);
    if (!(player ? m_manager.OpenPlayer(project) : m_manager.OpenProject(project, enginePlugins)))
        throw std::runtime_error(m_manager.LastError());
    m_requests.BindProject(m_manager.ProjectRoot());
    RefreshMounts(kind!=HostKind::Game);
    m_lifecycle.advance = [this](LoadingPhase phase) {
        if (phase >= LoadingPhase::PostEngine)
        {
            for (const auto& [root, source] : m_mounts) Core::ContentSourceTable::Get().Mount(NLS::Core::FilesystemQuery::ToUtf8Path(root), source);
            m_host.SetResourceReader([this](const std::string& path, std::vector<uint8_t>& output) {
                auto normalized = Core::NormalizePluginAssetPath(path);
                if (normalized.rfind("Assets/Plugins/", 0) != 0) return false;
                const auto physical = m_manager.ProjectRoot() / std::filesystem::u8path(normalized);
                auto& table = Core::ContentSourceTable::Get();
                const auto size = table.GetSize(physical);
                return size && *size <= 64 * 1024 * 1024 && table.ReadAll(physical, output);
            });
        }
        if (m_manager.Advance(phase)) return true;
        std::fprintf(stderr,"[Plugin] Loading phase %u failed: %s\n",static_cast<unsigned>(phase),m_manager.LastError().c_str());
        return false;
    };
    m_lifecycle.close = [this] { m_runtime.End(); m_manager.Close(); m_host.SetResourceReader({}); };
    m_lifecycle.projectSwitchPending = [this] { return m_manager.HasPendingProjectSwitch(); };
    m_lifecycle.cancelProjectSwitch = [this] { m_manager.CancelProjectSwitch(); };
    Core::ServiceLocator::Provide(m_host);
    Core::ServiceLocator::Provide(m_host.Extensions());
    Core::ServiceLocator::Provide(m_requests);
    Core::ServiceLocator::Provide(m_manager);
    Core::ServiceLocator::Provide(m_runtime);
    Core::ServiceLocator::Provide(m_lifecycle);
    Core::ServiceLocator::Provide(m_manager.ContentRoots());
    m_requests.Refresh();
}
void ApplicationPlugins::RefreshMounts(bool includeLibrary)
{
    decltype(m_mounts) mounts;
    for (const auto& root : m_manager.ContentRoots().roots)
        mounts.emplace_back(root.logicalPath,std::make_shared<PluginDirectorySource>(root.physicalPath,root.contentLease));
    if (includeLibrary)
    {
        // A content mount makes native readers resolve through the table. The
        // Editor/tool's generated artifacts need the same physical directory
        // source, including each plugin's private Library cache. Do not scan or
        // alias this mutable cache; artifacts appear after import completes.
        const auto library=m_manager.ProjectRoot()/"Library";
        NLS::Core::GetFileSystem().CreatePath(NLS::Core::FilesystemQuery::ToUtf8Path(library));
        mounts.emplace_back(library,std::make_shared<Core::DirectoryContentSource>(library));
    }
    for (const auto& [root,source] : m_mounts) Core::ContentSourceTable::Get().Unmount(root,source.get());
    m_mounts=std::move(mounts);
    for (const auto& [root,source] : m_mounts) Core::ContentSourceTable::Get().Mount(NLS::Core::FilesystemQuery::ToUtf8Path(root),source);
}
bool ApplicationPlugins::CompleteProjectSwitch()
{
    if (!m_manager.Session().IsClosed()) return m_manager.CompleteProjectSwitch();
    m_runtime.End(); m_host.SetResourceReader({});
    m_requests.BindProject(m_manager.PendingProjectRoot());
    if (!m_manager.CompleteProjectSwitch()) return false;
    RefreshMounts(); return true;
}
ApplicationPlugins::~ApplicationPlugins()
{
    m_runtime.End(); m_manager.Close();
    m_host.SetResourceReader({});
    Core::ServiceLocator::Remove<Core::PluginContentRoots>();
    for (const auto& [root, source] : m_mounts) Core::ContentSourceTable::Get().Unmount(root, source.get());
    Core::ServiceLocator::Remove<HostLifecycle>();
    Core::ServiceLocator::Remove<RuntimeExtensionService>();
    Core::ServiceLocator::Remove<PluginManager>();
    Core::ServiceLocator::Remove<PluginHost>();
    Core::ServiceLocator::Remove<ExtensionRegistry>();
    Core::ServiceLocator::Remove<ExtensionRequests>();
}
}
