#pragma once

// Reflection-driven importer configuration <-> AssetMeta.settings conversion.
//
// The .meta key=value format is a persistence encoding, not a type system. This
// translation layer reads a reflected configuration instance (already holding
// C++ defaults) and overlays explicit .meta keys, then encodes it back while
// preserving unknown keys verbatim.
//
// Scope is deliberately small: it walks reflected fields recursively, honours
// MetaKey/MetaKeys/MetaField metadata, and delegates composite encoding to the
// canonical NativeSerializedStreamCodec. String tokens for enums match the
// historical lower-case hyphenated spellings written by earlier importers.

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <Reflection/Type.h>
#include <Reflection/Variant.h>

#include "Assets/AssetMeta.h"
#include "Assets/AssetImporter.h"

namespace NLS::Editor
{
struct ImporterConfigFieldKey
{
    // Reflected member name. Stable serialized property name; never a UI label.
    std::string fieldName;
    // .meta spelling. Multi-key fields list one key per component in order.
    std::vector<std::string> metaKeys;
};

// Returns the reflected configuration type for a persistent importer id.
// Falls back to a generic configuration type so every asset exposes a usable
// Inspector instead of silently losing its settings.
[[nodiscard]] meta::Type ResolveImporterConfigType(std::string_view importerId);

// Resolves the importer id an asset should use. Prefers the persisted
// IMPORTER_ID, then plugin importer registration, then static inference.
[[nodiscard]] std::string ResolveImporterIdForAsset(
    const std::string& persistedImporterId,
    const std::filesystem::path& assetPath,
    NLS::Core::AssetType assetType);

// Owns one importer instance. Importers are plain reflected values, so the
// Variant itself is the owner; there is no Object pointer to adopt.
struct ImporterConfigInstance
{
    NLS::meta::Variant view;

    [[nodiscard]] bool IsValid() const { return view.IsValid(); }
};

// Creates an owned config instance for a reflected importer type. Returns an
// empty instance for unsupported types.
[[nodiscard]] ImporterConfigInstance MakeImporterConfigInstance(meta::Type type);

// Binds an existing importer to a non-owning Variant so reflection can read and
// write it in place. Importers are value types, so callers that own the concrete
// type pass their own Variant; this overload exists for borrowed base references.
[[nodiscard]] meta::Variant MakeImporterView(AssetImporter& importer);

// Declared persistence keys for every reflected field of the configuration.
// Used to distinguish known keys from unknown/extension keys.
[[nodiscard]] std::vector<ImporterConfigFieldKey> EnumerateImporterConfigFields(meta::Type type);

// Persistence keys declared for one reflected field name.
[[nodiscard]] std::vector<std::string> MetaKeysForFieldName(
    const std::vector<ImporterConfigFieldKey>& fields,
    std::string_view fieldName);

// Normalizes a token for comparison (lower-case ASCII, '-' for camel humps).
[[nodiscard]] std::string NormalizeImporterSettingToken(std::string_view name);

// Canonical .meta spelling for one enum value of the given type.
[[nodiscard]] std::string ImporterEnumToken(const meta::Type& enumType, const meta::Variant& value);

// Parses a .meta token back into the enum value; invalid when unmatched.
[[nodiscard]] meta::Variant ImporterEnumFromToken(const meta::Type& enumType, std::string_view token);

// Reads one reflected scalar/composite field from its .meta keys. Returns false
// when the value is absent or malformed; the configuration keeps its default.
bool ReadImporterConfigField(
    const meta::Field& field,
    const std::map<std::string, std::string>& settings,
    meta::Variant& instance,
    std::string* error = nullptr);

// Writes one reflected field to .meta keys. With omitDefaults (the default),
// values equal to the C++ default are removed so .meta stays a minimal override
// set; pass false to materialize the full effective value set.
bool WriteImporterConfigField(
    const meta::Field& field,
    const meta::Variant& instance,
    const meta::Variant& defaults,
    std::map<std::string, std::string>& settings,
    std::string* error = nullptr,
    bool omitDefaults = true);

// Builds the effective configuration: defaults + explicit .meta overlay.
// Unknown keys are ignored here and preserved by EncodeImporterConfig.
bool DecodeImporterConfig(
    meta::Type type,
    const std::map<std::string, std::string>& settings,
    meta::Variant& instance,
    std::string* error = nullptr);

// AssetImporter-instance overloads. Importers are plain reflected values, so
// these bind the importer in place through a NoCopy Variant instead of the
// Object-wrapping path.
bool DecodeImporterConfig(
    meta::Type type,
    const std::map<std::string, std::string>& settings,
    AssetImporter& instance,
    std::string* error = nullptr);

// Overlays known fields onto settings while preserving every unknown key.
// With omitDefaults, values matching the C++ defaults remove their key instead
// of being written; callers that persist the editable draft pass false so the
// draft always owns every effective value.
bool EncodeImporterConfig(
    meta::Type type,
    const meta::Variant& instance,
    std::map<std::string, std::string>& settings,
    std::string* error = nullptr,
    bool omitDefaults = true);

void EncodeImporterConfig(
    meta::Type type,
    const AssetImporter& instance,
    std::map<std::string, std::string>& settings,
    std::string* error = nullptr,
    bool omitDefaults = true);

// Compares a configuration instance with the C++ defaults for one field, using
// tolerant numeric comparison so 1.0 and 1 are the same override.
[[nodiscard]] bool ImporterConfigFieldMatchesDefault(
    const meta::Field& field,
    const meta::Variant& instance,
    const meta::Variant& defaults);

// Field-by-field comparison of two instances of the same configuration type.
// Used to decide whether a draft differs from the persisted effective values
// without comparing minimal .meta override sets.
[[nodiscard]] bool ImporterConfigEquals(
    meta::Type type,
    const meta::Variant& left,
    const meta::Variant& right);
} // namespace NLS::Editor
