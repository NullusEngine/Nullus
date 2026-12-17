#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

#include <ResourceManagement/MeshManager.h>
#include <ResourceManagement/TextureManager.h>
#include <ResourceManagement/ShaderManager.h>

#include "Core/EditorResourceCatalog.h"

namespace NLS::Editor
{
	class IconPainter;
	class IconRegistry;
	class IconService;
}

namespace NLS::Editor
{
	/**
	* Handle the creation and storage of editor specific resources
	*/
	class EditorResources
	{
	public:
		/**
		* Constructor
		* @param p_editorAssetsPath
		*/
		EditorResources(const std::string& p_editorAssetsPath, const std::string& p_projectAssetsPath = {});

		/**
		* Destructor
		*/
		~EditorResources();

        static const char* GetFileIconId(const std::string& p_filename);

		/**
		* Returns the texture identified by the given string or nullptr on fail
		* @param p_id
		*/
        NLS::Render::Texture2D* GetTexture(const std::string& p_id);

        // Icon system. The service owns icon textures; GetTexture above delegates
        // editor.icon.* lookups to it for legacy callers.
        IconRegistry& GetIconRegistry();
        IconService& GetIconService();
        IconPainter& GetIconPainter();

		/**
		* Returns the helper mesh identified by the given string or nullptr on fail
		* @param p_id
		*/
        NLS::Render::Mesh* GetMesh(const std::string& p_id);

		/**
		* Returns the shader identified by the given string or nullptr on fail
		* @param p_id
		*/
        NLS::Render::Shader* GetShader(const std::string& p_id);

		/**
		* Returns an already-loaded shader without trying to load it.
		* @param p_id
		*/
        NLS::Render::Shader* GetLoadedShader(const std::string& p_id) const;

        /**
         * Loads editor-owned shaders and helper meshes that are needed by the
         * default editor views before the main window is shown.
         */
        void PreloadStartupResources();

	private:
        NLS::Render::Mesh* LoadMesh(const std::string& p_id);
        NLS::Render::Shader* LoadShader(const std::string& p_id);
        std::optional<std::filesystem::path> ResolveDevelopmentPath(const std::string& p_id) const;

	private:
        EditorResourceCatalog m_catalog;
        std::string m_projectAssetsPath;
        std::unordered_map<std::string, NLS::Render::Texture2D*> m_textures;
        std::unordered_map<std::string, NLS::Render::Mesh*> m_meshes;
        std::unordered_map<std::string, NLS::Render::Shader*> m_shaders;
        std::unordered_map<std::string, std::string> m_meshPaths;
        std::unordered_map<std::string, std::string> m_shaderPaths;
        std::unique_ptr<IconRegistry> m_iconRegistry;
        std::unique_ptr<IconService> m_iconService;
        std::unique_ptr<IconPainter> m_iconPainter;
	};
}
