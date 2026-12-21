#include "Assets/AssetBrowserPresentation.h"
#include <UI/Layout/UIScrollRange.h>
#include "Scripting/EditorScriptHost.h"
#include "Core/Filesystem/FileSystemQuery.h"

#include "Assets/AssetIconResolver.h"
#include "Assets/AssetMeta.h"
#include "Assets/EditorAssetPath.h"
#include "Assets/SerializedFile.h"
#include "Assets/ScriptAssetUtility.h"
#include "Profiling/Profiler.h"
#include "Rendering/Assets/HlodProxySchema.h"
#include "Serialize/ObjectRefResourceTypes.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace NLS::Editor
{
namespace
{
std::string MakeObjectReferencePickerEntryKey(const ObjectReferencePickerEntry& entry)
{
    return GetEditorAssetDragPayloadPath(entry.payload) + "|" +
        GetEditorAssetDragPayloadSubAssetKey(entry.payload);
}

std::vector<EditorAssetRoot> g_objectReferencePickerAssetRoots;
std::vector<ObjectReferencePickerEntry> g_objectReferencePickerEntries;
ObjectReferencePickerEntriesProvider g_objectReferencePickerEntriesProvider;
bool g_objectReferencePickerEntriesDirty = false;
uint64_t g_objectReferencePickerEntriesRevision = 0;
constexpr uint64_t kMaxDisplayNameArtifactProbeBytes = 1024ull * 1024ull;

void AppendAssetBrowserKeyUint64(std::string& key, const uint64_t value)
{
    char buffer[20];
    const auto [end, error] = std::to_chars(std::begin(buffer), std::end(buffer), value);
    if (error == std::errc {})
    {
        key.append(buffer, end);
        return;
    }

    key += std::to_string(value);
}

bool IsInspectorReferenceableSubAsset(const NLS::Core::ArtifactType type)
{
    using NLS::Core::ArtifactType;
#define NLS_REFERENCE_ARTIFACT(target, label, artifact, prefix) artifact,
    static constexpr ArtifactType referenceTypes[] = {
        NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_REFERENCE_ARTIFACT)
            ArtifactType::Font,
        ArtifactType::VisualTreeAsset};
#undef NLS_REFERENCE_ARTIFACT
    return std::find(std::begin(referenceTypes), std::end(referenceTypes), type) != std::end(referenceTypes);
}

bool IsInspectorSceneAsset(const NLS::Core::ArtifactType p_type)
{
    return p_type == NLS::Core::ArtifactType::Scene ||
        p_type == NLS::Core::ArtifactType::ECSScene;
}

bool IsGridVisibleGeneratedSubAsset(const NLS::Core::ArtifactType p_type)
{
    return AssetBrowserGeneratedArtifactItemType(p_type).has_value();
}

bool AssetTypeCanHaveGeneratedSubAssets(const AssetBrowserItemType type)
{
    return type == AssetBrowserItemType::Model ||
           type == AssetBrowserItemType::Texture ||
           type == AssetBrowserItemType::Prefab;
}

NLS::Core::ArtifactType DefaultDragArtifactTypeForSourceAssetType(
    const AssetBrowserItemType type)
{
    using NLS::Core::ArtifactType;
    switch (type)
    {
    case AssetBrowserItemType::Model:
    case AssetBrowserItemType::Prefab:
        return ArtifactType::Prefab;
    case AssetBrowserItemType::Material:
        return ArtifactType::Material;
    case AssetBrowserItemType::Texture:
        return ArtifactType::Texture;
    case AssetBrowserItemType::Shader:
        return ArtifactType::Shader;
    case AssetBrowserItemType::Script:
        return ArtifactType::Unknown;
    case AssetBrowserItemType::All:
    case AssetBrowserItemType::Folder:
    case AssetBrowserItemType::Mesh:
    case AssetBrowserItemType::Scene:
    case AssetBrowserItemType::Other:
    case AssetBrowserItemType::Count:
        return ArtifactType::Unknown;
    }
    return ArtifactType::Unknown;
}

std::string DefaultDragSubAssetKeyForSourceAsset(
    const AssetBrowserItemType type,
    const std::string& resourcePath)
{
    const auto stem = std::filesystem::path(resourcePath).stem().generic_string();
    if (stem.empty())
        return {};

    switch (type)
    {
    case AssetBrowserItemType::Model:
    case AssetBrowserItemType::Prefab:
        return "prefab:" + stem;
    case AssetBrowserItemType::Material:
        return "material:" + stem;
    case AssetBrowserItemType::Texture:
        return "texture:" + stem;
    case AssetBrowserItemType::Shader:
        return "shader:" + stem;
    case AssetBrowserItemType::Script:
        return "script:" + stem;
    case AssetBrowserItemType::All:
    case AssetBrowserItemType::Folder:
    case AssetBrowserItemType::Mesh:
    case AssetBrowserItemType::Scene:
    case AssetBrowserItemType::Other:
    case AssetBrowserItemType::Count:
        return {};
    }
    return {};
}

std::string MakeSubAssetDisplayName(const std::string& p_subAssetKey)
{
    const auto separator = p_subAssetKey.find(':');
    if (separator == std::string::npos || separator + 1u >= p_subAssetKey.size())
        return p_subAssetKey;

    auto name = p_subAssetKey.substr(separator + 1u);
    const auto slash = name.find_last_of("/\\");
    if (slash != std::string::npos && slash + 1u < name.size())
        name = name.substr(slash + 1u);
    return name;
}

std::string PrettyTypeName(const NLS::Core::ArtifactType type)
{
    using NLS::Core::ArtifactType;
    switch (type)
    {
    case ArtifactType::Prefab: return "Prefab";
    case ArtifactType::Mesh: return "Mesh";
    case ArtifactType::Material: return "Material";
    case ArtifactType::Texture: return "Texture";
    case ArtifactType::Sprite: return "Sprite";
    case ArtifactType::Shader: return "Shader";
    case ArtifactType::Scene: return "Scene";
    default: return "Sub Asset";
    }
}

std::string MakeReadableGeneratedSubAssetFallback(
    const AssetDatabaseRecord& record,
    const std::string& rawName)
{
    if (rawName.empty())
        return PrettyTypeName(record.artifactType);

    const auto numeric = std::all_of(
        rawName.begin(),
        rawName.end(),
        [](const unsigned char ch)
        {
            return std::isdigit(ch) != 0;
        });
    if (!numeric)
        return rawName;

    return PrettyTypeName(record.artifactType) + " " + rawName;
}

std::optional<std::string> ExtractLineValue(
    const std::string& text,
    const std::string& key)
{
    size_t position = 0u;
    while ((position = text.find(key, position)) != std::string::npos)
    {
        if (position != 0u && text[position - 1u] != '\n' && text[position - 1u] != '\r')
        {
            position += key.size();
            continue;
        }

        const auto valueBegin = position + key.size();
        auto valueEnd = text.find('\n', valueBegin);
        if (valueEnd == std::string::npos)
            valueEnd = text.size();
        while (valueEnd > valueBegin &&
            (text[valueEnd - 1u] == '\r' || text[valueEnd - 1u] == '\n'))
        {
            --valueEnd;
        }
        if (valueEnd > valueBegin)
            return text.substr(valueBegin, valueEnd - valueBegin);
        position = valueBegin;
    }
    return std::nullopt;
}

std::optional<std::string> ExtractMaterialName(const std::string& text)
{
    const std::string beginTag = "<name>";
    const std::string endTag = "</name>";
    const auto begin = text.find(beginTag);
    if (begin == std::string::npos)
        return std::nullopt;
    const auto valueBegin = begin + beginTag.size();
    const auto end = text.find(endTag, valueBegin);
    if (end == std::string::npos || end <= valueBegin)
        return std::nullopt;
    return text.substr(valueBegin, end - valueBegin);
}

uint32_t PreviewMetadataSchemaVersionForArtifactType(const NLS::Core::ArtifactType artifactType)
{
    switch (artifactType)
    {
    case NLS::Core::ArtifactType::Mesh:
        return 3u;
    case NLS::Core::ArtifactType::Texture:
        return 4u;
    case NLS::Core::ArtifactType::Material:
    case NLS::Core::ArtifactType::Prefab:
    case NLS::Core::ArtifactType::Shader:
    case NLS::Core::ArtifactType::Scene:
    case NLS::Core::ArtifactType::Audio:
    case NLS::Core::ArtifactType::Skeleton:
    case NLS::Core::ArtifactType::Skin:
    case NLS::Core::ArtifactType::AnimationClip:
    case NLS::Core::ArtifactType::MorphTarget:
    case NLS::Core::ArtifactType::Model:
    case NLS::Core::ArtifactType::Unknown:
    case NLS::Core::ArtifactType::Count:
        return 1u;
    }
    return 1u;
}

std::optional<std::string> ReadArtifactDisplayName(const AssetDatabaseRecord& record)
{
    if (record.artifactPath.empty())
        return std::nullopt;
    if (record.artifactType != NLS::Core::ArtifactType::Mesh &&
        record.artifactType != NLS::Core::ArtifactType::Material &&
        record.artifactType != NLS::Core::ArtifactType::Prefab &&
        record.artifactType != NLS::Core::ArtifactType::Shader &&
        record.artifactType != NLS::Core::ArtifactType::Unknown)
    {
        return std::nullopt;
    }
    if (auto prefix = NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
            record.artifactPath,
            record.artifactType,
            PreviewMetadataSchemaVersionForArtifactType(record.artifactType),
            0u);
        prefix.has_value() && !prefix->metadata.displayName.empty())
    {
        return prefix->metadata.displayName;
    }

    std::error_code error;
    const auto fileSize = std::filesystem::file_size(record.artifactPath, error);
    if (error || fileSize > kMaxDisplayNameArtifactProbeBytes)
        return std::nullopt;

    std::ifstream input(std::filesystem::path(record.artifactPath), std::ios::binary);
    if (!input)
        return std::nullopt;

    std::string bytes {
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>()
    };
    if (bytes.empty())
        return std::nullopt;

    if (auto displayName = ExtractLineValue(bytes, "DISPLAY_NAME=");
        displayName.has_value() && !displayName->empty())
    {
        return displayName;
    }

    if (record.artifactType == NLS::Core::ArtifactType::Material)
        return ExtractMaterialName(bytes);

    return std::nullopt;
}

std::string ExtractTextureSourceKeyFromSubAssetKey(const std::string& subAssetKey)
{
    constexpr std::string_view kPrefix = "texture:";
    if (subAssetKey.rfind(kPrefix, 0u) != 0u)
        return {};
    return subAssetKey.substr(kPrefix.size());
}

std::optional<std::string> ExtractTextureSourcePathFromDependency(
    const NLS::Core::AssetDependencyRecord& dependency,
    const std::string& textureSourceKey)
{
    if (dependency.kind != NLS::Core::AssetDependencyKind::PostprocessorVersion ||
        textureSourceKey.empty())
    {
        return std::nullopt;
    }

    const std::string buildPrefix = "texture-build:texture:" + textureSourceKey;
    if (dependency.value != buildPrefix)
        return std::nullopt;

    const std::string sourceNeedle = "sourcePath=";
    const auto sourceBegin = dependency.hashOrVersion.find(sourceNeedle);
    if (sourceBegin == std::string::npos)
        return std::nullopt;

    const auto valueBegin = sourceBegin + sourceNeedle.size();
    auto valueEnd = dependency.hashOrVersion.find('|', valueBegin);
    if (valueEnd == std::string::npos)
        valueEnd = dependency.hashOrVersion.size();
    if (valueEnd <= valueBegin)
        return std::nullopt;

    auto sourcePath = dependency.hashOrVersion.substr(valueBegin, valueEnd - valueBegin);
    std::replace(sourcePath.begin(), sourcePath.end(), '\\', '/');
    return sourcePath;
}

std::unordered_map<std::string, std::string> BuildGeneratedSubAssetDisplayNameOverrides(
    const std::vector<AssetDatabaseRecord>& records,
    const AssetDatabasePublishedState* database,
    const std::string& sourceAssetPath)
{
    std::unordered_map<std::string, std::string> overrides;
    if (database == nullptr || sourceAssetPath.empty())
        return overrides;

    const auto manifest = AssetDatabase::GetPublishedManifest(*database, sourceAssetPath, {});
    if (!manifest.has_value())
        return overrides;

    for (const auto& record : records)
    {
        if (!record.displayName.empty())
        {
            overrides[record.subAssetKey] = record.displayName;
            continue;
        }
        if (record.artifactType != NLS::Core::ArtifactType::Texture)
            continue;

        const auto textureSourceKey = ExtractTextureSourceKeyFromSubAssetKey(record.subAssetKey);
        if (textureSourceKey.empty())
            continue;

        for (const auto& dependency : manifest->dependencies)
        {
            const auto sourcePath = ExtractTextureSourcePathFromDependency(dependency, textureSourceKey);
            if (!sourcePath.has_value())
                continue;

            const auto filename = std::filesystem::path(*sourcePath).filename().generic_string();
            if (!filename.empty())
                overrides[record.subAssetKey] = filename;
            break;
        }
    }
    return overrides;
}

std::string PathToGenericUtf8String(const std::filesystem::path& path)
{
    const auto text = path.lexically_normal().generic_u8string();
    return { reinterpret_cast<const char*>(text.data()), text.size() };
}

std::string PathFilenameToGenericUtf8String(const std::filesystem::path& path)
{
    const auto text = path.filename().generic_u8string();
    return { reinterpret_cast<const char*>(text.data()), text.size() };
}

std::optional<std::filesystem::path> PathFromProjectRelativeUtf8(const std::string& path)
{
    std::u8string utf8;
    utf8.reserve(path.size());
    for (const auto character : path)
        utf8.push_back(static_cast<char8_t>(static_cast<unsigned char>(character)));

    try
    {
        return std::filesystem::path(utf8);
    }
    catch (const std::filesystem::filesystem_error&)
    {
        return std::nullopt;
    }
    catch (const std::system_error&)
    {
        return std::nullopt;
    }
}

std::filesystem::path ResolveAssetsRoot(const std::filesystem::path& projectRootOrAssetsRoot)
{
    auto root = projectRootOrAssetsRoot.lexically_normal();
    while (!root.empty() && !root.has_filename())
        root = root.parent_path();

    // The error_code was never read - line 461 only CLEARED it - so `.value` is the same boolean the call
    // returned, and the variable goes away with it.
    if (root.filename() == "Assets" && NLS::Core::FilesystemQuery::IsDirectory(root).value)
        return root;

    const auto assets = root / "Assets";
    if (NLS::Core::FilesystemQuery::IsDirectory(assets).value)
        return assets.lexically_normal();

    return root.filename() == "Assets" ? root : assets.lexically_normal();
}

bool IsContainedRelativePath(const std::filesystem::path& relative)
{
    if (relative.is_absolute())
        return false;

    for (const auto& part : relative)
    {
        if (part == "..")
            return false;
    }
    return true;
}

std::string ToProjectRelativePath(
    const std::filesystem::path& assetsRoot,
    const std::filesystem::path& absolutePath)
{
    const auto normalizedAbsolute = absolutePath.lexically_normal();
    const auto normalizedAssetsRoot = assetsRoot.lexically_normal();
    if (normalizedAbsolute == normalizedAssetsRoot)
        return "Assets";

    const auto relative = normalizedAbsolute.lexically_relative(normalizedAssetsRoot);
    if (relative.empty() || !IsContainedRelativePath(relative))
        return {};
    return NormalizeAssetBrowserProjectRelativePath("Assets/" + PathToGenericUtf8String(relative));
}

std::filesystem::path AbsolutePathForProjectRelative(
    const std::filesystem::path& assetsRoot,
    const std::string& projectRelativePath)
{
    const auto normalized = NormalizeAssetBrowserProjectRelativePath(projectRelativePath);
    if (normalized == "Assets")
        return assetsRoot.lexically_normal();

    if (normalized.compare(0u, 7u, "Assets/") != 0)
        return {};

    const auto relative = PathFromProjectRelativeUtf8(normalized.substr(7u));
    if (!relative.has_value() || relative->empty() || !IsContainedRelativePath(*relative))
        return {};
    return (assetsRoot / *relative).lexically_normal();
}

bool IsPhysicalDirectoryEntry(const std::filesystem::directory_entry& entry)
{
    std::error_code error;
    const auto status = entry.symlink_status(error);
    if (error)
        return false;

    return std::filesystem::is_directory(status) && !std::filesystem::is_symlink(status);
}

bool IsPhysicalRegularFileEntry(const std::filesystem::directory_entry& entry)
{
    std::error_code error;
    const auto status = entry.symlink_status(error);
    if (error)
        return false;

    return std::filesystem::is_regular_file(status) && !std::filesystem::is_symlink(status);
}

bool IsPhysicalRegularFilePath(const std::filesystem::path& path)
{
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error)
        return false;

    return std::filesystem::is_regular_file(status) && !std::filesystem::is_symlink(status);
}

bool IsPhysicalDirectoryPath(const std::filesystem::path& path)
{
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error)
        return false;

    return std::filesystem::is_directory(status) && !std::filesystem::is_symlink(status);
}

bool IsPhysicalPathInsideAssetsRoot(
    const std::filesystem::path& candidate,
    const std::filesystem::path& assetsRoot)
{
    const auto canonicalCandidate = TryWeaklyCanonicalEditorPath(candidate);
    const auto canonicalAssetsRoot = TryWeaklyCanonicalEditorPath(assetsRoot);
    return canonicalCandidate.has_value() &&
        canonicalAssetsRoot.has_value() &&
        IsPathInsideEditorAssetRoot(*canonicalCandidate, *canonicalAssetsRoot);
}

bool IsUsableAssetsRoot(const std::filesystem::path& assetsRoot)
{
    if (!IsPhysicalDirectoryPath(assetsRoot))
        return false;

    const auto projectRoot = assetsRoot.parent_path();
    const auto canonicalAssetsRoot = TryWeaklyCanonicalEditorPath(assetsRoot);
    const auto canonicalProjectRoot = TryWeaklyCanonicalEditorPath(projectRoot);
    return canonicalAssetsRoot.has_value() &&
        canonicalProjectRoot.has_value() &&
        IsPathInsideEditorAssetRoot(*canonicalAssetsRoot, *canonicalProjectRoot);
}

struct FolderDirectoryEntry
{
    std::filesystem::directory_entry entry;
    std::string displayName;
};

bool HasPhysicalChildDirectory(const std::filesystem::path& absolutePath)
{
    std::error_code error;
    for (std::filesystem::directory_iterator iterator(absolutePath, error), end; iterator != end; iterator.increment(error))
    {
        if (error)
            break;

        if (IsPhysicalDirectoryEntry(*iterator))
            return true;
        error.clear();
    }
    return false;
}

bool ShouldEnumerateFolderChildren(
    const std::string& projectRelativePath,
    const AssetBrowserFolderTreeBuildOptions& options)
{
    if (projectRelativePath == "Assets")
        return true;

    const auto normalized = NormalizeAssetBrowserProjectRelativePath(projectRelativePath);
    const auto selected = NormalizeAssetBrowserProjectRelativePath(options.selectedFolder);
    if (selected == normalized ||
        (selected.size() > normalized.size() &&
         selected.compare(0u, normalized.size(), normalized) == 0 &&
         selected[normalized.size()] == '/'))
    {
        return true;
    }

    for (const auto& expanded : options.expandedFolders)
    {
        const auto normalizedExpanded = NormalizeAssetBrowserProjectRelativePath(expanded);
        if (normalizedExpanded == normalized ||
            (normalizedExpanded.size() > normalized.size() &&
             normalizedExpanded.compare(0u, normalized.size(), normalized) == 0 &&
             normalizedExpanded[normalized.size()] == '/'))
        {
            return true;
        }
    }
    return false;
}

AssetBrowserFolderNode BuildFolderNode(
    const std::filesystem::path& assetsRoot,
    const std::filesystem::path& absolutePath,
    const AssetBrowserFolderTreeBuildOptions& options)
{
    AssetBrowserFolderNode node;
    node.displayName = PathFilenameToGenericUtf8String(absolutePath);
    if (node.displayName.empty())
        node.displayName = "Assets";
    node.projectRelativePath = ToProjectRelativePath(assetsRoot, absolutePath);
    node.absolutePath = absolutePath.lexically_normal();

    if (!ShouldEnumerateFolderChildren(node.projectRelativePath, options))
    {
        node.hasChildren = HasPhysicalChildDirectory(absolutePath);
        return node;
    }
    node.childrenEnumerated = true;

    std::vector<FolderDirectoryEntry> directories;
    std::error_code error;
    for (std::filesystem::directory_iterator iterator(absolutePath, error), end; iterator != end; iterator.increment(error))
    {
        if (error)
            break;

        if (IsPhysicalDirectoryEntry(*iterator))
        {
            directories.push_back({
                *iterator,
                PathFilenameToGenericUtf8String(iterator->path())
            });
        }
        error.clear();
    }

    std::sort(
        directories.begin(),
        directories.end(),
        [](const FolderDirectoryEntry& left, const FolderDirectoryEntry& right)
        {
            return left.displayName < right.displayName;
        });

    node.hasChildren = !directories.empty();
    node.children.reserve(directories.size());
    for (const auto& directory : directories)
        node.children.push_back(BuildFolderNode(assetsRoot, directory.entry.path(), options));

    return node;
}

bool IsHiddenAssetBrowserFile(const std::filesystem::path& path)
{
    const auto filename = path.filename().generic_string();
    if (filename.empty())
        return true;
    if (filename[0] == '.')
        return true;
    if (path.extension() == ".meta")
        return true;
    return false;
}

std::string Trim(const std::string& value)
{
    const auto begin = std::find_if(
        value.begin(),
        value.end(),
        [](const unsigned char ch)
        {
            return !std::isspace(ch);
        });
    const auto end = std::find_if(
        value.rbegin(),
        value.rend(),
        [](const unsigned char ch)
        {
            return !std::isspace(ch);
        }).base();

    if (begin >= end)
        return {};
    return std::string(begin, end);
}

std::string Lower(std::string value)
{
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const unsigned char ch)
        {
            return static_cast<char>(std::tolower(ch));
        });
    return value;
}

bool MatchesAssetBrowserBuildOptions(
    const AssetBrowserItem& item,
    const AssetBrowserBuildOptions& options)
{
    if (options.typeFilter != AssetBrowserItemType::All &&
        item.type != options.typeFilter)
    {
        return false;
    }

    if (!AssetBrowserItemMatchesImportLogFilter(item, options.importLogFilter))
        return false;

    if (!options.packNames.empty())
    {
        bool hasPack = false;
        for (const auto& wanted : options.packNames)
            if (Lower(wanted) == Lower(item.packName))
            {
                hasPack = true;
                break;
            }
        if (!hasPack)
            return false;
    }

    if (!options.pathGlob.empty() &&
        !AssetBrowserPathMatchesGlob(item.projectRelativePath, options.pathGlob))
        return false;

    if (options.hasReferenceFilter)
    {
        const auto sourcePath = item.sourceAssetPath.empty()
            ? item.projectRelativePath
            : item.sourceAssetPath;
        const auto normalized = NormalizeEditorProjectAssetPath(
            NormalizeAssetBrowserProjectRelativePath(sourcePath));
        if (!normalized.empty() &&
            options.referencingSources.find(normalized) == options.referencingSources.end())
            return false;
    }

    if (!options.labels.empty())
    {
        bool hasMatchingLabel = false;
        for (const auto& wanted : options.labels)
        {
            const auto wantedLower = Lower(wanted);
            for (const auto& label : item.labels)
                if (Lower(label) == wantedLower)
                {
                    hasMatchingLabel = true;
                    break;
                }
            if (hasMatchingLabel)
                break;
        }
        if (!hasMatchingLabel)
            return false;
    }

    const auto query = Lower(Trim(options.searchQuery));
    if (query.empty())
        return true;

    return Lower(item.displayName).find(query) != std::string::npos;
}

AssetBrowserItemType TypeFromExtension(const std::filesystem::path& path)
{
    return AssetBrowserItemTypeFromPathParserFileType(
        NLS::Utils::PathParser::GetFileType(path.generic_string()));
}

AssetBrowserItemType TypeFromArtifactType(const NLS::Core::ArtifactType artifactType)
{
    using NLS::Core::ArtifactType;
    switch (artifactType)
    {
    case ArtifactType::Model:
        return AssetBrowserItemType::Model;
    case ArtifactType::Prefab:
        return AssetBrowserItemType::Prefab;
    case ArtifactType::Mesh:
        return AssetBrowserItemType::Mesh;
    case ArtifactType::Material:
        return AssetBrowserItemType::Material;
    case ArtifactType::Texture:
    case ArtifactType::Sprite:
        return AssetBrowserItemType::Texture;
    case ArtifactType::Shader:
        return AssetBrowserItemType::Shader;
    case ArtifactType::Scene:
        return AssetBrowserItemType::Scene;
    case ArtifactType::Audio:
        return AssetBrowserItemType::Audio;
    case ArtifactType::Skeleton:
    case ArtifactType::Skin:
    case ArtifactType::AnimationClip:
    case ArtifactType::MorphTarget:
    case ArtifactType::Unknown:
    case ArtifactType::Count:
        return AssetBrowserItemType::Other;
    }
    return AssetBrowserItemType::Other;
}

AssetBrowserItem MakeFolderItem(
    const std::filesystem::path& assetsRoot,
    const std::filesystem::path& absolutePath)
{
    AssetBrowserItem item;
    item.displayName = absolutePath.filename().generic_string();
    item.projectRelativePath = ToProjectRelativePath(assetsRoot, absolutePath);
    item.absolutePath = absolutePath.lexically_normal();
    item.kind = AssetBrowserItemKind::Folder;
    item.type = AssetBrowserItemType::Folder;
    item.dragResourcePath = item.projectRelativePath;
    item.selectionResourcePath = item.projectRelativePath;
    return item;
}

AssetBrowserItem MakeSourceAssetItem(
    const std::filesystem::path& assetsRoot,
    const std::filesystem::path& absolutePath,
    const AssetDatabasePublishedState* database,
    const bool loadMetadataWithoutDatabase)
{
    AssetBrowserItem item;
    item.displayName = absolutePath.filename().generic_string();
    item.projectRelativePath = ToProjectRelativePath(assetsRoot, absolutePath);
    item.sourceAssetPath = item.projectRelativePath;
    item.absolutePath = absolutePath.lexically_normal();
    item.kind = AssetBrowserItemKind::SourceAsset;
    item.type = TypeFromExtension(absolutePath);
    item.dragResourcePath = item.sourceAssetPath;
    item.selectionResourcePath = item.sourceAssetPath;
    item.previewableInAssetView =
        item.type == AssetBrowserItemType::Model ||
        item.type == AssetBrowserItemType::Material ||
        item.type == AssetBrowserItemType::Texture;
    item.hasGeneratedSubAssets = AssetTypeCanHaveGeneratedSubAssets(item.type);

    if (database != nullptr)
    {
        if (const auto record = NLS::Editor::AssetDatabase::LoadMainAssetAtPath(*database, item.sourceAssetPath);
            record.has_value())
        {
            item.assetId = record->assetId;
            item.subAssetKey = record->subAssetKey;
            item.artifactPath = record->artifactPath;
            item.artifactType = record->artifactType;
        }
    }
    if (const auto meta = NLS::Core::AssetMeta::Load(
            NLS::Core::GetAssetMetaPath(item.absolutePath));
        meta.has_value())
    {
        if (!item.assetId.IsValid() && loadMetadataWithoutDatabase && meta->id.IsValid())
            item.assetId = meta->id;
        item.labels = ReadAssetBrowserLabels(meta->settings);
        if (const auto packIt = meta->settings.find("ASSET_PACK_NAME");
            packIt != meta->settings.end())
            item.packName = packIt->second;
    }
    return item;
}

AssetBrowserItem MakeGeneratedSubAssetItem(
    const AssetDatabaseRecord& record,
    const std::unordered_map<std::string, std::string>& displayNameOverrides,
    const bool fastPath)
{
    AssetBrowserItem item;
    if (const auto overrideName = displayNameOverrides.find(record.subAssetKey);
        overrideName != displayNameOverrides.end() && !overrideName->second.empty())
    {
        item.displayName = overrideName->second;
    }
    else
    {
        std::optional<std::string> artifactName;
        if (!fastPath)
            artifactName = ReadArtifactDisplayName(record);
        item.displayName = artifactName.has_value() && !artifactName->empty()
            ? *artifactName
            : MakeReadableGeneratedSubAssetFallback(
                record,
                MakeSubAssetDisplayName(record.subAssetKey));
    }
    item.projectRelativePath = record.assetPath + "::" + record.subAssetKey;
    item.sourceAssetPath = record.assetPath;
    item.kind = AssetBrowserItemKind::GeneratedSubAsset;
    item.type = TypeFromArtifactType(record.artifactType);
    item.assetId = record.assetId;
    item.subAssetKey = record.subAssetKey;
    item.artifactPath = record.artifactPath;
    item.dragResourcePath = record.assetPath;
    item.selectionResourcePath = record.assetPath + "#" + record.subAssetKey;
    item.artifactType = record.artifactType;
    item.generatedReadOnly = true;
    item.previewableInAssetView = false;
    return item;
}

std::vector<AssetBrowserItem> BuildGeneratedSubAssetItems(
    const AssetBrowserItem& sourceItem,
    const AssetDatabasePublishedState* database,
    const bool verifyManifestFreshness,
    const bool fastPath)
{
    std::vector<AssetBrowserItem> generatedItems;
    if (database == nullptr ||
        sourceItem.kind != AssetBrowserItemKind::SourceAsset ||
        sourceItem.sourceAssetPath.empty() ||
        !AssetBrowserSourceAssetCanHaveGeneratedSubAssets(sourceItem.sourceAssetPath))
    {
        return generatedItems;
    }

    const bool manifestCurrent = verifyManifestFreshness ? NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(*database, sourceItem.sourceAssetPath) : NLS::Editor::AssetDatabase::IsArtifactManifestKnownCurrentForAssetPath(*database, sourceItem.sourceAssetPath);
    if (!manifestCurrent)
    {
        return generatedItems;
    }

    const auto records = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath(*database, sourceItem.sourceAssetPath);
    const auto displayNameOverrides = fastPath
        ? std::unordered_map<std::string, std::string> {}
        : BuildGeneratedSubAssetDisplayNameOverrides(
            records,
            database,
            sourceItem.sourceAssetPath);
    generatedItems.reserve(records.size());
    for (const auto& record : records)
    {
        if (record.subAssetKey.empty() ||
            !IsGridVisibleGeneratedSubAsset(record.artifactType))
        {
            continue;
        }

        generatedItems.push_back(MakeGeneratedSubAssetItem(record, displayNameOverrides, fastPath));
    }

    std::stable_sort(
        generatedItems.begin(),
        generatedItems.end(),
        [](const AssetBrowserItem& left, const AssetBrowserItem& right)
        {
            if (left.artifactType != right.artifactType)
                return left.artifactType < right.artifactType;
            return left.subAssetKey < right.subAssetKey;
        });
    return generatedItems;
}

struct CurrentFolderEntry
{
    std::filesystem::directory_entry entry;
    bool isDirectory = false;
    bool isRegularFile = false;
    std::string displayName;
};

struct AssetBrowserItemTypeDescriptor
{
    AssetBrowserItemType type = AssetBrowserItemType::Other;
    const char* label = "";
    AssetBrowserItemTypeColor color;
};

struct AssetBrowserRefreshReasonDescriptor
{
    AssetBrowserRefreshReason reason = AssetBrowserRefreshReason::InitialBuild;
    AssetBrowserRefreshPlan plan {};
};

constexpr std::array<AssetBrowserItemTypeDescriptor, kAssetBrowserItemTypeCount> kAssetBrowserItemTypeDescriptors {{
    { AssetBrowserItemType::All, "All", { 135u, 142u, 150u, 255u } },
    { AssetBrowserItemType::Folder, "Folder", { 224u, 170u, 72u, 255u } },
    { AssetBrowserItemType::Model, "Model", { 90u, 162u, 214u, 255u } },
    { AssetBrowserItemType::Prefab, "Prefab", { 114u, 175u, 112u, 255u } },
    { AssetBrowserItemType::Mesh, "Mesh", { 90u, 162u, 214u, 255u } },
    { AssetBrowserItemType::Material, "Material", { 196u, 132u, 92u, 255u } },
    { AssetBrowserItemType::Texture, "Texture", { 184u, 112u, 184u, 255u } },
    { AssetBrowserItemType::Shader, "Shader", { 125u, 158u, 190u, 255u } },
    { AssetBrowserItemType::Scene, "Scene", { 100u, 170u, 160u, 255u } },
    { AssetBrowserItemType::Script, "Script", { 170u, 170u, 170u, 255u } },
    { AssetBrowserItemType::Other, "Other", { 135u, 142u, 150u, 255u } },
    { AssetBrowserItemType::Audio, "Audio", { 214u, 140u, 90u, 255u } }
}};

constexpr bool AssetBrowserItemTypeDescriptorsAreExhaustive()
{
    if (kAssetBrowserItemTypeDescriptors.size() != kAssetBrowserItemTypeCount)
        return false;

    std::array<bool, kAssetBrowserItemTypeCount> seen {};
    for (const auto& descriptor : kAssetBrowserItemTypeDescriptors)
    {
        const auto index = static_cast<size_t>(descriptor.type);
        if (index >= kAssetBrowserItemTypeCount || seen[index])
            return false;
        seen[index] = true;
    }

    for (const bool covered : seen)
    {
        if (!covered)
            return false;
    }
    return true;
}

static_assert(AssetBrowserItemTypeDescriptorsAreExhaustive());

constexpr std::array<AssetBrowserRefreshReasonDescriptor, kAssetBrowserRefreshReasonCount> kAssetBrowserRefreshReasonDescriptors = {{
    {AssetBrowserRefreshReason::InitialBuild, {false, true, true, true}},
    {AssetBrowserRefreshReason::AssetDatabaseMutation, {true, true, true, true}},
    {AssetBrowserRefreshReason::AssetDatabaseReady, {false, false, true, false}},
    {AssetBrowserRefreshReason::FolderSelection, {false, true, true, true}},
    {AssetBrowserRefreshReason::FilterChange, {false, false, false, false}},
}};

constexpr bool AssetBrowserRefreshReasonDescriptorsAreExhaustive()
{
    if (kAssetBrowserRefreshReasonDescriptors.size() != kAssetBrowserRefreshReasonCount)
        return false;

    std::array<bool, kAssetBrowserRefreshReasonCount> seen {};
    for (const auto& descriptor : kAssetBrowserRefreshReasonDescriptors)
    {
        const auto index = static_cast<size_t>(descriptor.reason);
        if (index >= kAssetBrowserRefreshReasonCount || seen[index])
            return false;
        seen[index] = true;
    }

    for (const bool covered : seen)
    {
        if (!covered)
            return false;
    }
    return true;
}

static_assert(AssetBrowserRefreshReasonDescriptorsAreExhaustive());
}

std::optional<AssetBrowserActionIdentity> BuildAssetBrowserActionIdentity(
    const AssetBrowserItem& item)
{
    const auto& sourcePath = item.sourceAssetPath.empty()
        ? item.projectRelativePath
        : item.sourceAssetPath;
    const auto canonicalSourcePath = sourcePath.empty()
        ? std::string {}
        : NormalizeEditorProjectAssetPath(NormalizeAssetBrowserProjectRelativePath(sourcePath));
    if (canonicalSourcePath.empty())
        return std::nullopt;

    AssetBrowserActionIdentity identity;
    identity.kind = item.kind;
    identity.canonicalSourcePath = canonicalSourcePath;
    switch (item.kind)
    {
    case AssetBrowserItemKind::Folder:
        return identity;
    case AssetBrowserItemKind::SourceAsset:
        if (!item.assetId.IsValid())
            return std::nullopt;
        identity.assetId = item.assetId;
        return identity;
    case AssetBrowserItemKind::GeneratedSubAsset:
        if (!item.assetId.IsValid() || item.subAssetKey.empty())
            return std::nullopt;
        identity.assetId = item.assetId;
        identity.subAssetKey = item.subAssetKey;
        return identity;
    }
    return std::nullopt;
}

bool AssetBrowserItemMatchesActionIdentity(
    const AssetBrowserItem& item,
    const AssetBrowserActionIdentity& identity)
{
    if (item.kind != identity.kind)
        return false;
    const auto& sourcePath = item.sourceAssetPath.empty()
        ? item.projectRelativePath
        : item.sourceAssetPath;
    if (sourcePath != identity.canonicalSourcePath &&
        NormalizeEditorProjectAssetPath(NormalizeAssetBrowserProjectRelativePath(sourcePath)) !=
            identity.canonicalSourcePath)
    {
        return false;
    }

    switch (item.kind)
    {
    case AssetBrowserItemKind::Folder:
        return !identity.assetId.IsValid() && identity.subAssetKey.empty();
    case AssetBrowserItemKind::SourceAsset:
        return item.assetId.IsValid() &&
            item.assetId == identity.assetId &&
            identity.subAssetKey.empty();
    case AssetBrowserItemKind::GeneratedSubAsset:
        return item.assetId.IsValid() &&
            item.assetId == identity.assetId &&
            !item.subAssetKey.empty() &&
            item.subAssetKey == identity.subAssetKey;
    }
    return false;
}

std::string NormalizeAssetBrowserProjectRelativePath(std::string path)
{
    std::replace(path.begin(), path.end(), '\\', '/');

    std::vector<std::string_view> parts;
    const bool rooted = !path.empty() && path.front() == '/';
    bool sawRegularPart = false;
    bool sawParentPart = false;
    size_t offset = 0u;
    while (offset <= path.size())
    {
        const auto separator = path.find('/', offset);
        const auto end = separator == std::string::npos ? path.size() : separator;
        const auto length = end - offset;
        if (length > 0u)
        {
            const auto part = std::string_view(path).substr(offset, length);
            if (part == "..")
            {
                sawParentPart = true;
                if (!parts.empty() && parts.back() != "..")
                    parts.pop_back();
                else
                    parts.push_back(part);
            }
            else if (part != ".")
            {
                sawRegularPart = true;
                parts.push_back(part);
            }
        }

        if (separator == std::string::npos)
            break;
        offset = separator + 1u;
    }

    if (parts.empty() && rooted)
        return "/";
    if (parts.empty() && sawRegularPart && sawParentPart)
        return "..";
    if (parts.empty())
        return "Assets";

    std::string normalized = rooted ? "/" : "";
    for (const auto part : parts)
    {
        if (!normalized.empty() && normalized.back() != '/')
            normalized += '/';
        normalized.append(part.data(), part.size());
    }

    return normalized.empty() ? "Assets" : normalized;
}

bool ShouldStopDrawingAssetBrowserFolderNodeAfterSelection(
    const std::string& selectedFolder,
    const std::string& clickedFolder)
{
    return NormalizeAssetBrowserProjectRelativePath(selectedFolder) !=
        NormalizeAssetBrowserProjectRelativePath(clickedFolder);
}

bool ShouldStopDrawingAssetBrowserGridAfterOpeningItem(
    const std::string& selectedFolder,
    const AssetBrowserItem& openedItem)
{
    if (openedItem.kind != AssetBrowserItemKind::Folder)
        return false;

    return NormalizeAssetBrowserProjectRelativePath(selectedFolder) !=
        NormalizeAssetBrowserProjectRelativePath(openedItem.projectRelativePath);
}

const char* AssetBrowserItemTypeDisplayLabel(const AssetBrowserItemType type)
{
    const auto index = static_cast<size_t>(type);
    if (index >= kAssetBrowserItemTypeCount)
        return "";
    for (const auto& descriptor : kAssetBrowserItemTypeDescriptors)
    {
        if (descriptor.type == type)
            return descriptor.label;
    }
    return "";
}

AssetBrowserItemTypeColor AssetBrowserItemTypeDisplayColor(const AssetBrowserItemType type)
{
    const auto index = static_cast<size_t>(type);
    if (index >= kAssetBrowserItemTypeCount)
        return kAssetBrowserItemTypeDescriptors.back().color;
    for (const auto& descriptor : kAssetBrowserItemTypeDescriptors)
    {
        if (descriptor.type == type)
            return descriptor.color;
    }
    return kAssetBrowserItemTypeDescriptors.back().color;
}

const char* AssetBrowserFallbackIconId(const AssetBrowserItemType type)
{
    return AssetIconResolver::IconIdCString(
        AssetIconResolver::Default().ResolveBrowserType(type));
}

const char* AssetBrowserScriptIconId(const std::string_view sourceAssetPath)
{
    return AssetIconResolver::IconIdCString(
        AssetIconResolver::Default().ResolvePath(sourceAssetPath));
}

std::string_view ResolveAssetBrowserDisplayFallbackIconId(
    const AssetBrowserItemType type,
    const std::string_view thumbnailFallbackIcon,
    const std::string_view sourceAssetPath)
{
    constexpr std::string_view defaultAssetIcon = "editor.icon.asset.default";
    if (thumbnailFallbackIcon.empty() ||
        thumbnailFallbackIcon == defaultAssetIcon ||
        (type == AssetBrowserItemType::Script &&
            thumbnailFallbackIcon == AssetBrowserFallbackIconId(AssetBrowserItemType::Script)))
    {
        if (type == AssetBrowserItemType::Script && !sourceAssetPath.empty())
            return AssetBrowserScriptIconId(sourceAssetPath);

        // "Other" covers UI documents, styles, localization and VFX assets.
        // Use the path-specific mapping when one exists instead of default.
        if (type == AssetBrowserItemType::Other && !sourceAssetPath.empty())
        {
            const auto byPath = AssetIconResolver::Default().ResolvePath(sourceAssetPath);
            if (byPath.value != defaultAssetIcon)
                return byPath.value;
        }

        return AssetBrowserFallbackIconId(type);
    }
    return thumbnailFallbackIcon;
}

float ResolveAssetBrowserThumbnailDisplaySize(const float thumbnailSize)
{
    if (thumbnailSize < 20.0f)
        return 16.0f;
    if (thumbnailSize < 32.0f)
        return 32.0f;
    return (std::clamp)(thumbnailSize, 32.0f, 96.0f);
}

bool AssetBrowserRevealTarget::Matches(const AssetBrowserItem& item) const
{
    const auto& source = item.sourceAssetPath.empty() ? item.projectRelativePath : item.sourceAssetPath;
    if (source != sourcePath)
        return false;
    // Imported source rows can carry the default artifact key even when the request names only the file.
    if (subAssetKey.empty())
        return item.kind != AssetBrowserItemKind::GeneratedSubAsset;
    return item.kind == AssetBrowserItemKind::GeneratedSubAsset && item.subAssetKey == subAssetKey;
}

std::optional<AssetBrowserRevealTarget> ResolveAssetBrowserRevealTarget(std::string_view resourcePath)
{
    const auto separator = resourcePath.find('#');
    const auto rawPath = resourcePath.substr(0, separator);
    if (rawPath.empty() || rawPath.find(':') != std::string_view::npos || rawPath.front() == '/' || rawPath.front() == '\\')
        return std::nullopt;
    std::string path(rawPath);
    std::replace(path.begin(), path.end(), '\\', '/');
    if (path == "Assets" || path == "Packages" || path.starts_with("Packages/"))
        return std::nullopt;
    if (!path.starts_with("Assets/"))
        path.insert(0, "Assets/");
    path = NormalizeAssetBrowserProjectRelativePath(std::move(path));
    if (!path.starts_with("Assets/"))
        return std::nullopt;
    AssetBrowserRevealTarget target;
    target.sourcePath = std::move(path);
    if (separator != std::string_view::npos)
        target.subAssetKey = resourcePath.substr(separator + 1);
    return target;
}

AssetBrowserSearchScope RestoreAssetBrowserSearchScope(int value)
{
    return static_cast<AssetBrowserSearchScope>((std::clamp)(value, 0, static_cast<int>(AssetBrowserSearchScope::All)));
}

float StepAssetBrowserThumbnailSize(float size, bool zoomIn)
{
    const float current = ResolveAssetBrowserThumbnailDisplaySize(size);
    if (current <= 16.0f)
        return zoomIn ? 32.0f : 16.0f;
    const float next = current + (zoomIn ? 7.0f : -7.0f);
    return next < 32.0f ? 16.0f : (std::min)(next, 96.0f);
}

AssetBrowserContentViewMode ResolveAssetBrowserContentViewMode(float thumbnailSize, bool twoColumns, bool searching)
{
    return (!twoColumns && !searching) || ResolveAssetBrowserThumbnailDisplaySize(thumbnailSize) <= 16.0f ? AssetBrowserContentViewMode::List : AssetBrowserContentViewMode::Grid;
}

float AssetBrowserGridLabelHeight(const float bodyFontSize)
{
    // The reference band is one line of an 11-point face; a single line is laid
    // out at 1.25x the pixel size, so a larger editor font needs a taller band
    // or its descenders fall below the card and are clipped.
    constexpr float kReferenceLabelHeight = 14.0f;
    return (std::max)(kReferenceLabelHeight, std::ceil(bodyFontSize * 1.25f));
}

AssetBrowserGridLayout ComputeAssetBrowserGridLayout(
    const float contentWidth,
    const float iconSize,
    const size_t itemCount,
    const float labelHeight)
{
    AssetBrowserGridLayout layout;
    layout.cellWidth = iconSize;
    layout.cellHeight = iconSize + labelHeight;
    const float usable = (std::max)(0.0f, contentWidth - 2.0f * layout.margin);
    const auto columns = static_cast<size_t>(usable / (layout.cellWidth + 12.0f));
    layout.columns = (std::max)(size_t{1}, columns);
    layout.rows = itemCount == 0u
        ? 0u
        : (itemCount + layout.columns - 1u) / layout.columns;
    layout.horizontalSpacing = layout.rows <= 1u
        ? 12.0f
        : (std::max)(0.0f, (contentWidth - (static_cast<float>(layout.columns) * layout.cellWidth + 2.0f * layout.margin)) /
            static_cast<float>(layout.columns));
    layout.contentHeight = layout.rows == 0u
        ? 2.0f * layout.margin
        : static_cast<float>(layout.rows) * (layout.cellHeight + layout.verticalSpacing) -
            layout.verticalSpacing + 2.0f * layout.margin;
    return layout;
}

float AssetBrowserGridLayout::Reveal(size_t index, float offset, float viewportHeight) const
{
    if (columns == 0u || viewportHeight <= 0.0f || cellHeight <= 0.0f)
        return offset;
    const auto rect = AssetBrowserGridLayoutCellRect(*this, index, 0.0f);
    const float padding = (std::min)(verticalSpacing, (std::max)(0.0f, (viewportHeight - cellHeight) * 0.5f));
    const float top = rect.min.y - padding;
    const float bottom = rect.max.y + padding;
    return UI::UIScrollRange{contentHeight, viewportHeight}.Reveal(offset, top, bottom);
}

float AssetBrowserGridLayout::ReflowOffset(const AssetBrowserGridLayout& previous, float offset, size_t itemCount) const
{
    if (itemCount == 0u || offset <= 0.0f || previous.columns == 0u || columns == 0u || previous.cellHeight <= 0.0f || previous.RowPitch() <= 0.0f)
        return 0.0f;
    if (previous.columns == columns && previous.RowPitch() == RowPitch() && previous.margin == margin)
        return offset;

    const float position = (std::max)(0.0f, offset - previous.margin);
    const auto row = static_cast<size_t>(position / previous.RowPitch());
    const float withinRow = position - static_cast<float>(row) * previous.RowPitch();
    const bool inGap = withinRow >= previous.cellHeight;
    const size_t anchor = (std::min)(itemCount - 1u, (row + static_cast<size_t>(inGap)) * previous.columns);
    const float clipped = inGap ? 0.0f : withinRow / previous.cellHeight;
    return margin + static_cast<float>(anchor / columns) * RowPitch() + clipped * cellHeight;
}

size_t AssetBrowserGridLayout::PageTarget(size_t index, size_t itemCount, float viewportHeight, bool forward) const
{
    if (itemCount == 0u || columns == 0u || RowPitch() <= 0.0f)
        return 0u;
    index = (std::min)(index, itemCount - 1u);
    const size_t page = static_cast<size_t>((std::max)(1.0f, std::round(viewportHeight / RowPitch())));
    const size_t available = forward ? (itemCount - 1u - index) / columns : index / columns;
    const size_t delta = (std::min)(page, available) * columns;
    return forward ? index + delta : index - delta;
}

AssetBrowserRect AssetBrowserGridLayoutCellRect(
    const AssetBrowserGridLayout& layout,
    const size_t index,
    const float scrollOffset)
{
    const auto row = index / layout.columns;
    const auto column = index - row * layout.columns;
    AssetBrowserRect rect;
    rect.min.x = layout.margin + layout.horizontalSpacing * 0.5f +
        static_cast<float>(column) * (layout.cellWidth + layout.horizontalSpacing);
    rect.min.y = static_cast<float>(row) * (layout.cellHeight + layout.verticalSpacing) +
        layout.margin - scrollOffset;
    rect.max.x = rect.min.x + layout.cellWidth;
    rect.max.y = rect.min.y + layout.cellHeight;
    return rect;
}

AssetBrowserRect ComputeAssetBrowserThumbnailRect(
    AssetBrowserRect bounds,
    uint32_t imageWidth,
    uint32_t imageHeight)
{
    if (imageWidth == 0u || imageHeight == 0u)
        return bounds;

    const float boundsWidth = bounds.max.x - bounds.min.x;
    const float boundsHeight = bounds.max.y - bounds.min.y;
    if (boundsWidth <= 0.0f || boundsHeight <= 0.0f)
        return bounds;

    const float scale = (std::min)({1.0f, boundsWidth / imageWidth, boundsHeight / imageHeight});
    const float width = imageWidth * scale;
    const float height = imageHeight * scale;
    const float x = bounds.min.x + std::round((boundsWidth - width) * 0.5f);
    const float y = bounds.min.y + std::round((boundsHeight - height) * 0.5f);
    return {{x, y}, {x + width, y + height}};
}

std::vector<AssetBrowserDisplayItem> BuildAssetBrowserDisplayItems(
    const std::vector<AssetBrowserItem>& items,
    const std::unordered_set<std::string>& expandedSourceAssets)
{
    NLS_PROFILE_NAMED_SCOPE("AssetBrowserPresentation::BuildDisplayItems");

	struct SubAssetGroup
	{
		uint64_t groupId = 0u;
		std::vector<size_t> itemIndices;
	};
	std::unordered_map<std::string, SubAssetGroup> subAssetsBySource;
	subAssetsBySource.reserve(items.size());
	uint64_t nextGroupId = 1u;

    for (size_t index = 0u; index < items.size(); ++index)
    {
        const auto& item = items[index];
        if (item.kind != AssetBrowserItemKind::GeneratedSubAsset)
            continue;

        const auto sourceKey = item.sourceAssetPath.empty()
            ? std::string {}
            : NormalizeEditorProjectAssetPath(
                NormalizeAssetBrowserProjectRelativePath(item.sourceAssetPath));
		if (!sourceKey.empty())
		{
			auto [group, inserted] = subAssetsBySource.try_emplace(sourceKey);
			if (inserted)
				group->second.groupId = nextGroupId++;
			group->second.itemIndices.push_back(index);
		}
    }

    for (auto& [sourceKey, group] : subAssetsBySource)
    {
        // Generated proxy meshes can outnumber the authored parts by several screens.
        std::stable_partition(group.itemIndices.begin(), group.itemIndices.end(), [&](size_t index)
                              { return !items[index].subAssetKey.starts_with(NLS::Render::kHlodProxySubAssetKeyPrefix); });
    }

    std::vector<AssetBrowserDisplayItem> displayItems;
    displayItems.reserve(items.size());

    for (size_t index = 0u; index < items.size(); ++index)
    {
        const auto& item = items[index];
        if (item.kind == AssetBrowserItemKind::GeneratedSubAsset)
            continue;

        AssetBrowserDisplayItem displayItem;
        displayItem.item = item;
        const auto sourcePath = item.sourceAssetPath.empty()
            ? item.projectRelativePath
            : item.sourceAssetPath;
        const auto sourceKey = sourcePath.empty()
            ? std::string {}
            : NormalizeEditorProjectAssetPath(
                NormalizeAssetBrowserProjectRelativePath(sourcePath));
        const bool expanded = expandedSourceAssets.find(sourcePath) != expandedSourceAssets.end() ||
            (!sourceKey.empty() && expandedSourceAssets.find(sourceKey) != expandedSourceAssets.end());
        const auto subAssets = subAssetsBySource.find(sourceKey);
        displayItem.expanded = expanded;
		displayItem.childCount = subAssets == subAssetsBySource.end()
			? 0u
			: subAssets->second.itemIndices.size();
        if (subAssets != subAssetsBySource.end())
            displayItem.groupId = subAssets->second.groupId;

        displayItems.push_back(std::move(displayItem));

        if (!expanded || subAssets == subAssetsBySource.end())
            continue;

		for (const auto childIndex : subAssets->second.itemIndices)
		{
            const auto& candidate = items[childIndex];

			AssetBrowserDisplayItem child;
			child.item = candidate;
			child.groupId = subAssets->second.groupId;
			child.subAsset = true;
            displayItems.push_back(std::move(child));
        }
    }

    return displayItems;
}

bool ShouldShowAssetBrowserSubAssetDisclosure(const AssetBrowserDisplayItem& displayItem)
{
    // Only actual browsable children count. Extension-based guesses would show
    // a foldout for plain textures, whose artifact records are dependencies
    // rather than children (AssetBrowserGeneratedArtifactItemType).
    return !displayItem.subAsset &&
        displayItem.item.kind == AssetBrowserItemKind::SourceAsset &&
        displayItem.childCount > 0u;
}

std::vector<AssetBrowserDisplayItem> BuildAssetBrowserImmediateDisclosureFeedback(
    const AssetBrowserDisplayItem& sourceDisplayItem,
    const bool expanded)
{
    std::vector<AssetBrowserDisplayItem> group;
    group.push_back(sourceDisplayItem);
    group.front().expanded = expanded;
    return group;
}

std::vector<AssetBrowserDisplayItem> BuildFilteredAssetBrowserDisplayItems(
    const std::vector<AssetBrowserItem>& items,
    const std::unordered_set<std::string>& expandedSourceAssets,
    const AssetBrowserBuildOptions& options)
{
    AssetBrowserBuildOptions filterOptions = options;
    filterOptions.includeGeneratedSubAssets = true;

    std::unordered_map<std::string, std::vector<const AssetBrowserItem*>> childrenBySource;
    childrenBySource.reserve(items.size());
    for (const auto& item : items)
    {
        if (item.kind != AssetBrowserItemKind::GeneratedSubAsset)
            continue;
        const auto sourceKey = item.sourceAssetPath.empty()
            ? std::string {}
            : NormalizeEditorProjectAssetPath(
                NormalizeAssetBrowserProjectRelativePath(item.sourceAssetPath));
        if (!sourceKey.empty())
            childrenBySource[sourceKey].push_back(&item);
    }

    std::vector<AssetBrowserItem> filteredGroups;
    filteredGroups.reserve(items.size());
    std::unordered_set<std::string> effectiveExpanded = expandedSourceAssets;
    for (const auto& item : items)
    {
        if (item.kind == AssetBrowserItemKind::GeneratedSubAsset)
            continue;

        const auto sourcePath = item.sourceAssetPath.empty()
            ? item.projectRelativePath
            : item.sourceAssetPath;
        const auto sourceKey = sourcePath.empty()
            ? std::string {}
            : NormalizeEditorProjectAssetPath(
                NormalizeAssetBrowserProjectRelativePath(sourcePath));
        const auto children = childrenBySource.find(sourceKey);

        std::vector<const AssetBrowserItem*> matchingChildren;
        if (children != childrenBySource.end())
        {
            matchingChildren.reserve(children->second.size());
            for (const auto* child : children->second)
            {
                if (child != nullptr && MatchesAssetBrowserBuildOptions(*child, filterOptions))
                    matchingChildren.push_back(child);
            }
        }

        if (!MatchesAssetBrowserBuildOptions(item, filterOptions) && matchingChildren.empty())
            continue;
        if (!matchingChildren.empty() && AssetBrowserSearchQueryIsActive(filterOptions))
            effectiveExpanded.insert(sourceKey);

        filteredGroups.push_back(item);
        for (const auto* child : matchingChildren)
            filteredGroups.push_back(*child);
    }

    return BuildAssetBrowserDisplayItems(filteredGroups, effectiveExpanded);
}

AssetBrowserPresentationBundle BuildAssetBrowserPresentationBundle(
    std::vector<AssetBrowserItem> rootItems,
    const EditorAssetSnapshotIndex* snapshotIndex,
    const AssetBrowserBuildOptions& options)
{
    NLS_PROFILE_NAMED_SCOPE("AssetBrowserPresentation::BuildPresentationBundle");

    std::vector<AssetBrowserItem> presentationItems;
    presentationItems.reserve(rootItems.size());
    for (const auto& item : rootItems)
    {
        if (item.kind == AssetBrowserItemKind::GeneratedSubAsset)
            continue;
        presentationItems.push_back(item);
        if (!options.includeGeneratedSubAssets ||
            item.kind != AssetBrowserItemKind::SourceAsset ||
            snapshotIndex == nullptr ||
            snapshotIndex->status != EditorAssetSnapshotStatus::Valid)
        {
            continue;
        }

        const auto& sourcePath = item.sourceAssetPath.empty()
            ? item.projectRelativePath
            : item.sourceAssetPath;
        const auto sourceKey = sourcePath.empty()
            ? std::string {}
            : NormalizeEditorProjectAssetPath(
                NormalizeAssetBrowserProjectRelativePath(sourcePath));
        const auto snapshot = snapshotIndex->assetIndexByCanonicalSourcePath.find(sourceKey);
        if (sourceKey.empty() ||
            snapshot == snapshotIndex->assetIndexByCanonicalSourcePath.end() ||
            snapshot->second >= snapshotIndex->assets.size())
        {
            continue;
        }

        const auto& snapshotValue = snapshotIndex->assets[snapshot->second];
        if (!item.assetId.IsValid() || snapshotValue.assetId != item.assetId)
            continue;

        for (const auto& subAsset : snapshotValue.subAssets)
        {
            const auto itemType = AssetBrowserGeneratedArtifactItemType(subAsset.artifactType);
            if (!itemType.has_value() || subAsset.subAssetKey.empty())
                continue;

            AssetBrowserItem child;
            child.displayName = subAsset.displayName.empty()
                ? MakeSubAssetDisplayName(subAsset.subAssetKey)
                : subAsset.displayName;
            child.projectRelativePath = sourceKey + "::" + subAsset.subAssetKey;
            child.sourceAssetPath = sourceKey;
            child.artifactPath = subAsset.artifactPath;
            child.kind = AssetBrowserItemKind::GeneratedSubAsset;
            child.type = *itemType;
            child.assetId = snapshotValue.assetId;
            child.subAssetKey = subAsset.subAssetKey;
            child.dragResourcePath = sourceKey;
            child.selectionResourcePath = sourceKey + "#" + subAsset.subAssetKey;
            child.artifactType = subAsset.artifactType;
            child.generatedReadOnly = true;
            child.labels = item.labels;
            child.importSeverity = item.importSeverity;
            child.importHasWarning = item.importHasWarning;
            child.importHasError = item.importHasError;
            presentationItems.push_back(std::move(child));
        }
    }

    AssetBrowserPresentationBundle bundle;
    bundle.rootItems = std::move(rootItems);
    if (!options.twoColumnLayout && !options.selectedFolder.empty() &&
        !AssetBrowserSearchQueryIsActive(options))
    {
        presentationItems = FilterAssetBrowserItemsByExpandedFolders(
            std::move(presentationItems), options.selectedFolder, options.expandedFolders);
    }
    bundle.displayItems = BuildFilteredAssetBrowserDisplayItems(
        presentationItems,
        options.expandedSourceAssets,
        options);
    bundle.visibleItems.reserve(bundle.displayItems.size());
    for (const auto& displayItem : bundle.displayItems)
        bundle.visibleItems.push_back(displayItem.item);
    return bundle;
}

bool ShouldPublishPartialAssetBrowserDisplayRebuild(
    const size_t processedSinceLastPublish,
    const bool interactive)
{
    constexpr size_t kNonInteractivePartialPublishStep = 64u;
    constexpr size_t kInteractivePartialPublishStep = 256u;
    return processedSinceLastPublish >= (interactive
        ? kInteractivePartialPublishStep
        : kNonInteractivePartialPublishStep);
}

std::optional<AssetBrowserDisplayItemRange> ResolveAssetBrowserExpandedSubAssetRange(
    const std::vector<AssetBrowserDisplayItem>& displayItems,
    const size_t sourceDisplayIndex)
{
    if (sourceDisplayIndex >= displayItems.size())
        return std::nullopt;

    const auto& sourceItem = displayItems[sourceDisplayIndex];
    if (sourceItem.subAsset || !sourceItem.expanded || sourceItem.childCount == 0u)
        return std::nullopt;

    AssetBrowserDisplayItemRange range;
    range.begin = sourceDisplayIndex + 1u;
    while (range.begin + range.count < displayItems.size() &&
        displayItems[range.begin + range.count].subAsset)
    {
        ++range.count;
    }

    if (range.count == 0u)
        return std::nullopt;
    return range;
}

namespace
{
bool AssetBrowserDisplayItemsShareGroup(const AssetBrowserDisplayItem& left, const AssetBrowserDisplayItem& right)
{
    return left.subAsset && right.subAsset && left.groupId == right.groupId;
}
} // namespace

std::vector<AssetBrowserGroupSegment> ResolveAssetBrowserGridRowGroupSegments(
    const std::vector<AssetBrowserDisplayItem>& displayItems,
    const size_t rowBegin,
    const size_t columnCount)
{
    if (rowBegin >= displayItems.size() || columnCount == 0u)
        return {};

    std::vector<AssetBrowserGroupSegment> segments;
    const size_t end = rowBegin + (std::min)(columnCount, displayItems.size() - rowBegin);
    size_t index = rowBegin;
    while (index < end)
    {
        if (!displayItems[index].subAsset)
        {
            ++index;
            continue;
        }

        const size_t begin = index++;
        while (index < end && AssetBrowserDisplayItemsShareGroup(displayItems[index - 1u], displayItems[index]))
            ++index;

        AssetBrowserGroupSegment segment;
        segment.range = {begin, index - begin};
        segment.trueSegmentStart = begin == 0u || !AssetBrowserDisplayItemsShareGroup(displayItems[begin - 1u], displayItems[begin]);
        segment.trueSegmentEnd = index == displayItems.size() || !AssetBrowserDisplayItemsShareGroup(displayItems[index - 1u], displayItems[index]);
        segments.push_back(segment);
    }
    return segments;
}

AssetBrowserRefreshPlan BuildAssetBrowserRefreshPlan(const AssetBrowserRefreshReason reason)
{
    const auto index = static_cast<size_t>(reason);
    if (index >= kAssetBrowserRefreshReasonCount)
        return {};

    for (const auto& descriptor : kAssetBrowserRefreshReasonDescriptors)
    {
        if (descriptor.reason == reason)
            return descriptor.plan;
    }
    return {};
}

void ResetAssetBrowserAsyncRefresh(AssetBrowserAsyncRefreshState& state)
{
    if (state.status == AssetBrowserAsyncRefreshStatus::Closed)
        return;
    state.status = AssetBrowserAsyncRefreshStatus::Idle;
    state.diagnostic.clear();
}

void BeginAssetBrowserAsyncRefresh(AssetBrowserAsyncRefreshState& state)
{
    if (state.status == AssetBrowserAsyncRefreshStatus::Closed)
        return;
    state.status = AssetBrowserAsyncRefreshStatus::Loading;
    state.diagnostic.clear();
}

void CompleteAssetBrowserAsyncRefresh(AssetBrowserAsyncRefreshState& state)
{
    if (state.status == AssetBrowserAsyncRefreshStatus::Closed)
        return;
    state.status = AssetBrowserAsyncRefreshStatus::Success;
    state.diagnostic.clear();
}

void FailAssetBrowserAsyncRefresh(AssetBrowserAsyncRefreshState& state, std::string diagnostic)
{
    if (state.status == AssetBrowserAsyncRefreshStatus::Closed)
        return;
    state.status = AssetBrowserAsyncRefreshStatus::Failure;
    state.diagnostic = std::move(diagnostic);
}

void CloseAssetBrowserAsyncRefresh(AssetBrowserAsyncRefreshState& state)
{
    state.status = AssetBrowserAsyncRefreshStatus::Closed;
}

void EnqueueAssetBrowserExternalDroppedFiles(
    AssetBrowserExternalDroppedFileQueue& queue,
    AssetBrowserExternalDroppedFileBatch paths)
{
    if (!paths.empty())
        queue.push_back(std::move(paths));
}

std::optional<AssetBrowserExternalDroppedFileBatch> ConsumeAssetBrowserExternalDroppedFiles(
    AssetBrowserExternalDroppedFileQueue& queue,
    const bool currentFolderHovered)
{
    if (!currentFolderHovered || queue.empty())
        return std::nullopt;

    auto paths = std::move(queue.front());
    queue.pop_front();
    return paths;
}

AssetDatabaseRefreshSchedulingDecision PlanAssetDatabaseRefreshScheduling(
    const bool projectRootEmpty,
    const bool refreshRequested,
    const bool databaseReady,
    const bool refreshInFlightForSameRoot)
{
    AssetDatabaseRefreshSchedulingDecision decision;
    if (projectRootEmpty || (!refreshRequested && databaseReady))
        return decision;

    decision.retainPublishedPresentation = refreshRequested;
    if (refreshInFlightForSameRoot)
    {
        decision.queueRefreshAfterInFlight = refreshRequested;
        return decision;
    }

    decision.startRefresh = true;
    return decision;
}

AssetDatabaseRefreshDiscardAction PlanAssetDatabaseRefreshDiscardAction(
    const bool futureValid,
    const bool futureReady)
{
    return futureValid && !futureReady
        ? AssetDatabaseRefreshDiscardAction::Retire
        : AssetDatabaseRefreshDiscardAction::Drop;
}

AssetBrowserWorkflowCapabilities BuildAssetBrowserWorkflowCapabilities(
    const AssetBrowserItem& item)
{
    AssetBrowserWorkflowCapabilities capabilities;
    if (item.kind == AssetBrowserItemKind::Folder)
    {
        capabilities.canShowInExplorer = !item.absolutePath.empty();
        capabilities.canImportHere = !item.absolutePath.empty() && !item.generatedReadOnly;
        capabilities.canCreateChildren = !item.absolutePath.empty() && !item.generatedReadOnly;
        capabilities.canRename = !item.absolutePath.empty() && !item.generatedReadOnly;
        capabilities.canDelete = !item.absolutePath.empty() && !item.generatedReadOnly;
        capabilities.canAcceptAssetDrops = !item.generatedReadOnly;
        capabilities.canAcceptHierarchyDrops = !item.generatedReadOnly;
        return capabilities;
    }

    if (item.kind != AssetBrowserItemKind::SourceAsset)
    {
        capabilities.canOpenProperties = !item.selectionResourcePath.empty();
        capabilities.canPreview = item.previewableInAssetView;
        capabilities.canEdit = item.type == AssetBrowserItemType::Prefab ||
            item.type == AssetBrowserItemType::Scene;
        return capabilities;
    }

    const bool hasPhysicalFile = !item.absolutePath.empty();
    const bool readOnly = item.generatedReadOnly;
    capabilities.canOpenExternal = hasPhysicalFile;
    capabilities.canRename = hasPhysicalFile && !readOnly;
    capabilities.canDelete = hasPhysicalFile && !readOnly;
    capabilities.canDuplicate = hasPhysicalFile && !readOnly;
    capabilities.canOpenProperties = !item.selectionResourcePath.empty();
    capabilities.canPreview = item.previewableInAssetView;
    capabilities.canReimport = hasPhysicalFile && !readOnly && item.type == AssetBrowserItemType::Model;
    capabilities.canReload = hasPhysicalFile && !readOnly &&
        (item.type == AssetBrowserItemType::Texture ||
         item.type == AssetBrowserItemType::Material);
    capabilities.canCompile = hasPhysicalFile && !readOnly && item.type == AssetBrowserItemType::Shader;
    capabilities.canEdit = !readOnly && (
        item.type == AssetBrowserItemType::Prefab ||
        item.type == AssetBrowserItemType::Scene ||
        item.type == AssetBrowserItemType::Material ||
        NLS::Core::InferAssetType(item.dragResourcePath) ==
            NLS::Core::AssetType::VfxSystem ||
        NLS::Core::InferAssetType(item.dragResourcePath) == NLS::Core::AssetType::VfxScript ||
        NLS::Core::InferAssetType(item.dragResourcePath) == NLS::Core::AssetType::VfxEmitter);
    return capabilities;
}

AssetBrowserItemType AssetBrowserItemTypeFromPathParserFileType(
    const NLS::Utils::PathParser::EFileType fileType)
{
    switch (fileType)
    {
    case NLS::Utils::PathParser::EFileType::MODEL:
        return AssetBrowserItemType::Model;
    case NLS::Utils::PathParser::EFileType::TEXTURE:
        return AssetBrowserItemType::Texture;
    case NLS::Utils::PathParser::EFileType::SHADER:
        return AssetBrowserItemType::Shader;
    case NLS::Utils::PathParser::EFileType::MATERIAL:
        return AssetBrowserItemType::Material;
    case NLS::Utils::PathParser::EFileType::SCENE:
        return AssetBrowserItemType::Scene;
    case NLS::Utils::PathParser::EFileType::PREFAB:
        return AssetBrowserItemType::Prefab;
    case NLS::Utils::PathParser::EFileType::SCRIPT:
        return AssetBrowserItemType::Script;
    case NLS::Utils::PathParser::EFileType::SOUND:
        return AssetBrowserItemType::Audio;
    case NLS::Utils::PathParser::EFileType::FONT:
    case NLS::Utils::PathParser::EFileType::UI_DOCUMENT:
    case NLS::Utils::PathParser::EFileType::UI_STYLE:
    case NLS::Utils::PathParser::EFileType::LOCALIZATION:
    case NLS::Utils::PathParser::EFileType::VFX:
    case NLS::Utils::PathParser::EFileType::UNKNOWN:
    case NLS::Utils::PathParser::EFileType::COUNT:
        return AssetBrowserItemType::Other;
    }
    return AssetBrowserItemType::Other;
}

bool AssetBrowserSourceAssetCanHaveGeneratedSubAssets(const std::string& sourceAssetPath)
{
    return AssetTypeCanHaveGeneratedSubAssets(
        AssetBrowserItemTypeFromPathParserFileType(
            NLS::Utils::PathParser::GetFileType(sourceAssetPath)));
}

std::optional<AssetBrowserItemType> AssetBrowserGeneratedArtifactItemType(
    const NLS::Core::ArtifactType artifactType)
{
    using NLS::Core::ArtifactType;
    switch (artifactType)
    {
    case ArtifactType::Prefab: return AssetBrowserItemType::Prefab;
    case ArtifactType::Mesh: return AssetBrowserItemType::Mesh;
    case ArtifactType::Material: return AssetBrowserItemType::Material;
    case ArtifactType::Sprite: return AssetBrowserItemType::Texture;
    case ArtifactType::Texture:
        // Imported textures are implementation dependencies of generated materials,
        // not browsable children of the source model/prefab.
        return std::nullopt;
    case ArtifactType::Shader: return AssetBrowserItemType::Shader;
    case ArtifactType::Unknown:
    case ArtifactType::Model:
    case ArtifactType::Skeleton:
    case ArtifactType::Skin:
    case ArtifactType::AnimationClip:
    case ArtifactType::MorphTarget:
    case ArtifactType::Scene:
    case ArtifactType::Count:
        return std::nullopt;
    case ArtifactType::Audio:
        return AssetBrowserItemType::Audio;
    }
    return std::nullopt;
}

const std::array<AssetBrowserItemType, kAssetBrowserItemTypeCount>& AssetBrowserItemTypeFilterOptions()
{
    static const std::array<AssetBrowserItemType, kAssetBrowserItemTypeCount> options = []
    {
        std::array<AssetBrowserItemType, kAssetBrowserItemTypeCount> values {};
        for (size_t index = 0u; index < kAssetBrowserItemTypeDescriptors.size(); ++index)
            values[index] = kAssetBrowserItemTypeDescriptors[index].type;
        return values;
    }();
    return options;
}

std::string BuildAssetBrowserThumbnailGenerationScopeKey(const std::string& selectedFolder, const uint32_t requestedSize)
{
    std::string key = "thumbscope:v3:";
    AppendAssetBrowserKeyUint64(key, requestedSize);
    key += '/';
    key += NormalizeAssetBrowserProjectRelativePath(selectedFolder);
    return key;
}

std::string BuildAssetBrowserThumbnailItemKey(
    const AssetBrowserItem& item,
    const uint32_t requestedSize)
{
    (void)requestedSize;
    auto appendIdentity = [&item](std::string& key)
    {
        key += "#kind=";
        AppendAssetBrowserKeyUint64(key, static_cast<uint64_t>(item.kind));
        key += "|type=";
        AppendAssetBrowserKeyUint64(key, static_cast<uint64_t>(item.type));
        // A source Prefab has the same tile before and after its artifact is published.
        if (item.kind != AssetBrowserItemKind::SourceAsset || item.type != AssetBrowserItemType::Prefab)
        {
            key += "|artifact=";
            AppendAssetBrowserKeyUint64(key, static_cast<uint64_t>(item.artifactType));
        }
        if (item.assetId.IsValid())
        {
            key += "|asset=";
            key += item.assetId.ToString();
        }
    };

    if (item.kind == AssetBrowserItemKind::GeneratedSubAsset && !item.subAssetKey.empty())
    {
        const auto& baseKey = item.sourceAssetPath.empty()
            ? item.projectRelativePath
            : item.sourceAssetPath;
        std::string key;
        key.reserve(baseKey.size() + item.subAssetKey.size() + 48u);
        key += baseKey;
        key += "::";
        key += item.subAssetKey;
        appendIdentity(key);
        return key;
    }
    std::string key;
    key.reserve(item.projectRelativePath.size() + 48u);
    key += item.projectRelativePath;
    appendIdentity(key);
    return key;
}

std::vector<std::filesystem::path> BuildAssetBrowserThumbnailImageCandidates(
    const std::filesystem::path& canonicalImagePath,
    const std::filesystem::path& retainedImagePath,
    const std::filesystem::path& pendingCacheImagePath)
{
    std::vector<std::filesystem::path> candidates;
    candidates.reserve(3u);
    const auto addCandidate = [&candidates](const std::filesystem::path& path)
    {
        if (path.empty() || std::find(candidates.begin(), candidates.end(), path) != candidates.end())
            return;
        candidates.push_back(path);
    };
    addCandidate(canonicalImagePath);
    addCandidate(retainedImagePath);
    addCandidate(pendingCacheImagePath);
    return candidates;
}

bool AssetBrowserThumbnailItemMatchesResultIdentity(
    const AssetBrowserItem& item,
    const std::string& sourceAssetPath,
    const std::string& subAssetKey,
    const AssetThumbnailKind requestKind)
{
    if (item.sourceAssetPath != sourceAssetPath)
        return false;

    const bool exactSubAssetMatch = item.subAssetKey == subAssetKey;
    const bool textureSourceAssetBackfill =
        requestKind == AssetThumbnailKind::Texture &&
        !subAssetKey.empty() &&
        item.kind == AssetBrowserItemKind::SourceAsset &&
        item.subAssetKey.empty();
    if (!exactSubAssetMatch && !textureSourceAssetBackfill)
        return false;

    switch (requestKind)
    {
    case AssetThumbnailKind::Texture:
        return item.type == AssetBrowserItemType::Texture;
    case AssetThumbnailKind::MaterialSphere:
        return item.type == AssetBrowserItemType::Material;
    case AssetThumbnailKind::ModelPreview:
        return item.type == AssetBrowserItemType::Model ||
            item.type == AssetBrowserItemType::Mesh;
    case AssetThumbnailKind::PrefabPreview:
        return item.type == AssetBrowserItemType::Model ||
            item.type == AssetBrowserItemType::Prefab;
    default:
        return false;
    }
}

AssetBrowserPostDrawThumbnailPumpPermissions PlanAssetBrowserPostDrawThumbnailPump(
    const AssetBrowserPostDrawThumbnailPumpInput& input)
{
    if (input.interactive || input.sceneViewCameraNavigationActive)
        return {};
    return {
        input.nowSeconds >= input.lightDeferredUntilSeconds,
        input.nowSeconds >= input.heavyDeferredUntilSeconds};
}

AssetBrowserHeavyGpuThumbnailPumpDecision PlanAssetBrowserHeavyGpuThumbnailPump(
    const AssetBrowserHeavyGpuThumbnailPumpInput& input)
{
    AssetBrowserHeavyGpuThumbnailPumpDecision decision;
    if (input.hasQueuedReadback)
    {
        decision.shouldPump =
            input.hasQueuedWork &&
            input.hasPreviewRenderer;
        return decision;
    }

    // A resident package that has just reached a complete revision is already
    // backed by the scene's loaded resources. Its canonical thumbnail must not
    // inherit the interactive/camera or heavy cooldown gates that intentionally
    // protect new artifact-backed previews; otherwise the light lane skips the
    // ready marker and the request can remain provisional indefinitely.
    if (input.hasQueuedReadyResidentPreview)
    {
        decision.shouldPump =
            input.hasQueuedWork &&
            input.hasPreviewRenderer;
        return decision;
    }

    if (input.interactive ||
        input.sceneViewCameraNavigationActive)
        return decision;

    if (input.hasQueuedResourceContinuation)
    {
        decision.shouldPump =
            input.hasQueuedWork &&
            input.hasPreviewRenderer &&
            input.nowSeconds >= input.nextAllowedSeconds;
        return decision;
    }

    // A visible resident request must reach the renderer while scene restore
    // is active: it may already have all shared resources and can render
    // immediately. If it does not, the renderer's resident path runs in
    // join-only mode and never starts a duplicate resource request.
    if (input.hasQueuedVisibleResidentPreview)
    {
        decision.shouldPump =
            input.hasQueuedWork &&
            input.hasPreviewRenderer &&
            input.nowSeconds >= input.nextAllowedSeconds;
        return decision;
    }

    // Scene-load renderer resolution owns the shared resource budget for new
    // non-resident heavy previews. Keep that gate for ordinary requests.
    const bool sceneLoadBlocksNewHeavyWork =
        input.sceneLoadRendererResourcesPending &&
        !input.sceneLoadThumbnailEscapeHatchActive;
    if (sceneLoadBlocksNewHeavyWork)
        return decision;

    if (!input.allowHeavyGpuPreview ||
        input.interactive ||
        !input.hasQueuedWork ||
        !input.hasPreviewRenderer ||
        sceneLoadBlocksNewHeavyWork)
    {
        return decision;
    }

    decision.shouldPump =
        input.nowSeconds >= input.deferredUntilSeconds &&
        input.nowSeconds >= input.nextAllowedSeconds;
    return decision;
}

bool IsAssetBrowserPrefabPreviewSceneContinuationDiagnostic(
    const std::string_view diagnostic)
{
    constexpr std::string_view kSceneAssemblyPrefix = "thumbnail-gpu-preview-resources-pending:prefab-scene-assembly=";
    constexpr std::string_view kDrawPrewarmPrefix = "thumbnail-gpu-preview-resources-pending:prefab-draw-prewarm=";
    return (diagnostic.size() > kSceneAssemblyPrefix.size() && diagnostic.rfind(kSceneAssemblyPrefix, 0u) == 0u) || (diagnostic.size() > kDrawPrewarmPrefix.size() && diagnostic.rfind(kDrawPrewarmPrefix, 0u) == 0u);
}

double PlanAssetBrowserHeavyGpuThumbnailContinuationDelay(
    const bool pending,
    const std::string_view diagnostic,
    const double resourcePendingDelaySeconds,
    const double defaultDelaySeconds)
{
    if (!pending)
        return defaultDelaySeconds;

    if (diagnostic.rfind("thumbnail-gpu-preview-readback-pending", 0u) == 0u || IsAssetBrowserPrefabPreviewSceneContinuationDiagnostic(diagnostic))
    {
        return 0.0;
    }
    if (diagnostic.rfind("thumbnail-gpu-preview-resident-partial", 0u) == 0u ||
        diagnostic.rfind("thumbnail-gpu-preview-resources-pending", 0u) == 0u)
        return resourcePendingDelaySeconds;
    return defaultDelaySeconds;
}

AssetBrowserLightGpuThumbnailPumpDecision PlanAssetBrowserLightGpuThumbnailPump(
    const AssetBrowserLightGpuThumbnailPumpInput& input)
{
    AssetBrowserLightGpuThumbnailPumpDecision decision;
    if (!input.allowGpuPreviewStart ||
        input.interactive ||
        !input.hasQueuedWork ||
        input.hasExclusivePreviewContinuation ||
        !input.hasPreviewRenderer ||
        input.standardPbrShaderPassPrewarmPending)
    {
        return decision;
    }

    decision.shouldPump = input.nowSeconds >= input.deferredUntilSeconds;
    return decision;
}

AssetBrowserThumbnailPumpDecision PlanAssetBrowserThumbnailPump(
    const AssetBrowserThumbnailPumpInput& input)
{
    AssetBrowserThumbnailPumpDecision decision;
    if (!input.hasQueuedWork)
        return decision;

    if (!input.interactive)
    {
        decision.shouldStartBackgroundWork = true;
        return decision;
    }

    decision.shouldStartBackgroundWork =
        input.interactiveStartsThisFrame < input.maxInteractiveStartsPerFrame;
    return decision;
}

AssetBrowserCachedThumbnailTexturePumpDecision PlanAssetBrowserCachedThumbnailTexturePump(
    const AssetBrowserCachedThumbnailTexturePumpInput& input)
{
    AssetBrowserCachedThumbnailTexturePumpDecision decision;
    if (input.queuedTextureLoads == 0u &&
        input.inFlightDecodes == 0u &&
        input.pendingTextureUploads == 0u)
        return decision;

    if (!input.interactive)
    {
        decision.shouldPump = true;
        return decision;
    }

    decision.shouldPump = input.interactiveStartsThisFrame < input.maxInteractiveStartsPerFrame;
    return decision;
}

bool ShouldContinueAssetBrowserThumbnailTextureUploads(
    const AssetBrowserThumbnailTextureUploadBudgetInput& input)
{
    if (input.maxUploadsPerFrame == 0u)
        return false;
    if (input.uploadedThisFrame >= input.maxUploadsPerFrame)
        return false;
    if (input.maxPollsPerFrame > 0u && input.polledThisFrame >= input.maxPollsPerFrame)
        return false;
    if (input.maxElapsedMicroseconds > 0u && input.elapsedMicroseconds >= input.maxElapsedMicroseconds)
        return false;
    return true;
}

bool ShouldContinueAssetBrowserThumbnailRequests(
    const AssetBrowserThumbnailRequestBudgetInput& input)
{
    if (input.maxRequestsPerFrame == 0u)
        return false;
    if (input.requestedThisFrame >= input.maxRequestsPerFrame)
        return false;
    if (input.maxElapsedMicroseconds > 0u && input.elapsedMicroseconds >= input.maxElapsedMicroseconds)
        return false;
    return true;
}

bool ShouldRetryAssetBrowserThumbnailRequestAfterBackpressure(
    const std::string_view diagnostic)
{
    return diagnostic == "thumbnail-generation-queue-full";
}

AssetBrowserFolderNode BuildProjectAssetFolderTree(const std::filesystem::path& projectRootOrAssetsRoot)
{
    return BuildProjectAssetFolderTree(projectRootOrAssetsRoot, {});
}

AssetBrowserFolderNode BuildProjectAssetFolderTree(
    const std::filesystem::path& projectRootOrAssetsRoot,
    const AssetBrowserFolderTreeBuildOptions& options)
{
    NLS_PROFILE_NAMED_SCOPE("AssetBrowserPresentation::BuildProjectAssetFolderTree");
    const auto assetsRoot = ResolveAssetsRoot(projectRootOrAssetsRoot);
    std::error_code error;
    if (!NLS::Core::FilesystemQuery::IsDirectory(assetsRoot).value ||
        !IsUsableAssetsRoot(assetsRoot))
    {
        return {
            "Assets",
            "Assets",
            assetsRoot.lexically_normal(),
            {}
        };
    }

    auto root = BuildFolderNode(assetsRoot, assetsRoot, options);
    root.displayName = "Assets";
    root.projectRelativePath = "Assets";
    return root;
}

bool ApplyAssetBrowserPrefabChanges(
    std::vector<AssetBrowserItem>& items,
    const std::filesystem::path& assetsRoot,
    const std::unordered_set<std::string>& changedPaths,
    const AssetBrowserBuildOptions& options)
{
    const bool search = AssetBrowserSearchQueryIsActive(options);
    if (search && options.searchScope == AssetBrowserSearchScope::Packages)
        return false;

    const bool recursive = search || !options.twoColumnLayout;
    const bool allAssets = search && options.searchScope != AssetBrowserSearchScope::CurrentFolder;
    const std::string prefix = options.selectedFolder + "/";
    bool changed = false;
    for (const auto& path : changedPaths)
    {
        if (TypeFromExtension(path) != AssetBrowserItemType::Prefab || !path.starts_with("Assets/"))
            continue;
        if (!allAssets && (!path.starts_with(prefix) || (!recursive && path.find('/', prefix.size()) != std::string::npos)))
            continue;
        const auto absolute = AbsolutePathForProjectRelative(assetsRoot, path);
        if (absolute.empty() || IsHiddenAssetBrowserFile(absolute))
            continue;
        if (!IsPhysicalRegularFilePath(absolute))
        {
            changed |= std::erase_if(items, [&](const auto& item)
                                     { return item.projectRelativePath == path || item.sourceAssetPath == path; })
                       != 0u;
            continue;
        }
        if (!IsPhysicalPathInsideAssetsRoot(absolute, assetsRoot))
            continue;
        if (std::any_of(items.begin(), items.end(), [&](const auto& item)
                        { return item.projectRelativePath == path; }))
            continue;

        auto source = MakeSourceAssetItem(assetsRoot, absolute, nullptr, true);
        const auto position = std::find_if(items.begin(), items.end(), [&](const auto& entry)
                                           {
            if (recursive)
                return AssetBrowserNaturalLess(path, entry.projectRelativePath);
            return entry.kind == AssetBrowserItemKind::SourceAsset && source.displayName < entry.displayName; });
        items.insert(position, std::move(source));
        changed = true;
    }
    return changed;
}

std::vector<AssetBrowserItem> BuildCurrentFolderAssetItems(
    const std::filesystem::path& projectRootOrAssetsRoot,
    const std::string& selectedFolder,
    const AssetDatabasePublishedState* database)
{
    return BuildCurrentFolderAssetItems(
        projectRootOrAssetsRoot,
        selectedFolder,
        database,
        {});
}

std::vector<AssetBrowserItem> BuildCurrentFolderAssetItems(
    const std::filesystem::path& projectRootOrAssetsRoot,
    const std::string& selectedFolder,
    const AssetDatabasePublishedState* database,
    const AssetBrowserBuildOptions options)
{
    NLS_PROFILE_NAMED_SCOPE("AssetBrowserPresentation::BuildCurrentFolderAssetItems");
    const auto assetsRoot = ResolveAssetsRoot(projectRootOrAssetsRoot);
    const auto selectedPath = AbsolutePathForProjectRelative(assetsRoot, selectedFolder);
    std::vector<AssetBrowserItem> items;
    if (selectedPath.empty())
        return items;

    if (!IsUsableAssetsRoot(assetsRoot) ||
        !IsPhysicalDirectoryPath(selectedPath) ||
        !IsPhysicalPathInsideAssetsRoot(selectedPath, assetsRoot))
    {
        return items;
    }

    std::vector<CurrentFolderEntry> entries;
    std::error_code error;
    const auto considerEntry = [&](const std::filesystem::directory_entry& entry) {
        const bool isDirectory = IsPhysicalDirectoryEntry(entry);
        const bool isRegularFile = !isDirectory && IsPhysicalRegularFileEntry(entry);
        if (isDirectory || isRegularFile)
        {
            entries.push_back({
                entry,
                isDirectory,
                isRegularFile,
                entry.path().filename().generic_string()
            });
        }
    };
    if (options.searchScope == AssetBrowserSearchScope::AllAssets)
    {
        for (std::filesystem::recursive_directory_iterator iterator(
                 selectedPath,
                 std::filesystem::directory_options::skip_permission_denied,
                 error),
             end;
             !error && iterator != end;
             iterator.increment(error))
        {
            std::error_code entryError;
            if (iterator->is_directory(entryError))
            {
                const auto folderName = iterator->path().filename().generic_string();
                if (folderName == "Library" || (!folderName.empty() && folderName.front() == '.'))
                {
                    iterator.disable_recursion_pending();
                    continue;
                }
            }
            if (!entryError)
                considerEntry(*iterator);
            error.clear();
        }
    }
    else
    {
        for (std::filesystem::directory_iterator iterator(selectedPath, error), end; iterator != end; iterator.increment(error))
        {
            if (error)
                break;
            considerEntry(*iterator);
            error.clear();
        }
    }

    std::unordered_map<std::string, int> severityByPath;
    std::unordered_map<std::string, int> severityByAssetId;
    if (database != nullptr)
    {
        for (const auto& diagnostic : database->diagnostics)
        {
            const int severity = diagnostic.severity == NLS::Core::AssetDiagnosticSeverity::Error ? 2
                : diagnostic.severity == NLS::Core::AssetDiagnosticSeverity::Warning ? 1 : 0;
            if (severity == 0)
                continue;
            const auto raise = [severity](std::unordered_map<std::string, int>& target, const std::string& key) {
                if (key.empty())
                    return;
                auto& slot = target[key];
                slot |= severity;
            };
            raise(severityByPath, diagnostic.path.generic_string());
            raise(severityByPath, diagnostic.path.lexically_normal().generic_string());
            if (diagnostic.assetId.IsValid())
                raise(severityByAssetId, diagnostic.assetId.ToString());
        }
    }

    std::sort(
        entries.begin(),
        entries.end(),
        [](const CurrentFolderEntry& left, const CurrentFolderEntry& right)
        {
            if (left.isDirectory != right.isDirectory)
                return left.isDirectory;
            return left.displayName < right.displayName;
        });

    for (const auto& entry : entries)
    {
        error.clear();
        if (entry.isDirectory)
        {
            auto folderItem = MakeFolderItem(assetsRoot, entry.entry.path());
            items.push_back(std::move(folderItem));
            continue;
        }

        error.clear();
        if (!entry.isRegularFile || IsHiddenAssetBrowserFile(entry.entry.path()))
            continue;

        auto sourceItem = MakeSourceAssetItem(
            assetsRoot,
            entry.entry.path(),
            database,
            options.loadSourceAssetMetadataWithoutDatabase);
        {
            int diagnosticBits = 0;
            if (sourceItem.assetId.IsValid())
            {
                if (const auto found = severityByAssetId.find(sourceItem.assetId.ToString());
                    found != severityByAssetId.end())
                    diagnosticBits |= found->second;
            }
            for (const auto& key : { sourceItem.absolutePath.generic_string(),
                     sourceItem.absolutePath.lexically_normal().generic_string(),
                     sourceItem.sourceAssetPath })
            {
                if (const auto found = severityByPath.find(key); found != severityByPath.end())
                    diagnosticBits |= found->second;
            }
            sourceItem.importHasWarning = (diagnosticBits & 1) != 0;
            sourceItem.importHasError = (diagnosticBits & 2) != 0;
            sourceItem.importSeverity = sourceItem.importHasError ? 2
                : (sourceItem.importHasWarning ? 1 : 0);
        }
        items.push_back(sourceItem);
        if (options.includeGeneratedSubAssets &&
            options.expandedSourceAssets.find(sourceItem.sourceAssetPath) != options.expandedSourceAssets.end())
        {
            auto generatedItems = BuildGeneratedSubAssetItems(
                sourceItem,
                database,
                options.verifyGeneratedSubAssetManifests,
                false);
            for (auto& generatedItem : generatedItems)
            {
                generatedItem.labels = sourceItem.labels;
                generatedItem.importSeverity = sourceItem.importSeverity;
                generatedItem.importHasWarning = sourceItem.importHasWarning;
                generatedItem.importHasError = sourceItem.importHasError;
            }
            items.insert(
                items.end(),
                std::make_move_iterator(generatedItems.begin()),
                std::make_move_iterator(generatedItems.end()));
        }
    }

    return FilterAssetBrowserItems(items, options);
}

bool AssetBrowserSearchQueryIsActive(const AssetBrowserBuildOptions& options)
{
    bool hasName = false;
    for (const char c : options.searchQuery)
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
        {
            hasName = true;
            break;
        }
    return hasName || options.typeFilter != AssetBrowserItemType::All || !options.labels.empty() ||
        !options.pathGlob.empty() || !options.packNames.empty() || options.hasReferenceFilter ||
        options.importLogFilter != 0;
}

std::vector<std::string> DedupeAssetBrowserSearchRoots(std::vector<std::string> roots)
{
    std::vector<std::string> deduped;
    for (auto& root : roots)
    {
        root = NormalizeAssetBrowserProjectRelativePath(std::move(root));
        if (root.empty() || root == ".")
            continue;
        bool covered = false;
        for (const auto& kept : deduped)
        {
            if (root == kept || (root.size() > kept.size() && root.compare(0, kept.size(), kept) == 0 && root[kept.size()] == '/'))
            {
                covered = true;
                break;
            }
        }
        if (!covered)
            deduped.push_back(std::move(root));
    }
    return deduped;
}

bool AssetBrowserNaturalLess(std::string_view left, std::string_view right)
{
    size_t li = 0;
    size_t ri = 0;
    const auto digit = [](char c)
    { return c >= '0' && c <= '9'; };
    while (li < left.size() && ri < right.size())
    {
        if (digit(left[li]) && digit(right[ri]))
        {
            size_t lEnd = li;
            while (lEnd < left.size() && digit(left[lEnd]))
                ++lEnd;
            size_t rEnd = ri;
            while (rEnd < right.size() && digit(right[rEnd]))
                ++rEnd;
            std::string_view lNum = left.substr(li, lEnd - li);
            std::string_view rNum = right.substr(ri, rEnd - ri);
            while (lNum.size() > 1 && lNum.front() == '0')
                lNum.remove_prefix(1);
            while (rNum.size() > 1 && rNum.front() == '0')
                rNum.remove_prefix(1);
            if (lNum.size() != rNum.size())
                return lNum.size() < rNum.size();
            if (lNum != rNum)
                return lNum < rNum;
            li = lEnd;
            ri = rEnd;
            continue;
        }
        const auto lc = static_cast<char>(std::tolower(static_cast<unsigned char>(left[li])));
        const auto rc = static_cast<char>(std::tolower(static_cast<unsigned char>(right[ri])));
        if (lc != rc)
            return lc < rc;
        ++li;
        ++ri;
    }
    if (left.size() - li != right.size() - ri)
        return (left.size() - li) < (right.size() - ri);
    return left < right;
}

std::vector<AssetBrowserItem> BuildRecursiveFolderAssetItems(
    const std::filesystem::path& projectRootOrAssetsRoot,
    const std::vector<std::string>& folders,
    const AssetDatabasePublishedState* database,
    const AssetBrowserBuildOptions& options)
{
    auto roots = DedupeAssetBrowserSearchRoots(
        folders.empty() ? std::vector<std::string>{"Assets"} : folders);

    AssetBrowserBuildOptions collectOptions = options;
    collectOptions.includeGeneratedSubAssets = false;
    collectOptions.expandedSourceAssets.clear();
    collectOptions.searchQuery.clear();
    collectOptions.typeFilter = AssetBrowserItemType::All;
    collectOptions.labels.clear();
    collectOptions.importLogFilter = 0;

    std::vector<AssetBrowserItem> items;
    const auto assetsRoot = ResolveAssetsRoot(projectRootOrAssetsRoot);
    std::error_code error;
    for (const auto& root : roots)
    {
        const auto rootPath = assetsRoot / std::filesystem::path(root).lexically_relative("Assets");
        std::vector<std::filesystem::path> directories{rootPath};
        for (std::filesystem::recursive_directory_iterator it(rootPath, std::filesystem::directory_options::skip_permission_denied, error), end;
             !error && it != end;
             it.increment(error))
        {
            if (it->is_directory(error))
                directories.push_back(it->path());
            error.clear();
        }
        error.clear();

        for (const auto& directory : directories)
        {
            const auto relative = ToProjectRelativePath(assetsRoot, directory);
            if (relative.empty())
                continue;
            for (auto& item : BuildCurrentFolderAssetItems(
                     projectRootOrAssetsRoot, relative, database, collectOptions))
            {
                items.push_back(std::move(item));
            }
        }
    }

    std::sort(items.begin(), items.end(), [](const AssetBrowserItem& left, const AssetBrowserItem& right)
              {
        if (left.projectRelativePath != right.projectRelativePath)
            return AssetBrowserNaturalLess(left.projectRelativePath, right.projectRelativePath);
        if (left.subAssetKey != right.subAssetKey)
            return left.subAssetKey < right.subAssetKey;
        return left.assetId.ToString() < right.assetId.ToString(); });
    items.erase(
        std::unique(items.begin(), items.end(), [](const AssetBrowserItem& left, const AssetBrowserItem& right)
                    { return left.kind == right.kind && left.projectRelativePath == right.projectRelativePath && left.subAssetKey == right.subAssetKey; }),
        items.end());

    auto filtered = FilterAssetBrowserItems(items, options);
    if (options.foldersFirst)
    {
        std::stable_partition(filtered.begin(), filtered.end(),
            [](const AssetBrowserItem& item) { return item.kind == AssetBrowserItemKind::Folder; });
    }
    if (options.searchResultCap > 0u && options.searchScope != AssetBrowserSearchScope::CurrentFolder &&
        filtered.size() > options.searchResultCap)
    {
        filtered.resize(options.searchResultCap);
    }
    return filtered;
}

std::vector<AssetBrowserItem> FilterAssetBrowserItemsByExpandedFolders(
    std::vector<AssetBrowserItem> items,
    const std::string& baseFolder,
    const std::unordered_set<std::string>& expandedFolders)
{
    const auto base = NormalizeEditorProjectAssetPath(
        NormalizeAssetBrowserProjectRelativePath(baseFolder));
    if (base.empty())
        return items;

    const auto isVisible = [&base, &expandedFolders](const AssetBrowserItem& item) {
        const auto rawPath = item.kind == AssetBrowserItemKind::GeneratedSubAsset &&
                !item.sourceAssetPath.empty()
            ? item.sourceAssetPath
            : item.projectRelativePath;
        const auto path = NormalizeEditorProjectAssetPath(
            NormalizeAssetBrowserProjectRelativePath(rawPath));
        if (path.empty() || path == base)
            return true;
        std::string ancestor = base;
        while (true)
        {
            const auto remainder = path.size() > ancestor.size() &&
                    path.compare(0, ancestor.size(), ancestor) == 0 &&
                    path[ancestor.size()] == '/'
                ? path.substr(ancestor.size() + 1u)
                : std::string{};
            if (remainder.empty())
                return false;
            const auto slash = remainder.find('/');
            if (slash == std::string::npos)
                return true;
            ancestor += "/" + remainder.substr(0, slash);
            if (expandedFolders.find(ancestor) == expandedFolders.end())
                return false;
        }
    };

    std::vector<AssetBrowserItem> visible;
    visible.reserve(items.size());
    for (auto& item : items)
        if (isVisible(item))
            visible.push_back(std::move(item));
    return visible;
}

namespace
{
std::string NormalizeAssetBrowserMountPath(const std::filesystem::path& path)
{
    auto text = path.generic_string();
    std::replace(text.begin(), text.end(), '\\', '/');
    return std::filesystem::path(text).lexically_normal().generic_string();
}
}

bool IsAssetBrowserPackageRoot(const EditorAssetRoot& root)
{
    if (!root.readOnly || root.mountPath.empty())
        return false;
    const auto mount = NormalizeAssetBrowserMountPath(root.mountPath);
    if (mount == "Assets/Engine/Shaders")
        return false;
    return root.identityNamespace.rfind("nullus-engine-asset:", 0) != 0;
}

std::vector<EditorAssetRoot> FilterAssetBrowserPackageRoots(
    const std::vector<EditorAssetRoot>& roots,
    const std::unordered_set<std::string>& hiddenPackages)
{
    std::vector<EditorAssetRoot> visible;
    for (const auto& root : roots)
    {
        if (!IsAssetBrowserPackageRoot(root))
            continue;
        const auto mount = NormalizeAssetBrowserMountPath(root.mountPath);
        if (hiddenPackages.find(mount) != hiddenPackages.end())
            continue;
        visible.push_back(root);
    }
    return visible;
}

std::vector<std::string> ListAssetBrowserPackageIds(
    const std::filesystem::path& projectRoot)
{
    std::vector<std::string> ids;
    for (const auto& root : MakeProjectEditorAssetRoots(projectRoot))
    {
        if (!IsAssetBrowserPackageRoot(root))
            continue;
        const auto mount = NormalizeAssetBrowserMountPath(root.mountPath);
        if (!mount.empty() && std::find(ids.begin(), ids.end(), mount) == ids.end())
            ids.push_back(mount);
    }
    return ids;
}

std::vector<AssetBrowserItem> BuildPackageAssetItems(
    const std::filesystem::path& projectRoot,
    const AssetBrowserBuildOptions& options)
{
    NLS_PROFILE_NAMED_SCOPE("AssetBrowserPresentation::BuildPackageAssetItems");
    std::vector<AssetBrowserItem> items;
    for (const auto& root : FilterAssetBrowserPackageRoots(
             MakeProjectEditorAssetRoots(projectRoot), options.hiddenPackages))
    {
        if (root.path.empty() ||
            !NLS::Core::FilesystemQuery::IsDirectory(root.path).value)
        {
            continue;
        }

        const auto mountItem = [&](AssetBrowserItem& item, const std::filesystem::path& absolutePath) {
            std::error_code relativeError;
            const auto relative = std::filesystem::relative(absolutePath, root.path, relativeError);
            if (relativeError)
                return;
            const auto mounted = NormalizeEditorAssetPath(
                root.mountPath.empty() ? relative : (root.mountPath / relative).lexically_normal());
            if (mounted.empty())
                return;
            item.projectRelativePath = mounted;
            item.sourceAssetPath = mounted;
            item.dragResourcePath = mounted;
            item.selectionResourcePath = mounted;
            item.generatedReadOnly = true;
            items.push_back(std::move(item));
        };

        std::error_code iterationError;
        for (std::filesystem::recursive_directory_iterator iterator(
                 root.path,
                 std::filesystem::directory_options::skip_permission_denied,
                 iterationError),
             end;
             !iterationError && iterator != end;
             iterator.increment(iterationError))
        {
            const auto path = iterator->path();
            std::error_code entryError;
            if (iterator->is_directory(entryError))
            {
                const auto folderName = path.filename().generic_string();
                if (folderName == "Library" || (!folderName.empty() && folderName.front() == '.'))
                {
                    iterator.disable_recursion_pending();
                    continue;
                }
                if (!entryError)
                {
                    auto folderItem = MakeFolderItem(root.path, path);
                    mountItem(folderItem, path);
                }
                continue;
            }
            if (entryError || IsHiddenAssetBrowserFile(path))
                continue;
            auto item = MakeSourceAssetItem(
                root.path,
                path,
                nullptr,
                options.loadSourceAssetMetadataWithoutDatabase);
            mountItem(item, path);
        }
    }

    std::sort(
        items.begin(),
        items.end(),
        [](const AssetBrowserItem& left, const AssetBrowserItem& right) {
            if (left.kind != right.kind)
                return left.kind == AssetBrowserItemKind::Folder;
            return left.projectRelativePath < right.projectRelativePath;
        });
    return FilterAssetBrowserItems(items, options);
}

std::vector<AssetBrowserItem> FilterAssetBrowserItems(
    const std::vector<AssetBrowserItem>& items,
    const AssetBrowserBuildOptions& options)
{
    std::vector<AssetBrowserItem> filtered;
    filtered.reserve(items.size());
    for (const auto& item : items)
    {
        if (!options.includeGeneratedSubAssets &&
            item.kind == AssetBrowserItemKind::GeneratedSubAsset)
        {
            continue;
        }

        if (MatchesAssetBrowserBuildOptions(item, options))
            filtered.push_back(item);
    }
    if (!options.twoColumnLayout && !options.selectedFolder.empty() &&
        !AssetBrowserSearchQueryIsActive(options))
    {
        return FilterAssetBrowserItemsByExpandedFolders(
            std::move(filtered), options.selectedFolder, options.expandedFolders);
    }
    return filtered;
}

std::vector<std::string> SelectAssetBrowserThumbnailTextureEvictionCandidates(
    const std::vector<std::string>& lruKeys,
    const std::unordered_set<std::string>& usedThisFrame,
    const size_t maxResidentTextures)
{
    std::vector<std::string> evictions;
    if (lruKeys.size() <= maxResidentTextures)
        return evictions;

    size_t residentAfterEviction = lruKeys.size();
    for (const auto& key : lruKeys)
    {
        if (residentAfterEviction <= maxResidentTextures)
            break;
        if (usedThisFrame.find(key) != usedThisFrame.end())
            continue;

        evictions.push_back(key);
        --residentAfterEviction;
    }
    return evictions;
}

void PruneAssetBrowserThumbnailTextureQueue(
    std::vector<std::string>& queue, std::unordered_set<std::string>& queued,
    const std::unordered_set<std::string>& decoding,
    const std::function<bool(const std::string&)>& requested)
{
    std::erase_if(queue, [&](const auto& key)
                  {
        if (decoding.contains(key) || !queued.contains(key))
            return true;
        if (requested(key))
            return false;
        queued.erase(key);
        return true; });
}

std::vector<std::string> SelectAssetBrowserThumbnailTextureDecodeCandidates(
    const std::vector<std::string>& queuedKeys,
    const std::function<bool(const std::string&)>& isResidentKey,
    const std::unordered_set<std::string>& decodingKeys,
    const size_t maxDecodes)
{
    std::vector<std::string> candidates;
    if (maxDecodes == 0u)
        return candidates;

    std::unordered_set<std::string> selected;
    for (const auto& key : queuedKeys)
    {
        if (key.empty() ||
            isResidentKey(key) ||
            decodingKeys.find(key) != decodingKeys.end() ||
            selected.find(key) != selected.end())
        {
            continue;
        }

        candidates.push_back(key);
        selected.insert(key);
        if (candidates.size() >= maxDecodes)
            break;
    }
    return candidates;
}

size_t AssetBrowserThumbnailTextureDecodeStartBudget(
    const size_t inFlightDecodes,
    const size_t maxInFlightDecodes)
{
    return inFlightDecodes >= maxInFlightDecodes
        ? 0u
        : maxInFlightDecodes - inFlightDecodes;
}

bool IsAssetBrowserCachedThumbnailTextureSizeAllowed(
    const uint32_t width,
    const uint32_t height,
    const uint32_t maxDimension)
{
    return width > 0u &&
        height > 0u &&
        maxDimension > 0u &&
        width <= maxDimension &&
        height <= maxDimension;
}

std::vector<std::string> PlanAssetBrowserThumbnailEvictions(
    const std::list<std::string>& standalone, const size_t capacity, const size_t budget,
    const std::function<bool(const std::string&)>& pinned)
{
    if (!budget || standalone.size() <= capacity)
        return {};
    const auto count = (std::min)(budget, standalone.size() - capacity);
    std::vector<std::string> keys;
    keys.reserve(count);
    for (const auto& key : standalone)
    {
        if (pinned(key))
            continue;
        keys.push_back(key);
        if (keys.size() == count)
            break;
    }
    return keys;
}

AssetBrowserThumbnailTextureFrameReleasePlan PlanAssetBrowserThumbnailTextureFullClear(
    const std::vector<std::string>& residentKeys,
    const std::unordered_set<std::string>& usedThisFrame,
    const std::unordered_set<std::string>& pendingRelease)
{
    AssetBrowserThumbnailTextureFrameReleasePlan plan;
    plan.usedThisFrame = usedThisFrame;
    plan.pendingRelease = pendingRelease;
    for (const auto& key : residentKeys)
    {
        if (key.empty())
            continue;
        if (usedThisFrame.find(key) != usedThisFrame.end())
        {
            plan.pendingRelease.insert(key);
            continue;
        }
        plan.releaseNow.push_back(key);
    }
    std::sort(plan.releaseNow.begin(), plan.releaseNow.end());
    return plan;
}

std::vector<AssetBrowserItem> SelectAssetBrowserThumbnailGenerationItems(
    const std::vector<AssetBrowserItem>& visibleItems,
    const bool visibleItemsKnown,
    const std::vector<AssetBrowserItem>& prefetchItems)
{
    if (!visibleItemsKnown)
        return {};

    std::vector<AssetBrowserItem> items;
    items.reserve(visibleItems.size() + prefetchItems.size());
    std::unordered_set<std::string> selectedKeys;
    for (const auto* rows : {&visibleItems, &prefetchItems})
    {
        for (const auto& item : *rows)
        {
            if (CanGenerateAssetBrowserThumbnail(item) && selectedKeys.insert(BuildAssetBrowserThumbnailItemKey(item, 0u)).second)
                items.push_back(item);
        }
    }
    return items;
}

AssetBrowserItemType AssetBrowserItemTypeForArtifact(
    const NLS::Core::ArtifactType artifactType,
    const std::string& sourceAssetPath)
{
    if (artifactType != NLS::Core::ArtifactType::Unknown)
        return TypeFromArtifactType(artifactType);
    return TypeFromExtension(std::filesystem::path(sourceAssetPath));
}

bool CanGenerateAssetBrowserThumbnail(const AssetBrowserItem& item)
{
    if (item.kind == AssetBrowserItemKind::Folder || item.projectRelativePath.empty())
        return false;

    const auto extension = Lower(std::filesystem::path(item.sourceAssetPath).extension().generic_string());
    if (extension == ".index" || extension == ".vfx")
        return false;
    using NLS::Core::ArtifactType;
    if (item.artifactType == ArtifactType::AnimationClip || item.artifactType == ArtifactType::AnimationGraph || item.artifactType == ArtifactType::Shader || item.artifactType == ArtifactType::Scene)
        return false;

    switch (item.type)
    {
        case AssetBrowserItemType::Scene:
        case AssetBrowserItemType::Script:
        case AssetBrowserItemType::Shader:
            return false;
        case AssetBrowserItemType::Texture:
        case AssetBrowserItemType::Material:
        case AssetBrowserItemType::Model:
        case AssetBrowserItemType::Mesh:
        case AssetBrowserItemType::Prefab:
        case AssetBrowserItemType::Audio:
            return true;
        default:
            break;
    }
    return EditorScriptHost::Get().FindStaticPreviewProvider(item.sourceAssetPath, item.artifactType) != nullptr;
}

std::vector<AssetBrowserBreadcrumbSegment> BuildAssetBrowserBreadcrumb(const std::string& selectedFolder)
{
    std::vector<AssetBrowserBreadcrumbSegment> segments;
    const auto normalized = NormalizeAssetBrowserProjectRelativePath(selectedFolder);
    std::string current;
    size_t offset = 0u;
    while (offset <= normalized.size())
    {
        const auto separator = normalized.find('/', offset);
        const auto end = separator == std::string::npos ? normalized.size() : separator;
        const auto length = end - offset;
        if (length > 0u)
        {
            const auto part = std::string_view(normalized).substr(offset, length);
            if (!current.empty())
                current += '/';
            current.append(part.data(), part.size());
            segments.push_back({
                std::string(part),
                NormalizeAssetBrowserProjectRelativePath(current)
            });
        }

        if (separator == std::string::npos)
            break;
        offset = separator + 1u;
    }

    if (segments.empty())
        segments.push_back({"Assets", "Assets"});
    return segments;
}

AssetBrowserFolderSelection ResolveAssetBrowserFolderSelection(
    const std::filesystem::path& projectRootOrAssetsRoot,
    const std::string& requestedFolder)
{
    const auto assetsRoot = ResolveAssetsRoot(projectRootOrAssetsRoot);
    if (!IsUsableAssetsRoot(assetsRoot))
    {
        return {
            "Assets",
            assetsRoot.lexically_normal(),
            false
        };
    }

    auto requested = AbsolutePathForProjectRelative(assetsRoot, requestedFolder);
    if (requested.empty())
        requested = assetsRoot;

    while (true)
    {
        std::error_code error;
        if (IsPhysicalDirectoryPath(requested) &&
            IsPhysicalPathInsideAssetsRoot(requested, assetsRoot))
        {
            return {
                ToProjectRelativePath(assetsRoot, requested),
                requested.lexically_normal(),
                true
            };
        }

        if (requested == assetsRoot || requested.empty())
            break;

        const auto parent = requested.parent_path();
        if (parent == requested)
            break;
        requested = parent;
    }

    return {
        "Assets",
        assetsRoot.lexically_normal(),
        IsPhysicalDirectoryPath(assetsRoot)
    };
}

bool CanMovePhysicalProjectAssetFileIntoFolder(
    const std::filesystem::path& assetsRoot,
    const std::filesystem::path& sourceFile,
    const std::filesystem::path& targetFolder)
{
    const auto normalizedAssetsRoot = NLS::Core::NormalizeAssetPath(assetsRoot);
    const auto normalizedSource = NLS::Core::NormalizeAssetPath(sourceFile);
    const auto normalizedTarget = NLS::Core::NormalizeAssetPath(targetFolder);
    return !normalizedAssetsRoot.empty() &&
        IsUsableAssetsRoot(normalizedAssetsRoot) &&
        IsPhysicalRegularFilePath(normalizedSource) &&
        IsPhysicalDirectoryPath(normalizedTarget) &&
        IsPhysicalPathInsideAssetsRoot(normalizedSource, normalizedAssetsRoot) &&
        IsPhysicalPathInsideAssetsRoot(normalizedTarget, normalizedAssetsRoot);
}

bool CanMovePhysicalProjectAssetFolderIntoFolder(
    const std::filesystem::path& assetsRoot,
    const std::filesystem::path& sourceFolder,
    const std::filesystem::path& targetFolder)
{
    const auto normalizedAssetsRoot = NLS::Core::NormalizeAssetPath(assetsRoot);
    const auto normalizedSource = NLS::Core::NormalizeAssetPath(sourceFolder);
    const auto normalizedTarget = NLS::Core::NormalizeAssetPath(targetFolder);
    if (normalizedAssetsRoot.empty() ||
        !IsUsableAssetsRoot(normalizedAssetsRoot) ||
        !IsPhysicalDirectoryPath(normalizedSource) ||
        !IsPhysicalDirectoryPath(normalizedTarget) ||
        !IsPhysicalPathInsideAssetsRoot(normalizedSource, normalizedAssetsRoot) ||
        !IsPhysicalPathInsideAssetsRoot(normalizedTarget, normalizedAssetsRoot))
    {
        return false;
    }

    return normalizedSource != normalizedTarget &&
        !IsPathInsideEditorAssetRoot(normalizedTarget, normalizedSource);
}

bool CanDropProjectBrowserItemIntoFolder(
    const std::filesystem::path& assetsRoot,
    const AssetBrowserItem& item,
    const std::filesystem::path& targetFolder,
    const bool copy)
{
    if (item.kind == AssetBrowserItemKind::GeneratedSubAsset || item.generatedReadOnly)
        return false;
    const auto source = AbsolutePathForProjectRelative(assetsRoot, item.projectRelativePath);
    if (source.empty() || source.filename().empty() || source.parent_path() == targetFolder.lexically_normal())
        return false;

    const bool folder = item.kind == AssetBrowserItemKind::Folder;
    const bool valid = folder ? CanMovePhysicalProjectAssetFolderIntoFolder(assetsRoot, source, targetFolder) : CanMovePhysicalProjectAssetFileIntoFolder(assetsRoot, source, targetFolder);
    if (!valid)
        return false;

    std::error_code error;
    if (std::filesystem::equivalent(source.parent_path(), targetFolder, error) || error)
        return false;
    if (copy)
        return !folder || (std::filesystem::is_empty(source, error) && !error);

    const auto destination = targetFolder / source.filename();
    return !std::filesystem::exists(destination, error) && !error && !std::filesystem::exists(Core::GetAssetMetaPath(destination), error) && !error;
}

std::optional<EditorAssetDragPayload> MakeAssetBrowserItemDragPayload(
    const AssetBrowserItem& item,
    const AssetDatabasePublishedState* database)
{
    if (item.kind == AssetBrowserItemKind::Folder || item.dragResourcePath.empty())
    {
        return std::nullopt;
    }

    // UI documents are valid source assets even before the asynchronous asset
    // import has produced a metadata AssetId. Their normalized project path is
    // already a stable reference and is sufficient for the Inspector picker.
    // Keep the stricter AssetId requirement for every other source/generated
    // asset so a path-only payload cannot accidentally represent an imported
    // sub-asset or a resource that needs database identity.
    auto assetId = item.assetId;
    // A Prefab can appear before its import record is published while its .meta
    // still supplies a stable drag identity.
    if (!assetId.IsValid() && item.kind == AssetBrowserItemKind::SourceAsset && item.type == AssetBrowserItemType::Prefab && !item.absolutePath.empty())
    {
        if (const auto meta = NLS::Core::AssetMeta::Load(
                NLS::Core::GetAssetMetaPath(item.absolutePath));
            meta.has_value() && meta->id.IsValid())
        {
            assetId = meta->id;
        }
    }

    const bool isUiDocumentSource = item.kind == AssetBrowserItemKind::SourceAsset && NLS::Core::InferAssetType(item.dragResourcePath) == NLS::Core::AssetType::VisualTreeAsset;
    if (!assetId.IsValid() && !isUiDocumentSource)
        return std::nullopt;

    if (database != nullptr && item.kind == AssetBrowserItemKind::GeneratedSubAsset && !NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(*database, item.dragResourcePath))
    {
        return std::nullopt;
    }

    auto subAssetKey = item.subAssetKey;
    auto artifactType = item.artifactType;
    if (item.kind == AssetBrowserItemKind::SourceAsset)
    {
        const bool isUiDocument = NLS::Core::InferAssetType(item.dragResourcePath) == NLS::Core::AssetType::VisualTreeAsset;
        const bool isFont = NLS::Core::InferAssetType(item.dragResourcePath) == NLS::Core::AssetType::Font;
        if (subAssetKey.empty())
        {
            const auto stem = std::filesystem::path(item.dragResourcePath).stem().generic_string();
            if (isUiDocument && !stem.empty())
                subAssetKey = "ui-document:" + stem;
            else if (isFont && !stem.empty())
                subAssetKey = "font:" + stem;
            else
                subAssetKey = DefaultDragSubAssetKeyForSourceAsset(item.type, item.dragResourcePath);
        }
        if (artifactType == NLS::Core::ArtifactType::Unknown)
        {
            artifactType = isUiDocument ? NLS::Core::ArtifactType::VisualTreeAsset : (isFont ? NLS::Core::ArtifactType::Font : DefaultDragArtifactTypeForSourceAssetType(item.type));
        }
    }
    const bool scriptAsset = IsScriptAssetPath(item.dragResourcePath);
    if (subAssetKey.empty() || (!scriptAsset && artifactType == NLS::Core::ArtifactType::Unknown))
        return std::nullopt;
    if (!CanStoreEditorAssetDragPayload(item.dragResourcePath, assetId, subAssetKey))
        return std::nullopt;

    const bool generatedModelPrefab = item.kind == AssetBrowserItemKind::GeneratedSubAsset && artifactType == NLS::Core::ArtifactType::Prefab;
    // "Imported" means a published artifact exists for this path, not that the source asset
    // carries a sub-asset key: a .prefab source has none, yet its artifact is what the drop needs.
    // Reading only the source key sent every source Prefab down the pending-import branch, so
    // dropping it on the Hierarchy silently created nothing.
    // The artifact type alone cannot answer this: the fallback below derives it from the file
    // extension, so an unimported .prefab would still look ready. The database's artifact path is
    // the actual evidence that an import has published something.
    const bool imported = item.kind == AssetBrowserItemKind::GeneratedSubAsset || !item.subAssetKey.empty() || !item.artifactPath.empty();
    return MakeEditorAssetDragPayload(
        item.dragResourcePath,
        assetId,
        subAssetKey,
        artifactType,
        generatedModelPrefab,
        imported,
        item.kind == AssetBrowserItemKind::GeneratedSubAsset);
}

bool ShouldUseEditorAssetDragPayload(const AssetBrowserItem& item)
{
    if (item.kind != AssetBrowserItemKind::SourceAsset)
        return false;

    if (item.type == AssetBrowserItemType::Model || item.type == AssetBrowserItemType::Prefab || item.type == AssetBrowserItemType::Material || item.type == AssetBrowserItemType::Texture || item.type == AssetBrowserItemType::Shader)
    {
        return true;
    }

    if (item.type == AssetBrowserItemType::Script && IsScriptAssetPath(item.dragResourcePath))
    {
        return true;
    }

    return NLS::Core::InferAssetType(item.dragResourcePath) == NLS::Core::AssetType::VisualTreeAsset;
}

void SetObjectReferencePickerAssetRoots(std::vector<EditorAssetRoot> roots)
{
    g_objectReferencePickerAssetRoots = std::move(roots);
}

std::vector<EditorAssetRoot> GetObjectReferencePickerAssetRoots()
{
    return g_objectReferencePickerAssetRoots;
}

void SetObjectReferencePickerEntries(std::vector<ObjectReferencePickerEntry> entries)
{
    g_objectReferencePickerEntries = std::move(entries);
    g_objectReferencePickerEntriesDirty = false;
    ++g_objectReferencePickerEntriesRevision;
}

void SetObjectReferencePickerEntriesProvider(ObjectReferencePickerEntriesProvider provider)
{
    g_objectReferencePickerEntriesProvider = std::move(provider);
    g_objectReferencePickerEntriesDirty = static_cast<bool>(g_objectReferencePickerEntriesProvider);
    ++g_objectReferencePickerEntriesRevision;
}

void MarkObjectReferencePickerEntriesDirty()
{
    g_objectReferencePickerEntriesDirty = true;
    g_objectReferencePickerEntries.clear();
    ++g_objectReferencePickerEntriesRevision;
}

uint64_t GetObjectReferencePickerEntriesRevision()
{
    return g_objectReferencePickerEntriesRevision;
}

bool ShouldDeferObjectReferencePickerEntriesRefresh()
{
    return g_objectReferencePickerEntriesDirty &&
        static_cast<bool>(g_objectReferencePickerEntriesProvider);
}

std::vector<ObjectReferencePickerEntry> AppendObjectReferencePickerEntriesFromAssetRoots(
    std::vector<ObjectReferencePickerEntry> entries)
{
    // UI documents are authoring sources. They must stay selectable while the
    // importer has not published an artifact yet, so the mounted asset roots are
    // scanned and merged without duplicating what the database already offered.
    const auto diskEntries =
        BuildObjectReferencePickerEntriesFromAssetRoots(g_objectReferencePickerAssetRoots);
    if (diskEntries.empty())
        return entries;

    std::unordered_set<std::string> knownEntries;
    knownEntries.reserve(entries.size() + diskEntries.size());
    for (const auto& entry : entries)
        knownEntries.insert(MakeObjectReferencePickerEntryKey(entry));

    for (auto entry : diskEntries)
    {
        if (!knownEntries.insert(MakeObjectReferencePickerEntryKey(entry)).second)
            continue;
        entries.push_back(std::move(entry));
    }

    std::stable_sort(
        entries.begin(),
        entries.end(),
        [](const ObjectReferencePickerEntry& p_left, const ObjectReferencePickerEntry& p_right)
        {
            return p_left.displayName < p_right.displayName;
        });
    return entries;
}

void AppendObjectReferencePickerAuthoringDocuments()
{
    g_objectReferencePickerEntries =
        AppendObjectReferencePickerEntriesFromAssetRoots(std::move(g_objectReferencePickerEntries));
    ++g_objectReferencePickerEntriesRevision;
}

bool RefreshObjectReferencePickerEntries()
{
    if (!g_objectReferencePickerEntriesDirty)
        return true;

    // Without a database provider the mounted roots are still a usable
    // catalog, which keeps UI documents assignable in builds whose asset
    // browser has not published a snapshot yet.
    if (!g_objectReferencePickerEntriesProvider)
    {
        auto entries = AppendObjectReferencePickerEntriesFromAssetRoots({});
        if (entries.empty())
            return false;
        SetObjectReferencePickerEntries(std::move(entries));
        return true;
    }

    SetObjectReferencePickerEntries(AppendObjectReferencePickerEntriesFromAssetRoots(g_objectReferencePickerEntriesProvider()));
    return true;
}

const std::vector<ObjectReferencePickerEntry>& GetObjectReferencePickerEntries()
{
    return g_objectReferencePickerEntries;
}

std::vector<AssetBrowserSubAssetEntry> BuildAssetBrowserSubAssetEntries(
    const AssetDatabasePublishedState& database,
    const std::string& sourceAssetPath)
{
    std::vector<AssetBrowserSubAssetEntry> entries;
    if (!NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(database, sourceAssetPath))
        return entries;

    const auto records = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath(database, sourceAssetPath);
    for (const auto& record : records)
    {
        if (!IsInspectorReferenceableSubAsset(record.artifactType) || record.subAssetKey.empty())
            continue;

        const auto displayName = ReadArtifactDisplayName(record);
        entries.push_back({
            displayName.has_value() && !displayName->empty()
                ? *displayName
                : MakeSubAssetDisplayName(record.subAssetKey),
            record.assetPath,
            record.subAssetKey,
            record.assetPath,
            record.assetId,
            record.artifactType,
            true
        });
    }

    std::stable_sort(
        entries.begin(),
        entries.end(),
        [](const AssetBrowserSubAssetEntry& p_left, const AssetBrowserSubAssetEntry& p_right)
        {
            if (p_left.artifactType != p_right.artifactType)
                return p_left.artifactType < p_right.artifactType;
            return p_left.subAssetKey < p_right.subAssetKey;
        });
    return entries;
}

std::vector<ObjectReferencePickerEntry> BuildObjectReferencePickerEntriesFromSnapshots(
    const std::vector<ObjectReferencePickerAssetSnapshot>& snapshots)
{
    std::vector<ObjectReferencePickerEntry> entries;
    auto appendSnapshotEntries = [&entries](const ObjectReferencePickerAssetSnapshot& snapshot)
    {
        for (const auto& subAsset : snapshot.subAssets)
        {
            if ((!IsInspectorReferenceableSubAsset(subAsset.artifactType) &&
                    !IsInspectorSceneAsset(subAsset.artifactType)) ||
                subAsset.subAssetKey.empty())
            {
                continue;
            }

            if (!CanStoreEditorAssetDragPayload(
                    snapshot.sourceAssetPath,
                    snapshot.assetId,
                    subAsset.subAssetKey))
            {
                continue;
            }

            entries.push_back({
                snapshot.sourceAssetPath + " / " +
                (!subAsset.displayName.empty() ? subAsset.displayName : subAsset.subAssetKey),
                MakeEditorAssetDragPayload(
                    snapshot.sourceAssetPath,
                    snapshot.assetId,
                    subAsset.subAssetKey,
                    subAsset.artifactType,
                    false,
                    true,
                    true)
            });
        }
    };

    for (const auto& snapshot : snapshots)
        appendSnapshotEntries(snapshot);

    std::stable_sort(
        entries.begin(),
        entries.end(),
        [](const ObjectReferencePickerEntry& p_left, const ObjectReferencePickerEntry& p_right)
        {
            return p_left.displayName < p_right.displayName;
        });
    std::unordered_set<std::string> identities;
    identities.reserve(entries.size());
    std::erase_if(entries, [&](const auto& entry)
                  { return !identities.insert(MakeObjectReferencePickerEntryKey(entry)).second; });
    return entries;
}

std::vector<ObjectReferencePickerEntry> BuildObjectReferencePickerEntries(
    const AssetDatabasePublishedState& database)
{
    if (!database.snapshotIndex)
        return {};

    auto entries = BuildObjectReferencePickerEntriesFromSnapshots(database.snapshotIndex->assets);
    std::unordered_set<std::string> stale;
    for (const auto& snapshot : database.snapshotIndex->assets)
    {
        if (!AssetDatabase::IsArtifactManifestCurrentForAssetPath(database, snapshot.sourceAssetPath))
            stale.insert(snapshot.sourceAssetPath);
    }
    std::erase_if(entries, [&](const auto& entry)
                  { return stale.contains(entry.payload.assetPath); });
    return entries;
}

std::vector<ObjectReferencePickerEntry> BuildObjectReferencePickerEntriesFromAssetRoots(
    const std::vector<EditorAssetRoot>& roots)
{
    std::vector<ObjectReferencePickerEntry> entries;
    for (const auto& root : roots)
    {
        if (root.path.empty() || root.mountPath.empty())
            continue;

        std::error_code rootError;
        if (!NLS::Core::FilesystemQuery::IsDirectory(root.path).value)
            continue;

        std::error_code iterationError;
        for (std::filesystem::recursive_directory_iterator iterator(
                 root.path,
                 std::filesystem::directory_options::skip_permission_denied,
                 iterationError),
             end;
             !iterationError && iterator != end;
             iterator.increment(iterationError))
        {
            const auto path = iterator->path();
            std::error_code entryError;
            if (iterator->is_directory(entryError))
            {
                // Generated data and tool folders never contain authoring
                // documents, so the scan stops at them.
                const auto folderName = path.filename().generic_string();
                if (folderName == "Library" || (!folderName.empty() && folderName.front() == '.'))
                    iterator.disable_recursion_pending();
                continue;
            }
            if (entryError)
                continue;
            if (NLS::Core::InferAssetType(path) != NLS::Core::AssetType::VisualTreeAsset)
                continue;

            std::error_code relativeError;
            const auto relative = std::filesystem::relative(path, root.path, relativeError);
            if (relativeError)
                continue;
            const auto mountedPath = NormalizeEditorProjectAssetPath(root.mountPath / relative);
            if (mountedPath.empty())
                continue;

            const auto stem = path.stem().generic_string();
            if (stem.empty())
                continue;
            const auto subAssetKey = "ui-document:" + stem;
            if (!CanStoreEditorAssetDragPayload(
                    mountedPath,
                    NLS::Core::AssetId {},
                    subAssetKey))
            {
                continue;
            }

            // The .meta identity is optional: a document that has never been
            // imported still assigns by resource path, and the reference
            // upgrades to the stable AssetId as soon as import publishes one.
            NLS::Core::AssetId assetId {};
            if (const auto meta = NLS::Core::AssetMeta::Load(
                    NLS::Core::GetAssetMetaPath(path)))
            {
                assetId = meta->id;
            }

            entries.push_back({
                mountedPath + " / " + subAssetKey,
                MakeEditorAssetDragPayload(
                    mountedPath,
                    assetId,
                    subAssetKey,
                    NLS::Core::ArtifactType::VisualTreeAsset,
                    false,
                    false,
                    false)
            });
        }
    }

    std::stable_sort(
        entries.begin(),
        entries.end(),
        [](const ObjectReferencePickerEntry& p_left, const ObjectReferencePickerEntry& p_right)
        {
            return p_left.displayName < p_right.displayName;
        });
    entries.erase(
        std::unique(
            entries.begin(),
            entries.end(),
            [](const ObjectReferencePickerEntry& p_left, const ObjectReferencePickerEntry& p_right)
            {
                return p_left.displayName == p_right.displayName;
            }),
        entries.end());
    return entries;
}

AssetWatcherStartupReport BuildAssetWatcherStartupReport(
    const std::filesystem::path& engineAssetsPath,
    const bool engineWatcherStarted,
    const std::filesystem::path& projectAssetsPath,
    const bool projectWatcherStarted)
{
    AssetWatcherStartupReport report;
    if (!engineWatcherStarted)
    {
        report.diagnostics.push_back({
            NLS::Core::AssetDiagnosticSeverity::Error,
            "asset-watcher-start-failed",
            {},
            engineAssetsPath,
            "Engine asset watcher could not be started."
        });
    }
    if (!projectWatcherStarted)
    {
        report.diagnostics.push_back({
            NLS::Core::AssetDiagnosticSeverity::Error,
            "asset-watcher-start-failed",
            {},
            projectAssetsPath,
            "Project asset watcher could not be started."
        });
    }
    report.succeeded = report.diagnostics.empty();
    return report;
}
std::vector<std::string> ParseAssetBrowserLabels(std::string_view joined)
{
    std::vector<std::string> labels;
    const auto addToken = [&labels](std::string_view token) {
        const auto first = token.find_first_not_of(" \t\r\n");
        if (first == std::string_view::npos)
            return;
        const auto last = token.find_last_not_of(" \t\r\n");
        const std::string label(token.substr(first, last - first + 1));
        for (const auto& existing : labels)
        {
            if (existing.size() != label.size())
                continue;
            bool equal = true;
            for (size_t i = 0; i < label.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(existing[i])) !=
                    std::tolower(static_cast<unsigned char>(label[i])))
                {
                    equal = false;
                    break;
                }
            }
            if (equal)
                return;
        }
        labels.push_back(label);
    };

    size_t begin = 0;
    while (begin <= joined.size())
    {
        const auto separator = joined.find(';', begin);
        addToken(joined.substr(begin, separator == std::string_view::npos
            ? std::string_view::npos
            : separator - begin));
        if (separator == std::string_view::npos)
            break;
        begin = separator + 1;
    }
    return labels;
}

std::string JoinAssetBrowserLabels(const std::vector<std::string>& labels)
{
    std::string joined;
    for (const auto& label : labels)
    {
        if (!joined.empty())
            joined += ';';
        joined += label;
    }
    return joined;
}

std::vector<std::string> ReadAssetBrowserLabels(
    const std::map<std::string, std::string>& settings)
{
    std::vector<std::string> labels;
    const auto appendFrom = [&labels](const std::map<std::string, std::string>& source, std::string_view key) {
        const auto found = source.find(std::string(key));
        if (found == source.end())
            return;
        for (const auto& label : ParseAssetBrowserLabels(found->second))
        {
            bool duplicate = false;
            for (const auto& existing : labels)
            {
                if (existing.size() != label.size())
                    continue;
                bool equal = true;
                for (size_t i = 0; i < label.size(); ++i)
                {
                    if (std::tolower(static_cast<unsigned char>(existing[i])) !=
                        std::tolower(static_cast<unsigned char>(label[i])))
                    {
                        equal = false;
                        break;
                    }
                }
                if (equal)
                {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
                labels.push_back(label);
        }
    };
    appendFrom(settings, kAssetBrowserLabelsKey);
    appendFrom(settings, kAssetBrowserLegacyLabelsKey);
    return labels;
}

bool AssetBrowserItemMatchesImportLogFilter(const AssetBrowserItem& item, int importLogFilter)
{
    if (importLogFilter == 0)
        return true;
    bool hasWarning = item.importHasWarning;
    bool hasError = item.importHasError;
    if (!hasWarning && !hasError)
    {
        hasWarning = item.importSeverity == 1;
        hasError = item.importSeverity >= 2;
    }
    switch (importLogFilter)
    {
    case 1:
        return hasWarning;
    case 2:
        return hasError;
    case 3:
        return hasWarning || hasError;
    default:
        return true;
    }
}

bool AssetBrowserPathMatchesGlob(std::string_view path, std::string_view pattern)
{
    const auto lowerChar = [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    };
    const auto splitSegments = [](std::string_view text) {
        std::vector<std::string_view> segments;
        size_t begin = 0;
        while (begin <= text.size())
        {
            const auto separator = text.find('/', begin);
            segments.push_back(text.substr(begin, separator == std::string_view::npos
                ? std::string_view::npos
                : separator - begin));
            if (separator == std::string_view::npos)
                break;
            begin = separator + 1;
        }
        return segments;
    };
    const auto segmentMatches = [&lowerChar](std::string_view value, std::string_view patternPart) {
        size_t vi = 0;
        size_t pi = 0;
        size_t star = std::string_view::npos;
        size_t starValue = 0;
        while (vi < value.size())
        {
            if (pi < patternPart.size() &&
                (patternPart[pi] == '?' || lowerChar(patternPart[pi]) == lowerChar(value[vi])))
            {
                ++vi;
                ++pi;
            }
            else if (pi < patternPart.size() && patternPart[pi] == '*')
            {
                star = pi++;
                starValue = vi;
            }
            else if (star != std::string_view::npos)
            {
                pi = star + 1;
                vi = ++starValue;
            }
            else
            {
                return false;
            }
        }
        while (pi < patternPart.size() && patternPart[pi] == '*')
            ++pi;
        return pi == patternPart.size();
    };

    const auto pathSegments = splitSegments(path);
    const auto patternSegments = splitSegments(pattern);
    const std::function<bool(size_t, size_t)> matchesFrom =
        [&](size_t pathIndex, size_t patternIndex) -> bool {
        while (patternIndex < patternSegments.size())
        {
            const auto part = patternSegments[patternIndex];
            if (part == "**")
            {
                for (size_t skip = pathIndex; skip <= pathSegments.size(); ++skip)
                    if (matchesFrom(skip, patternIndex + 1))
                        return true;
                return false;
            }
            if (pathIndex >= pathSegments.size() ||
                !segmentMatches(pathSegments[pathIndex], part))
                return false;
            ++pathIndex;
            ++patternIndex;
        }
        return pathIndex == pathSegments.size();
    };
    return matchesFrom(0, 0);
}

std::unordered_set<std::string> BuildAssetBrowserReferencingSources(
    const AssetDatabasePublishedState& database,
    const std::string& target)
{
    std::unordered_set<std::string> referencing;
    if (!database.importedAssets)
        return referencing;

    const auto normalizeSource = [](const std::string& path) {
        return NormalizeEditorProjectAssetPath(
            NormalizeAssetBrowserProjectRelativePath(path));
    };

    std::string targetPath = target.substr(0, target.find('#'));
    NLS::Core::AssetId targetId;
    if (const auto parsedTarget = NLS::Guid::TryParse(targetPath))
        targetId = NLS::Core::AssetId(*parsedTarget);
    if (!targetId.IsValid())
    {
        const auto normalizedTarget = normalizeSource(targetPath);
        for (const auto& [assetId, published] : *database.importedAssets)
        {
            if (normalizeSource(published.manifest.sourcePath) == normalizedTarget)
            {
                targetId = assetId;
                break;
            }
        }
    }
    if (!targetId.IsValid())
        return referencing;

    const auto recordsReferenceTarget =
        [&targetId](const std::vector<NLS::Core::AssetDependencyRecord>& records) {
            for (const auto& record : records)
            {
                if (!NLS::Core::IsAssetDependencyReferenceKind(record.kind))
                    continue;
                const auto parsedDependency = NLS::Guid::TryParse(record.value);
                if (parsedDependency.has_value() &&
                    NLS::Core::AssetId(*parsedDependency) == targetId)
                    return true;
            }
            return false;
        };

    for (const auto& [sourceId, published] : *database.importedAssets)
    {
        if (sourceId == targetId)
            continue;
        bool references = recordsReferenceTarget(published.manifest.dependencies);
        for (const auto& subAsset : published.manifest.subAssets)
        {
            if (references)
                break;
            if (subAsset.dependencies.has_value())
                references = recordsReferenceTarget(*subAsset.dependencies);
        }
        if (references)
        {
            const auto normalized = normalizeSource(published.manifest.sourcePath);
            if (!normalized.empty())
                referencing.insert(normalized);
        }
    }
    return referencing;
}

std::map<std::string, std::string> ParseAssetBrowserGitStatus(std::string_view porcelain)
{
    std::map<std::string, std::string> statusByPath;
    const auto unquotePath = [](std::string_view raw) {
        std::string path(raw);
        if (path.size() >= 2u && path.front() == '"' && path.back() == '"')
        {
            std::string unquoted;
            for (size_t i = 1; i + 1u < path.size(); ++i)
            {
                if (path[i] == '\\' && i + 2u < path.size())
                {
                    unquoted += path[i + 1u];
                    ++i;
                    continue;
                }
                unquoted += path[i];
            }
            path = std::move(unquoted);
        }
        std::replace(path.begin(), path.end(), '\\', '/');
        if (path.starts_with("./"))
            path.erase(0, 2u);
        return path;
    };

    size_t begin = 0;
    while (begin < porcelain.size())
    {
        const auto lineEnd = porcelain.find('\n', begin);
        const auto line = porcelain.substr(
            begin,
            lineEnd == std::string_view::npos ? std::string_view::npos : lineEnd - begin);
        begin = lineEnd == std::string_view::npos ? porcelain.size() : lineEnd + 1u;
        if (line.size() < 4u || line[2] != ' ')
            continue;
        const std::string xy(line.substr(0, 2));
        std::string_view pathText = line.substr(3);
        // Rename/copy entries report "orig -> new"; the new path is current.
        const auto arrow = pathText.find(" -> ");
        if (arrow != std::string_view::npos)
            pathText = pathText.substr(arrow + 4u);
        auto path = unquotePath(pathText);
        if (!path.empty())
            statusByPath[std::move(path)] = xy;
    }
    return statusByPath;
}

std::string AssetBrowserVcsBadge(const std::string_view xy)
{
    const auto has = [&xy](char code) { return xy.find(code) != std::string_view::npos; };
    if (has('?'))
        return "?";
    if (has('U') || has('!'))
        return "!";
    if (has('D'))
        return "D";
    if (has('R'))
        return "R";
    if (has('A'))
        return "A";
    if (has('M'))
        return "M";
    return {};
}

}
