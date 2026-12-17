#include "AnimationArtifacts.h"
#include <AnimationCompiler/GltfAnimationImporter.h>
#include <algorithm>
#include <map>
#include <set>
#include <Assets/ImportedAssetDB.h>
#include <Assets/AssetMeta.h>
#include <Assets/SerializedFile.h>
#include <fstream>

namespace NLS::Render
{
Animation::ImportSettings AnimationSettingsForScene(const ImportedScene& scene)
{
    Animation::ImportSettings settings;settings.sourceId=scene.sourceAssetId.ToString();
    settings.importSkeleton=scene.importSettings.importSkeleton;settings.importAnimations=scene.importSettings.importAnimations;
    settings.sampleRate=scene.importSettings.animationSampleRate;settings.globalScale=scene.importSettings.globalScale;
    settings.axisConversion=scene.importSettings.axisConversion;settings.unitConversion=scene.importSettings.unitConversion;
    settings.takes=scene.importSettings.animationTakes;settings.fbxReader=scene.importSettings.fbxReaderSelection;return settings;
}
bool AttachAnimationSceneData(const std::filesystem::path& source,ImportedScene& scene,std::string& error)
{
    auto extension=source.extension().string();std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return char(std::tolower(c));});
    if((extension==".gltf"||extension==".glb")&&(!scene.skins.empty()||!scene.animations.empty()||scene.animationData))
    {
        scene.animationData=AnimationCompiler::ImportGltfAnimation(source,AnimationSettingsForScene(scene),error);
        if(!error.empty())return false;
    }
    if(!scene.animationData)return true;
    for(auto& node:scene.nodes)for(auto& translation:node.translation)translation*=scene.importSettings.globalScale;
    auto& model=*scene.animationData;model.skeleton.id=scene.sourceAssetId.ToString();
    for(auto& clip:model.clips)clip.skeleton=model.skeleton.id;for(auto& skin:model.skins)skin.skeleton=model.skeleton.id;
    if(!scene.importSettings.importAnimations)model.clips.clear();
    if(!scene.importSettings.importSkeleton){model.skins.clear();model.meshes.clear();}
    if(!scene.importSettings.animationTargetSkeleton.empty())
    {
        auto project=source.parent_path();
        while(!project.empty()&&project.filename()!="Assets")
        {auto parent=project.parent_path();if(parent==project){project.clear();break;}project=parent;}
        project=project.parent_path();
        const auto& reference=scene.importSettings.animationTargetSkeleton;const auto delimiter=reference.find('#');const auto identity=reference.substr(0,delimiter);const auto key=delimiter==std::string::npos?std::string{}:reference.substr(delimiter+1);
        auto guid=NLS::Guid::TryParse(identity);if(!guid){auto meta=NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(project/identity));if(meta)guid=meta->id.GetGuid();}
        NLS::Core::ImportedAssetDB database;
        if(project.empty()||!guid||!database.Load(project/"Library"/"ArtifactDB")){error="Animation target skeleton cannot be resolved from the project ArtifactDB";return false;}
        const auto* record=database.Find(NLS::Core::AssetId(*guid),key,"editor");
        if(!record)for(const auto* candidate:database.FindBySource(NLS::Core::AssetId(*guid)))if(candidate->artifactType==NLS::Core::ArtifactType::Skeleton&&(key.empty()||key==candidate->subAssetKey)){record=candidate;break;}
        if(!record){error="Animation target reference does not identify an imported skeleton";return false;}
        auto path=std::filesystem::path(record->artifactPath);if(path.is_relative())path=project/path;
        std::ifstream file(path,std::ios::binary);std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
        auto container=NLS::Core::ReadSerializedFile(bytes,NLS::Core::ArtifactType::Skeleton,1);
        if(!container){error="Animation target skeleton artifact is invalid";return false;}
        auto target=Animation::DeserializeModel(container->payload,error);if(!target||!AnimationCompiler::BindAnimationSkeleton(model,target->skeleton,error))return false;
        scene.dependencies.push_back({NLS::Core::AssetDependencyKind::ImportedArtifact,guid->ToString(),record->subAssetKey});
    }
    if(!model.Validate(error))return false;
    auto add=[](std::vector<ImportedSceneNamedRecord>& records,const std::string& id,const std::string& name)
    {if(std::none_of(records.begin(),records.end(),[&](const auto& r){return r.sourceKey==id;}))records.push_back({id,name});};
    if(scene.skeletons.empty())add(scene.skeletons,"animation/skeleton",source.stem().string()+" Skeleton");
    for(const auto& skin:model.skins)
    {
        add(scene.skins,skin.id,skin.id);
        for(auto& node:scene.nodes)if(node.sourceKey==skin.meshNode)node.skinKey=skin.id;
    }
    for(const auto& clip:model.clips)add(scene.animations,clip.id,clip.name);
    for(const auto& warning:model.warnings)scene.diagnostics.push_back({"animation-import-quality",warning});
    scene.dependencies.push_back({NLS::Core::AssetDependencyKind::ImporterVersion,"animation-reader",model.reader});
    return true;
}
std::vector<uint8_t> SerializeAnimationSubAsset(const ImportedScene& scene,const GeneratedSceneSubAsset& asset)
{
    if(!scene.animationData)return {};
    const auto& source=*scene.animationData;Animation::Model model;model.skeleton=source.skeleton;model.reader=source.reader;
    switch(asset.type)
    {
    case ImportedSceneSubAssetType::Skeleton:break;
    case ImportedSceneSubAssetType::AnimationClip:
        for(const auto& c:source.clips)if(c.id==asset.sourceKey)model.clips.push_back(c);
        if(model.clips.empty())return {};
        break;
    case ImportedSceneSubAssetType::Skin:
        for(const auto& s:source.skins)if(s.id==asset.sourceKey)model.skins.push_back(s);
        if(model.skins.empty())model.skins=source.skins;
        break;
    case ImportedSceneSubAssetType::SkeletalMesh:
        for(const auto& mesh:source.meshes)if(mesh.id==asset.sourceKey)
        {model.meshes.push_back(mesh);for(const auto& s:source.skins)if(s.id==mesh.skin)model.skins.push_back(s);}
        if(model.meshes.empty())return {};
        break;
    default:return {};
    }
    return Animation::SerializeModel(model);
}
}
