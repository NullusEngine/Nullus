#include "Core/PanelsManager.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <sstream>
#include <system_error>

namespace NLS::Editor
{
namespace
{
std::string DefaultWorkspaceLayout()
{
    // SplitView-like preorder: hierarchy | (scene/game + asset browser) | inspector.
    // Scene and Game share a leaf, while Asset Browser occupies the lower centre band.
    return "S\tH\t0.20\n"
           "L\t0\tHierarchy\n"
           "S\tH\t0.75\n"
           "S\tV\t0.72\n"
           "L\t0\tscene-view\tgame-view\n"
           "L\t0\tasset-browser\n"
           "L\t0\tinspector\n";
}

std::string SanitizeLayoutName(const std::string_view name)
{
    std::string sanitized;
    sanitized.reserve((std::min)(name.size(), size_t{64}));
    for (const unsigned char character : name)
    {
        if (sanitized.size() >= 64u)
            break;
        if (std::isalnum(character) || character == '_' || character == '-' || character == ' ')
            sanitized.push_back(character == ' ' ? '_' : static_cast<char>(character));
    }
    while (!sanitized.empty() && sanitized.front() == '_')
        sanitized.erase(sanitized.begin());
    while (!sanitized.empty() && sanitized.back() == '_')
        sanitized.pop_back();
    if (sanitized == "." || sanitized == "..")
        sanitized.clear();
    return sanitized;
}
}

PanelsManager::PanelsManager()
    : m_workspaceLayout(DefaultWorkspaceLayout()),
      m_defaultWorkspaceLayout(m_workspaceLayout)
{
}

void PanelsManager::SetSurfaceSize(const Maths::Vector2 size)
{
    m_surfaceSize = size;
    (*m_dockLayout).SetSurface(size.x, size.y);
}

UI::DockLayout& PanelsManager::GetDockLayout()
{
    return *m_dockLayout;
}

Maths::Vector2 PanelsManager::GetSurfaceSize() const
{
    return m_surfaceSize;
}

void PanelsManager::ArrangePanels()
{
    m_arranged.clear();
    if (!m_dockspace)
        return;
    const auto assignments = (*m_dockLayout).Arrange(m_panelRegistry);
    for (const auto& assignment : assignments)
    {
        if (assignment.panelIdentity.empty())
            continue;
        if (auto* panel = m_panelRegistry.Find(assignment.panelIdentity))
            panel->SetRect(assignment.rect);
        m_arranged.emplace_back(assignment.panelIdentity, assignment.rect);
    }
}

NLS::Maths::Rect PanelsManager::GetArrangedRect(const UI::Panel& panel) const
{
    const auto& identity = panel.GetIdentity();
    const auto found = std::find_if(m_arranged.begin(), m_arranged.end(),
        [&identity](const auto& entry) { return entry.first == identity; });
    return found != m_arranged.end() ? found->second : panel.GetRect();
}

PanelsManager::Layout PanelsManager::CaptureLayout() const
{
    auto layout = m_layoutPersistence.Capture(m_panelRegistry, *m_dockLayout);
    std::erase_if(layout, [this](const auto& state)
                  { return !state.opened && m_additionalTabs.contains(state.identity); });
    return layout;
}

UI::Panel* PanelsManager::CreateAdditionalTab(const UI::Panel& primary)
{
    const auto& create = primary.GetTabFactory();
    if (!create)
        return nullptr;
    for (unsigned suffix = 2u;; ++suffix)
    {
        const auto id = primary.GetName() + " (" + std::to_string(suffix) + ")";
        if (!HasPanel(id) && !m_panelRegistry.Find(id))
        {
            auto& tab = create(id);
            m_additionalTabs.insert(id);
            return &tab;
        }
    }
}

void PanelsManager::ReleaseClosedTabs()
{
    for (auto it = m_additionalTabs.begin(); it != m_additionalTabs.end();)
    {
        const auto current = it++;
        const auto* panel = m_panelRegistry.Find(*current);
        if (panel && !panel->IsOpened())
            RemovePanel(*current);
    }
}

void PanelsManager::RestoreLayout(const Layout& layout)
{
    for (const auto& id : m_additionalTabs)
    {
        if (std::none_of(layout.begin(), layout.end(), [&id](const auto& state)
                         { return state.identity == id; }))
            if (auto* panel = m_panelRegistry.Find(id))
                panel->SetOpened(false);
    }

    // Recreate sparse instance numbers before the dock trees resolve their pane identities.
    for (const auto& state : layout)
    {
        const auto& id = state.identity;
        const auto separator = id.rfind(" (");
        if (!state.opened || separator == std::string::npos || !id.ends_with(')') || HasPanel(id) || m_panelRegistry.Find(id))
            continue;
        const auto* primary = TryGetPanelAs<UI::Panel>(id.substr(0u, separator));
        if (!primary || !primary->GetTabFactory())
            continue;
        const char* begin = id.data() + separator + 2u;
        const char* end = id.data() + id.size() - 1u;
        unsigned suffix = 0u;
        const auto parsed = std::from_chars(begin, end, suffix);
        if (parsed.ec != std::errc{} || parsed.ptr != end || suffix < 2u || *begin == '0')
            continue;
        const auto& create = primary->GetTabFactory();
        create(id);
        m_additionalTabs.insert(id);
    }
    m_layoutPersistence.Restore(layout, m_panelRegistry, *m_dockLayout);
}

void PanelsManager::SetWorkspaceLayout(std::string layout)
{
    if (layout.empty())
        return;
    m_workspaceLayout = std::move(layout);
    ++m_workspaceLayoutRevision;
}

std::filesystem::path PanelsManager::GetCustomLayoutDirectory() const
{
    if (m_layoutPath.empty())
        return {};
    return m_layoutPath.parent_path() / "Layouts";
}

void PanelsManager::InitializeLayout(const std::filesystem::path& path)
{
    m_layoutPath = path;
    m_workspaceLayoutPath = path;
    m_workspaceLayoutPath.replace_extension(".docktree");
    m_defaultLayout = CaptureLayout();
    m_defaultWorkspaceLayout = DefaultWorkspaceLayout();
    m_workspaceLayout = m_defaultWorkspaceLayout;

    Layout saved;
    if (UI::DockLayoutPersistence::LoadFromFile(path.string(), saved))
        RestoreLayout(saved);
    std::error_code error;
    if (!m_workspaceLayoutPath.empty() && std::filesystem::is_regular_file(m_workspaceLayoutPath, error))
    {
        std::ifstream file(m_workspaceLayoutPath, std::ios::binary);
        if (file)
        {
            std::ostringstream contents;
            contents << file.rdbuf();
            if (!contents.str().empty())
                m_workspaceLayout = contents.str();
        }
    }
    m_layoutPersistence.MarkSaved(CaptureLayout());
    m_lastSavedWorkspaceLayout = m_workspaceLayout;
}

void PanelsManager::ResetLayout()
{
    RestoreLayout(m_defaultLayout);
    m_workspaceLayout = m_defaultWorkspaceLayout;
    ++m_workspaceLayoutRevision;
}

bool PanelsManager::SaveLayout()
{
    if (m_layoutPath.empty())
        return true;

    auto layout = CaptureLayout();
    const bool panelChanged = m_layoutPersistence.HasPendingChange(layout);
    const bool treeChanged = m_workspaceLayout != m_lastSavedWorkspaceLayout;
    if (!panelChanged && !treeChanged)
        return true;

    if (panelChanged && !UI::DockLayoutPersistence::SaveToFile(m_layoutPath.string(), layout))
        return false;
    if (treeChanged && !m_workspaceLayoutPath.empty())
    {
        const auto parent = m_workspaceLayoutPath.parent_path();
        if (!parent.empty())
        {
            std::error_code error;
            std::filesystem::create_directories(parent, error);
            if (error)
                return false;
        }
        std::ofstream file(m_workspaceLayoutPath, std::ios::binary | std::ios::trunc);
        if (!file)
            return false;
        file << m_workspaceLayout;
        if (!file.good())
            return false;
    }

    m_layoutPersistence.MarkSaved(std::move(layout));
    m_lastSavedWorkspaceLayout = m_workspaceLayout;
    return true;
}

std::vector<std::string> PanelsManager::ListCustomLayouts() const
{
    std::vector<std::string> names;
    const auto directory = GetCustomLayoutDirectory();
    if (directory.empty())
        return names;
    std::error_code error;
    if (!std::filesystem::is_directory(directory, error))
        return names;
    for (const auto& entry : std::filesystem::directory_iterator(directory, error))
    {
        if (error || !entry.is_regular_file())
            continue;
        if (entry.path().extension() == ".docklayout")
            names.push_back(entry.path().stem().string());
    }
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

bool PanelsManager::SaveCustomLayout(const std::string_view name)
{
    const auto sanitized = SanitizeLayoutName(name);
    const auto directory = GetCustomLayoutDirectory();
    if (sanitized.empty() || directory.empty())
        return false;
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error)
        return false;
    const auto base = directory / sanitized;
    const auto flat = CaptureLayout();
    if (!UI::DockLayoutPersistence::SaveToFile((base.string() + ".docklayout"), flat))
        return false;
    std::ofstream tree(base.string() + ".docktree", std::ios::binary | std::ios::trunc);
    if (!tree)
        return false;
    tree << m_workspaceLayout;
    return tree.good();
}

bool PanelsManager::LoadCustomLayout(const std::string_view name)
{
    const auto sanitized = SanitizeLayoutName(name);
    const auto directory = GetCustomLayoutDirectory();
    if (sanitized.empty() || directory.empty())
        return false;
    const auto base = directory / sanitized;
    Layout saved;
    if (!UI::DockLayoutPersistence::LoadFromFile(base.string() + ".docklayout", saved) || saved.empty())
        return false;
    RestoreLayout(saved);
    std::ifstream tree(base.string() + ".docktree", std::ios::binary);
    if (tree)
    {
        std::ostringstream contents;
        contents << tree.rdbuf();
        if (!contents.str().empty())
        {
            m_workspaceLayout = contents.str();
            ++m_workspaceLayoutRevision;
        }
    }
    return true;
}

bool PanelsManager::DeleteCustomLayout(const std::string_view name)
{
    const auto sanitized = SanitizeLayoutName(name);
    const auto directory = GetCustomLayoutDirectory();
    if (sanitized.empty() || directory.empty())
        return false;
    std::error_code error;
    bool removed = std::filesystem::remove(directory / (sanitized + ".docklayout"), error);
    error.clear();
    removed = std::filesystem::remove(directory / (sanitized + ".docktree"), error) || removed;
    return removed && !error;
}

bool PanelsManager::RemovePanel(const std::string& p_id)
{
    const auto found = m_panels.find(p_id);
    if (found == m_panels.end())
        return false;

    UI::Panel* panel = found->second;
    m_additionalTabs.erase(p_id);
    m_panels.erase(found);
    if (panel != nullptr)
        (void)m_panelRegistry.Remove(panel->GetIdentity());

    return true;
}

void PanelsManager::DestroyPanels()
{
    m_additionalTabs.clear();
    m_panels.clear();
    m_panelRegistry.Clear();
}
} // namespace NLS::Editor
