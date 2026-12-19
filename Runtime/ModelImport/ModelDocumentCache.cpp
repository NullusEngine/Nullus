#include "ModelDocumentCache.h"
#include <Platform/Process/InterprocessFileLock.h>
#include <Assets/ArtifactManifest.h>
#include <Json/json.hpp>
#include <assimp/version.h>
#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <type_traits>
#include <unordered_set>

namespace NLS::Render
{
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ImportedSceneVertexStream, semantic, accessorKey)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ImportedScenePrimitive, vertexStreams, indexAccessorKey, materialKey)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ImportedSceneMaterialChannel, name, textureKey, values, hasScalar, scalar)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ImportedSceneTextureSampler, wrapS, wrapT, minFilter, magFilter)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ImportedSceneNamedRecord, sourceKey, name, uri, mimeType, meshKey, skinKey, skeletonKey, pbrWorkflow,
                                   baseColorTextureKey, metallicRoughnessTextureKey, normalTextureKey, occlusionTextureKey, emissiveTextureKey, bufferViewKey,
                                   embeddedFormat, embeddedWidth, embeddedHeight, embeddedCompressed, primitiveCount, morphTargetCount, embedded, doubleSided,
                                   alphaMode, alphaCutoff, metallicFactor, roughnessFactor, normalScale, occlusionStrength, baseColorFactor, emissiveFactor,
                                   sampler, attributes, joints, targets, primitives, materialChannels, sourceIdentity, fingerprint)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ImportedSceneNode, sourceKey, name, parentKey, meshKey, skinKey, translation, rotation, scale, sourceIdentity, fingerprint, materialBindings)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ImportedSceneBuffer, sourceKey, uri, byteLength, embeddedByteLength, embedded)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ImportedSceneBufferView, sourceKey, bufferKey, byteOffset, byteLength, byteStride, target)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ImportedSceneAccessor, sourceKey, bufferViewKey, byteOffset, componentType, count, type)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ImportedSceneDiagnostic, code, message)
} // namespace NLS::Render

namespace NLS::ModelImport
{
namespace
{
using namespace Render;
using Json = nlohmann::json;
namespace fs = std::filesystem;
constexpr uint64_t kMaxIndexBytes = 64ull << 20;
constexpr size_t kChunkBytes = 4u << 20;
constexpr uint32_t kCacheVersion = 4;
static_assert(sizeof(Vertex) == 14 * sizeof(float) && std::is_trivially_copyable_v<Vertex>);

bool Cancelled(const ModelReadRequest& request)
{
    return request.cancel && request.cancel->load();
}

std::string CacheKey(const ModelReadRequest& request)
{
    const auto& s = request.settings;
    // LOD policy, texture overrides and target skeleton binding are evaluated after the read.
    const auto key = Json::array({kCacheVersion, request.importerVersion, request.assetId.ToString(), request.source.lexically_normal().generic_string(), request.sourceHash, request.sceneKey, static_cast<uint32_t>(request.flags), s.globalScale, s.axisConversion, s.unitConversion, s.hierarchyPolicy, s.importNormals, s.importTangents, s.importUvs, s.importMaterials, s.importSkeleton, s.importAnimations, s.importMorphTargets, s.importCameras, s.importLights, s.ignoreFbxTexturedNeutralDiffuseTint, s.animationSampleRate, s.animationTakes, static_cast<int>(s.fbxReaderSelection), aiGetVersionMajor(), aiGetVersionMinor(), aiGetVersionPatch(), NLS_HAS_ASSIMP_FBX_IMPORTER,
#if NLS_HAS_AUTODESK_FBX_SDK
                                  true,
#else
                                  false,
#endif
                                  std::endian::native == std::endian::little});
    return Core::BuildArtifactStorageFileName(key.dump());
}

bool InputsMatch(const std::map<std::string, std::string>& inputs)
{
    for (const auto& [name, expected] : inputs)
    {
        std::error_code ec;
        if (expected.empty())
        {
            if (fs::exists(name, ec) || ec)
                return false;
        }
        else if (Core::BuildArtifactStorageFileNameFromFile(name) != expected)
            return false;
    }
    return true;
}

using HashList = std::vector<std::string>;

bool ValidDigest(const std::string& name)
{
    return name.size() == 64 && name.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
}

std::string ReadBytes(const fs::path& path, uint64_t limit)
{
    const auto size = fs::file_size(path);
    if (!size || size > limit)
        throw std::runtime_error("Invalid model cache entry length");
    std::string bytes(static_cast<size_t>(size), '\0');
    std::ifstream input(path, std::ios::binary);
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size)))
        throw std::runtime_error("Truncated model cache entry");
    return bytes;
}

void Publish(const fs::path& path, std::string_view bytes)
{
    auto temporary = path;
    temporary += "." + Guid::New().ToString() + ".tmp";
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove(path, ec);
        }
    } cleanup{temporary};
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    Platform::ReplaceFileAtomically(temporary, path);
}

Json ReadIndex(const fs::path& path)
{
    const auto bytes = ReadBytes(path, kMaxIndexBytes + 64);
    if (bytes.size() <= 64 || bytes.compare(0, 64, Core::BuildArtifactStorageFileName(reinterpret_cast<const uint8_t*>(bytes.data() + 64), bytes.size() - 64)) != 0)
        throw std::runtime_error("Model cache index checksum mismatch");
    return Json::from_cbor(bytes.begin() + 64, bytes.end());
}

std::string ReadChunk(const fs::path& dir, const std::string& hash)
{
    if (!ValidDigest(hash))
        throw std::runtime_error("Invalid model cache chunk identity");
    auto data = ReadBytes(dir / hash, kChunkBytes);
    if (Core::BuildArtifactStorageFileName(reinterpret_cast<const uint8_t*>(data.data()), data.size()) != hash)
        throw std::runtime_error("Invalid model cache chunk content");
    return data;
}

// Eviction takes an exclusive lease after all readers and index publishers have left.
void Trim(const ModelReadRequest& request)
{
    const auto& dir = request.cacheDirectory;
    Platform::InterprocessFileLock lease(dir / "chunks.lock", true, std::chrono::milliseconds(0));
    struct Index
    {
        fs::path path;
        fs::file_time_type accessed;
        uint64_t bytes;
        HashList hashes;
    };
    std::vector<Index> indices;
    std::map<std::string, uint64_t> chunks;
    uint64_t total = 0;
    for (const auto& item : fs::directory_iterator(dir / "chunks"))
    {
        const auto name = item.path().filename().string();
        if (!item.is_regular_file() || !ValidDigest(name))
            continue;
        total += chunks.emplace(name, item.file_size()).first->second;
    }
    for (const auto& item : fs::directory_iterator(dir))
    {
        if (item.path().extension() != ".model" || !Guid::TryParse(item.path().stem().string()) || !item.is_regular_file())
            continue;
        indices.push_back({item.path(), item.last_write_time(), item.file_size(), {}});
        total += indices.back().bytes;
    }
    if (total <= request.cacheBudgetBytes)
        return;
    std::map<std::string, size_t> references;
    for (auto& index : indices)
    {
        Json root;
        try
        {
            root = ReadIndex(index.path);
        }
        catch (const std::exception&)
        {
            if (fs::remove(index.path))
                total -= index.bytes;
            continue;
        }
        for (const auto& block : root.at("blocks"))
            for (const auto& digest : block.at(1))
            {
                const auto hash = digest.get<std::string>();
                ++references[hash];
                index.hashes.push_back(hash);
            }
    }
    for (const auto& [hash, bytes] : chunks)
        if (!references.contains(hash) && fs::remove(dir / "chunks" / hash))
            total -= bytes;
    std::sort(indices.begin(), indices.end(), [](const Index& a, const Index& b)
              { return std::tie(a.accessed, a.path) < std::tie(b.accessed, b.path); });
    for (const auto& index : indices)
    {
        if (total <= request.cacheBudgetBytes || Cancelled(request))
            break;
        if (!fs::remove(index.path))
            continue;
        total -= index.bytes;
        for (const auto& hash : index.hashes)
            if (--references.at(hash) == 0 && chunks.contains(hash) && fs::remove(dir / "chunks" / hash))
                total -= chunks.at(hash);
    }
}

Json Metadata(const ModelReadResult& result, const std::string& key)
{
    const auto& doc = *result.document;
    const auto& s = doc.scene;
    Json parts = Json::array();
    for (const auto& part : doc.geometry)
        parts.push_back(Json::array({part.sourceKey, part.sourceMeshIndex, part.primitiveIndex, part.materialIndex}));
    return Json{{"version", kCacheVersion}, {"key", key}, {"reader", result.reader}, {"inputs", doc.readInputs}, {"files", doc.externalFiles}, {"names", doc.materials}, {"geometry", std::move(parts)}, {"diagnostics", s.diagnostics}, {"buffers", s.buffers}, {"views", s.bufferViews}, {"accessors", s.accessors}, {"nodes", s.nodes}, {"meshes", s.meshes}, {"materials", s.materials}, {"textures", s.textures}, {"skeletons", s.skeletons}, {"skins", s.skins}, {"animations", s.animations}, {"morphs", s.morphTargets}, {"skinnedSections", s.skinnedMeshSections}, {"animated", bool(s.animationData)}};
}

std::optional<ModelReadResult> Restore(const ModelReadRequest& request, const fs::path& path, const std::string& key)
{
    if (!fs::is_regular_file(path))
        return {};
    const auto root = ReadIndex(path);
    if (root.at("version") != kCacheVersion || root.at("key") != key)
        return {};
    ModelReadResult result;
    auto& doc = result.document.emplace();
    root.at("inputs").get_to(doc.readInputs);
    if (!InputsMatch(doc.readInputs) || Cancelled(request))
        return {};
    auto& scene = doc.scene;
    scene.sourceAssetId = request.assetId;
    scene.sceneKey = request.sceneKey.empty() ? request.source.stem().string() : request.sceneKey;
    scene.importSettings = request.settings;
    root.at("reader").get_to(result.reader);
    root.at("files").get_to(doc.externalFiles);
    root.at("names").get_to(doc.materials);
    root.at("diagnostics").get_to(scene.diagnostics);
    root.at("buffers").get_to(scene.buffers);
    root.at("views").get_to(scene.bufferViews);
    root.at("accessors").get_to(scene.accessors);
    root.at("nodes").get_to(scene.nodes);
    root.at("meshes").get_to(scene.meshes);
    root.at("materials").get_to(scene.materials);
    root.at("textures").get_to(scene.textures);
    root.at("skeletons").get_to(scene.skeletons);
    root.at("skins").get_to(scene.skins);
    root.at("skinnedSections").get_to(scene.skinnedMeshSections);
    root.at("animations").get_to(scene.animations);
    root.at("morphs").get_to(scene.morphTargets);
    const auto& blocks = root.at("blocks");
    size_t cursor = 0;
    const auto read = [&](auto& values)
    {
        using Element = typename std::decay_t<decltype(values)>::value_type;
        static_assert(std::is_trivially_copyable_v<Element>);
        const auto& block = blocks.at(cursor++);
        const auto length = block.at(0).get<uint64_t>();
        const auto& ids = block.at(1);
        if (!ids.is_array() || length % sizeof(Element) || length / sizeof(Element) > values.max_size() || length / kChunkBytes + (length % kChunkBytes != 0) != ids.size())
            throw std::runtime_error("Invalid model cache block");
        size_t offset = 0;
        for (const auto& id : ids)
        {
            if (Cancelled(request))
                throw std::runtime_error("Cancelled model cache read");
            const auto chunk = ReadChunk(request.cacheDirectory / "chunks", id.get<std::string>());
            if (chunk.size() != std::min<uint64_t>(length - offset, kChunkBytes))
                throw std::runtime_error("Invalid model cache block size");
            if (offset == 0)
                values.resize(static_cast<size_t>(length / sizeof(Element)));
            std::memcpy(reinterpret_cast<uint8_t*>(values.data()) + offset, chunk.data(), chunk.size());
            offset += chunk.size();
        }
    };
    for (const auto& tuple : root.at("geometry"))
    {
        if (Cancelled(request))
            return {};
        auto& mesh = doc.geometry.emplace_back();
        tuple.at(0).get_to(mesh.sourceKey);
        tuple.at(1).get_to(mesh.sourceMeshIndex);
        tuple.at(2).get_to(mesh.primitiveIndex);
        tuple.at(3).get_to(mesh.materialIndex);
        read(mesh.vertices);
        read(mesh.indices);
        read(mesh.sourceVertexIndices);
    }
    for (auto& texture : scene.textures)
        read(texture.embeddedBytes);
    std::vector<uint8_t> animation;
    if (root.at("animated").get<bool>())
        read(animation);
    if (cursor != blocks.size())
        return {};
    if (!animation.empty())
    {
        scene.animationData = Animation::DeserializeModel(animation, result.error);
        if (!scene.animationData)
            return {};
    }
    result.status = ModelReadStatus::Ready;
    std::error_code ec;
    fs::last_write_time(path, fs::file_time_type::clock::now(), ec);
    result.reusedDocument = true;
    return result;
}

void Save(const ModelReadRequest& request, const ModelReadResult& result, const fs::path& path, const std::string& key)
{
    const auto& doc = *result.document;
    if (!doc.scene.dependencies.empty() || !doc.scene.objectIdentities.empty())
        return;
    auto root = Metadata(result, key);
    auto& blocks = root["blocks"] = Json::array();
    const auto dir = request.cacheDirectory / "chunks";
    fs::create_directories(dir);
    std::unordered_set<std::string> validated;
    const auto write = [&](const auto& values)
    {
        using Element = typename std::decay_t<decltype(values)>::value_type;
        static_assert(std::is_trivially_copyable_v<Element>);
        const auto length = values.size() * sizeof(Element);
        HashList ids;
        for (size_t offset = 0; offset < length; offset += kChunkBytes)
        {
            if (Cancelled(request))
                return;
            const auto count = std::min(kChunkBytes, length - offset);
            const auto* data = reinterpret_cast<const uint8_t*>(values.data()) + offset;
            const auto& hash = ids.emplace_back(Core::BuildArtifactStorageFileName(data, count));
            if (!validated.insert(hash).second)
                continue;
            if (fs::is_regular_file(dir / hash))
            {
                try
                {
                    ReadChunk(dir, hash);
                    continue;
                }
                catch (const std::exception&)
                {
                    // Replace corrupt data even when a second index shares it.
                }
            }
            Publish(dir / hash, {reinterpret_cast<const char*>(data), count});
        }
        blocks.push_back(Json::array({length, std::move(ids)}));
    };
    for (const auto& mesh : doc.geometry)
    {
        if (Cancelled(request))
            return;
        write(mesh.vertices);
        write(mesh.indices);
        write(mesh.sourceVertexIndices);
    }
    for (const auto& texture : doc.scene.textures)
        write(texture.embeddedBytes);
    if (doc.scene.animationData)
        write(Animation::SerializeModel(*doc.scene.animationData));
    if (Cancelled(request))
        return;
    const auto metadata = Json::to_cbor(root);
    if (metadata.size() > kMaxIndexBytes)
        return;
    auto bytes = Core::BuildArtifactStorageFileName(metadata.data(), metadata.size());
    bytes.append(reinterpret_cast<const char*>(metadata.data()), metadata.size());
    Publish(path, bytes);
}
} // namespace

Render::ModelReadResult ReadThroughCache(const Render::ModelReadRequest& request,
                                         Render::ModelReadResult (*decode)(const Render::ModelReadRequest&))
{
    using namespace Render;
    const auto failCancelled = []()
    { return ModelReadResult::Failure(ModelReadStatus::Cancelled, "model-cancelled", "Model import cancelled."); };
    if (Cancelled(request))
        return failCancelled();
    const auto key = CacheKey(request);
    const auto file = request.cacheDirectory / (request.assetId.ToString() + ".model");
    std::unique_ptr<Platform::InterprocessFileLock> lock;
    try
    {
        fs::create_directories(request.cacheDirectory);
        lock = std::make_unique<Platform::InterprocessFileLock>(file.string() + ".lock");
        Platform::InterprocessFileLock lease(request.cacheDirectory / "chunks.lock", false);
        if (auto current = Restore(request, file, key))
            return Cancelled(request) ? failCancelled() : std::move(*current);
    }
    catch (const std::exception&)
    {
        // A corrupt or inaccessible cache never invalidates the model source.
    }
    if (Cancelled(request))
        return failCancelled();
    auto result = decode(request);
    if (!result.document)
        return result;
    if (Cancelled(request))
        return failCancelled();
    if (!InputsMatch(result.document->readInputs) || Core::BuildArtifactStorageFileNameFromFile(request.source) != request.sourceHash)
        return ModelReadResult::Failure(ModelReadStatus::Invalid, "model-input-changed", "A model input changed during import.");
    if (lock)
    {
        try
        {
            {
                Platform::InterprocessFileLock lease(request.cacheDirectory / "chunks.lock", false);
                Save(request, result, file, key);
            }
            Trim(request);
        }
        catch (const std::exception& ex)
        {
            result.document->scene.diagnostics.push_back({"model-cache-write", ex.what()});
        }
    }
    return Cancelled(request) ? failCancelled() : std::move(result);
}
} // namespace NLS::ModelImport
