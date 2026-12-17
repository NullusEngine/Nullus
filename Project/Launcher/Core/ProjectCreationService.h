#pragma once

#include "ProjectCreationWizard.h"
#include "TemplateManager.h"

#include <filesystem>
#include <string>

namespace NLS::LauncherCore
{
struct ProjectCreationResult
{
    bool success = false;
    std::filesystem::path projectPath;
    LauncherTextKey messageKey = LauncherTextKey::ProjectCreateFailed;
    std::string detail;
};

class ProjectCreationService
{
public:
    [[nodiscard]] static ProjectCreationValidationResult Validate(
        const ProjectCreationConfig& config,
        const ProjectTemplate* projectTemplate);

    [[nodiscard]] static ProjectCreationResult Create(
        const ProjectCreationConfig& config,
        const ProjectTemplate& projectTemplate);
};
} // namespace NLS::LauncherCore
