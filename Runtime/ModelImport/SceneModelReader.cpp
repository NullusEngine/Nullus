#include "IModelParser.h"
#include "ModelDocumentCache.h"
#include "GltfParser.h"
#include "AssimpParser.h"
#include "FbxSdkParser.h"
#include <algorithm>
#include <cmath>
#include <sstream>

namespace NLS::Render
{
namespace
{
void ApplySceneImportSettingsCore(NLS::Render::ImportedScene& scene)
{
    const auto& settings = scene.importSettings;
    if (!settings.importMaterials)
    {
        scene.materials.clear();
        for (auto& node : scene.nodes)
            node.materialBindings.clear();
        for (auto& mesh : scene.meshes)
        {
            for (auto& primitive : mesh.primitives)
                primitive.materialKey.clear();
        }
    }

    if (!settings.importSkeleton)
    {
        scene.skeletons.clear();
        scene.skins.clear();
        for (auto& node : scene.nodes)
            node.skinKey.clear();
    }

    if (!settings.importAnimations)
        scene.animations.clear();

    if (!settings.importMorphTargets)
    {
        scene.morphTargets.clear();
        for (auto& mesh : scene.meshes)
            mesh.morphTargetCount = 0u;
    }

    for (auto& mesh : scene.meshes)
    {
        auto keepAttribute = [&settings](const std::string& attribute)
        {
            if (!settings.importNormals && attribute == "NORMAL")
                return false;
            if (!settings.importTangents && attribute == "TANGENT")
                return false;
            if (!settings.importUvs && attribute.rfind("TEXCOORD", 0u) == 0u)
                return false;
            return true;
        };

        mesh.attributes.erase(
            std::remove_if(
                mesh.attributes.begin(),
                mesh.attributes.end(),
                [&keepAttribute](const std::string& attribute)
                {
                    return !keepAttribute(attribute);
                }),
            mesh.attributes.end());

        for (auto& primitive : mesh.primitives)
        {
            primitive.vertexStreams.erase(
                std::remove_if(
                    primitive.vertexStreams.begin(),
                    primitive.vertexStreams.end(),
                    [&keepAttribute](const NLS::Render::ImportedSceneVertexStream& stream)
                    {
                        return !keepAttribute(stream.semantic);
                    }),
                primitive.vertexStreams.end());
        }
    }
}
} // namespace
SceneImportSettings ReadSceneImportSettings(const std::map<std::string, std::string>& values)
{
    SceneImportSettings s;
    auto text = [&](const char* key, std::string fallback = {})
    {auto found=values.find(key);return found==values.end()?fallback:found->second; };
    auto flag = [&](const char* key, bool fallback)
    {const auto value=text(key);return value.empty()?fallback:value=="1"||value=="true"||value=="True"; };
    auto number = [&](const char* key, double fallback)
    {try{const auto value=text(key);return value.empty()?fallback:std::stod(value);}catch(...){return fallback;} };
    s.globalScale = number("MODEL_GLOBAL_SCALE", 1);
    s.axisConversion = text("MODEL_AXIS_CONVERSION");
    s.unitConversion = text("MODEL_UNIT_CONVERSION");
    s.hierarchyPolicy = text("MODEL_HIERARCHY_POLICY", "preserve");
    s.importSkeleton = flag("MODEL_IMPORT_SKELETON", true);
    s.importAnimations = flag("MODEL_IMPORT_ANIMATIONS", true);
    s.importMaterials = flag("MODEL_IMPORT_MATERIALS", true);
    s.importNormals = flag("MODEL_IMPORT_NORMALS", true);
    s.importTangents = flag("MODEL_IMPORT_TANGENTS", true);
    s.importUvs = flag("MODEL_IMPORT_UVS", true);
    s.importMorphTargets = flag("MODEL_IMPORT_MORPH_TARGETS", true);
    s.importCameras = flag("MODEL_IMPORT_CAMERAS", false);
    s.importLights = flag("MODEL_IMPORT_LIGHTS", false);
    s.animationSampleRate = number("MODEL_ANIMATION_SAMPLE_RATE", 0);
    s.animationTargetSkeleton = text("MODEL_ANIMATION_TARGET_SKELETON");
    std::istringstream takes(text("MODEL_ANIMATION_TAKES"));
    std::string take;
    while (std::getline(takes, take, ';'))
        if (!take.empty())
            s.animationTakes.push_back(take);
    const auto reader = text("MODEL_FBX_READER");
    if (reader == "assimp")
        s.fbxReaderSelection = Animation::FbxReaderSelection::Assimp;
    else if (reader == "autodesk")
        s.fbxReaderSelection = Animation::FbxReaderSelection::Autodesk;
    s.lodGroup = text("LOD_GROUP", "None");
    s.importMeshLODs = flag("IMPORT_MESH_LODS", false);
    s.minLOD = uint32_t(std::max(0., number("MIN_LOD", 0)));
    s.maxLOD = uint32_t(std::max(0., number("MAX_LOD", 0)));
    s.autoComputeLODScreenSize = flag("AUTO_COMPUTE_LOD_SCREEN_SIZE", true);
    s.generateHlodProxies = flag("GENERATE_HLOD_PROXIES", true);
    return s;
}

Animation::ImportSettings AnimationSettingsForModel(const ModelReadRequest& request)
{
    Animation::ImportSettings settings;
    settings.sourceId = request.assetId.IsValid() ? request.assetId.ToString() : request.sceneKey;
    settings.importSkeleton = request.settings.importSkeleton;
    settings.importAnimations = request.settings.importAnimations;
    settings.sampleRate = request.settings.animationSampleRate;
    settings.globalScale = request.settings.globalScale;
    settings.axisConversion = request.settings.axisConversion;
    settings.unitConversion = request.settings.unitConversion;
    settings.takes = request.settings.animationTakes;
    settings.fbxReader = request.settings.fbxReaderSelection;
    settings.targetSkeleton = request.targetSkeleton;
    return settings;
}

std::optional<SceneModelSourceFormat> ModelFormatForPath(const std::filesystem::path& source)
{
    auto extension = source.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c)
                   { return static_cast<char>(std::tolower(c)); });
    for (const auto& entry : ModelFormats)
        if (extension == entry.extension)
            return entry.format;
    return {};
}

namespace
{
ModelReadResult ReadFbx(const ModelReadRequest& request)
{
    const auto selection = request.settings.fbxReaderSelection;
    if (selection != Animation::FbxReaderSelection::Assimp)
    {
        auto result = FbxSdkParser{}.Read(request);
        if (selection == Animation::FbxReaderSelection::Autodesk || (result.status != ModelReadStatus::Unavailable && result.status != ModelReadStatus::Unsupported))
            return result;
    }
#if NLS_HAS_ASSIMP_FBX_IMPORTER
    auto result = AssimpParser{}.Read(request);
    if (selection != Animation::FbxReaderSelection::Assimp)
        result.diagnostics.push_back({"fbx-reader-fallback", "Autodesk reader unavailable or unsupported. Using Assimp."});
    return result;
#else
    return ModelReadResult::Failure(ModelReadStatus::Unavailable, "assimp-fbx-unavailable", "Assimp was built without FBX support.");
#endif
}

ModelReadResult Decode(const ModelReadRequest& request, SceneModelSourceFormat format)
{
    using DecodeFunction = ModelReadResult (*)(const ModelReadRequest&);
    static constexpr DecodeFunction readers[] = {
#include <ModelData/ModelDecoders.inl>
    };
    const auto index = static_cast<size_t>(format);
    if (index < std::size(readers))
        return readers[index](request);
    return ModelReadResult::Failure(ModelReadStatus::Unsupported, "model-format-unsupported", "Unregistered model reader.");
}

void FilterAttributes(ModelDocument& output)
{
    const auto& settings = output.scene.importSettings;
    ApplySceneImportSettingsCore(output.scene);
    if (settings.importNormals && settings.importTangents && settings.importUvs)
        return;
    const auto filter = [&](auto& vertex)
    {
        if (!settings.importNormals)
            std::fill_n(vertex.normals, 3, 0.f);
        if (!settings.importTangents)
        {
            std::fill_n(vertex.tangent, 3, 0.f);
            std::fill_n(vertex.bitangent, 3, 0.f);
        }
        if (!settings.importUvs)
            std::fill_n(vertex.texCoords, 2, 0.f);
    };
    for (auto& mesh : output.geometry)
        for (auto& vertex : mesh.vertices)
            filter(vertex);
    if (output.scene.animationData)
        for (auto& mesh : output.scene.animationData->meshes)
            for (auto& vertex : mesh.vertices)
                filter(vertex);
}
} // namespace

namespace
{
ModelReadResult DecodeSource(const ModelReadRequest& request)
{
    const auto format = ModelFormatForPath(request.source);
    if (!format)
        return ModelReadResult::Failure(ModelReadStatus::Unsupported, "model-unsupported", "Unknown model source extension.");
    if (request.cancel && request.cancel->load())
        return ModelReadResult::Failure(ModelReadStatus::Cancelled, "model-cancelled", "Model import cancelled.");
    if (!std::isfinite(request.settings.globalScale) || request.settings.globalScale <= 0)
        return ModelReadResult::Failure(ModelReadStatus::Invalid, "model-invalid-scale", "Model scale must be positive and finite.");
    auto options = request;
    if (options.sceneKey.empty())
        options.sceneKey = request.source.stem().string();
    if (options.purpose == ModelReadPurpose::Scene && *format != SceneModelSourceFormat::Gltf)
    {
        options.flags |= EModelParserFlags::FLIP_UVS;
        if (*format == SceneModelSourceFormat::Fbx)
            options.flags |= EModelParserFlags::GLOBAL_SCALE;
    }
    if (options.bytes && *format != SceneModelSourceFormat::Gltf)
        return ModelReadResult::Failure(ModelReadStatus::Unsupported, "model-requires-path", "The selected reader requires an on-disk source.");
    auto result = Decode(options, *format);
    if (!result.document)
        return result;
    if (request.cancel && request.cancel->load())
        return ModelReadResult::Failure(ModelReadStatus::Cancelled, "model-cancelled", "Model import cancelled.");
    auto& scene = result.document->scene;
    scene.sourceAssetId = options.assetId;
    scene.sceneKey = options.sceneKey;
    scene.importSettings = options.settings;
    if (request.purpose != ModelReadPurpose::Metadata)
    {
        for (auto& node : scene.nodes)
            for (auto& translation : node.translation)
                translation *= options.settings.globalScale;
        if (*format != SceneModelSourceFormat::Gltf && options.settings.globalScale != 1.0)
            for (auto& mesh : result.document->geometry)
                for (auto& vertex : mesh.vertices)
                    for (auto& coordinate : vertex.position)
                        coordinate *= static_cast<float>(options.settings.globalScale);
    }
    FilterAttributes(*result.document);
    scene.diagnostics.insert(scene.diagnostics.end(), result.diagnostics.begin(), result.diagnostics.end());
    return result;
}

} // namespace

ModelReadResult ReadModelSource(const ModelReadRequest& request)
{
    if (request.cacheDirectory.empty() || request.sourceHash.empty() || request.purpose != ModelReadPurpose::Scene || request.targetSkeleton || request.bytes || !request.assetId.IsValid())
        return DecodeSource(request);
    return ModelImport::ReadThroughCache(request, DecodeSource);
}

ImportedScene ReadModelMetadata(std::span<const uint8_t> bytes, Core::AssetId id, std::string sceneKey, const SceneImportSettings& settings)
{
    const bool glb = bytes.size() >= 4 && std::equal(bytes.begin(), bytes.begin() + 4, "glTF");
    auto result = ReadModelSource({glb ? "memory.glb" : "memory.gltf", id, std::move(sceneKey), settings, ModelReadPurpose::Metadata, bytes});
    if (result.document)
        return std::move(result.document->scene);
    ImportedScene scene;
    scene.diagnostics = std::move(result.diagnostics);
    return scene;
}
} // namespace NLS::Render
