#pragma once
#include "SceneImportPipeline.h"
#include <Assets/AssetMeta.h>
#include <Rendering/Resources/Parsers/IModelParser.h>

namespace NLS::Render
{
NLS_RENDER_API SceneImportSettings ReadSceneImportSettings(const std::map<std::string,std::string>& settings);
NLS_RENDER_API Animation::ImportSettings AnimationSettingsForAsset(const NLS::Core::AssetMeta& meta);
NLS_RENDER_API bool ReadModelSource(const std::filesystem::path& source,const NLS::Core::AssetMeta& meta,
    EModelParserFlags flags,std::vector<ParsedMeshData>& meshes,
    std::vector<std::string>& materials,std::vector<std::string>& dependencies,ImportedScene& scene,std::string& error);
}
