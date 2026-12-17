#include "InputSerialization.h"

#include "Filesystem/FileSystemQuery.h"
#include "InputReplaySerialization.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/StructuredArtifactCodec.h"
#include "Reflection/Variant.h"
#include "Reflection/Enum.h"
#include "Reflection/Field.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Serialize/Serializer.h"
#include "AssemblyCore.h"
#include <Json/json.hpp>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <cmath>
#include <limits>
#include <charconv>
#include <set>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

namespace NLS::Core
{
using namespace NLS::Input;
using Json = nlohmann::json;
namespace
{
template<class T> bool Read(const Json& value, T& result);
template<class T> Json Write(const T& value);
template<class T> bool Field(const Json& object, const char* key, T& result)
{
    if (!object.is_object()) return false;
    auto it = object.find(key);
    return it == object.end() || Read(*it, result);
}
template<class T> bool Read(const Json& value, T& result)
{
    if constexpr (std::is_enum_v<T>)
    {
        if (!value.is_number_integer()) return false;
        const auto number = value.get<int64_t>();
        if (number < 0 || number > 255) return false;
        result = static_cast<T>(number); return true;
    }
    else if constexpr (std::is_same_v<T, bool>)
    { if (!value.is_boolean()) return false; result = value.get<bool>(); return true; }
    else if constexpr (std::is_arithmetic_v<T>)
    {
        if (!value.is_number()) return false;
        const double number = value.get<double>();
        if (!std::isfinite(number) || number < static_cast<double>((std::numeric_limits<T>::lowest)()) || number > static_cast<double>((std::numeric_limits<T>::max)())) return false;
        if constexpr (std::is_integral_v<T>) if (!value.is_number_integer()) return false;
        result = static_cast<T>(number); return true;
    }
    else if constexpr (std::is_same_v<T, std::string>)
    { if (!value.is_string()) return false; result = value.get<std::string>(); return true; }
    else if constexpr (std::is_same_v<T, Guid>)
    {
        if (!value.is_string()) return false;
        auto parsed = Guid::TryParse(value.get<std::string>());
        if (!parsed || !parsed->IsValid()) return false;
        result = *parsed; return true;
    }
    else static_assert(sizeof(T) == 0, "Input JSON type needs an explicit reader");
}
template<class T> Json Write(const T& value)
{
    if constexpr (std::is_enum_v<T>) return static_cast<uint8_t>(value);
    else if constexpr (std::is_same_v<T, Guid>) return value.ToString();
    else return Json(value);
}

constexpr size_t MaximumInputArrayEntries = 65536u;

void CheckInputArrayLimits(const Json& value, const size_t depth = 0u)
{
    if (depth > 96u) throw std::length_error("Input configuration nesting exceeds its limit.");
    if (value.is_array())
    {
        if (value.size() > MaximumInputArrayEntries)
            throw std::length_error("Input configuration array exceeds its limit.");
        for (const auto& item : value) CheckInputArrayLimits(item, depth + 1u);
    }
    else if (value.is_object())
    {
        for (const auto& item : value.items()) CheckInputArrayLimits(item.value(), depth + 1u);
    }
}

// Legacy input files store vectors as arrays and enums as numbers. Traverse
// reflected fields so these representations need no per-field dispatch.
void TransformInputJson(const meta::Type type, Json& value, const bool toReflected)
{
    if (!type.IsValid()) throw std::invalid_argument("Input configuration type is not reflected.");
    if (type.IsArray())
    {
        if (!value.is_array()) return;
        for (auto& item : value) TransformInputJson(type.GetArrayType(), item, toReflected);
        return;
    }
    if (type.IsEnum())
    {
        if (!toReflected && value.is_string())
        {
            const auto entry = type.GetEnum().GetValue(value.get<std::string>());
            if (!entry.IsValid()) throw std::invalid_argument("Invalid input enumeration value.");
            const auto& enumeration = type.GetEnum();
            const auto bits = enumeration.GetBits(entry);
            value = enumeration.GetUnderlyingType().IsSigned()
                ? Json(static_cast<int64_t>(bits))
                : Json(bits);
        }
        else if (toReflected && value.is_number_integer())
        {
            const auto underlying = type.GetEnum().GetUnderlyingType();
            const auto size = underlying.GetSize();
            if (underlying.IsSigned())
            {
                if (value.is_number_unsigned())
                {
                    const auto parsed = value.get<uint64_t>();
                    const auto maximum = size < sizeof(int64_t)
                        ? (uint64_t{1} << (size * 8u - 1u)) - 1u
                        : static_cast<uint64_t>((std::numeric_limits<int64_t>::max)());
                    if (parsed > maximum)
                        throw std::invalid_argument("Input enumeration value is outside its underlying type range.");
                }
                else if (size < sizeof(int64_t))
                {
                    const auto parsed = value.get<int64_t>();
                    const auto bits = static_cast<unsigned>(size * 8u);
                    const auto minimum = -(int64_t{1} << (bits - 1u));
                    const auto maximum = (int64_t{1} << (bits - 1u)) - 1;
                    if (parsed < minimum || parsed > maximum)
                        throw std::invalid_argument("Input enumeration value is outside its underlying type range.");
                }
            }
            else
            {
                if (value.is_number_integer() && !value.is_number_unsigned() && value.get<int64_t>() < 0)
                    throw std::invalid_argument("Input enumeration value is outside its underlying type range.");
                const auto parsed = value.get<uint64_t>();
                if (size < sizeof(uint64_t) && parsed >= (uint64_t{1} << (size * 8u)))
                    throw std::invalid_argument("Input enumeration value is outside its underlying type range.");
            }
        }
        return;
    }
    if (!toReflected && type.IsPrimitive() && !type.IsFloatingPoint() && value.is_number())
    {
        value = type.IsSigned() ? Json(value.get<int64_t>()) : Json(value.get<uint64_t>());
        return;
    }
    if (type == NLS_TYPEOF(InputValue))
    {
        if (toReflected && value.is_array())
            value = Json{{"vector", std::move(value)}};
        else if (!toReflected)
        {
            auto vector = value.at("vector");
            TransformInputJson(type.GetField("vector").GetType(), vector, false);
            value = std::move(vector);
            return;
        }
    }
    if (type.GetKind() == meta::TypeKind::Vector3)
    {
        if (toReflected && value.is_array())
        {
            if (value.size() != 3u) throw std::invalid_argument("Input vector requires three components.");
            value = Json{{"x", value[0]}, {"y", value[1]}, {"z", value[2]}};
        }
        else if (!toReflected)
            value = Json::array({value.at("x"), value.at("y"), value.at("z")});
        return;
    }
    if (!value.is_object() || type.IsPrimitive() || type.HasStringJsonCodec()) return;
    for (const auto& field : type.GetFields())
    {
        const auto* former = field.GetMeta().GetProperty<meta::FormerlySerializedAs>();
        auto found = value.find(field.GetName());
        if (found == value.end() && toReflected && former) found = value.find(former->name);
        if (found == value.end()) continue;
        TransformInputJson(field.GetType(), *found, toReflected);
        if (!toReflected && former)
        {
            auto fieldValue = std::move(*found);
            value.erase(found);
            value[former->name] = std::move(fieldValue);
        }
    }
}

void TransferInputDefinition(ObjectArchive& archive, InputDefinition& definition)
{
    archive.TransferField("version", definition.version);
    archive.TransferField("id", definition.id);
    if (archive.IsWriting())
    {
        if (definition.defaultContext.IsValid())
            archive.TransferField("defaultContext", definition.defaultContext);
    }
    else if (archive.HasField("defaultContext"))
        archive.TransferField("defaultContext", definition.defaultContext);
    archive.TransferSequence("actions", definition.actions);
    archive.TransferSequence("contexts", definition.contexts);
}

void TransferBindingOverride(ObjectArchive& archive, BindingOverride& value)
{
    meta::Variant fields(value, meta::variant_policy::NoCopy {});
    archive.TransferObject(fields, {"chord"});
    if (archive.IsWriting())
    {
        if (!value.chord || !archive.BeginObjectField("chord"))
            return;
        meta::Variant chord(*value.chord, meta::variant_policy::NoCopy {});
        archive.TransferObject(chord);
        archive.EndObject();
        return;
    }

    if (!archive.BeginObjectField("chord"))
    {
        value.chord.reset();
        return;
    }
    Chord chord;
    meta::Variant chordValue(chord, meta::variant_policy::NoCopy {});
    archive.TransferObject(chordValue);
    archive.EndObject();
    value.chord = std::move(chord);
}

void TransferInputProfile(ObjectArchive& archive, InputProfile& profile)
{
    archive.TransferField("version", profile.version);
    archive.TransferSequence("overrides", profile.overrides, TransferBindingOverride);
    archive.TransferField("pointerSensitivity", profile.pointerSensitivity);
    archive.TransferField("gamepadSensitivity", profile.gamepadSensitivity);
    archive.TransferSequence("unresolved", profile.unresolved, TransferBindingOverride);
}

void TransformProfileChords(Json& source, const bool toReflected)
{
    for (const auto* field : {"overrides", "unresolved"})
    {
        const auto entries = source.find(field);
        if (entries == source.end())
            continue;
        if (!entries->is_array())
            throw std::invalid_argument("Invalid input profile overrides.");
        for (auto& entry : *entries)
        {
            if (!entry.is_object())
                throw std::invalid_argument("Invalid input profile override.");
            const auto chord = entry.find("chord");
            if (chord != entry.end())
                TransformInputJson(NLS_TYPEOF(Chord), *chord, toReflected);
        }
    }
}

void TransformInputSourceJson(Json& source, InputActionsDefinition&)
{
    TransformInputJson(NLS_TYPEOF(InputDefinition), source, true);
}

void TransformInputSourceJson(Json& source, InputProfileDefinition&)
{
    TransformInputJson(NLS_TYPEOF(InputProfile), source, true);
    TransformProfileChords(source, true);
}

void CopyLegacyInputAsset(InputActionsDefinition& target, InputActionsDefinition& source)
{
    target.data = std::move(source.data);
    target.compiledInput = std::move(source.compiledInput);
}

void CopyLegacyInputAsset(InputProfileDefinition& target, InputProfileDefinition& source)
{
    target.data = std::move(source.data);
}

template<class Asset>
bool ReadLegacyInputPayload(const Json& payload, std::string_view schema, Asset& result);

bool ReadFile(const std::filesystem::path& path, std::string& content, std::vector<std::string>& diagnostics)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) { diagnostics.push_back("Cannot open input resource: " + path.generic_string()); return false; }
    std::ostringstream buffer; buffer << stream.rdbuf(); content = buffer.str();
    return !stream.bad();
}
bool AtomicWrite(const std::filesystem::path& path, const std::string& text, std::string& error)
{
    std::error_code ec;
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) { error = ec.message(); return false; }
    auto temporary = path; temporary += ".tmp-" + Guid::New().ToString();
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream.write(text.data(), static_cast<std::streamsize>(text.size())); stream.flush();
        if (!stream) { error = "Cannot write input resource"; stream.close(); std::filesystem::remove(temporary, ec); return false; }
    }
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) ec = std::error_code(GetLastError(), std::system_category());
#else
    std::filesystem::rename(temporary, path, ec);
#endif
    if (ec) { error = ec.message(); std::filesystem::remove(temporary, ec); return false; }
    return true;
}
}
namespace
{
template<class Asset>
bool ReadInputSource(std::string_view source, const AssetId& assetId, const AssetTypeId& typeId,
    std::string_view schemaId, uint32_t schemaVersion, Asset& result, std::vector<std::string>& diagnostics)
{
    AssemblyCore::Initialize();
    if (source.size() > 64u * 1024u * 1024u)
    {
        diagnostics.emplace_back("Input configuration exceeds the configured size limit.");
        return false;
    }
    Json parsed;
    try
    {
        std::vector<std::set<std::string>> objectKeys;
        parsed = Json::parse(source.begin(), source.end(), [&](int, Json::parse_event_t event, Json& value)
        {
            if (event == Json::parse_event_t::object_start)
                objectKeys.emplace_back();
            else if (event == Json::parse_event_t::key &&
                !objectKeys.back().insert(value.get<std::string>()).second)
                throw std::invalid_argument("Duplicate input definition field: " + value.get<std::string>());
            else if (event == Json::parse_event_t::object_end)
                objectKeys.pop_back();
            return true;
        });
    }
    catch (const std::exception& error)
    {
        diagnostics.push_back(error.what());
        return false;
    }

    if (const auto format = parsed.is_object() ? parsed.find("format") : parsed.end();
        parsed.is_object() && format != parsed.end())
    {
        const auto type = parsed.find("assetTypeId");
        const auto id = parsed.find("assetId");
        const auto schema = parsed.find("schemaId");
        const auto version = parsed.find("schemaVersion");
        const auto parsedId = id != parsed.end() && id->is_string()
            ? Guid::TryParse(id->get_ref<const std::string&>()) : std::nullopt;
        uint32_t envelopeSchemaVersion = 0u;
        bool validEnvelopeSchemaVersion = false;
        if (version != parsed.end() && version->is_number_integer())
        {
            const auto maximum = static_cast<uint64_t>((std::numeric_limits<uint32_t>::max)());
            if (version->is_number_unsigned())
            {
                const auto parsedVersion = version->get<uint64_t>();
                validEnvelopeSchemaVersion = parsedVersion <= maximum;
                if (validEnvelopeSchemaVersion)
                    envelopeSchemaVersion = static_cast<uint32_t>(parsedVersion);
            }
            else
            {
                const auto parsedVersion = version->get<int64_t>();
                validEnvelopeSchemaVersion = parsedVersion >= 0 && static_cast<uint64_t>(parsedVersion) <= maximum;
                if (validEnvelopeSchemaVersion)
                    envelopeSchemaVersion = static_cast<uint32_t>(parsedVersion);
            }
        }
        if (!format->is_string() || format->get_ref<const std::string&>() != "Nullus.AssetDefinition" ||
            type == parsed.end() || !type->is_string() ||
            MakeAssetTypeId(type->get_ref<const std::string&>()) != MakeAssetTypeId(typeId.value) ||
            !parsedId || !parsedId->IsValid() ||
            (assetId.IsValid() && AssetId(*parsedId) != assetId) ||
            schema == parsed.end() || !schema->is_string() || schema->get_ref<const std::string&>() != schemaId ||
            !validEnvelopeSchemaVersion ||
            (envelopeSchemaVersion != schemaVersion && envelopeSchemaVersion != 1u))
        {
            diagnostics.emplace_back("Input asset envelope identity or schema does not match the requested asset.");
            return false;
        }
    }

    auto* definitionValue = &parsed;
    if (parsed.is_object())
        if (auto value = parsed.find("value"); value != parsed.end() && value->is_object())
            definitionValue = &*value;

    Asset legacy;
    try
    {
        if (ReadLegacyInputPayload(*definitionValue, schemaId, legacy))
        {
            CopyLegacyInputAsset(result, legacy);
            return true;
        }
    }
    catch (const std::exception& error)
    {
        diagnostics.push_back(error.what());
        return false;
    }

    if (!definitionValue->is_object())
    {
        diagnostics.emplace_back("Input configuration must be an object.");
        return false;
    }
    try
    {
        CheckInputArrayLimits(*definitionValue);
        TransformInputSourceJson(*definitionValue, result);
    }
    catch (const std::exception& error)
    {
        diagnostics.push_back(error.what());
        return false;
    }

    const auto normalizedSource = parsed.dump();
    // Input asset deserializers validate a candidate before changing result.
    meta::Variant target(result, meta::variant_policy::NoCopy {});
    AssetDefinitionReadOptions options {typeId, assetId, std::string(schemaId), schemaVersion};
    options.allowLegacyValue = true;
    options.maxDepth = 96u;
    std::vector<AssetDefinitionDiagnostic> errors;
    bool loaded = AssetDefinitionSerializer::Deserialize(target, normalizedSource, options, errors);
    const bool legacyVersion = !loaded && schemaVersion != 1u &&
        std::any_of(errors.begin(), errors.end(), [](const auto& error)
        { return error.code == "definition-schema-version-mismatch"; });
    if (legacyVersion)
    {
        errors.clear();
        options.expectedSchemaVersion = 1u;
        loaded = AssetDefinitionSerializer::Deserialize(target, normalizedSource, options, errors);
    }
    if (!loaded)
    {
        for (const auto& error : errors) diagnostics.push_back(error.message);
        if (errors.empty()) diagnostics.emplace_back("Input definition is invalid.");
        return false;
    }
    return true;
}

template<class Asset>
bool ReadLegacyInputPayload(const Json& payload, const std::string_view schema, Asset& result)
{
    const auto field = payload.find("serializedPayload");
    if (field == payload.end()) return false;
    if (!payload.contains("version") || payload["version"] != 1 || !field->is_string())
        throw std::invalid_argument("Invalid legacy input definition.");
    const auto& source = field->get_ref<const std::string&>();
    const auto value = Json::parse(source, nullptr, false);
    if (!value.is_object() || value.contains("format") || value.contains("serializedPayload"))
        throw std::invalid_argument("Invalid legacy input payload.");
    std::vector<std::string> diagnostics;
    const std::string schemaName(schema);
    if (!ReadInputSource(source, {}, MakeAssetTypeId(schemaName), schemaName,
            Asset::DefinitionSchemaVersion, result, diagnostics))
        throw std::invalid_argument(diagnostics.empty() ? "Invalid legacy input payload." : diagnostics.front());
    return true;
}

template<class Asset>
bool CompileInputAsset(std::string_view source, const AssetId& assetId, const AssetTypeId& typeId,
    std::string_view schemaId, uint32_t schemaVersion, ArtifactType type, const char* loader,
    ArtifactPayload& artifact, std::string& error)
{
    Asset definition;
    std::vector<std::string> diagnostics;
    if (!ReadInputSource(source, assetId, typeId, schemaId, schemaVersion, definition, diagnostics))
    {
        error = diagnostics.empty() ? "Input definition is invalid." : diagnostics.front();
        return false;
    }
    ArtifactPayload result;
    std::vector<AssetDefinitionDiagnostic> codecErrors;
    if (!GenericStructuredArtifactCodec::Encode(meta::Variant(definition, meta::variant_policy::NoCopy {}),
            {typeId, assetId, std::string(schemaId), schemaVersion}, result.payload, codecErrors))
    {
        error = codecErrors.empty() ? "Input artifact encoding failed." : codecErrors.front().message;
        return false;
    }
    result.artifactType = type;
    result.codecId = loader;
    result.loaderId = loader;
    result.subAssetKey = std::string(loader) + ":main";
    artifact = std::move(result);
    error.clear();
    return true;
}

}

void InputActionsDefinition::Transfer(ObjectArchive& archive)
{
    AssemblyCore::Initialize();
    if (archive.IsWriting())
    {
        TransferInputDefinition(archive, data);
        return;
    }

    InputActionsDefinition candidate;
    TransferInputDefinition(archive, candidate.data);
    std::vector<std::string> diagnostics;
    auto compiled = CompiledInput::Compile(candidate.data, diagnostics);
    if (!compiled)
        throw std::invalid_argument(diagnostics.empty() ? "Invalid input actions." : diagnostics.front());
    data = std::move(candidate.data);
    compiledInput = std::move(compiled);
}

void InputProfileDefinition::Transfer(ObjectArchive& archive)
{
    AssemblyCore::Initialize();
    if (archive.IsWriting())
    {
        TransferInputProfile(archive, data);
        return;
    }

    InputProfile candidate;
    TransferInputProfile(archive, candidate);
    std::vector<std::string> diagnostics;
    if (!ValidateInputProfile(candidate, diagnostics))
        throw std::invalid_argument(diagnostics.empty() ? "Invalid input profile." : diagnostics.front());
    data = std::move(candidate);
}

bool ParseInputDefinition(std::string_view text, InputDefinition& result, std::vector<std::string>& diagnostics)
{
    InputActionsDefinition definition;
    if (!ReadInputSource(text, {}, MakeAssetTypeId("input-actions"), "input-actions",
            InputActionsDefinition::DefinitionSchemaVersion, definition, diagnostics)) return false;
    result = std::move(definition.data);
    return true;
}

std::string SerializeInputDefinition(const InputDefinition& value)
{
    InputActionsDefinition definition;
    definition.data = value;
    std::vector<uint8_t> bytes;
    std::string error;
    if (!AssetDefinitionSerializer::SerializeTransfer(definition, SerializationFormat::JsonText, bytes, error))
        throw std::invalid_argument(error);
    auto result = Json::parse(bytes.begin(), bytes.end());
    TransformInputJson(NLS_TYPEOF(InputDefinition), result, false);
    return result.dump(2);
}

bool ParseInputProfile(std::string_view text, InputProfile& result, std::vector<std::string>& diagnostics)
{
    InputProfileDefinition definition;
    if (!ReadInputSource(text, {}, MakeAssetTypeId("input-profile"), "input-profile",
            InputProfileDefinition::DefinitionSchemaVersion, definition, diagnostics)) return false;
    result = std::move(definition.data);
    return true;
}

std::string SerializeInputProfile(const InputProfile& value)
{
    InputProfileDefinition definition;
    definition.data = value;
    std::vector<uint8_t> bytes;
    std::string error;
    if (!AssetDefinitionSerializer::SerializeTransfer(definition, SerializationFormat::JsonText, bytes, error))
        throw std::invalid_argument(error);
    auto result = Json::parse(bytes.begin(), bytes.end());
    TransformInputJson(NLS_TYPEOF(InputProfile), result, false);
    TransformProfileChords(result, false);
    return result.dump(2);
}

bool LoadInputDefinition(const std::filesystem::path& path, InputDefinition& result, std::vector<std::string>& diagnostics)
{ std::string content; return ReadFile(path, content, diagnostics) && ParseInputDefinition(content, result, diagnostics); }
bool LoadInputProfile(const std::filesystem::path& path, InputProfile& result, std::vector<std::string>& diagnostics)
{ std::string content; return ReadFile(path, content, diagnostics) && ParseInputProfile(content, result, diagnostics); }
bool SaveInputProfile(const std::filesystem::path& path, const InputProfile& profile, std::string& error)
{
    try { return AtomicWrite(path, SerializeInputProfile(profile), error); }
    catch (const std::exception& failure) { error = failure.what(); return false; }
}
bool SaveInputDefinition(const std::filesystem::path& path, const InputDefinition& definition, std::string& error)
{
    try { return AtomicWrite(path, SerializeInputDefinition(definition), error); }
    catch (const std::exception& failure) { error = failure.what(); return false; }
}

bool CompileInputActionsAsset(std::string_view source, const AssetId& assetId, const AssetTypeId& typeId,
    std::string_view schemaId, uint32_t schemaVersion, ArtifactPayload& artifact, std::string& error)
{
    return CompileInputAsset<InputActionsDefinition>(source, assetId, typeId, schemaId, schemaVersion,
        ArtifactType::InputActions, "input-actions", artifact, error);
}

bool CompileInputProfileAsset(std::string_view source, const AssetId& assetId, const AssetTypeId& typeId,
    std::string_view schemaId, uint32_t schemaVersion, ArtifactPayload& artifact, std::string& error)
{
    return CompileInputAsset<InputProfileDefinition>(source, assetId, typeId, schemaId, schemaVersion,
        ArtifactType::InputProfile, "input-profile", artifact, error);
}

namespace
{
constexpr size_t MaximumReplayBytes = 128u * 1024u * 1024u;
constexpr size_t MaximumReplayRecords = 1000000;

template<class Definition, class JsonValue, class Visit>
void ReplayDefinitionPaths(Definition& definition, JsonValue& json, Visit visit)
{
    for (size_t a = 0; a < definition.actions.size(); ++a)
        for (size_t c = 0; c < definition.actions[a].chord.controls.size(); ++c)
            visit(definition.actions[a].chord.controls[c], json["actions"][a]["chord"]["controls"][c]);
    for (size_t c = 0; c < definition.contexts.size(); ++c)
        for (size_t b = 0; b < definition.contexts[c].bindings.size(); ++b)
        {
            auto& binding = definition.contexts[c].bindings[b]; auto& node = json["contexts"][c]["bindings"][b];
            for (size_t p = 0; p < binding.parts.size(); ++p) visit(binding.parts[p].path, node["parts"][p]["path"]);
            for (size_t p = 0; p < binding.chord.controls.size(); ++p) visit(binding.chord.controls[p], node["chord"]["controls"][p]);
        }
}
template<class Profile, class JsonValue, class Visit>
void ReplayProfilePaths(Profile& profile, JsonValue& json, Visit visit)
{
    auto entries = [&](auto& values, auto& nodes)
    {
        for (size_t i = 0; i < values.size(); ++i)
        {
            for (size_t p = 0; p < values[i].parts.size(); ++p) visit(values[i].parts[p].path, nodes[i]["parts"][p]["path"]);
            if (values[i].chord)
                for (size_t p = 0; p < values[i].chord->controls.size(); ++p) visit(values[i].chord->controls[p], nodes[i]["chord"]["controls"][p]);
        }
    };
    entries(profile.overrides, json["overrides"]); entries(profile.unresolved, json["unresolved"]);
}
bool ReplayIdField(const Json& node, const char* field, uint64_t& value)
{
    const auto it = node.find(field); if (it == node.end()) return true;
    if (it->is_string())
    {
        const auto text = it->get<std::string>(); uint64_t candidate = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), candidate);
        if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) return false;
        value = candidate; return true;
    }
    // The bundled JSON facade uses floating point numbers. Accept old numeric
    // identities only when every bit is representable; write new ones as text.
    uint64_t candidate = 0;
    if (!Read(*it, candidate) || candidate > 9007199254740991ull) return false;
    value = candidate; return true;
}
void WriteReplayPath(const ControlPath& path, Json& node) { if (path.deviceId) node["sessionDevice"] = std::to_string(path.deviceId.value); }
void ReadReplayPath(ControlPath& path, const Json& node)
{
    if (!ReplayIdField(node, "sessionDevice", path.deviceId.value)) throw std::invalid_argument("Invalid replay device reference");
}
Json WriteReplayEvent(const InputEvent& event)
{
    if (event.type > InputEventType::DeviceReset || event.ingress > IngressKind::Cocoa || event.source > InputEventSource::Cocoa || static_cast<unsigned>(event.flags) > 15 ||
        !std::isfinite(event.timestamp) || !std::isfinite(event.x) || !std::isfinite(event.y) ||
        !std::isfinite(event.screenX) || !std::isfinite(event.screenY)) throw std::invalid_argument("Nonfinite replay event");
    return {{"sequence", std::to_string(event.sequence)}, {"timestamp", event.timestamp}, {"device", std::to_string(event.device.value)}, {"window", std::to_string(event.window.value)},
        {"type", Write(event.type)}, {"ingress", Write(event.ingress)}, {"source", Write(event.source)}, {"flags", Write(event.flags)}, {"control", event.control},
        {"scanCode", event.scanCode}, {"modifiers", event.modifiers}, {"logicalKey", event.logicalKey},
        {"x", event.x}, {"y", event.y}, {"screenX", event.screenX}, {"screenY", event.screenY}};
}
bool ReadReplayEvent(const Json& j, InputEvent& event)
{
    return j.is_object() && j.contains("type") && ReplayIdField(j, "sequence", event.sequence) && Field(j, "timestamp", event.timestamp) &&
        ReplayIdField(j, "device", event.device.value) && ReplayIdField(j, "window", event.window.value) && Field(j, "type", event.type) &&
        Field(j, "ingress", event.ingress) && Field(j, "source", event.source) && event.source <= InputEventSource::Cocoa && Field(j, "flags", event.flags) && Field(j, "control", event.control) &&
        Field(j, "scanCode", event.scanCode) && Field(j, "modifiers", event.modifiers) && Field(j, "logicalKey", event.logicalKey) &&
        Field(j, "x", event.x) && Field(j, "y", event.y) && Field(j, "screenX", event.screenX) && Field(j, "screenY", event.screenY) &&
        event.type <= InputEventType::DeviceReset && event.ingress <= IngressKind::Cocoa && static_cast<unsigned>(event.flags) <= 15;
}
}

std::string SerializeInputReplay(std::span<const InputReplayRecord> records)
{
    if (records.size() > MaximumReplayRecords) throw std::length_error("Input replay record limit exceeded");
    Json entries = Json::array();
    for (const auto& record : records)
    {
        if (record.operation > ReplayOperation::RebindingSuspension || !std::isfinite(record.time) || record.time < 0 ||
            record.reason > CancelReason::Stop || record.deviceKind > DeviceKind::Gamepad || record.reacquire > Reacquire::ResumeImmediately)
            throw std::invalid_argument("Invalid replay operation/time");
        Json node{{"operation", Write(record.operation)}, {"user", std::to_string(record.user)}, {"object", std::to_string(record.object)}, {"time", record.time},
            {"enabled", record.enabled}, {"priority", record.priority}, {"deviceKind", Write(record.deviceKind)},
            {"reason", Write(record.reason)}, {"reacquire", Write(record.reacquire)}};
        if (record.sequence) node["sequence"] = std::to_string(record.sequence);
        if (record.context.IsValid()) node["context"] = Write(record.context);
        if (record.operation == ReplayOperation::Event) node["event"] = WriteReplayEvent(record.event);
        if (record.operation == ReplayOperation::AddDevice)
            node["device"] = {{"kind", Write(record.device.kind)}, {"name", record.device.name}, {"layout", record.device.layout},
                {"hardwareGuid", record.device.hardwareGuid}, {"rawPointerMotion", record.device.rawPointerMotion},
                {"buttonCount", record.device.buttonCount}, {"axisCount", record.device.axisCount}};
        if (record.operation == ReplayOperation::Definition)
        {
            node["definition"] = nullptr;
            if (record.definition)
            {
                const auto& data = record.definition->GetDefinition();
                auto json = Json::parse(SerializeInputDefinition(data));
                ReplayDefinitionPaths(data, json, WriteReplayPath); node["definition"] = std::move(json);
            }
        }
        if (record.operation == ReplayOperation::Profile)
        {
            auto json = Json::parse(SerializeInputProfile(record.profile));
            ReplayProfilePaths(record.profile, json, WriteReplayPath); node["profile"] = std::move(json);
        }
        entries.push_back(std::move(node));
    }
    auto text = Json{{"format", "Nullus.InputReplay"}, {"version", 1}, {"records", std::move(entries)}}.dump(2);
    if (text.size() > MaximumReplayBytes) throw std::length_error("Input replay file limit exceeded");
    return text;
}
bool ParseInputReplay(std::string_view text, std::vector<InputReplayRecord>& records, std::vector<std::string>& diagnostics)
{
    try
    {
        if (text.size() > MaximumReplayBytes) throw std::length_error("Input replay file limit exceeded");
        auto root = Json::parse(text.begin(), text.end(), [](int depth, Json::parse_event_t, Json&)
        { if (depth > 96) throw std::length_error("Input replay nesting limit exceeded"); return true; });
        if (!root.is_object() || root.value("format", std::string{}) != "Nullus.InputReplay" ||
            !root.contains("version") || root["version"] != 1 || !root.contains("records") ||
            !root["records"].is_array() || root["records"].size() > MaximumReplayRecords)
            throw std::invalid_argument("Invalid .inputreplay data or unsupported version");
        std::vector<InputReplayRecord> candidate; candidate.reserve(root["records"].size());
        for (const auto& node : root["records"])
        {
            InputReplayRecord record;
            if (!node.is_object() || !node.contains("operation") || !Field(node, "operation", record.operation) ||
                record.operation > ReplayOperation::RebindingSuspension || !ReplayIdField(node, "user", record.user) ||
                !ReplayIdField(node, "object", record.object) || !Field(node, "time", record.time) || record.time < 0 ||
                !Field(node, "enabled", record.enabled) || !Field(node, "priority", record.priority) ||
                !Field(node, "deviceKind", record.deviceKind) || record.deviceKind > DeviceKind::Gamepad ||
                !Field(node, "reason", record.reason) || record.reason > CancelReason::Stop ||
                !Field(node, "reacquire", record.reacquire) || record.reacquire > Reacquire::ResumeImmediately ||
                !Field(node, "context", record.context) || !ReplayIdField(node, "sequence", record.sequence)) throw std::invalid_argument("Invalid replay record fields");
            if (record.operation == ReplayOperation::Event && (!node.contains("event") || !ReadReplayEvent(node["event"], record.event)))
                throw std::invalid_argument("Invalid replay control event");
            if (record.operation == ReplayOperation::AddDevice)
            {
                if (!node.contains("device")) throw std::invalid_argument("Missing replay device");
                const auto& device = node["device"];
                if (!Field(device, "kind", record.device.kind) || record.device.kind > DeviceKind::Gamepad ||
                    !Field(device, "name", record.device.name) || !Field(device, "layout", record.device.layout) ||
                    !Field(device, "hardwareGuid", record.device.hardwareGuid) || !Field(device, "rawPointerMotion", record.device.rawPointerMotion) ||
                    !Field(device, "buttonCount", record.device.buttonCount) || record.device.buttonCount > ButtonControlCount ||
                    !Field(device, "axisCount", record.device.axisCount) || record.device.axisCount > AxisControlCount)
                    throw std::invalid_argument("Invalid replay device layout");
            }
            if (record.operation == ReplayOperation::Definition)
            {
                if (!node.contains("definition")) throw std::invalid_argument("Missing replay action definition");
                if (!node["definition"].is_null())
                {
                    InputDefinition data;
                    if (!ParseInputDefinition(node["definition"].dump(), data, diagnostics)) return false;
                    ReplayDefinitionPaths(data, node["definition"], ReadReplayPath);
                    record.definition = CompiledInput::Compile(std::move(data), diagnostics);
                    if (!record.definition) return false;
                }
            }
            if (record.operation == ReplayOperation::Profile)
            {
                if (!node.contains("profile") || !ParseInputProfile(node["profile"].dump(), record.profile, diagnostics)) return false;
                ReplayProfilePaths(record.profile, node["profile"], ReadReplayPath);
            }
            candidate.push_back(std::move(record));
        }
        records = std::move(candidate); return true;
    }
    catch (const std::exception& error) { diagnostics.push_back(error.what()); return false; }
}
bool SaveInputReplay(const std::filesystem::path& path, std::span<const InputReplayRecord> records, std::string& error)
{
    try { return AtomicWrite(path, SerializeInputReplay(records), error); }
    catch (const std::exception& failure) { error = failure.what(); return false; }
}
bool LoadInputReplay(const std::filesystem::path& path, std::vector<InputReplayRecord>& records, std::vector<std::string>& diagnostics)
{
    const NLS::Core::QueryResult<uint64_t> lengthResult =
        NLS::Core::FilesystemQuery::FileSize(path);
    if (!lengthResult.Ok() || lengthResult.value > MaximumReplayBytes)
    {
        diagnostics.push_back(lengthResult.Ok()
            ? "Input replay file limit exceeded"
            : std::string("Input replay file unavailable (") +
                NLS::Core::FilesystemQuery::DescribeError(lengthResult.error) + ")");
        return false;
    }
    std::string text; return ReadFile(path, text, diagnostics) && ParseInputReplay(text, records, diagnostics);
}
}
