#pragma once

// Reflected importer configuration.
//
// Each class below is one importer family, modelled after a shared importer configuration.
// AssetImporter / ModelImporter / TextureImporter. It is the single source of
// truth for field types, defaults, persistence keys and Inspector presentation
// metadata. The Inspector does not maintain a parallel schema: it projects these
// reflected fields through the ordinary TypeTree ->
// SerializedByteStream -> SerializedProperty pipeline.
//
// Persistence keys are declared with MetaKey/MetaKeys because the on-disk
// .meta format predates this refactor and must keep its historical spelling
// (MODEL_GLOBAL_SCALE, SPRITE_PIVOT_X/SPRITE_PIVOT_Y, ...). DisplayName is UI-only.
//
// Fields stay on the concrete importer classes: Type::GetFields() does not
// recurse into base classes, so a field declared on AssetImporter would be
// invisible to the Inspector and the TypeTree.

#include "Assets/AssetImporter.h"
#include "Assets/AssetImporterSettings.h"
#include "Math/Vector2.h"
#include "Math/Vector4.h"
#include "Rendering/DistanceField/DistanceFieldTypes.h"
#include "Reflection/Macros.h"
#if !defined(__REFLECTION_PARSER__)
#include "Project/Editor/Assets/ImporterConfigSettings.generated.h"
#endif

#include <cstdint>
#include <string>

namespace NLS::Editor
{
// Importers no longer derive from NLS::Object, so their dynamic type comes from
// the generated StaticMetaTypeKey() rather than Object's virtual bridge. Every
// concrete importer wires the codec to its own concrete type (a sliced
// AssetImporter base would send field writes into a temporary).
#define NLS_IMPORTER_CONFIG_OVERRIDES(ConcreteType)                                          \
    [[nodiscard]] meta::Type ConfigType() const override { return NLS_TYPEOF(ConcreteType); } \
    bool ReadSettings(const std::map<std::string, std::string>& settings,                     \
        std::string& error) override                                                          \
    {                                                                                         \
        return ReadSettingsInto(*this, settings, error);                                      \
    }                                                                                         \
    void WriteSettings(std::map<std::string, std::string>& settings) const override           \
    {                                                                                         \
        WriteSettingsFrom(*this, settings);                                                   \
    }

// Model importer. Field names follow the reference Model Import Settings vocabulary
// while the MetaKey keeps the pre-existing .meta keys working. Fields stay on
// the concrete importer class because Type::GetFields() does not recurse bases.
CLASS(ModelImporter) : public AssetImporter
{
    GENERATED_BODY()

public:
    // --- Scene -------------------------------------------------------------
    PROPERTY(DisplayName("Model Scale"), Tooltip("Uniform scale applied while importing the source model."),
        Category("Model"), MetaKey("MODEL_GLOBAL_SCALE"))
    double modelScale = 1.0;

    PROPERTY(DisplayName("Axis Conversion"), Category("Model"), MetaKey("MODEL_AXIS_CONVERSION"))
    std::string axisConversion;

    PROPERTY(DisplayName("Unit Conversion"), Category("Model"), MetaKey("MODEL_UNIT_CONVERSION"))
    std::string unitConversion;

    PROPERTY(DisplayName("Hierarchy Policy"), Category("Model"), MetaKey("MODEL_HIERARCHY_POLICY"))
    std::string hierarchyPolicy = "preserve";

    PROPERTY(DisplayName("FBX Reader"), Category("Model"), MetaKey("MODEL_FBX_READER"))
    NLS::Animation::FbxReaderSelection fbxReader = NLS::Animation::FbxReaderSelection::AutodeskWithAssimpFallback;

    // --- Meshes ------------------------------------------------------------
    PROPERTY(DisplayName("Import UVs"), Category("Meshes"), MetaKey("MODEL_IMPORT_UVS"))
    bool importUvs = true;

    PROPERTY(DisplayName("Import Materials"), Category("Meshes"), MetaKey("MODEL_IMPORT_MATERIALS"))
    bool importMaterials = true;

    PROPERTY(DisplayName("Import Cameras"), Category("Meshes"), MetaKey("MODEL_IMPORT_CAMERAS"))
    bool importCameras = false;

    PROPERTY(DisplayName("Import Lights"), Category("Meshes"), MetaKey("MODEL_IMPORT_LIGHTS"))
    bool importLights = false;

    // --- Geometry ----------------------------------------------------------
    PROPERTY(DisplayName("Split Large Meshes"), Category("Geometry"), MetaKey("SPLIT_LARGE_MESHES"), Tag("Advanced"))
    bool splitLargeMeshes = false;

    // --- Normals / Tangents ------------------------------------------------
    PROPERTY(DisplayName("Import Normals"), Category("Normals & Tangents"), MetaKey("MODEL_IMPORT_NORMALS"))
    bool importNormals = true;

    PROPERTY(DisplayName("Import Tangents"), Category("Normals & Tangents"), MetaKey("MODEL_IMPORT_TANGENTS"))
    bool importTangents = true;

    // --- Rig ---------------------------------------------------------------
    PROPERTY(DisplayName("Import Skeleton"), Category("Rig"), MetaKey("MODEL_IMPORT_SKELETON"))
    bool importSkeleton = true;

    PROPERTY(DisplayName("Import Morph Targets"), Category("Rig"), MetaKey("MODEL_IMPORT_MORPH_TARGETS"))
    bool importMorphTargets = true;

    // --- Animation ---------------------------------------------------------
    PROPERTY(DisplayName("Import Animations"), Category("Animation"), MetaKey("MODEL_IMPORT_ANIMATIONS"))
    bool importAnimations = true;

    PROPERTY(DisplayName("Animation Sample Rate"), Category("Animation"), MetaKey("MODEL_ANIMATION_SAMPLE_RATE"))
    double animationSampleRate = 0.0;

    PROPERTY(DisplayName("Animation Target Skeleton"), Category("Animation"), MetaKey("MODEL_ANIMATION_TARGET_SKELETON"))
    std::string animationTargetSkeleton;

    // --- Materials ---------------------------------------------------------
    PROPERTY(DisplayName("Ignore Textured Neutral Diffuse Tint"), Category("Materials"),
        MetaKey("MODEL_FBX_IGNORE_TEXTURED_NEUTRAL_DIFFUSE_TINT"), Tag("Advanced"))
    bool ignoreTexturedNeutralDiffuseTint = true;

    // --- LOD ---------------------------------------------------------------
    PROPERTY(DisplayName("LOD Group"), Category("LOD"), MetaKey("LOD_GROUP"))
    std::string lodGroup = "None";

    PROPERTY(DisplayName("Import Mesh LODs"), Category("LOD"), MetaKey("IMPORT_MESH_LODS"))
    bool importMeshLods = false;

    PROPERTY(DisplayName("Min LOD"), Category("LOD"), MetaKey("MIN_LOD"), Min(0.0f))
    uint32_t minLod = 0u;

    PROPERTY(DisplayName("Max LOD"), Category("LOD"), MetaKey("MAX_LOD"), Min(0.0f))
    uint32_t maxLod = 0u;

    PROPERTY(DisplayName("Auto Compute LOD Screen Size"), Category("LOD"), MetaKey("AUTO_COMPUTE_LOD_SCREEN_SIZE"))
    bool autoComputeLodScreenSize = true;

    PROPERTY(DisplayName("Generate HLOD Proxies"), Category("LOD"), MetaKey("GENERATE_HLOD_PROXIES"))
    bool generateHlodProxies = true;

    // --- Distance Field ----------------------------------------------------
    PROPERTY(DisplayName("Distance Field Generation"), Category("Distance Field"),
        MetaKey("DISTANCE_FIELD_GENERATION"))
    NLS::Render::GenerationMode distanceFieldGeneration =
        NLS::Render::GenerationMode::Inherit;

    PROPERTY(DisplayName("Distance Field Resolution Scale"), Category("Distance Field"),
        MetaKey("DISTANCE_FIELD_RESOLUTION_SCALE"), Min(0.0f))
    double distanceFieldResolutionScale = 1.0;

    PROPERTY(DisplayName("Two Sided Distance Field"), Category("Distance Field"),
        MetaKey("DISTANCE_FIELD_TWO_SIDED"))
    bool distanceFieldTwoSided = false;

    // --- Advanced ----------------------------------------------------------
    PROPERTY(DisplayName("Assimp Triangulate"), Category("Advanced"), MetaKey("TRIANGULATE"), Tag("Advanced"))
    bool triangulate = true;

    PROPERTY(DisplayName("Assimp Join Identical Vertices"), Category("Advanced"),
        MetaKey("JOIN_IDENTICAL_VERTICES"), Tag("Advanced"))
    bool joinIdenticalVertices = true;

    PROPERTY(DisplayName("Assimp Make Left Handed"), Category("Advanced"), MetaKey("MAKE_LEFT_HANDED"), Tag("Advanced"))
    bool makeLeftHanded = false;

    PROPERTY(DisplayName("Assimp Calc Tangent Space"), Category("Advanced"), MetaKey("CALC_TANGENT_SPACE"), Tag("Advanced"))
    bool calcTangentSpace = true;

    PROPERTY(DisplayName("Assimp Remove Component"), Category("Advanced"), MetaKey("REMOVE_COMPONENT"), Tag("Advanced"))
    bool removeComponent = false;

    PROPERTY(DisplayName("Assimp Gen Normals"), Category("Advanced"), MetaKey("GEN_NORMALS"), Tag("Advanced"))
    bool genNormals = false;

    PROPERTY(DisplayName("Assimp Gen Smooth Normals"), Category("Advanced"), MetaKey("GEN_SMOOTH_NORMALS"), Tag("Advanced"))
    bool genSmoothNormals = true;

    PROPERTY(DisplayName("Assimp Generate Bounding Boxes"), Category("Advanced"),
        MetaKey("GEN_BOUNDING_BOXES"), Tag("Advanced"))
    bool genBoundingBoxes = false;

    PROPERTY(DisplayName("Assimp Optimization Meshes"), Category("Advanced"), MetaKey("OPTIMIZE_MESHES"), Tag("Advanced"))
    bool optimizeMeshes = true;

    PROPERTY(DisplayName("Assimp Optimization Graph"), Category("Advanced"), MetaKey("OPTIMIZE_GRAPH"), Tag("Advanced"))
    bool optimizeGraph = true;

    PROPERTY(DisplayName("Assimp Find Degenerates"), Category("Advanced"), MetaKey("FIND_DEGENERATES"), Tag("Advanced"))
    bool findDegenerates = false;

    PROPERTY(DisplayName("Assimp Find Invalid Data"), Category("Advanced"), MetaKey("FIND_INVALID_DATA"), Tag("Advanced"))
    bool findInvalidData = true;

    PROPERTY(DisplayName("Assimp Find Instances"), Category("Advanced"), MetaKey("FIND_INSTANCES"), Tag("Advanced"))
    bool findInstances = true;

    PROPERTY(DisplayName("Assimp Debone"), Category("Advanced"), MetaKey("DEBONE"), Tag("Advanced"))
    bool debone = true;

    PROPERTY(DisplayName("Assimp Global Scale"), Category("Advanced"), MetaKey("GLOBAL_SCALE"), Tag("Advanced"))
    bool globalScale = true;

    PROPERTY(DisplayName("Assimp Improve Cache Locality"), Category("Advanced"),
        MetaKey("IMPROVE_CACHE_LOCALITY"), Tag("Advanced"))
    bool improveCacheLocality = true;

    PROPERTY(DisplayName("Assimp Remove Redundant Materials"), Category("Advanced"),
        MetaKey("REMOVE_REDUNDANT_MATERIALS"), Tag("Advanced"))
    bool removeRedundantMaterials = false;

    PROPERTY(DisplayName("Assimp Validate Data Structure"), Category("Advanced"),
        MetaKey("VALIDATE_DATA_STRUCTURE"), Tag("Advanced"))
    bool validateDataStructure = false;

    PROPERTY(DisplayName("Assimp Sort By Primitive Type"), Category("Advanced"), MetaKey("SORT_BY_PTYPE"), Tag("Advanced"))
    bool sortByPrimitiveType = false;

    // --- AssetImporter -----------------------------------------------------
    [[nodiscard]] const char* ImporterId() const override { return "scene-model"; }
    [[nodiscard]] NLS::Core::AssetType AssetType() const override
    {
        return NLS::Core::AssetType::ModelScene;
    }
    [[nodiscard]] uint32_t DefaultImporterVersion() const override;

    NLS_IMPORTER_CONFIG_OVERRIDES(ModelImporter)

    // Builds the render-side import settings straight from this importer's
    // reflected fields. This replaces the old path that went .meta map ->
    // ModelImporterSettings -> SceneImportSettings, so the importer object is the
    // single source of import parameters (the model importer owns them).
    [[nodiscard]] NLS::Render::SceneImportSettings ToSceneImportSettings() const;

};

// Texture importer. Sprite pivot/border are logical Vector2/Vector4 fields that
// persist through the historical per-component .meta keys.
CLASS(TextureImporter) : public AssetImporter
{
    GENERATED_BODY()

public:
    // --- Texture -----------------------------------------------------------
    PROPERTY(DisplayName("Texture Type"), Category("Texture"), MetaKey("TEXTURE_TYPE"))
    TextureImporterType textureType = TextureImporterType::Default;

    PROPERTY(DisplayName("sRGB Texture"), Category("Texture"), MetaKey("TEXTURE_SRGB"))
    bool srgbTexture = true;

    PROPERTY(DisplayName("Alpha Is Transparency"), Category("Texture"),
        MetaKey("TEXTURE_ALPHA_IS_TRANSPARENCY"))
    bool alphaIsTransparency = false;

    PROPERTY(DisplayName("Wrap Mode"), Category("Texture"), MetaKey("TEXTURE_WRAP_MODE"))
    std::string wrapMode = "repeat";

    PROPERTY(DisplayName("Filter Mode"), Category("Texture"), MetaKey("TEXTURE_FILTER_MODE"))
    std::string filterMode = "bilinear";

    // --- Sprite ------------------------------------------------------------
    PROPERTY(DisplayName("Sprite Mode"), Category("Sprite"), MetaKey("SPRITE_MODE"))
    SpriteImporterMode spriteMode = SpriteImporterMode::Single;

    PROPERTY(DisplayName("Pixels Per Unit"), Category("Sprite"), MetaKey("SPRITE_PIXELS_PER_UNIT"),
        Min(0.0f))
    double spritePixelsPerUnit = 100.0;

    PROPERTY(DisplayName("Pivot"), Category("Sprite"),
        MetaKeys("SPRITE_PIVOT_X;SPRITE_PIVOT_Y"))
    NLS::Maths::Vector2 spritePivot = {0.5f, 0.5f};

    PROPERTY(DisplayName("Border"), Category("Sprite"),
        MetaKeys("SPRITE_BORDER_LEFT;SPRITE_BORDER_BOTTOM;SPRITE_BORDER_RIGHT;SPRITE_BORDER_TOP"))
    NLS::Maths::Vector4 spriteBorder = {0.0f, 0.0f, 0.0f, 0.0f};

    PROPERTY(DisplayName("Trim Transparent"), Category("Sprite"), MetaKey("SPRITE_TRIM_TRANSPARENT"))
    bool trimTransparent = false;

    PROPERTY(DisplayName("Tight Mesh"), Category("Sprite"), MetaKey("SPRITE_TIGHT_MESH"))
    bool tightMesh = false;

    PROPERTY(DisplayName("Alpha Threshold"), Category("Sprite"), MetaKey("SPRITE_ALPHA_THRESHOLD"),
        Range(0.0f, 255.0f))
    uint8_t alphaThreshold = 128;


    // --- Advanced ----------------------------------------------------------
    PROPERTY(DisplayName("Mipmaps Enabled"), Category("Advanced"), MetaKey("TEXTURE_MIPMAP_ENABLED"))
    bool mipmapEnabled = true;

    PROPERTY(DisplayName("Max Texture Size"), Category("Advanced"), MetaKey("TEXTURE_MAX_SIZE"))
    uint32_t maxTextureSize = 2048u;

    PROPERTY(DisplayName("Resize Policy"), Category("Advanced"), MetaKey("TEXTURE_RESIZE_POLICY"))
    std::string resizePolicy = "keep";

    PROPERTY(DisplayName("Compression Intent"), Category("Advanced"),
        MetaKey("TEXTURE_COMPRESSION_INTENT"))
    std::string compressionIntent = "quick";

    PROPERTY(DisplayName("Explicit Format"), Category("Advanced"), MetaKey("TEXTURE_EXPLICIT_FORMAT"))
    std::string explicitFormat;

    // --- AssetImporter -----------------------------------------------------
    [[nodiscard]] const char* ImporterId() const override { return "texture"; }
    [[nodiscard]] NLS::Core::AssetType AssetType() const override
    {
        return NLS::Core::AssetType::Texture;
    }
    [[nodiscard]] uint32_t DefaultImporterVersion() const override;

    // Mirrors ModelImporter::ToSceneImportSettings: builds the texture pipeline
    // settings straight from this importer's reflected fields, so the importer
    // object is the single source of texture import parameters.
    [[nodiscard]] NLS::Editor::TextureImporterSettings ToTextureImporterSettings() const;

    NLS_IMPORTER_CONFIG_OVERRIDES(TextureImporter)
};

// Generic fallback importer for importers without a dedicated layout: plugin
// importers and assets with no built-in importer. Fields are the cross-family
// knobs every importer understands; the historical ImporterSettingsSchema keys
// remain here so no pre-existing setting silently loses its typed editor.
CLASS(GenericImporter) : public AssetImporter
{
    GENERATED_BODY()

public:
    PROPERTY(DisplayName("Enabled"), Category("General"))
    bool enabled = true;

    PROPERTY(DisplayName("Comment"), Category("General"), MetaKey("IMPORT_COMMENT"))
    std::string comment;

    PROPERTY(DisplayName("Model Scale"), Category("Advanced"), Tag("Advanced"), MetaKey("MODEL_GLOBAL_SCALE"))
    double modelScale = 1.0;

    PROPERTY(DisplayName("Distance Field Generation"), Category("Advanced"), Tag("Advanced"),
        MetaKey("DISTANCE_FIELD_GENERATION"))
    NLS::Render::GenerationMode distanceFieldGeneration =
        NLS::Render::GenerationMode::Inherit;

    PROPERTY(DisplayName("FBX Reader"), Category("Advanced"), Tag("Advanced"), MetaKey("MODEL_FBX_READER"))
    NLS::Animation::FbxReaderSelection fbxReader =
        NLS::Animation::FbxReaderSelection::AutodeskWithAssimpFallback;

    PROPERTY(DisplayName("Texture Type"), Category("Advanced"), Tag("Advanced"), MetaKey("TEXTURE_TYPE"))
    TextureImporterType textureType = TextureImporterType::Default;

    PROPERTY(DisplayName("Sprite Mode"), Category("Advanced"), Tag("Advanced"),
        MetaKey("SPRITE_MODE"))
    SpriteImporterMode spriteMode = SpriteImporterMode::Single;

    PROPERTY(DisplayName("Import Mesh LODs"), Category("Advanced"), Tag("Advanced"),
        MetaKey("IMPORT_MESH_LODS"))
    bool importMeshLods = false;

    PROPERTY(DisplayName("Min LOD"), Category("Advanced"), Tag("Advanced"), MetaKey("MIN_LOD"), Min(0.0f))
    uint32_t minLod = 0u;

    PROPERTY(DisplayName("Max LOD"), Category("Advanced"), Tag("Advanced"), MetaKey("MAX_LOD"), Min(0.0f))
    uint32_t maxLod = 0u;

    PROPERTY(DisplayName("Auto Compute LOD Screen Size"), Category("Advanced"), Tag("Advanced"),
        MetaKey("AUTO_COMPUTE_LOD_SCREEN_SIZE"))
    bool autoComputeLodScreenSize = true;

    PROPERTY(DisplayName("Generate HLOD Proxies"), Category("Advanced"), Tag("Advanced"),
        MetaKey("GENERATE_HLOD_PROXIES"))
    bool generateHlodProxies = true;

    // --- AssetImporter -----------------------------------------------------
    // Plugin importers override this at the registry level by their id; the
    // generic importer itself reports the generic id.
    [[nodiscard]] const char* ImporterId() const override { return kGenericImporterId; }
    [[nodiscard]] NLS::Core::AssetType AssetType() const override
    {
        return NLS::Core::AssetType::Unknown;
    }

    NLS_IMPORTER_CONFIG_OVERRIDES(GenericImporter)
};
} // namespace NLS::Editor
