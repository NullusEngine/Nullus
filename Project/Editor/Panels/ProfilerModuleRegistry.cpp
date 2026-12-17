#include "Panels/ProfilerModuleRegistry.h"
#include "Settings/EditorPrefs.h"

#include <Json/json.hpp>

#include <algorithm>
#include <cctype>

namespace NLS::Editor
{
namespace
{
constexpr const char* kPrefsKey = "ProfilerModules.Config";

std::vector<ProfilerModuleEntry> BuiltinModules()
{
    return {
        {"cpu", "CPU Usage", "", 0, true, false},
        {"gpu", "GPU Usage", "", 1, true, false},
        {"bottlenecks", "Bottlenecks", "", 2, true, false},
        {"fileio", "FileIO", "", 3, true, false},
        {"rendering", "Rendering", "Render", 4, true, false},
        {"memory", "Memory", "Memory", 5, true, false},
    };
}

std::string SanitizeModuleId(std::string name)
{
    std::string id;
    for (const char c : name)
    {
        const unsigned char uch = static_cast<unsigned char>(c);
        if (std::isalnum(uch) != 0)
            id += static_cast<char>(std::tolower(uch));
        else if (!id.empty() && id.back() != '_')
            id += '_';
    }
    while (!id.empty() && id.back() == '_')
        id.pop_back();
    return id;
}
}

ProfilerModuleRegistry& ProfilerModuleRegistry::Instance()
{
    static ProfilerModuleRegistry instance;
    return instance;
}

ProfilerModuleRegistry::ProfilerModuleRegistry()
    : m_modules(BuiltinModules())
{
}

const ProfilerModuleEntry* ProfilerModuleRegistry::Find(const std::string& id) const
{
    const auto found = std::find_if(m_modules.begin(), m_modules.end(),
        [&id](const ProfilerModuleEntry& entry) { return entry.id == id; });
    return found == m_modules.end() ? nullptr : &*found;
}

bool ProfilerModuleRegistry::IsEnabled(const std::string& id) const
{
    const auto* entry = Find(id);
    return entry == nullptr || entry->enabled;
}

void ProfilerModuleRegistry::ObserveCategory(const std::string& category)
{
    if (category.empty() || category == "FileIO")
        return;
    const auto id = "counter:" + category;
    if (std::any_of(m_modules.begin(), m_modules.end(), [&](const auto& item)
                    { return item.id == id || (!item.dynamic && item.counterCategory == category); }))
        return;
    m_modules.push_back({id, category, category, static_cast<int>(m_modules.size()), true, false});
    TouchRevision();
}

void ProfilerModuleRegistry::SetEnabled(const std::string& id, const bool enabled)
{
    for (auto& entry : m_modules)
    {
        if (entry.id == id && entry.enabled != enabled)
        {
            entry.enabled = enabled;
            TouchRevision();
        }
    }
    Save();
}

void ProfilerModuleRegistry::Move(const std::string& id, const int direction)
{
    const auto found = std::find_if(m_modules.begin(), m_modules.end(),
        [&id](const ProfilerModuleEntry& entry) { return entry.id == id; });
    if (found == m_modules.end())
        return;
    const size_t index = static_cast<size_t>(std::distance(m_modules.begin(), found));
    if (direction < 0 && index > 0u)
        std::swap(m_modules[index], m_modules[index - 1u]);
    else if (direction > 0 && index + 1u < m_modules.size())
        std::swap(m_modules[index], m_modules[index + 1u]);
    else
        return;
    for (size_t position = 0u; position < m_modules.size(); ++position)
        m_modules[position].order = static_cast<int>(position);
    TouchRevision();
    Save();
}

std::string ProfilerModuleRegistry::AddDynamicModule(const std::string& displayName, const std::string& counterCategory)
{
    const std::string baseId = SanitizeModuleId(displayName);
    if (baseId.empty() || counterCategory.empty())
        return {};
    std::string id = "dynamic:" + baseId;
    for (int suffix = 2; Find(id) != nullptr; ++suffix)
        id = "dynamic:" + baseId + "_" + std::to_string(suffix);

    ProfilerModuleEntry entry;
    entry.id = id;
    entry.displayName = displayName;
    entry.counterCategory = counterCategory;
    entry.order = m_modules.empty() ? 0 : m_modules.back().order + 1;
    entry.enabled = true;
    entry.dynamic = true;
    m_modules.push_back(std::move(entry));
    SortByOrder();
    TouchRevision();
    Save();
    return id;
}

bool ProfilerModuleRegistry::RemoveDynamicModule(const std::string& id)
{
    const auto found = std::find_if(m_modules.begin(), m_modules.end(),
        [&id](const ProfilerModuleEntry& entry) { return entry.id == id && entry.dynamic; });
    if (found == m_modules.end())
        return false;
    m_modules.erase(found);
    for (size_t position = 0u; position < m_modules.size(); ++position)
        m_modules[position].order = static_cast<int>(position);
    TouchRevision();
    Save();
    return true;
}

void ProfilerModuleRegistry::ResetDefaults()
{
    m_modules = BuiltinModules();
    TouchRevision();
    Save();
}

void ProfilerModuleRegistry::Load()
{
    LoadFrom(EditorPrefs::Instance());
}

void ProfilerModuleRegistry::Save() const
{
    if (m_prefsEnabled)
        SaveTo(EditorPrefs::Instance());
}

void ProfilerModuleRegistry::LoadFrom(EditorPrefs& prefs)
{
    m_prefsEnabled = true;
    const std::string stored = prefs.GetString(kPrefsKey, "");
    if (stored.empty())
        return;
    try
    {
        const auto parsed = nlohmann::json::parse(stored);
        if (!parsed.is_array())
            return;
        std::vector<ProfilerModuleEntry> loaded;
        for (const auto& item : parsed)
        {
            if (!item.is_object())
                continue;
            ProfilerModuleEntry entry;
            entry.id = item.value("id", std::string{});
            entry.displayName = item.value("name", std::string{});
            entry.counterCategory = item.value("category", std::string{});
            entry.order = item.value("order", 0);
            entry.enabled = item.value("enabled", true);
            entry.dynamic = item.value("dynamic", false);
            if (!entry.id.empty())
                loaded.push_back(std::move(entry));
        }
        if (!loaded.empty())
        {
            m_modules = std::move(loaded);
            SortByOrder();
            TouchRevision();
        }
    }
    catch (...)
    {
        // Corrupt persisted config: keep the built-in defaults.
    }
}

void ProfilerModuleRegistry::SaveTo(EditorPrefs& prefs) const
{
    nlohmann::json array = nlohmann::json::array();
    for (const auto& entry : m_modules)
    {
        array.push_back({
            {"id", entry.id},
            {"name", entry.displayName},
            {"category", entry.counterCategory},
            {"order", entry.order},
            {"enabled", entry.enabled},
            {"dynamic", entry.dynamic},
        });
    }
    prefs.SetString(kPrefsKey, array.dump());
}

void ProfilerModuleRegistry::ResetForTesting()
{
    m_modules = BuiltinModules();
    m_prefsEnabled = false;
    TouchRevision();
}

void ProfilerModuleRegistry::SortByOrder()
{
    std::stable_sort(m_modules.begin(), m_modules.end(),
        [](const ProfilerModuleEntry& left, const ProfilerModuleEntry& right) { return left.order < right.order; });
}
}
