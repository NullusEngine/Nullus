#include "Assets/ImporterConfigCodec.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <map>
#include <mutex>
#include <sstream>
#include <string_view>
#include <unordered_map>

#include <Reflection/Constructor.h>
#include <Reflection/Enum.h>
#include <Reflection/Field.h>
#include <Reflection/RuntimeMetaProperties.h>
#include <Serialize/NativeSerializedStream.h>

#include "Assets/ImporterConfigSettings.h"
#include "Assets/ImporterTypeRegistry.h"
#include "Core/Modules/ExtensionRequests.h"
#include "ServiceLocator.h"

namespace NLS::Editor
{
namespace
{
using NLS::Core::AssetType;
using NLS::Engine::NativeSerializedStreamCodec;
using NLS::Engine::SerializedNodeKind;
using NLS::Engine::SerializedNumericKind;

// Importer ids are persisted as IMPORTER_ID in .meta. The mapping lives here so
// a new importer only adds one row plus its reflected configuration struct.
constexpr const char* kModelImporterId = "scene-model";
constexpr const char* kTextureImporterId = "texture";

std::string LowerAscii(std::string_view value)
{
    std::string result;
    result.reserve(value.size());
    for (const unsigned char character : value)
        result.push_back(static_cast<char>(std::tolower(character)));
    return result;
}

std::string Trim(std::string value)
{
    auto begin = value.begin();
    while (begin != value.end() && std::isspace(static_cast<unsigned char>(*begin)))
        ++begin;
    auto end = value.end();
    while (end != begin && std::isspace(static_cast<unsigned char>(*(end - 1))))
        --end;
    return std::string(begin, end);
}

bool ParseStrictBool(const std::string_view value, bool& result)
{
    const auto lowered = LowerAscii(value);
    if (lowered == "true" || lowered == "1")
    {
        result = true;
        return true;
    }
    if (lowered == "false" || lowered == "0")
    {
        result = false;
        return true;
    }
    return false;
}

bool ParseFloating(const std::string_view value, double& result)
{
    const auto trimmed = Trim(std::string(value));
    if (trimmed.empty())
        return false;
    char* end = nullptr;
    const auto parsed = std::strtod(trimmed.c_str(), &end);
    if (end == trimmed.c_str() || *end != '\0' || !std::isfinite(parsed))
        return false;
    result = parsed;
    return true;
}

bool ParseSigned(const std::string_view value, int64_t& result)
{
    const auto trimmed = Trim(std::string(value));
    if (trimmed.empty())
        return false;
    int64_t parsed = 0;
    const auto [end, error] = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), parsed);
    if (error != std::errc {} || end != trimmed.data() + trimmed.size())
        return false;
    result = parsed;
    return true;
}

bool ParseUnsigned(const std::string_view value, uint64_t& result)
{
    const auto trimmed = Trim(std::string(value));
    if (trimmed.empty() || trimmed.front() == '-')
        return false;
    uint64_t parsed = 0;
    const auto [end, error] = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), parsed);
    if (error != std::errc {} || end != trimmed.data() + trimmed.size())
        return false;
    result = parsed;
    return true;
}

std::string FormatFloating(const double value)
{
    std::ostringstream text;
    // 12 significant digits keeps authoring intent for the importer knobs
    // without turning 0.5 into 0.5000000000000001.
    text.precision(12);
    text << value;
    std::string result = text.str();
    if (result.find('.') == std::string::npos && result.find('e') == std::string::npos &&
        result.find("nan") == std::string::npos && result.find("inf") == std::string::npos)
        result += ".0";
    return result;
}

std::string JoinTokens(const std::vector<std::string>& values)
{
    std::string result;
    for (size_t index = 0u; index < values.size(); ++index)
    {
        if (index != 0u)
            result.push_back(';');
        result += values[index];
    }
    return result;
}

std::vector<std::string> SplitMetaKeys(const std::string_view value)
{
    std::vector<std::string> result;
    size_t start = 0u;
    while (start <= value.size())
    {
        const auto separator = value.find(';', start);
        const auto end = separator == std::string_view::npos ? value.size() : separator;
        auto token = Trim(std::string(value.substr(start, end - start)));
        if (!token.empty())
            result.push_back(std::move(token));
        if (separator == std::string_view::npos)
            break;
        start = separator + 1u;
    }
    return result;
}

// Per-component splitting for multi-key composite values. Components never
// contain ';' for the numeric types this schema uses.
std::vector<std::string> SplitComponentValues(const std::string_view value)
{
    std::vector<std::string> result;
    size_t start = 0u;
    while (start <= value.size())
    {
        const auto separator = value.find(';', start);
        const auto end = separator == std::string_view::npos ? value.size() : separator;
        result.emplace_back(Trim(std::string(value.substr(start, end - start))));
        if (separator == std::string_view::npos)
            break;
        start = separator + 1u;
    }
    return result;
}

std::vector<std::string> MetaKeysForField(const meta::Field& field)
{
    if (const auto* keys = field.GetMeta().GetProperty<meta::MetaKeys>(); keys != nullptr)
    {
        auto parsed = SplitMetaKeys(keys->values);
        if (!parsed.empty())
            return parsed;
    }
    if (const auto* key = field.GetMeta().GetProperty<meta::MetaKey>(); key != nullptr && !key->value.empty())
        return {key->value};
    return {field.GetName()};
}

// The reflected codec names vector components x/y/z/w, including Vector4.
// Multi-key .meta fields therefore map one key per component in that order.
// Only the component count is needed here; component names are produced by
// WriteCompositeVector from the actual vector members.
std::vector<std::string> CompositeComponentNames(const meta::Type& type)
{
    if (type == NLS_TYPEOF(NLS::Maths::Vector2))
        return {"x", "y"};
    if (type == NLS_TYPEOF(NLS::Maths::Vector3))
        return {"x", "y", "z"};
    if (type == NLS_TYPEOF(NLS::Maths::Vector4))
        return {"x", "y", "z", "w"};
    return {};
}

bool ReadFloatComponent(const std::string& text, float& result)
{
    double parsed = 0.0;
    if (!ParseFloating(text, parsed))
        return false;
    result = static_cast<float>(parsed);
    return true;
}

template <typename TVector>
bool ReadCompositeVector(
    const std::vector<std::string>& texts,
    const size_t componentCount,
    TVector& result)
{
    if (componentCount != texts.size())
        return false;
    std::vector<float> values;
    values.reserve(texts.size());
    for (const auto& text : texts)
    {
        float component = 0.0f;
        if (!ReadFloatComponent(text, component))
            return false;
        values.push_back(component);
    }
    if (values.size() > 0u) result.x = values[0];
    if (values.size() > 1u) result.y = values[1];
    if constexpr (requires(TVector& v) { v.z; })
    {
        if (values.size() > 2u) result.z = values[2];
    }
    if constexpr (requires(TVector& v) { v.w; })
    {
        if (values.size() > 3u) result.w = values[3];
    }
    return true;
}

template <typename TVector>
std::vector<std::string> WriteCompositeVector(const TVector& vector)
{
    std::vector<std::string> result;
    result.push_back(FormatFloating(vector.x));
    result.push_back(FormatFloating(vector.y));
    if constexpr (requires(const TVector& v) { v.z; })
        result.push_back(FormatFloating(vector.z));
    if constexpr (requires(const TVector& v) { v.w; })
        result.push_back(FormatFloating(vector.w));
    return result;
}

bool IsIntegerFieldType(const meta::Type& type)
{
    return type.IsPrimitive() && !type.IsFloatingPoint() && type != NLS_TYPEOF(bool);
}

bool IsCompositeVectorType(const meta::Type& type)
{
    return type == NLS_TYPEOF(NLS::Maths::Vector2) || type == NLS_TYPEOF(NLS::Maths::Vector3) ||
        type == NLS_TYPEOF(NLS::Maths::Vector4);
}
}

std::string NormalizeImporterSettingToken(const std::string_view name)
{
    std::string result;
    result.reserve(name.size() + 4u);
    for (size_t index = 0u; index < name.size(); ++index)
    {
        const auto value = static_cast<unsigned char>(name[index]);
        if (index != 0u && std::isupper(value) != 0 &&
            (std::islower(static_cast<unsigned char>(name[index - 1u])) != 0 ||
             (index + 1u < name.size() && std::islower(static_cast<unsigned char>(name[index + 1u])) != 0)))
        {
            result.push_back('-');
        }
        result.push_back(static_cast<char>(std::tolower(value)));
    }
    return result;
}

std::string ImporterEnumToken(const meta::Type& enumType, const meta::Variant& value)
{
    if (!enumType.IsEnum() || !value.IsValid())
        return {};
    const auto key = enumType.GetEnum().GetKey(value);
    return key.empty() ? std::string {} : NormalizeImporterSettingToken(key);
}

meta::Variant ImporterEnumFromToken(const meta::Type& enumType, const std::string_view token)
{
    if (!enumType.IsEnum())
        return {};
    const auto lowered = LowerAscii(token);
    for (const auto& key : enumType.GetEnum().GetKeys())
    {
        if (NormalizeImporterSettingToken(key) == lowered || LowerAscii(key) == lowered)
            return enumType.GetEnum().GetValue(key);
    }
    return {};
}

meta::Type ResolveImporterConfigType(const std::string_view importerId)
{
    // The registry owns id -> reflected class mappings. Plugin ids resolve onto
    // the generic importer surface, matching a shared importer for
    // every type that reads the same reflected configuration.
    EnsureBuiltinImportersRegistered();
    if (const auto* descriptor = ImporterTypeRegistry::Get().FindById(importerId))
        return descriptor->type;
    if (importerId.starts_with("plugin:"))
    {
        ImporterTypeRegistry::Get().RegisterPluginImporter(importerId);
        if (const auto* descriptor = ImporterTypeRegistry::Get().FindById(importerId))
            return descriptor->type;
    }
    const auto id = LowerAscii(importerId);
    if (id == kModelImporterId)
        return NLS_TYPEOF(ModelImporter);
    if (id == kTextureImporterId)
        return NLS_TYPEOF(TextureImporter);
    return NLS_TYPEOF(GenericImporter);
}

std::string ResolveImporterIdForAsset(
    const std::string& persistedImporterId,
    const std::filesystem::path& assetPath,
    const AssetType assetType)
{
    if (!persistedImporterId.empty() && persistedImporterId != "unknown")
        return persistedImporterId;
    if (NLS::Core::ServiceLocator::Contains<NLS::Core::ExtensionRequests>())
    {
        if (const auto importer = NLS::Core::ServiceLocator::Get<NLS::Core::ExtensionRequests>().ImporterFor(assetPath))
            return "plugin:" + importer->id;
    }
    return NLS::Core::InferImporterId(assetType);
}

ImporterConfigInstance MakeImporterConfigInstance(const meta::Type type)
{
    ImporterConfigInstance instance;
    if (!type.IsValid() || !type.IsClass())
        return instance;

    // Importers are plain reflected values, so the ordinary by-value constructor
    // yields an owning Variant. Nothing needs to adopt a raw pointer.
    const auto constructor = type.GetConstructor();
    if (!constructor.IsValid())
        return instance;

    auto created = constructor.Invoke();
    if (!created.IsValid())
        return instance;

    // Confirms the constructed value really is an AssetImporter: GetValue
    // upcasts the owned value to its importer base, which only exists for
    // importer types.
    if (!type.IsA(NLS_TYPEOF(AssetImporter)))
        return instance;

    instance.view = std::move(created);
    return instance;
}

std::vector<ImporterConfigFieldKey> EnumerateImporterConfigFields(const meta::Type type)
{
    std::vector<ImporterConfigFieldKey> result;
    if (!type.IsValid() || !type.IsClass())
        return result;
    for (const auto& field : type.GetFields())
    {
        if (!field.IsValid())
            continue;
        ImporterConfigFieldKey key;
        key.fieldName = field.GetName();
        key.metaKeys = MetaKeysForField(field);
        result.push_back(std::move(key));
    }
    return result;
}

std::vector<std::string> MetaKeysForFieldName(
    const std::vector<ImporterConfigFieldKey>& fields,
    const std::string_view fieldName)
{
    for (const auto& field : fields)
        if (field.fieldName == fieldName)
            return field.metaKeys;
    return {std::string(fieldName)};
}

namespace
{
bool ReadScalarField(
    const meta::Field& field,
    const std::map<std::string, std::string>& settings,
    meta::Variant& value,
    std::string* error)
{
    const auto type = field.GetType();
    const auto keys = MetaKeysForField(field);
    const auto found = settings.find(keys.front());
    if (found == settings.end())
        return false;
    const auto& text = found->second;

    if (type == NLS_TYPEOF(bool))
    {
        bool parsed = false;
        if (!ParseStrictBool(text, parsed))
            return false;
        value = meta::Variant(parsed);
        return true;
    }
    if (type.IsEnum())
    {
        const auto parsed = ImporterEnumFromToken(type, text);
        if (!parsed.IsValid())
        {
            if (error != nullptr)
                *error = "Unknown importer enum token for " + keys.front() + ": " + text;
            return false;
        }
        value = parsed;
        return true;
    }
    if (type.IsFloatingPoint() || IsIntegerFieldType(type) || type == NLS_TYPEOF(std::string))
    {
        // Width, sign and string handling live in the reflection codec so the
        // importer cannot drift from the inspector or NXML.
        return type.TryParseScalar(text, value);
    }
    return false;
}

bool WriteScalarField(
    const meta::Field& field,
    const meta::Variant& value,
    std::vector<std::string>& tokens,
    std::string* error)
{
    const auto type = field.GetType();
    if (!value.IsValid())
        return false;
    if (type == NLS_TYPEOF(bool))
    {
        tokens.push_back(value.ToBool() ? "true" : "false");
        return true;
    }
    if (type.IsEnum())
    {
        const auto token = ImporterEnumToken(type, value);
        if (token.empty())
        {
            if (error != nullptr)
                *error = "Importer enum value has no persisted token: " + field.GetName();
            return false;
        }
        tokens.push_back(token);
        return true;
    }
    if (type.IsFloatingPoint())
    {
        tokens.push_back(FormatFloating(value.ToDouble()));
        return true;
    }
    if (IsIntegerFieldType(type))
    {
        const auto token = type.FormatScalar(value);
        if (token.empty())
            return false;
        tokens.push_back(token);
        return true;
    }
    if (type == NLS_TYPEOF(std::string))
    {
        tokens.push_back(value.ToString());
        return true;
    }
    return false;
}
}

bool ReadImporterConfigField(
    const meta::Field& field,
    const std::map<std::string, std::string>& settings,
    meta::Variant& instance,
    std::string* error)
{
    if (!field.IsValid() || !instance.IsValid() || !field.GetClassType().IsValid())
        return false;
    const auto type = field.GetType();
    const auto keys = MetaKeysForField(field);

    if (IsCompositeVectorType(type))
    {
        // Historical .meta files may only override some components (for
        // example only SPRITE_PIVOT_X). Missing components keep the value the
        // caller already holds, which is the C++ default on a fresh decode.
        std::vector<std::string> texts;
        texts.reserve(keys.size());
        bool anyPresent = false;
        for (const auto& key : keys)
        {
            const auto found = settings.find(key);
            texts.push_back(found != settings.end() ? found->second : std::string {});
            anyPresent |= found != settings.end();
        }
        if (!anyPresent || texts.size() != CompositeComponentNames(type).size())
            return false;

        auto vector = field.GetValue(instance);
        NLS::Maths::Vector2 v2 {};
        NLS::Maths::Vector3 v3 {};
        NLS::Maths::Vector4 v4 {};
        float* components = nullptr;
        if (type == NLS_TYPEOF(NLS::Maths::Vector2))
        {
            if (vector.IsValid() && vector.GetType() == type) v2 = vector.GetValue<NLS::Maths::Vector2>();
            components = &v2.x;
        }
        else if (type == NLS_TYPEOF(NLS::Maths::Vector3))
        {
            if (vector.IsValid() && vector.GetType() == type) v3 = vector.GetValue<NLS::Maths::Vector3>();
            components = &v3.x;
        }
        else
        {
            if (vector.IsValid() && vector.GetType() == type) v4 = vector.GetValue<NLS::Maths::Vector4>();
            components = &v4.x;
        }
        // Vector2/3/4 declare a contiguous x/y/z/w layout, so indexed access is
        // well defined for a fixed component count.
        for (size_t index = 0u; index < texts.size() && index < 4u; ++index)
        {
            if (texts[index].empty()) continue;
            float parsed = 0.0f;
            if (!ReadFloatComponent(texts[index], parsed)) return false;
            components[index] = parsed;
        }
        // Write through the reflected field so the configuration instance keeps
        // its own type; assigning the Variant directly would replace the whole
        // configuration object with a bare Vector2.
        meta::Variant decodedVector;
        if (type == NLS_TYPEOF(NLS::Maths::Vector2)) decodedVector = meta::Variant(v2);
        else if (type == NLS_TYPEOF(NLS::Maths::Vector3)) decodedVector = meta::Variant(v3);
        else decodedVector = meta::Variant(v4);
        return field.SetValue(instance, decodedVector);
    }

    meta::Variant decoded;
    if (!ReadScalarField(field, settings, decoded, error))
        return false;
    return field.SetValue(instance, decoded);
}

bool WriteImporterConfigField(
    const meta::Field& field,
    const meta::Variant& instance,
    const meta::Variant& defaults,
    std::map<std::string, std::string>& settings,
    std::string* error,
    const bool omitDefaults)
{
    if (!field.IsValid() || !instance.IsValid() || !defaults.IsValid())
        return false;
    const auto type = field.GetType();
    const auto keys = MetaKeysForField(field);
    const auto current = field.GetValue(instance);

    std::vector<std::string> tokens;
    if (IsCompositeVectorType(type))
    {
        if (type == NLS_TYPEOF(NLS::Maths::Vector2))
            tokens = WriteCompositeVector(current.GetValue<NLS::Maths::Vector2>());
        else if (type == NLS_TYPEOF(NLS::Maths::Vector3))
            tokens = WriteCompositeVector(current.GetValue<NLS::Maths::Vector3>());
        else
            tokens = WriteCompositeVector(current.GetValue<NLS::Maths::Vector4>());
        if (tokens.size() != keys.size())
            return false;
    }
    else
    {
        if (!WriteScalarField(field, current, tokens, error))
            return false;
    }

    const bool matchesDefault = ImporterConfigFieldMatchesDefault(field, instance, defaults);
    for (size_t index = 0u; index < keys.size(); ++index)
    {
        if (omitDefaults && matchesDefault)
            settings.erase(keys[index]);
        else
            settings[keys[index]] = tokens[index];
    }
    return true;
}

bool ImporterConfigFieldMatchesDefault(
    const meta::Field& field,
    const meta::Variant& instance,
    const meta::Variant& defaults)
{
    if (!field.IsValid() || !instance.IsValid() || !defaults.IsValid())
        return false;
    const auto type = field.GetType();
    const auto current = field.GetValue(instance);
    const auto baseline = field.GetValue(defaults);
    if (!current.IsValid() || !baseline.IsValid())
        return false;

    if (type.IsFloatingPoint())
        return current.ToDouble() == baseline.ToDouble();
    if (IsCompositeVectorType(type))
    {
        if (type == NLS_TYPEOF(NLS::Maths::Vector2))
        {
            const auto left = current.GetValue<NLS::Maths::Vector2>();
            const auto right = baseline.GetValue<NLS::Maths::Vector2>();
            return left.x == right.x && left.y == right.y;
        }
        if (type == NLS_TYPEOF(NLS::Maths::Vector3))
        {
            const auto left = current.GetValue<NLS::Maths::Vector3>();
            const auto right = baseline.GetValue<NLS::Maths::Vector3>();
            return left.x == right.x && left.y == right.y && left.z == right.z;
        }
        const auto left = current.GetValue<NLS::Maths::Vector4>();
        const auto right = baseline.GetValue<NLS::Maths::Vector4>();
        return left.x == right.x && left.y == right.y && left.z == right.z && left.w == right.w;
    }
    if (type.IsEnum())
        return type.GetEnum().GetBits(current) == type.GetEnum().GetBits(baseline);
    return current.ToString() == baseline.ToString();
}

bool DecodeImporterConfig(
    const meta::Type type,
    const std::map<std::string, std::string>& settings,
    meta::Variant& instance,
    std::string* error)
{
    if (!type.IsValid() || !instance.IsValid())
        return false;
    for (const auto& field : type.GetFields())
        if (!ReadImporterConfigField(field, settings, instance, error))
            continue;
    return true;
}

bool EncodeImporterConfig(
    const meta::Type type,
    const meta::Variant& instance,
    std::map<std::string, std::string>& settings,
    std::string* error,
    const bool omitDefaults)
{
    if (!type.IsValid() || !instance.IsValid())
        return false;
    // Defaults come from a freshly constructed value instance: importers are
    // plain reflected value types, so the Variant owns the default object.
    const auto defaults = MakeImporterConfigInstance(type);
    if (!defaults.IsValid())
        return false;
    for (const auto& field : type.GetFields())
        WriteImporterConfigField(field, instance, defaults.view, settings, error, omitDefaults);
    return true;
}

bool ImporterConfigEquals(
    const meta::Type type,
    const meta::Variant& left,
    const meta::Variant& right)
{
    if (!type.IsValid() || !left.IsValid() || !right.IsValid())
        return false;
    for (const auto& field : type.GetFields())
    {
        if (!field.IsValid())
            continue;
        if (!ImporterConfigFieldMatchesDefault(field, left, right))
            return false;
    }
    return true;
}
} // namespace NLS::Editor
