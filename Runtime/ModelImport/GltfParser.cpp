#include "GltfParser.h"
#include <AnimationCompiler/SkeletonBinding.h>
#include <Assets/ArtifactManifest.h>
#include <Json/json.hpp>
#include <Math/Vector4.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <unordered_set>
#include <limits>

namespace
{
using ImportedSceneJson = nlohmann::json;

constexpr uint32_t kGlbMagic = 0x46546C67u;
constexpr uint32_t kGlbVersion = 2u;
constexpr uint32_t kGlbJsonChunkType = 0x4E4F534Au;
constexpr uint32_t kGlbBinChunkType = 0x004E4942u;

bool IsEmbeddedUri(const std::string& uri)
{
    return uri.rfind("data:", 0u) == 0u;
}

std::string IndexedKey(const char* prefix, const size_t index)
{
    return std::string(prefix) + "/" + std::to_string(index);
}

template<typename Record>
void ReadGltfIdentity(const ImportedSceneJson& source, Record& record)
{
    if (const auto extras = source.find("extras"); extras != source.end() && extras->is_object())
    {
        const auto id = extras->find("nullusId");
        if (id != extras->end() && id->is_string())
            record.sourceIdentity = id->template get<std::string>();
    }
    auto semantic = source;
    semantic.erase("name");
    semantic.erase("extras");
    // A child's position in the file is not part of its parent's identity.
    semantic.erase("children");
    const auto canonical = semantic.dump();
    record.fingerprint = NLS::Core::BuildArtifactStorageFileName(
        reinterpret_cast<const uint8_t*>(canonical.data()), canonical.size());
}

const ImportedSceneJson* FindArray(const ImportedSceneJson& object, const char* key)
{
    const auto found = object.find(key);
    if (found == object.end() || !found->is_array())
        return nullptr;
    return &*found;
}

const ImportedSceneJson* FindObject(const ImportedSceneJson& object, const char* key)
{
    const auto found = object.find(key);
    if (found == object.end() || !found->is_object())
        return nullptr;
    return &*found;
}

uint32_t ToUint(const size_t value)
{
    return static_cast<uint32_t>(value);
}

std::string ImageKeyFromTextureIndex(const ImportedSceneJson& root, const int textureIndex)
{
    if (textureIndex < 0)
        return {};

    const auto* textures = FindArray(root, "textures");
    if (!textures || static_cast<size_t>(textureIndex) >= textures->size())
        return {};

    const auto& texture = (*textures)[textureIndex];
    if (!texture.is_object())
        return {};

    const auto imageIndex = texture.value("source", -1);
    if (imageIndex < 0)
        return {};

    return IndexedKey("image", static_cast<size_t>(imageIndex));
}

std::string MaterialTextureKey(
    const ImportedSceneJson& root,
    const ImportedSceneJson& material,
    const char* propertyName)
{
    const auto* textureInfo = FindObject(material, propertyName);
    if (!textureInfo)
        return {};
    return ImageKeyFromTextureIndex(root, textureInfo->value("index", -1));
}

std::vector<double> ReadNumberArray(
    const ImportedSceneJson& object,
    const char* key,
    std::vector<double> fallback)
{
    const auto found = object.find(key);
    if (found == object.end() || !found->is_array())
        return fallback;

    std::vector<double> values;
    values.reserve(found->size());
    for (const auto& value : *found)
    {
        if (value.is_number())
            values.push_back(value.get<double>());
    }
    return values.empty() ? std::move(fallback) : values;
}

NLS::Render::ImportedSceneTextureSampler ReadTextureSampler(
    const ImportedSceneJson& root,
    const ImportedSceneJson& material,
    const char* propertyName)
{
    NLS::Render::ImportedSceneTextureSampler sampler;
    const auto* textureInfo = FindObject(material, propertyName);
    if (!textureInfo)
        return sampler;

    const auto textureIndex = textureInfo->value("index", -1);
    if (textureIndex < 0)
        return sampler;

    const auto* textures = FindArray(root, "textures");
    if (!textures || static_cast<size_t>(textureIndex) >= textures->size())
        return sampler;

    const auto& texture = (*textures)[textureIndex];
    if (!texture.is_object())
        return sampler;

    const auto samplerIndex = texture.value("sampler", -1);
    if (samplerIndex < 0)
        return sampler;

    const auto* samplers = FindArray(root, "samplers");
    if (!samplers || static_cast<size_t>(samplerIndex) >= samplers->size())
        return sampler;

    const auto& source = (*samplers)[samplerIndex];
    if (!source.is_object())
        return sampler;

    sampler.wrapS = source.value("wrapS", sampler.wrapS);
    sampler.wrapT = source.value("wrapT", sampler.wrapT);
    sampler.minFilter = source.value("minFilter", sampler.minFilter);
    sampler.magFilter = source.value("magFilter", sampler.magFilter);
    return sampler;
}

double ReadTextureInfoScalar(
    const ImportedSceneJson& material,
    const char* propertyName,
    const char* scalarName,
    const double fallback)
{
    const auto* textureInfo = FindObject(material, propertyName);
    if (!textureInfo)
        return fallback;
    return textureInfo->value(scalarName, fallback);
}

void ImportGltfBufferViews(const ImportedSceneJson& root, NLS::Render::ImportedScene& scene)
{
    const auto* bufferViews = FindArray(root, "bufferViews");
    if (!bufferViews)
        return;

    for (size_t index = 0u; index < bufferViews->size(); ++index)
    {
        const auto& bufferView = (*bufferViews)[index];
        if (!bufferView.is_object())
            continue;

        NLS::Render::ImportedSceneBufferView record;
        record.sourceKey = IndexedKey("bufferView", index);
        record.bufferKey = IndexedKey("buffer", static_cast<size_t>(bufferView.value("buffer", 0)));
        record.byteOffset = bufferView.value("byteOffset", 0u);
        record.byteLength = bufferView.value("byteLength", 0u);
        record.byteStride = bufferView.value("byteStride", 0u);
        record.target = bufferView.value("target", 0u);
        scene.bufferViews.push_back(std::move(record));
    }
}

void ImportGltfAccessors(const ImportedSceneJson& root, NLS::Render::ImportedScene& scene)
{
    const auto* accessors = FindArray(root, "accessors");
    if (!accessors)
        return;

    for (size_t index = 0u; index < accessors->size(); ++index)
    {
        const auto& accessor = (*accessors)[index];
        if (!accessor.is_object())
            continue;

        NLS::Render::ImportedSceneAccessor record;
        record.sourceKey = IndexedKey("accessor", index);
        const auto bufferViewIndex = accessor.value("bufferView", -1);
        if (bufferViewIndex >= 0)
            record.bufferViewKey = IndexedKey("bufferView", static_cast<size_t>(bufferViewIndex));
        record.byteOffset = accessor.value("byteOffset", 0u);
        record.componentType = accessor.value("componentType", 0u);
        record.count = accessor.value("count", 0u);
        record.type = accessor.value("type", std::string{});
        scene.accessors.push_back(std::move(record));
    }
}

void PopulateGltfSceneFromJson(
    const ImportedSceneJson& root,
    NLS::Render::ImportedScene& scene,
    const uint64_t embeddedBufferLength)
{
    if (const auto* buffers = FindArray(root, "buffers"))
    {
        for (size_t index = 0u; index < buffers->size(); ++index)
        {
            const auto& buffer = (*buffers)[index];
            if (!buffer.is_object())
                continue;

            NLS::Render::ImportedSceneBuffer record;
            record.sourceKey = IndexedKey("buffer", index);
            record.uri = buffer.value("uri", std::string{});
            record.byteLength = buffer.value("byteLength", 0u);
            record.embedded = IsEmbeddedUri(record.uri) || (index == 0u && embeddedBufferLength > 0u);
            record.embeddedByteLength = record.embedded && index == 0u ? embeddedBufferLength : 0u;
            scene.buffers.push_back(std::move(record));
        }
    }

    ImportGltfBufferViews(root, scene);
    ImportGltfAccessors(root, scene);

    if (const auto* images = FindArray(root, "images"))
    {
        for (size_t index = 0u; index < images->size(); ++index)
        {
            const auto& image = (*images)[index];
            if (!image.is_object())
                continue;

            NLS::Render::ImportedSceneNamedRecord record;
            record.sourceKey = IndexedKey("image", index);
            ReadGltfIdentity(image, record);
            record.name = image.value("name", record.sourceKey);
            record.uri = image.value("uri", std::string{});
            record.mimeType = image.value("mimeType", std::string{});
            const auto bufferViewIndex = image.value("bufferView", -1);
            if (bufferViewIndex >= 0)
                record.bufferViewKey = IndexedKey("bufferView", static_cast<size_t>(bufferViewIndex));
            record.embedded = bufferViewIndex >= 0 || IsEmbeddedUri(record.uri);
            scene.textures.push_back(std::move(record));
        }
    }

    if (const auto* materials = FindArray(root, "materials"))
    {
        for (size_t index = 0u; index < materials->size(); ++index)
        {
            const auto& material = (*materials)[index];
            if (!material.is_object())
                continue;

            NLS::Render::ImportedSceneNamedRecord record;
            record.sourceKey = IndexedKey("material", index);
            ReadGltfIdentity(material, record);
            record.name = material.value("name", record.sourceKey);
            record.doubleSided = material.value("doubleSided", false);
            record.alphaMode = material.value("alphaMode", std::string("OPAQUE"));
            record.alphaCutoff = material.value("alphaCutoff", 0.5);
            record.emissiveFactor = ReadNumberArray(material, "emissiveFactor", {0.0, 0.0, 0.0});
            record.occlusionTextureKey = MaterialTextureKey(root, material, "occlusionTexture");
            record.emissiveTextureKey = MaterialTextureKey(root, material, "emissiveTexture");
            record.normalScale = ReadTextureInfoScalar(material, "normalTexture", "scale", 1.0);
            record.occlusionStrength = ReadTextureInfoScalar(material, "occlusionTexture", "strength", 1.0);
            record.sampler = ReadTextureSampler(root, material, "normalTexture");

            if (const auto* pbr = FindObject(material, "pbrMetallicRoughness"))
            {
                record.pbrWorkflow = "metallic-roughness";
                record.baseColorTextureKey = MaterialTextureKey(root, *pbr, "baseColorTexture");
                record.metallicRoughnessTextureKey = MaterialTextureKey(root, *pbr, "metallicRoughnessTexture");
                record.baseColorFactor = ReadNumberArray(*pbr, "baseColorFactor", {1.0, 1.0, 1.0, 1.0});
                record.metallicFactor = pbr->value("metallicFactor", 1.0);
                record.roughnessFactor = pbr->value("roughnessFactor", 1.0);
                record.sampler = ReadTextureSampler(root, *pbr, "baseColorTexture");
            }
            record.normalTextureKey = MaterialTextureKey(root, material, "normalTexture");
            scene.materials.push_back(std::move(record));
        }
    }

    if (const auto* meshes = FindArray(root, "meshes"))
    {
        for (size_t index = 0u; index < meshes->size(); ++index)
        {
            const auto& mesh = (*meshes)[index];
            if (!mesh.is_object())
                continue;

            NLS::Render::ImportedSceneNamedRecord record;
            record.sourceKey = IndexedKey("mesh", index);
            ReadGltfIdentity(mesh, record);
            record.name = mesh.value("name", record.sourceKey);
            if (const auto* primitives = FindArray(mesh, "primitives"))
            {
                record.primitiveCount = ToUint(primitives->size());
                for (const auto& primitive : *primitives)
                {
                    if (!primitive.is_object())
                        continue;

                    NLS::Render::ImportedScenePrimitive primitiveRecord;
                    const auto indexAccessor = primitive.value("indices", -1);
                    if (indexAccessor >= 0)
                        primitiveRecord.indexAccessorKey = IndexedKey("accessor", static_cast<size_t>(indexAccessor));
                    const auto materialIndex = primitive.value("material", -1);
                    if (materialIndex >= 0)
                        primitiveRecord.materialKey = IndexedKey("material", static_cast<size_t>(materialIndex));

                    if (const auto* attributes = FindObject(primitive, "attributes"))
                    {
                        for (const auto& attribute : attributes->items())
                        {
                            record.attributes.push_back(attribute.key());
                            if (attribute.value().is_number_integer())
                            {
                                primitiveRecord.vertexStreams.push_back({attribute.key(),
                                                                         IndexedKey("accessor", attribute.value().get<size_t>())});
                            }
                        }
                    }

                    if (const auto* targets = FindArray(primitive, "targets"))
                        record.morphTargetCount += ToUint(targets->size());

                    record.primitives.push_back(std::move(primitiveRecord));
                }
            }
            scene.meshes.push_back(std::move(record));
        }
    }

    if (const auto* nodes = FindArray(root, "nodes"))
    {
        for (size_t index = 0u; index < nodes->size(); ++index)
        {
            const auto& node = (*nodes)[index];
            if (!node.is_object())
                continue;

            NLS::Render::ImportedSceneNode record;
            record.sourceKey = IndexedKey("node", index);
            ReadGltfIdentity(node, record);
            record.name = node.value("name", record.sourceKey);
            const auto meshIndex = node.value("mesh", -1);
            if (meshIndex >= 0)
                record.meshKey = IndexedKey("mesh", static_cast<size_t>(meshIndex));
            const auto skinIndex = node.value("skin", -1);
            if (skinIndex >= 0)
                record.skinKey = IndexedKey("skin", static_cast<size_t>(skinIndex));
            record.translation = ReadNumberArray(node, "translation", {});
            record.rotation = ReadNumberArray(node, "rotation", {});
            record.scale = ReadNumberArray(node, "scale", {});
            if (const auto* values = FindArray(node, "matrix"); values && values->size() == 16)
            {
                NLS::Maths::Matrix4 matrix;
                for (size_t row = 0; row < 4; ++row)
                    for (size_t column = 0; column < 4; ++column)
                        matrix.data[row * 4 + column] = (*values)[column * 4 + row].get<float>();
                NLS::Animation::Transform transform;
                std::string error;
                if (NLS::Animation::Decompose(matrix, transform, error))
                {
                    record.translation = {transform.translation.x, transform.translation.y, transform.translation.z};
                    record.rotation = {transform.rotation.x, transform.rotation.y, transform.rotation.z, transform.rotation.w};
                    record.scale = {transform.scale.x, transform.scale.y, transform.scale.z};
                }
                else
                    scene.diagnostics.push_back({"gltf-node-transform-unsupported", error});
            }
            scene.nodes.push_back(std::move(record));
        }

        for (size_t parentIndex = 0u; parentIndex < nodes->size(); ++parentIndex)
        {
            const auto& node = (*nodes)[parentIndex];
            if (!node.is_object())
                continue;

            const auto* children = FindArray(node, "children");
            if (!children)
                continue;

            for (const auto& child : *children)
            {
                if (!child.is_number_integer())
                    continue;

                const auto childIndex = child.get<size_t>();
                if (childIndex >= scene.nodes.size())
                    continue;

                scene.nodes[childIndex].parentKey = IndexedKey("node", parentIndex);
            }
        }
    }

    if (const auto* skins = FindArray(root, "skins"))
    {
        for (size_t index = 0u; index < skins->size(); ++index)
        {
            const auto& skin = (*skins)[index];
            if (!skin.is_object())
                continue;

            NLS::Render::ImportedSceneNamedRecord record;
            record.sourceKey = IndexedKey("skin", index);
            ReadGltfIdentity(skin, record);
            record.name = skin.value("name", record.sourceKey);
            const auto skeleton = skin.value("skeleton", -1);
            if (skeleton >= 0)
                record.skeletonKey = IndexedKey("node", static_cast<size_t>(skeleton));
            if (const auto* joints = FindArray(skin, "joints"))
            {
                for (const auto& joint : *joints)
                {
                    if (joint.is_number_integer())
                        record.joints.push_back(IndexedKey("node", joint.get<size_t>()));
                }
            }
            scene.skeletons.push_back({record.skeletonKey.empty() ? record.sourceKey : record.skeletonKey, record.name});
            scene.skins.push_back(std::move(record));
        }
    }

    if (const auto* animations = FindArray(root, "animations"))
    {
        for (size_t index = 0u; index < animations->size(); ++index)
        {
            const auto& animation = (*animations)[index];
            if (!animation.is_object())
                continue;

            NLS::Render::ImportedSceneNamedRecord record;
            record.sourceKey = IndexedKey("animation", index);
            ReadGltfIdentity(animation, record);
            record.name = animation.value("name", record.sourceKey);
            if (const auto* channels = FindArray(animation, "channels"))
            {
                for (const auto& channel : *channels)
                {
                    if (!channel.is_object())
                        continue;
                    const auto* target = FindObject(channel, "target");
                    if (!target)
                        continue;
                    const auto nodeIndex = target->value("node", -1);
                    const auto path = target->value("path", std::string{});
                    if (nodeIndex >= 0 && !path.empty())
                        record.targets.push_back(IndexedKey("node", static_cast<size_t>(nodeIndex)) + ":" + path);
                }
            }
            scene.animations.push_back(std::move(record));
        }
    }

    for (const auto& mesh : scene.meshes)
    {
        for (uint32_t index = 0u; index < mesh.morphTargetCount; ++index)
        {
            scene.morphTargets.push_back({mesh.sourceKey + "/morph/" + std::to_string(index),
                                          mesh.name + " Morph " + std::to_string(index),
                                          {},
                                          {},
                                          mesh.sourceKey});
        }
    }
}

void ReportUnsupportedGltfOptions(
    const ImportedSceneJson& root,
    NLS::Render::ImportedScene& scene)
{
    const auto& settings = scene.importSettings;
    if (settings.importCameras && FindArray(root, "cameras"))
    {
        scene.diagnostics.push_back({"model-import-cameras-unsupported",
                                     "Model importer requested cameras, but Nullus has no model camera conversion path yet."});
    }

    if (settings.importLights && FindArray(root, "lights"))
    {
        scene.diagnostics.push_back({"model-import-lights-unsupported",
                                     "Model importer requested lights, but Nullus has no model light conversion path yet."});
    }
}

} // namespace

namespace NLS::Render
{
namespace
{
using namespace NLS::Animation;
using AnimationCompiler::BindAnimationSkeleton;
using Json = nlohmann::json;
std::vector<uint8_t> ReadFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream)
        throw std::runtime_error("Cannot open glTF buffer: " + path.string());
    const auto size = stream.tellg();
    if (size < 0 || uint64_t(size) > uint64_t(2) * 1024 * 1024 * 1024)
        throw std::runtime_error("glTF buffer is too large");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    stream.seekg(0);
    if (!bytes.empty() && !stream.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size())))
        throw std::runtime_error("Cannot read glTF buffer");
    return bytes;
}
uint32_t U32(std::span<const uint8_t> bytes, size_t offset)
{
    if (offset > bytes.size() || bytes.size() - offset < 4)
        throw std::runtime_error("Truncated GLB");
    return uint32_t(bytes[offset]) | (uint32_t(bytes[offset + 1]) << 8) | (uint32_t(bytes[offset + 2]) << 16) | (uint32_t(bytes[offset + 3]) << 24);
}
std::vector<uint8_t> Base64(std::string_view input)
{
    std::vector<uint8_t> output;
    uint32_t accumulator = 0;
    int bits = 0;
    for (char c : input)
    {
        if (c == '=')
            break;
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t')
            continue;
        const auto p = std::string_view("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/").find(c);
        if (p == std::string_view::npos)
            throw std::runtime_error("Invalid base64 buffer URI");
        accumulator = (accumulator << 6) | uint32_t(p);
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            output.push_back(uint8_t(accumulator >> bits));
        }
    }
    return output;
}
std::string DecodeUri(std::string_view value)
{
    std::string result;
    for (size_t i = 0; i < value.size(); ++i)
    {
        if (value[i] == '%' && i + 2 < value.size())
        {
            auto digit = [](char c) -> int
            {if(c>='0'&&c<='9')return c-'0';if(c>='A'&&c<='F')return c-'A'+10;if(c>='a'&&c<='f')return c-'a'+10;return -1; };
            const int a = digit(value[i + 1]), b = digit(value[i + 2]);
            if (a < 0 || b < 0)
                throw std::runtime_error("Invalid escaped buffer URI");
            result += char(a * 16 + b);
            i += 2;
        }
        else
            result += value[i];
    }
    return result;
}
size_t Components(std::string_view type)
{
    if (type == "SCALAR")
        return 1;
    if (type == "VEC2")
        return 2;
    if (type == "VEC3")
        return 3;
    if (type == "VEC4")
        return 4;
    if (type == "MAT4")
        return 16;
    throw std::runtime_error("Unsupported glTF accessor shape");
}
size_t ComponentBytes(uint32_t type)
{
    switch (type)
    {
        case 5120:
        case 5121:
            return 1;
        case 5122:
        case 5123:
            return 2;
        case 5125:
        case 5126:
            return 4;
        default:
            throw std::runtime_error("Unsupported glTF component type");
    }
}
double ReadComponent(const uint8_t* p, uint32_t type, bool normalized)
{
    switch (type)
    {
        case 5120:
        {
            int8_t v;
            std::memcpy(&v, p, 1);
            return normalized ? std::max(-1., v / 127.) : double(v);
        }
        case 5121:
        {
            uint8_t v = *p;
            return normalized ? v / 255. : double(v);
        }
        case 5122:
        {
            int16_t v;
            std::memcpy(&v, p, 2);
            return normalized ? std::max(-1., v / 32767.) : double(v);
        }
        case 5123:
        {
            uint16_t v;
            std::memcpy(&v, p, 2);
            return normalized ? v / 65535. : double(v);
        }
        case 5125:
        {
            uint32_t v;
            std::memcpy(&v, p, 4);
            return double(v);
        }
        case 5126:
        {
            float v;
            std::memcpy(&v, p, 4);
            if (!std::isfinite(v))
                throw std::runtime_error("Non-finite glTF accessor");
            return v;
        }
        default:
            throw std::runtime_error("Unsupported glTF component type");
    }
}
struct Document
{
    Json root;
    std::vector<std::span<const uint8_t>> buffers;
    std::map<std::string, std::vector<uint8_t>> storage;
    std::vector<size_t> meshOffsets;
    std::vector<int32_t> parents;
    std::vector<Transform> local;
    std::vector<Maths::Matrix4> global;
    std::vector<std::string> paths;
    std::map<size_t, std::vector<double>> decoded;
    const uint8_t* View(size_t index, size_t offset, size_t length) const
    {
        const auto& view = root.at("bufferViews").at(index);
        const size_t buffer = view.at("buffer").get<size_t>();
        const size_t base = view.value("byteOffset", size_t(0)), count = view.at("byteLength").get<size_t>();
        if (buffer >= buffers.size() || offset > count || length > count - offset || base > buffers[buffer].size() || count > buffers[buffer].size() - base)
            throw std::runtime_error("glTF bufferView is out of range");
        return buffers[buffer].data() + base + offset;
    }
    const std::vector<double>& Accessor(size_t index)
    {
        if (auto found = decoded.find(index); found != decoded.end())
            return found->second;
        const auto& a = root.at("accessors").at(index);
        const size_t count = a.at("count").get<size_t>(), components = Components(a.at("type").get<std::string>());
        const auto component = a.at("componentType").get<uint32_t>();
        const size_t width = ComponentBytes(component), element = width * components;
        if (count > 64000000 / components)
            throw std::runtime_error("glTF accessor exceeds import limits");
        std::vector<double> output(count * components, 0);
        const bool normalized = a.value("normalized", false);
        if (a.contains("bufferView") && count)
        {
            const size_t view = a.at("bufferView").get<size_t>();
            const auto& v = root.at("bufferViews").at(view);
            const size_t stride = v.value("byteStride", element);
            if (stride < element || stride > 252 || stride % width)
                throw std::runtime_error("Invalid glTF accessor stride");
            if (count - 1 > (SIZE_MAX - element) / stride)
                throw std::runtime_error("glTF accessor length overflow");
            const auto* bytes = View(view, a.value("byteOffset", size_t(0)), (count - 1) * stride + element);
            for (size_t i = 0; i < count; ++i)
                for (size_t k = 0; k < components; ++k)
                    output[i * components + k] = ReadComponent(bytes + i * stride + k * width, component, normalized);
        }
        if (a.contains("sparse"))
        {
            const auto& s = a.at("sparse");
            const size_t n = s.at("count").get<size_t>();
            if (n > count)
                throw std::runtime_error("Sparse accessor exceeds base accessor");
            const auto& indices = s.at("indices");
            const uint32_t indexType = indices.at("componentType").get<uint32_t>();
            if (indexType != 5121 && indexType != 5123 && indexType != 5125)
                throw std::runtime_error("Invalid sparse accessor index type");
            const size_t indexBytes = ComponentBytes(indexType);
            const auto* ib = View(indices.at("bufferView").get<size_t>(), indices.value("byteOffset", size_t(0)), n * indexBytes);
            const auto& values = s.at("values");
            const auto* vb = View(values.at("bufferView").get<size_t>(), values.value("byteOffset", size_t(0)), n * element);
            size_t previous = 0;
            for (size_t i = 0; i < n; ++i)
            {
                const size_t at = size_t(ReadComponent(ib + i * indexBytes, indexType, false));
                if (at >= count || (i && at <= previous))
                    throw std::runtime_error("Sparse accessor indices are invalid");
                previous = at;
                for (size_t k = 0; k < components; ++k)
                    output[at * components + k] = ReadComponent(vb + i * element + k * width, component, normalized);
            }
        }
        return decoded.emplace(index, std::move(output)).first->second;
    }
};

struct GltfReadError : std::runtime_error
{
    GltfReadError(const char* id, const char* message)
        : std::runtime_error(message), code(id) {}
    const char* code;
};

std::span<const uint8_t> ReadContainer(Document& doc, std::span<const uint8_t> bytes, bool binary)
{
    std::span<const uint8_t> json = bytes, bin;
    if (binary)
    {
        if (bytes.size() < 20 || U32(bytes, 0) != kGlbMagic || U32(bytes, 4) != kGlbVersion)
            throw GltfReadError("glb-invalid-header", "Expected a GLB 2 header.");
        if (U32(bytes, 8) != bytes.size())
            throw GltfReadError("glb-length-out-of-range", "GLB length differs from source size.");
        json = {};
        bool hasBin = false;
        for (size_t pos = 12; pos < bytes.size();)
        {
            if (bytes.size() - pos < 8)
                throw GltfReadError("glb-chunk-out-of-range", "Truncated GLB chunk header.");
            const size_t length = U32(bytes, pos);
            const auto type = U32(bytes, pos + 4);
            pos += 8;
            if (length > bytes.size() - pos || length % 4)
                throw GltfReadError("glb-chunk-out-of-range", "Truncated or misaligned GLB chunk.");
            if (type == kGlbJsonChunkType)
            {
                if (pos != 20 || !length)
                    throw GltfReadError("glb-invalid-json", "GLB requires one leading JSON chunk.");
                json = bytes.subspan(pos, length);
            }
            else if (type == kGlbBinChunkType)
            {
                if (json.empty() || hasBin || pos != 28 + json.size())
                    throw GltfReadError("glb-invalid-bin", "Unexpected GLB binary chunk.");
                hasBin = true;
                bin = bytes.subspan(pos, length);
            }
            pos += length;
        }
    }
    doc.root = Json::parse(json.begin(), json.end(), nullptr, false);
    if (!doc.root.is_object())
        throw GltfReadError(binary ? "glb-invalid-json" : "gltf-invalid-json", "Invalid glTF JSON document.");
    return bin;
}

void ResolveBuffers(Document& doc, const std::filesystem::path& path, std::span<const uint8_t> binary, ModelDocument& output)
{
    if (!doc.root.is_object() || !doc.root.contains("asset") || doc.root.at("asset").value("version", std::string{}) != "2.0")
        throw std::runtime_error("Expected glTF 2.0");
    if (doc.root.contains("extensionsRequired"))
        for (const auto& e : doc.root.at("extensionsRequired"))
            if (e != "KHR_materials_unlit" && e != "KHR_texture_transform" && e != "KHR_materials_pbrSpecularGlossiness" && e != "KHR_materials_emissive_strength")
                throw std::runtime_error("Required glTF extension is unsupported by the animation importer: " + e.get<std::string>());
    for (const auto& buffer : doc.root.value("buffers", Json::array()))
    {
        const auto uri = buffer.value("uri", std::string{});
        std::span<const uint8_t> bytes;
        if (uri.empty())
        {
            if (!doc.buffers.empty() || binary.empty())
                throw std::runtime_error("Missing GLB binary data");
            bytes = binary;
        }
        else
        {
            const bool embedded = uri.starts_with("data:");
            if (!embedded && (uri.find("://") != std::string::npos || path.empty()))
                throw std::runtime_error("External glTF buffer requires a local source path");
            const auto key = embedded ? uri : (path.parent_path() / std::filesystem::u8path(DecodeUri(uri))).lexically_normal().string();
            auto [entry, inserted] = doc.storage.try_emplace(key);
            if (inserted)
            {
                if (embedded)
                {
                    const auto comma = uri.find(',');
                    if (comma == std::string::npos || !uri.substr(0, comma).ends_with(";base64"))
                        throw std::runtime_error("Expected base64 glTF data URI");
                    entry->second = Base64(std::string_view(uri).substr(comma + 1));
                }
                else
                {
                    entry->second = ReadFile(key);
                    output.readInputs.emplace(key, Core::BuildArtifactStorageFileName(entry->second.data(), entry->second.size()));
                    output.externalFiles.push_back(key);
                }
            }
            bytes = entry->second;
        }
        const auto length = buffer.at("byteLength").get<size_t>();
        if (length > bytes.size() || (uri.empty() && bytes.size() - length > 3))
            throw std::runtime_error("glTF buffer size mismatch");
        doc.buffers.push_back(bytes.first(length));
    }
}

void DecodeGeometry(Document& d, ModelDocument& output, const ModelReadRequest& request)
{
    const auto& settings = request.settings;
    const auto& path = request.source;
    const auto* meshes = FindArray(d.root, "meshes");
    if (meshes)
        for (size_t meshIndex = 0; meshIndex < meshes->size(); ++meshIndex)
        {
            if (request.cancel && request.cancel->load())
                throw GltfReadError("model-cancelled", "Model import cancelled");
            d.meshOffsets.push_back(output.geometry.size());
            const auto& primitives = meshes->at(meshIndex).at("primitives");
            if (primitives.empty())
                throw std::runtime_error("glTF mesh has no primitives");
            for (size_t p = 0; p < primitives.size(); ++p)
            {
                const auto& primitive = primitives[p];
                const auto mode = primitive.value("mode", 4);
                if (mode < 4 || mode > 6)
                    throw std::runtime_error("glTF primitive requires triangle, strip or fan topology");
                const auto& attributes = primitive.at("attributes");
                const auto positionIndex = attributes.at("POSITION").get<size_t>();
                if (d.root.at("accessors").at(positionIndex).at("type") != "VEC3")
                    throw std::runtime_error("Invalid glTF position accessor");
                const auto& positions = d.Accessor(positionIndex);
                ParsedMeshData mesh;
                mesh.sourceMeshIndex = static_cast<uint32_t>(meshIndex);
                mesh.primitiveIndex = static_cast<uint32_t>(p);
                mesh.sourceKey = output.scene.meshes.at(meshIndex).sourceKey;
                mesh.materialIndex = primitive.value("material", UINT32_MAX);
                if (primitive.contains("material") && mesh.materialIndex >= output.scene.materials.size())
                    throw std::runtime_error("Invalid glTF material index");
                mesh.vertices.resize(positions.size() / 3);
                for (size_t i = 0; i < mesh.vertices.size(); ++i)
                    for (size_t k = 0; k < 3; ++k)
                        mesh.vertices[i].position[k] = float(positions[i * 3 + k] * settings.globalScale);
                auto copy = [&](const char* name, size_t width, auto write)
                {if(!attributes.contains(name))return;const auto& data=d.Accessor(attributes.at(name).get<size_t>());if(data.size()!=mesh.vertices.size()*width)throw std::runtime_error("glTF geometry attribute length mismatch");for(size_t i=0;i<mesh.vertices.size();++i)write(mesh.vertices[i],data.data()+i*width); };
                copy("NORMAL", 3, [](NLS::Render::Vertex& v, const double* values)
                     {for(size_t k=0;k<3;++k)v.normals[k]=float(values[k]); });
                copy("TEXCOORD_0", 2, [](NLS::Render::Vertex& v, const double* values)
                     {for(size_t k=0;k<2;++k)v.texCoords[k]=float(values[k]); });
                copy("TANGENT", 4, [](NLS::Render::Vertex& v, const double* values)
                     {for(size_t k=0;k<3;++k)v.tangent[k]=float(values[k]);v.bitangent[0]=(v.normals[1]*v.tangent[2]-v.normals[2]*v.tangent[1])*float(values[3]);v.bitangent[1]=(v.normals[2]*v.tangent[0]-v.normals[0]*v.tangent[2])*float(values[3]);v.bitangent[2]=(v.normals[0]*v.tangent[1]-v.normals[1]*v.tangent[0])*float(values[3]); });

                if (primitive.contains("indices"))
                {
                    const auto index = primitive.at("indices").get<size_t>();
                    const auto& accessor = d.root.at("accessors").at(index);
                    const auto type = accessor.at("componentType").get<uint32_t>();
                    if (accessor.at("type") != "SCALAR" || (type != 5121 && type != 5123 && type != 5125) || accessor.value("normalized", false))
                        throw std::runtime_error("Invalid glTF index accessor");
                    for (auto value : d.Accessor(index))
                    {
                        if (value < 0 || value >= mesh.vertices.size() || std::floor(value) != value)
                            throw std::runtime_error("Invalid glTF triangle index");
                        mesh.indices.push_back(static_cast<uint32_t>(value));
                    }
                }
                else
                    for (uint32_t i = 0; i < mesh.vertices.size(); ++i)
                        mesh.indices.push_back(i);
                if (mode != 4)
                {
                    const auto source = std::move(mesh.indices);
                    mesh.indices.clear();
                    for (size_t i = 2; i < source.size(); ++i)
                    {
                        auto a = source[mode == 6 ? 0 : i - 2], c = source[i - 1];
                        if (mode == 5 && i % 2)
                            std::swap(a, c);
                        mesh.indices.insert(mesh.indices.end(), {a, c, source[i]});
                    }
                }
                if (mesh.indices.empty() || mesh.indices.size() % 3)
                    throw std::runtime_error("Invalid glTF triangle index count");
                output.geometry.push_back(std::move(mesh));
            }
        }
    for (size_t index = 0; index < output.scene.textures.size(); ++index)
    {
        auto& image = output.scene.textures[index];
        const auto& item = d.root.at("images").at(index);
        if (item.contains("bufferView"))
        {
            const auto view = item.at("bufferView").get<size_t>();
            const auto size = d.root.at("bufferViews").at(view).at("byteLength").get<size_t>();
            const auto* data = d.View(view, 0, size);
            image.embeddedBytes.assign(data, data + size);
        }
        else if (image.uri.starts_with("data:"))
        {
            auto comma = image.uri.find(',');
            if (comma == std::string::npos || !image.uri.substr(0, comma).ends_with(";base64"))
                throw std::runtime_error("Invalid embedded glTF image");
            image.embeddedBytes = Base64(std::string_view(image.uri).substr(comma + 1));
        }
        else if (!image.uri.empty())
        {
            output.externalFiles.push_back((path.parent_path() / std::filesystem::u8path(DecodeUri(image.uri))).lexically_normal().string());
            continue;
        }
        image.embeddedCompressed = true;
        image.embeddedFormat = image.mimeType == "image/jpeg" ? "jpg" : "png";
    }
}

std::shared_ptr<Animation::Model> DecodeAnimation(Document& d, ModelDocument& modelSource,
                                                  const std::filesystem::path& path, const Animation::ImportSettings& settings, std::string& error)
{
    const auto& root = d.root;
    if ((!root.contains("skins") || root.at("skins").empty()) && (!root.contains("animations") || root.at("animations").empty()))
        return {};
    if (!settings.importSkeleton && !settings.importAnimations)
        return {};
    if (!std::isfinite(settings.globalScale) || settings.globalScale <= 0)
        throw std::runtime_error("Animation import scale must be positive and finite");
    auto model = std::make_shared<Model>();
    model->reader = "Nullus.glTF.2.Animation.v1";
    model->skeleton.id = settings.sourceId.empty() ? path.stem().string() : settings.sourceId;
    const auto& nodes = root.at("nodes");
    const size_t count = nodes.size();
    d.local.resize(count);
    d.global.resize(count);
    d.paths.resize(count);
    std::vector<uint8_t> visited(count);
    std::function<void(size_t)> transform = [&](size_t i)
    {
        if (visited[i] == 1)
            throw std::runtime_error("glTF node hierarchy contains a cycle");
        if (visited[i] == 2)
            return;
        visited[i] = 1;
        const auto& node = nodes[i];
        auto& local = d.local[i];
        if (node.contains("matrix"))
        {
            const auto values = node.at("matrix").get<std::array<float, 16>>();
            Maths::Matrix4 matrix;
            for (size_t r = 0; r < 4; ++r)
                for (size_t c = 0; c < 4; ++c)
                    matrix.data[r * 4 + c] = values[c * 4 + r];
            if (!Decompose(matrix, local, error))
                throw std::runtime_error(error);
        }
        else
        {
            if (node.contains("translation"))
            {
                const auto t = node.at("translation").get<std::array<float, 3>>();
                local.translation = {t[0], t[1], t[2]};
            }
            if (node.contains("rotation"))
            {
                const auto r = node.at("rotation").get<Value>();
                local.rotation = Maths::Quaternion::Normalize({r[0], r[1], r[2], r[3]});
            }
            if (node.contains("scale"))
            {
                const auto s = node.at("scale").get<std::array<float, 3>>();
                local.scale = {s[0], s[1], s[2]};
            }
        }
        local.translation = local.translation * float(settings.globalScale);
        if (d.parents[i] >= 0)
            transform(size_t(d.parents[i]));
        d.global[i] = d.parents[i] < 0 ? ToMatrix(local) : d.global[size_t(d.parents[i])] * ToMatrix(local);
        std::string name = node.value("name", std::string("Node"));
        size_t duplicates = 0, ordinal = 0;
        for (size_t k = 0; k < count; ++k)
            if (d.parents[k] == d.parents[i] && nodes[k].value("name", std::string("Node")) == name)
            {
                ++duplicates;
                if (k < i)
                    ++ordinal;
            }
        if (duplicates > 1)
            name += "#" + std::to_string(ordinal);
        d.paths[i] = (d.parents[i] < 0 ? std::string{} : d.paths[size_t(d.parents[i])] + "/") + name;
        visited[i] = 2;
    };
    for (size_t i = 0; i < count; ++i)
        transform(i);
    std::set<size_t> required;
    auto require = [&](size_t i)
    {if(i>=count)throw std::runtime_error("glTF animation references an invalid node");while(required.insert(i).second&&d.parents[i]>=0)i=size_t(d.parents[i]); };
    if (settings.importSkeleton)
        for (const auto& skin : root.value("skins", Json::array()))
            for (const auto& joint : skin.at("joints"))
                require(joint.get<size_t>());
    if (settings.importAnimations)
        for (const auto& clip : root.value("animations", Json::array()))
            for (const auto& channel : clip.at("channels"))
                if (channel.at("target").value("path", std::string{}) != "weights")
                    require(channel.at("target").at("node").get<size_t>());
    if (required.empty())
        return {};
    std::vector<BoneIndex> map(count, NoBone);
    std::function<void(size_t)> add = [&](size_t i)
    {
        if (map[i] != NoBone)
            return;
        const auto name = nodes[i].value("name", std::string("Node"));
        for (size_t k = 0; k < count; ++k)
            if (k != i && d.parents[k] == d.parents[i] && nodes[k].value("name", std::string("Node")) == name)
                throw std::runtime_error("Ambiguous glTF skeletal path: " + d.paths[i]);
        if (d.parents[i] >= 0)
            add(size_t(d.parents[i]));
        map[i] = uint32_t(model->skeleton.bones.size());
        model->skeleton.bones.push_back({d.paths[i], nodes[i].value("name", d.paths[i]), d.parents[i] < 0 ? NoBone : map[size_t(d.parents[i])], d.local[i]});
    };
    for (auto i : required)
        add(i);
    if (settings.importAnimations)
    {
        size_t clipIndex = 0;
        for (const auto& source : root.value("animations", Json::array()))
        {
            Clip clip;
            clip.name = source.value("name", std::string("Animation ") + std::to_string(clipIndex));
            clip.id = "animation/" + std::to_string(clipIndex++);
            clip.skeleton = model->skeleton.id;
            if (!settings.takes.empty() && std::find(settings.takes.begin(), settings.takes.end(), clip.name) == settings.takes.end())
                continue;
            std::map<size_t, size_t> tracks;
            for (const auto& channel : source.at("channels"))
            {
                const auto& target = channel.at("target");
                const auto type = target.at("path").get<std::string>();
                if (type == "weights")
                {
                    model->warnings.push_back("Morph target animation is preserved by the model importer but is not evaluated in P0/P1");
                    continue;
                }
                const size_t node = target.at("node").get<size_t>();
                const auto& sampler = source.at("samplers").at(channel.at("sampler").get<size_t>());
                const auto input = sampler.at("input").get<size_t>(), output = sampler.at("output").get<size_t>();
                if (root.at("accessors").at(input).at("type") != "SCALAR" || root.at("accessors").at(input).at("componentType") != 5126)
                    throw std::runtime_error("Animation input must be float seconds");
                Channel c;
                c.times = d.Accessor(input);
                const auto interpolation = sampler.value("interpolation", std::string("LINEAR"));
                c.interpolation = interpolation == "STEP" ? Interpolation::Step : interpolation == "LINEAR"  ? Interpolation::Linear :
                                                                              interpolation == "CUBICSPLINE" ? Interpolation::CubicSpline :
                                                                                                               throw std::runtime_error("Unknown glTF animation interpolation");
                const size_t width = type == "rotation" ? 4 : 3;
                if (type != "translation" && type != "rotation" && type != "scale")
                    throw std::runtime_error("Unsupported animation target");
                const auto& data = d.Accessor(output);
                const size_t multiplicity = c.interpolation == Interpolation::CubicSpline ? 3 : 1;
                if (Components(root.at("accessors").at(output).at("type").get<std::string>()) != width || data.size() != c.times.size() * width * multiplicity)
                    throw std::runtime_error("Animation output shape does not match input times");
                for (size_t key = 0; key < c.times.size(); ++key)
                {
                    auto value = [&](size_t part)
                    {Value v{};for(size_t k=0;k<width;++k)v[k]=float(data[(key*multiplicity+part)*width+k])*(type=="translation"?float(settings.globalScale):1.f);return v; };
                    c.values.push_back(value(multiplicity == 3 ? 1 : 0));
                    if (multiplicity == 3)
                    {
                        c.inTangents.push_back(value(0));
                        c.outTangents.push_back(value(2));
                    }
                }
                if (!c.Validate(error))
                    throw std::runtime_error(error);
                if (!c.times.empty())
                    clip.duration = std::max(clip.duration, c.times.back());
                auto [it, inserted] = tracks.emplace(node, clip.tracks.size());
                if (inserted)
                    clip.tracks.push_back({d.paths[node], {}, {}, {}});
                auto& track = clip.tracks[it->second];
                auto& destination = type == "translation" ? track.translation : type == "rotation" ? track.rotation :
                                                                                                     track.scale;
                if (!destination.times.empty())
                    throw std::runtime_error("Duplicate animation channel for a bone property");
                destination = std::move(c);
            }
            model->clips.push_back(std::move(clip));
        }
    }
    if (settings.importSkeleton)
    {
        const auto* skins = FindArray(root, "skins");
        for (size_t nodeIndex = 0; nodeIndex < count; ++nodeIndex)
        {
            const auto& node = nodes[nodeIndex];
            if (!node.contains("skin") || !node.contains("mesh"))
                continue;
            const size_t skinIndex = node.at("skin").get<size_t>(), meshIndex = node.at("mesh").get<size_t>();
            if (!skins)
                throw std::runtime_error("Missing glTF skin array");
            const auto& skin = skins->at(skinIndex);
            SkinBinding binding;
            binding.id = "skin/" + std::to_string(skinIndex) + "/node/" + std::to_string(nodeIndex);
            binding.skeleton = model->skeleton.id;
            binding.meshNode = "node/" + std::to_string(nodeIndex);
            binding.meshFromSkeleton = Maths::Matrix4::Inverse(d.global[nodeIndex]);
            for (const auto& joint : skin.at("joints"))
                binding.joints.push_back(map.at(joint.get<size_t>()));
            binding.inverseBind.assign(binding.joints.size(), Maths::Matrix4::Identity);
            if (skin.contains("inverseBindMatrices"))
            {
                const auto& matrices = d.Accessor(skin.at("inverseBindMatrices").get<size_t>());
                if (matrices.size() != binding.joints.size() * 16)
                    throw std::runtime_error("Inverse bind matrix count differs from joints");
                for (size_t i = 0; i < binding.joints.size(); ++i)
                {
                    auto& m = binding.inverseBind[i];
                    for (size_t r = 0; r < 4; ++r)
                        for (size_t c = 0; c < 4; ++c)
                            m.data[r * 4 + c] = float(matrices[i * 16 + c * 4 + r]);
                    m.data[3] *= float(settings.globalScale);
                    m.data[7] *= float(settings.globalScale);
                    m.data[11] *= float(settings.globalScale);
                }
            }
            const auto& primitives = root.at("meshes").at(meshIndex).at("primitives");
            for (size_t primitiveIndex = 0; primitiveIndex < primitives.size(); ++primitiveIndex)
            {
                const auto& primitive = primitives[primitiveIndex];
                const auto& attributes = primitive.at("attributes");
                if (!attributes.contains("JOINTS_0") || !attributes.contains("WEIGHTS_0"))
                    throw std::runtime_error("Skinned primitive is missing joint or weight attributes");
                SkeletalMesh mesh;
                mesh.id = "mesh/" + std::to_string(meshIndex) + "/primitive/" + std::to_string(primitiveIndex) + "/node/" + std::to_string(nodeIndex);
                mesh.name = root.at("meshes").at(meshIndex).value("name", mesh.id);
                mesh.skin = binding.id;
                mesh.material = primitive.value("material", 0u);

                const auto& source = modelSource.geometry.at(d.meshOffsets.at(meshIndex) + primitiveIndex);
                mesh.vertices.resize(source.vertices.size());
                mesh.indices = source.indices;
                for (size_t i = 0; i < source.vertices.size(); ++i)
                {
                    const auto& src = source.vertices[i];
                    auto& dst = mesh.vertices[i];
                    std::copy_n(src.position, 3, dst.position);
                    std::copy_n(src.texCoords, 2, dst.texCoords);
                    std::copy_n(src.normals, 3, dst.normals);
                    std::copy_n(src.tangent, 3, dst.tangent);
                    std::copy_n(src.bitangent, 3, dst.bitangent);
                }
                std::vector<std::vector<std::pair<uint32_t, float>>> influences(mesh.vertices.size());
                for (uint32_t set = 0;; ++set)
                {
                    const auto joints = "JOINTS_" + std::to_string(set), weights = "WEIGHTS_" + std::to_string(set);
                    if (!attributes.contains(joints) && !attributes.contains(weights))
                        break;
                    if (!attributes.contains(joints) || !attributes.contains(weights))
                        throw std::runtime_error("Joint and weight attribute sets do not match");
                    const auto ji = attributes.at(joints).get<size_t>(), wi = attributes.at(weights).get<size_t>();
                    const auto& ja = root.at("accessors").at(ji);
                    const auto& wa = root.at("accessors").at(wi);
                    if (ja.at("type") != "VEC4" || wa.at("type") != "VEC4" || (ja.at("componentType") != 5121 && ja.at("componentType") != 5123) || ja.value("normalized", false))
                        throw std::runtime_error("Invalid joint attribute format");
                    const auto& j = d.Accessor(ji);
                    const auto& w = d.Accessor(wi);
                    if (j.size() != mesh.vertices.size() * 4 || w.size() != j.size())
                        throw std::runtime_error("Influence stream length mismatch");
                    for (size_t i = 0; i < mesh.vertices.size(); ++i)
                        for (size_t k = 0; k < 4; ++k)
                            influences[i].emplace_back(uint32_t(j[i * 4 + k]), float(w[i * 4 + k]));
                }
                bool trimmed = false;
                for (size_t i = 0; i < mesh.vertices.size(); ++i)
                {
                    bool t = false;
                    if (!PackInfluences(influences[i], uint32_t(binding.joints.size()), mesh.vertices[i].influence, t, error))
                        throw std::runtime_error(error);
                    trimmed |= t;
                }
                if (trimmed)
                    model->warnings.push_back("More than four influences were trimmed and renormalized: " + mesh.name);
                if (mesh.indices.size() % 3)
                    throw std::runtime_error("Triangle index count is not divisible by three");
                modelSource.scene.skinnedMeshSections.emplace(mesh.id, static_cast<uint32_t>(primitiveIndex));
                model->meshes.push_back(std::move(mesh));
            }
            model->skins.push_back(std::move(binding));
        }
    }
    if (settings.targetSkeleton && !BindAnimationSkeleton(*model, *settings.targetSkeleton, error))
        return {};
    if (!model->Validate(error))
        return {};
    return model;
}
} // namespace

ModelReadResult GltfParser::Read(const ModelReadRequest& request)
{
    try
    {
        ModelReadResult result;
        auto& out = result.document.emplace();
        out.scene.sourceAssetId = request.assetId;
        out.scene.sceneKey = request.sceneKey;
        out.scene.importSettings = request.settings;
        const auto storage = request.bytes ? std::vector<uint8_t>{} : ReadFile(request.source);
        const auto bytes = request.bytes.value_or(std::span<const uint8_t>(storage));
        if (!request.sourceHash.empty() && Core::BuildArtifactStorageFileName(bytes.data(), bytes.size()) != request.sourceHash)
            throw GltfReadError("model-source-changed", "Source changed while reading glTF.");
        auto extension = request.source.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c)
                       { return static_cast<char>(std::tolower(c)); });
        const bool binary = extension == ".glb" || (extension.empty() && bytes.size() >= 4 && U32(bytes, 0) == kGlbMagic);
        Document doc;
        const auto bin = ReadContainer(doc, bytes, binary);
        if (request.purpose != ModelReadPurpose::Metadata)
        {
            ResolveBuffers(doc, request.source, bin, out);
            const auto* nodes = FindArray(doc.root, "nodes");
            const auto* meshes = FindArray(doc.root, "meshes");
            if (nodes)
            {
                std::vector<int32_t> parents(nodes->size(), -1);
                for (size_t i = 0; i < nodes->size(); ++i)
                {
                    const auto& node = nodes->at(i);
                    if (!node.is_object() || (node.contains("mesh") && (!meshes || node.at("mesh").get<size_t>() >= meshes->size())))
                        throw std::runtime_error("Invalid glTF mesh binding on node " + std::to_string(i));
                    if (!node.contains("children"))
                        continue;
                    for (const auto& child : node.at("children"))
                    {
                        auto childIndex = child.get<size_t>();
                        if (childIndex >= parents.size() || parents[childIndex] != -1)
                            throw std::runtime_error("glTF node has multiple parents or an invalid child");
                        parents[childIndex] = static_cast<int32_t>(i);
                    }
                }
                std::vector<uint8_t> seen(nodes->size());
                for (size_t i = 0; i < nodes->size(); ++i)
                {
                    int32_t cursor = static_cast<int32_t>(i);
                    while (cursor >= 0 && !seen[cursor])
                    {
                        seen[cursor] = 1;
                        cursor = parents[cursor];
                    }
                    if (cursor >= 0 && seen[cursor] == 1)
                        throw std::runtime_error("glTF node hierarchy contains a cycle");
                    cursor = static_cast<int32_t>(i);
                    while (cursor >= 0 && seen[cursor] == 1)
                    {
                        seen[cursor] = 2;
                        cursor = parents[cursor];
                    }
                }
                doc.parents = std::move(parents);
            }
        }
        PopulateGltfSceneFromJson(doc.root, out.scene, bin.size());
        ReportUnsupportedGltfOptions(doc.root, out.scene);
        if (request.purpose != ModelReadPurpose::Metadata)
        {
            DecodeGeometry(doc, out, request);
            std::string error;
            out.scene.animationData = DecodeAnimation(doc, out, request.source, AnimationSettingsForModel(request), error);
            if (!error.empty())
                throw std::runtime_error(error);
        }
        for (const auto& material : out.scene.materials)
            out.materials.push_back(material.name);
        result.status = ModelReadStatus::Ready;
        result.reader = "gltf-native-2";
        return result;
    }
    catch (const GltfReadError& ex)
    {
        return ModelReadResult::Failure(request.cancel && request.cancel->load() ? ModelReadStatus::Cancelled : ModelReadStatus::Invalid, ex.code, ex.what());
    }
    catch (const std::exception& ex)
    {
        return ModelReadResult::Failure(ModelReadStatus::Invalid, "gltf-invalid-data", ex.what());
    }
}
} // namespace NLS::Render
