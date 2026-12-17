#include "Assets/ImporterConfigSettings.h"


namespace NLS::Editor
{
uint32_t ModelImporter::DefaultImporterVersion() const
{
    return NLS::Core::GetCurrentImporterVersion(NLS::Core::AssetType::ModelScene);
}

NLS::Render::SceneImportSettings ModelImporter::ToSceneImportSettings() const
{
    // Maps the reflected importer fields onto the render pipeline's settings
    // struct. This is the importer-owned replacement for the old
    // ToSceneImportSettings(meta.settings) path: the importer object is now the
    // single source of import parameters.
    NLS::Render::SceneImportSettings result;
    result.globalScale = modelScale;
    result.axisConversion = axisConversion;
    result.unitConversion = unitConversion;
    result.hierarchyPolicy = hierarchyPolicy;
    result.importNormals = importNormals;
    result.importTangents = importTangents;
    result.importUvs = importUvs;
    result.importMaterials = importMaterials;
    result.importSkeleton = importSkeleton;
    result.importAnimations = importAnimations;
    result.fbxReaderSelection = fbxReader;
    result.animationSampleRate = animationSampleRate;
    result.animationTargetSkeleton = animationTargetSkeleton;
    result.importMorphTargets = importMorphTargets;
    result.importCameras = importCameras;
    result.importLights = importLights;
    result.ignoreFbxTexturedNeutralDiffuseTint = ignoreTexturedNeutralDiffuseTint;
    result.lodGroup = lodGroup;
    result.importMeshLODs = importMeshLods;
    result.minLOD = minLod;
    result.maxLOD = maxLod;
    result.autoComputeLODScreenSize = autoComputeLodScreenSize;
    result.generateHlodProxies = generateHlodProxies;
    return result;
}

uint32_t TextureImporter::DefaultImporterVersion() const
{
    return NLS::Core::GetCurrentImporterVersion(NLS::Core::AssetType::Texture);
}

TextureImporterSettings TextureImporter::ToTextureImporterSettings() const
{
    // Mirrors ModelImporter::ToSceneImportSettings: the importer object is the
    // single source of texture import parameters. The legacy settings struct
    // stores textureType as the same historical token the .meta codec writes.
    TextureImporterSettings result;
    switch (textureType)
    {
    case TextureImporterType::Sprite: result.textureType = "sprite"; break;
    case TextureImporterType::NormalMap: result.textureType = "normal-map"; break;
    case TextureImporterType::Mask: result.textureType = "mask"; break;
    default: result.textureType = "default"; break;
    }
    result.srgbTexture = srgbTexture;
    result.alphaIsTransparency = alphaIsTransparency;
    result.wrapMode = wrapMode;
    result.filterMode = filterMode;
    result.mipmapEnabled = mipmapEnabled;
    result.maxTextureSize = maxTextureSize;
    result.resizePolicy = resizePolicy;
    result.compressionIntent = compressionIntent;
    result.explicitFormat = explicitFormat;
    return result;
}
} // namespace NLS::Editor
