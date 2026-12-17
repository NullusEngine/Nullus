#pragma once

// Shared importer-draft state contracts.
//
// The Inspector draft is the editable, unapplied view of an asset's importer
// configuration. It is intentionally separate from AssetMeta: only the
// Apply/Reimport action writes .meta, while draft edits stage values for Undo.
//
// `settings` remains the persisted key=value map because Apply, Undo, the
// Sprite editor and the importers all read that representation. `config` is the
// reflected C++ configuration instance decoded from it; it is the only source
// of field types, defaults and presentation metadata for the Inspector.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <Reflection/Type.h>
#include <Reflection/Variant.h>

#include "Inspector/InspectorTypes.h"

namespace NLS::Editor
{
struct ImporterDraftSnapshot
{
    // Persisted .meta key=value map, including unknown extension keys.
    std::map<std::string, std::string> settings;
    // Reflected configuration type resolved from IMPORTER_ID.
    meta::Type configType;
    // Live reflected configuration owned by AssetImporterRegistry. Importers are
    // plain value types, so the snapshot points at the registry's single instance
    // instead of copying it (a copy would detach field writes). Null when the
    // asset has no importer instance.
    meta::Variant* config = nullptr;
    bool available = false;
    bool reimporting = false;
    bool dirty = false;
    // True when the on-disk .meta changed while this draft has local edits. The
    // draft is never silently discarded; the Inspector surfaces a conflict.
    bool externallyModified = false;
    // structureRevision changes only when the reflected field set changes;
    // valueRevision changes on every value edit so value refresh never rebuilds
    // the TypeTree or the property projection.
    uint64_t structureRevision = 0u;
    uint64_t valueRevision = 0u;
    std::string error;
};

namespace ImporterDraftStreamDetail
{
// Reads the live draft snapshot for a stable target. Missing drafts are
// initialized from disk on this thread.
[[nodiscard]] ImporterDraftSnapshot Read(const InspectorTargetHandle& handle);

// Commits an edited persisted settings map into the draft. Unknown keys are
// preserved; the reflected configuration instance is rebuilt from it.
bool Write(const InspectorTargetHandle& handle, std::map<std::string, std::string> settings);

// Validates that two drafts can share one SerializedObject schema.
[[nodiscard]] bool IsCompatible(
    const ImporterDraftSnapshot& left,
    const ImporterDraftSnapshot& right);

// Stable hash of the reflected field layout and extension keys (structure only,
// never values).
[[nodiscard]] uint64_t SchemaSignature(const ImporterDraftSnapshot& snapshot);

// Reflected configuration field names in declaration order. Used by the
// backend to distinguish reflected fields from unknown extension keys.
[[nodiscard]] std::vector<std::string> ReflectedFieldNames(meta::Type configType);
} // namespace ImporterDraftStreamDetail
} // namespace NLS::Editor
