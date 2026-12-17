#include "Serialize/ObjectArchive.h"

#include "Reflection/Field.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Reflection/Type.h"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace NLS::Core
{
namespace
{
std::vector<meta::Field> GetSerializableFields(const meta::Type& type)
{
    if (!type.IsValid())
        throw std::invalid_argument("Object archive requires a reflected value.");

    if (type.GetReflectedBaseKey() != meta::InvalidTypeKey)
        return type.GetAllFields();
    return type.GetFields();
}

void ValidateObjectValue(const meta::Variant& value)
{
    if (!value.IsValid())
        throw std::invalid_argument("Object archive cannot transfer an invalid reflected value.");
}
}

bool IncludeInGameRelease(const meta::Field& field)
{
    const auto& metadata = field.GetMeta();
    const auto* intent = metadata.GetProperty<meta::SerializationIntent>();
    return !metadata.HasTag("EditorOnly") && !metadata.HasTag("Transient") && (!intent || intent->GetIntent() != meta::SerializationFieldIntent::Transient);
}

ObjectArchive::ObjectArchive(TransferBase& backend) noexcept
    : m_backend(backend)
{
}

ArchiveMode ObjectArchive::GetMode() const noexcept
{
    return m_backend.GetMode();
}

bool ObjectArchive::IsReading() const noexcept
{
    return GetMode() == ArchiveMode::Read;
}

bool ObjectArchive::IsWriting() const noexcept
{
    return GetMode() == ArchiveMode::Write;
}

bool ObjectArchive::IsGameRelease() const noexcept
{
    return IsWriting() && m_backend.GetPurpose() == TransferPurpose::GameRelease;
}

bool ObjectArchive::HasField(const std::string_view name) const
{
    return m_backend.HasField(name);
}

bool ObjectArchive::IsNullField(const std::string_view name) const
{
    return m_backend.IsNullField(name);
}

std::vector<std::string> ObjectArchive::GetFieldNames() const
{
    return m_backend.GetFieldNames();
}

void ObjectArchive::ValidateObjectFields(const meta::Variant& value) const
{
    ValidateObjectFields(value, {});
}

void ObjectArchive::ValidateObjectFields(const meta::Variant& value,
    const std::initializer_list<std::string_view> additionalFields) const
{
    if (!IsReading())
        return;

    ValidateObjectValue(value);
    const auto fields = GetSerializableFields(value.GetType());
    for (const auto& name : GetFieldNames())
    {
        if (std::find(additionalFields.begin(), additionalFields.end(), name) != additionalFields.end())
            continue;
        const auto field = std::find_if(fields.begin(), fields.end(), [&](const meta::Field& candidate)
        {
            if (candidate.GetName() == name)
                return true;
            const auto* previous = candidate.GetMeta().GetProperty<meta::FormerlySerializedAs>();
            return previous && previous->name == name;
        });
        if (field == fields.end() && !m_backend.SkipUnknownField(name))
            throw std::invalid_argument("Unknown archive field: " + name);
    }
}

void ObjectArchive::TransferNullField(const std::string_view name)
{
    if (IsWriting())
    {
        m_backend.WriteNullField(name);
        return;
    }
    if (!HasField(name) || !IsNullField(name))
        throw std::invalid_argument("Expected a null archive field: " + std::string(name));
}

void ObjectArchive::TransferRoot(meta::Variant& value)
{
    ValidateObjectValue(value);
    if (IsReading())
        m_backend.ReadRoot(value);
    else
        m_backend.WriteRoot(value);
}

void ObjectArchive::TransferRoot(const meta::Variant& value)
{
    ValidateObjectValue(value);
    if (IsReading())
        throw std::invalid_argument("Cannot read an archive into a const reflected value.");
    m_backend.WriteRoot(value);
}

void ObjectArchive::TransferField(const std::string_view name, meta::Variant& value)
{
    ValidateObjectValue(value);
    if (IsReading())
        m_backend.ReadField(name, value);
    else
        m_backend.WriteField(name, value);
}

void ObjectArchive::TransferField(const std::string_view name, const meta::Variant& value)
{
    ValidateObjectValue(value);
    if (IsReading())
        throw std::invalid_argument("Cannot read an archive into a const reflected field.");
    m_backend.WriteField(name, value);
}

void ObjectArchive::TransferCurrent(meta::Variant& value)
{
    ValidateObjectValue(value);
    if (IsReading())
        m_backend.ReadCurrent(value);
    else
        m_backend.WriteCurrent(value);
}

void ObjectArchive::TransferCurrent(const meta::Variant& value)
{
    ValidateObjectValue(value);
    if (IsReading())
        throw std::invalid_argument("Cannot read an archive into a const current value.");
    m_backend.WriteCurrent(value);
}

bool ObjectArchive::BeginObjectField(const std::string_view name)
{
    return m_backend.BeginObjectField(name);
}

void ObjectArchive::EndObject()
{
    m_backend.EndObject();
}

void ObjectArchive::TransferObject(meta::Variant& value)
{
    TransferObject(value, {});
}

void ObjectArchive::TransferObject(meta::Variant& value,
    const std::initializer_list<std::string_view> customFields)
{
    ValidateObjectValue(value);
    if (IsReading())
        ValidateObjectFields(value, customFields);

    const auto fields = GetSerializableFields(value.GetType());
    for (const auto& field : fields)
    {
        if (IsGameRelease() && !IncludeInGameRelease(field))
            continue;
        if (std::find(customFields.begin(), customFields.end(), field.GetName()) != customFields.end())
            continue;
        auto fieldValue = field.GetValueReference(value);
        if (!fieldValue.IsValid())
            throw std::invalid_argument("Cannot access reflected archive field: " + field.GetName());
        if (IsReading() && field.IsReadOnly())
            continue;
        auto fieldName = std::string_view(field.GetName());
        if (IsReading() && !HasField(fieldName))
        {
            if (const auto* previous = field.GetMeta().GetProperty<meta::FormerlySerializedAs>();
                previous && HasField(previous->name))
                fieldName = previous->name;
        }
        TransferField(fieldName, fieldValue);
    }
}

void ObjectArchive::TransferObject(const meta::Variant& value)
{
    TransferObject(value, {});
}

void ObjectArchive::TransferObject(const meta::Variant& value,
    const std::initializer_list<std::string_view> customFields)
{
    ValidateObjectValue(value);
    if (IsReading())
        throw std::invalid_argument("Cannot read an archive into a const reflected object.");

    const auto fields = GetSerializableFields(value.GetType());
    for (const auto& field : fields)
    {
        if (IsGameRelease() && !IncludeInGameRelease(field))
            continue;
        if (std::find(customFields.begin(), customFields.end(), field.GetName()) != customFields.end())
            continue;
        const auto fieldValue = field.GetValueReference(value);
        if (!fieldValue.IsValid())
            throw std::invalid_argument("Cannot access reflected archive field: " + field.GetName());
        TransferField(field.GetName(), fieldValue);
    }
}
}
