#include <Filesystem/IniFile.h>
#include <Platform/Process/InterprocessFileLock.h>
#include "Assets/AssetReference.h"
#include "Assets/AssetPipelineVersions.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "ModelCooker.h"
#include "Assets/LocalIdentifier.h"

#include "Engine/Assets/ModelPrefabBuilder.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Engine/Serialize/ObjectGraphArtifact.h"
#include "Rendering/Assets/MaterialConversion.h"
#include "Rendering/Assets/HlodProxyBuilder.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Assets/AnimationArtifacts.h"
#include "ModelImport/IModelParser.h"
#include "Rendering/Assets/DistanceFieldBuilder.h"
#include "Rendering/Assets/DistanceFieldBuildService.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Assets/TextureMipGenerator.h"
#include "Rendering/Assets/SceneImportPipeline.h"
#include "Rendering/Assets/StaticMeshCookBuilder.h"
#include <Assets/SerializedFile.h>
#include "Rendering/Assets/ArtifactFileReader.h"
#include "ModelImport/AssimpParser.h"
#include "Rendering/Resources/Parsers/EModelParserFlags.h"
#include "ModelData/ModelGeometry.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace NLS::Cook
{
namespace
{
using NLS::Core::ImportedAssetDB;
using NLS::Core::ArtifactManifest;
using NLS::Core::ArtifactPayload;
using NLS::Core::ArtifactRecordStatus;
using NLS::Core::ArtifactType;
using NLS::Core::AssetDependencyKind;
using NLS::Core::AssetDependencyRecord;
using NLS::Core::AssetId;
using NLS::Core::AssetMeta;
using NLS::Render::GeneratedSceneSubAsset;
using NLS::Render::ImportedScene;
using NLS::Render::ImportedSceneNamedRecord;
using NLS::Render::ImportedSceneSubAssetType;
using NLS::Render::MaterialConversionContext;
using NLS::Render::MaterialSourceModel;

using NLS::Render::SceneModelSourceFormat;
using NLS::Render::EModelParserFlags;
using NLS::Render::ParsedMeshData;

std::string ToLower(std::string value)
{
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return value;
}

MaterialSourceModel SourceModelForFormat(const SceneModelSourceFormat format)
{
    switch (format)
    {
    case SceneModelSourceFormat::Gltf: return MaterialSourceModel::GltfPbrMetallicRoughness;
    case SceneModelSourceFormat::Fbx: return MaterialSourceModel::FbxParserMaterial;
    case SceneModelSourceFormat::Obj: return MaterialSourceModel::ObjMtl;
    }
    return MaterialSourceModel::GltfPbrMetallicRoughness;
}

const NLS::Core::ArtifactDatabaseRecord* FindTextureRecord(
    const ImportedAssetDB& database,
    const AssetId& assetId,
    const std::string& targetPlatform)
{
    const NLS::Core::ArtifactDatabaseRecord* primary = nullptr;
    for (const auto* record : database.FindBySource(assetId))
    {
        if (record == nullptr ||
            record->targetPlatform != targetPlatform ||
            record->status != ArtifactRecordStatus::UpToDate ||
            record->artifactPath.empty())
        {
            continue;
        }
        if (record->primarySubAssetKey == record->subAssetKey)
            return record;
        if (primary == nullptr)
            primary = record;
    }
    return primary;
}

bool IsEmbeddedTexture(const ImportedSceneNamedRecord& texture)
{
    return texture.embedded ||
        texture.uri.empty() ||
        texture.uri.rfind("data:", 0u) == 0u;
}

std::string DecodeUriPercentEscapes(const std::string& uri)
{
    const auto hexValue = [](char c) -> std::optional<unsigned int>
    {
        if (c >= '0' && c <= '9')
            return static_cast<unsigned int>(c - '0');
        if (c >= 'a' && c <= 'f')
            return static_cast<unsigned int>(c - 'a' + 10);
        if (c >= 'A' && c <= 'F')
            return static_cast<unsigned int>(c - 'A' + 10);
        return std::nullopt;
    };

    std::string decoded;
    decoded.reserve(uri.size());
    for (size_t index = 0u; index < uri.size(); ++index)
    {
        if (uri[index] == '%' && index + 2u < uri.size())
        {
            const auto high = hexValue(uri[index + 1u]);
            const auto low = hexValue(uri[index + 2u]);
            if (high.has_value() && low.has_value())
            {
                decoded.push_back(static_cast<char>((*high << 4u) | *low));
                index += 2u;
                continue;
            }
        }

        decoded.push_back(uri[index]);
    }
    return decoded;
}

std::string EncodeModelTextureFieldForCook(std::string_view value)
{
    constexpr char kHex[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(value.size());
    for (const unsigned char byte : value)
    {
        const bool encode = byte == '%' || byte == '=' || byte == '#' || byte == ';' ||
            byte == '|' || byte == '\r' || byte == '\n' || byte >= 0x80u;
        if (!encode)
        {
            encoded.push_back(static_cast<char>(byte));
            continue;
        }
        encoded.push_back('%');
        encoded.push_back(kHex[(byte >> 4u) & 0x0fu]);
        encoded.push_back(kHex[byte & 0x0fu]);
    }
    return encoded;
}

std::optional<std::string> DecodeModelTextureFieldForCook(std::string_view value)
{
    const auto hexValue = [](char c) -> int
    {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + c - 'a';
        if (c >= 'A' && c <= 'F') return 10 + c - 'A';
        return -1;
    };
    std::string decoded;
    decoded.reserve(value.size());
    for (size_t index = 0u; index < value.size(); ++index)
    {
        if (value[index] != '%')
        {
            decoded.push_back(value[index]);
            continue;
        }
        if (index + 2u >= value.size())
            return std::nullopt;
        const int high = hexValue(value[index + 1u]);
        const int low = hexValue(value[index + 2u]);
        if (high < 0 || low < 0)
            return std::nullopt;
        decoded.push_back(static_cast<char>((high << 4) | low));
        index += 2u;
    }
    return decoded;
}

std::string MakeCookTextureStableKey(const std::string& kind, const std::string& sourceKey,
    const std::string& normalizedUri)
{
    std::string key = "mtxsrc:v1:kind=" + kind;
    const auto append = [&key](const char* name, const std::string& value)
    {
        if (value.empty())
            return;
        key.push_back(';');
        key += name;
        key.push_back('=');
        key += EncodeModelTextureFieldForCook(value);
    };
    append("source", sourceKey);
    append("uri", normalizedUri);
    return key;
}

struct CookTextureRemapTarget
{
    AssetId guid;
    std::string subAssetKey;
    std::string editorPath;
};

std::optional<std::filesystem::path> ResolveTextureSource(
    const CookOptions& options,
    const std::filesystem::path& modelSource,
    const std::string& uri)
{
    std::vector<std::filesystem::path> candidates;
    // DCC exporters percent-encode spaces and often write Windows separators
    // for external asset references; match the editor importer's decoding so
    // both paths resolve the same files.
    auto decodedUri = DecodeUriPercentEscapes(uri);
    std::replace(decodedUri.begin(), decodedUri.end(), '\\', '/');
    const std::filesystem::path uriPath(decodedUri);
    if (uriPath.is_absolute())
    {
        candidates.push_back(uriPath);
    }
    else
    {
        candidates.push_back(modelSource.parent_path() / uriPath);
        candidates.push_back(options.assetsRoot / uriPath);
        candidates.push_back(options.projectRoot / uriPath);
    }
    std::error_code error;
    for (const auto& candidate : candidates)
    {
        if (NLS::Core::FilesystemQuery::IsRegularFile(candidate).value)
            return candidate.lexically_normal();
    }
    return std::nullopt;
}

bool RecordModelInputs(const CookOptions& options, const std::filesystem::path& source,
                       const NLS::Render::ModelDocument& model, std::vector<AssetDependencyRecord>& dependencies, std::string& error)
{
    std::map<std::string, std::string> files;
    const auto projectPath = [&](const std::filesystem::path& path)
    {
        const auto relative = path.lexically_normal().lexically_relative(options.projectRoot);
        return relative.empty() || relative.has_root_path() || *relative.begin() == ".." ? std::string{} : relative.generic_string();
    };
    // A sidecar can change after the reader closes it. Publish the digest of the
    // bytes actually decoded so the publication guard can reject that race.
    for (const auto& [name, hash] : model.readInputs)
    {
        const auto relative = projectPath(name);
        if (relative.empty())
            continue;
        if (!hash.empty())
            files.emplace(relative, hash);
    }
    for (const auto& uri : model.externalFiles)
    {
        const auto resolved = ResolveTextureSource(options, source, uri);
        if (!resolved)
            continue;
        const auto relative = projectPath(*resolved);
        if (relative.empty() || files.contains(relative))
            continue;
        auto digest = Core::BuildArtifactStorageFileNameFromFile(*resolved);
        if (digest.empty())
        {
            error = "Model input could not be read: " + relative;
            return false;
        }
        files.emplace(relative, std::move(digest));
    }
    for (auto& [path, hash] : files)
        dependencies.push_back({AssetDependencyKind::SourceFileHash, path, std::move(hash)});
    return true;
}

EModelParserFlags GetModelMetadata(const std::string& path)
{
    auto metaFile = NLS::Filesystem::IniFile(path + ".meta");
    EModelParserFlags flags = EModelParserFlags::NONE;

    if (metaFile.GetOrDefault("CALC_TANGENT_SPACE", true))
        flags |= EModelParserFlags::CALC_TANGENT_SPACE;
    if (metaFile.GetOrDefault("JOIN_IDENTICAL_VERTICES", true))
        flags |= EModelParserFlags::JOIN_IDENTICAL_VERTICES;
    if (metaFile.GetOrDefault("MAKE_LEFT_HANDED", false))
        flags |= EModelParserFlags::MAKE_LEFT_HANDED;
    if (metaFile.GetOrDefault("TRIANGULATE", true))
        flags |= EModelParserFlags::TRIANGULATE;
    if (metaFile.GetOrDefault("REMOVE_COMPONENT", false))
        flags |= EModelParserFlags::REMOVE_COMPONENT;
    if (metaFile.GetOrDefault("GEN_NORMALS", false))
        flags |= EModelParserFlags::GEN_NORMALS;
    if (metaFile.GetOrDefault("GEN_SMOOTH_NORMALS", true))
        flags |= EModelParserFlags::GEN_SMOOTH_NORMALS;
    if (metaFile.GetOrDefault("SPLIT_LARGE_MESHES", false))
        flags |= EModelParserFlags::SPLIT_LARGE_MESHES;
    if (metaFile.GetOrDefault("PRE_TRANSFORM_VERTICES", false))
        flags |= EModelParserFlags::PRE_TRANSFORM_VERTICES;
    if (metaFile.GetOrDefault("LIMIT_BONE_WEIGHTS", false))
        flags |= EModelParserFlags::LIMIT_BONE_WEIGHTS;
    if (metaFile.GetOrDefault("VALIDATE_DATA_STRUCTURE", false))
        flags |= EModelParserFlags::VALIDATE_DATA_STRUCTURE;
    if (metaFile.GetOrDefault("IMPROVE_CACHE_LOCALITY", true))
        flags |= EModelParserFlags::IMPROVE_CACHE_LOCALITY;
    if (metaFile.GetOrDefault("REMOVE_REDUNDANT_MATERIALS", false))
        flags |= EModelParserFlags::REMOVE_REDUNDANT_MATERIALS;
    if (metaFile.GetOrDefault("FIX_INFACING_NORMALS", false))
        flags |= EModelParserFlags::FIX_INFACING_NORMALS;
    if (metaFile.GetOrDefault("SORT_BY_PTYPE", false))
        flags |= EModelParserFlags::SORT_BY_PTYPE;
    if (metaFile.GetOrDefault("FIND_DEGENERATES", false))
        flags |= EModelParserFlags::FIND_DEGENERATES;
    if (metaFile.GetOrDefault("FIND_INVALID_DATA", true))
        flags |= EModelParserFlags::FIND_INVALID_DATA;
    if (metaFile.GetOrDefault("GEN_UV_COORDS", true))
        flags |= EModelParserFlags::GEN_UV_COORDS;
    if (metaFile.GetOrDefault("TRANSFORM_UV_COORDS", false))
        flags |= EModelParserFlags::TRANSFORM_UV_COORDS;
    if (metaFile.GetOrDefault("FIND_INSTANCES", true))
        flags |= EModelParserFlags::FIND_INSTANCES;
    if (metaFile.GetOrDefault("OPTIMIZE_MESHES", true))
        flags |= EModelParserFlags::OPTIMIZE_MESHES;
    if (metaFile.GetOrDefault("OPTIMIZE_GRAPH", false))
        flags |= EModelParserFlags::OPTIMIZE_GRAPH;
    if (metaFile.GetOrDefault("FLIP_UVS", false))
        flags |= EModelParserFlags::FLIP_UVS;
    if (metaFile.GetOrDefault("FLIP_WINDING_ORDER", false))
        flags |= EModelParserFlags::FLIP_WINDING_ORDER;
    if (metaFile.GetOrDefault("SPLIT_BY_BONE_COUNT", false))
        flags |= EModelParserFlags::SPLIT_BY_BONE_COUNT;
    if (metaFile.GetOrDefault("DEBONE", true))
        flags |= EModelParserFlags::DEBONE;
    if (metaFile.GetOrDefault("GLOBAL_SCALE", true))
        flags |= EModelParserFlags::GLOBAL_SCALE;
    if (metaFile.GetOrDefault("EMBED_TEXTURES", false))
        flags |= EModelParserFlags::EMBED_TEXTURES;
    if (metaFile.GetOrDefault("FORCE_GEN_NORMALS", false))
        flags |= EModelParserFlags::FORCE_GEN_NORMALS;
    if (metaFile.GetOrDefault("DROP_NORMALS", false))
        flags |= EModelParserFlags::DROP_NORMALS;
    if (metaFile.GetOrDefault("GEN_BOUNDING_BOXES", false))
        flags |= EModelParserFlags::GEN_BOUNDING_BOXES;

    return flags;
}

bool AssembleMesh(const std::vector<const ParsedMeshData*>& parts, NLS::Render::MeshArtifactData& mesh)
{
    if (parts.empty() || parts.size() > 65536u)
        return false;
    size_t vertexCount = 0;
    size_t indexCount = 0;
    for (const auto* part : parts)
    {
        if (!part || part->vertices.size() > UINT32_MAX - vertexCount || part->indices.size() > UINT32_MAX - indexCount || (part->indices.empty() || part->indices.size() % 3u != 0))
            return false;
        vertexCount += part->vertices.size();
        indexCount += part->indices.size();
    }
    mesh.vertices.reserve(vertexCount);
    mesh.indices.reserve(indexCount);
    mesh.materialIndex = 0u;
    for (const auto* part : parts)
    {
        const auto offset = static_cast<uint32_t>(mesh.vertices.size());
        mesh.subMeshes.push_back({static_cast<uint32_t>(mesh.indices.size()), static_cast<uint32_t>(part->indices.size()), static_cast<uint32_t>(mesh.subMeshes.size()), part->materialIndex});
        mesh.vertices.insert(mesh.vertices.end(), part->vertices.begin(), part->vertices.end());
        for (const auto index : part->indices)
        {
            if (index >= part->vertices.size())
                return false;
            mesh.indices.push_back(offset + index);
        }
    }
    return true;
}

int Base64Value(const char character)
{
    if (character >= 'A' && character <= 'Z') return character - 'A';
    if (character >= 'a' && character <= 'z') return character - 'a' + 26;
    if (character >= '0' && character <= '9') return character - '0' + 52;
    if (character == '+') return 62;
    if (character == '/') return 63;
    return -1;
}

bool DecodeBase64(const std::string_view text, std::vector<uint8_t>& bytes)
{
    bytes.clear();
    bytes.reserve(text.size() * 3u / 4u);
    uint32_t accumulator = 0u;
    uint32_t bits = 0u;
    for (const auto character : text)
    {
        if (character == '=')
            break;
        const auto value = Base64Value(character);
        if (value < 0)
        {
            if (std::isspace(static_cast<unsigned char>(character)))
                continue;
            return false;
        }
        accumulator = (accumulator << 6u) | static_cast<uint32_t>(value);
        bits += 6u;
        if (bits >= 8u)
        {
            bits -= 8u;
            bytes.push_back(static_cast<uint8_t>((accumulator >> bits) & 0xFFu));
        }
    }
    return !bytes.empty();
}

bool DecodeEmbeddedDataUri(
    const std::string_view uri,
    std::vector<uint8_t>& bytes,
    std::string& format)
{
    if (uri.rfind("data:", 0u) != 0u)
        return false;
    const auto separator = uri.find(";base64,");
    if (separator == std::string_view::npos)
        return false;
    const auto media = uri.substr(5u, separator - 5u);
    const auto slash = media.find('/');
    format = slash == std::string_view::npos
        ? std::string(media)
        : std::string(media.substr(slash + 1u));
    return DecodeBase64(uri.substr(separator + 8u), bytes);
}

bool TextureArtifactDataHasAlpha(const NLS::Render::TextureArtifactData& artifact)
{
    if (artifact.format != NLS::Render::TextureFormat::RGBA8 || artifact.mips.empty())
        return true;

    const auto& pixels = artifact.mips.front().pixels;
    for (size_t alphaIndex = 3u; alphaIndex < pixels.size(); alphaIndex += 4u)
    {
        if (pixels[alphaIndex] != 255u)
            return true;
    }
    return false;
}

bool DecodedSourceTextureHasAlpha(const std::vector<uint8_t>& bytes)
{
    NLS::Render::TextureMipGeneratorSettings settings;
    settings.intent = NLS::Render::TextureMipIntent::Color;
    settings.colorSpace = NLS::Render::TextureArtifactColorSpace::Srgb;
    settings.format = NLS::Render::TextureFormat::RGBA8;
    settings.mipmapEnabled = false;

    const auto artifact = NLS::Render::DecodeTextureArtifactFromEncodedImage(
        bytes.data(),
        bytes.size(),
        settings,
        false);
    return artifact.has_value() && TextureArtifactDataHasAlpha(*artifact);
}

std::string EmbeddedTextureIntent(
    const ImportedScene& scene,
    const std::string& textureKey)
{
    for (const auto& material : scene.materials)
    {
        // JSON-imported scenes carry named slot keys instead of channels.
        if (!material.normalTextureKey.empty() && material.normalTextureKey == textureKey)
            return "normal";
        if ((!material.occlusionTextureKey.empty() && material.occlusionTextureKey == textureKey) ||
            (!material.metallicRoughnessTextureKey.empty() && material.metallicRoughnessTextureKey == textureKey))
        {
            return "mask";
        }
        for (const auto& channel : material.materialChannels)
        {
            if (channel.textureKey != textureKey)
                continue;
            const auto name = ToLower(channel.name);
            if (name.find("normal") != std::string::npos ||
                name.find("bump") != std::string::npos)
            {
                return "normal";
            }
            if (name.find("rough") != std::string::npos ||
                name.find("metal") != std::string::npos ||
                name.find("occlusion") != std::string::npos ||
                name.find("mask") != std::string::npos)
            {
                return "mask";
            }
        }
    }
    return "default";
}

std::optional<std::filesystem::path> CookEmbeddedTexture(
    const CookOptions& options,
    const std::filesystem::path& modelSource,
    const AssetMeta& modelMeta,
    ImportedAssetDB& database,
    const ImportedScene& scene,
    const ImportedSceneNamedRecord& texture,
    std::vector<AssetDependencyRecord>& dependencies,
    std::string& error)
{
    std::vector<uint8_t> encodedBytes = texture.embeddedBytes;
    std::string format = texture.embeddedFormat;
    if (encodedBytes.empty() && texture.uri.rfind("data:", 0u) == 0u)
    {
        if (!DecodeEmbeddedDataUri(texture.uri, encodedBytes, format))
        {
            error = "embedded texture data URI could not be decoded";
            return std::nullopt;
        }
    }
    if (encodedBytes.empty())
    {
        error = "embedded texture has no readable payload";
        return std::nullopt;
    }

    NLS::Render::TextureMipGeneratorSettings settings;
    const auto intent = EmbeddedTextureIntent(scene, texture.sourceKey);
    settings.intent = intent == "normal"
        ? NLS::Render::TextureMipIntent::Normal
        : intent == "mask"
            ? NLS::Render::TextureMipIntent::Mask
            : NLS::Render::TextureMipIntent::Color;
    settings.colorSpace = (intent == "normal" || intent == "mask")
        ? NLS::Render::TextureArtifactColorSpace::Linear
        : NLS::Render::TextureArtifactColorSpace::Srgb;
    settings.format = NLS::Render::TextureFormat::RGBA8;
    settings.mipmapEnabled = true;

    std::optional<NLS::Render::TextureArtifactData> artifact;
    if (texture.embeddedCompressed)
    {
        artifact = NLS::Render::DecodeTextureArtifactFromEncodedImage(
            encodedBytes.data(),
            encodedBytes.size(),
            settings,
            false);
    }
    else if (texture.embeddedWidth > 0u && texture.embeddedHeight > 0u)
    {
        artifact = NLS::Render::GenerateTextureMipChain(
            texture.embeddedWidth,
            texture.embeddedHeight,
            std::move(encodedBytes),
            settings);
    }
    if (!artifact.has_value())
    {
        error = "embedded texture could not be decoded (" + format + ")";
        return std::nullopt;
    }

    artifact->targetPlatform = options.target.artifactPlatform;
    artifact->encoderId = "embedded-rgba8";
    artifact->encoderVersion = 1u;
    artifact->buildIdentity =
        "embedded|" + texture.sourceKey + "|" + options.target.artifactPlatform;

    const auto textureId = AssetId(NLS::Guid::NewDeterministic(
        "embedded-texture:" + modelMeta.id.ToString() + ":" + texture.sourceKey));
    NLS::Core::ArtifactWriteRequest request;
    request.sourceAssetId = textureId;
    request.importerId = "embedded-texture";
    request.importerVersion = 2u;
    request.targetPlatform = options.target.artifactPlatform;
    request.primarySubAssetKey = "texture:main";
    request.artifacts.emplace_back(
        "texture:main",
        ArtifactType::Texture,
        "texture",
        std::filesystem::path("embedded") / (texture.name.empty() ? "texture" : texture.name),
        std::vector<uint8_t>{});
    auto& texturePayload = request.artifacts.back();
    texturePayload.payload = NLS::Render::SerializeTextureArtifactPayload(
        *artifact, &texturePayload.objects, NLS::Core::MakeLocalIdentifierInFile(textureId.GetGuid(), texturePayload.subAssetKey));
    if (texturePayload.payload.empty())
    {
        error = "embedded texture artifact serialization failed";
        return std::nullopt;
    }

    NLS::Core::ArtifactWriter writer(
        options.stagingRoot / ("Embedded-" + modelMeta.id.ToString()),
        options.artifactRoot);
    const auto result = writer.WriteAndCommit(request, nullptr);
    if (!result.committed)
    {
        error = "embedded texture artifact could not be committed";
        return std::nullopt;
    }
    const auto* primary = result.manifest.FindPrimaryArtifact();
    if (primary == nullptr || primary->artifactPath.empty())
    {
        error = "embedded texture artifact has no primary payload";
        return std::nullopt;
    }
    database.UpsertManifest(
        result.manifest,
        "Assets/Embedded/" + modelSource.stem().generic_string() + "/" + texture.sourceKey,
        ArtifactRecordStatus::UpToDate);
    Core::AddAssetReferenceDependency(dependencies, textureId, primary->subAssetKey, primary->contentHash);
    return std::filesystem::path(primary->artifactPath);
}
} // namespace

bool CookBuiltinMesh(const std::filesystem::path& source, const std::filesystem::path& destination, bool editorHelper)
{
    NLS::Render::ModelReadRequest request;
    request.source = source;
    request.purpose = NLS::Render::ModelReadPurpose::BakedMesh;
    request.flags = editorHelper ? EModelParserFlags::TRIANGULATE | EModelParserFlags::GLOBAL_SCALE : GetModelMetadata(source.string());
    request.settings.importSkeleton = false;
    request.settings.importAnimations = false;
    auto result = NLS::Render::ReadModelSource(request);
    if (!result.document || result.document->geometry.empty())
        return false;
    auto& geometry = result.document->geometry;
    std::vector<const ParsedMeshData*> parts;
    for (const auto& primitive : geometry)
    {
        if (primitive.sourceKey != geometry.front().sourceKey)
            return false;
        parts.push_back(&primitive);
    }
    NLS::Render::MeshArtifactData mesh;
    if (!AssembleMesh(parts, mesh))
        return false;
    const auto bytes = NLS::Render::SerializeMeshArtifact(mesh);
    if (bytes.empty())
        return false;
    std::error_code ec;
    std::filesystem::create_directories(destination.parent_path(), ec);
    if (ec)
        return false;
    const auto temp = destination.string() + "." + NLS::Guid::New().ToString() + ".tmp";
    try
    {
        Platform::WriteDurableFile(temp, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
        Platform::ReplaceFileAtomically(temp, destination);
        return true;
    }
    catch (const std::exception&)
    {
        std::filesystem::remove(temp, ec);
        return false;
    }
}

bool PrepareBuiltinMeshes(const std::filesystem::path& engineRoot, const std::filesystem::path& projectRoot, std::string* error)
{
    const auto fail = [&](const std::filesystem::path& path)
    {
        if (error)
            *error = "Cannot prepare built-in mesh: " + path.generic_string();
        return false;
    };
    if (engineRoot.empty() || projectRoot.empty())
        return fail(engineRoot);
    std::error_code ec;
    const auto models = engineRoot / "Models";
    const auto library = std::filesystem::path("Library") / "BuiltinArtifacts" / "Models";
    const auto bundled = engineRoot / library;
    const auto target = projectRoot / library;
    if (std::filesystem::is_directory(bundled, ec))
    {
        for (std::filesystem::recursive_directory_iterator it(bundled, ec), end; !ec && it != end; it.increment(ec))
        {
            const auto source = it->path();
            if (!it->is_regular_file(ec))
                continue;
            const auto dest = target / source.lexically_relative(bundled);
            if (dest == source)
                continue;
            std::filesystem::create_directories(dest.parent_path(), ec);
            if (ec)
                return fail(dest);
            std::filesystem::copy_file(source, dest, std::filesystem::copy_options::update_existing, ec);
            if (ec)
                return fail(dest);
        }
        if (ec)
            return fail(bundled);
    }
    ec.clear();
    if (!std::filesystem::exists(models, ec))
        return !ec || fail(models);
    bool complete = true;
    for (std::filesystem::recursive_directory_iterator it(models, ec), end; !ec && it != end; it.increment(ec))
    {
        const auto source = it->path();
        if (!it->is_regular_file(ec) || !Render::ModelFormatForPath(source))
            continue;
        const auto relative = source.lexically_relative(engineRoot);
        const auto name = Core::BuildArtifactStorageFileName("BuiltinMeshArtifact:" + relative.generic_string());
        const auto dest = target / source.lexically_relative(models).parent_path() / name;
        std::error_code status;
        if (std::filesystem::is_regular_file(dest, status))
        {
            const auto built = std::filesystem::last_write_time(dest, status);
            const auto modified = std::filesystem::last_write_time(source, status);
            const auto meta = source.string() + ".meta";
            if (!status && built >= modified && (!std::filesystem::exists(meta, status) || built >= std::filesystem::last_write_time(meta, status)) && !status)
                continue;
        }
        if (!CookBuiltinMesh(source, dest, false))
        {
            if (complete)
                fail(source);
            complete = false;
        }
    }
    return ec ? fail(models) : complete;
}

bool CookModelAsset(const Core::AssetCompileRequest& input, ModelCookOutput& output, std::string& error)
{
    const auto& source = input.source;
    const auto& meta = input.meta;
    const auto& options = input.options;
    auto& database = input.database;
    output = {};

    const auto format = NLS::Render::ModelFormatForPath(source);
    if (!format.has_value())
    {
        error = "model format is not supported by the shared cooker (gltf/glb/fbx/obj)";
        return false;
    }

    NLS::Render::ModelReadRequest request{source, meta.id, source.stem().string(), NLS::Render::ReadSceneImportSettings(meta.settings)};
    request.flags = EModelParserFlags::TRIANGULATE | EModelParserFlags::CALC_TANGENT_SPACE | EModelParserFlags::JOIN_IDENTICAL_VERTICES | EModelParserFlags::GEN_SMOOTH_NORMALS | EModelParserFlags::FIND_INVALID_DATA | EModelParserFlags::IMPROVE_CACHE_LOCALITY;
    request.cancel = options.cancel;
    request.sourceHash = input.sourceHash;
    request.importerVersion = input.importerVersion;
    if (!options.projectRoot.empty())
        request.cacheDirectory = options.projectRoot / "Library" / "ModelCache";
    auto result = NLS::Render::ReadModelSource(request);
    if (!result.document)
    {
        error = std::move(result.error);
        for (const auto& diagnostic : result.diagnostics)
            output.diagnostics.push_back({CookSeverity::Error, "external-model-importer-" + diagnostic.code, diagnostic.message, source.string()});
        output.diagnostics.push_back({CookSeverity::Error, "external-model-importer-source-parse-failed", error, source.string()});
        return false;
    }
    auto& model = *result.document;
    auto& meshes = model.geometry;
    auto& scene = model.scene;
    if (!NLS::Render::AttachAnimationSceneData(source, scene, database, options.projectRoot, options.target.artifactPlatform, error))
        return false;
    for (const auto& diagnostic : scene.diagnostics)
    {
        const auto code = diagnostic.code == "fbx-reader-fallback" ? "external-model-importer-" + diagnostic.code : diagnostic.code;
        output.diagnostics.push_back({CookSeverity::Warning, code, diagnostic.message, source.string()});
    }

    output.dependencies.insert(output.dependencies.end(),scene.dependencies.begin(),scene.dependencies.end());
    {
        std::ostringstream lodIdentity;
        lodIdentity << "lodGroup=" << scene.importSettings.lodGroup
            << "|importMeshLODs=" << (scene.importSettings.importMeshLODs ? 1u : 0u)
            << "|minLOD=" << scene.importSettings.minLOD
            << "|maxLOD=" << scene.importSettings.maxLOD
            << "|autoScreen=" << (scene.importSettings.autoComputeLODScreenSize ? 1u : 0u);
        output.dependencies.push_back({
            AssetDependencyKind::RuntimeComponentCapability,
            "static-mesh-lod-settings",
            lodIdentity.str()});
        output.dependencies.push_back({
            AssetDependencyKind::PostprocessorVersion,
            "static-mesh-lod-build-pipeline",
            "2"});
    }
    if (!RecordModelInputs(options, source, model, output.dependencies, error))
        return false;

    for (auto& material : scene.materials)
    {
        const auto findChannel = [&material](const std::string_view name)
            -> const NLS::Render::ImportedSceneMaterialChannel*
        {
            const auto lowered = ToLower(std::string(name));
            for (const auto& channel : material.materialChannels)
            {
                if (!channel.textureKey.empty() && ToLower(channel.name) == lowered)
                    return &channel;
            }
            return nullptr;
        };

        if (material.baseColorTextureKey.empty())
        {
            if (const auto* channel = findChannel("diffuse"))
                material.baseColorTextureKey = channel->textureKey;
            else if (const auto* channel = findChannel("basecolor"))
                material.baseColorTextureKey = channel->textureKey;
        }
        if (material.normalTextureKey.empty())
        {
            if (const auto* channel = findChannel("normal"))
                material.normalTextureKey = channel->textureKey;
        }
        if (material.occlusionTextureKey.empty())
        {
            if (const auto* channel = findChannel("occlusion"))
                material.occlusionTextureKey = channel->textureKey;
        }
        if (material.emissiveTextureKey.empty())
        {
            if (const auto* channel = findChannel("emissive"))
                material.emissiveTextureKey = channel->textureKey;
        }
        if (material.metallicRoughnessTextureKey.empty())
        {
            if (const auto* channel = findChannel("metallicroughness"))
                material.metallicRoughnessTextureKey = channel->textureKey;
            else
            {
                const auto* metallic = findChannel("metallic");
                const auto* roughness = findChannel("roughness");
                if (metallic != nullptr && roughness != nullptr &&
                    metallic->textureKey == roughness->textureKey)
                {
                    material.metallicRoughnessTextureKey = metallic->textureKey;
                }
            }
        }
    }

    auto previousManifest = database.BuildManifestForSource(meta.id, options.target.artifactPlatform);
    if (!previousManifest)
    {
        // A first cook for a new target can inherit the source identity history
        // already published by Editor or another target in the same ArtifactDB.
        for (const auto* record : database.FindBySource(meta.id))
            if (!previousManifest || record->targetPlatform == "editor" ||
                (previousManifest->targetPlatform != "editor" && record->targetPlatform < previousManifest->targetPlatform))
                previousManifest = database.BuildManifestForSource(meta.id, record->targetPlatform);
    }
    std::vector<std::string> originalTextureKeys;
    originalTextureKeys.reserve(scene.textures.size());
    for (const auto& image : scene.textures)
        originalTextureKeys.push_back(image.sourceKey);
    std::unordered_map<std::string, std::string> parserMeshKeys;
    NLS::Render::RecordModelGeometryFingerprints(scene, meshes);
    const auto priorDiagnosticCount = scene.diagnostics.size();
    if(!NLS::Render::StabilizeModelSubAssetIdentities(
            scene,
            previousManifest ? &*previousManifest : nullptr,
            error, &parserMeshKeys, meta.importerVersion))
        return false;
    for (size_t i = priorDiagnosticCount; i < scene.diagnostics.size(); ++i)
        output.diagnostics.push_back({CookSeverity::Warning, scene.diagnostics[i].code,
            scene.diagnostics[i].message, source.string()});
    output.objectIdentities = std::move(scene.objectIdentities);
    // Authored LOD meshes (Rock_LOD0/Rock_LOD1/...) merge into the LOD0
    // artifact when importMeshLODs is on, matching the editor importer's
    // grouping. Runs after identity stabilization so keys are stable.
    std::unordered_map<std::string, std::vector<const ParsedMeshData*>> meshesByKey;
    std::unordered_map<std::string, const ParsedMeshData*> sections;
    for (const auto& mesh : meshes)
    {
        const auto stable = parserMeshKeys.find(mesh.sourceKey);
        if (stable == parserMeshKeys.end() || mesh.primitiveIndex >= 65536u)
        {
            error = "Unresolved source primitive in " + mesh.sourceKey;
            return false;
        }
        auto& parts = meshesByKey[stable->second];
        if (parts.size() <= mesh.primitiveIndex)
            parts.resize(mesh.primitiveIndex + 1u);
        if (parts[mesh.primitiveIndex])
        {
            error = "Duplicate primitive in " + mesh.sourceKey;
            return false;
        }
        parts[mesh.primitiveIndex] = &mesh;
    }
    for (const auto& record : scene.meshes)
    {
        const auto found = meshesByKey.find(record.sourceKey);
        if (found == meshesByKey.end() || found->second.size() != (std::max)(size_t{1}, record.primitives.size()) || std::find(found->second.begin(), found->second.end(), nullptr) != found->second.end())
        {
            error = "Incomplete geometry for source mesh " + record.sourceKey;
            return false;
        }
        const auto& parts = found->second;
        for (size_t ordinal = 0; ordinal < parts.size(); ++ordinal)
            sections.emplace(NLS::Render::BuildPrimitiveMeshSourceKey(record.sourceKey, ordinal), parts[ordinal]);
        if (parts.size() == 1)
            sections.emplace(record.sourceKey, parts.front());
    }

    std::unordered_map<std::string, std::vector<NLS::Render::StaticMeshSourceModel>>
        authoredLODSourceModels;
    if (scene.importSettings.importMeshLODs)
    {
        const auto parseLODName = [](const std::string& name)
            -> std::optional<std::pair<std::string, uint32_t>>
        {
            const auto lowered = ToLower(name);
            const auto marker = lowered.rfind("_lod");
            if (marker == std::string::npos || marker == 0u || marker + 4u == lowered.size())
                return std::nullopt;
            uint32_t lodIndex = 0u;
            for (size_t index = marker + 4u; index < lowered.size(); ++index)
            {
                const char character = lowered[index];
                if (character < '0' || character > '9')
                    return std::nullopt;
                const uint32_t digit = static_cast<uint32_t>(character - '0');
                if (lodIndex > (std::numeric_limits<uint32_t>::max() - digit) / 10u)
                    return std::nullopt;
                lodIndex = lodIndex * 10u + digit;
            }
            return std::make_pair(lowered.substr(0u, marker), lodIndex);
        };

        std::map<std::string, std::map<uint32_t, const NLS::Render::ImportedSceneNamedRecord*>> lodGroups;
        for (const auto& sceneMesh : scene.meshes)
            if (const auto parsed = parseLODName(sceneMesh.name))
                lodGroups[parsed->first].emplace(parsed->second, &sceneMesh);

        std::unordered_set<std::string> consumedLODSourceKeys;
        for (const auto& [baseName, levels] : lodGroups)
        {
            const auto lod0 = levels.find(0u);
            if (lod0 == levels.end() || levels.find(1u) == levels.end())
                continue;

            std::vector<NLS::Render::StaticMeshSourceModel> sourceModels;
            sourceModels.push_back({
                NLS::Render::StaticMeshLODSourceKind::Imported,
                1.0f,
                {}});
            for (uint32_t lodIndex = 1u;; ++lodIndex)
            {
                const auto level = levels.find(lodIndex);
                if (level == levels.end())
                    break;

                NLS::Render::MeshArtifactData merged;
                const auto parts = meshesByKey.find(level->second->sourceKey);
                if (parts == meshesByKey.end() || !AssembleMesh(parts->second, merged))
                {
                    error = "invalid authored LOD geometry for '" + level->second->sourceKey + "'";
                    return false;
                }
                sourceModels.push_back({
                    NLS::Render::StaticMeshLODSourceKind::Authored,
                    std::ldexp(1.0f, -static_cast<int>(lodIndex)),
                    std::move(merged)});
                consumedLODSourceKeys.insert(level->second->sourceKey);
            }
            if (sourceModels.size() > 1u)
            {
                authoredLODSourceModels.emplace(
                    lod0->second->sourceKey,
                    std::move(sourceModels));
            }
        }

        if (!consumedLODSourceKeys.empty())
        {
            scene.meshes.erase(
                std::remove_if(
                    scene.meshes.begin(),
                    scene.meshes.end(),
                    [&consumedLODSourceKeys](const NLS::Render::ImportedSceneNamedRecord& sceneMesh)
                    {
                        return consumedLODSourceKeys.contains(sceneMesh.sourceKey);
                    }),
                scene.meshes.end());

            std::unordered_set<std::string> removedNodeKeys;
            bool removedNode = true;
            while (removedNode)
            {
                removedNode = false;
                for (const auto& node : scene.nodes)
                {
                    if (removedNodeKeys.contains(node.sourceKey))
                        continue;
                    if (consumedLODSourceKeys.contains(node.meshKey) ||
                        (!node.parentKey.empty() && removedNodeKeys.contains(node.parentKey)))
                    {
                        removedNodeKeys.insert(node.sourceKey);
                        removedNode = true;
                    }
                }
            }
            scene.nodes.erase(
                std::remove_if(
                    scene.nodes.begin(),
                    scene.nodes.end(),
                    [&removedNodeKeys](const NLS::Render::ImportedSceneNode& node)
                    {
                        return removedNodeKeys.contains(node.sourceKey);
                    }),
                scene.nodes.end());
        }
    }

    // Cluster the hierarchy once; sub-asset generation, proxy mesh build, and the
    // prefab graph all share the same plan.
    std::vector<NLS::Render::HlodProxyClusterPlan> hlodProxyPlans;
    if (scene.importSettings.generateHlodProxies)
        hlodProxyPlans = NLS::Render::BuildImportedHlodProxyClusterPlans(scene);
    const auto subAssets = NLS::Render::GenerateSceneSubAssets(scene, hlodProxyPlans);
    for(const auto& subAsset:subAssets)
    {
        auto bytes=NLS::Render::SerializeAnimationSubAsset(scene,subAsset);
        if(bytes.empty())continue;
        ArtifactPayload payload;payload.subAssetKey=subAsset.key;
        payload.artifactType=subAsset.type==ImportedSceneSubAssetType::Skeleton?ArtifactType::Skeleton:
            subAsset.type==ImportedSceneSubAssetType::Skin?ArtifactType::Skin:
            subAsset.type==ImportedSceneSubAssetType::AnimationClip?ArtifactType::AnimationClip:ArtifactType::SkeletalMesh;
        payload.loaderId=NLS::Render::ToSubAssetPrefix(subAsset.type);
        payload.displayName=subAsset.displayName;payload.relativePath=std::filesystem::path("animation")/subAsset.sourceKey;
        payload.payload=std::move(bytes);payload.dependencies=output.dependencies;output.payloads.push_back(std::move(payload));
    }

    // Resolve external textures to their already-cooked artifacts. Embedded
    // textures are decoded and published as independent texture artifacts
    // before material conversion, so material payloads only reference paths
    // that will actually ship.
    MaterialConversionContext conversion;
    {
        // Matches the editor ModelImporter's MODEL_FBX_IGNORE_TEXTURED_
        // NEUTRAL_DIFFUSE_TINT setting (default ignores the neutral tint).
        const auto setting = meta.settings.find("MODEL_FBX_IGNORE_TEXTURED_NEUTRAL_DIFFUSE_TINT");
        conversion.ignoreFbxTexturedNeutralDiffuseTint =
            setting == meta.settings.end() || setting->second != "false";
    }
    const auto textureSettingBool = [&meta](const char* key, bool fallback)
    {
        const auto found = meta.settings.find(key);
        if (found == meta.settings.end())
            return fallback;
        return found->second != "false" && found->second != "0";
    };
    const bool textureUseExternal = textureSettingBool("MODEL_TEXTURE_USE_EXTERNAL_TEXTURES", true);
    const bool textureSearchByName = textureSettingBool("MODEL_TEXTURE_SEARCH_BY_NAME", true);
    const bool textureAutoImportMissing = textureSettingBool("MODEL_TEXTURE_AUTO_IMPORT_MISSING", true);
    // Project texture name index, built lazily once per cook.
    struct TextureNameCandidate
    {
        std::filesystem::path sourcePath;
        std::string editorPath;
        AssetId guid;
    };
    std::optional<std::unordered_map<std::string, std::vector<TextureNameCandidate>>>
        textureCandidatesByLowerStem;
    const auto buildTextureCandidates = [&]() -> const std::unordered_map<std::string, std::vector<TextureNameCandidate>>&
    {
        if (!textureCandidatesByLowerStem.has_value())
        {
            textureCandidatesByLowerStem.emplace();
            std::error_code walkError;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(
                     options.assetsRoot, std::filesystem::directory_options::skip_permission_denied, walkError))
            {
                if (walkError)
                    break;
                if (!entry.is_regular_file())
                    continue;
                const auto extension = ToLower(entry.path().extension().generic_string());
                if (extension != ".png" && extension != ".jpg" && extension != ".jpeg" &&
                    extension != ".bmp" && extension != ".tga" && extension != ".hdr" && extension != ".exr")
                {
                    continue;
                }
                const auto metaPath = NLS::Core::GetAssetMetaPath(entry.path());
                const auto candidateMeta = AssetMeta::Load(metaPath);
                if (!candidateMeta.has_value() || !candidateMeta->id.IsValid())
                    continue;
                TextureNameCandidate candidate;
                candidate.sourcePath = entry.path();
                candidate.editorPath = entry.path().lexically_relative(options.projectRoot).generic_string();
                candidate.guid = candidateMeta->id;
                (*textureCandidatesByLowerStem)[ToLower(entry.path().stem().string())].push_back(
                    std::move(candidate));
            }
            for (auto& [stemKey, candidates] : *textureCandidatesByLowerStem)
            {
                std::sort(candidates.begin(), candidates.end(),
                    [](const TextureNameCandidate& lhs, const TextureNameCandidate& rhs)
                    {
                        if (lhs.editorPath != rhs.editorPath)
                            return lhs.editorPath < rhs.editorPath;
                        return lhs.guid.ToString() < rhs.guid.ToString();
                    });
            }
        }
        return *textureCandidatesByLowerStem;
    };

    std::unordered_map<std::string, CookTextureRemapTarget> textureRemaps;
    for (const auto& [settingKey, settingValue] : meta.settings)
    {
        constexpr std::string_view kRemapPrefix = "MODEL_TEXTURE_REMAP.";
        if (!settingKey.starts_with(kRemapPrefix))
            continue;
        const auto malformed = [&]()
        {
            output.diagnostics.push_back({
                CookSeverity::Warning,
                "model-texture-remap-malformed",
                "Model texture remap setting " + settingKey + " is malformed and was ignored.",
                source.string()});
        };
        const auto stableKey = DecodeModelTextureFieldForCook(
            std::string_view(settingKey).substr(kRemapPrefix.size()));
        if (!stableKey.has_value() || !stableKey->starts_with("mtxsrc:v1"))
        {
            malformed();
            continue;
        }
        const auto separator = settingValue.find('#');
        const auto secondSeparator = separator == std::string::npos
            ? std::string::npos
            : settingValue.find('#', separator + 1u);
        if (separator == std::string::npos)
        {
            malformed();
            continue;
        }
        const auto guidText = DecodeModelTextureFieldForCook(
            std::string_view(settingValue).substr(0u, separator));
        const auto subAssetKey = DecodeModelTextureFieldForCook(std::string_view(settingValue).substr(
            separator + 1u,
            secondSeparator == std::string::npos ? std::string_view::npos : secondSeparator - separator - 1u));
        const auto editorPath = secondSeparator == std::string::npos
            ? std::optional<std::string>{}
            : DecodeModelTextureFieldForCook(std::string_view(settingValue).substr(secondSeparator + 1u));
        const auto guid = guidText.has_value() ? NLS::Guid::TryParse(*guidText) : std::nullopt;
        if (!guidText.has_value() || !subAssetKey.has_value() ||
            (secondSeparator != std::string::npos && !editorPath.has_value()) ||
            !guid.has_value() || !guid->IsValid())
        {
            malformed();
            continue;
        }
        textureRemaps.emplace(*stableKey, CookTextureRemapTarget{
            AssetId(*guid),
            *subAssetKey,
            editorPath.has_value() ? *editorPath : std::string{}});
    }

    const auto textureTargetPlatform = Core::ResolveArtifactTargetPlatform(Core::AssetType::Texture, options.target.artifactPlatform);
    for (size_t textureIndex = 0u; textureIndex < scene.textures.size(); ++textureIndex)
    {
        const auto& texture = scene.textures[textureIndex];
        // An explicit inspector remap wins over source-path resolution.
        if (!textureRemaps.empty())
        {
            std::string normalizedUri;
            if (!IsEmbeddedTexture(texture))
            {
                const auto resolved = ResolveTextureSource(options, source, texture.uri);
                const auto uriPath = resolved.has_value()
                    ? *resolved
                    : (source.parent_path() / std::filesystem::path(DecodeUriPercentEscapes(texture.uri)))
                        .lexically_normal();
                const auto relative = uriPath.lexically_relative(options.projectRoot);
                if (!relative.empty() && !relative.has_root_path() && *relative.begin() != "..")
                    normalizedUri = relative.generic_string();
            }
            const auto& originalSourceKey = originalTextureKeys.at(textureIndex);
            const auto stableKey = MakeCookTextureStableKey(
                IsEmbeddedTexture(texture) ? "EmbeddedData" : "ExternalFile",
                originalSourceKey,
                normalizedUri);
            const auto remapIt = textureRemaps.find(stableKey);
            if (remapIt != textureRemaps.end())
            {
                const auto& remap = remapIt->second;
                const auto* targetRecord = FindTextureRecord(database, remap.guid, textureTargetPlatform);
                if (targetRecord == nullptr && !remap.editorPath.empty())
                {
                    auto targetSource = options.projectRoot / remap.editorPath;
                    if (!std::filesystem::is_regular_file(targetSource))
                    {
                        // The target may have moved since the remap was
                        // stored; locate it by GUID sidecar under the assets root.
                        std::error_code walkError;
                        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                                 options.assetsRoot, std::filesystem::directory_options::skip_permission_denied, walkError))
                        {
                            if (walkError)
                                break;
                            if (!entry.is_regular_file() || entry.path().extension() != ".meta")
                                continue;
                            std::ifstream metaInput(entry.path());
                            std::string line;
                            bool matches = false;
                            while (std::getline(metaInput, line))
                            {
                                if (line.starts_with("GUID=") &&
                                    line.substr(5u) == remap.guid.ToString())
                                {
                                    matches = true;
                                    break;
                                }
                            }
                            if (matches)
                            {
                                targetSource = entry.path().parent_path() / entry.path().stem();
                                break;
                            }
                        }
                    }
                    if (std::filesystem::is_regular_file(targetSource))
                    {
                        if (const auto targetMeta = AssetMeta::Load(
                                NLS::Core::GetAssetMetaPath(targetSource)))
                        {
                            auto targetOptions = options;
                            targetOptions.target.artifactPlatform = textureTargetPlatform;
                            const auto targetSummary = AssetCompiler::CookAsset(
                                targetOptions, targetSource, *targetMeta, database, true);
                            if (targetSummary.Succeeded())
                                targetRecord = FindTextureRecord(database, remap.guid, textureTargetPlatform);
                        }
                    }
                }
                if (targetRecord != nullptr)
                {
                    conversion.importedTextureArtifactPaths[texture.sourceKey] = targetRecord->artifactPath;
                    Core::AddAssetReferenceDependency(
                        output.dependencies, remap.guid, remap.subAssetKey, targetRecord->contentHash);
                    // Record the target's actual editor path (the stored
                    // setting path may be stale after a move).
                    const auto mappingPath = !targetRecord->sourcePath.empty()
                        ? targetRecord->sourcePath
                        : remap.editorPath;
                    if (!mappingPath.empty())
                    {
                        output.dependencies.push_back({AssetDependencyKind::PathToGuidMapping,
                            mappingPath, remap.guid.ToString()});
                    }
                    continue;
                }
                output.diagnostics.push_back({
                    CookSeverity::Warning,
                    "cook-model-texture-remap-invalid-target",
                    "Texture remap target " + remap.editorPath + " is missing or invalid; falling back to the source texture.",
                    texture.uri});
            }
        }

        if (IsEmbeddedTexture(texture))
        {
            std::string embeddedError;
            const auto cookedPath = CookEmbeddedTexture(
                options,
                source,
                meta,
                database,
                scene,
                texture,
                output.dependencies,
                embeddedError);
            if (cookedPath.has_value())
            {
                conversion.importedTextureArtifactPaths[texture.sourceKey] = *cookedPath;
            }
            else
            {
                conversion.deferredTextureSourceKeys.insert(texture.sourceKey);
                output.diagnostics.push_back({
                    CookSeverity::Warning,
                    "cook-model-embedded-texture",
                    "An embedded model texture could not be cooked: " + embeddedError,
                    texture.sourceKey});
            }
            continue;
        }

        // Name-based resolution: an imported project texture matching the
        // glTF image name wins over the (possibly stale) source URI.
        if (textureUseExternal && textureSearchByName && !texture.name.empty())
        {
            const auto& candidatesByStem = buildTextureCandidates();
            const auto queryStem = ToLower(std::filesystem::path(texture.name).stem().string());
            const auto foundCandidates = candidatesByStem.find(queryStem);
            if (foundCandidates != candidatesByStem.end() && !foundCandidates->second.empty())
            {
                struct NamedCandidateRecord
                {
                    const TextureNameCandidate* candidate;
                    const NLS::Core::ArtifactDatabaseRecord* record;
                    bool imported;
                };
                std::vector<NamedCandidateRecord> namedRecords;
                for (const auto& candidate : foundCandidates->second)
                {
                    const auto* record = FindTextureRecord(database, candidate.guid, textureTargetPlatform);
                    bool imported = record != nullptr;
                    if (record == nullptr && textureAutoImportMissing)
                    {
                        if (const auto candidateMeta = AssetMeta::Load(
                                NLS::Core::GetAssetMetaPath(candidate.sourcePath)))
                        {
                            auto targetOptions = options;
                            targetOptions.target.artifactPlatform = textureTargetPlatform;
                            const auto cookSummary = AssetCompiler::CookAsset(
                                targetOptions, candidate.sourcePath, *candidateMeta, database, true);
                            if (cookSummary.Succeeded())
                            {
                                record = FindTextureRecord(database, candidate.guid, textureTargetPlatform);
                                imported = record != nullptr;
                            }
                        }
                    }
                    namedRecords.push_back({&candidate, record, imported});
                }

                const NamedCandidateRecord* chosen = nullptr;
                for (const auto& named : namedRecords)
                {
                    if (named.record != nullptr)
                    {
                        chosen = &named;
                        break;
                    }
                }
                if (chosen != nullptr)
                {
                    std::string fingerprint;
                    for (const auto& named : namedRecords)
                    {
                        if (!fingerprint.empty())
                            fingerprint.push_back(';');
                        const auto& candidate = *named.candidate;
                        fingerprint += "0|";
                        fingerprint += EncodeModelTextureFieldForCook(candidate.editorPath);
                        fingerprint.push_back('|');
                        fingerprint += EncodeModelTextureFieldForCook(candidate.guid.ToString());
                        fingerprint += "|texture|";
                        fingerprint += named.imported ? "imported" : "unimported";
                        fingerprint += "|case-sensitive|";
                        fingerprint += EncodeModelTextureFieldForCook(
                            ToLower(std::filesystem::path(candidate.editorPath).filename().generic_string()));
                        fingerprint += "|texture:main|";
                        fingerprint += EncodeModelTextureFieldForCook(
                            named.record != nullptr ? named.record->contentHash : std::string{});
                    }
                    output.dependencies.push_back({AssetDependencyKind::PathToGuidMapping,
                        "project|" + texture.name + "|name-search", fingerprint});
                    conversion.importedTextureArtifactPaths[texture.sourceKey] =
                        chosen->record->artifactPath;
                    Core::AddAssetReferenceDependency(
                        output.dependencies, chosen->candidate->guid, "texture:main",
                        chosen->record->contentHash);
                    continue;
                }
            }
        }

        const auto textureSource = ResolveTextureSource(options, source, texture.uri);
        if (!textureSource.has_value())
        {
            conversion.deferredTextureSourceKeys.insert(texture.sourceKey);
            output.diagnostics.push_back({
                CookSeverity::Warning,
                "cook-model-texture-missing",
                "A model texture could not be resolved; the material will omit that slot.",
                texture.uri});
            continue;
        }

        const auto textureMeta = AssetMeta::Load(
            NLS::Core::GetAssetMetaPath(*textureSource));
        if (!textureMeta.has_value() || !textureMeta->id.IsValid())
        {
            conversion.deferredTextureSourceKeys.insert(texture.sourceKey);
            output.diagnostics.push_back({
                CookSeverity::Warning,
                "cook-model-texture-meta",
                "A model texture has no valid .meta sidecar; the material will omit that slot.",
                textureSource->string()});
            continue;
        }

        const auto* record = FindTextureRecord(
            database,
            textureMeta->id,
            textureTargetPlatform);
        if (record == nullptr)
        {
            // A direct Editor import may start from the model while its external
            // texture has never been cooked. Reuse the same compiler entry point
            // so the dependency closure becomes publishable in one transaction.
            std::string textureError;
            auto textureOptions = options;
            textureOptions.target.artifactPlatform = textureTargetPlatform;
            const auto textureSummary = AssetCompiler::CookAsset(
                textureOptions,
                *textureSource,
                *textureMeta,
                database,
                true);
            if (textureSummary.Succeeded())
            {
                record = FindTextureRecord(
                    database,
                    textureMeta->id,
                    textureTargetPlatform);
            }
            else
            {
                for (const auto& diagnostic : textureSummary.diagnostics)
                    output.diagnostics.push_back(diagnostic);
                textureError = "Texture dependency cook failed for " + textureSource->generic_string();
            }
            if (record == nullptr && !textureError.empty())
                output.diagnostics.push_back({CookSeverity::Warning, "cook-model-texture-dependency", textureError,
                    textureSource->string()});
        }
        if (record == nullptr)
        {
            conversion.deferredTextureSourceKeys.insert(texture.sourceKey);
            output.diagnostics.push_back({
                CookSeverity::Warning,
                "cook-model-texture-not-cooked",
                "A model texture has no up-to-date cooked artifact; the material will omit that slot.",
                textureSource->string()});
            continue;
        }

        // A project texture cooked with the wrong color space for its slot
        // (e.g. an sRGB normal map) must not be referenced as-is; cook a
        // model-local copy from the source bytes instead.
        {
            const auto intent = EmbeddedTextureIntent(scene, texture.sourceKey);
            const auto expectedColorSpace = (intent == "normal" || intent == "mask")
                ? NLS::Render::TextureArtifactColorSpace::Linear
                : NLS::Render::TextureArtifactColorSpace::Srgb;
            std::filesystem::path artifactFilePath(record->artifactPath);
            if (!artifactFilePath.is_absolute())
            {
                const auto projectRelative = options.projectRoot / artifactFilePath;
                artifactFilePath = std::filesystem::is_regular_file(projectRelative)
                    ? projectRelative
                    : options.artifactRoot / artifactFilePath;
            }
            if (const auto preview = NLS::Render::ReadTextureArtifactHeaderPreview(artifactFilePath);
                preview.has_value() && preview->colorSpace != expectedColorSpace)
            {
                output.diagnostics.push_back({
                    CookSeverity::Warning,
                    "cook-model-texture-color-space-mismatch",
                    std::string("Model texture color space mismatch for slot intent '") + intent +
                        "': expected " + (expectedColorSpace == NLS::Render::TextureArtifactColorSpace::Linear ? "Linear" : "sRGB") +
                        ", found " + (preview->colorSpace == NLS::Render::TextureArtifactColorSpace::Linear ? "Linear" : "sRGB") +
                        "; cooking a model-local copy from the source texture.",
                    texture.uri});

                std::ifstream sourceInput(*textureSource, std::ios::binary);
                NLS::Render::ImportedSceneNamedRecord fallback = texture;
                fallback.embeddedBytes.assign(
                    std::istreambuf_iterator<char>(sourceInput), std::istreambuf_iterator<char>());
                fallback.embeddedCompressed = true;
                const auto extension = textureSource->extension().string();
                fallback.embeddedFormat = extension.size() > 1u ? extension.substr(1u) : extension;

                std::string fallbackError;
                const auto cookedPath = CookEmbeddedTexture(
                    options, source, meta, database, scene, fallback, output.dependencies, fallbackError);
                if (cookedPath.has_value())
                {
                    conversion.importedTextureArtifactPaths[texture.sourceKey] = *cookedPath;
                }
                else
                {
                    conversion.deferredTextureSourceKeys.insert(texture.sourceKey);
                    output.diagnostics.push_back({
                        CookSeverity::Warning,
                        "cook-model-texture-color-space-fallback-failed",
                        "Model-local texture fallback failed: " + fallbackError,
                        texture.uri});
                }
                continue;
            }
        }

        conversion.importedTextureArtifactPaths[texture.sourceKey] = record->artifactPath;
        Core::AddAssetReferenceDependency(
            output.dependencies, record->sourceAssetId, record->subAssetKey, record->contentHash);
        const auto logicalPath = textureSource->lexically_relative(options.projectRoot);
        if (!logicalPath.empty() && !logicalPath.has_root_path() && *logicalPath.begin() != "..")
        {
            output.dependencies.push_back({AssetDependencyKind::PathToGuidMapping,
                logicalPath.generic_string(), textureMeta->id.ToString()});
        }
    }
    if (!scene.materials.empty())
    {
        constexpr std::string_view defaultShaderPath =
            "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader";
        const auto shaderGuid = ResolveEngineAssetGuid(options, defaultShaderPath);
        if (!shaderGuid)
        {
            error = "The StandardPBR shader override has no valid asset metadata";
            return false;
        }
        const auto shaderId = AssetId(*shaderGuid);
        Core::AddAssetReferenceDependency(output.dependencies, shaderId, "shader:StandardPBR");
        output.dependencies.push_back({AssetDependencyKind::PathToGuidMapping,
            std::string(defaultShaderPath), shaderId.ToString()});
    }

    // FBX decal materials infer Blend/Decal surface mode from base-color
    // alpha evidence; gather it from the decoded source textures.
    for (const auto& material : scene.materials)
    {
        if (!NLS::Render::MaterialIdentitySuggestsDecal(
                material.name,
                "material:" + (material.sourceKey.empty() ? material.name : material.sourceKey)))
        {
            continue;
        }

        std::string diffuseTextureKey = material.baseColorTextureKey;
        bool hasOpacityChannel = false;
        for (const auto& channel : material.materialChannels)
        {
            const auto channelName = ToLower(channel.name);
            if (channelName.find("opacity") != std::string::npos && !channel.textureKey.empty())
                hasOpacityChannel = true;
            if (diffuseTextureKey.empty() &&
                channelName.find("diffuse") != std::string::npos)
            {
                diffuseTextureKey = channel.textureKey;
            }
        }
        if (hasOpacityChannel || diffuseTextureKey.empty() ||
            conversion.sourceTextureAlphaEvidence.contains(diffuseTextureKey))
        {
            continue;
        }

        std::vector<uint8_t> sourceBytes;
        const auto textureRecord = std::find_if(
            scene.textures.begin(),
            scene.textures.end(),
            [&diffuseTextureKey](const NLS::Render::ImportedSceneNamedRecord& texture)
            {
                return texture.sourceKey == diffuseTextureKey;
            });
        if (textureRecord != scene.textures.end())
        {
            sourceBytes = textureRecord->embeddedBytes;
            if (sourceBytes.empty() && textureRecord->uri.rfind("data:", 0u) == 0u)
            {
                std::string dataUriFormat;
                DecodeEmbeddedDataUri(textureRecord->uri, sourceBytes, dataUriFormat);
            }
            if (sourceBytes.empty() && !textureRecord->uri.empty())
            {
                if (const auto resolved = ResolveTextureSource(options, source, textureRecord->uri))
                {
                    std::ifstream input(*resolved, std::ios::binary);
                    sourceBytes.assign(
                        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
                }
            }
        }
        conversion.sourceTextureAlphaEvidence.emplace(
            diffuseTextureKey,
            DecodedSourceTextureHasAlpha(sourceBytes));
    }

    // Materials first: the prefab graph references their sub-asset keys.
    {
        std::vector<NLS::Render::ConvertedMaterialArtifact> convertedMaterials;
        convertedMaterials.reserve(scene.materials.size());
        for (const auto& material : scene.materials)
        {
            convertedMaterials.push_back(NLS::Render::ConvertImportedSceneMaterial(
                scene,
                material,
                SourceModelForFormat(*format),
                conversion));
        }
        std::vector<ArtifactPayload> materialPayloads;
        if (!NLS::Render::BuildMaterialArtifactPayloads(convertedMaterials, meta.id, materialPayloads, error))
            return false;
        for (auto& payload : materialPayloads)
        {
            if (payload.payload.empty())
                continue;
            payload.dependencies = output.dependencies;
            output.payloads.push_back(std::move(payload));
        }
    }

    std::map<std::string,NLS::Render::MeshArtifactData> distanceFieldMeshes;
    const auto fieldSettings=NLS::Render::ReadDistanceFieldBuildSettings(meta.settings,options.projectRoot);
    for (const auto& subAsset : subAssets)
    {
        if (subAsset.type != ImportedSceneSubAssetType::Mesh)
            continue;

        NLS::Render::MeshArtifactData mesh;
        const auto parts = meshesByKey.find(subAsset.sourceKey);
        const auto section = sections.find(subAsset.sourceKey);
        const auto* single = parts == meshesByKey.end() && section != sections.end() ? section->second : nullptr;
        if (!(single ? AssembleMesh({single}, mesh) : parts != meshesByKey.end() && AssembleMesh(parts->second, mesh)))
        {
            error = "the model mesh sub-asset '" + subAsset.key + "' has missing or invalid geometry";
            return false;
        }
        std::vector<uint8_t> bytes;
        if (!mesh.vertices.empty() && !mesh.indices.empty())
        {
            // Build formal LODs like the editor importer: the shared builder
            // expands the LOD group preset into a multi-resource bundle.
            NLS::Render::StaticMeshSourceAsset lodSource;
            lodSource.lodGroup = scene.importSettings.lodGroup;
            lodSource.minLOD = scene.importSettings.minLOD;
            lodSource.maxLOD = scene.importSettings.maxLOD;
            lodSource.autoComputeLODScreenSize = scene.importSettings.autoComputeLODScreenSize;
            if (const auto authored = authoredLODSourceModels.find(subAsset.sourceKey);
                authored != authoredLODSourceModels.end())
            {
                lodSource.sourceModels = authored->second;
            }
            else
            {
                lodSource.sourceModels.push_back({
                    NLS::Render::StaticMeshLODSourceKind::Imported,
                    1.0f,
                    {}});
            }
            NLS::Render::StaticMeshCookRequest lod;
            lod.sourceAsset = std::move(lodSource);
            lod.importedLOD0 = std::move(mesh);
            lod.sourceAssetIdentity = meta.id.ToString() + "/" + subAsset.key;
            lod.targetPlatform = options.target.artifactPlatform;
            lod.importerId = meta.importerId;
            lod.importerVersion = input.importerVersion;
            lod.postprocessorVersion = 2u;
            // The geometry digest covers the vertex streams, indices and source/material slots.
            // A texture or animation edit must not invalidate unchanged geometry.
            lod.requireOutputFile = false;
            if (!request.cacheDirectory.empty())
                lod.outputPath = request.cacheDirectory / "LOD" / Core::BuildArtifactStorageFileName(lod.sourceAssetIdentity + "/" + lod.targetPlatform);
            auto cooked = NLS::Render::BuildStaticMeshCookArtifact(lod);
            if (!cooked.success)
            {
                error = "static mesh LOD build failed for '" + subAsset.key + "'";
                if (!cooked.diagnostics.empty())
                    error += ": " + cooked.diagnostics.front();
                return false;
            }
            for (const auto& diagnostic : cooked.diagnostics)
                output.diagnostics.push_back({CookSeverity::Warning, diagnostic, subAsset.key, source.string()});
            const auto container = Core::ReadSerializedFileView(cooked.artifactBytes, ArtifactType::Mesh, 3u, Core::SerializedFilePayloadValidation::VerifyHash);
            if (!container)
            {
                error = "Invalid static mesh cook payload for " + subAsset.key;
                return false;
            }
            bytes.assign(container->payloadData, container->payloadData + container->payloadSize);
            mesh = std::move(cooked.cookedLOD0);
        }
        else
        {
            bytes = NLS::Render::SerializeMeshArtifactPayload(mesh);
        }
        if (bytes.empty())
        {
            error = "mesh artifact serialization failed for '" + subAsset.key + "'";
            return false;
        }

        ArtifactPayload payload;
        payload.subAssetKey = subAsset.key;
        payload.artifactType = ArtifactType::Mesh;
        payload.loaderId = "mesh";
        payload.displayName = subAsset.displayName;
        payload.relativePath = std::filesystem::path("meshes") / subAsset.sourceKey;
        payload.payload = std::move(bytes);
        output.payloads.push_back(std::move(payload));
        distanceFieldMeshes.emplace(subAsset.key,std::move(mesh));
    }

    // HLOD proxy sub-assets. Building them here keeps packaged builds consistent
    // with the editor importer: `hlod-proxy:` artifacts exist before the prefab
    // graph is built, so the prefab can reference them.
    if (scene.importSettings.generateHlodProxies)
    {
        const auto resolveMesh = [&](const std::string& meshKey)
            -> std::optional<NLS::Render::MeshArtifactData>
        {
            const auto section = sections.find(meshKey);
            if (section == sections.end())
                return std::nullopt;
            const auto* parsed = section->second;
            NLS::Render::MeshArtifactData mesh;
            mesh.vertices = parsed->vertices;
            mesh.indices = parsed->indices;
            mesh.materialIndex = parsed->materialIndex;
            return mesh;
        };

        const auto proxyResults = NLS::Render::BuildHlodProxyArtifacts(
            scene,
            hlodProxyPlans,
            resolveMesh);
        for (const auto& proxyResult : proxyResults)
        {
            if (!proxyResult.success)
                continue;
            auto bytes = NLS::Render::SerializeMeshArtifactPayload(proxyResult.mesh);
            if (bytes.empty())
                continue;

            const auto key = NLS::Render::BuildHlodProxySubAssetKey(
                proxyResult.plan.clusterKey);
            ArtifactPayload payload;
            payload.subAssetKey = key;
            payload.artifactType = ArtifactType::Mesh;
            payload.loaderId = "hlod-proxy";
            payload.displayName = "HLOD Proxy " + proxyResult.plan.clusterKey;
            payload.relativePath = std::filesystem::path("hlod") / key;
            payload.payload = std::move(bytes);
            output.payloads.push_back(std::move(payload));

            // Carry the derived activation threshold into the plan so the prefab
            // graph writes it into cluster metadata.
            for (auto& plan : hlodProxyPlans)
            {
                if (plan.clusterKey == proxyResult.plan.clusterKey)
                {
                    plan.activationScreenRelativeSize = proxyResult.activationScreenRelativeSize;
                    plan.pixelError = proxyResult.pixelError;
                    break;
                }
            }
        }
    }

    std::vector<std::string> distanceFieldDiagnostics;
    NLS::Render::DistanceFieldModelBuildOptions fieldOptions;
    fieldOptions.kernel.cacheRoot=options.projectRoot/"Library/DistanceFieldCache";
    if(!NLS::Render::AppendDistanceFieldModelPayloads(scene,distanceFieldMeshes,
        fieldSettings,output.payloads,distanceFieldDiagnostics,options.cancel,nullptr,&fieldOptions))
    {
        error=distanceFieldDiagnostics.empty()?"Distance field build failed":distanceFieldDiagnostics.back();
        return false;
    }
    for(auto& diagnostic:distanceFieldDiagnostics)
        output.diagnostics.push_back({CookSeverity::Warning,"mesh-distance-field-quality",std::move(diagnostic),source.string()});

    // Prefab graph references the mesh/material sub-assets.
    const auto prefabKey = "prefab:" + scene.sceneKey;
    output.primarySubAssetKey = prefabKey;

    ArtifactManifest provisional;
    provisional.sourceAssetId = meta.id;
    provisional.importerId = meta.importerId;
    provisional.importerVersion = meta.importerVersion;
    provisional.targetPlatform = options.target.artifactPlatform;
    provisional.primarySubAssetKey = prefabKey;
    for (const auto& payload : output.payloads)
    {
        NLS::Core::ImportedArtifact imported;
        imported.sourceAssetId = meta.id;
        imported.subAssetKey = payload.subAssetKey;
        imported.artifactType = payload.artifactType;
        imported.loaderId = payload.loaderId;
        imported.targetPlatform = options.target.artifactPlatform;
        imported.artifactPath = "pending/" + payload.subAssetKey;
        imported.displayName = payload.displayName;
        provisional.subAssets.push_back(std::move(imported));
    }
    {
        NLS::Core::ImportedArtifact prefabPlaceholder;
        prefabPlaceholder.sourceAssetId = meta.id;
        prefabPlaceholder.subAssetKey = prefabKey;
        prefabPlaceholder.artifactType = ArtifactType::Prefab;
        prefabPlaceholder.loaderId = "prefab";
        prefabPlaceholder.targetPlatform = options.target.artifactPlatform;
        prefabPlaceholder.artifactPath = "pending/" + prefabKey;
        provisional.subAssets.push_back(std::move(prefabPlaceholder));
    }

    auto prefab = NLS::Engine::BuildGeneratedModelPrefab(scene, subAssets, provisional, hlodProxyPlans);
    if (prefab.diagnostics.HasErrors())
    {
        error = "generated model prefab validation failed";
        return false;
    }

    ArtifactPayload prefabPayload;
    prefabPayload.subAssetKey = prefabKey;
    prefabPayload.artifactType = ArtifactType::Prefab;
    prefabPayload.loaderId = "prefab";
    prefabPayload.displayName = source.stem().generic_string();
    prefabPayload.relativePath = std::filesystem::path("prefabs") / prefabKey;
    if (!NLS::Engine::WriteObjectGraphArtifact(prefab.artifact.graph, prefabPayload, error))
        return false;
    prefabPayload.dependencies = output.dependencies;
    prefab.artifact.graph.VisitAssetReferences(
        [&](const NLS::Engine::ObjectIdentifier& reference, const NLS::Engine::ObjectRecord*,
            std::string_view, std::string_view)
        {
            if (reference.IsAsset())
                Core::AddAssetReferenceDependency(prefabPayload.dependencies, Core::AssetId(reference.guid),
                    NLS::Engine::ExtractPrefabAssetReferenceSubAssetKeyHint(reference.filePath), {},
                    reference.localIdentifierInFile);
        },
        [&](const Core::AssetReference& reference)
        {
            const auto guid = NLS::Guid::TryParse(reference.guid);
            if (guid && guid->IsValid())
                Core::AddAssetReferenceDependency(prefabPayload.dependencies, Core::AssetId(*guid),
                    reference.subAssetKey, {}, reference.localId);
        });
    auto proofArtifact = prefab.artifact;
    const auto serializedPayloadValidationFingerprint =
        NLS::Engine::BuildPrefabArtifactValidationFingerprint(proofArtifact);
    if (proofArtifact.Validate(serializedPayloadValidationFingerprint).HasErrors())
    {
        error = "generated model prefab validation proof could not validate the serialized graph";
        return false;
    }
    proofArtifact.resolvedAssets = NLS::Engine::BuildPrefabValidationResolvedAssetsFromManifest(provisional);
    const auto validationFingerprint =
        NLS::Engine::BuildPrefabArtifactValidationFingerprint(proofArtifact);
    prefabPayload.dependencies.push_back({
        AssetDependencyKind::PrefabValidation,
        prefabKey,
        std::to_string(validationFingerprint)});
    output.payloads.push_back(std::move(prefabPayload));

    return true;
}
bool CookModelDistanceFields(const CookOptions& options,const AssetMeta& meta,
    const ArtifactManifest& previous,ModelCookOutput& output,std::string& error)
{
    namespace df = NLS::Render;
    output={};output.incremental=true;output.primarySubAssetKey=previous.primarySubAssetKey;
    const auto resolve=[&](const NLS::Core::ImportedArtifact& artifact)
    {
        auto path=std::filesystem::path(artifact.artifactPath);if(path.is_absolute())return path;
        if(path.generic_string().starts_with("Library/Artifacts/"))return options.artifactRoot/path.lexically_relative("Library/Artifacts");
        return options.projectRoot/path;
    };
    const auto read=[&](const NLS::Core::ImportedArtifact& artifact)
    {std::vector<uint8_t> bytes;NLS::Render::ReadArtifactFileBytes(resolve(artifact),bytes,nullptr);return bytes;};
    const auto* entry=previous.FindSubAsset(df::DistanceFieldSourceKey);
    const auto source=entry?df::DeserializeDistanceFieldSource(read(*entry)):std::nullopt;
    if(!source){error="The cooked model has no reusable distance field build input";return false;}
    const auto settings=df::ReadDistanceFieldBuildSettings(meta.settings,options.projectRoot);
    if(!settings.Enabled())
    {
        for(const auto& artifact:previous.subAssets)if(artifact.artifactType==ArtifactType::MeshDistanceField)output.removedSubAssets.push_back(artifact.subAssetKey);
        return true;
    }
    df::DistanceFieldModelBuildOptions request;request.previousManifest=&previous;
    request.kernel.cacheRoot=options.projectRoot/"Library/DistanceFieldCache";
    request.readArtifact=read;
    request.artifactExists=[&](const auto& artifact){std::error_code ec;return NLS::Core::FilesystemQuery::IsRegularFile(resolve(artifact)).value;};
    request.loadMesh=[&](const std::string& key)->std::optional<NLS::Render::MeshArtifactData>
    {
        const auto* mesh=previous.FindSubAsset(key);if(!mesh)return {};
        auto bundle=NLS::Render::LoadMeshArtifactBundle(resolve(*mesh));
        if(!bundle || bundle->lodResources.empty())return {};return std::move(bundle->lodResources.front().mesh);
    };
    auto built=df::DistanceFieldBuildService::Build(*source,settings,request,options.cancel);
    if(!built.success){error=built.diagnostics.empty()?"Distance field cook failed":built.diagnostics.back();return false;}
    output.payloads=std::move(built.payloads);
    for(auto& diagnostic:built.diagnostics)output.diagnostics.push_back({CookSeverity::Warning,"mesh-distance-field-quality",std::move(diagnostic),{}});
    return true;
}
} // namespace NLS::Cook
