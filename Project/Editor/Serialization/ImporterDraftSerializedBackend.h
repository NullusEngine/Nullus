#pragma once

#include <memory>

#include "Serialization/SerializedObject.h"

namespace NLS::Editor
{
// Native byte-stream backend for the editable importer draft. The draft is
// intentionally separate from the persisted .meta file: property Apply only
// changes this staged editor model, while the existing Apply/Reimport action
// owns the asynchronous disk transaction.
class ImporterDraftSerializedBackend final : public ISerializedTargetBackend
{
public:
    [[nodiscard]] static std::shared_ptr<ImporterDraftSerializedBackend> Create();
    [[nodiscard]] static bool Supports(const SerializedTargetSet& targets);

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

    // The draft is an in-memory settings map replaced as a whole, so a failed
    // write leaves the previous map intact and a restore is an exact map swap.
    // This is the multi-target importer-edit path (one selection editing several
    // drafts), which is why it must qualify.
    [[nodiscard]] SerializedBatchCapability GetBatchCapability() const override
    {
        return SerializedBatchCapability::SynchronousRecoverable;
    }
};
} // namespace NLS::Editor
