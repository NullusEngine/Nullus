#pragma once

#include "CoreDef.h"
#include "Assets/AssetId.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace NLS::Core
{
enum class AssetType
{
    Unknown,
    ModelScene,
    Texture,
    Shader,
    Material,
    Audio,
    Scene,
    Script,
    Prefab,
    VisualTreeAsset,
    UIStyleSheet,
    Font,
    LocalizationTable,
    VfxSystem,
    ShaderGraph,
    ShaderFunction,
    VfxScript,
    VfxEmitter,
    AnimationClip,
    AnimationGraph,
    BlendSpace,
    BoneMask,
    InputActions,
    InputProfile,
    ECSScene,
    ECSPrefab,
    PhysicsMaterial,
    CollisionMesh,
    PhysicsShape,
    Count
};

struct NLS_CORE_API AssetTypeId
{
    std::string value;

    AssetTypeId() = default;
    explicit AssetTypeId(std::string valueValue) : value(std::move(valueValue)) {}

    [[nodiscard]] bool Empty() const noexcept { return value.empty(); }
    [[nodiscard]] std::string_view View() const noexcept { return value; }

    friend bool operator==(const AssetTypeId&, const AssetTypeId&) = default;
};

NLS_CORE_API const char* ToString(AssetType type);
NLS_CORE_API AssetType AssetTypeFromString(const std::string& text);
NLS_CORE_API AssetTypeId MakeAssetTypeId(std::string_view text);
NLS_CORE_API AssetTypeId AssetTypeIdFor(AssetType type);
NLS_CORE_API std::filesystem::path GetAssetMetaPath(const std::filesystem::path& assetPath);
NLS_CORE_API AssetType InferAssetType(const std::filesystem::path& assetPath);
NLS_CORE_API AssetTypeId InferAssetTypeId(const std::filesystem::path& assetPath);
NLS_CORE_API std::string InferImporterId(AssetType type);
NLS_CORE_API uint32_t GetCurrentImporterVersion(AssetType type);

struct NLS_CORE_API AssetMeta
{
    AssetId id;
    std::string importerId = "unknown";
    uint32_t importerVersion = 1u;
    AssetType assetType = AssetType::Unknown;
    AssetTypeId assetTypeId {"unknown"};
    std::map<std::string, std::string> settings;

    static std::optional<AssetMeta> Load(const std::filesystem::path& metaPath);
    static AssetMeta CreateForAsset(const std::filesystem::path& assetPath);

    bool Save(const std::filesystem::path& metaPath) const;
};

// Distance fields are a derived producer. Their settings do not invalidate
// imported mesh/material/texture artifacts.
NLS_CORE_API std::string ComputeModelImportSettingsFingerprint(const AssetMeta& meta);

inline bool operator==(const AssetMeta& lhs, const AssetMeta& rhs)
{
    return lhs.id == rhs.id &&
        lhs.importerId == rhs.importerId &&
        lhs.importerVersion == rhs.importerVersion &&
        lhs.assetType == rhs.assetType &&
        lhs.assetTypeId == rhs.assetTypeId &&
        lhs.settings == rhs.settings;
}

inline bool operator!=(const AssetMeta& lhs, const AssetMeta& rhs)
{
    return !(lhs == rhs);
}
}

namespace std
{
template<>
struct hash<NLS::Core::AssetTypeId>
{
    size_t operator()(const NLS::Core::AssetTypeId& value) const noexcept
    {
        return std::hash<std::string>{}(value.value);
    }
};
}
