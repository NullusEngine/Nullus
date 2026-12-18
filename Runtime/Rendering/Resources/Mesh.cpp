#include "Rendering/Resources/Mesh.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Geometry/BoundingSphereUtils.h"
#include "Rendering/RHI/Core/RHIMeshAdapter.h"

#include <atomic>
#include <algorithm>
#include <stdexcept>
#include <Profiling/PerformanceStageStats.h>

namespace NLS::Render
{
std::unique_ptr<Mesh> Mesh::CreateFromArtifact(
    const MeshArtifactBundle& bundle,
    const uint32_t maxLODCount)
{
    if (bundle.lodResources.empty())
        return nullptr;
    const auto& lod0 = bundle.lodResources.front().mesh;
    auto root = std::make_unique<Mesh>(lod0.vertices, lod0.indices, lod0.materialIndex, MeshBufferUploadMode::GpuOnly, lod0.boundingSphere, lod0.subMeshes);
    const uint32_t uploadLODCount = static_cast<uint32_t>((std::min)(
        bundle.lodResources.size(),
        static_cast<size_t>(maxLODCount)));
    if (uploadLODCount <= 1u)
        return root;

    std::vector<std::unique_ptr<Mesh>> lods;
    std::vector<float> screenSizes;
    screenSizes.reserve(uploadLODCount);
    screenSizes.push_back(bundle.lodResources.front().screenSize);
    for (uint32_t index = 1u; index < uploadLODCount; ++index)
    {
        const auto& level = bundle.lodResources[index];
        lods.push_back(std::make_unique<Mesh>(level.mesh.vertices, level.mesh.indices, level.mesh.materialIndex, MeshBufferUploadMode::GpuOnly, level.mesh.boundingSphere, level.mesh.subMeshes));
        screenSizes.push_back(level.screenSize);
    }
    root->SetLODResources(std::move(lods), std::move(screenSizes), bundle.minLOD);
    return root;
}

MeshVertexUploadView BuildMeshVertexUploadView(const std::vector<Vertex>& vertices)
{
	MeshVertexUploadView view;
	view.data = vertices.empty() ? nullptr : vertices.data();
	view.byteSize = vertices.size() * sizeof(Vertex);
	return view;
}

namespace
{
std::atomic<uint64_t>& MeshSourceArtifactEpoch()
{
    static std::atomic<uint64_t> epoch { 1u };
    return epoch;
}

uint64_t NextMeshInstanceId()
{
	static std::atomic<uint64_t> nextInstanceId { 1u };
	auto instanceId = nextInstanceId.fetch_add(1u, std::memory_order_relaxed);
	if (instanceId == 0u)
		instanceId = nextInstanceId.fetch_add(1u, std::memory_order_relaxed);
	return instanceId;
}

std::atomic<uint64_t>& MeshMutationEpoch()
{
	static std::atomic<uint64_t> epoch { 1u };
	return epoch;
}

void TouchMeshMutationEpoch()
{
	MeshMutationEpoch().fetch_add(1u, std::memory_order_relaxed);
}

NLS::Render::MemoryUsage ToBufferMemoryUsage(const MeshBufferUploadMode uploadMode)
{
	return uploadMode == MeshBufferUploadMode::CpuToGpu
		? NLS::Render::MemoryUsage::CPUToGPU
		: NLS::Render::MemoryUsage::GPUOnly;
}
}

Mesh::Mesh(
	const std::vector<Vertex>& vertices,
	const std::vector<uint32_t>& indices,
	uint32_t materialIndex)
	: Mesh(vertices, indices, materialIndex, MeshBufferUploadMode::GpuOnly)
{
}

Mesh::Mesh(
	const std::vector<Vertex>& vertices,
	const std::vector<uint32_t>& indices,
	uint32_t materialIndex,
	const MeshBufferUploadMode uploadMode)
	: m_vertexCount(static_cast<uint32_t>(vertices.size()))
	, m_indicesCount(static_cast<uint32_t>(indices.size()))
	, m_materialIndex(materialIndex)
	, m_instanceId(NextMeshInstanceId())
{
	CreateBuffers(vertices, indices, uploadMode);
	ComputeBoundingSphere(vertices);
	ComputeBounds(vertices);
	m_rhiMesh = std::make_shared<RHIMeshAdapter>(*this);
	TouchMeshMutationEpoch();
}

Mesh::Mesh(
    const std::vector<Vertex>& vertices,
    const std::vector<uint32_t>& indices,
    uint32_t materialIndex,
    const MeshBufferUploadMode uploadMode,
    const BoundingSphere& boundingSphere,
    std::span<const SubMesh> subMeshes)
    : m_vertexCount(static_cast<uint32_t>(vertices.size()))
    , m_indicesCount(static_cast<uint32_t>(indices.size()))
    , m_materialIndex(subMeshes.empty() ? materialIndex : subMeshes.front().materialIndex)
    , m_subMeshes(subMeshes.begin(), subMeshes.end())
    , m_boundingSphere(boundingSphere)
    , m_bounds(Render::ComputeBounds(vertices))
    , m_instanceId(NextMeshInstanceId())
{
    if (!ValidSubMeshRanges(subMeshes, m_indicesCount))
        throw std::invalid_argument("Invalid mesh index ranges");
    CreateBuffers(vertices, indices, uploadMode);
    m_rhiMesh = std::make_shared<RHIMeshAdapter>(*this);
    RebuildSubMeshViews();
    TouchMeshMutationEpoch();
}

Mesh::~Mesh()
{
	TouchMeshMutationEpoch();
}

Mesh::Mesh(std::shared_ptr<RHIMesh> geometry,uint32_t materialIndex,
    const Bounds& bounds,const BoundingSphere& sphere,
    std::shared_ptr<const SkinningFrame> skinning)
    :m_vertexCount(geometry?geometry->GetVertexCount():0),m_indicesCount(geometry?geometry->GetIndexCount():0),
    m_materialIndex(materialIndex),m_rhiMesh(std::move(geometry)),m_skinning(std::move(skinning)),
    m_boundingSphere(sphere),m_bounds(bounds),m_instanceId(NextMeshInstanceId())
{TouchMeshMutationEpoch();}

uint32_t Mesh::GetVertexCount() const
{
	return m_vertexCount;
}

uint32_t Mesh::GetIndexCount() const
{
	return m_indicesCount;
}

MeshBufferView Mesh::GetVertexBufferView() const
{
    if (!m_vertexBuffer && m_rhiMesh)
        return {m_rhiMesh->GetVertexBuffer(), m_rhiMesh->GetVertexStride(), 0u};
    return MeshBufferView{
        m_vertexBuffer ? m_vertexBuffer->GetBufferHandle() : nullptr,
        m_vertexStride,
        0u};
}

std::optional<MeshBufferView> Mesh::GetIndexBufferView() const
{
    if (!m_indexBuffer && m_rhiMesh && m_indicesCount)
        return MeshBufferView{m_rhiMesh->GetIndexBuffer(), sizeof(uint32_t), static_cast<size_t>(m_rhiMesh->GetIndexBufferOffset())};
    if (!m_indexBuffer || m_indicesCount == 0)
        return std::nullopt;

	return MeshBufferView{
		m_indexBuffer ? m_indexBuffer->GetBufferHandle() : nullptr,
		sizeof(uint32_t),
		0u
	};
}

uint32_t Mesh::GetMaterialIndex() const
{
	return m_materialIndex;
}

SubMesh Mesh::GetSubMesh(size_t index) const
{
    if (index >= GetSubMeshCount())
        return {};
    return m_subMeshes.empty() ? SubMesh{0u, m_indicesCount, m_materialIndex} : m_subMeshes[index];
}

std::shared_ptr<Mesh> Mesh::GetSubMeshView(size_t index) const
{
    return index < m_subMeshViews.size() ? m_subMeshViews[index] : nullptr;
}

size_t Mesh::GetMaterialSlotCount() const
{
    size_t count = static_cast<size_t>(m_materialIndex) + 1u;
    for (const auto& range : m_subMeshes)
        count = (std::max)(count, static_cast<size_t>(range.materialIndex) + 1u);
    return count;
}

void Mesh::RebuildSubMeshViews()
{
    m_subMeshViews.clear();
    if (m_subMeshes.size() <= 1u)
        return;
    m_subMeshViews.reserve(m_subMeshes.size());
    for (size_t index = 0; index < m_subMeshes.size(); ++index)
    {
        const auto makeView = [index](Mesh& level)
        {
            const auto range = level.GetSubMesh(index);
            auto geometry = std::make_shared<RHIMeshAdapter>(level, range.firstIndex, range.indexCount);
            return std::make_unique<Mesh>(std::move(geometry), range.materialIndex, level.GetBounds(), level.GetBoundingSphere(), level.GetSkinningFrame());
        };
        auto view = makeView(*this);
        view->m_sourceArtifactPath = std::atomic_load(&m_sourceArtifactPath);
        for (const auto& level : m_lodResources)
        {
            if (!level || level->GetSubMeshCount() != m_subMeshes.size() || level->GetSubMesh(index).materialIndex != m_subMeshes[index].materialIndex)
                break;
            view->m_lodResources.push_back(makeView(*level));
        }
        view->m_lodScreenSizes = m_lodScreenSizes;
        view->m_minLOD = (std::min)(m_minLOD, view->GetLODCount() - 1u);
        m_subMeshViews.emplace_back(std::move(view));
    }
}

const Render::BoundingSphere& Mesh::GetBoundingSphere() const
{
	return m_boundingSphere;
}

const Render::Bounds& Mesh::GetBounds() const
{
	return m_bounds;
}

uint64_t Mesh::GetInstanceId() const
{
	return m_instanceId;
}

uint64_t Mesh::GetContentRevision() const
{
	return m_contentRevision;
}

uint64_t Mesh::GetGlobalMutationEpoch() noexcept
{
	return MeshMutationEpoch().load(std::memory_order_relaxed);
}

void Mesh::SetSourceArtifactPath(std::string path)
{
    const auto previous = std::atomic_load(&m_sourceArtifactPath);
    if (previous != nullptr && *previous == path)
        return;
    std::atomic_store(&m_sourceArtifactPath, std::make_shared<const std::string>(std::move(path)));
    for (auto& view : m_subMeshViews)
        std::atomic_store(&view->m_sourceArtifactPath, std::atomic_load(&m_sourceArtifactPath));
    MeshSourceArtifactEpoch().fetch_add(1u, std::memory_order_release);
}

uint64_t Mesh::GetGlobalSourceArtifactEpoch() noexcept
{
    return MeshSourceArtifactEpoch().load(std::memory_order_acquire);
}

uint32_t Mesh::GetLODCount() const
{
	return static_cast<uint32_t>(m_lodResources.size() + 1u);
}

Mesh* Mesh::GetLODMesh(const uint32_t lodIndex)
{
	if (lodIndex == 0u || lodIndex > m_lodResources.size())
		return this;
	return m_lodResources[lodIndex - 1u].get();
}

const Mesh* Mesh::GetLODMesh(const uint32_t lodIndex) const
{
	return const_cast<Mesh*>(this)->GetLODMesh(lodIndex);
}

float Mesh::GetLODScreenSize(const uint32_t lodIndex) const
{
	return lodIndex < m_lodScreenSizes.size() ? m_lodScreenSizes[lodIndex] : 0.0f;
}

void Mesh::SetLODResources(
    std::vector<std::unique_ptr<Mesh>> lodResources,
    std::vector<float> screenSizes,
    const uint32_t minLOD)
{
	m_lodResources = std::move(lodResources);
	m_lodScreenSizes = std::move(screenSizes);
	if (m_lodScreenSizes.size() != m_lodResources.size() + 1u)
		m_lodScreenSizes.assign(m_lodResources.size() + 1u, 0.0f);
	if (!m_lodScreenSizes.empty())
		m_lodScreenSizes[0] = 1.0f;
	m_minLOD = std::min(minLOD, GetLODCount() - 1u);
    RebuildSubMeshViews();
    TouchContentRevision();
    TouchMeshMutationEpoch();
}

uint32_t Mesh::GetMinLOD() const
{
	return m_minLOD;
}

void Mesh::Reload(
    const std::vector<Vertex>& vertices,
    const std::vector<uint32_t>& indices,
    const uint32_t materialIndex,
    const MeshBufferUploadMode uploadMode,
    const BoundingSphere& boundingSphere,
    std::span<const SubMesh> subMeshes)
{
    if (!ValidSubMeshRanges(subMeshes, static_cast<uint32_t>(indices.size())))
        throw std::invalid_argument("Invalid mesh index ranges");
    m_subMeshes.assign(subMeshes.begin(), subMeshes.end());
    m_vertexCount = static_cast<uint32_t>(vertices.size());
    m_indicesCount = static_cast<uint32_t>(indices.size());
    m_materialIndex = subMeshes.empty() ? materialIndex : subMeshes.front().materialIndex;
    m_boundingSphere = boundingSphere;
    m_bounds = Render::ComputeBounds(vertices);
    m_rhiMesh.reset();
    CreateBuffers(vertices, indices, uploadMode);
    m_rhiMesh = std::make_shared<RHIMeshAdapter>(*this);
    RebuildSubMeshViews();
    TouchContentRevision();
    TouchMeshMutationEpoch();
}

bool Mesh::UpdateVertices(
	const std::vector<Vertex>& vertices,
	const BoundingSphere& boundingSphere,
	const uint32_t destinationVertexOffset)
{
	return UpdateVerticesInternal(vertices, boundingSphere, destinationVertexOffset, true);
}

bool Mesh::UpdateVerticesTransient(
	const std::vector<Vertex>& vertices,
	const BoundingSphere& boundingSphere,
	const uint32_t destinationVertexOffset)
{
	return UpdateVerticesInternal(vertices, boundingSphere, destinationVertexOffset, false);
}

bool Mesh::UpdateVerticesInternal(
	const std::vector<Vertex>& vertices,
	const BoundingSphere& boundingSphere,
	const uint32_t destinationVertexOffset,
	const bool invalidateSceneResources)
{
	const auto destinationEnd = static_cast<size_t>(destinationVertexOffset) + vertices.size();
	if (destinationEnd > m_vertexCount || m_vertexBuffer == nullptr || m_indexBuffer != nullptr)
		return false;

	if (!m_vertexBuffer->Update(vertices.data(), vertices.size(), destinationVertexOffset))
		return false;

	m_boundingSphere = boundingSphere;
	if (destinationVertexOffset == 0u && vertices.size() == m_vertexCount)
		m_bounds = Render::ComputeBounds(vertices);
	else
		ExpandBoundsForUpdatedVertices(vertices);
	TouchContentRevision();
	if (invalidateSceneResources)
		TouchMeshMutationEpoch();
	return true;
}

void Mesh::TouchContentRevision()
{
	++m_contentRevision;
	if (m_contentRevision == 0u)
		m_contentRevision = 1u;
}

void Mesh::CreateBuffers(
	const std::vector<Vertex>& vertices,
	const std::vector<uint32_t>& indices,
	const MeshBufferUploadMode uploadMode)
{
	const auto memoryUsage = ToBufferMemoryUsage(uploadMode);
	{
		NLS::Base::PerformanceStageScope vertexBufferScope(
			NLS::Base::PerformanceStageDomain::Prefab,
			"PrewarmMeshVertexBufferCreate",
			NLS::Base::PerformanceStageThread::Main);
		m_vertexBuffer = std::make_unique<VertexBuffer<Vertex>>(
			BuildMeshVertexUploadView(vertices).data,
			vertices.size(),
			memoryUsage);
	}
	if (!indices.empty())
	{
		NLS::Base::PerformanceStageScope indexBufferScope(
			NLS::Base::PerformanceStageDomain::Prefab,
			"PrewarmMeshIndexBufferCreate",
			NLS::Base::PerformanceStageThread::Main);
		m_indexBuffer = std::make_unique<IndexBuffer>(
			const_cast<uint32_t*>(indices.data()),
			indices.size(),
			memoryUsage);
	}

	uint64_t vertexSize = sizeof(Vertex);

	NLS::Base::PerformanceStageScope vertexArrayScope(
		NLS::Base::PerformanceStageDomain::Prefab,
		"PrewarmMeshVertexArrayBind",
		NLS::Base::PerformanceStageThread::Main);
	m_vertexArray.BindAttribute(0, *m_vertexBuffer, EDataType::FLOAT, 3, vertexSize, 0);
	m_vertexArray.BindAttribute(1, *m_vertexBuffer, EDataType::FLOAT, 2, vertexSize, sizeof(float) * 3);
	m_vertexArray.BindAttribute(2, *m_vertexBuffer, EDataType::FLOAT, 3, vertexSize, sizeof(float) * 5);
	m_vertexArray.BindAttribute(3, *m_vertexBuffer, EDataType::FLOAT, 3, vertexSize, sizeof(float) * 8);
	m_vertexArray.BindAttribute(4, *m_vertexBuffer, EDataType::FLOAT, 3, vertexSize, sizeof(float) * 11);
}

void Mesh::ComputeBoundingSphere(const std::vector<Vertex>& vertices)
{
	m_boundingSphere = Render::ComputeBoundingSphere(vertices);
}

void Mesh::ComputeBounds(const std::vector<Vertex>& vertices)
{
	m_bounds = Render::ComputeBounds(vertices);
}

void Mesh::ExpandBoundsForUpdatedVertices(const std::vector<Vertex>& vertices)
{
	m_bounds = Render::UnionBounds(m_bounds, Render::ComputeBounds(vertices));
}

std::shared_ptr<NLS::Render::RHIMesh> Mesh::GetRHIMesh() const
{
	return m_rhiMesh;
}
}
