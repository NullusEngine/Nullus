#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "Reflection/JsonConfig.h"

namespace NLS::Editor
{
// Per-user editor preferences: one typed
// key/value store living outside any project, so preferences follow the user
// across projects and are never committed with project content. The editor
// settings file itself (editor-settings.json) lives next to it.
class EditorPrefs
{
public:
    static EditorPrefs& Instance();

    // Directory that holds per-user editor state (editor-prefs.json and the
    // shortcut profiles). NULLUS_EDITOR_STATE_DIR overrides for tests/tools.
    static std::filesystem::path StateDirectory();
    static std::filesystem::path DefaultPath();
    // The per-user editor-settings.json (project-independent).
    static std::filesystem::path DefaultEditorSettingsPath();

    void SetPath(std::filesystem::path path);
    const std::filesystem::path& GetPath() const { return m_path; }
    bool Load();
    bool Save() const;
    void Sync() const { (void)Save(); }

    bool Has(const std::string& key) const;
    bool GetBool(const std::string& key, bool fallback) const;
    int GetInt(const std::string& key, int fallback) const;
    double GetFloat(const std::string& key, double fallback) const;
    std::string GetString(const std::string& key, const std::string& fallback) const;

    void SetBool(const std::string& key, bool value);
    void SetInt(const std::string& key, int value);
    void SetFloat(const std::string& key, double value);
    void SetString(const std::string& key, const std::string& value);
    void DeleteKey(const std::string& key);
    void Clear();

    std::vector<std::string> Keys() const;

private:
    EditorPrefs();
    void EnsureLoaded() const;

    mutable std::filesystem::path m_path;
    mutable std::map<std::string, Json> m_values;
    mutable bool m_loaded = false;
};
}
