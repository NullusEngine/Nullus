#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include <memory>
#include <atomic>

#include "Object/Object.h"
#include "Reflection/Macros.h"
#include "Rendering/Buffers/VertexArray.h"
#include "Rendering/Buffers/IndexBuffer.h"
#include "Rendering/Resources/IMesh.h"
#include "Rendering/Geometry/Vertex.h"
#include "Rendering/Geometry/SubMesh.h"
#include "Rendering/Geometry/Bounds.h"
#include "Rendering/Geometry/BoundingSphere.h"
#include "Resources/Mesh.generated.h"
#include "RenderDef.h"
namespace NLS::Render { struct SkinningFrame; }
namespace NLS::Render
{
	struct MeshArtifactBundle;

	struct NLS_RENDER_API MeshVertexUploadView
	{
		const Vertex* data = nullptr;
		size_t byteSize = 0u;
		size_t stride = sizeof(Vertex);
		size_t positionOffset = 0u;
		size_t texCoordOffset = sizeof(float) * 3u;
		size_t normalOffset = sizeof(float) * 5u;
		size_t tangentOffset = sizeof(float) * 8u;
		size_t bitangentOffset = sizeof(float) * 11u;
	};

	NLS_RENDER_API MeshVertexUploadView BuildMeshVertexUploadView(const std::vector<Vertex>& vertices);

	enum class MeshBufferUploadMode
	{
		GpuOnly,
		CpuToGpu
	};

	/**
	* Standard mesh of Rendering
	*/
	CLASS(NLS_RENDER_API Mesh) : public NLS::NamedObject, public IMesh
	{
	public:
		GENERATED_BODY()

		static std::unique_ptr<Mesh> CreateFromArtifact(const MeshArtifactBundle& bundle, uint32_t maxLODCount = UINT32_MAX);

		/**
		* Create a mesh with the given vertices, indices and material index
		* @param p_vertices
		* @param p_indices
		* @param p_materialIndex
		*/
		Mesh(
			const std::vector<Vertex>& p_vertices,
			const std::vector<uint32_t>& p_indices,
			uint32_t p_materialIndex);
		Mesh(
			const std::vector<Vertex>& p_vertices,
			const std::vector<uint32_t>& p_indices,
			uint32_t p_materialIndex,
			MeshBufferUploadMode uploadMode);
        /**
         * @brief Create indexed geometry with precomputed bounds.
         * @param p_vertices Vertex data for all sections.
         * @param p_indices Triangle indices into the shared vertex buffer.
         * @param p_materialIndex Material slot when the mesh has no explicit ranges.
         * @param uploadMode Buffer memory usage.
         * @param boundingSphere Local bounding sphere.
         * @param subMeshes Optional ordered partition of the index buffer.
         */
        Mesh(
            const std::vector<Vertex>& p_vertices,
            const std::vector<uint32_t>& p_indices,
            uint32_t p_materialIndex,
            MeshBufferUploadMode uploadMode,
            const BoundingSphere& boundingSphere,
            std::span<const SubMesh> subMeshes = {});
        Mesh(const Mesh&) = delete;
		Mesh& operator=(const Mesh&) = delete;
		Mesh(Mesh&&) = delete;
		Mesh& operator=(Mesh&&) = delete;
		~Mesh() override;
        Mesh(std::shared_ptr<RHIMesh> geometry,uint32_t materialIndex,
            const Bounds& bounds,const BoundingSphere& sphere,
            std::shared_ptr<const SkinningFrame> skinning);
        const std::shared_ptr<const SkinningFrame>& GetSkinningFrame()const{return m_skinning;}

		/**
		* Returns the number of vertices
		*/
		virtual uint32_t GetVertexCount() const override;

		/**
		* Returns the number of indices
		*/
		virtual uint32_t GetIndexCount() const override;

		/**
		* Returns the native vertex buffer binding information.
		*/
		virtual MeshBufferView GetVertexBufferView() const override;

		/**
		* Returns the native index buffer binding information if indexed.
		*/
		virtual std::optional<MeshBufferView> GetIndexBufferView() const override;
		virtual std::shared_ptr<NLS::Render::RHIMesh> GetRHIMesh() const override;

		/**
		* Returns the material index of the mesh
		*/
		uint32_t GetMaterialIndex() const;

        /// @brief Count independent material draws including the implicit whole mesh.
        /// @return Number of submeshes, at least one.
        size_t GetSubMeshCount() const
        {
            return m_subMeshes.empty() ? 1u : m_subMeshes.size();
        }

        /// @brief Inspect a triangle range and its renderer material slot.
        /// @param index Zero-based submesh index.
        /// @return The range, or an empty descriptor for an invalid index.
        SubMesh GetSubMesh(size_t index) const;

        /// @brief Access geometry for one draw, sharing vertex and index storage with the parent.
        /// @param index Zero-based submesh index.
        /// @return A retained view for a split draw. Null for a whole-mesh draw or an invalid index.
        std::shared_ptr<Mesh> GetSubMeshView(size_t index) const;

        /// @brief Determine the material array size required by all ranges.
        /// @return Largest used material index plus one.
        size_t GetMaterialSlotCount() const;

        /**
		* Returns the bounding sphere of the mesh
		*/
		const Render::BoundingSphere& GetBoundingSphere() const;
		const Render::Bounds& GetBounds() const;
		uint64_t GetInstanceId() const;
		uint64_t GetContentRevision() const;
		static uint64_t GetGlobalMutationEpoch() noexcept;
            void SetSourceArtifactPath(std::string path);
            static uint64_t GetGlobalSourceArtifactEpoch() noexcept;
            std::string GetSourceArtifactPath() const { auto path = std::atomic_load(&m_sourceArtifactPath); return path ? *path : std::string{}; }
		uint32_t GetLODCount() const;
		Mesh* GetLODMesh(uint32_t lodIndex);
		const Mesh* GetLODMesh(uint32_t lodIndex) const;
		float GetLODScreenSize(uint32_t lodIndex) const;
		void SetLODResources(std::vector<std::unique_ptr<Mesh>> lodResources, std::vector<float> screenSizes, uint32_t minLOD = 0u);
		uint32_t GetMinLOD() const;
        /**
         * @brief Replace indexed geometry with precomputed bounds.
         * @param p_vertices Vertex data for all sections.
         * @param p_indices Triangle indices into the shared vertex buffer.
         * @param p_materialIndex Material slot when the mesh has no explicit ranges.
         * @param uploadMode Buffer memory usage.
         * @param boundingSphere Local bounding sphere.
         * @param subMeshes Optional ordered partition of the index buffer.
         */
        void Reload(
            const std::vector<Vertex>& p_vertices,
            const std::vector<uint32_t>& p_indices,
            uint32_t p_materialIndex,
            MeshBufferUploadMode uploadMode,
            const BoundingSphere& boundingSphere,
            std::span<const SubMesh> subMeshes = {});
        bool UpdateVertices(
			const std::vector<Vertex>& p_vertices,
			const BoundingSphere& boundingSphere,
			uint32_t destinationVertexOffset = 0u);
		bool UpdateVerticesTransient(
			const std::vector<Vertex>& p_vertices,
			const BoundingSphere& boundingSphere,
			uint32_t destinationVertexOffset = 0u);

	private:
		void TouchContentRevision();
        /// @brief Rebuild range views after replacing buffers or LODs.
        void RebuildSubMeshViews();
        bool UpdateVerticesInternal(
			const std::vector<Vertex>& p_vertices,
			const BoundingSphere& boundingSphere,
			uint32_t destinationVertexOffset,
			bool invalidateSceneResources);
		void CreateBuffers(
			const std::vector<Vertex>& p_vertices,
			const std::vector<uint32_t>& p_indices,
			MeshBufferUploadMode uploadMode);
		void ComputeBoundingSphere(const std::vector<Vertex>& p_vertices);
		void ComputeBounds(const std::vector<Vertex>& p_vertices);
		void ExpandBoundsForUpdatedVertices(const std::vector<Vertex>& p_vertices);

	private:
		uint32_t m_vertexCount;
		uint32_t m_indicesCount;
		uint32_t m_materialIndex;
        std::vector<SubMesh> m_subMeshes;
        std::vector<std::shared_ptr<Mesh>> m_subMeshViews;
        const size_t m_vertexStride = sizeof(Vertex);
		std::shared_ptr<NLS::Render::RHIMesh> m_rhiMesh;
        std::shared_ptr<const SkinningFrame> m_skinning;

		VertexArray							m_vertexArray;
		std::unique_ptr<VertexBuffer<Vertex>>	m_vertexBuffer;
		std::unique_ptr<IndexBuffer>			m_indexBuffer;

		BoundingSphere m_boundingSphere;
		Bounds m_bounds;
		uint64_t m_instanceId = 0u;
		uint64_t m_contentRevision = 1u;
        // Use shared_ptr atomic operations for libc++ implementations without atomic<shared_ptr>.
        std::shared_ptr<const std::string> m_sourceArtifactPath;
		std::vector<std::unique_ptr<Mesh>> m_lodResources;
		std::vector<float> m_lodScreenSizes {1.0f};
		uint32_t m_minLOD = 0u;
	};
}
