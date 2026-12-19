#pragma once
#include <ModelData/ModelGeometry.h>
#include <ModelData/ImportedScene.h>
namespace NLS::Render
{
std::shared_ptr<Animation::Model> BuildFbxSdkAnimation(void* sourceScene,
                                                       ImportedScene& scene, const std::vector<ParsedMeshData>& meshes,
                                                       const Animation::ImportSettings& settings, double meshUnitScale, std::string& error);
}
