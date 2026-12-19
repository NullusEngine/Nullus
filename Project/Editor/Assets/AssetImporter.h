#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

#include <Reflection/Macros.h>
#include <Reflection/Type.h>

#include "Assets/AssetMeta.h"

#if !defined(__REFLECTION_PARSER__)
#include "Project/Editor/Assets/AssetImporter.generated.h"
#endif

namespace NLS::Editor
{
/// @brief Reflected import settings owned by the editor. AssetDatabase dispatches compilation.
CLASS(AssetImporter)
{
    GENERATED_BODY()

public:
    AssetImporter() = default;
    virtual ~AssetImporter() = default;

    /// @brief Identifies the importer in the source metadata.
    /// @return Persistent importer identifier.
    [[nodiscard]] virtual const char* ImporterId() const = 0;

    /// @brief Identifies the kind of source being configured.
    /// @return Source asset type.
    [[nodiscard]] virtual NLS::Core::AssetType AssetType() const = 0;

    /// @brief Supplies the initial version for newly created metadata.
    /// @return Importer version.
    [[nodiscard]] virtual uint32_t DefaultImporterVersion() const { return 1u; }

    /// @brief Identifies the concrete configuration for reflected field access.
    /// @return Reflected configuration type.
    [[nodiscard]] virtual meta::Type ConfigType() const = 0;

    /// @brief Applies persisted keys to this configuration.
    /// @param settings Metadata values keyed by the importer's persistence schema.
    /// @param error Diagnostic on failure.
    /// @return True if the values were decoded.
    virtual bool ReadSettings(const std::map<std::string, std::string>& settings, std::string& error) = 0;

    /// @brief Encodes the current import settings.
    /// @param settings Destination metadata values.
    virtual void WriteSettings(std::map<std::string, std::string> & settings) const = 0;
};

/// @brief Decodes settings directly into a reflected configuration without slicing it.
/// @param importer Concrete configuration to update.
/// @param settings Source metadata.
/// @param error Diagnostic on failure.
/// @return True on successful decoding.
template <typename TImporter>
bool ReadSettingsInto(TImporter& importer,
    const std::map<std::string, std::string>& settings,
    std::string& error);

/// @brief Encodes fields from the concrete configuration type.
/// @param importer Configuration to serialize.
/// @param settings Destination metadata.
template <typename TImporter>
void WriteSettingsFrom(const TImporter& importer,
    std::map<std::string, std::string>& settings);

inline constexpr const char* kGenericImporterId = "generic";
} // namespace NLS::Editor
