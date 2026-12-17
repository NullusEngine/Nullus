#pragma once

#include <variant>

#include <Resources/Material.h>
#include <Rendering/Resources/Mesh.h>
#include <Components/MeshFilter.h>
#include <Components/MeshRenderer.h>

#include "Panels/AViewControllable.h"

namespace NLS::Editor
{
	/**
	* Provide a view for assets
	*/
	class AssetView : public AViewControllable
	{
	public:
		using ViewableResource = std::variant<Render::Mesh*, Render::Texture2D*, Render::Material*>;

		/**
		* Constructor
		* @param p_title
		* @param p_opened
		* @param p_windowSettings
		*/
		AssetView(const std::string& title, bool opened);
        ~AssetView() override;

		/**
		 * Returns the scene used by this view
		 */
		virtual Engine::Scene* GetScene();
        void EnsureRenderer() override;

		/**
		* Defines the resource to preview
		* @parma p_resource
		*/
		void SetResource(ViewableResource p_resource);

		/**
		* Clear any currently viewed resource
		*/
		void ClearResource();

		/**
		* Set the currently viewed resource to the given texture
		* @param p_texture
		*/
        void SetTexture(Render::Texture2D& p_texture);

		/**
		* Set the currently viewed resource to the given mesh
		* @param p_mesh
		*/
        void SetMesh(Render::Mesh& p_mesh);

		/**
		* Set the currently viewed resource to the given material
		* @param p_material
		*/
        void SetMaterial(Render::Material& p_material);
        void SetOwnedMaterial(std::shared_ptr<Render::Material> material);

		/**
		* Return the currently previewed resource
		*/
		const ViewableResource& GetResource() const;

	protected:
		void ApplyViewSettings() override;

	private:
        Render::Material m_defaultMaterial;
        Render::Material m_textureMaterial;

        Engine::GameObject* m_assetActor = nullptr;
        Engine::MeshFilter* m_meshFilter = nullptr;
        Engine::MeshRenderer* m_modelRenderer = nullptr;
		ViewableResource m_resource;
        std::shared_ptr<Render::Material> m_ownedMaterial;
        Engine::Scene m_scene;
	};
}
