#include "Panels/MainToolbarRegistry.h"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace NLS::Editor
{
namespace
{
std::vector<std::string> Split(const std::string& line)
{
    std::vector<std::string> result;
    std::stringstream stream(line);
    std::string value;
    while (std::getline(stream, value, '|')) result.push_back(value);
    return result;
}
}

MainToolbarRegistry& MainToolbarRegistry::Get()
{
    static MainToolbarRegistry registry;
    return registry;
}

ToolbarElementDescriptor* MainToolbarRegistry::FindMutable(const std::string_view id)
{
    const auto found = std::find_if(m_elements.begin(), m_elements.end(),
        [id](const auto& item) { return item.id == id; });
    return found == m_elements.end() ? nullptr : &*found;
}

bool MainToolbarRegistry::Register(ToolbarElementDescriptor descriptor)
{
    if (descriptor.id.empty() || !descriptor.build || FindMutable(descriptor.id) != nullptr) return false;
    m_elements.push_back(std::move(descriptor));
    std::stable_sort(m_elements.begin(), m_elements.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.order < rhs.order;
    });
    return true;
}

bool MainToolbarRegistry::Unregister(const std::string_view id)
{
    const auto found = std::remove_if(m_elements.begin(), m_elements.end(),
        [id](const auto& item) { return item.id == id; });
    if (found == m_elements.end()) return false;
    m_elements.erase(found, m_elements.end());
    return true;
}

bool MainToolbarRegistry::SetVisible(const std::string_view id, const bool visible)
{
    auto* item = FindMutable(id);
    if (!item) return false;
    item->visible = visible;
    return true;
}

bool MainToolbarRegistry::SetOrder(const std::string_view id, const int order)
{
    auto* item = FindMutable(id);
    if (!item) return false;
    item->order = order;
    std::stable_sort(m_elements.begin(), m_elements.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.order < rhs.order;
    });
    return true;
}

bool MainToolbarRegistry::SetOverflow(const std::string_view id, const bool overflow)
{
    auto* item = FindMutable(id);
    if (!item) return false;
    item->overflow = overflow;
    return true;
}

void MainToolbarRegistry::Append(UI::UIElement& parent, const float width) const
{
    for (const auto& item : m_elements)
        if (item.visible && !item.overflow && item.build)
            item.build(parent, width);
}

bool MainToolbarRegistry::Load(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) return false;
    std::string line;
    while (std::getline(file, line))
    {
        const auto fields = Split(line);
        if (fields.size() < 4 || fields[0] == "version") continue;
        auto* item = FindMutable(fields[0]);
        if (!item) continue;
        try
        {
            item->order = std::stoi(fields[1]);
            item->visible = fields[2] == "1";
            item->overflow = fields[3] == "1";
        }
        catch (...) { }
    }
    std::stable_sort(m_elements.begin(), m_elements.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.order < rhs.order;
    });
    return true;
}

bool MainToolbarRegistry::Save(const std::filesystem::path& path) const
{
    std::error_code error;
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream file(path, std::ios::trunc);
    if (!file) return false;
    file << "version|1\n";
    for (const auto& item : m_elements)
        file << item.id << '|' << item.order << '|' << (item.visible ? 1 : 0) << '|' << (item.overflow ? 1 : 0) << '\n';
    return static_cast<bool>(file);
}
}
