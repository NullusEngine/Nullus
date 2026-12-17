#include "TemplateManager.h"

#include "Filesystem/FileSystemQuery.h"

#include <algorithm>
#include <fstream>

#include <Json/json.hpp>

#include <Debug/Logger.h>

namespace NLS
{

bool ProjectTemplate::HasContent() const
{
    return NLS::Core::FilesystemQuery::Exists(GetContentPath()).value;
}

std::filesystem::path ProjectTemplate::GetContentPath() const
{
    return templateDirectory / "content";
}

void TemplateManager::LoadTemplates(const std::filesystem::path& templateRoot)
{
    m_templates.clear();

    // Two independent tests with different meanings -- "nothing there" versus "there, but not a
    // directory" -- and a caller diagnosing a malformed template wants to know which.
    if (!NLS::Core::FilesystemQuery::Exists(templateRoot).value ||
        !NLS::Core::FilesystemQuery::IsDirectory(templateRoot).value)
    {
        NLS_LOG_WARNING("TemplateManager: Template root does not exist: " + templateRoot.string());
        return;
    }

    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(templateRoot, ec))
    {
        if (!entry.is_directory())
            continue;

        const auto templateDir = entry.path();
        const std::string templateId = templateDir.filename().string();

        // Validate id format: [a-zA-Z0-9_-]
        bool validId = !templateId.empty();
        for (char c : templateId)
        {
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-')
            {
                validId = false;
                break;
            }
        }
        if (!validId)
            continue;

        // Read template.json
        auto jsonPath = templateDir / "template.json";
        if (!NLS::Core::FilesystemQuery::Exists(jsonPath).value)
            continue;

        std::ifstream ifs(jsonPath);
        if (!ifs.is_open())
            continue;

        std::string jsonContent((std::istreambuf_iterator<char>(ifs)),
                                 std::istreambuf_iterator<char>());
        ifs.close();

        auto json = nlohmann::json::parse(jsonContent, nullptr, false);
        if (json.is_discarded())
        {
            NLS_LOG_WARNING("TemplateManager: Failed to parse " + jsonPath.string());
            continue;
        }

        // Validate required fields
        std::string name = json.value("name", std::string {});
        std::string description = json.value("description", std::string {});

        if (name.empty() || name.size() > 64)
            continue;
        if (description.empty() || description.size() > 256)
            continue;

        ProjectTemplate tmpl;
        tmpl.id = templateId;
        tmpl.name = name;
        tmpl.description = description;
        tmpl.templateDirectory = templateDir;
        tmpl.sortOrder = json.value("sortOrder", 0);
        tmpl.is2D = json.value("sceneMode", std::string("3d")) == "2d";
        tmpl.startScene = json.value("startScene", std::string {});
        const std::filesystem::path startPath(tmpl.startScene);
        if (startPath.is_absolute() || std::any_of(startPath.begin(), startPath.end(),
            [](const auto& part) { return part == ".."; })) continue;

        // Optional category (defaults to "Core")
        std::string category = json.value("category", std::string {});
        if (!category.empty())
            tmpl.category = category;

        // Optional preview path
        std::string preview = json.value("preview", std::string {});
        if (!preview.empty())
        {
            auto previewPath = templateDir / preview;
            if (NLS::Core::FilesystemQuery::Exists(previewPath).value)
                tmpl.previewImagePath = previewPath.string();
        }

        m_templates.push_back(std::move(tmpl));
    }

    // Sort by sortOrder ascending
    std::sort(m_templates.begin(), m_templates.end(),
        [](const ProjectTemplate& a, const ProjectTemplate& b)
        {
            return a.sortOrder < b.sortOrder;
        });

    NLS_LOG_INFO("TemplateManager: Loaded " + std::to_string(m_templates.size()) + " templates from " + templateRoot.string());
}

const ProjectTemplate* TemplateManager::GetTemplateById(const std::string& id) const
{
    for (const auto& tmpl : m_templates)
    {
        if (tmpl.id == id)
            return &tmpl;
    }
    return nullptr;
}

} // namespace NLS
