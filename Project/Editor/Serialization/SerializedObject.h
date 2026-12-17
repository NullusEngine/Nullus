#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <Reflection/Variant.h>

#include "Inspector/InspectorTypes.h"
#include "Serialize/NativeSerializedStream.h"
#include "Undo/EditorUndoService.h"

namespace NLS::Editor
{
class SerializedProperty;
class SerializedEditSession;

// Resolves an ExposedReference name relative to a stable SerializedObject
// context. Implementations return durable handles only; raw Object pointers
// are allowed only while resolving on the editor thread.
class IExposedReferenceResolver
{
public:
    virtual ~IExposedReferenceResolver() = default;

    [[nodiscard]] virtual std::optional<InspectorTargetHandle> Resolve(
        const InspectorTargetHandle& context,
        std::string_view exposedName) const = 0;

    // Mirrors the external editor's IExposedPropertyTable write path.  A resolver owns the
    // context-specific override; returning false tells SerializedObject to use
    // the serialized default value instead.  The method is const so resolvers
    // can remain shared immutable services while mutating their protected table.
    virtual bool Set(
        const InspectorTargetHandle&,
        std::string_view,
        std::optional<InspectorTargetHandle>) const
    {
        return false;
    }
};

// Editor-wide resolver used by native and managed SerializedObject instances
// that were not constructed with a specialised backend resolver. Keys are the
// durable context identity plus the exposed name; no raw Object pointer is
// retained after Bind returns.
class EditorExposedReferenceResolver final : public IExposedReferenceResolver
{
public:
    void Bind(
        const InspectorTargetHandle& context,
        std::string exposedName,
        InspectorTargetHandle target);
    void Unbind(const InspectorTargetHandle& context, std::string_view exposedName);
    void ClearContext(const InspectorTargetHandle& context);

    [[nodiscard]] std::optional<InspectorTargetHandle> Resolve(
        const InspectorTargetHandle& context,
        std::string_view exposedName) const override;
    bool Set(
        const InspectorTargetHandle& context,
        std::string_view exposedName,
        std::optional<InspectorTargetHandle> target) const override;

private:
    [[nodiscard]] static std::string MakeKey(
        const InspectorTargetHandle& context,
        std::string_view exposedName);

    mutable std::mutex m_mutex;
    mutable std::unordered_map<std::string, InspectorTargetHandle> m_entries;
};

[[nodiscard]] EditorExposedReferenceResolver& GetEditorExposedReferenceResolver();

// Stores the editor inspection mode while keeping the
// canonical enum in the native serialization namespace.  Inspector and
// managed bindings both consume this value; it must not depend on a UI-only
// type.
enum class SerializedInspectorMode : uint8_t
{
    Normal,
    Debug,
    DebugInternal
};

using SerializedTargetHandle = InspectorTargetHandle;
using SerializedTargetSet = InspectorTargetSet;
using SerializedPropertyPath = PropertyPath;

struct SerializedVersionStamp
{
    uint64_t dataGeneration = 0u;
    uint64_t schemaGeneration = 0u;
    uint64_t structureGeneration = 0u;

    [[nodiscard]] bool operator==(const SerializedVersionStamp& other) const noexcept
    {
        return dataGeneration == other.dataGeneration &&
            schemaGeneration == other.schemaGeneration &&
            structureGeneration == other.structureGeneration;
    }
};

struct SerializedObjectReference
{
    std::string valuePath;
    Engine::ObjectIdentifier identifier;
    std::string resourcePath;
    std::string typeName;
    bool isNull = false;

    [[nodiscard]] bool operator==(const SerializedObjectReference& other) const
    {
        return identifier == other.identifier &&
            valuePath == other.valuePath &&
            resourcePath == other.resourcePath &&
            typeName == other.typeName &&
            isNull == other.isNull;
    }
};

// Values own their serialized representation. The native byte stream is the
// only durable form retained by snapshots and Undo commands; draw-time
// Variants are decoded on demand and never become an alternate storage format.
struct SerializedValue
{
    std::vector<uint8_t> bytes;
    // Exact slot order used by the native byte stream.  `references` is kept as
    // optional diagnostic metadata for UI/tests; it is never used to decode or
    // apply a value.
    std::vector<Engine::SerializedReferenceEntry> byteReferences;
    std::vector<SerializedObjectReference> references;
    std::string typeName;
    uint64_t typeSignature = 0u;
    bool valid = false;

    [[nodiscard]] bool IsValid() const { return valid; }
    [[nodiscard]] bool Equivalent(const SerializedValue& other) const;
    [[nodiscard]] static std::optional<SerializedValue> Capture(const meta::Variant& value);
    [[nodiscard]] std::optional<meta::Variant> Resolve(const meta::Type& type) const;
};

struct SerializedSchemaNode
{
    SerializedPropertyPath path;
    std::string fieldName;
    uint64_t fieldId = 0u;
    std::vector<std::string> aliases;
    std::string displayName;
    std::string tooltip;
    std::string exactTypeName;
    uint64_t exactTypeId = 0u;
    EditorPropertyMetadata metadata;
    int32_t propertyType = -1;
    uint8_t numericType = 0u;
    bool readOnly = false;
    bool isArray = false;
    bool isFixedBuffer = false;
    size_t fixedBufferSize = 0u;
    std::vector<SerializedSchemaNode> children;
};

struct SerializedSchema
{
    std::vector<SerializedSchemaNode> roots;
    uint64_t version = 0u;
};

// A committed edit stores complete before/after byte streams for each stable
// target. The stream owns its TypeTree and reference table, so replay never
// depends on an Inspector UI object or a live Variant.
struct SerializedTargetStreamChange
{
    SerializedTargetHandle target;
    std::shared_ptr<Engine::SerializedByteStream> before;
    std::shared_ptr<Engine::SerializedByteStream> after;
};

struct SerializedStreamChangeSet
{
    std::vector<SerializedPropertyPath> modifiedPaths;
    std::vector<SerializedTargetStreamChange> targets;

    [[nodiscard]] bool Empty() const { return targets.empty(); }
    [[nodiscard]] size_t EstimatedBytes() const;
};

struct ValidationResult
{
    bool valid = true;
    std::string error;
    [[nodiscard]] static ValidationResult Success() { return {}; }
    [[nodiscard]] static ValidationResult Failure(std::string message)
    {
        return {false, std::move(message)};
    }
};

struct ApplyResult
{
    bool succeeded = true;
    std::string error;
    bool asynchronous = false;
    // Set when the backend failed *and* could not prove its own field-level
    // compensation restored the previous value. A plain failure is retryable;
    // this one means the target may be partially modified, so the caller must
    // propagate a failed barrier to undo instead of reporting a clean failure.
    bool rollbackFailed = false;
    [[nodiscard]] static ApplyResult Success() { return {}; }
    [[nodiscard]] static ApplyResult Failure(std::string message, bool rollbackFailed = false)
    {
        return {false, std::move(message), false, rollbackFailed};
    }
};

// How a backend behaves when several targets are written in one edit.
//
// Multi-target Inspector edits need all-or-nothing semantics. A backend that
// cannot restore reliably (async commit, irreversible write, unknown recovery)
// must be refused at the multi-target entry point rather than discovered
// half-way through a write, which is why this is declared rather than inferred.
enum class SerializedBatchCapability : uint8_t
{
    Unknown,
    SynchronousRecoverable,
    Asynchronous,
    Irreversible
};

struct PrefabPropertyState
{
    PrefabOverrideState state = PrefabOverrideState::None;
    bool defaultOverride = false;
    bool instantiatedPrefab = false;
};

// Backends own the stable target resolution and byte-stream read/write entry
// points. There is deliberately no parallel schema/snapshot/delta contract:
// SerializedObject always validates and replays the same stream representation.
class ISerializedTargetBackend
{
public:
    virtual ~ISerializedTargetBackend() = default;

    virtual NLS::Engine::TypeTreeResult BuildTypeTree(
        const SerializedTargetSet&,
        SerializedInspectorMode) const = 0;

    virtual NLS::Engine::StreamResult SerializeTarget(
        const SerializedTargetHandle&,
        std::shared_ptr<const NLS::Engine::SerializedTypeTree>,
        NLS::Engine::SerializedReferenceTable&) const = 0;

    virtual ValidationResult ValidateAndNormalize(
        const SerializedTargetHandle&,
        std::span<const SerializedPropertyPath>,
        NLS::Engine::SerializedByteStream&) const = 0;

    virtual ApplyResult DeserializeTarget(
        const SerializedTargetHandle&,
        const NLS::Engine::SerializedByteStream&,
        const UndoExecutionContext&) const = 0;
    virtual SerializedVersionStamp GetVersion(
        const SerializedTargetHandle&) const = 0;
    virtual PrefabPropertyState QueryPrefabState(
        const SerializedTargetHandle&,
        const SerializedPropertyPath&) const
    {
        return {};
    }
    // Declares whether this backend can participate in an all-or-nothing
    // multi-target write. The default is Unknown, so a backend must opt in
    // explicitly; the multi-target path refuses anything it cannot vouch for.
    [[nodiscard]] virtual SerializedBatchCapability GetBatchCapability() const
    {
        return SerializedBatchCapability::Unknown;
    }
};

class SerializedObject : public std::enable_shared_from_this<SerializedObject>
{
public:
    struct State;

    SerializedObject() = default;
    SerializedObject(
        SerializedTargetSet targets,
        std::shared_ptr<ISerializedTargetBackend> backend,
        SerializedInspectorMode mode = SerializedInspectorMode::Normal,
        std::optional<SerializedTargetHandle> context = std::nullopt,
        std::shared_ptr<const IExposedReferenceResolver> exposedReferenceResolver = {});
    ~SerializedObject();

    SerializedObject(const SerializedObject&) = delete;
    SerializedObject& operator=(const SerializedObject&) = delete;

    // Rebinds an editor instance to a new stable target set without recreating
    // a UI-side property tree. Component editors use this during selection
    // changes so their SerializedObject remains canonical stream state.
    void Reset(
        SerializedTargetSet targets,
        std::shared_ptr<ISerializedTargetBackend> backend,
        SerializedInspectorMode mode = SerializedInspectorMode::Normal,
        std::optional<SerializedTargetHandle> context = std::nullopt,
        std::shared_ptr<const IExposedReferenceResolver> exposedReferenceResolver = {});

    void Update();
    /**
     * @brief Refreshes changed targets once while preserving pending edits and live previews.
     * @return Whether the new target state was synchronized successfully.
     */
    [[nodiscard]] bool UpdateIfRequiredOrScript();
    // Retained under the historical name for callers ported from the external
    // editor; the external API marks this spelling obsolete in favour of
    // UpdateIfRequiredOrScript().
    [[nodiscard]] bool UpdateIfDirtyOrScript();

    [[nodiscard]] bool IsValid() const;
    [[nodiscard]] uint64_t GetGeneration() const;
    [[nodiscard]] SerializedVersionStamp GetVersion() const;
    /**
     * @brief Tracks changes to the serialized values, schema and object references across updates.
     * @return A revision local to the current binding, or zero for an invalid object.
     */
    [[nodiscard]] uint64_t GetContentRevision() const;
    [[nodiscard]] const NLS::Engine::SerializedByteStream* GetPrimaryByteStream() const;
    [[nodiscard]] std::vector<SerializedTargetHandle> GetTargetHandles() const;
    [[nodiscard]] std::vector<SerializedTargetHandle> GetTargetObjects() const { return GetTargetHandles(); }
    [[nodiscard]] const SerializedTargetSet& GetTargetSet() const;
    [[nodiscard]] const SerializedTargetHandle* GetTargetObject() const;
    [[nodiscard]] const SerializedTargetHandle* GetContext() const;
    void SetContext(std::optional<SerializedTargetHandle> context);
    [[nodiscard]] std::optional<SerializedTargetHandle> ResolveExposedReference(
        const SerializedProperty& property) const;
    // Equivalent to the external editor's SerializedProperty.exposedReferenceValue setter:
    // with a context resolver the value belongs to that table, otherwise the
    // serialized ExposedReference default is staged in this object.
    [[nodiscard]] bool SetResolvedExposedReference(
        const SerializedProperty& property,
        std::optional<SerializedTargetHandle> target);

    [[nodiscard]] SerializedProperty FindProperty(std::string_view path) const;
    [[nodiscard]] SerializedProperty GetIterator() const;
    [[nodiscard]] SerializedEditSession BeginEditSession(std::string_view path);
    [[nodiscard]] bool CopyFromSerializedProperty(const SerializedProperty& source);
    [[nodiscard]] bool CopyFromSerializedPropertyIfDifferent(const SerializedProperty& source);
    [[nodiscard]] const SerializedSchema& GetSchema() const;

    [[nodiscard]] bool HasModifiedProperties() const;
    // Opt-in live editing for Inspector controls. Keeps the original streams
    // until Apply commits one undo entry or Discard restores the preview.
    [[nodiscard]] bool PreviewModifiedProperties();
    /**
     * @brief Commit staged edits as one undoable operation.
     * @param undoStep Optional label for a discrete step that must not merge with adjacent edits.
     * @return True if the changes were committed.
     * @note A live edit keeps the undo step established by its preview session.
     */
    [[nodiscard]] bool ApplyModifiedProperties(std::string_view undoStep = {});
    [[nodiscard]] bool ApplyModifiedPropertiesWithoutUndo();
    void DiscardModifiedProperties();
    void SetIsDifferentCacheDirty() const;

    [[nodiscard]] bool IsEditingMultipleObjects() const;
    [[nodiscard]] size_t GetMaxArraySizeForMultiEditing() const;
    void SetMaxArraySizeForMultiEditing(size_t maxSize);
    void SetInspectorMode(SerializedInspectorMode mode);
    [[nodiscard]] SerializedInspectorMode GetInspectorMode() const;
    [[nodiscard]] std::string GetLastError() const;

private:
    friend class SerializedProperty;
    friend class SerializedEditSession;

    std::shared_ptr<State> m_state;
    std::shared_ptr<const void> m_lifetime=std::make_shared<int>();
};

} // namespace NLS::Editor

#include "Serialization/SerializedProperty.h"

namespace NLS::Editor
{
// A continuous Inspector edit (slider, drag, gizmo) owns one before snapshot
// and commits through the same SerializedObject Apply boundary. Preview may be
// called repeatedly; Cancel restores the staged/live preview and never adds a
// history entry.
class SerializedEditSession final
{
public:
    SerializedEditSession() = default;
    [[nodiscard]] bool IsActive() const noexcept;
    [[nodiscard]] const SerializedProperty& GetProperty() const { return m_property; }
    bool Preview(const meta::Variant& value);
    bool Commit();
    bool Cancel();

private:
    SerializedEditSession(SerializedObject* owner, SerializedProperty property);
    SerializedObject* m_owner = nullptr;
    SerializedProperty m_property;
    std::weak_ptr<SerializedObject::State> m_ownerState;
    std::weak_ptr<const void> m_ownerLifetime;
    uint64_t m_updateEpoch=0, m_dataRevision=0, m_schemaGeneration=0;
    bool m_active = false;

    friend class SerializedObject;
};
} // namespace NLS::Editor
