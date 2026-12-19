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
constexpr uint64_t kMaxDocumentBytes = uint64_t{2} << 30;
constexpr uint32_t kCacheVersion = 3;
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

// Keep bulk data out of the JSON tree. Every block is length-delimited and checked before allocation.
template<typename T>
void WriteBlock(std::ostream& file, const std::vector<T>& values)
{
    static_assert(std::is_trivially_copyable_v<T>);
    const uint64_t count = values.size();
    file.write(reinterpret_cast<const char*>(&count), sizeof(count));
    if (count)
        file.write(reinterpret_cast<const char*>(values.data()), static_cast<std::streamsize>(count * sizeof(T)));
}

class Blocks
{
public:
    explicit Blocks(std::ifstream& file, uint64_t remaining)
        : m_file(file), m_remaining(remaining) {}
    template<typename T>
    void Read(std::vector<T>& values, uint64_t limit = kMaxDocumentBytes)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        uint64_t count = 0;
        if (m_remaining < sizeof(count) || !m_file.read(reinterpret_cast<char*>(&count), sizeof(count)))
            throw std::runtime_error("Missing model cache block");
        m_remaining -= sizeof(count);
        if (count > std::min(m_remaining, limit) / sizeof(T))
            throw std::runtime_error("Invalid model cache range");
        const auto length = count * sizeof(T);
        values.resize(static_cast<size_t>(count));
        if (length && !m_file.read(reinterpret_cast<char*>(values.data()), static_cast<std::streamsize>(length)))
            throw std::runtime_error("Truncated model cache block");
        m_remaining -= length;
    }
    bool Complete() const { return m_remaining == 0; }

private:
    std::ifstream& m_file;
    uint64_t m_remaining;
};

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
    std::error_code error;
    const auto size = fs::file_size(path, error);
    if (error || size > kMaxDocumentBytes || size <= 64)
        return {};
    std::ifstream file(path, std::ios::binary);
    std::string digest(64, '\0');
    if (!file.read(digest.data(), 64))
        return {};
    Blocks blocks(file, size - 64);
    std::vector<uint8_t> metadata;
    blocks.Read(metadata, 64ull << 20);
    const auto root = Json::from_cbor(metadata);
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
    std::string hashes = Core::BuildArtifactStorageFileName(metadata.data(), metadata.size());
    const auto read = [&](auto& values)
    {
        blocks.Read(values);
        const auto byteCount = values.size() * sizeof(typename std::decay_t<decltype(values)>::value_type);
        hashes += Core::BuildArtifactStorageFileName(reinterpret_cast<const uint8_t*>(values.data()), byteCount);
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
    if (!blocks.Complete() || digest != Core::BuildArtifactStorageFileName(hashes))
        return {};
    if (!animation.empty())
    {
        scene.animationData = Animation::DeserializeModel(animation, result.error);
        if (!scene.animationData)
            return {};
    }
    result.status = ModelReadStatus::Ready;
    result.reusedDocument = true;
    return result;
}

void Save(const ModelReadRequest& request, const ModelReadResult& result, const fs::path& path, const std::string& key)
{
    const auto& doc = *result.document;
    if (!doc.scene.dependencies.empty() || !doc.scene.objectIdentities.empty())
        return;
    const auto metadata = Json::to_cbor(Metadata(result, key));
    if (metadata.size() > (64ull << 20))
        return;
    const auto temporary = path.string() + "." + Guid::New().ToString() + ".tmp";
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove(path, ec);
        }
    } cleanup{temporary};
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.write(std::string(64, '0').data(), 64);
    std::string hashes;
    const auto write = [&](const auto& values)
    {
        WriteBlock(file, values);
        const auto byteCount = values.size() * sizeof(typename std::decay_t<decltype(values)>::value_type);
        hashes += Core::BuildArtifactStorageFileName(reinterpret_cast<const uint8_t*>(values.data()), byteCount);
    };
    write(metadata);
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
    if (static_cast<uint64_t>(file.tellp()) > kMaxDocumentBytes)
        return;
    file.seekp(0);
    const auto digest = Core::BuildArtifactStorageFileName(hashes);
    file.write(digest.data(), static_cast<std::streamsize>(digest.size()));
    file.close();
    if (!Cancelled(request))
        Platform::ReplaceFileAtomically(temporary, path);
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
            Save(request, result, file, key);
        }
        catch (const std::exception& ex)
        {
            result.document->scene.diagnostics.push_back({"model-cache-write", ex.what()});
        }
    }
    return Cancelled(request) ? failCancelled() : std::move(result);
}
} // namespace NLS::ModelImport
