#pragma once
#include "IModelParser.h"

struct aiScene;
struct aiNode;
struct aiMesh;

namespace NLS::Render
{
/// @brief Read an OBJ or FBX source using Assimp.
class NLS_MODEL_IMPORT_API AssimpParser final : public IModelParser
{
public:
    ModelReadResult Read(const ModelReadRequest& request) override;
#if defined(NLS_ENABLE_TEST_HOOKS) && NLS_ENABLE_TEST_HOOKS
    // Validates the lightweight FBX material-graph reader without importing a scene.
    bool CanReadFbxMaterialGraphForTesting(const std::filesystem::path& p_sourcePath) const;
#endif

private:
    void ProcessNode(void* p_transform, struct aiNode* p_node, const struct aiScene* p_scene, std::vector<ParsedMeshData>& p_meshes);
    void ProcessSourceMeshes(const struct aiScene* p_scene, std::vector<ParsedMeshData>& p_meshes);
    void ProcessMesh(void* p_transform, struct aiMesh* p_mesh, const struct aiScene* p_scene, std::vector<Vertex>& p_outVertices, std::vector<uint32_t>& p_outIndices);
    void BuildImportedSceneData(
        const struct aiScene* p_scene,
        NLS::Render::SceneModelSourceFormat p_sourceFormat,
        NLS::Render::ImportedScene& p_outScene,

        std::vector<ParsedMeshData>* geometry, std::vector<std::string>& materials,
        std::vector<std::string>& dependencies);
};
} // namespace NLS::Render
