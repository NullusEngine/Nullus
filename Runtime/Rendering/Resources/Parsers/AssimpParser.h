#include <vector>


#include "RenderDef.h"
#include "Rendering/Assets/SceneImportPipeline.h"
#include "Rendering/Geometry/Vertex.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Resources/Parsers/IModelParser.h"

#pragma once

namespace NLS::Render
{
	/**
	* A simple class to load assimp model data (Vertices only)
	*/
	class NLS_RENDER_API AssimpParser :
		public IModelParser,
		public NLS::Render::IImportedSceneParserDataProvider
	{
	public:
		/**
		* Simply load meshes from a file using assimp
		* Return true on success
		* @param p_filename
		* @param p_meshes
		* @param p_parserFlags
		*/
		bool LoadModel
		(
			const std::string& p_fileName,
			std::vector<Mesh*>& p_meshes,
			std::vector<std::string>& p_materials,
			EModelParserFlags p_parserFlags
		) override;

		bool LoadModelData(
			const std::string& p_fileName,
			std::vector<ParsedMeshData>& p_meshes,
			std::vector<std::string>& p_materials,
			EModelParserFlags p_parserFlags,
			std::vector<std::string>* p_externalDependencies = nullptr,
			bool p_bakeNodeTransforms = false,
			const NLS::Animation::ImportSettings& p_animationSettings = {});

		bool PopulateImportedSceneData(
			const std::filesystem::path& p_sourcePath,
			NLS::Render::SceneModelSourceFormat p_sourceFormat,
			NLS::Render::ImportedScene& p_scene) override;

#if defined(NLS_ENABLE_TEST_HOOKS) && NLS_ENABLE_TEST_HOOKS
		// Validates the lightweight FBX material-graph reader without importing a scene.
		bool CanReadFbxMaterialGraphForTesting(const std::filesystem::path& p_sourcePath) const;
#endif

	private:
		void ProcessMaterials(
			const struct aiScene* p_scene,
			NLS::Render::SceneModelSourceFormat p_sourceFormat,
			std::vector<std::string>& p_materials,
			std::vector<std::string>* p_externalDependencies = nullptr);
		void ProcessNode(void* p_transform, struct aiNode* p_node, const struct aiScene* p_scene, std::vector<ParsedMeshData>& p_meshes);
		void ProcessSourceMeshes(const struct aiScene* p_scene, std::vector<ParsedMeshData>& p_meshes);
		void ProcessMesh(void* p_transform, struct aiMesh* p_mesh, const struct aiScene* p_scene, std::vector<Vertex>& p_outVertices, std::vector<uint32_t>& p_outIndices);
        /**
         * @brief Build source records while retaining indexed geometry for material sections.
         * @param p_scene Imported Assimp hierarchy.
         * @param p_sourceFormat Source reader format.
         * @param p_outScene Destination records.
         * @param geometry Unbaked source meshes in Assimp index order, when available.
         */
        void BuildImportedSceneData(
            const struct aiScene* p_scene,
            NLS::Render::SceneModelSourceFormat p_sourceFormat,
            NLS::Render::ImportedScene& p_outScene,
            std::vector<ParsedMeshData>* geometry = nullptr);

        NLS::Render::ImportedScene m_lastImportedScene;
		bool m_hasImportedSceneData = false;
	};
}
