#pragma once

#include <Rendering/Resources/Loaders/ShaderLoader.h>

#include "Core/ResourceManagement/AResourceManager.h"
#include "CoreDef.h"
namespace NLS::Core
{
	/**
	* ResourceManager of shaders
	*/
	class NLS_RESOURCE_MANAGEMENT_API ShaderManager : public AResourceManager<Render::Shader>
	{
	public:
        using Shader = Render::Shader;

        ~ShaderManager() override
        {
            // Shader may only be released by its loader; do it while the
            // derived destroy hook is still valid, then close the lifetime.
            UnloadResources();
            CloseOwnerLifetime();
        }

		const char* GetResourceTypeName() const override { return "Shader"; }

		static void ProvideAssetPaths(const std::string& p_projectAssetsPath, const std::string& p_engineAssetsPath);
		static const std::string& ProjectAssetsRoot();
        static const std::string& EngineAssetsRoot() { return GetEngineAssetsPath(); }

		/**
		* Create the resource identified by the given path
		* @param p_path
		*/
		virtual Shader* CreateResource(const std::string & p_path) override;

		/**
		* Destroy the given resource
		* @param p_resource
		*/
		virtual void DestroyResource(Shader* p_resource) override;

		/**
		* Reload the given resource
		* @param p_resource
		* @param p_path
		*/
		virtual void ReloadResource(Shader* p_resource, const std::string& p_path) override;

	protected:
		void OnResourceRegistered(const std::string& p_path, Shader* p_resource) override;
		void OnResourceUnregistered(const std::string& p_path, Shader* p_resource) override;
		void OnResourceMoved(const std::string& p_previousPath, const std::string& p_newPath, Shader* p_resource) override;
	};
}
