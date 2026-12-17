#include "MaterialAsset.h"
#include "Core/Filesystem/FileSystem.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>
#include <type_traits>
#include <utility>
#include "Core/Filesystem/FileSystemQuery.h"
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif
#include <Json/json.hpp>
#include "Assets/SerializedFile.h"
#include "Assets/StructuredArtifactCodec.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetReference.h"
#include "AssemblyRender.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Reflection/Variant.h"
#include "Rendering/Resources/MaterialSerialization.h"
#include "Guid.h"

namespace NLS::Render
{
namespace
{
using Json = nlohmann::json;
using Type = UniformType;

MaterialAssetReference ReadReference(const Json& ref)
{ return {ref.value("guid",std::string{}),ref.value("subAsset",std::string{}),ref.value("path",std::string{})}; }

template<class Source>
void AssignMaterialState(MaterialAsset& target, Source&& source)
{
    AssemblyRender::Initialize();
    meta::Variant targetValue(target, meta::variant_policy::NoCopy {});
    meta::Variant sourceValue(source, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionSerializer::CopyFields(targetValue, sourceValue);
    target.identity = std::forward<Source>(source).identity;
    target.staticParameters = std::forward<Source>(source).staticParameters;
    target.renderStateOverrides = std::forward<Source>(source).renderStateOverrides;
    target.samplerOverrides = std::forward<Source>(source).samplerOverrides;
}

void TransferMaterialDefault(Core::ObjectArchive& archive,
    MaterialParameterValue& value, uint32_t& valueType)
{
    if (archive.IsWriting())
        valueType = static_cast<uint32_t>(value.index());
    archive.TransferField("valueType", valueType);

    if (archive.IsWriting())
    {
        std::visit([&](const auto& item)
        {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>)
                archive.TransferNullField("default");
            else if constexpr (std::is_same_v<T, std::array<float, 4>> ||
                std::is_same_v<T, std::array<float, 16>>)
            {
                auto serialized = item;
                archive.TransferSequence("default", serialized);
            }
            else
                archive.TransferField("default", item);
        }, value);
        return;
    }

    switch (valueType)
    {
    case 0:
        archive.TransferNullField("default");
        value = std::monostate{};
        break;
    case 1:
    {
        bool item = false;
        archive.TransferField("default", item);
        value = item;
        break;
    }
    case 2:
    {
        int32_t item = 0;
        archive.TransferField("default", item);
        value = item;
        break;
    }
    case 3:
    {
        float item = 0.0f;
        archive.TransferField("default", item);
        value = item;
        break;
    }
    case 4:
    {
        std::array<float, 4> item{};
        archive.TransferSequence("default", item);
        value = item;
        break;
    }
    case 5:
    {
        std::string item;
        archive.TransferField("default", item);
        value = std::move(item);
        break;
    }
    case 6:
    {
        std::array<float, 16> item{};
        archive.TransferSequence("default", item);
        value = item;
        break;
    }
    default:
        throw std::invalid_argument("Unsupported material parameter value type.");
    }
}

void TransferMaterialParameter(Core::ObjectArchive& archive, MaterialParameterOverride& parameter)
{
    uint64_t id = parameter.id ? parameter.id : MakeMaterialParameterId("legacy", parameter.name);
    std::string name = parameter.name;
    int32_t type = static_cast<int32_t>(parameter.type);
    Core::AssetReference textureReference = parameter.textureReference;
    MaterialParameterValue defaultValue = parameter.textureReference.Empty()
        ? parameter.GetValue() : MaterialParameterValue{std::monostate{}};
    uint32_t valueType = static_cast<uint32_t>(defaultValue.index());

    archive.TransferField("id", id);
    archive.TransferField("name", name);
    archive.TransferField("type", type);
    TransferMaterialDefault(archive, defaultValue, valueType);

    std::string displayName;
    std::string group;
    bool color = false;
    bool isStatic = false;
    if (archive.IsWriting() || archive.HasField("displayName"))
        archive.TransferField("displayName", displayName);
    if (archive.IsWriting() || archive.HasField("group"))
        archive.TransferField("group", group);
    if (archive.IsWriting() || archive.HasField("color"))
        archive.TransferField("color", color);
    if (archive.IsWriting() || archive.HasField("static"))
        archive.TransferField("static", isStatic);
    if (archive.IsReading() && archive.HasField("range"))
    {
        std::array<float, 2> range{};
        archive.TransferSequence("range", range);
    }

    if (archive.IsWriting())
    {
        if (!textureReference.Empty())
            archive.TransferField("textureReference", textureReference);
        return;
    }

    if (archive.HasField("textureReference"))
        archive.TransferField("textureReference", textureReference);
    if (type < static_cast<int32_t>(UniformType::UNIFORM_BOOL) ||
        type > static_cast<int32_t>(UniformType::UNIFORM_SAMPLER_CUBE))
        throw std::invalid_argument("Unknown material parameter uniform type.");

    parameter.id = id;
    parameter.name = std::move(name);
    parameter.type = static_cast<UniformType>(type);
    parameter.SetValue(std::move(defaultValue));
    if (!textureReference.Empty())
    {
        if (parameter.type != UniformType::UNIFORM_SAMPLER_2D &&
            parameter.type != UniformType::UNIFORM_SAMPLER_CUBE)
            throw std::invalid_argument("Only texture parameters may contain an asset reference.");
        if (!std::holds_alternative<std::monostate>(defaultValue))
            throw std::invalid_argument("Texture parameter has both a value and an asset reference.");
        parameter.textureReference = std::move(textureReference);
    }
}

void TransferMaterialSampler(Core::ObjectArchive& archive, SamplerDesc& sampler)
{
    int32_t wrapU = static_cast<int32_t>(sampler.wrapU);
    int32_t wrapV = static_cast<int32_t>(sampler.wrapV);
    int32_t wrapW = static_cast<int32_t>(sampler.wrapW);
    int32_t minFilter = static_cast<int32_t>(sampler.minFilter);
    int32_t magFilter = static_cast<int32_t>(sampler.magFilter);
    int32_t mipFilter = static_cast<int32_t>(sampler.mipFilter);
    uint32_t anisotropy = sampler.maxAnisotropy;
    float minLod = sampler.minLod;
    float maxLod = sampler.maxLod;
    float bias = sampler.mipLodBias;
    bool compare = sampler.compareEnabled;
    int32_t compareFunc = static_cast<int32_t>(sampler.compareFunc);

    archive.TransferField("wrapU", wrapU);
    archive.TransferField("wrapV", wrapV);
    archive.TransferField("wrapW", wrapW);
    archive.TransferField("min", minFilter);
    archive.TransferField("mag", magFilter);
    archive.TransferField("mip", mipFilter);
    archive.TransferField("anisotropy", anisotropy);
    archive.TransferField("minLod", minLod);
    archive.TransferField("maxLod", maxLod);
    archive.TransferField("bias", bias);
    archive.TransferField("compare", compare);
    archive.TransferField("compareFunc", compareFunc);
    archive.TransferSequence("border", sampler.borderColor);

    if (archive.IsReading())
    {
        sampler.wrapU = static_cast<TextureWrap>(wrapU);
        sampler.wrapV = static_cast<TextureWrap>(wrapV);
        sampler.wrapW = static_cast<TextureWrap>(wrapW);
        sampler.minFilter = static_cast<TextureFilter>(minFilter);
        sampler.magFilter = static_cast<TextureFilter>(magFilter);
        sampler.mipFilter = static_cast<TextureMipFilter>(mipFilter);
        sampler.maxAnisotropy = anisotropy;
        sampler.minLod = minLod;
        sampler.maxLod = maxLod;
        sampler.mipLodBias = bias;
        sampler.compareEnabled = compare;
        sampler.compareFunc = static_cast<EComparaisonAlgorithm>(compareFunc);
    }
}

void TransferMaterialFields(Core::ObjectArchive& archive, MaterialAsset& asset)
{
    meta::Variant reflected(asset, meta::variant_policy::NoCopy {});
    archive.ValidateObjectFields(reflected,
        {"identity", "legacyParameters", "staticParameters", "renderStateOverrides", "samplerOverrides"});

    archive.TransferField("name", asset.name);
    archive.TransferField("version", asset.version);
    archive.TransferField("identity", asset.identity);
    archive.TransferField("shader", asset.shader);
    archive.TransferField("parent", asset.parent);

    if (!archive.BeginObjectField("parameters"))
        throw std::invalid_argument("Material definition is missing its parameter schema.");
    uint32_t parameterSchemaVersion = 1u;
    archive.TransferField("version", parameterSchemaVersion);
    if (parameterSchemaVersion != 1u)
        throw std::invalid_argument("Unsupported material parameter schema version.");
    archive.TransferSequence("parameters", asset.parameters,
        [](Core::ObjectArchive& nested, MaterialParameterOverride& parameter)
        {
            TransferMaterialParameter(nested, parameter);
        }, 65536u);
    archive.EndObject();

    std::vector<std::string> legacyParameters;
    if (archive.IsWriting())
        for (const auto& parameter : asset.parameters)
            if (parameter.id == 0u)
                legacyParameters.push_back(parameter.name);
    archive.TransferSequence("legacyParameters", legacyParameters, 65536u);

    archive.TransferMap("staticParameters", asset.staticParameters, 65536u);
    archive.TransferMap("renderStateOverrides", asset.renderStateOverrides, 65536u);

    if (!archive.BeginObjectField("samplerOverrides"))
        throw std::invalid_argument("Material definition is missing its sampler overrides.");
    if (archive.IsWriting())
    {
        for (auto& [name, sampler] : asset.samplerOverrides)
        {
            if (!archive.BeginObjectField(name))
                throw std::invalid_argument("Cannot write material sampler override.");
            TransferMaterialSampler(archive, sampler);
            archive.EndObject();
        }
    }
    else
    {
        std::map<std::string, SamplerDesc> samplers;
        for (const auto& name : archive.GetFieldNames())
        {
            SamplerDesc sampler;
            if (!archive.BeginObjectField(name))
                throw std::invalid_argument("Invalid material sampler override.");
            TransferMaterialSampler(archive, sampler);
            archive.EndObject();
            samplers.emplace(name, std::move(sampler));
        }
        asset.samplerOverrides = std::move(samplers);
    }
    archive.EndObject();

    if (archive.IsReading())
    {
        for (const auto& legacyName : legacyParameters)
            for (auto& parameter : asset.parameters)
                if (parameter.name == legacyName)
                    parameter.id = 0u;
    }
}

}

bool IsMaterialShaderSourcePath(const std::string_view path)
{
    auto extension = std::filesystem::path(std::string(path)).extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
        [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    return extension == ".shader" || extension == ".shadergraph";
}

MaterialParameterOverride::MaterialParameterOverride(
    MaterialParameterId parameterId, std::string parameterName, UniformType parameterType, MaterialParameterValue value)
    : id(parameterId), name(std::move(parameterName)), type(parameterType)
{
    SetValue(std::move(value));
}

MaterialParameterValue MaterialParameterOverride::GetValue() const
{
    if (!textureReference.Empty())
    {
        auto text = textureReference.guid.empty() ? textureReference.path : textureReference.guid;
        if (!textureReference.subAssetKey.empty())
            text += "#" + textureReference.subAssetKey;
        return text;
    }
    if ((type == UniformType::UNIFORM_SAMPLER_2D || type == UniformType::UNIFORM_SAMPLER_CUBE) &&
        std::holds_alternative<std::monostate>(m_value))
        return std::string{};
    return m_value;
}

void MaterialParameterOverride::SetValue(MaterialParameterValue value)
{
    textureReference = {};
    const auto* path = std::get_if<std::string>(&value);
    if ((type == UniformType::UNIFORM_SAMPLER_2D || type == UniformType::UNIFORM_SAMPLER_CUBE) &&
        path && !path->empty() && *path != "white" && *path != "black" && *path != "bump")
    {
        auto reference = Core::AssetReference::Parse(*path);
        if (!reference.Empty())
        {
            textureReference = std::move(reference);
            m_value = std::string{};
            return;
        }
    }
    m_value = std::move(value);
}

bool MaterialAsset::Validate(std::string& error) const
{
    if (version != DefinitionSchemaVersion || shader.Empty() == parent.Empty())
    { error = "Material requires exactly one shader or parent reference"; return false; }
    if (!shader.path.empty() && !IsMaterialShaderSourcePath(shader.path))
    { error = "Material shader reference must name a .shader or .shadergraph asset"; return false; }
    std::set<std::string> names;
    std::set<uint64_t> ids;
    for (const auto& parameter : parameters)
    {
        if (parameter.name.empty() || !names.insert(parameter.name).second ||
            (parameter.id && !ids.insert(parameter.id).second))
        { error = "Duplicate or empty material override: " + parameter.name; return false; }
        if(!ValidateMaterialParameterValue(parameter.type,parameter.GetValue()))
        {error="Material override has an incompatible type or nonfinite value: "+parameter.name;return false;}
    }
    if (!parent.Empty() && !identity.Empty() && parent.Key() == identity.Key())
    { error = "Material inheritance cycle: " + identity.Key(); return false; }
    for(const auto& [name,sampler]:samplerOverrides)
        if(name.empty() || !DeserializeMaterialSampler(SerializeMaterialSampler(sampler)))
        {error="Invalid material sampler: "+name;return false;}
    error.clear(); return true;
}

void MaterialAsset::CopyAuthoringStateFrom(const MaterialAsset& source)
{
    if (this != &source)
        AssignMaterialState(*this, source);
}

std::optional<ResolvedMaterialAsset> MaterialAssetResolver::Resolve(const MaterialAsset& asset,
    const Provider& provider, std::string& error, const MaterialParameterSchema* schema)
{
    ResolvedMaterialAsset result;
    struct MaterialLevel
    {
        const MaterialAsset* asset;
        std::shared_ptr<const MaterialAsset> owner;
        MaterialAssetReference identity;
    };
    std::vector<MaterialLevel> chain;
    std::set<std::string> visited;
    const MaterialAsset* current = &asset;
    std::shared_ptr<const MaterialAsset> owner;
    auto identity = asset.identity;
    for (;;)
    {
        if (!current->Validate(error)) return std::nullopt;
        if (!current->parent.Empty() && !identity.Empty() && current->parent.Key() == identity.Key())
        { error = "Material inheritance cycle: " + identity.Key(); return std::nullopt; }
        const auto key = identity.Empty() ? "<working>" : identity.Key();
        if (!visited.insert(key).second || chain.size() >= 128)
        {
            error = "Material inheritance cycle or depth limit:";
            for (const auto& entry : chain) error += " " + entry.identity.Key() + " ->";
            error += " " + key;
            return std::nullopt;
        }
        chain.push_back({current, std::move(owner), identity});
        if (current->parent.Empty()) break;
        auto parent = provider ? provider(current->parent) : std::shared_ptr<const MaterialAsset>{};
        if (!parent) { error = "Missing parent material: " + current->parent.Key(); return std::nullopt; }
        identity = parent->identity.Empty() ? current->parent : parent->identity;
        current = parent.get();
        owner = std::move(parent);
    }
    result.shader = chain.back().asset->shader;
    if (schema)
        for (const auto& parameter : schema->parameters)
            if(parameter.isStatic && std::holds_alternative<bool>(parameter.defaultValue))
                result.staticParameters[parameter.name]=std::get<bool>(parameter.defaultValue);
            else if (!parameter.isStatic) result.parameters[parameter.name] =
                {parameter.id,parameter.name,parameter.type,parameter.defaultValue};
    for (auto it = chain.rbegin(); it != chain.rend(); ++it)
    {
        result.ancestry.push_back(it->identity);
        for (const auto& parameter : it->asset->parameters)
        {
            auto resolved = parameter;
            if (schema)
            {
                const auto* definition = parameter.id ? schema->Find(parameter.id) : schema->Find(parameter.name);
                if (!definition || definition->type != parameter.type)
                { result.orphanParameters.push_back(parameter); continue; }
                resolved.name = definition->name; resolved.id = definition->id;
            }
            result.parameters[resolved.name] = std::move(resolved);
        }
        for (const auto& [name,value] : it->asset->staticParameters) result.staticParameters[name] = value;
        for (const auto& [name,value] : it->asset->renderStateOverrides) result.renderStateOverrides[name] = value;
        for (const auto& [name,value] : it->asset->samplerOverrides) result.samplerOverrides[name] = value;
    }
    error.clear(); return result;
}

std::string SerializeMaterialAsset(const MaterialAsset& asset)
{
    AssemblyRender::Initialize();
    Json payload;
    Core::AssetDefinitionSerializer::SerializeValue(
        meta::Variant(asset, meta::variant_policy::NoCopy {}), payload);
    return payload.dump();
}

std::shared_ptr<MaterialAsset> DeserializeMaterialAsset(std::string_view payload, std::string& error)
{
    auto instance = std::make_shared<MaterialAsset>();
    auto& asset = *instance;
    try
    {
        if (const auto first = payload.find_first_not_of(" \t\r\n");
            first != std::string_view::npos && payload[first] == '{')
        {
            AssemblyRender::Initialize();
            const auto document = Json::parse(payload);
            meta::Variant target(asset, meta::variant_policy::NoCopy {});
            if (document.value("format", std::string{}) == "Nullus.AssetDefinition")
            {
                const auto schemaVersion = document.value("schemaVersion", 0u);
                if (schemaVersion == 0u || schemaVersion > MaterialAsset::DefinitionSchemaVersion)
                    throw std::invalid_argument("Unsupported material definition schema version");
                const auto expectedTypeId = Core::MakeAssetTypeId("material");
                if (!document.contains("assetTypeId") ||
                    document.at("assetTypeId").get<std::string>() != expectedTypeId.value)
                    throw std::invalid_argument("AssetTypeId does not match material definition");
                const auto& value = document.at("value");
                if (value.is_object() && value.contains("serializedPayload"))
                {
                    if (!value.at("serializedPayload").is_string())
                        throw std::invalid_argument("Legacy material payload must be text.");
                    auto legacy = DeserializeMaterialAsset(value.at("serializedPayload").get<std::string>(), error);
                    if (!legacy)
                        throw std::invalid_argument(error);
                    AssignMaterialState(asset, std::move(*legacy));
                }
                else
                {
                    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
                    const Core::AssetDefinitionReadOptions options {
                        Core::MakeAssetTypeId("material"), {}, "material", schemaVersion};
                    if (!Core::AssetDefinitionSerializer::Deserialize(target, payload, options, diagnostics))
                        throw std::invalid_argument(diagnostics.empty() ? "Invalid material definition" : diagnostics.front().message);
                }
                const auto envelopeId = Guid::TryParse(document.at("assetId").get<std::string>());
                const auto embeddedId = Guid::TryParse(asset.identity.guid);
                if (embeddedId && envelopeId && *embeddedId != *envelopeId)
                    throw std::invalid_argument("Material definition identity does not match its envelope");
                asset.identity.guid = document.at("assetId").get<std::string>();
            }
            else
            {
                Core::AssetDefinitionSerializer::DeserializeValue(target, document);
            }
            error.clear();
            return instance;
        }
        std::istringstream stream{std::string(payload)};
        std::string line;
        while (std::getline(stream,line))
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.starts_with("shader=")) asset.shader.path = UnescapeMaterialField(line.substr(7));
            else if (line.starts_with("keyword ")) asset.staticParameters[line.substr(8)] = true;
            else if (line.starts_with("keywordOff ")) asset.staticParameters[line.substr(11)] = false;
            else if (line.starts_with("textureSlot ") || line.starts_with("samplerOverride "))
            {
                const bool textureSlot = line.starts_with("textureSlot ");
                std::istringstream stream(line);
                std::string marker, name, tail;
                stream >> marker >> name;
                std::getline(stream, tail);
                const auto fields = ParseMaterialKeyValueTail(tail);
                SamplerDesc sampler;
                if (const auto native = fields.find("native"); native != fields.end())
                {
                    const auto decoded = DeserializeMaterialSampler(native->second);
                    if (!decoded)
                        throw std::invalid_argument("Invalid material sampler: " + name);
                    sampler = *decoded;
                }
                else
                {
                    const auto wrap = [&](const char* key)
                    {
                        const auto field = fields.find(key);
                        if (field == fields.end()) return TextureWrap::Repeat;
                        if (field->second == "ClampToEdge" || field->second == "Clamp") return TextureWrap::ClampToEdge;
                        if (field->second == "MirrorRepeat" || field->second == "MirroredRepeat") return TextureWrap::MirrorRepeat;
                        if (field->second == "ClampToBorder") return TextureWrap::ClampToBorder;
                        return TextureWrap::Repeat;
                    };
                    const auto filter = [&](const char* key)
                    {
                        const auto field = fields.find(key);
                        return field != fields.end() && (field->second == "Nearest" || field->second == "Point")
                            ? TextureFilter::Nearest : TextureFilter::Linear;
                    };
                    sampler.wrapU = wrap("wrapS");
                    sampler.wrapV = sampler.wrapW = wrap("wrapT");
                    sampler.minFilter = filter("minFilter");
                    sampler.magFilter = filter("magFilter");
                }
                if (textureSlot)
                    name = name.starts_with('_') ? "sampler" + name : "sampler_" + name;
                if (!name.empty())
                    asset.samplerOverrides[name] = sampler;
            }
            else if (line.starts_with("property "))
            {
                std::istringstream property(line); std::string marker,type,value;
                MaterialParameterOverride parameter;
                property >> marker >> parameter.name >> type; std::getline(property >> std::ws,value);
                std::string_view numericValue(value);
                while (!numericValue.empty() && std::isspace(static_cast<unsigned char>(numericValue.back())))
                    numericValue.remove_suffix(1);
                if (numericValue.starts_with('+'))
                {
                    numericValue.remove_prefix(1);
                    if (numericValue.starts_with('+') || numericValue.starts_with('-'))
                        numericValue.remove_prefix(numericValue.size());
                }
                if (type == "Texture2D" || type == "TextureCube")
                { parameter.type = type == "TextureCube" ? Type::UNIFORM_SAMPLER_CUBE : Type::UNIFORM_SAMPLER_2D;
                    parameter.SetValue(UnescapeMaterialField(value)); }
                else if (type == "Vector" || type == "Color")
                {
                    for (auto& c : value) if (c == ',' || c == '(' || c == ')') c = ' ';
                    std::istringstream numbers(value); std::array<float,4> vector{};
                    if (!(numbers >> vector[0] >> vector[1] >> vector[2] >> vector[3]))
                    { error = "Invalid material vector"; return {}; }
                    parameter.type = Type::UNIFORM_FLOAT_VEC4; parameter.SetValue(vector);
                }
                else if (type == "Matrix")
                {
                    std::array<float,16> matrix{};std::istringstream numbers(value);
                    for (auto& component : matrix) if (!(numbers>>component)) {error="Invalid material matrix";return {};}
                    parameter.type=Type::UNIFORM_FLOAT_MAT4;parameter.SetValue(matrix);
                }
                else if (type == "Int")
                {
                    int32_t parsed = 0;
                    const auto [end, result] = std::from_chars(numericValue.data(), numericValue.data() + numericValue.size(), parsed);
                    if (result != std::errc{} || end != numericValue.data() + numericValue.size()) continue;
                    parameter.type = Type::UNIFORM_INT; parameter.SetValue(parsed);
                }
                else if (type == "Float" || type == "Range")
                {
                    float parsed = 0;
                    const auto [end, result] = std::from_chars(numericValue.data(), numericValue.data() + numericValue.size(), parsed);
                    if (result != std::errc{} || end != numericValue.data() + numericValue.size() || !std::isfinite(parsed)) continue;
                    parameter.type = Type::UNIFORM_FLOAT; parameter.SetValue(parsed);
                }
                else continue;
                asset.parameters.push_back(std::move(parameter));
            }
            else
            {
                const auto equals = line.find('=');
                if (equals != std::string::npos)
                {
                    const auto key = line.substr(0,equals);
                    if (key == "surfaceMode" || key == "alphaMode" || key == "doubleSided" || key == "depthWrite")
                        asset.renderStateOverrides[key] = line.substr(equals+1);
                }
            }
        }
        return asset.Validate(error) ? instance : nullptr;
    }
    catch (const std::exception& exception) { error = exception.what(); return {}; }
}

std::shared_ptr<MaterialAsset> LoadMaterialAsset(const std::filesystem::path& path, std::string& error)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        error = "Cannot read material: " + path.generic_string();
        return {};
    }
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input), {}};
    const auto container = Core::ReadSerializedFile(bytes, Core::ArtifactType::Material, 1u);
    const auto& source = container ? container->payload : bytes;
    auto material = DeserializeMaterialAsset(
        std::string_view(reinterpret_cast<const char*>(source.data()), source.size()), error);
    if (!material)
        return {};
    const auto meta = Core::AssetMeta::Load(Core::GetAssetMetaPath(path));
    if (meta && meta->id.IsValid())
    {
        const auto embedded = Guid::TryParse(material->identity.guid);
        if (!container && embedded && *embedded != meta->id.GetGuid())
        {
            error = "Material definition identity does not match its metadata: " + path.generic_string();
            return {};
        }
        material->identity.guid = meta->id.ToString();
    }
    return material;
}

bool SaveMaterialAsset(const MaterialAsset& asset, const std::filesystem::path& path, std::string& error)
{
    if (!asset.Validate(error))
        return false;
    AssemblyRender::Initialize();

    const auto metaPath = Core::GetAssetMetaPath(path);
    auto metadata = Core::AssetMeta::Load(metaPath);
    const bool createMeta = !metadata.has_value();
    if (createMeta && NLS::Core::FilesystemQuery::Exists(metaPath).value)
    {
        error = "Material metadata is invalid: " + metaPath.generic_string();
        return false;
    }
    if (!metadata)
    {
        metadata = Core::AssetMeta::CreateForAsset(path);
        if (const auto identity = Guid::TryParse(asset.identity.guid); identity && identity->IsValid())
            metadata->id = Core::AssetId(*identity);
    }
    if (!metadata->id.IsValid())
    {
        error = "Material metadata has no valid asset identity";
        return false;
    }
    if (!createMeta)
    {
        const auto identity = Guid::TryParse(asset.identity.guid);
        if (identity && identity->IsValid() && *identity != metadata->id.GetGuid())
        {
            error = "Material definition identity does not match its metadata: " + path.generic_string();
            return false;
        }
    }

    MaterialAsset definition;
    AssignMaterialState(definition, asset);
    definition.identity.guid = metadata->id.ToString();
    const Core::AssetDefinitionWriteOptions options {
        Core::MakeAssetTypeId("material"), metadata->id, "material", MaterialAsset::DefinitionSchemaVersion};
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    if (createMeta && !metadata->Save(metaPath))
    {
        error = "Cannot write material metadata: " + metaPath.generic_string();
        return false;
    }
    if (!Core::AssetDefinitionSerializer::WriteFile(
            meta::Variant(definition, meta::variant_policy::NoCopy {}), path, options, diagnostics))
    {
        if (createMeta && Core::AssetMeta::Load(metaPath) == metadata)
        {
            std::error_code ignored;
            (void)NLS::Core::GetFileSystem().Delete(metaPath.string(), /*recurse=*/false);;
        }
        error = diagnostics.empty() ? "Cannot save material definition" : diagnostics.front().message;
        return false;
    }
    error.clear();
    return true;
}

void MaterialAsset::Transfer(Core::ObjectArchive& archive)
{
    AssemblyRender::Initialize();
    if (archive.IsWriting())
    {
        TransferMaterialFields(archive, *this);
        return;
    }

    MaterialAsset candidate;
    TransferMaterialFields(archive, candidate);
    if (candidate.version == 2u)
        candidate.version = DefinitionSchemaVersion;
    std::string error;
    if (!candidate.Validate(error))
        throw std::invalid_argument(error);
    AssignMaterialState(*this, std::move(candidate));
}

bool EncodeMaterialDefinitionArtifact(
    const MaterialAsset& asset,
    const Core::AssetId& assetId,
    const Core::AssetTypeId& assetTypeId,
    const std::string_view schemaId,
    const uint32_t schemaVersion,
    Core::ArtifactPayload& artifact,
    std::string& error)
{
    if (!asset.Validate(error))
        return false;

    MaterialAsset definition;
    AssignMaterialState(definition, asset);
    if (assetId.IsValid())
    {
        const auto embeddedId = Guid::TryParse(definition.identity.guid);
        if (embeddedId && embeddedId->IsValid() && *embeddedId != assetId.GetGuid())
        {
            error = "Material definition identity does not match its artifact";
            return false;
        }
        definition.identity.guid = assetId.ToString();
    }
    Core::StructuredArtifactCodecOptions codecOptions;
    codecOptions.assetTypeId = assetTypeId;
    codecOptions.assetId = assetId;
    codecOptions.schemaId = std::string(schemaId);
    codecOptions.schemaVersion = schemaVersion;
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    try
    {
        if (!Core::GenericStructuredArtifactCodec::Encode(
                meta::Variant(definition, meta::variant_policy::NoCopy {}), codecOptions, artifact.payload, diagnostics))
        {
            error = diagnostics.empty()
                ? "Material definition encoding failed."
                : diagnostics.front().message;
            return false;
        }
    }
    catch (const std::exception& exception)
    {
        error = std::string("Material definition cannot be encoded: ") + exception.what();
        return false;
    }

    artifact.artifactType = Core::ArtifactType::Material;
    artifact.codecId = "material";
    artifact.loaderId = "material";
    artifact.subAssetKey = "material:main";
    error.clear();
    return true;
}

bool DecodeMaterialArtifact(
    const std::span<const uint8_t> payload,
    const Core::AssetId& assetId,
    MaterialAsset& asset,
    std::string& error)
{
    const std::string_view text(reinterpret_cast<const char*>(payload.data()), payload.size());
    if (text.starts_with("shaderLabMaterialVersion=1"))
    {
        auto legacy = DeserializeMaterialAsset(text, error);
        if (!legacy)
            return false;
        AssignMaterialState(asset, std::move(*legacy));
        return true;
    }
    MaterialAsset definition;
    meta::Variant target(definition, meta::variant_policy::NoCopy {});
    Core::StructuredArtifactCodecOptions codecOptions;
    codecOptions.assetTypeId = Core::MakeAssetTypeId("material");
    codecOptions.assetId = assetId;
    codecOptions.schemaId = "material";
    codecOptions.schemaVersion = MaterialAsset::DefinitionSchemaVersion;
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    try
    {
        bool decoded = false;
        for (const auto version : {MaterialAsset::DefinitionSchemaVersion, 2u})
        {
            diagnostics.clear();
            codecOptions.schemaVersion = version;
            if (Core::GenericStructuredArtifactCodec::Decode(target, payload, codecOptions, diagnostics))
            {
                decoded = true;
                break;
            }
            if (diagnostics.empty() || diagnostics.front().code != "definition-schema-version-mismatch")
            {
                error = diagnostics.empty() ? "Material definition artifact decoding failed." : diagnostics.front().message;
                return false;
            }
        }
        if (!decoded)
        {
            error = diagnostics.empty() ? "Material definition artifact decoding failed." : diagnostics.front().message;
            return false;
        }
    }
    catch (const std::exception& exception)
    {
        error = std::string("Material definition cannot be decoded: ") + exception.what();
        return false;
    }

    if (assetId.IsValid() && !definition.identity.guid.empty())
    {
        const auto embeddedId = Guid::TryParse(definition.identity.guid);
        if (!embeddedId || !embeddedId->IsValid() || *embeddedId != assetId.GetGuid())
        {
            error = "Material definition identity does not match its artifact";
            return false;
        }
    }
    AssignMaterialState(asset, std::move(definition));
    if (asset.identity.guid.empty() && assetId.IsValid())
        asset.identity.guid = assetId.ToString();
    error.clear();
    return true;
}
}
