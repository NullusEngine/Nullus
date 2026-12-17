#pragma once

#include "Rendering/Resources/Shader.h"

#include <string>

namespace NLS::Render
{
    struct ShaderArtifact;
	/**
	* Handle the Shader creation and destruction
	*/
	class NLS_RENDER_API ShaderLoader
	{
	public:
        static Shader* CreateFromArtifact(const ShaderArtifact& artifact, const std::string& path);
		/**
		* Disabled constructor
		*/
		ShaderLoader() = delete;

		/**
		* Create a shader
		* @param p_filePath
		*/
		static Shader* Create(const std::string& p_filePath);
		static Shader* Create(const std::string& p_filePath, const std::string& p_projectAssetsPath);
		static bool IsBuiltInHlslSourcePath(const std::string& p_filePath, const std::string& p_projectAssetsPath = {});
			static Shader* CreateBuiltInHlsl(const std::string& p_filePath);
			static Shader* CreateBuiltInHlsl(const std::string& p_filePath, const std::string& p_projectAssetsPath);
			static bool EnsureBuiltInHlslVariant(
				Shader& shader,
				const std::string& filePath,
				const std::string& projectAssetsPath,
				ShaderTargetPlatform targetPlatform,
				uint64_t keywordHash,
				const std::vector<ShaderMacroDefinition>& macros);
			static void SetDefaultProjectAssetsPath(const std::string& p_projectAssetsPath);
		static void SetTrustedBuiltInShaderEngineAssetsPath(const std::string& p_engineAssetsPath);
		static std::string ResolveTrustedBuiltInEngineShaderPath(const std::string& p_fileName);

		static std::string GetCacheDatabasePath(
			const std::string& p_filePath,
			const std::string& p_projectAssetsPath = {});

		/**
		* Recompile a shader
		* @param p_shader
		* @param p_filePath
		*/
		static void	Recompile(Shader& p_shader, const std::string& p_filePath);
		static void	Recompile(Shader& p_shader, const std::string& p_filePath, const std::string& p_projectAssetsPath);
		static void	RecompileBuiltInHlsl(Shader& p_shader, const std::string& p_filePath);
		static void	RecompileBuiltInHlsl(Shader& p_shader, const std::string& p_filePath, const std::string& p_projectAssetsPath);

		/**
		* Destroy a shader
		* @param p_shader
		*/
		static bool Destroy(Shader*& p_shader);

	private:
		static const std::string& ResolveProjectAssetsPath(const std::string& p_projectAssetsPath);
		static void CopyRuntimeData(Shader& p_destination, const Shader& p_source);
		static Shader* CreateImportedShaderArtifact(const std::string& p_filePath);
		static Shader* CreateHLSLShaderAsset(
			const std::string& p_filePath,
			const std::string& p_projectAssetsPath = {});
	};
}
