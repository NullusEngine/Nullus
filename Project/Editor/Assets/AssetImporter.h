#pragma once

// AssetImporter — the editor-side importer configuration. One live instance exists per
// asset while the editor is running; AssetImporterRegistry owns it.
//
//
// Design notes:
//  * It deliberately does NOT derive from NLS::Object. It is a plain, movable
//    reflected value type, which is what reflection needs here:
//      - a value-type Variant can own it directly, so no manual ownership
//        wrapper is required;
//      - no InstanceID, no persistent Object registry entry, no engine
//        InstanceID bookkeeping for editor-only data;
//      - fields read/write through VariantContainer instead of ObjectWrapper, so
//        no RTTI downcast is needed to touch a field.
//  * It is NOT a runtime resource and never participates in scene/Prefab
//    serialization. Ownership is meta::Variant inside ImporterConfigInstance.
//  * Configuration fields live on the concrete importer classes, not here,
//    because Type::GetFields() does not currently recurse into base classes.
//
// The dynamic reflected type still comes from GENERATED_BODY()'s
// StaticMetaTypeName()/StaticMetaTypeKey(); ConfigType() resolves it explicitly.

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

#include <Reflection/Macros.h>
#include <Reflection/Type.h>

#include "Assets/AssetImportContext.h"
#include "Assets/AssetMeta.h"

#if !defined(__REFLECTION_PARSER__)
#include "Project/Editor/Assets/AssetImporter.generated.h"
#endif

namespace NLS::Editor
{
class AssetImporter;

CLASS(AssetImporter)
{
    GENERATED_BODY()

public:
    AssetImporter() = default;
    virtual ~AssetImporter() = default;

    // Persistent IMPORTER_ID written to .meta ("scene-model", "texture", ...).
    [[nodiscard]] virtual const char* ImporterId() const = 0;

    // Persistent ASSET_TYPE written to .meta.
    [[nodiscard]] virtual NLS::Core::AssetType AssetType() const = 0;

    // IMPORTER_VERSION written to .meta.
    [[nodiscard]] virtual uint32_t DefaultImporterVersion() const { return 1u; }

    // Reflected configuration type of the most derived class. Each concrete
    // importer overrides this with NLS_TYPEOF(ConcreteType), which is what the
    // codec needs to walk that class's reflected fields.
    [[nodiscard]] virtual meta::Type ConfigType() const;

    // Reads explicit .meta keys into this instance, keeping C++ defaults for
    // absent keys. Concrete importers are plain movable value classes, so a
    // sliced AssetImporter copy would send field writes into a temporary;
    // concrete importers therefore override with the codec helper, and this
    // default only keeps the vtable complete.
    virtual bool ReadSettings(const std::map<std::string, std::string>& settings, std::string& error);

    // Writes this instance's effective values into settings using .meta keys.
    virtual void WriteSettings(std::map<std::string, std::string>& settings) const;

    // Runs the import for this asset. The base implementation reports "not implemented" so a
    // concrete importer that forgets to override fails loudly instead of silently importing
    // nothing.
    virtual bool Import(AssetImportContext& context);
};

// Codec helpers for concrete importers. They bind the reflected codec to the
// concrete object via a NoCopy Variant so field writes reach live storage
// instead of a sliced AssetImporter temporary.
template <typename TImporter>
bool ReadSettingsInto(TImporter& importer,
    const std::map<std::string, std::string>& settings,
    std::string& error);

template <typename TImporter>
void WriteSettingsFrom(const TImporter& importer,
    std::map<std::string, std::string>& settings);

// Binds a concrete importer to the reflected codec without slicing. The
// NoCopy policy keeps the Variant pointing at the real object, so
// FieldSetter/FieldGetter operate on live storage.
template <typename TImporter>
[[nodiscard]] bool ReadImporterSettingsInto(
    TImporter& importer,
    const std::map<std::string, std::string>& settings,
    std::string& error);

template <typename TImporter>
void WriteImporterSettingsFrom(
    const TImporter& importer,
    std::map<std::string, std::string>& settings);

// Name of the generic fallback importer id (plugin/unknown importers).
inline constexpr const char* kGenericImporterId = "generic";
} // namespace NLS::Editor
