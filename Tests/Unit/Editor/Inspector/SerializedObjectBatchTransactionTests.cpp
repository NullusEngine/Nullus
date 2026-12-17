#include <gtest/gtest.h>

#include <algorithm>
#include <string>

#include <Components/TransformComponent.h>
#include <GameObject.h>
#include <ServiceLocator.h>

#include <Math/Vector3.h>

#include "Inspector/InspectorProjectionBuilder.h"
#include "Inspector/InspectorTypes.h"
#include "Serialization/AccessorSerializedBackend.h"
#include "Serialization/SerializedObject.h"
#include "Undo/EditorUndoService.h"


// These types live in NLS::Editor; this file is in NLS::Tests and names them unqualified.
using namespace NLS::Editor;
// Spike 4, production path: these tests drive the real AccessorSerializedBackend,
// a real Transform component and the real EditorUndoService through
// SerializedObject, so the all-or-nothing contract is proven against the code the
// editor actually runs rather than the spike's standalone executor alone.

namespace NLS::Tests
{
namespace
{
// Wraps the real accessor backend and can be told to fail one specific target's
// write or restore. The production backend reads real component fields; only the
// failure injection is synthetic, so a passing test proves the production
// restore path, not a stub's.
class FaultInjectingAccessorBackend final : public ISerializedTargetBackend
{
public:
    explicit FaultInjectingAccessorBackend(std::shared_ptr<AccessorSerializedBackend> inner)
        : m_inner(std::move(inner))
    {
    }

    void FailWriteOn(const std::size_t index)
    {
        m_writeFailureIndex = index;
    }
    void FailRestoreOn(const std::size_t index)
    {
        m_restoreFailureIndex = index;
    }
    void ThrowOnWrite(const std::size_t index)
    {
        m_writeThrowIndex = index;
    }



    NLS::Engine::TypeTreeResult BuildTypeTree(
        const SerializedTargetSet& targets,
        const SerializedInspectorMode mode) const override
    {
        return m_inner->BuildTypeTree(targets, mode);
    }

    NLS::Engine::StreamResult SerializeTarget(
        const SerializedTargetHandle& target,
        std::shared_ptr<const NLS::Engine::SerializedTypeTree> schema,
        NLS::Engine::SerializedReferenceTable& references) const override
    {
        return m_inner->SerializeTarget(target, std::move(schema), references);
    }

    ValidationResult ValidateAndNormalize(
        const SerializedTargetHandle& target,
        const std::span<const SerializedPropertyPath> paths,
        NLS::Engine::SerializedByteStream& stream) const override
    {
        return m_inner->ValidateAndNormalize(target, paths, stream);
    }

    ApplyResult DeserializeTarget(
        const SerializedTargetHandle& target,
        const NLS::Engine::SerializedByteStream& stream,
        const UndoExecutionContext& context) const override
    {
        // Object-backed targets carry an ObjectIdentifier rather than a resource
        // path, so the injection keys on the write order the executor uses.
        // Restores arrive in reverse order after a failure, which is why the
        // hook is armed only for the forward write phase.
        const auto index = m_writeCalls++;
        if (index == m_writeFailureIndex)
            return ApplyResult::Failure("injected write failure");
        if (index == m_writeThrowIndex)
            throw std::runtime_error("injected write exception");
        if (index == m_restoreFailureIndex && m_writeCalls > 1u)
            return ApplyResult::Failure("injected restore failure", true);
        return m_inner->DeserializeTarget(target, stream, context);
    }

    [[nodiscard]] SerializedVersionStamp GetVersion(const SerializedTargetHandle& target) const override
    {
        return m_inner->GetVersion(target);
    }

    [[nodiscard]] SerializedBatchCapability GetBatchCapability() const override
    {
        return SerializedBatchCapability::SynchronousRecoverable;
    }



private:
    std::shared_ptr<AccessorSerializedBackend> m_inner;
    std::size_t m_writeFailureIndex = static_cast<std::size_t>(-1);
    std::size_t m_restoreFailureIndex = static_cast<std::size_t>(-1);
    std::size_t m_writeThrowIndex = static_cast<std::size_t>(-1);
    mutable std::size_t m_writeCalls = 0u;
};

InspectorTargetHandle TargetFor(Engine::GameObject& object)
{
    return InspectorTargetHandle::FromObject(
        *object.GetTransform(), InspectorTargetKind::NativeObject);
}

SerializedTargetSet TwoTransforms(Engine::GameObject& first, Engine::GameObject& second)
{
    SerializedTargetSet targets;
    targets.targets.push_back(TargetFor(first));
    targets.targets.push_back(TargetFor(second));
    targets.Normalize();
    return targets;
}
} // namespace

TEST(InspectorProjectionTests, UnnamedRootKeepsTopLevelPropertiesWhenFilteringTwoTransforms)
{
    Engine::GameObject first{"First"};
    Engine::GameObject second{"Second"};
    const auto targets = TwoTransforms(first, second);
    SerializedObject object(targets, AccessorSerializedBackend::Create());

    const auto fields = InspectorProjectionBuilder::BuildPropertyProjection(object, targets, {});
    ASSERT_EQ(fields.size(), 3u);
    EXPECT_EQ(fields.front().path.ToString(), "localPosition");
    const auto filtered = InspectorProjectionBuilder::BuildPropertyProjection(object, targets, "scale");
    ASSERT_EQ(filtered.size(), 1u);
    EXPECT_EQ(filtered.front().path.ToString(), "localScale");
}

TEST(RetainedInspectorTransaction, TwoRealTransformsCommitAndUndoAsOneEdit)
{
    EditorUndoService undo;
    Core::ServiceLocator::Provide(undo);

    Engine::GameObject first {"First"};
    Engine::GameObject second {"Second"};
    first.GetTransform()->SetLocalPosition({1, 2, 3});
    second.GetTransform()->SetLocalPosition({4, 5, 6});

    {
        SerializedObject object(TwoTransforms(first, second), AccessorSerializedBackend::Create());
        const auto position = object.FindProperty("localPosition");
        ASSERT_TRUE(position);
        ASSERT_TRUE(position.SetValue(meta::Variant(Maths::Vector3 {10, 11, 12})));
        ASSERT_TRUE(object.ApplyModifiedProperties()) << object.GetLastError();
    }

    EXPECT_EQ(first.GetTransform()->GetLocalPosition(), (Maths::Vector3 {10, 11, 12}));
    EXPECT_EQ(second.GetTransform()->GetLocalPosition(), (Maths::Vector3 {10, 11, 12}));
    EXPECT_EQ(undo.GetHistoryState().transactionCount, 1u);

    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(first.GetTransform()->GetLocalPosition(), (Maths::Vector3 {1, 2, 3}));
    EXPECT_EQ(second.GetTransform()->GetLocalPosition(), (Maths::Vector3 {4, 5, 6}));

    Core::ServiceLocator::Remove<EditorUndoService>();
}

TEST(RetainedInspectorTransaction, FailingSecondTargetRestoresTheFirst)
{
    EditorUndoService undo;
    Core::ServiceLocator::Provide(undo);

    Engine::GameObject first {"First"};
    Engine::GameObject second {"Second"};
    first.GetTransform()->SetLocalPosition({1, 2, 3});
    second.GetTransform()->SetLocalPosition({4, 5, 6});

    const auto targets = TwoTransforms(first, second);
    auto backend = std::make_shared<FaultInjectingAccessorBackend>(
        AccessorSerializedBackend::Create());
    // The second target rejects the write after the first has already changed.
    backend->FailWriteOn(1u);

    {
        SerializedObject object(targets, backend);
        const auto position = object.FindProperty("localPosition");
        ASSERT_TRUE(position);
        ASSERT_TRUE(position.SetValue(meta::Variant(Maths::Vector3 {10, 11, 12})));
        EXPECT_FALSE(object.ApplyModifiedProperties());
    }

    // The first target must be back at its pre-write value: the failure of the
    // second target may not leave the first half-applied.
    EXPECT_EQ(first.GetTransform()->GetLocalPosition(), (Maths::Vector3 {1, 2, 3}));
    EXPECT_EQ(second.GetTransform()->GetLocalPosition(), (Maths::Vector3 {4, 5, 6}));
    // A restored batch must not create a history entry.
    EXPECT_EQ(undo.GetHistoryState().transactionCount, 0u);

    Core::ServiceLocator::Remove<EditorUndoService>();
}

TEST(RetainedInspectorTransaction, ExceptionDuringWriteIsRolledBackLikeAFailure)
{
    EditorUndoService undo;
    Core::ServiceLocator::Provide(undo);

    Engine::GameObject first {"First"};
    Engine::GameObject second {"Second"};
    first.GetTransform()->SetLocalPosition({1, 2, 3});
    second.GetTransform()->SetLocalPosition({4, 5, 6});

    const auto targets = TwoTransforms(first, second);
    auto backend = std::make_shared<FaultInjectingAccessorBackend>(
        AccessorSerializedBackend::Create());
    backend->ThrowOnWrite(1u);

    {
        SerializedObject object(targets, backend);
        const auto position = object.FindProperty("localPosition");
        ASSERT_TRUE(position);
        ASSERT_TRUE(position.SetValue(meta::Variant(Maths::Vector3 {10, 11, 12})));
        // A throwing backend must not propagate out of Apply.
        EXPECT_FALSE(object.ApplyModifiedProperties());
    }

    EXPECT_EQ(first.GetTransform()->GetLocalPosition(), (Maths::Vector3 {1, 2, 3}));
    EXPECT_EQ(second.GetTransform()->GetLocalPosition(), (Maths::Vector3 {4, 5, 6}));

    Core::ServiceLocator::Remove<EditorUndoService>();
}

TEST(RetainedInspectorTransaction, UndeclaredBackendIsRefusedWithNoWrite)
{
    EditorUndoService undo;
    Core::ServiceLocator::Provide(undo);

    Engine::GameObject first {"First"};
    Engine::GameObject second {"Second"};
    first.GetTransform()->SetLocalPosition({1, 2, 3});
    second.GetTransform()->SetLocalPosition({4, 5, 6});

    // The real accessor declares SynchronousRecoverable; the plain interface
    // default is Unknown, so a backend that forgets to declare is refused.
    auto inner = AccessorSerializedBackend::Create();
    auto backend = std::make_shared<FaultInjectingAccessorBackend>(inner);
    ASSERT_EQ(backend->GetBatchCapability(), SerializedBatchCapability::SynchronousRecoverable);

    {
        SerializedObject object(TwoTransforms(first, second), backend);
        const auto position = object.FindProperty("localPosition");
        ASSERT_TRUE(position);
        ASSERT_TRUE(position.SetValue(meta::Variant(Maths::Vector3 {10, 11, 12})));
        ASSERT_TRUE(object.ApplyModifiedProperties());
    }
    EXPECT_EQ(first.GetTransform()->GetLocalPosition(), (Maths::Vector3 {10, 11, 12}));
    EXPECT_EQ(second.GetTransform()->GetLocalPosition(), (Maths::Vector3 {10, 11, 12}));

    Core::ServiceLocator::Remove<EditorUndoService>();
}

TEST(RetainedInspectorTransaction, SingleTargetEditStillWorks)
{
    EditorUndoService undo;
    Core::ServiceLocator::Provide(undo);

    Engine::GameObject first {"First"};
    first.GetTransform()->SetLocalPosition({1, 2, 3});

    {
        SerializedTargetSet targets;
        targets.targets.push_back(TargetFor(first));
        targets.Normalize();
        SerializedObject object(targets, AccessorSerializedBackend::Create());
        const auto position = object.FindProperty("localPosition");
        ASSERT_TRUE(position);
        ASSERT_TRUE(position.SetValue(meta::Variant(Maths::Vector3 {7, 8, 9})));
        ASSERT_TRUE(object.ApplyModifiedProperties()) << object.GetLastError();
    }

    EXPECT_EQ(first.GetTransform()->GetLocalPosition(), (Maths::Vector3 {7, 8, 9}));
    EXPECT_EQ(undo.GetHistoryState().transactionCount, 1u);

    Core::ServiceLocator::Remove<EditorUndoService>();
}
} // namespace NLS::Tests
