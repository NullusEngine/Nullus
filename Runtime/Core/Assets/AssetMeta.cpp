#include "Assets/AssetMeta.h"

#include "Core/Filesystem/FileSystem.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/AssetTypeRegistry.h"
#include "Core/Modules/ExtensionRequests.h"
#include "Core/ServiceLocator.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <string_view>

namespace
{
constexpr const char* kGuidKey = "GUID";
constexpr const char* kImporterIdKey = "IMPORTER_ID";
constexpr const char* kImporterVersionKey = "IMPORTER_VERSION";
constexpr const char* kAssetTypeKey = "ASSET_TYPE";
constexpr const char* kAssetTypeIdKey = "ASSET_TYPE_ID";

std::string Trim(std::string value)
{
    auto begin = value.begin();
    while (begin != value.end() && std::isspace(static_cast<unsigned char>(*begin)))
        ++begin;

    auto end = value.end();
    while (end != begin && std::isspace(static_cast<unsigned char>(*(end - 1))))
        --end;

    return std::string(begin, end);
}

std::string ToLower(std::string value)
{
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const unsigned char character)
        {
            return static_cast<char>(std::tolower(character));
        });
    return value;
}

}

namespace NLS::Core
{
std::string ComputeModelImportSettingsFingerprint(const AssetMeta& meta)
{
    std::string value=meta.id.ToString()+"\n"+meta.importerId+"\n"+std::to_string(meta.importerVersion)+"\n"+std::to_string(static_cast<int>(meta.assetType));
    for(const auto& [key,setting]:meta.settings)
        if(!key.starts_with("DISTANCE_FIELD_") && key!="NULLUS_IMPORTER_DIRTY")value+="\n"+std::to_string(key.size())+":"+key+"="+std::to_string(setting.size())+":"+setting;
    return "model-import:"+ToHexString(ComputeSha256(reinterpret_cast<const uint8_t*>(value.data()),value.size()));
}
const char* ToString(const AssetType type)
{
    if (const auto* descriptor = FindAssetTypeDescriptor(type))
        return descriptor->stableId.c_str();
    return "unknown";
}

AssetTypeId MakeAssetTypeId(const std::string_view text)
{
    std::string value(text);
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const unsigned char character)
        {
            return static_cast<char>(std::tolower(character));
        });
    return AssetTypeId(std::move(value));
}

AssetTypeId AssetTypeIdFor(const AssetType type)
{
    return MakeAssetTypeId(ToString(type));
}

AssetType AssetTypeFromString(const std::string& text)
{
    const auto lowered = ToLower(text);
    if (const auto* descriptor = FindAssetTypeDescriptor(std::string_view(lowered)))
        return descriptor->type;
    return AssetType::Unknown;
}

std::filesystem::path GetAssetMetaPath(const std::filesystem::path& assetPath)
{
    auto result = assetPath;
    result += ".meta";
    return result;
}

AssetType InferAssetType(const std::filesystem::path& assetPath)
{
    if (NLS::Core::ServiceLocator::Contains<NLS::Core::ExtensionRequests>())
        if (const auto importer=NLS::Core::ServiceLocator::Get<NLS::Core::ExtensionRequests>().ImporterFor(assetPath))
            return AssetTypeFromString(importer->options.at("assetType").get<std::string>());
    if (const auto* descriptor = FindAssetTypeDescriptor(assetPath))
        return descriptor->type;
    return AssetType::Unknown;
}

AssetTypeId InferAssetTypeId(const std::filesystem::path& assetPath)
{
    if (NLS::Core::ServiceLocator::Contains<NLS::Core::ExtensionRequests>())
        if (const auto importer = NLS::Core::ServiceLocator::Get<NLS::Core::ExtensionRequests>().ImporterFor(assetPath))
            return MakeAssetTypeId(importer->options.at("assetType").get<std::string>());

    if (const auto* descriptor = FindAssetTypeDescriptor(assetPath))
        return MakeAssetTypeId(descriptor->stableId);
    return {};
}

std::string InferImporterId(const AssetType type)
{
    if (const auto* descriptor = FindAssetTypeDescriptor(type))
        return descriptor->importerId;
    return "unknown";
}

uint32_t GetCurrentImporterVersion(const AssetType type)
{
    if (const auto* descriptor = FindAssetTypeDescriptor(type))
        return descriptor->importerVersion;
    return 1u;
}

std::optional<AssetMeta> AssetMeta::Load(const std::filesystem::path& metaPath)
{
    std::ifstream input(metaPath);
    if (!input)
        return std::nullopt;

    AssetMeta meta;
    AssetTypeId legacyTypeId;
    std::string line;
    while (std::getline(input, line))
    {
        const auto equals = line.find('=');
        if (equals == std::string::npos || equals == 0u)
            continue;

        auto key = Trim(line.substr(0u, equals));
        auto value = Trim(line.substr(equals + 1u));
        if (key.empty())
            continue;

        if (key == kGuidKey)
        {
            if (auto parsed = NLS::Guid::TryParse(value); parsed.has_value())
                meta.id = AssetId(*parsed);
        }
        else if (key == kImporterIdKey)
        {
            meta.importerId = value.empty() ? "unknown" : value;
        }
        else if (key == kImporterVersionKey)
        {
            try
            {
                meta.importerVersion = static_cast<uint32_t>(std::stoul(value));
            }
            catch (...)
            {
                meta.importerVersion = 1u;
            }
        }
        else if (key == kAssetTypeKey)
        {
            legacyTypeId = MakeAssetTypeId(value);
        }
        else if (key == kAssetTypeIdKey)
        {
            meta.assetTypeId = MakeAssetTypeId(value);
        }
        else
        {
            meta.settings[key] = value;
        }
    }

    if ((meta.assetTypeId.Empty() || meta.assetTypeId.View() == "unknown") && !legacyTypeId.Empty())
        meta.assetTypeId = std::move(legacyTypeId);
    meta.assetType = AssetTypeFromString(meta.assetTypeId.value);
    return meta;
}

AssetMeta AssetMeta::CreateForAsset(const std::filesystem::path& assetPath)
{
    AssetMeta meta;
    meta.id = AssetId::New();
    meta.assetType = InferAssetType(assetPath);
    meta.assetTypeId = InferAssetTypeId(assetPath);
    if (meta.assetTypeId.Empty())
        meta.assetTypeId = AssetTypeIdFor(meta.assetType);
    if (const auto* descriptor = FindAssetTypeDescriptor(meta.assetTypeId.View()))
    {
        meta.importerId = descriptor->importerId;
        meta.importerVersion = descriptor->importerVersion;
    }
    if (NLS::Core::ServiceLocator::Contains<NLS::Core::ExtensionRequests>())
        if (const auto importer=NLS::Core::ServiceLocator::Get<NLS::Core::ExtensionRequests>().ImporterFor(assetPath))
        {
            meta.importerId="plugin:"+importer->id;
            meta.importerVersion=importer->options.at("version").get<uint32_t>();
        }
    // Folder-independent project defaults apply only when creating metadata.
    // Existing assets retain their authored settings on every reimport.
    if (meta.assetType == AssetType::Texture)
    {
        std::error_code error;
        auto directory = std::filesystem::absolute(assetPath, error).parent_path();
        for (size_t depth = 0; !error && !directory.empty() && depth < 64; ++depth)
        {
            if (directory.filename() == "Assets")
            {
                std::ifstream defaults(directory / "ImportDefaults.ini");
                std::string line;
                while (std::getline(defaults, line))
                {
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    const auto separator = line.find('=');
                    if (separator == std::string::npos) continue;
                    const auto key = line.substr(0, separator);
                    if (key == "TEXTURE_TYPE" || key == "SPRITE_PIXELS_PER_UNIT" ||
                        key == "TEXTURE_FILTER_MODE" || key == "TEXTURE_MIPMAP_ENABLED")
                        meta.settings[key] = line.substr(separator + 1);
                }
                if (const auto type = meta.settings.find("TEXTURE_TYPE"); type != meta.settings.end() && type->second == "sprite")
                    meta.settings["SPRITE_ID"] = NLS::Guid::New().ToString();
                break;
            }
            const auto parent = directory.parent_path();
            if (parent == directory) break;
            directory = parent;
        }
    }
    return meta;
}

bool AssetMeta::Save(const std::filesystem::path& metaPath) const
{
    // The old call used the NON-throwing overload and discarded its error_code, so a directory that
    // could not be created was silently ignored and the save failed later at the ofstream with a bare
    // false -- no indication whether the cause was the directory, permissions, or the file. That is
    // particularly bad for a .meta file, which records the GUID mapping the asset database depends on.
    //
    if (!metaPath.parent_path().empty())
    {
        std::string directoryDiagnostics;
        if (!NLS::Core::GetFileSystem().CreatePath(metaPath.parent_path().string(),
                &directoryDiagnostics))
        {
            // No out-parameter exists on this signature and Core has no logging facility, so the
            // reason cannot be carried up without widening the API. Returning false matches the old
            // behaviour; the improvement is that the directory failure is now DETECTED instead of
            // discarded, so the ofstream below is never reached on a bad directory.
            (void)directoryDiagnostics;
            return false;
        }
    }

    std::ofstream output(metaPath, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;

    output << kGuidKey << "=" << id.ToString() << '\n';
    output << kImporterIdKey << "=" << importerId << '\n';
    output << kImporterVersionKey << "=" << importerVersion << '\n';
    output << kAssetTypeIdKey << "="
        << (assetTypeId.Empty() || assetTypeId.View() == "unknown"
                ? AssetTypeIdFor(assetType).value : assetTypeId.value)
        << '\n';
    output << kAssetTypeKey << "=" << ToString(assetType) << '\n';

    for (const auto& [key, value] : settings)
        output << key << "=" << value << '\n';

    output.close();
    return static_cast<bool>(output);
}
}
