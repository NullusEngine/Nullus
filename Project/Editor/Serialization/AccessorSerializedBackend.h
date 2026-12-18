#pragma once

#include <mutex>
#include <memory>

#include "Serialization/SerializedObject.h"

namespace NLS::Editor
{
class AccessorSerializedBackend final : public ISerializedTargetBackend
{
public:
    [[nodiscard]] static std::shared_ptr<AccessorSerializedBackend> Create();
    // A deliberately narrow stream for component chrome (`enabled`). It keeps
    // the component card header on the canonical SerializedObject path without
    // exposing that synthetic field to a component editor's body iterator.
    [[nodiscard]] static std::shared_ptr<AccessorSerializedBackend> CreateComponentHeader();
    [[nodiscard]] static bool Supports(const SerializedTargetSet& targets);
    [[nodiscard]] static bool SupportsComponentHeader(const SerializedTargetSet& targets);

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

    // Writes readable/writable reflected fields synchronously and can restore
    // them from the captured Variants, so this backend may take part in an
    // all-or-nothing multi-target edit.
    [[nodiscard]] SerializedBatchCapability GetBatchCapability() const override
    {
        return SerializedBatchCapability::SynchronousRecoverable;
    }

private:
    explicit AccessorSerializedBackend(bool componentHeaderOnly)
        : m_componentHeaderOnly(componentHeaderOnly)
    {
    }

    struct FieldLayout;
    // libc++ has no std::atomic<std::shared_ptr<T>> specialisation, so the cached layout is
    // guarded by a mutex. It is read once per serialization pass, where the lock is not
    // measurable.
    mutable std::mutex m_layoutMutex;
    mutable std::shared_ptr<const FieldLayout> m_layout;
    bool m_componentHeaderOnly = false;
};
} // namespace NLS::Editor
