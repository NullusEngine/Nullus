#pragma once

#include <memory>

#include "Serialization/SerializedObject.h"

namespace NLS::Editor
{
// Canonical native-object backend for SerializedObject. It consumes stable
// targets and reflected fields directly, never PropertyNode callbacks.
class NativeReflectionSerializedBackend final : public ISerializedTargetBackend
{
public:
    [[nodiscard]] static std::shared_ptr<NativeReflectionSerializedBackend> Create();

    NLS::Engine::TypeTreeResult BuildTypeTree(
        const SerializedTargetSet& targets,
        SerializedInspectorMode mode) const override;
    NLS::Engine::StreamResult SerializeTarget(
        const SerializedTargetHandle& target,
        std::shared_ptr<const NLS::Engine::SerializedTypeTree> schema,
        NLS::Engine::SerializedReferenceTable& references) const override;
    ValidationResult ValidateAndNormalize(
        const SerializedTargetHandle& target,
        std::span<const SerializedPropertyPath> modifiedPaths,
        NLS::Engine::SerializedByteStream& stream) const override;
    ApplyResult DeserializeTarget(
        const SerializedTargetHandle& target,
        const NLS::Engine::SerializedByteStream& stream,
        const UndoExecutionContext& context) const override;
    SerializedVersionStamp GetVersion(const SerializedTargetHandle& target) const override;

    // Reflected field writes are synchronous in-memory operations that can be
    // restored from the captured field values, so this backend qualifies for a
    // multi-target all-or-nothing edit.
    [[nodiscard]] SerializedBatchCapability GetBatchCapability() const override
    {
        return SerializedBatchCapability::SynchronousRecoverable;
    }

    /**
     * @brief Tracks reflected values whose owners allow writes outside the serialized editing API.
     * @param value Reflected value, including nested fields and array items.
     * @return Content fingerprint independent of the address of the temporary variant.
     */
    [[nodiscard]] static uint64_t GetValueRevision(const meta::Variant& value);
    [[nodiscard]] static Object* Resolve(const SerializedTargetHandle& target);
};
} // namespace NLS::Editor
