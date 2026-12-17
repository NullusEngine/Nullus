#include <Settings/ProjectLaunchOptions.h>
#include "Core/Filesystem/FileSystemQuery.h"

#include <Core/Filesystem/IniFile.h>
#include <Reflection/JsonConfig.h>

#include <fstream>

namespace NLS::Engine
{

namespace
{
std::filesystem::path ProjectSettingsJsonPath(const std::filesystem::path& projectFilePath)
{
    return projectFilePath.parent_path() / "ProjectSettings" / "editor-settings.json";
}

// vsync lives in the serialized project settings (single source of truth);
// the INI key is only a migration read fallback for untouched projects.
std::optional<bool> ReadJsonVerticalSynchronization(const std::filesystem::path& projectFilePath)
{
    std::ifstream file(ProjectSettingsJsonPath(projectFilePath));
    if (!file.is_open())
        return std::nullopt;
    const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::string error;
    const Json root = Json::parse(content, error);
    if (!error.empty() || !root.is_object())
        return std::nullopt;
    const Json fields = root["objects"]["editor.project.player"]["fields"];
    if (fields.is_object() && fields["vsync"].is_bool())
        return fields["vsync"].bool_value();
    return std::nullopt;
}

bool WriteJsonVerticalSynchronization(const std::filesystem::path& projectFilePath, bool value, std::string* outError)
{
    const auto path = ProjectSettingsJsonPath(projectFilePath);
    Json root = Json::object{};
    {
        std::ifstream file(path);
        if (file.is_open())
        {
            const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            std::string error;
            const Json parsed = Json::parse(content, error);
            if (error.empty() && parsed.is_object())
                root = parsed;
        }
    }
    auto& native = root.native();
    if (!native.contains("objects") || !native["objects"].is_object())
        native["objects"] = nlohmann::json::object();
    auto& objects = native["objects"];
    if (!objects.contains("editor.project.player") || !objects["editor.project.player"].is_object())
        objects["editor.project.player"] = nlohmann::json::object();
    auto& player = objects["editor.project.player"];
    if (!player.contains("fields") || !player["fields"].is_object())
        player["fields"] = nlohmann::json::object();
    player["fields"]["vsync"] = value;

    std::error_code ec;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);
    const auto tempPath = path.string() + ".tmp";
    {
        std::ofstream file(tempPath, std::ios::trunc);
        if (!file.is_open())
        {
            if (outError != nullptr)
                *outError = "Could not write project settings file: " + path.string();
            return false;
        }
        file << root.dump();
        if (!file.good())
        {
            if (outError != nullptr)
                *outError = "Could not write project settings file: " + path.string();
            return false;
        }
    }
    std::filesystem::rename(tempPath, path, ec);
    if (ec)
    {
        std::filesystem::remove(path, ec);
        ec.clear();
        std::filesystem::rename(tempPath, path, ec);
    }
    if (ec)
    {
        if (outError != nullptr)
            *outError = "Could not replace project settings file: " + path.string();
        return false;
    }
    return true;
}
}

ProjectLaunchOptions ReadProjectLaunchOptions(
    const std::filesystem::path& p_projectFilePath,
    std::string* p_outError)
{
    if (p_outError != nullptr)
        p_outError->clear();

    ProjectLaunchOptions options;
    std::error_code error;
    if (p_projectFilePath.empty() || !NLS::Core::FilesystemQuery::Exists(p_projectFilePath).value)
        return options;

    try
    {
        Filesystem::IniFile projectFile(p_projectFilePath.string());
        if (const auto vsync = ReadJsonVerticalSynchronization(p_projectFilePath))
        {
            options.verticalSynchronization = *vsync;
            options.hasVerticalSynchronization = true;
        }
        else if (projectFile.IsKeyExisting(ProjectLaunchOptionKeys::VerticalSynchronization))
        {
            options.verticalSynchronization = projectFile.GetOrDefault<bool>(
                ProjectLaunchOptionKeys::VerticalSynchronization, options.verticalSynchronization);
            options.hasVerticalSynchronization = true;
        }
        if (projectFile.IsKeyExisting(ProjectLaunchOptionKeys::RhiThreadMode))
        {
            const auto value = projectFile.GetOrDefault<std::string>(ProjectLaunchOptionKeys::RhiThreadMode, "");
            const auto mode = Render::ParseRhiThreadModePreference(value);
            if (!mode.has_value())
            {
                if (p_outError != nullptr)
                    *p_outError = "Invalid rhi_thread_mode: " + value;
                return options;
            }
            options.rhiThreadMode = *mode;
            options.hasRhiThreadMode = true;
        }
        if (projectFile.IsKeyExisting(ProjectLaunchOptionKeys::RenderDocStartupCaptureFrames))
        {
            options.renderDocStartupCaptureFrames = projectFile.GetOrDefault<int>(
                ProjectLaunchOptionKeys::RenderDocStartupCaptureFrames, options.renderDocStartupCaptureFrames);
            options.hasRenderDocStartupCaptureFrames = true;
        }
    }
    catch (const std::exception& exception)
    {
        if (p_outError != nullptr)
            *p_outError = exception.what();
        return options;
    }

    if (options.renderDocStartupCaptureFrames < 0)
        options.renderDocStartupCaptureFrames = 0;

    return options;
}

bool WriteProjectLaunchOptions(
    const std::filesystem::path& p_projectFilePath,
    const ProjectLaunchOptions& p_options,
    std::string* p_outError)
{
    if (p_outError != nullptr)
        p_outError->clear();

    if (p_projectFilePath.empty())
    {
        if (p_outError != nullptr)
            *p_outError = "No project file path was supplied.";
        return false;
    }

    const char* const rhiMode = Render::ToConfigString(p_options.rhiThreadMode);
    if (rhiMode == nullptr)
    {
        if (p_outError != nullptr)
            *p_outError = "Invalid RHI thread mode preference.";
        return false;
    }

    try
    {
        Filesystem::IniFile projectFile(p_projectFilePath.string());
        const auto store = [&projectFile](const char* p_key, const auto& p_value)
        {
            if (!projectFile.Set(p_key, p_value))
                projectFile.Add(p_key, p_value);
        };

        if (!WriteJsonVerticalSynchronization(p_projectFilePath, p_options.verticalSynchronization, p_outError))
            return false;
        projectFile.Remove(ProjectLaunchOptionKeys::VerticalSynchronization);
        projectFile.Remove("enable_threaded_rendering");
        store(ProjectLaunchOptionKeys::RhiThreadMode, std::string(rhiMode));
        store(
            ProjectLaunchOptionKeys::RenderDocStartupCaptureFrames,
            p_options.renderDocStartupCaptureFrames < 0 ? 0 : p_options.renderDocStartupCaptureFrames);
        projectFile.Rewrite();
        return true;
    }
    catch (const std::exception& exception)
    {
        if (p_outError != nullptr)
            *p_outError = exception.what();
        return false;
    }
}
}
