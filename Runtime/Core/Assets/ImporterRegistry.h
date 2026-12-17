#pragma once

#include "CoreDef.h"
#include "Assets/AssetCompileRequest.h"

#include <mutex>
#include <set>
#include <string_view>

namespace NLS::Core
{
inline constexpr int kDefaultCookPriority = 7;

/// @brief Selection criteria, versioned inputs and the compiler for one asset type.
struct RegisteredImporter
{
    std::string stableId;
    int selectionPriority = kDefaultCookPriority;
    uint32_t importerVersion = 0;
    std::string importerId;
    AssetType assetType = AssetType::Unknown;
    std::string sourceFileType;
    std::string prefix;
    std::string suffix;
    std::string scriptedImporterClass;
    std::string pluginId;
    std::function<bool(const AssetTypeDescriptor&, const std::filesystem::path&)> canImport;
    std::function<int(const AssetTypeDescriptor&)> getImportOrder;
    std::function<bool(const RegisteredImporter&)> importerCollision;
    std::function<std::vector<AssetReference>(const std::filesystem::path&, const AssetMeta&)> getHashOfImportedAssetDependencyHints;
    bool (*compile)(const AssetCompileRequest&, CanonicalAssetResult&) = nullptr;
    int importOrder = kDefaultCookPriority;
    ArtifactType primaryArtifactType = ArtifactType::Unknown;
    std::string primarySuffix;
    std::string revision = "4";
    std::string loaderId;
    std::string codecId;
    bool captureSource = false;
    bool usesShaderToolchain = false;
    bool usesShaderTarget = false;
    bool hasDependencyOnTargetPlatform = true;
    bool cacheable = true;
    bool requiresWorkerIsolation = false;

    /// @brief Resolves hinted dependencies against current artifacts or their source files.
    /// @param options Project roots and the requested artifact platform.
    /// @param database Committed or staged artifacts visible to this compilation.
    /// @param source Source currently being compiled.
    /// @param meta Metadata supplied to the hint callback.
    /// @param dependencies In-out direct dependencies. Remains unchanged on failure.
    /// @param error Receives a diagnostic for an unresolved hint.
    /// @return True when all hints were merged without duplicating existing declarations.
    NLS_CORE_API bool MergeDependencyHints(
        const CookOptions& options,
        const ImportedAssetDB& database,
        const std::filesystem::path& source,
        const AssetMeta& meta,
        std::vector<AssetDependencyRecord>& dependencies,
        std::string& error) const;

    /// @brief Calculates scheduling order independently of selection priority.
    /// @param descriptor Type of the source being scheduled.
    /// @return Lower orders run first.
    [[nodiscard]] int ImportOrder(const AssetTypeDescriptor& descriptor) const
    {
        return getImportOrder ? getImportOrder(descriptor) : importOrder;
    }

    /// @brief Orders candidates stably by selection priority.
    /// @param other Candidate from the same registry.
    /// @return True if this entry must be considered first.
    bool operator<(const RegisteredImporter& other) const
    {
        return selectionPriority < other.selectionPriority;
    }
};

/// @brief Owns validated importer declarations for editor and headless imports.
class NLS_CORE_API ImporterRegistry
{
public:
    /// @brief Creates an empty registry for an independent set of importers.
    ImporterRegistry() = default;

    /// @brief Defers a native declaration until reflected descriptors are available.
    /// @param entry Compiler declaration from a loaded module.
    /// @return True when the declaration was queued.
    static bool DeclareBuiltin(RegisteredImporter entry);

    /// @brief Returns the shared registry for source compilation.
    /// @return Process-wide registry.
    static ImporterRegistry& Instance();

    /// @brief Validates the descriptor route and rejects conflicting registrations.
    /// @param entry Registration whose compiler and filters remain valid for the registry lifetime.
    /// @param error Receives the reason for rejection, when supplied.
    /// @return True when the entry was registered.
    bool RegisterImporter(RegisteredImporter entry, std::string* error = nullptr);

    /// @brief Selects the first matching importer after filename filters and callback checks.
    /// @param descriptor Resolved source descriptor.
    /// @param source Physical or mount-relative source path. Omit for unrestricted entries only.
    /// @return Stable registration pointer, or null when no importer accepts the source.
    [[nodiscard]] const RegisteredImporter* SelectImporter(
        const AssetTypeDescriptor& descriptor, const std::filesystem::path& source = {}) const;

    /// @brief Lists all candidates for one stable asset type.
    /// @param stableId Descriptor identity, or empty for the generic structured compiler.
    /// @return Entries in ascending priority and registration order.
    [[nodiscard]] std::vector<const RegisteredImporter*> FindByStableId(std::string_view stableId) const;

private:
    /// @brief Holds declarations made before assembly initialization.
    /// @return Shared storage independent of the reflection startup order.
    static ImporterRegistry& Shared();

    std::recursive_mutex m_declarationMutex;
    std::vector<RegisteredImporter> m_declarations;
    mutable std::mutex m_mutex;
    std::multiset<RegisteredImporter> m_entries;
};
} // namespace NLS::Core
