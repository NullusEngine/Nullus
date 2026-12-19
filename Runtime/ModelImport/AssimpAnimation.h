#pragma once
#include <Animation/ImportSettings.h>
#include <ModelData/ModelGeometry.h>
struct aiScene;
namespace NLS::Render
{
std::shared_ptr<Animation::Model> BuildAssimpAnimation(const aiScene& scene,
    const std::vector<ParsedMeshData>& meshes,const Animation::ImportSettings& settings,std::string& error);
}
