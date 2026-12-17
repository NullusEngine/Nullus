#pragma once

// ImporterTypeRegistry — maps the persistent IMPORTER_ID to the concrete
// reflected importer class (ModelImporter / TextureImporter / GenericImporter /
// plugin importer). It replaces the previous string-dispatch switch while still
// deriving field types, defaults and Inspector metadata exclusively from the
// reflected C++ class.
//
// This registry deliberately stores *type* mappings, never field schemas.
//
// Importers are plain reflected value types (they do not derive from
// NLS::Object), so a factory hands back an owning meta::Variant. That keeps
// construction and ownership inside the reflection system and avoids the
// InstanceID / ObjectWrapper machinery that editor-only configuration never
// needs.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <Reflection/Type.h>
#include <Reflection/Variant.h>

#include "Assets/AssetImporter.h"

namespace NLS::Editor
{
struct ImporterTypeDescriptor
{
    // IMPORTER_ID as persisted in .meta ("scene-model", "texture", "plugin:<id>").
    std::string importerId;
    // Asset type this importer handles by default.
    NLS::Core::AssetType assetType = NLS::Core::AssetType::Unknown;
    // Concrete reflected importer class. Its reflected fields are the schema.
    meta::Type type;
    // IMPORTER_VERSION written into .meta.
    uint32_t currentVersion = 1u;
    // Factory returning an owning importer value. Must never return an invalid
    // Variant.
    std::function<meta::Variant()> create;
};

class ImporterTypeRegistry
{
public:
    static ImporterTypeRegistry& Get();

    void Register(ImporterTypeDescriptor descriptor);
    // Replaces a previously registered descriptor with the same id. Used by
    // tests and scripted/plugin re-registration across domain reloads.
    void Unregister(std::string_view importerId);
    void Clear();

    [[nodiscard]] const ImporterTypeDescriptor* FindById(std::string_view importerId) const;
    // Best match for an asset type when no IMPORTER_ID is persisted yet.
    [[nodiscard]] const ImporterTypeDescriptor* FindForAssetType(
        NLS::Core::AssetType assetType) const;
    [[nodiscard]] const std::vector<ImporterTypeDescriptor>& Descriptors() const;

    // Creates an owning importer value for an id. Falls back to the generic
    // importer so unknown/plugin ids still yield an editable surface.
    [[nodiscard]] meta::Variant CreateImporter(std::string_view importerId) const;

    // Registers a plugin importer id as a GenericImporter mapping. Plugin importers map
    // onto the same shared configuration.
    // plugin keeps its own IMPORTER_ID in .meta, while the reflected config it
    // exposes is the generic one. Re-registration is idempotent so a domain
    // reload or a plugin refresh does not accumulate descriptors.
    void RegisterPluginImporter(std::string_view pluginImporterId);

private:
    std::vector<ImporterTypeDescriptor> m_descriptors;
};

// Registers the built-in importers exactly once. Safe to call repeatedly.
void EnsureBuiltinImportersRegistered();
} // namespace NLS::Editor
