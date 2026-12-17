#include "Components/MeshFilter.h"
#include "Core/Filesystem/FileSystemQuery.h"

#include "Components/MeshRenderer.h"
#include "Core/ResourceManagement/MeshManager.h"
#include "Core/ServiceLocator.h"
#include "Debug/Logger.h"
#include "GameObject.h"
#include "PrimitiveFactory.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Serialize/ObjectReferenceResolver.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace NLS::Engine
{
namespace
{
NLS::Engine::ObjectIdentifier MakeMeshPathObjectIdentifier(const std::string& path)
{
    if (path.empty())
        return {};

    const auto guid = NLS::Guid::NewDeterministic("NLS.MeshReference:" + path);
    return NLS::Engine::ObjectIdentifier::Asset(
        NLS::Engine::AssetId(guid),
        NLS::Engine::MakeLocalIdentifierInFile(guid, path),
        path);
}

bool MeshArtifactPathExists(const std::string& path)
{
    if (path.empty())
        return false;

    std::error_code error;
    const auto resolvedPath = Core::MeshManager::ResolveResourcePath(path);
    return !resolvedPath.empty() &&
        NLS::Core::FilesystemQuery::IsRegularFile(resolvedPath).value &&
        NLS::Render::IsMeshArtifactFile(resolvedPath);
}

Render::Mesh* TryLoadCanonicalPrimitiveMesh(
    Core::MeshManager& meshManager,
    const std::string& path)
{
    const auto primitiveType = NLS::Engine::TryGetPrimitiveTypeFromMeshResourcePath(path);
    if (!primitiveType.has_value() || path != NLS::Engine::GetPrimitiveMeshResourcePath(*primitiveType))
        return nullptr;

    return meshManager.GetResource(path, true);
}
}

MeshFilter::MeshFilter() = default;

MeshFilter::MeshFilter(const MeshFilter& other)
    : mesh(other.mesh)
    , m_meshPath(other.m_meshPath)
{
    m_owner = nullptr;
}

MeshFilter& MeshFilter::operator=(const MeshFilter& other)
{
    if (this == &other)
        return *this;

    m_enabled = other.m_enabled;
    m_transientMesh.reset();
    mesh = other.mesh;
    m_meshPath = other.m_meshPath;
    m_failedMeshPath.clear();
    NotifyMeshChanged();
    return *this;
}

MeshFilter::~MeshFilter() = default;

void MeshFilter::NotifyMeshChanged()
{
    ++m_renderRevision;
    Component::MarkRenderStateChanged();
    if (m_owner)
    {
        if (auto meshRenderer = m_owner->GetComponent<MeshRenderer>())
            meshRenderer->UpdateMaterialList();
    }
}

uint64_t MeshFilter::GetRenderRevision() const
{
    return m_renderRevision;
}

void MeshFilter::SetMesh(Render::Mesh* p_mesh)
{
    m_transientMesh.reset();
    mesh = p_mesh;
    m_meshPath.clear();
    m_failedMeshPath.clear();
    NotifyMeshChanged();
}

void MeshFilter::SetMeshPath(const std::string& p_path)
{
    m_transientMesh.reset();
    mesh = {};
    m_meshPath = p_path;
    m_failedMeshPath.clear();

    if (p_path.empty())
    {
        NotifyMeshChanged();
        return;
    }

    if (!Core::ServiceLocator::Contains<Core::MeshManager>())
    {
        NotifyMeshChanged();
        return;
    }

    auto& meshManager = NLS_SERVICE(Core::MeshManager);
    auto* resolvedMesh = meshManager.GetResource(p_path, false);

    if (resolvedMesh == nullptr)
    {
        NotifyMeshChanged();
        return;
    }

    NLS::Engine::ObjectIdentifier existingMeshIdentifier;
    const bool meshAlreadyHasPersistentIdentity =
        NLS::Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
            resolvedMesh->GetInstanceID(),
            existingMeshIdentifier);
    auto identifier = MakeMeshPathObjectIdentifier(p_path);
    if (!meshAlreadyHasPersistentIdentity && identifier.IsValid())
    {
        const auto instanceID =
            NLS::Engine::PersistentManager::Instance().BindObjectIdentifier(*resolvedMesh, identifier);
        if (instanceID != NLS::Engine::InstanceID_None)
            mesh.SetInstanceID(instanceID);
    }

    SetResolvedMeshFromReference(resolvedMesh);
    m_meshPath = p_path;
}

void MeshFilter::SetResolvedMeshFromReference(Render::Mesh* p_mesh)
{
    if (p_mesh)
    {
        NLS::Engine::ObjectIdentifier identifier;
        if (NLS::Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
                mesh.GetInstanceID(),
                identifier) &&
            !NLS::Engine::BindResolvedObjectReference(*p_mesh, mesh))
        {
            return;
        }

        m_transientMesh.reset();
        if (mesh.Get() != p_mesh)
            mesh = p_mesh;
        if (NLS::Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
                mesh.GetInstanceID(),
                identifier))
        {
            m_meshPath = identifier.filePath;
        }
        m_failedMeshPath.clear();
    }
    else
    {
        m_transientMesh.reset();
        NLS::Engine::ObjectIdentifier identifier;
        if (NLS::Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
                mesh.GetInstanceID(),
                identifier))
        {
            m_meshPath = identifier.filePath;
        }
        m_failedMeshPath.clear();
    }
    NotifyMeshChanged();
}

void MeshFilter::SetResolvedTransientMeshFromReference(std::shared_ptr<Render::Mesh> p_mesh)
{
    auto* rawMesh = p_mesh.get();
    if (rawMesh)
    {
        NLS::Engine::ObjectIdentifier identifier;
        const bool hasPersistentIdentity =
            NLS::Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
                mesh.GetInstanceID(),
                identifier);
        const bool boundPersistentReference = !hasPersistentIdentity ||
            NLS::Engine::BindResolvedObjectReference(*rawMesh, mesh);

        m_transientMesh = std::move(p_mesh);
        if (boundPersistentReference && mesh.Get() != rawMesh)
            mesh = rawMesh;
        if (boundPersistentReference &&
            NLS::Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
                mesh.GetInstanceID(),
                identifier))
        {
            m_meshPath = identifier.filePath;
        }
        m_failedMeshPath.clear();
    }
    else
    {
        m_transientMesh.reset();
        mesh = {};
        m_meshPath.clear();
        m_failedMeshPath.clear();
    }
    NotifyMeshChanged();
}

bool MeshFilter::HasResolvedTransientMesh() const
{
    return m_transientMesh != nullptr;
}

std::shared_ptr<MeshFilter::Mesh> MeshFilter::GetResolvedTransientMesh() const
{
    return m_transientMesh;
}

Render::Mesh* MeshFilter::ResolveMesh()
{
    if (m_transientMesh)
        return m_transientMesh.get();

    if (auto* directMesh = mesh.Get())
        return directMesh;

    NLS::Engine::ObjectIdentifier identifier;
    if (NLS::Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
            mesh.GetInstanceID(),
            identifier) &&
        identifier.IsAsset())
    {
        const auto path = NLS::Engine::ResolveAssetReferencePath(identifier);
        if (path.empty())
            return nullptr;

        if (!Core::ServiceLocator::Contains<Core::MeshManager>())
            return nullptr;

        auto& meshManager = NLS_SERVICE(Core::MeshManager);
        auto* resolvedMesh = meshManager.GetResource(path, PathNamePersistentManager::Active() != nullptr);
        if (!resolvedMesh)
        {
            const auto primitiveType = NLS::Engine::TryGetPrimitiveTypeFromMeshResourcePath(path);
            if (primitiveType.has_value() && path == NLS::Engine::GetPrimitiveMeshResourcePath(*primitiveType))
                resolvedMesh = meshManager.GetResource(path, true);
        }
        if (!resolvedMesh)
        {
            if (m_failedMeshPath != path && !MeshArtifactPathExists(path))
                NLS_LOG_WARNING("Failed to resolve mesh filter mesh path during reflection load: " + path);
            m_failedMeshPath = path;
            return nullptr;
        }

        if (!NLS::Engine::BindResolvedObjectReference(*resolvedMesh, mesh))
            return nullptr;

        m_meshPath = path;
        m_failedMeshPath.clear();
        NotifyMeshChanged();
        return resolvedMesh;
    }

    if (m_meshPath.empty())
        return nullptr;

    if (!Core::ServiceLocator::Contains<Core::MeshManager>())
        return nullptr;

    auto& meshManager = NLS_SERVICE(Core::MeshManager);
    auto* resolvedMesh = meshManager.GetResource(m_meshPath, false);
    if (!resolvedMesh)
        resolvedMesh = TryLoadCanonicalPrimitiveMesh(meshManager, m_meshPath);
    if (!resolvedMesh)
        return nullptr;

    NLS::Engine::ObjectIdentifier existingMeshIdentifier;
    const bool meshAlreadyHasPersistentIdentity =
        NLS::Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
            resolvedMesh->GetInstanceID(),
            existingMeshIdentifier);
    auto meshPathIdentifier = MakeMeshPathObjectIdentifier(m_meshPath);
    if (!meshAlreadyHasPersistentIdentity && meshPathIdentifier.IsValid())
    {
        const auto meshPathInstanceID =
            NLS::Engine::PersistentManager::Instance().BindObjectIdentifier(*resolvedMesh, meshPathIdentifier);
        if (meshPathInstanceID != NLS::Engine::InstanceID_None)
            mesh.SetInstanceID(meshPathInstanceID);
    }

    SetResolvedMeshFromReference(resolvedMesh);
    return resolvedMesh;
}

std::string MeshFilter::GetModelPath() const
{
    return m_meshPath;
}

NLS::Engine::ObjectRef<MeshFilter::Mesh> MeshFilter::GetMeshReference() const
{
    return mesh;
}

void MeshFilter::SetMeshReference(NLS::Engine::ObjectRef<Mesh> p_reference)
{
    m_transientMesh.reset();
    mesh = p_reference;
    NLS::Engine::ObjectIdentifier identifier;
    if (NLS::Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(mesh.GetInstanceID(), identifier))
        SetModelPathHint(identifier.IsAsset() ? identifier.filePath : std::string{});
    else
        SetModelPathHint({});
}

void MeshFilter::SetMeshObjectIdentifier(const NLS::Engine::ObjectIdentifier& p_identifier)
{
    SetMeshObjectIdentifierInternal(p_identifier, true);
}

void MeshFilter::SetDeferredMeshObjectIdentifierHint(const NLS::Engine::ObjectIdentifier& p_identifier)
{
    SetMeshObjectIdentifierInternal(p_identifier, false);
}

void MeshFilter::SetMeshObjectIdentifierInternal(
    const NLS::Engine::ObjectIdentifier& p_identifier,
    const bool notify)
{
    m_transientMesh.reset();
    mesh = NLS::Engine::ObjectRef<Mesh>(
        NLS::Engine::PersistentManager::Instance().ObjectIdentifierToInstanceID(p_identifier));
    m_meshPath = p_identifier.IsAsset() ? p_identifier.filePath : std::string{};
    m_failedMeshPath.clear();
    if (notify)
        NotifyMeshChanged();
}

void MeshFilter::SetModelPath(const std::string& p_path)
{
    SetMeshPath(p_path);
}

void MeshFilter::SetModelPathHint(const std::string& p_path)
{
    m_transientMesh.reset();
    m_meshPath = p_path;
    m_failedMeshPath.clear();
    NotifyMeshChanged();
}
}
