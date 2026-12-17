#pragma once

#include "Settings/EditorSettingsRegistry.h"

#include <filesystem>
#include <optional>

namespace NLS::Editor
{
// Launch-only values that older editor settings files stored next to the live
// settings. They now live in the project file and are only read here once to
// migrate an existing installation.
struct EditorLegacyLaunchOptionValues
{
    std::optional<bool> verticalSynchronization;
    std::optional<int> renderDocStartupCaptureFrames;
};

class EditorSettingsPersistence
{
public:
    static bool Load(const std::filesystem::path& p_path, const EditorSettingsRegistry& p_registry);
    // User-scope objects only (the per-user editor prefs file).
    static bool Save(const std::filesystem::path& p_path, const EditorSettingsRegistry& p_registry);
    // Project-scope objects only (ProjectSettings/editor-settings.json).
    static bool SaveProjectSettings(const std::filesystem::path& p_path, const EditorSettingsRegistry& p_registry);
    static std::filesystem::path ResolveProjectSettingsPath(const std::filesystem::path& projectPath);

    // User-scope settings live per-user (next to EditorPrefs), never inside a
    // project. Load falls back to the legacy project-local file once.
    // The single per-user editor settings file (next to EditorPrefs).
    static std::filesystem::path UserSettingsPath();
    static bool ResetToDefaults(const EditorSettingsRegistry& p_registry, const std::string& p_id);
    static bool ResetAllToDefaults(const EditorSettingsRegistry& p_registry);

    // Reads the launch options that previous editor versions persisted in the
    // settings file. Returns empty optionals when the file or the fields are
    // absent, so callers can fall back to the project file or to defaults.
    static EditorLegacyLaunchOptionValues ReadLegacyLaunchOptionValues(const std::filesystem::path& p_path);
};
}
