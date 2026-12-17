#pragma once

// AssetImporterRegistry — the per-asset importer cache.
//
//
// reference semantics this mirrors:
//  * There is exactly ONE AssetImporter object per asset while the editor runs.
//    The editor does not hand out copies; the Inspector edits that object.
//  * The importer object is created lazily from the asset's `.meta`
//    (LoadImporterSettings) and is refreshed from `.meta` after an import or an
//    external rewrite.
//  * `.meta` stays the persistence source of truth. Saving an importer writes
//    the object's effective values back into the key=value map
//    (SaveImporterSettings) before the asset is reimported.
//
// Ownership: the registry owns the instances through meta::OwnedImporter, a
// unique_ptr-style holder over a plain reflected value. Importers deliberately
// do not derive from NLS::Object: they are editor-only configuration values, so
// they need no InstanceID, no engine object-registry entry and no ObjectWrapper
// RTTI dance. Callers borrow a raw AssetImporter* that stays valid until
// Release()/Clear() and must never delete it.

#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <Reflection/Type.h>
#include <Reflection/Variant.h>

#include "Assets/AssetImporter.h"
#include "Assets/AssetMeta.h"

namespace NLS::Editor
{
class AssetImporterRegistry
{
public:
    static AssetImporterRegistry& Get();

    // Returns the cached importer for `assetKey`, creating it as `configType`
    // when absent. If the cached type differs (for example the persisted
    // IMPORTER_ID changed), the stale instance is replaced. Returns nullptr
    // only when `configType` cannot produce a concrete importer.
    [[nodiscard]] AssetImporter* Acquire(std::string_view assetKey, meta::Type configType);

    // Returns the owning Variant the registry holds for an asset, or nullptr
    // when this asset has no importer yet. The Variant owns the concrete
    // importer value; callers treat it as borrowed and never reset it.
    [[nodiscard]] const meta::Variant* FindValue(std::string_view assetKey) const;

    // Same as FindValue but writable, for the Inspector draft that edits the
    // live instance in place.
    [[nodiscard]] meta::Variant* FindMutableValue(std::string_view assetKey);

    // Returns the cached importer, or nullptr when this asset has none yet.
    [[nodiscard]] AssetImporter* Find(std::string_view assetKey) const;

    // LoadImporterSettings: decodes persisted `.meta` values into the cached instance (creating
    // it as `configType` when needed). Missing or malformed keys keep the C++ defaults. Returns
    // false and sets `error` only when the instance cannot be created or decoded.
    bool LoadSettings(
        std::string_view assetKey,
        meta::Type configType,
        const std::map<std::string, std::string>& settings,
        std::string* error = nullptr);

    // SaveImporterSettings: writes the cached instance's effective values into `settings` using
    // the reflected `.meta` keys. Unknown keys already present in `settings` are preserved. With
    // omitDefaults (the
    // default) values equal to the C++ default remove their key, so `.meta`
    // stays a minimal override set. Returns false when the asset has no cached
    // instance.
    bool SaveSettings(
        std::string_view assetKey,
        std::map<std::string, std::string>& settings,
        bool omitDefaults = true) const;

    // Drops the cached instance. Call when an asset is deleted or its `.meta`
    // becomes invalid. Safe to call repeatedly.
    void Release(std::string_view assetKey);

    // Drops every cached instance. Used on editor shutdown and by tests.
    void Clear();

    // Number of live cached instances. Diagnostic/testing aid.
    [[nodiscard]] size_t Count() const;

private:
    AssetImporterRegistry() = default;

    struct Entry
    {
        // Owns the concrete importer value. Importers are plain reflected value
        // types, so the Variant itself is the owner; no Object pointer bookkeeping
        // or InstanceID is involved.
        meta::Variant owner;
        meta::Type type = meta::Type::Invalid();
    };

    // Builds an owning Variant for a concrete importer type. Returns an invalid
    // Variant for abstract or non-importer types.
    [[nodiscard]] static meta::Variant MakeImporter(meta::Type configType);

    mutable std::mutex m_mutex;
    std::unordered_map<std::string, Entry> m_entries;
};
} // namespace NLS::Editor
