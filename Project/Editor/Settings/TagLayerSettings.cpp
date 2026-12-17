#include "Settings/TagLayerSettings.h"
#include "Settings/EditorSettings.h"

#include <Reflection/JsonConfig.h>

#include <algorithm>
#include <fstream>
#include <set>

namespace NLS::Editor
{
namespace
{
uint64_t g_tagLayerRevision = 1u;
const std::vector<std::string>& DefaultTags()
{
    static const std::vector<std::string> tags {
        "Untagged",
        "Respawn",
        "Finish",
        "EditorOnly",
        "MainCamera",
        "Player",
        "GameController"
    };
    return tags;
}

const std::array<std::string, TagLayerSettings::LayerCount>& DefaultLayers()
{
    static const std::array<std::string, TagLayerSettings::LayerCount> layers {
        "Default",
        "TransparentFX",
        "Ignore Raycast",
        "",
        "Water",
        "UI",
        "",
        "",
        "User Layer 8",
        "User Layer 9",
        "User Layer 10",
        "User Layer 11",
        "User Layer 12",
        "User Layer 13",
        "User Layer 14",
        "User Layer 15",
        "User Layer 16",
        "User Layer 17",
        "User Layer 18",
        "User Layer 19",
        "User Layer 20",
        "User Layer 21",
        "User Layer 22",
        "User Layer 23",
        "User Layer 24",
        "User Layer 25",
        "User Layer 26",
        "User Layer 27",
        "User Layer 28",
        "User Layer 29",
        "User Layer 30",
        "User Layer 31"
    };
    return layers;
}

std::vector<std::string>& TagsStorage()
{
    static std::vector<std::string> tags = DefaultTags();
    return tags;
}

std::array<std::string, TagLayerSettings::LayerCount>& LayersStorage()
{
    static std::array<std::string, TagLayerSettings::LayerCount> layers = DefaultLayers();
    return layers;
}

std::array<std::string, TagLayerSettings::LayerCount> ValidatedLayers(
    std::array<std::string, TagLayerSettings::LayerCount> layers)
{
    const auto& defaults = DefaultLayers();
    for (size_t index = 0; index < TagLayerSettings::FirstUserLayer; ++index)
        layers[index] = defaults[index];
    return layers;
}
} // namespace

uint64_t TagLayerSettings::GetRevision()
{
    return g_tagLayerRevision;
}
const std::vector<std::string>& TagLayerSettings::GetTags()
{
    return TagsStorage();
}

const std::array<std::string, TagLayerSettings::LayerCount>& TagLayerSettings::GetLayers()
{
    return LayersStorage();
}

const std::array<std::string, TagLayerSettings::LayerCount>& TagLayerSettings::GetRenderingLayers()
{
    static std::array<std::string, LayerCount> layers;
    const auto& settings = EditorSettings::GetRenderingSettingsObject();
    layers = {
        settings.renderingLayer0, settings.renderingLayer1, settings.renderingLayer2, settings.renderingLayer3,
        settings.renderingLayer4, settings.renderingLayer5, settings.renderingLayer6, settings.renderingLayer7,
        settings.renderingLayer8, settings.renderingLayer9, settings.renderingLayer10, settings.renderingLayer11,
        settings.renderingLayer12, settings.renderingLayer13, settings.renderingLayer14, settings.renderingLayer15,
        settings.renderingLayer16, settings.renderingLayer17, settings.renderingLayer18, settings.renderingLayer19,
        settings.renderingLayer20, settings.renderingLayer21, settings.renderingLayer22, settings.renderingLayer23,
        settings.renderingLayer24, settings.renderingLayer25, settings.renderingLayer26, settings.renderingLayer27,
        settings.renderingLayer28, settings.renderingLayer29, settings.renderingLayer30, settings.renderingLayer31
    };
    return layers;
}

bool TagLayerSettings::SetTags(std::vector<std::string> tags)
{
    if (tags.empty())
    {
        tags = DefaultTags();
    }
    std::set<std::string> seen;
    for (size_t index = 0; index < tags.size(); ++index)
    {
        if (tags[index].empty())
            tags[index] = "Tag " + std::to_string(index);
        if (!seen.insert(tags[index]).second)
            return false;
    }
    tags.front() = DefaultTags().front();
    if (TagsStorage() != tags)
    {
        TagsStorage() = std::move(tags);
        ++g_tagLayerRevision;
    }
    return true;
}

bool TagLayerSettings::SetLayers(std::array<std::string, LayerCount> layers)
{
    auto validated = ValidatedLayers(std::move(layers));
    if (LayersStorage() != validated)
    {
        LayersStorage() = std::move(validated);
        ++g_tagLayerRevision;
    }
    return true;
}

void TagLayerSettings::ResetToDefaults()
{
    SetTags(DefaultTags());
    SetLayers(DefaultLayers());
}

std::filesystem::path TagLayerSettings::ResolvePath(const std::filesystem::path& projectPath)
{
    if (projectPath.empty())
        return std::filesystem::path("ProjectSettings") / "tag-layer-settings.json";
    return projectPath / "ProjectSettings" / "tag-layer-settings.json";
}

bool TagLayerSettings::LoadFromProject(const std::filesystem::path& projectPath)
{
    const auto path = ResolvePath(projectPath);
    std::error_code ec;
    if (!std::filesystem::exists(path, ec))
        return true;
    return LoadFromFile(path);
}

bool TagLayerSettings::SaveToProject(const std::filesystem::path& projectPath)
{
    return SaveToFile(ResolvePath(projectPath));
}

bool TagLayerSettings::LoadFromFile(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file.is_open())
        return false;
    const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::string error;
    const auto root = Json::parse(content, error);
    if (!error.empty() || !root.is_object())
        return false;
    const Json tagsJson = root["tags"];
    if (tagsJson.is_array())
    {
        std::vector<std::string> tags;
        for (size_t index = 0; index < tagsJson.size(); ++index)
            tags.push_back(tagsJson[static_cast<int>(index)].string_value());
        if (!tags.empty())
            (void)SetTags(std::move(tags));
    }
    const Json layersJson = root["layers"];
    if (layersJson.is_array())
    {
        auto layers = DefaultLayers();
        const size_t count = (std::min)(layersJson.size(), LayerCount);
        for (size_t index = 0; index < count; ++index)
            layers[index] = layersJson[static_cast<int>(index)].string_value();
        (void)SetLayers(std::move(layers));
    }
    return true;
}

bool TagLayerSettings::SaveToFile(const std::filesystem::path& path)
{
    if (path.has_parent_path())
    {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec)
            return false;
    }
    Json::array tags;
    for (const auto& tag : GetTags())
        tags.push_back(tag);
    Json::array layers;
    for (const auto& layer : GetLayers())
        layers.push_back(layer);
    const Json root = Json::object{{"version", 1}, {"tags", tags}, {"layers", layers}};
    const auto tempPath = path.string() + ".tmp";
    {
        std::ofstream file(tempPath, std::ios::trunc);
        if (!file.is_open())
            return false;
        file << root.dump();
    }
    std::error_code ec;
    std::filesystem::rename(tempPath, path, ec);
    if (ec)
    {
        std::filesystem::remove(path, ec);
        ec.clear();
        std::filesystem::rename(tempPath, path, ec);
    }
    return !ec;
}

std::map<int, std::string> TagLayerSettings::BuildTagChoices()
{
    std::map<int, std::string> choices;
    const auto& tags = GetTags();
    for (size_t index = 0; index < tags.size(); ++index)
        choices.emplace(static_cast<int>(index), tags[index]);
    return choices;
}

std::map<int, std::string> TagLayerSettings::BuildLayerChoices()
{
    std::map<int, std::string> choices;
    const auto& layers = GetLayers();
    for (size_t index = 0; index < layers.size(); ++index)
    {
        const auto name = layers[index].empty()
            ? "Layer " + std::to_string(index)
            : layers[index];
        choices.emplace(static_cast<int>(index), std::to_string(index) + ": " + name);
    }
    return choices;
}

int TagLayerSettings::FindTagIndex(const std::string& p_tag)
{
    const auto& tags = GetTags();
    const auto found = std::find(tags.begin(), tags.end(), p_tag);
    return found != tags.end() ? static_cast<int>(std::distance(tags.begin(), found)) : 0;
}

std::string TagLayerSettings::GetTagAt(int p_index)
{
    const auto& tags = GetTags();
    if (p_index < 0 || static_cast<size_t>(p_index) >= tags.size())
        return tags.front();
    return tags[static_cast<size_t>(p_index)];
}

std::string TagLayerSettings::GetLayerName(int p_layer)
{
    const auto& layers = GetLayers();
    if (p_layer < 0 || static_cast<size_t>(p_layer) >= layers.size())
        return {};
    return layers[static_cast<size_t>(p_layer)];
}
} // namespace NLS::Editor
