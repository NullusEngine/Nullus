#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include "Containers/Vector.h"
#include "Components/Component.h"
#include "EngineDef.h"
#include "Reflection/Array.h"
#include "Reflection/Macros.h"
#include "Math/Matrix4.h"
#include "Rendering/Geometry/BoundingSphere.h"
#include "Rendering/Resources/Material.h"
#include "Serialize/ObjectRef.h"
#include "Components/MeshRenderer.generated.h"

namespace NLS::Engine
{
	/**
	* A MeshRenderer makes a MeshFilter renderable and owns material/culling state.
	*/
	CLASS(NLS_ENGINE_API MeshRenderer, ComponentMenu("Rendering/Mesh Renderer"), Tag("DisallowMultipleComponent"), RequireComponent("NLS::Engine::MeshFilter"), Icon("editor.icon.asset.mesh")) : public Component
	{
    public:


		GENERATED_BODY()
        static constexpr uint32_t kMaxMaterialCount = 65536u;
        using Material = Render::Material;
        using MaterialList = std::vector<Material*>;

		/**
		* Defines how the model renderer bounding sphere should be interpreted
		*/
        ENUM(EFrustumBehaviour)
		{
			DISABLED = 0,
			CULL_MODEL = 1,
			CULL_MESHES = 2,
			CULL_CUSTOM = 3
		};

		/**
		* Constructor
		* @param p_owner
		*/
		MeshRenderer();
        MeshRenderer(const MeshRenderer& other);
        MeshRenderer& operator=(const MeshRenderer& other);
        ~MeshRenderer() override;

        void OnCreate();

		/**
		* Sets a bounding mode
		* @param p_boundingMode
		*/
        FUNCTION()
        void SetFrustumBehaviour(EFrustumBehaviour p_boundingMode);

		/**
		* Returns the current bounding mode
		*/
        FUNCTION()
        EFrustumBehaviour GetFrustumBehaviour() const;

		/**
		* Returns the custom bounding sphere
		*/
        FUNCTION()
        const Render::BoundingSphere& GetCustomBoundingSphere() const;

		/**
		* Sets the custom bounding sphere
		* @param p_boundingSphere
		*/
        FUNCTION()
        void SetCustomBoundingSphere(const Render::BoundingSphere& p_boundingSphere);

        /**
         * Fill the renderer material slots with the given material.
         */
        FUNCTION()
        void FillWithMaterial(Material& p_material);

        void SetMaterialAtIndex(uint32_t p_index, Material& p_material);
        void SetResolvedMaterialFromReference(uint32_t p_index, Material& p_material);
        Material* GetMaterialAtIndex(uint32_t p_index);
        void RemoveMaterialAtIndex(uint32_t p_index);
        void RemoveMaterialByInstance(Material& p_instance);
        void RemoveAllMaterials();
        void UpdateMaterialList();
        void SetUserMatrixElement(uint32_t p_row, uint32_t p_column, float p_value);
        float GetUserMatrixElement(uint32_t p_row, uint32_t p_column) const;

        FUNCTION()
        const Maths::Matrix4& GetUserMatrix() const;

        FUNCTION()
        NLS::Array<NLS::Engine::ObjectRef<Material>> GetMaterialReferences() const;

        FUNCTION()
        void SetMaterialReferences(const NLS::Array<NLS::Engine::ObjectRef<Material>>& p_references);
        void SetMaterialObjectIdentifiers(const NLS::Array<NLS::Engine::ObjectIdentifier>& p_identifiers);

        NLS::Array<std::string> GetMaterialPaths() const;
        void SetMaterialPaths(const NLS::Array<std::string>& p_paths);
        void SetMaterialPathHints(const NLS::Array<std::string>& p_paths);
        void SetTransientRenderingSuppressed(bool suppressed);
        bool IsTransientRenderingSuppressed() const;
        void FillEmptySlotsWithMaterial(Material& p_material);

        FUNCTION()
        NLS::Array<float> GetUserMatrixValues() const;

        FUNCTION()
        void SetUserMatrixValues(const NLS::Array<float>& p_values);

        const MaterialList& GetMaterials() const;
        uint64_t GetRenderRevision() const;
        FUNCTION()
        bool GetAffectDistanceField() const { return m_affectDistanceField; }
        FUNCTION()
        void SetAffectDistanceField(bool value) { if (m_affectDistanceField != value) { m_affectDistanceField = value; MarkRenderStateChanged(); } }
        FUNCTION()
        bool GetDistanceFieldMostlyStatic() const { return m_distanceFieldMostlyStatic; }
        FUNCTION()
        void SetDistanceFieldMostlyStatic(bool value) { if (m_distanceFieldMostlyStatic != value) { m_distanceFieldMostlyStatic = value; MarkRenderStateChanged(); } }
        Material* ResolveMaterialAtIndex(uint32_t p_index);
        const MaterialList& ResolveMaterials();



	private:
        void MarkRenderStateChanged();
        size_t GetExpectedMaterialSlotCount();
        bool EnsureMaterialSlot(size_t p_index);
        Material* ResolveMaterialSlot(size_t p_index);

        PROPERTY(DisplayName("Materials"), Getter(GetMaterialReferences), Setter(SetMaterialReferences))
        NLS::Array<NLS::Engine::ObjectRef<Material>> materials;
        MaterialList m_materials;
        NLS::Vector<std::string, NLS::Base::AllocationCategory::Rendering> m_materialPaths;
        NLS::Vector<std::string, NLS::Base::AllocationCategory::Rendering> m_failedMaterialPaths;
        NLS::Vector<std::string, NLS::Base::AllocationCategory::Rendering> m_materialNames;

        // Steady-state memo for ResolveMaterialSlot.  Rediscovering a slot costs a global
        // persistence lock, runtime asset database lookups and filesystem path normalization,
        // which the render synchronisation path evaluates for every primitive every frame.
        struct MaterialSlotResolution
        {
            Material* material = nullptr;
            NLS::InstanceID referenceInstanceId = NLS::InstanceID_None;
            const void* assetDatabaseIdentity = nullptr;
            uint64_t renderRevision = 0u;
            uint64_t liveRegistryGeneration = 0u;
        };
        NLS::Vector<MaterialSlotResolution, NLS::Base::AllocationCategory::Rendering> m_materialSlotResolutions;
        PROPERTY(DisplayName("User Matrix"), Getter(GetUserMatrixValues), Setter(SetUserMatrixValues))
        Maths::Matrix4 userMatrixValues;
        PROPERTY(DisplayName("Custom Bounding Sphere"), Getter(GetCustomBoundingSphere), Setter(SetCustomBoundingSphere))
        Render::BoundingSphere customBoundingSphere = {{}, 1.0f};
				PROPERTY(DisplayName("Frustum Behaviour"), Getter(GetFrustumBehaviour), Setter(SetFrustumBehaviour))
				EFrustumBehaviour frustumBehaviour = EFrustumBehaviour::CULL_MODEL;
        bool m_transientRenderingSuppressed = false;
        uint64_t m_renderRevision = 1u;
        PROPERTY(DisplayName("Affect Distance Field"), Getter(GetAffectDistanceField), Setter(SetAffectDistanceField))
        bool m_affectDistanceField = true;
        PROPERTY(DisplayName("Mostly Static Distance Field"), Getter(GetDistanceFieldMostlyStatic), Setter(SetDistanceFieldMostlyStatic))
        bool m_distanceFieldMostlyStatic = true;
	};
}
