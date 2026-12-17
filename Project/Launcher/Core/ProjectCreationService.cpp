#include "ProjectCreationService.h"

#include "LauncherProjectMetadata.h"
#include "LauncherSettings.h"

#include <Base/Guid.h>
#include <Platform/Utils/PlatformFileSystem.h>

#include <algorithm>
#include <fstream>
#include <regex>
#include <system_error>

namespace NLS
{
namespace
{
bool IsSafeProjectName(const std::string& name)
{
    if (name.empty() || name.size() > 128u ||
        !std::regex_match(name, std::regex("^[a-zA-Z0-9_-]+$")))
    {
        return false;
    }
    if (Platform::IsReservedFileName(name))
        return false;
    return true;
}

bool IsWithinDirectory(const std::filesystem::path& child, const std::filesystem::path& parent)
{
    const auto normalizedChild = child.lexically_normal();
    const auto normalizedParent = parent.lexically_normal();
    auto childPart = normalizedChild.begin();
    auto parentPart = normalizedParent.begin();
    for (; parentPart != normalizedParent.end(); ++parentPart, ++childPart)
    {
        if (childPart == normalizedChild.end() ||
            !Platform::ArePathComponentsEquivalent(*childPart, *parentPart))
            return false;
    }
    return true;
}

bool CopyTemplateContents(const ProjectTemplate& projectTemplate,
    const std::filesystem::path& destination, std::error_code& error)
{
    if (!projectTemplate.HasContent())
        return true;

    const auto contentRoot = projectTemplate.GetContentPath();
    std::filesystem::recursive_directory_iterator iterator(contentRoot, error);
    const std::filesystem::recursive_directory_iterator end;
    for (; !error && iterator != end; iterator.increment(error))
    {
        const auto status = iterator->symlink_status(error);
        if (error)
            return false;
        if (std::filesystem::is_symlink(status))
        {
            error = std::make_error_code(std::errc::operation_not_supported);
            return false;
        }

        const auto relative = iterator->path().lexically_relative(contentRoot);
        if (relative.empty() || relative.is_absolute() ||
            std::any_of(relative.begin(), relative.end(), [](const auto& part) { return part == ".."; }))
        {
            error = std::make_error_code(std::errc::permission_denied);
            return false;
        }

        const auto target = destination / relative;
        if (!IsWithinDirectory(target, destination))
        {
            error = std::make_error_code(std::errc::permission_denied);
            return false;
        }
        if (std::filesystem::is_directory(status))
        {
            std::filesystem::create_directories(target, error);
        }
        else if (std::filesystem::is_regular_file(status))
        {
            std::filesystem::create_directories(target.parent_path(), error);
            if (!error)
                std::filesystem::copy_file(iterator->path(), target,
                    std::filesystem::copy_options::none, error);
        }
        else
        {
            error = std::make_error_code(std::errc::operation_not_supported);
        }
    }
    return !error;
}

bool WriteProjectFile(const ProjectCreationConfig& config,
    const ProjectTemplate& projectTemplate,
    const std::filesystem::path& stage,
    std::error_code& error)
{
    const auto projectFile = stage / (config.projectName + ".nullus");
    std::ofstream output(projectFile, std::ios::binary | std::ios::trunc);
    if (!output.is_open())
    {
        error = std::make_error_code(std::errc::io_error);
        return false;
    }

    output << "executable_name=Game\nstart_scene=" << projectTemplate.startScene
        << "\nscene_view_2d=" << (projectTemplate.is2D ? "true" : "false")
        << "\nrhi_thread_mode=backend_default\nrenderdoc_enabled=false\nrenderdoc_capture_after_frames=0"
        << "\nopengl_major=4\nopengl_minor=3\n";
    output.close();
    if (!output.good())
    {
        error = std::make_error_code(std::errc::io_error);
        return false;
    }
    {
        // Project settings live in the serialized settings objects; the
        // project file only carries launch identity keys now.
        const auto settingsDir = stage / "ProjectSettings";
        std::filesystem::create_directories(settingsDir, error);
        if (error)
            return false;
        std::ofstream settingsOutput(settingsDir / "editor-settings.json", std::ios::binary | std::ios::trunc);
        if (!settingsOutput.is_open())
        {
            error = std::make_error_code(std::errc::io_error);
            return false;
        }
        settingsOutput << "{\"version\":3,\"objects\":{"
            << "\"editor.project.player\":{\"fields\":{\"gravity\":-9.81,\"xResolution\":" << config.windowWidth
            << ",\"yResolution\":" << config.windowHeight
            << ",\"fullscreen\":false,\"vsync\":" << (config.vsync ? "true" : "false") << ",\"devBuild\":true}},"
            << "\"editor.project.graphics\":{\"fields\":{\"graphicsBackend\":\"" << Render::ToString(config.selectedBackend)
            << "\",\"threadedRendering\":true,\"multiSampling\":" << (config.multiSampling ? "true" : "false")
            << ",\"samples\":" << config.sampleCount << "}},"
            << "\"editor.project.debugging\":{\"fields\":{\"csharpDebugging\":false,\"luaPandaDebugging\":false,"
            << "\"luaPandaPort\":8818,\"stopOnEntry\":false,\"vscodePath\":\"\"}}}}";
        settingsOutput.close();
        if (!settingsOutput.good())
        {
            error = std::make_error_code(std::errc::io_error);
            return false;
        }
    }
    if (!WriteProjectLastEditorExecutable(stage, config.editorExecutablePath))
    {
        error = std::make_error_code(std::errc::io_error);
        return false;
    }
    return true;
}

void RemoveStagingDirectory(const std::filesystem::path& staging,
    const std::filesystem::path& parent)
{
    if (staging.empty() || staging.parent_path().lexically_normal() != parent.lexically_normal() ||
        staging.filename().string().rfind(".nullus-staging-", 0u) != 0u)
    {
        return;
    }
    std::error_code ignored;
    std::filesystem::remove_all(staging, ignored);
}
}

ProjectCreationValidationResult ValidateProjectCreationConfig(const ProjectCreationConfig& config)
{
    if (config.editorExecutablePath.empty() ||
        !LauncherSettings::IsValidEngineExecutablePath(config.editorExecutablePath))
    {
        return { false, LauncherTextKey::WizardEditorVersionRequired, true };
    }

    if (config.projectName.empty())
        return { false, LauncherTextKey::NameEmpty, false };
    if (config.projectName.size() > 128u)
        return { false, LauncherTextKey::NameTooLong, false };
    if (!IsSafeProjectName(config.projectName))
        return { false, LauncherTextKey::NameInvalid, false };
    if (config.projectLocation.empty())
        return { false, LauncherTextKey::LocationEmpty, false };

    std::error_code error;
    const std::filesystem::path location(config.projectLocation);
    if (!std::filesystem::is_directory(location, error) || error)
        return { false, LauncherTextKey::LocationNotExist, false };
    if (!Platform::IsDirectoryWritable(location))
        return { false, LauncherTextKey::LocationNotWritable, false };

    const auto projectPath = location / config.projectName;
    if (std::filesystem::exists(projectPath, error) || error)
        return { false, LauncherTextKey::DirExistsPrefix, false };

    if (config.windowWidth < 640 || config.windowWidth > 7680 ||
        config.windowHeight < 480 || config.windowHeight > 4320)
    {
        return { false, LauncherTextKey::ResolutionInvalid, false };
    }

    return { true, LauncherTextKey::MissingText, false };
}

namespace LauncherCore
{
ProjectCreationValidationResult ProjectCreationService::Validate(
    const ProjectCreationConfig& config,
    const ProjectTemplate* projectTemplate)
{
    const auto result = ValidateProjectCreationConfig(config);
    if (!result.ok)
        return result;
    if (projectTemplate == nullptr || projectTemplate->id.empty() ||
        (!config.templateId.empty() && projectTemplate->id != config.templateId))
    {
        return { false, LauncherTextKey::TemplateUnavailable, false };
    }
    if (projectTemplate->HasContent() && !std::filesystem::is_directory(projectTemplate->GetContentPath()))
        return { false, LauncherTextKey::TemplateUnavailable, false };
    return result;
}

ProjectCreationResult ProjectCreationService::Create(
    const ProjectCreationConfig& config,
    const ProjectTemplate& projectTemplate)
{
    const auto validation = Validate(config, &projectTemplate);
    if (!validation.ok)
        return { false, {}, validation.messageKey, {} };

    const std::filesystem::path parent(config.projectLocation);
    const auto target = parent / config.projectName;
    std::filesystem::path staging;
    std::error_code error;
    for (unsigned attempt = 0; attempt < 8u; ++attempt)
    {
        staging = parent / (".nullus-staging-" + NLS::Guid::New().ToString());
        if (std::filesystem::create_directory(staging, error))
            break;
        if (error != std::errc::file_exists)
            return { false, {}, LauncherTextKey::CreateDirFailed, error.message() };
        error.clear();
        staging.clear();
    }
    if (staging.empty())
        return { false, {}, LauncherTextKey::CreateDirFailed, "Could not reserve a staging directory." };

    const auto fail = [&](const LauncherTextKey key, std::string detail)
    {
        RemoveStagingDirectory(staging, parent);
        return ProjectCreationResult{ false, {}, key, std::move(detail) };
    };

    for (const char* directory : { "Assets", "Logs", "UserSettings", "ProjectSettings" })
    {
        std::filesystem::create_directories(staging / directory, error);
        if (error)
            return fail(LauncherTextKey::CreateDirFailed, error.message());
    }

    if (!CopyTemplateContents(projectTemplate, staging, error))
        return fail(LauncherTextKey::TemplateCopyFailed, error.message());
    if (!WriteProjectFile(config, projectTemplate, staging, error))
        return fail(LauncherTextKey::CreateFileFailed, error.message());

    std::filesystem::rename(staging, target, error);
    if (error)
        return fail(LauncherTextKey::CreateDirFailed, error.message());
    return { true, target, LauncherTextKey::ProjectCreated, {} };
}
} // namespace LauncherCore
} // namespace NLS
