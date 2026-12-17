#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace NLS::Editor
{
// Tag and layer names are project data: editable in the
// Project Settings window and persisted under ProjectSettings/. Index 0 tag
// ("Untagged") and builtin layers 0-7 names are fixed; user layers 8-31 and
// tags from index 1 onward are editable.
class TagLayerSettings
{
public:
    static constexpr size_t LayerCount = 32;
    static constexpr size_t FirstUserLayer = 8;

    /** @brief Identifies changes to the validated tag and layer names.
     * @return Revision of the current tables.
     */
    [[nodiscard]] static uint64_t GetRevision();
    static const std::vector<std::string>& GetTags();
    static const std::array<std::string, LayerCount>& GetLayers();
    static const std::array<std::string, LayerCount>& GetRenderingLayers();

    // Replace the editable tables (validated/normalized). Returns false when
    // the input is structurally invalid (empty tag list, duplicate tags).
    static bool SetTags(std::vector<std::string> tags);
    static bool SetLayers(std::array<std::string, LayerCount> layers);
    static void ResetToDefaults();

    static std::filesystem::path ResolvePath(const std::filesystem::path& projectPath);
    static bool LoadFromProject(const std::filesystem::path& projectPath);
    static bool SaveToProject(const std::filesystem::path& projectPath);
    static bool LoadFromFile(const std::filesystem::path& path);
    static bool SaveToFile(const std::filesystem::path& path);

    static std::map<int, std::string> BuildTagChoices();
    static std::map<int, std::string> BuildLayerChoices();
    static int FindTagIndex(const std::string& p_tag);
    static std::string GetTagAt(int p_index);
    static std::string GetLayerName(int p_layer);
};
} // namespace NLS::Editor
