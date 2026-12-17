#pragma once

#include <functional>
#include <memory>

#include "Serialization/SerializedObject.h"

namespace NLS::Render
{
class Material;
}

namespace NLS::Editor
{
// Canonical byte-stream backend for live Material assets. Property Apply
// updates the in-memory material immediately; Save/Reload remain explicit
// asset actions owned by AssetTargetAdapter.
class MaterialSerializedBackend final : public ISerializedTargetBackend
{
public:
    [[nodiscard]] static std::shared_ptr<MaterialSerializedBackend> Create();
    [[nodiscard]] static bool Supports(const SerializedTargetSet& targets);

#if defined(NLS_ENABLE_TEST_HOOKS)
    // Unit tests exercise the production stream backend with stack-owned
    // Materials, without constructing the full Editor Context.
    using TargetResolverForTesting = std::function<NLS::Render::Material*(
        const SerializedTargetHandle&)>;
    static void SetTargetResolverForTesting(TargetResolverForTesting resolver);
#endif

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
};
} // namespace NLS::Editor
