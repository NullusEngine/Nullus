#include "Settings/EditorPrefs.h"

#include <cstdlib>
#include <fstream>

#include "Core/Filesystem/FileSystem.h"

namespace NLS::Editor
{
namespace
{
constexpr int kVersion = 1;

std::string EnvValue(const char* name)
{
    const char* value = std::getenv(name);
    return value != nullptr ? value : "";
}
}

EditorPrefs::EditorPrefs() = default;

EditorPrefs& EditorPrefs::Instance()
{
    static EditorPrefs instance;
    return instance;
}

std::filesystem::path EditorPrefs::StateDirectory()
{
    const auto override = EnvValue("NULLUS_EDITOR_STATE_DIR");
    if (!override.empty())
        return std::filesystem::path(override);
    const auto appData = EnvValue("APPDATA");
    if (!appData.empty())
        return std::filesystem::path(appData) / "Nullus";
    const auto home = EnvValue("HOME");
    if (!home.empty())
        return std::filesystem::path(home) / ".nullus";
    return std::filesystem::path("UserSettings");
}

std::filesystem::path EditorPrefs::DefaultPath()
{
    return StateDirectory() / "editor-prefs.json";
}

std::filesystem::path EditorPrefs::DefaultEditorSettingsPath()
{
    return StateDirectory() / "editor-settings.json";
}

void EditorPrefs::SetPath(std::filesystem::path path)
{
    m_path = std::move(path);
    m_values.clear();
    m_loaded = false;
}

void EditorPrefs::EnsureLoaded() const
{
    if (m_loaded)
        return;
    m_loaded = true;
    if (m_path.empty())
        m_path = DefaultPath();
    std::ifstream file(m_path);
    if (!file.is_open())
        return;
    const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::string error;
    const auto root = Json::parse(content, error);
    if (!error.empty() || !root.is_object() || !root["values"].is_object())
        return;
    const Json valuesJson = root["values"];
    for (const auto& [key, value] : valuesJson.object_items())
        m_values[key] = Json(value);
}

bool EditorPrefs::Load()
{
    m_values.clear();
    m_loaded = false;
    EnsureLoaded();
    return true;
}

bool EditorPrefs::Save() const
{
    EnsureLoaded();
    if (m_path.empty())
        m_path = DefaultPath();
    std::error_code ec;
    if (m_path.has_parent_path())
        std::filesystem::create_directories(m_path.parent_path(), ec);

    Json::object values;
    for (const auto& [key, value] : m_values)
        values[key] = value;
    const Json root = Json::object{{"version", kVersion}, {"values", values}};

    const auto tempPath = m_path.string() + ".tmp";
    {
        std::ofstream file(tempPath, std::ios::trunc);
        if (!file.is_open())
            return false;
        file << root.dump();
        if (!file.good())
            return false;
    }
    std::filesystem::rename(tempPath, m_path, ec);
    if (ec)
    {
        std::filesystem::remove(m_path, ec);
        ec.clear();
        std::filesystem::rename(tempPath, m_path, ec);
    }
    return !ec;
}

bool EditorPrefs::Has(const std::string& key) const
{
    EnsureLoaded();
    return m_values.contains(key);
}

bool EditorPrefs::GetBool(const std::string& key, bool fallback) const
{
    EnsureLoaded();
    const auto it = m_values.find(key);
    return it != m_values.end() && it->second.is_bool() ? it->second.bool_value() : fallback;
}

int EditorPrefs::GetInt(const std::string& key, int fallback) const
{
    EnsureLoaded();
    const auto it = m_values.find(key);
    return it != m_values.end() && it->second.is_number()
        ? static_cast<int>(it->second.number_value())
        : fallback;
}

double EditorPrefs::GetFloat(const std::string& key, double fallback) const
{
    EnsureLoaded();
    const auto it = m_values.find(key);
    return it != m_values.end() && it->second.is_number() ? it->second.number_value() : fallback;
}

std::string EditorPrefs::GetString(const std::string& key, const std::string& fallback) const
{
    EnsureLoaded();
    const auto it = m_values.find(key);
    return it != m_values.end() && it->second.is_string() ? it->second.string_value() : fallback;
}

void EditorPrefs::SetBool(const std::string& key, bool value)
{
    EnsureLoaded();
    m_values[key] = value;
    (void)Save();
}

void EditorPrefs::SetInt(const std::string& key, int value)
{
    EnsureLoaded();
    m_values[key] = value;
    (void)Save();
}

void EditorPrefs::SetFloat(const std::string& key, double value)
{
    EnsureLoaded();
    m_values[key] = value;
    (void)Save();
}

void EditorPrefs::SetString(const std::string& key, const std::string& value)
{
    EnsureLoaded();
    m_values[key] = value;
    (void)Save();
}

void EditorPrefs::DeleteKey(const std::string& key)
{
    EnsureLoaded();
    if (m_values.erase(key) > 0)
        (void)Save();
}

void EditorPrefs::Clear()
{
    EnsureLoaded();
    m_values.clear();
    (void)Save();
}

std::vector<std::string> EditorPrefs::Keys() const
{
    EnsureLoaded();
    std::vector<std::string> keys;
    keys.reserve(m_values.size());
    for (const auto& [key, _] : m_values)
        keys.push_back(key);
    return keys;
}
}
