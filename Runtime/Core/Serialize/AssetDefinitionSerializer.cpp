#include "Serialize/AssetDefinitionSerializer.h"
#include "Serialize/BinaryTransfer.h"
#include "Core/Filesystem/FileSystem.h"

#include "Filesystem/FileSystemQuery.h"

#include "Assets/Asset.h"
#include "Assets/AssetTypeRegistry.h"
#include "Json/json.hpp"
#include "Serialize/ObjectArchive.h"
#include "Serialize/Serializer.h"
#include "AssemblyCore.h"
#include <Reflection/Field.h>
#include <Reflection/Enum.h>
#include <Reflection/RuntimeMetaProperties.h>
#include <Reflection/TypeCreator.h>

#include <algorithm>
#include <iostream>
#include <cmath>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace NLS::Core
{
namespace
{
using Json = nlohmann::json;

Json::const_iterator FindAssetField(const Json& object, const meta::Field& field)
{
    auto found = object.find(field.GetName());
    if (found == object.end())
    {
        if (const auto* previous = field.GetMeta().GetProperty<meta::FormerlySerializedAs>())
            found = object.find(previous->name);
    }
    return found;
}

bool ValidateArchivedField(const meta::Type& type, const Json& input)
{
    if (type.IsArray())
        return input.is_array() && std::all_of(input.begin(), input.end(),
            [&](const Json& item) { return ValidateArchivedField(type.GetArrayType(), item); });
    if (type == NLS_TYPEOF(std::string)) return input.is_string();
    if (type.IsPrimitive() || type.HasStringJsonCodec())
        return type.CanDeserializeScalarJson(NLS::Json(input));
    if (type.IsEnum())
    {
        const auto& enumeration = type.GetEnum();
        if (input.is_string()) return enumeration.GetValue(input.get<std::string>()).IsValid();
        return input.is_number_integer() &&
            enumeration.GetUnderlyingType().CanDeserializeScalarJson(NLS::Json(input));
    }
    if (!input.is_object())
        return false;
    const auto inheritedFields = type.GetReflectedBaseKey() == meta::InvalidTypeKey
        ? std::vector<meta::Field>{} : type.GetAllFields();
    const auto& fields = inheritedFields.empty() ? type.GetFields() : inheritedFields;
    for (const auto& field : fields)
    {
        const auto value = FindAssetField(input, field);
        if (value != input.end() && !ValidateArchivedField(field.GetType(), *value))
            return false;
    }
    return true;
}

class JsonObjectArchiveBackend final : public TransferBase
{
public:
    explicit JsonObjectArchiveBackend(Json& output, TransferPurpose purpose = TransferPurpose::Document)
        : m_mode(ArchiveMode::Write), m_purpose(purpose), m_output(&output)
    {
        if (!m_output->is_object())
            *m_output = Json::object();
        m_outputStack.push_back(m_output);
    }

    explicit JsonObjectArchiveBackend(const Json& input)
        : m_mode(ArchiveMode::Read), m_input(&input)
    {
        m_inputStack.push_back(m_input);
    }

    ArchiveMode GetMode() const noexcept override { return m_mode; }
    TransferPurpose GetPurpose() const noexcept override { return m_purpose; }

    bool HasField(const std::string_view name) const override
    {
        const auto* input = CurrentInput();
        return input && input->is_object() && input->contains(std::string(name));
    }

    bool IsNullField(const std::string_view name) const override
    {
        const auto* input = CurrentInput();
        if (!input || !input->is_object())
            return false;
        const auto field = input->find(std::string(name));
        return field != input->end() && field->is_null();
    }

    std::vector<std::string> GetFieldNames() const override
    {
        std::vector<std::string> names;
        const auto* input = CurrentInput();
        if (!input || !input->is_object())
            return names;
        names.reserve(input->size());
        for (auto field = input->begin(); field != input->end(); ++field)
            names.push_back(field.key());
        return names;
    }

    void TransferDocument(nlohmann::json& document) override
    {
        if (m_mode == ArchiveMode::Read)
        {
            const auto* input = CurrentInput();
            if (!input || !input->is_object())
                throw std::invalid_argument("Expected an object document.");
            document = *input;
            return;
        }
        auto* output = CurrentOutput();
        if (!document.is_object() || !output || !output->empty())
            throw std::invalid_argument("Expected a fresh object scope for a document.");
        *output = std::move(document);
    }

    void ReadRoot(meta::Variant& value) override
    {
        RequireMode(ArchiveMode::Read);
        Serializer::Instance()->DeserializeObject(value, *CurrentInput());
    }

    void WriteRoot(const meta::Variant& value) override
    {
        RequireMode(ArchiveMode::Write);
        Serializer::Instance()->SerializeObject(value, *CurrentOutput(), m_purpose);
    }

    void ReadField(const std::string_view name, meta::Variant& value) override
    {
        RequireMode(ArchiveMode::Read);
        const auto* input = CurrentInput();
        if (!input->is_object())
            throw std::invalid_argument("Object archive input must be an object.");
        const auto field = input->find(std::string(name));
        if (field != input->end())
        {
            if (!ValidateArchivedField(value.GetType(), *field))
                throw std::invalid_argument("Wrong type for asset field: " + std::string(name));
            Serializer::Instance()->DeserializeObject(value, *field);
        }
    }

    void WriteField(const std::string_view name, const meta::Variant& value) override
    {
        RequireMode(ArchiveMode::Write);
        Json serialized;
        Serializer::Instance()->SerializeObject(value, serialized, m_purpose);
        (*CurrentOutput())[std::string(name)] = std::move(serialized);
    }

    void WriteNullField(const std::string_view name) override
    {
        RequireMode(ArchiveMode::Write);
        (*CurrentOutput())[std::string(name)] = nullptr;
    }

    void ReadCurrent(meta::Variant& value) override
    {
        RequireMode(ArchiveMode::Read);
        Serializer::Instance()->DeserializeObject(value, *CurrentInput());
    }

    void WriteCurrent(const meta::Variant& value) override
    {
        RequireMode(ArchiveMode::Write);
        Serializer::Instance()->SerializeObject(value, *CurrentOutput(), m_purpose);
    }

    bool BeginObjectField(const std::string_view name) override
    {
        if (m_mode == ArchiveMode::Write)
        {
            Json& value = (*CurrentOutput())[std::string(name)];
            if (!value.is_object())
                value = Json::object();
            m_outputStack.push_back(&value);
            return true;
        }

        const auto* input = CurrentInput();
        if (!input->is_object())
            throw std::invalid_argument("Object archive input must be an object.");
        const auto field = input->find(std::string(name));
        if (field == input->end())
            return false;
        if (!field->is_object())
            throw std::invalid_argument("Expected object archive field: " + std::string(name));
        m_inputStack.push_back(&*field);
        return true;
    }

    void EndObject() override
    {
        PopContext();
    }

    bool BeginSequenceField(const std::string_view name, size_t& count) override
    {
        if (m_mode == ArchiveMode::Write)
        {
            Json& value = (*CurrentOutput())[std::string(name)];
            value = Json::array();
            value.get_ref<Json::array_t&>().resize(count);
            m_outputStack.push_back(&value);
            return true;
        }

        const auto* input = CurrentInput();
        if (!input->is_object())
            throw std::invalid_argument("Object archive input must be an object.");
        const auto field = input->find(std::string(name));
        if (field == input->end())
            return false;
        if (!field->is_array())
            throw std::invalid_argument("Expected array archive field: " + std::string(name));
        count = field->size();
        m_inputStack.push_back(&*field);
        return true;
    }

    void BeginSequence(size_t& count) override
    {
        if (m_mode == ArchiveMode::Write)
        {
            Json* value = CurrentOutput();
            if (!value->is_array())
                *value = Json::array();
            value->get_ref<Json::array_t&>().resize(count);
            m_outputStack.push_back(value);
            return;
        }

        const Json* value = CurrentInput();
        if (!value->is_array())
            throw std::invalid_argument("Expected nested array in object archive.");
        count = value->size();
        m_inputStack.push_back(value);
    }

    void BeginSequenceElement(const size_t index) override
    {
        if (m_mode == ArchiveMode::Write)
        {
            Json* array = CurrentOutput();
            if (!array->is_array() || index >= array->size())
                throw std::out_of_range("Object archive sequence write index is out of range.");
            m_outputStack.push_back(&(*array)[index]);
            return;
        }

        const Json* array = CurrentInput();
        if (!array->is_array() || index >= array->size())
            throw std::out_of_range("Object archive sequence read index is out of range.");
        m_inputStack.push_back(&(*array)[index]);
    }

    void EndSequenceElement() override { PopContext(); }
    void EndSequence() override { PopContext(); }

private:
    Json* CurrentOutput() const
    {
        if (m_outputStack.empty())
            throw std::logic_error("Object archive has no active output value.");
        return m_outputStack.back();
    }

    const Json* CurrentInput() const
    {
        if (m_inputStack.empty())
            throw std::logic_error("Object archive has no active input value.");
        return m_inputStack.back();
    }

    void PopContext()
    {
        if (m_mode == ArchiveMode::Write)
        {
            if (m_outputStack.size() <= 1u)
                throw std::logic_error("Cannot pop the root output archive context.");
            m_outputStack.pop_back();
            return;
        }
        if (m_inputStack.size() <= 1u)
            throw std::logic_error("Cannot pop the root input archive context.");
        m_inputStack.pop_back();
    }

private:
    void RequireMode(const ArchiveMode expected) const
    {
        if (m_mode != expected)
            throw std::logic_error("Object archive backend used in the wrong direction.");
    }

    ArchiveMode m_mode;
    TransferPurpose m_purpose = TransferPurpose::Document;
    const Json* m_input = nullptr;
    Json* m_output = nullptr;
    std::vector<const Json*> m_inputStack;
    std::vector<Json*> m_outputStack;
};

void AddDiagnostic(
    std::vector<AssetDefinitionDiagnostic>& diagnostics,
    std::string code,
    std::string message,
    std::filesystem::path path = {},
    std::string fieldPath = {})
{
    diagnostics.push_back({
        AssetDefinitionDiagnosticSeverity::Error,
        std::move(code),
        std::move(message),
        std::move(path),
        std::move(fieldPath)});
}

bool ValidateDepth(
    const Json& value,
    const size_t depth,
    const size_t maxDepth)
{
    if (depth > maxDepth)
        return false;
    if (value.is_array())
    {
        for (const auto& item : value)
            if (!ValidateDepth(item, depth + 1u, maxDepth))
                return false;
    }
    else if (value.is_object())
    {
        for (const auto& item : value.items())
            if (!ValidateDepth(item.value(), depth + 1u, maxDepth))
                return false;
    }
    return true;
}

bool ReadText(
    const std::filesystem::path& path,
    const size_t maxBytes,
    std::string& output,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    // The diagnostic below is already neutral ("cannot inspect"), so it is kept as-is; only how
    // the size is obtained changes, rather than the message being quietly rewritten.
    const NLS::Core::QueryResult<uint64_t> sizeResult =
        NLS::Core::FilesystemQuery::FileSize(path);
    if (!sizeResult.Ok())
    {
        AddDiagnostic(diagnostics, "definition-file-stat", "Cannot inspect asset definition file.", path);
        return false;
    }
    if (sizeResult.value > maxBytes)
    {
        AddDiagnostic(diagnostics, "definition-size-limit", "Asset definition exceeds the configured size limit.", path);
        return false;
    }

    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        AddDiagnostic(diagnostics, "definition-file-open", "Cannot open asset definition file.", path);
        return false;
    }

    output.resize(static_cast<size_t>(sizeResult.value));
    if (!output.empty())
        input.read(output.data(), static_cast<std::streamsize>(output.size()));
    if (!input && !input.eof())
    {
        AddDiagnostic(diagnostics, "definition-file-read", "Cannot read asset definition file.", path);
        return false;
    }
    return true;
}

bool CommitFile(
    const std::filesystem::path& temporaryPath,
    const std::filesystem::path& destinationPath,
    std::error_code& error)
{
#if defined(_WIN32)
    if (MoveFileExW(
            temporaryPath.c_str(),
            destinationPath.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0)
    {
        return true;
    }
    error = std::error_code(
        static_cast<int>(GetLastError()),
        std::system_category());
    return false;
#else
    std::filesystem::rename(temporaryPath, destinationPath, error);
    return !error;
#endif
}
}

void AssetDefinitionSerializer::SerializeValue(const meta::Variant& value, nlohmann::json& payload, TransferPurpose purpose)
{
    const auto* base = static_cast<const Asset*>(
        value.GetType().CastToReflectedBase(value, Asset::StaticMetaTypeKey()));
    if (base)
        SerializeTransfer(*base, payload, purpose);
    else
        Serializer::Instance()->SerializeObject(value, payload, purpose);
}

void AssetDefinitionSerializer::DeserializeValue(meta::Variant& target, const nlohmann::json& payload)
{
    if (target.IsConst())
        throw std::invalid_argument("Asset definition target is read-only.");
    const auto type = target.GetType();
    const auto* base = static_cast<const Asset*>(
        type.CastToReflectedBase(target, Asset::StaticMetaTypeKey()));
    if (base)
        DeserializeTransfer(*const_cast<Asset*>(base), payload);
    else
    {
        if (type.IsClass() && !type.IsArray() && type != NLS_TYPEOF(std::string) &&
            !type.HasStringJsonCodec() && !payload.is_object())
        {
            throw std::invalid_argument("Reflected asset definition requires a JSON object.");
        }
        Serializer::Instance()->DeserializeObject(target, payload);
    }
}

void AssetDefinitionSerializer::SerializeTransfer(const Asset& asset, nlohmann::json& payload, TransferPurpose purpose)
{
    AssemblyCore::Initialize();
    JsonObjectArchiveBackend backend(payload, purpose);
    ObjectArchive archive(backend);
    const_cast<Asset&>(asset).Transfer(archive);
}

void AssetDefinitionSerializer::DeserializeTransfer(Asset& asset, const nlohmann::json& payload)
{
    AssemblyCore::Initialize();
    JsonObjectArchiveBackend backend(payload);
    ObjectArchive archive(backend);
    asset.Transfer(archive);
}

bool AssetDefinitionSerializer::SerializeTransfer(
    const Asset& asset,
    const NLS::SerializationFormat format,
    std::vector<uint8_t>& output,
    std::string& error,
    TransferPurpose purpose)
{
    output.clear();
    try
    {
        if (format == NLS::SerializationFormat::Binary)
        {
            AssemblyCore::Initialize();
            const meta::Variant value(const_cast<Asset*>(&asset), meta::variant_policy::WrapObject{});
            output = WriteBinaryTransfer(value, nullptr, purpose);
            error.clear();
            return true;
        }
        Json payload = Json::object();
        SerializeTransfer(asset, payload, purpose);
        switch (format)
        {
        case NLS::SerializationFormat::JsonText:
        {
            const auto text = payload.dump();
            output.assign(text.begin(), text.end());
            break;
        }
        case NLS::SerializationFormat::Cbor:
            output = Json::to_cbor(payload);
            break;
        default:
            error = "Unsupported object archive format.";
            return false;
        }
        error.clear();
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

bool AssetDefinitionSerializer::DeserializeTransfer(
    Asset& asset,
    const NLS::SerializationFormat format,
    const uint8_t* data,
    const size_t size,
    std::string& error)
{
    if (data == nullptr)
    {
        error = "Object archive input buffer is null.";
        return false;
    }
    try
    {
        if (format == NLS::SerializationFormat::Binary)
        {
            AssemblyCore::Initialize();
            meta::Variant value(&asset, meta::variant_policy::WrapObject{});
            std::vector<AssetDefinitionDiagnostic> diagnostics;
            const auto ok = ReadBinaryTransfer(value, {data, size}, nullptr, diagnostics);
            error = ok ? std::string{} : diagnostics.back().message;
            return ok;
        }
        Json payload;
        switch (format)
        {
        case NLS::SerializationFormat::JsonText:
        {
            const auto* text = reinterpret_cast<const char*>(data);
            payload = Json::parse(text, text + size, nullptr, false);
            if (payload.is_discarded())
            {
                error = "Object archive JSON is invalid.";
                return false;
            }
            break;
        }
        case NLS::SerializationFormat::Cbor:
            payload = Json::from_cbor(data, data + size, true, true);
            break;
        default:
            error = "Unsupported object archive format.";
            return false;
        }
        DeserializeTransfer(asset, payload);
        error.clear();
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

nlohmann::json AssetDefinitionSerializer::SerializeFields(const meta::Variant& value)
{
    AssemblyCore::Initialize();
    if (!value.GetType().IsValid())
        throw std::invalid_argument("Native asset definition has no reflected type.");
    Json fields = Json::object();
    JsonObjectArchiveBackend backend(fields);
    ObjectArchive archive(backend);
    archive.TransferObject(value);
    return fields;
}

void AssetDefinitionSerializer::DeserializeFields(meta::Variant& target, const Json& object,
    std::initializer_list<std::string_view> required)
{
    AssemblyCore::Initialize();
    if (!target.GetType().IsValid() || !object.is_object())
        throw std::invalid_argument("Native asset definition requires a reflected object.");
    for (const auto key : required)
        if (!object.contains(key)) throw std::invalid_argument("Missing asset field: " + std::string(key));
    Json fields = Json::object();
    const auto type = target.GetType();
    const auto inheritedFields = type.GetReflectedBaseKey() == meta::InvalidTypeKey
        ? std::vector<meta::Field>{} : type.GetAllFields();
    const auto& definitionFields = inheritedFields.empty() ? type.GetFields() : inheritedFields;
    for (const auto& field : definitionFields)
    {
        const auto& name = field.GetName();
        const auto entry = FindAssetField(object, field);
        if (entry == object.end()) continue;
        if (!ValidateArchivedField(field.GetType(), *entry))
            throw std::invalid_argument("Wrong type for asset field: " + name);
        const auto fieldType = field.GetType();
        meta::Variant fieldValue;
        if (fieldType == NLS_TYPEOF(std::string) && entry->is_string())
            fieldValue = meta::Variant(entry->get<std::string>());
        else if (fieldType == NLS_TYPEOF(bool) && entry->is_boolean())
            fieldValue = meta::Variant(entry->get<bool>());
        else if (fieldType.IsArray())
        {
            fieldValue = field.GetValueReference(target);
            if (!fieldValue.IsValid())
                throw std::invalid_argument("Cannot access reflected asset field: " + name);
            DeserializeValue(fieldValue, *entry);
            continue;
        }
        else if (fieldType.IsPrimitive() && entry->is_number())
        {
            // The Variant must carry the field's exact width: FieldSetter reads
            // it back through the field's own type, so a widened or narrowed
            // Variant would be reinterpreted instead of converted.
            const auto size = fieldType.GetSize();
            if (fieldType.IsFloatingPoint())
            {
                const auto parsed = entry->get<double>();
                fieldValue = size == 4u ? meta::Variant(static_cast<float>(parsed)) : meta::Variant(parsed);
            }
            else if (!fieldType.IsSigned())
            {
                const auto parsed = entry->get<uint64_t>();
                switch (size)
                {
                case 1u: fieldValue = meta::Variant(static_cast<uint8_t>(parsed)); break;
                case 2u: fieldValue = meta::Variant(static_cast<uint16_t>(parsed)); break;
                case 4u: fieldValue = meta::Variant(static_cast<uint32_t>(parsed)); break;
                default: fieldValue = meta::Variant(parsed); break;
                }
            }
            else
            {
                const auto parsed = entry->get<int64_t>();
                switch (size)
                {
                case 1u: fieldValue = meta::Variant(static_cast<int8_t>(parsed)); break;
                case 2u: fieldValue = meta::Variant(static_cast<int16_t>(parsed)); break;
                case 4u: fieldValue = meta::Variant(static_cast<int32_t>(parsed)); break;
                default: fieldValue = meta::Variant(parsed); break;
                }
            }
        }
        else
        {
            fieldValue = field.GetValueReference(target);
            if (!fieldValue.IsValid())
                throw std::invalid_argument("Cannot access reflected asset field: " + name);
            DeserializeValue(fieldValue, *entry);
        }
        if (!fieldValue.IsValid() || !field.SetValue(target, fieldValue))
            throw std::invalid_argument("Cannot set reflected asset field: " + name);
    }
}

void AssetDefinitionSerializer::CopyFields(meta::Variant& target, const meta::Variant& source)
{
    const auto type = target.GetType();
    if (!target.IsValid() || target.IsConst() || !type.IsValid() || type != source.GetType())
        throw std::invalid_argument("Asset field copy requires compatible mutable reflected objects.");

    const auto inheritedFields = type.GetReflectedBaseKey() == meta::InvalidTypeKey
        ? std::vector<meta::Field>{} : type.GetAllFields();
    const auto& fields = inheritedFields.empty() ? type.GetFields() : inheritedFields;
    for (const auto& field : fields)
    {
        if (field.IsReadOnly())
            continue;
        const auto value = field.GetValueReference(source);
        if (!value.IsValid() || !field.SetValue(target, value))
            throw std::invalid_argument("Cannot copy reflected asset field: " + field.GetName());
    }
}

bool AssetDefinitionSerializer::SerializeDefault(
    const AssetMeta& asset,
    std::string& output,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    const auto* descriptor = FindAssetTypeDescriptor(asset.assetTypeId.View());
    if (!descriptor || !descriptor->SupportsDefinitionEditing())
    {
        AddDiagnostic(diagnostics, "definition-type-unavailable",
            "No default definition is registered for '" + asset.assetTypeId.value + "'.");
        return false;
    }

    const auto& definition = *descriptor->definition;
    const auto type = meta::ResolveTypeByKey(definition.definitionTypeKey, false);
    if (!type.IsValid())
    {
        AddDiagnostic(diagnostics, "definition-type-unavailable", "The asset definition type is unavailable.");
        return false;
    }

    auto instance = meta::TypeCreator::CreateInstance(type);
    const AssetDefinitionWriteOptions options {
        descriptor->Id(), asset.id, definition.schemaId, definition.schemaVersion};
    return Serialize(instance.Value(), options, output, diagnostics);
}

bool AssetDefinitionSerializer::Serialize(
    const meta::Variant& source,
    const AssetDefinitionWriteOptions& options,
    std::string& output,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    std::vector<uint8_t> bytes;
    if (!Serialize(source, options, SerializationFormat::JsonText, bytes, diagnostics))
        return false;

    output.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return true;
}

bool AssetDefinitionSerializer::Serialize(
    const meta::Variant& source,
    const AssetDefinitionWriteOptions& options,
    const NLS::SerializationFormat format,
    std::vector<uint8_t>& output,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    output.clear();
    if (options.assetTypeId.Empty())
    {
        AddDiagnostic(diagnostics, "definition-type-missing", "Asset definition has no AssetTypeId.");
        return false;
    }
    if (!options.assetId.IsValid())
    {
        AddDiagnostic(diagnostics, "definition-asset-id-missing", "Asset definition has no valid AssetId.");
        return false;
    }
    if (options.schemaId.empty())
    {
        AddDiagnostic(diagnostics, "definition-schema-missing", "Asset definition has no Schema ID.");
        return false;
    }
    if (!source.IsValid())
    {
        AddDiagnostic(diagnostics, "definition-value-invalid", "Reflection value is invalid.");
        return false;
    }

    try
    {
        if (format == NLS::SerializationFormat::Binary)
        {
            AssemblyCore::Initialize();
            output = WriteBinaryTransfer(source, &options, options.purpose);
            return true;
        }
        Json payload;
        SerializeValue(source, payload, options.purpose);
        Json envelope = Json::object();
        envelope["format"] = "Nullus.AssetDefinition";
        envelope["assetTypeId"] = options.assetTypeId.value;
        envelope["assetId"] = options.assetId.ToString();
        envelope["schemaId"] = options.schemaId;
        envelope["schemaVersion"] = options.schemaVersion;
        envelope["value"] = std::move(payload);
        switch (format)
        {
        case NLS::SerializationFormat::JsonText:
        {
            const auto text = envelope.dump(options.pretty ? 4 : -1);
            output.assign(text.begin(), text.end());
            break;
        }
        case NLS::SerializationFormat::Cbor:
            output = Json::to_cbor(envelope);
            break;
        default:
            AddDiagnostic(diagnostics, "definition-format-unsupported",
                "Asset definition serialization format is unsupported.");
            return false;
        }
    }
    catch (const std::exception& exception)
    {
        AddDiagnostic(
            diagnostics,
            "definition-serialize-failed",
            std::string("Asset definition serialization failed: ") + exception.what());
        return false;
    }

    return true;
}

namespace
{
bool ValidateDefinitionBuffer(const uint8_t* source, size_t sourceSize,
                              const AssetDefinitionReadOptions& options,
                              std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    if (sourceSize > options.maxBytes)
    {
        AddDiagnostic(diagnostics, "definition-size-limit", "Asset definition exceeds the configured size limit.");
        return false;
    }
    if (source == nullptr || sourceSize == 0u)
    {
        AddDiagnostic(diagnostics, "definition-buffer-invalid", "Asset definition input buffer is empty or null.");
        return false;
    }
    return true;
}

bool ReadDefinitionDocument(SerializationFormat format, const uint8_t* source, size_t sourceSize,
                            const AssetDefinitionReadOptions& options, Json& output,
                            std::vector<AssetDefinitionDiagnostic>& diagnostics, AssetId* identity)
{
    if (!ValidateDefinitionBuffer(source, sourceSize, options, diagnostics))
        return false;
    Json envelope;
    try
    {
        switch (format)
        {
        case NLS::SerializationFormat::JsonText:
        {
            const auto* text = reinterpret_cast<const char*>(source);
            const auto* textEnd = text + sourceSize;
            std::vector<std::set<std::string>> objectKeys;
            envelope = Json::parse(text, textEnd, [&](int, Json::parse_event_t event, Json& value)
            {
                if (event == Json::parse_event_t::object_start) objectKeys.emplace_back();
                else if (event == Json::parse_event_t::key && !objectKeys.back().insert(value.get<std::string>()).second)
                    throw std::invalid_argument("Duplicate asset definition field: " + value.get<std::string>());
                else if (event == Json::parse_event_t::object_end) objectKeys.pop_back();
                return true;
            });
            if (envelope.is_discarded())
                throw std::invalid_argument("Invalid JSON asset definition.");
            break;
        }
        case NLS::SerializationFormat::Cbor:
            envelope = Json::from_cbor(source, source + sourceSize, true, true);
            break;
        default:
            AddDiagnostic(diagnostics, "definition-format-unsupported",
                "Asset definition serialization format is unsupported.");
            return false;
        }
    }
    catch (const std::exception& exception)
    {
        const auto code = format == NLS::SerializationFormat::Cbor
            ? "definition-cbor-invalid" : "definition-json-invalid";
        AddDiagnostic(diagnostics, code, exception.what());
        return false;
    }

    if (!ValidateDepth(envelope, 0u, options.maxDepth))
    {
        AddDiagnostic(diagnostics, "definition-depth-limit", "Asset definition exceeds the configured nesting depth.");
        return false;
    }
    if (options.allowLegacyValue && envelope.is_object() && !envelope.contains("format") &&
        !envelope.contains("assetTypeId") && !envelope.contains("schemaId") && !envelope.contains("schemaVersion"))
    {
        output = std::move(envelope);
        if (identity)
            *identity = {};
        return true;
    }
    if (!envelope.is_object() || !envelope.contains("format") ||
        envelope["format"] != "Nullus.AssetDefinition")
    {
        AddDiagnostic(diagnostics, "definition-format-invalid", "Asset definition envelope format is invalid.");
        return false;
    }

    const auto typeId = envelope.find("assetTypeId");
    if (typeId == envelope.end() || !typeId->is_string() || typeId->get_ref<const std::string&>().empty())
    {
        AddDiagnostic(diagnostics, "definition-type-mismatch", "Asset definition AssetTypeId is invalid.");
        return false;
    }
    const auto assetTypeId = MakeAssetTypeId(typeId->get_ref<const std::string&>());
    if (!options.expectedAssetTypeId.Empty() &&
        assetTypeId != MakeAssetTypeId(options.expectedAssetTypeId.value))
    {
        AddDiagnostic(diagnostics, "definition-type-mismatch", "Asset definition AssetTypeId does not match the requested type.");
        return false;
    }

    const auto assetId = envelope.find("assetId");
    const auto parsedGuid = assetId != envelope.end() && assetId->is_string()
        ? NLS::Guid::TryParse(assetId->get_ref<const std::string&>())
        : std::nullopt;
    if (!parsedGuid || !parsedGuid->IsValid())
    {
        AddDiagnostic(diagnostics, "definition-asset-id-invalid", "Asset definition AssetId is invalid.");
        return false;
    }
    if (options.expectedAssetId.IsValid() &&
        AssetId(*parsedGuid) != options.expectedAssetId)
    {
        AddDiagnostic(diagnostics, "definition-asset-id-mismatch", "Asset definition AssetId does not match the requested asset.");
        return false;
    }

    const auto schemaId = envelope.find("schemaId");
    if (schemaId == envelope.end() || !schemaId->is_string() ||
        (!options.expectedSchemaId.empty() && *schemaId != options.expectedSchemaId))
    {
        AddDiagnostic(diagnostics, "definition-schema-mismatch", "Asset definition Schema ID does not match the requested schema.");
        return false;
    }
    const auto schemaVersion = envelope.find("schemaVersion");
    if (schemaVersion == envelope.end() || !schemaVersion->is_number_unsigned() || !options.AcceptsSchemaVersion(schemaVersion->get<uint64_t>()))
    {
        AddDiagnostic(diagnostics, "definition-schema-version-mismatch", "Asset definition schema version does not match the requested schema.");
        return false;
    }
    const auto value = envelope.find("value");
    if (value == envelope.end())
    {
        AddDiagnostic(diagnostics, "definition-value-missing", "Asset definition value is missing.");
        return false;
    }

    output = std::move(*value);
    if (identity)
        *identity = AssetId(*parsedGuid);
    return true;
}
} // namespace

bool AssetDefinitionSerializer::ReadDocument(std::string_view source, const AssetDefinitionReadOptions& options,
                                             Json& value, std::vector<AssetDefinitionDiagnostic>& diagnostics,
                                             AssetId* identity)
{
    return ReadDefinitionDocument(SerializationFormat::JsonText, reinterpret_cast<const uint8_t*>(source.data()), source.size(), options, value, diagnostics, identity);
}

bool AssetDefinitionSerializer::Deserialize(
    meta::Variant& target,
    const std::string_view source,
    const AssetDefinitionReadOptions& options,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    return Deserialize(target, NLS::SerializationFormat::JsonText, reinterpret_cast<const uint8_t*>(source.data()), source.size(), options, diagnostics);
}

bool AssetDefinitionSerializer::Deserialize(
    meta::Variant& target,
    const NLS::SerializationFormat format,
    const uint8_t* source,
    const size_t sourceSize,
    const AssetDefinitionReadOptions& options,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    if (!target.IsValid())
    {
        AddDiagnostic(diagnostics, "definition-target-invalid", "Reflection target is invalid.");
        return false;
    }

    if (format == NLS::SerializationFormat::Binary)
    {
        AssemblyCore::Initialize();
        if (!ValidateDefinitionBuffer(source, sourceSize, options, diagnostics))
            return false;
        return ReadBinaryTransfer(target, {source, sourceSize}, &options, diagnostics);
    }

    Json value;
    if (!ReadDefinitionDocument(format, source, sourceSize, options, value, diagnostics, nullptr))
        return false;
    try
    {
        DeserializeValue(target, value);
        return true;
    }
    catch (const std::exception& exception)
    {
        AddDiagnostic(diagnostics, "definition-deserialize-failed", std::string("Asset definition deserialization failed: ") + exception.what());
        return false;
    }
}

bool AssetDefinitionSerializer::ReadFile(
    meta::Variant& target,
    const std::filesystem::path& path,
    const AssetDefinitionReadOptions& options,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    std::string source;
    if (!ReadText(path, options.maxBytes, source, diagnostics))
        return false;
    const auto result = Deserialize(target, source, options, diagnostics);
    if (!result && !diagnostics.empty())
        diagnostics.back().path = path;
    return result;
}

bool AssetDefinitionSerializer::WriteFile(
    const meta::Variant& source,
    const std::filesystem::path& path,
    const AssetDefinitionWriteOptions& options,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    std::string output;
    if (!Serialize(source, options, output, diagnostics))
        return false;

    std::error_code error;
    // The create is guarded, so the declaration has to live OUTSIDE the guard: the original call was the unbraced
    // body of `if (!path.parent_path().empty())`, and a declaration there is invisible to the failure branch.
    std::string directoryDiagnostics;
    if (!path.parent_path().empty() &&
        !NLS::Core::GetFileSystem().CreatePath(path.parent_path().string(), &directoryDiagnostics))
    {
        AddDiagnostic(diagnostics, "definition-directory-create", "Cannot create asset definition directory.", path);
        return false;
    }

    const auto temporaryPath = path.string() + ".tmp";
    {
        std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
        if (!file)
        {
            AddDiagnostic(diagnostics, "definition-file-open", "Cannot open temporary asset definition file.", path);
            return false;
        }
        file.write(output.data(), static_cast<std::streamsize>(output.size()));
        if (!file)
        {
            AddDiagnostic(diagnostics, "definition-file-write", "Cannot write temporary asset definition file.", path);
            return false;
        }
    }

    if (!CommitFile(temporaryPath, path, error))
    {
        // Cleanup on the commit-failure path; the result was never read.
        (void)NLS::Core::GetFileSystem().Delete(temporaryPath, /*recurse=*/false);
        AddDiagnostic(diagnostics, "definition-file-commit", "Cannot commit asset definition file.", path);
        return false;
    }
    return true;
}
}
