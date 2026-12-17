#include "Serialization/NativeReflectionSerializedBackend.h"

#include <algorithm>
#include <functional>

#include <Object/Object.h>
#include <Reflection/ArrayWrapper.h>
#include <Reflection/Field.h>
#include <Reflection/Argument.h>
#include <Serialize/NativeSerializedStream.h>
#include <Serialize/ObjectGraphObjectRef.h>

#include "Assets/AssetImporterRegistry.h"
#include "Inspector/EditorObjectResolver.h"
#include "Inspector/InspectorTypes.h"

namespace NLS::Editor
{
namespace
{
using Engine::NativeSerializedStreamCodec;
using Engine::SerializedByteStream;
using Engine::SerializedReferenceTable;

uint64_t CombineRevision(uint64_t seed, uint64_t value)
{
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6u) + (seed >> 2u));
}
bool SameType(const meta::Type& left, const meta::Type& right)
{
    return left.IsValid() && right.IsValid() && (left == right || left.GetID() == right.GetID());
}

std::string RootFieldName(const Engine::SerializedTypeTree& schema, std::string_view path)
{
    const auto rootPath = schema.GetPath(schema.GetRoot());
    if (!rootPath.empty() && path.size() > rootPath.size() && path.starts_with(rootPath) && path[rootPath.size()] == '.')
        path.remove_prefix(rootPath.size() + 1);
    const auto dot = path.find('.');
    const auto array = path.find(".Array");
    const auto end = (std::min)(
        dot == std::string_view::npos ? path.size() : dot,
        array == std::string_view::npos ? path.size() : array);
    return std::string(path.substr(0u, end));
}
} // namespace

std::shared_ptr<NativeReflectionSerializedBackend> NativeReflectionSerializedBackend::Create()
{
    return std::make_shared<NativeReflectionSerializedBackend>();
}

Object* NativeReflectionSerializedBackend::Resolve(const SerializedTargetHandle& target)
{
    // Asset importers are plain editor-side reflected values, not NLS::Object
    // instances, so they are handled by ImporterDraftSerializedBackend instead.
    if (!target.IsObjectTarget())
        return nullptr;
    // Same shared resolver as the Inspector adapter.
    return EditorObjectResolver::Resolve(
        target, ObjectResolutionMode::IdentifierThenCache);
}

Engine::TypeTreeResult NativeReflectionSerializedBackend::BuildTypeTree(
    const SerializedTargetSet& targets,
    const SerializedInspectorMode mode) const
{
    if (targets.Empty())
        return {nullptr, "SerializedObject requires at least one reflected target."};
    auto* first = Resolve(targets.targets.front());
    if (first == nullptr)
        return {nullptr, "Serialized reflected target is no longer valid."};
    const auto type = first->GetType();
    for (const auto& target : targets.targets)
    {
        const auto* object = Resolve(target);
        if (object == nullptr || !SameType(object->GetType(), type))
            return {nullptr, "Multi-object SerializedObject requires compatible reflected target types."};
    }
    auto tree = NativeSerializedStreamCodec::BuildTypeTree(
        type, {"", mode != SerializedInspectorMode::Normal});
    if (tree == nullptr)
        return {nullptr, "Failed to build the reflected SerializedObject TypeTree."};
    return {std::move(tree), {}};
}

Engine::StreamResult NativeReflectionSerializedBackend::SerializeTarget(
    const SerializedTargetHandle& target,
    std::shared_ptr<const Engine::SerializedTypeTree> schema,
    SerializedReferenceTable& references) const
{
    auto* object = Resolve(target);
    if (object == nullptr || schema == nullptr)
        return {nullptr, "Serialized reflected target is no longer valid."};
    meta::Variant source(object, meta::variant_policy::WrapObject{});
    std::vector<uint8_t> bytes;
    std::string error;
    if (!NativeSerializedStreamCodec::EncodeVariant(source, *schema, references, bytes, &error))
        return {nullptr, error.empty() ? "Failed to encode reflected target." : std::move(error)};
    auto stream = std::make_shared<SerializedByteStream>(std::move(schema));
    stream->SetBytes(std::move(bytes));
    stream->SetReferences(std::make_shared<SerializedReferenceTable>(references));
    return {std::move(stream), {}};
}

ValidationResult NativeReflectionSerializedBackend::ValidateAndNormalize(
    const SerializedTargetHandle& target,
    const std::span<const SerializedPropertyPath> modifiedPaths,
    SerializedByteStream& stream) const
{
    const auto* object = Resolve(target);
    if (object == nullptr || stream.GetSchema() == nullptr)
        return ValidationResult::Failure("Serialized reflected target is no longer valid.");
    for (const auto& path : modifiedPaths)
    {
        const auto field = object->GetType().GetField(RootFieldName(*stream.GetSchema(), path.ToString()));
        if (!field.IsValid() || field.IsReadOnly() || !NativeSerializedStreamCodec::ResolveCursor(std::make_shared<SerializedByteStream>(stream), path.ToString()).has_value())
        {
            return ValidationResult::Failure(
                "Serialized reflected property is no longer writable: " + path.ToString());
        }
    }
    return ValidationResult::Success();
}

ApplyResult NativeReflectionSerializedBackend::DeserializeTarget(
    const SerializedTargetHandle& target,
    const SerializedByteStream& stream,
    const UndoExecutionContext&) const
{
    auto* object = Resolve(target);
    const auto schema = stream.GetSchema();
    if (object == nullptr || schema == nullptr)
        return ApplyResult::Failure("Serialized reflected target is no longer valid.");

    struct PendingField
    {
        std::string name;
        meta::Variant value;
    };
    std::vector<PendingField> pending;
    const auto references = stream.GetReferences() != nullptr ? *stream.GetReferences() : SerializedReferenceTable{};
    auto streamCopy = std::make_shared<SerializedByteStream>(stream);
    for (auto node = schema->GetFirstChild(schema->GetRoot()); node != nullptr;
         node = schema->GetNextSibling(node->id))
    {
        const auto field = object->GetType().GetField(node->serializedName);
        if (!field.IsValid() || field.IsReadOnly())
            continue;
        const auto cursor = NativeSerializedStreamCodec::ResolveCursor(streamCopy, schema->GetPath(node->id));
        const auto valueTree = NativeSerializedStreamCodec::BuildTypeTree(field.GetType(), {"value", false});
        if (!cursor.has_value() || valueTree == nullptr)
            return ApplyResult::Failure("Serialized reflected field is unavailable: " + node->serializedName);
        std::vector<uint8_t> bytes(cursor->GetByteSize());
        std::string error;
        if (!cursor->Read(bytes.data(), bytes.size()))
            return ApplyResult::Failure("Serialized reflected field is truncated: " + node->serializedName);
        const auto decoded = NativeSerializedStreamCodec::DecodeVariant(
            bytes, *valueTree, field.GetType(), references, &error, cursor->GetByteOffset());
        if (!decoded.has_value() || !decoded->IsValid())
            return ApplyResult::Failure(error.empty() ? "Failed to decode reflected field." : error);
        pending.push_back({node->serializedName, *decoded});
    }

    meta::Variant instance(object, meta::variant_policy::WrapObject{});
    std::vector<PendingField> before;
    before.reserve(pending.size());
    for (const auto& value : pending)
    {
        const auto field = object->GetType().GetField(value.name);
        before.push_back({value.name, field.GetValue(instance)});
        if (!field.SetValue(instance, value.value))
        {
            for (auto rollback = before.rbegin(); rollback != before.rend(); ++rollback)
                static_cast<void>(object->GetType().GetField(rollback->name).SetValue(instance, rollback->value));
            return ApplyResult::Failure("Serialized reflected field rejected the decoded value: " + value.name);
        }
    }
    return ApplyResult::Success();
}

uint64_t NativeReflectionSerializedBackend::GetValueRevision(const meta::Variant& value)
{
    if (!value.IsValid())
        return 0u;
    const auto type = value.GetType();
    if (!type.IsValid())
        return 0u;

    uint64_t hash = CombineRevision(type.GetID(), type.GetGeneration());
    if (value.IsArray())
    {
        const auto items = value.GetArray();
        hash = CombineRevision(hash, items.Size());
        for (size_t i = 0; i < items.Size(); ++i)
            hash = CombineRevision(hash, GetValueRevision(items.GetValue(i)));
        return hash;
    }
    if (type.IsPointer())
        return CombineRevision(hash, reinterpret_cast<uintptr_t>(value.GetRawPointer()));
    if (type.GetKind() == meta::TypeKind::String)
        return CombineRevision(hash, std::hash<std::string_view>{}(value.GetValue<std::string>()));

    const auto& fields = type.GetFields();
    if (!fields.empty() && !type.IsEnum())
    {
        for (const auto& field : fields)
        {
            if (field.IsValid())
                hash = CombineRevision(hash, GetValueRevision(field.GetValue(value)));
        }
        return hash;
    }

    // The codec stores leaf scalars and object handles by value. Never include a container's storage address.
    const auto* data = static_cast<const char*>(value.GetRawPointer());
    if (data && type.GetSize() && (type.IsPrimitive() || type.IsEnum() || type.GetKind() == meta::TypeKind::ObjectReference || Engine::Internal::IsObjectRefTypeName(type) || type.GetKind() == meta::TypeKind::LayerMask))
        return CombineRevision(hash, std::hash<std::string_view>{}({data, type.GetSize()}));
    return CombineRevision(hash, std::hash<std::string>{}(value.ToString()));
}
SerializedVersionStamp NativeReflectionSerializedBackend::GetVersion(
    const SerializedTargetHandle& target) const
{
    auto* object = Resolve(target);
    if (!object)
        return {};
    const auto type = object->GetType();
    const auto schema = CombineRevision(type.GetID(), type.GetGeneration());
    const auto identity = CombineRevision(static_cast<uint64_t>(object->GetInstanceID()), object->GetGeneration());
    meta::Variant instance(object, meta::variant_policy::WrapObject{});
    auto data = identity;
    for (const auto& field : type.GetFields())
    {
        if (field.IsValid())
            data = CombineRevision(data, GetValueRevision(field.GetValue(instance)));
    }
    return {data, schema, schema};
}
} // namespace NLS::Editor
