#pragma once
#include "Assets/ArtifactManifest.h"
#include "Containers/Vector.h"
#include "Assets/AssetMeta.h"
#include "CoreDef.h"
#include "Reflection/Macros.h"
#include "Reflection/TypeKey.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if !defined(__REFLECTION_PARSER__)
#include "Assets/AssetTypeRegistry.generated.h"
#endif

namespace NLS::Core
{
enum class AssetCategory : uint8_t
{
    NativeDocument,
    ExternalSource,
    Compiled,
    Generated,
    RuntimeCode
};

enum class AssetTypeCapability : uint32_t
{
    None = 0u,
    SourceImport = 1u << 0u,
    Document = 1u << 1u,
    Compile = 1u << 2u,
    RuntimeLoad = 1u << 3u,
    GeneratedSubAssets = 1u << 4u,
    PlatformVariant = 1u << 5u,
    BuildOnly = 1u << 6u,
    SharedCompiler = 1u << 7u,
    EditableDefinition = 1u << 8u
};

struct NLS_CORE_API AssetDefinitionBinding
{
    meta::TypeKey definitionTypeKey = meta::InvalidTypeKey;
    std::string schemaId;
    uint32_t schemaVersion = 1u;
    bool genericSerializer = false;

    friend bool operator==(const AssetDefinitionBinding&, const AssetDefinitionBinding&) = default;
};

struct NLS_CORE_API AssetArtifactRoute
{
    ArtifactType artifactType = ArtifactType::Unknown;
    std::string codecId;
    std::string loaderId;
    // The payload is an AssetDefinition envelope, even when the artifact
    // uses a specialized type and loader identity.
    bool structuredPayload = false;
};

constexpr AssetTypeCapability operator|(AssetTypeCapability lhs, AssetTypeCapability rhs)
{
    return static_cast<AssetTypeCapability>(
        static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
}

constexpr AssetTypeCapability operator&(AssetTypeCapability lhs, AssetTypeCapability rhs)
{
    return static_cast<AssetTypeCapability>(
        static_cast<uint32_t>(lhs) & static_cast<uint32_t>(rhs));
}

constexpr bool HasAssetTypeCapability(
    const AssetTypeCapability value,
    const AssetTypeCapability capability)
{
    return (value & capability) != AssetTypeCapability::None;
}

STRUCT(NLS_CORE_API AssetTypeDescriptor)
{
    GENERATED_BODY()

    AssetType type = AssetType::Unknown;
    AssetCategory category = AssetCategory::Compiled;
    std::string stableId;
    std::string importerId;
    uint32_t importerVersion = 1u;
    NLS::Vector<std::string, NLS::Base::AllocationCategory::Engine> sourceExtensions;
    NLS::Vector<ArtifactType, NLS::Base::AllocationCategory::Engine> artifactTypes;
    std::string runtimeLoaderId;
    uint32_t schemaVersion = 1u;
    AssetTypeCapability capabilities = AssetTypeCapability::None;
    std::string moduleId;
    std::optional<AssetDefinitionBinding> definition;
    NLS::Vector<AssetArtifactRoute, NLS::Base::AllocationCategory::Engine> artifactRoutes;

    /// @brief Selects a unique declared output matching the supplied identities.
    /// @param kind Requested artifact type, or Unknown for an unqualified search.
    /// @param loader Optional development loader identifier.
    /// @param codec Optional serialized codec identifier.
    /// @return Matching route, or null for an absent or ambiguous selection.
    [[nodiscard]] const AssetArtifactRoute* FindRoute(
        ArtifactType kind, std::string_view loader = {}, std::string_view codec = {}) const;

    [[nodiscard]] AssetTypeId Id() const
    {
        return MakeAssetTypeId(stableId);
    }

    [[nodiscard]] bool Has(const AssetTypeCapability capability) const
    {
        return HasAssetTypeCapability(capabilities, capability);
    }

    [[nodiscard]] bool SupportsDefinitionEditing() const
    {
        return definition && (definition->genericSerializer || Has(AssetTypeCapability::EditableDefinition));
    }
};

// The one source of truth for stable asset identities and type capabilities.
// The registry deliberately contains metadata only. Importers, compilers and
// runtime codecs register against these stable IDs in their owning modules;
// Core never depends on Editor, Render or a concrete resource implementation.
class NLS_CORE_API AssetTypeRegistry
{
public:
    static const AssetTypeRegistry& Get();

    // Called during Core assembly initialization, before source scanning.
    static void RegisterReflectedTypes();
    static void Freeze();
    static bool IsFrozen();

    [[nodiscard]] const AssetTypeDescriptor* Find(AssetType type) const;
    [[nodiscard]] const AssetTypeDescriptor* FindById(std::string_view stableId) const;
    [[nodiscard]] const AssetTypeDescriptor* FindDefinition(meta::TypeKey typeKey) const;
    [[nodiscard]] const AssetTypeDescriptor* FindByExtension(
        const std::filesystem::path& path) const;

    /// @brief Resolves a runtime route across all producers of an artifact.
    /// @param kind Serialized artifact type.
    /// @param loader Optional loader from a development manifest.
    /// @param codec Optional codec from a serialized type table.
    /// @return The shared route, or null if no unambiguous mapping exists.
    [[nodiscard]] const AssetArtifactRoute* FindRoute(
        ArtifactType kind, std::string_view loader = {}, std::string_view codec = {}) const;

    [[nodiscard]] std::vector<const AssetTypeDescriptor*> All() const;

private:
    static AssetTypeRegistry& Mutable();

    AssetTypeRegistry();
    std::string RegisterTypes(std::vector<AssetTypeDescriptor> descriptors);

    NLS::Vector<AssetTypeDescriptor, NLS::Base::AllocationCategory::Engine> m_descriptors;
    bool m_frozen = false;
};

NLS_CORE_API const AssetTypeDescriptor* FindAssetTypeDescriptor(AssetType type);
NLS_CORE_API const AssetTypeDescriptor* FindAssetTypeDescriptor(std::string_view stableId);
NLS_CORE_API const AssetTypeDescriptor* FindAssetTypeDescriptor(
    const std::filesystem::path& path);
NLS_CORE_API bool HasAssetTypeCapability(AssetType type, AssetTypeCapability capability);
}
