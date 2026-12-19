#include "Rendering/SceneProxySourceRegistry.h"

#include "Components/LightComponent.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Components/SkyBoxComponent.h"
#include "Components/SpriteRendererComponent.h"
#include "Rendering/SpriteSceneRenderer.h"
#include "Rendering/SortingGroupCapture.h"
#include "Assets/SpriteProjectSettings.h"
#include "ECS/RenderWorld.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/MeshManager.h"
#include "Core/ResourceManagement/ResourceLifetimeRegistry.h"
#include "Core/ServiceLocator.h"
#include "GameObject.h"
#include "SceneSystem/Scene.h"
#include <Profiling/Profiler.h>

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <set>
#include <tuple>

namespace NLS::Engine
{
    namespace
    {
        template <typename T>
        [[nodiscard]] bool ValueEquals(const T& lhs, const T& rhs) noexcept
        {
            return std::memcmp(&lhs, &rhs, sizeof(T)) == 0;
        }

        struct TransformStamp
        {
            Maths::Matrix4 worldMatrix = Maths::Matrix4::Identity;
            Maths::Vector3 worldPosition {};
            Maths::Quaternion worldRotation = Maths::Quaternion::Identity;
            Maths::Vector3 worldScale {1.0f, 1.0f, 1.0f};
            uint64_t transformRevision = 0u;

            [[nodiscard]] bool HasSameWorldTransform(const TransformStamp& other) const noexcept
            {
                return ValueEquals(worldMatrix, other.worldMatrix) &&
                    ValueEquals(worldPosition, other.worldPosition) &&
                    ValueEquals(worldRotation, other.worldRotation) &&
                    ValueEquals(worldScale, other.worldScale);
            }

            [[nodiscard]] bool operator==(const TransformStamp& other) const noexcept
            {
                return transformRevision == other.transformRevision &&
                    HasSameWorldTransform(other);
            }
        };

        void CaptureMaterialRevisions(auto& stamp, const NLS::Render::Material* material)
        {
            if (!material)
                return;
            stamp.materialInstanceId = material->GetInstanceId();
            stamp.materialParameterRevision = material->GetParameterRevision();
            stamp.materialRenderStateRevision = material->GetRenderStateRevision();
            stamp.materialBindingRevision = material->GetBindingRevision();
        }

        struct PrimitiveStamp
        {
            uint64_t ownerInstanceId = 0u;
            uint64_t parentInstanceId = 0u;
            uint64_t ownerRenderRevision = 0u;
            uint64_t meshFilterRevision = 0u;
            uint64_t meshRendererRevision = 0u;
            uint64_t meshContentRevision = 0u;
            uint64_t materialInstanceId = 0u;
            uint64_t requestedMaterialInstanceId = 0u;
            uint64_t materialParameterRevision = 0u;
            uint64_t materialRenderStateRevision = 0u;
            uint64_t materialBindingRevision = 0u;
            NLS::Render::Mesh* mesh = nullptr;
            NLS::Render::Material* material = nullptr;
            bool hasExplicitMaterialPath = false;
            bool materialResolved = false;
            std::string requestedMaterialPath;
            std::string sourceObjectKey;
            Render::SpriteSortingScopesPtr sortingGroups;
            uint64_t hlodScopeRootInstanceId = 0u;
            std::string hlodScopeMetadata;
            uint32_t layer = 0u;
            uint8_t frustumBehaviour = 0u;
            bool ownerAlive = false;
            bool ownerActive = false;
            bool transientRenderingSuppressed = false;

            [[nodiscard]] bool PayloadEquals(const PrimitiveStamp& other) const noexcept
            {
                if (materialBindingRevision != other.materialBindingRevision)
                    return false;
                return ownerInstanceId == other.ownerInstanceId &&
                    parentInstanceId == other.parentInstanceId &&
                    meshFilterRevision == other.meshFilterRevision &&
                    meshRendererRevision == other.meshRendererRevision &&
                    meshContentRevision == other.meshContentRevision &&
                    materialInstanceId == other.materialInstanceId &&
                    requestedMaterialInstanceId == other.requestedMaterialInstanceId &&
                    materialParameterRevision == other.materialParameterRevision &&
                    materialRenderStateRevision == other.materialRenderStateRevision &&
                    mesh == other.mesh && material == other.material &&
                    hasExplicitMaterialPath == other.hasExplicitMaterialPath &&
                    materialResolved == other.materialResolved &&
                    requestedMaterialPath == other.requestedMaterialPath &&
                    sourceObjectKey == other.sourceObjectKey &&
                    Render::SpriteSortingScopesEqual(sortingGroups,other.sortingGroups) &&
                    hlodScopeRootInstanceId == other.hlodScopeRootInstanceId &&
                    hlodScopeMetadata == other.hlodScopeMetadata &&
                    layer == other.layer &&
                    frustumBehaviour == other.frustumBehaviour &&
                    ownerAlive == other.ownerAlive &&
                    ownerActive == other.ownerActive &&
                    transientRenderingSuppressed == other.transientRenderingSuppressed;
            }
        };

        struct LightStamp
        {
            uint64_t ownerInstanceId = 0u;
            uint64_t parentInstanceId = 0u;
            NLS::Render::ELightType type = NLS::Render::ELightType::POINT;
            Maths::Vector3 color {};
            float intensity = 0.0f;
            float range = 0.0f;
            float cutoff = 0.0f;
            float outerCutoff = 0.0f;
            Maths::Vector3 size {1.0f, 1.0f, 1.0f};
            bool ownerAlive = false;
            bool ownerActive = false;

            [[nodiscard]] bool PayloadEquals(const LightStamp& other) const noexcept
            {
                return ownerInstanceId == other.ownerInstanceId &&
                    parentInstanceId == other.parentInstanceId &&
                    type == other.type && ValueEquals(color, other.color) && intensity == other.intensity &&
                    range == other.range && cutoff == other.cutoff &&
                    outerCutoff == other.outerCutoff && ValueEquals(size, other.size) &&
                    ownerAlive == other.ownerAlive &&
                    ownerActive == other.ownerActive;
            }
        };

        struct SkyBoxStamp
        {
            uint64_t ownerInstanceId = 0u;
            const void* mesh = nullptr;
            uint64_t materialInstanceId = 0u;
            uint64_t materialParameterRevision = 0u;
            uint64_t materialRenderStateRevision = 0u;
            uint64_t materialBindingRevision = 0u;
            bool ownerAlive = false;
            bool ownerActive = false;

            [[nodiscard]] bool PayloadEquals(const SkyBoxStamp& other) const noexcept
            {
                const bool sameOwner = ownerInstanceId == other.ownerInstanceId && ownerAlive == other.ownerAlive && ownerActive == other.ownerActive;
                const bool sameResources = mesh == other.mesh && materialInstanceId == other.materialInstanceId;
                const bool sameState = materialParameterRevision == other.materialParameterRevision && materialRenderStateRevision == other.materialRenderStateRevision;
                return sameOwner && sameResources && sameState && materialBindingRevision == other.materialBindingRevision;
            }
        };

        [[nodiscard]] uint64_t AdvanceTransformRevision(const uint64_t revision) noexcept
        {
            const auto nextRevision = revision + 1u;
            return nextRevision != 0u ? nextRevision : 1u;
        }

        TransformStamp BuildTransformStamp(
            const GameObject& owner,
            const TransformStamp* previous = nullptr)
        {
            TransformStamp stamp;
            if (const auto* transform = owner.GetTransform())
            {
                stamp.worldMatrix = transform->GetWorldMatrix();
                stamp.worldPosition = transform->GetWorldPosition();
                stamp.worldRotation = transform->GetWorldRotation();
                stamp.worldScale = transform->GetWorldScale();
                stamp.transformRevision = transform->GetRenderRevision();
                if (const auto* scene = owner.GetScene(); scene && scene->IsPlaying() && scene->GetPhysicsSettings().interpolate)
                {
                    const auto presented = scene->CapturePhysicsPresentationTransform(owner);
                    stamp.worldMatrix = presented.worldMatrix;
                    stamp.worldPosition = presented.worldPosition;
                    stamp.worldRotation = presented.worldRotation;
                    stamp.worldScale = presented.worldScale;
                }
                if (previous != nullptr)
                {
                    stamp.transformRevision = stamp.HasSameWorldTransform(*previous)
                        ? previous->transformRevision
                        : AdvanceTransformRevision(previous->transformRevision);
                }
                else if (stamp.transformRevision == 0u)
                {
                    stamp.transformRevision = 1u;
                }
            }
            return stamp;
        }

        SceneProxyTransformState ToProxyTransform(const TransformStamp& stamp)
        {
            SceneProxyTransformState transform;
            transform.worldMatrix = stamp.worldMatrix;
            transform.worldPosition = stamp.worldPosition;
            transform.worldRotation = stamp.worldRotation;
            transform.worldScale = stamp.worldScale;
            transform.transformRevision = stamp.transformRevision;
            return transform;
        }

        std::shared_ptr<SceneProxyResourceBinding::MeshHandle> AcquireMeshHandle(
            const std::string& ownerToken,
            const std::string& path)
        {
            if (path.empty() ||
                !NLS::Core::ServiceLocator::Contains<NLS::Core::MeshManager>() ||
                !NLS::Core::ServiceLocator::Contains<NLS::Core::ResourceLifetimeRegistry>())
            {
                return {};
            }

            auto handle = std::make_shared<SceneProxyResourceBinding::MeshHandle>(
                NLS_SERVICE(NLS::Core::MeshManager).AcquireRegisteredMeshHandle(
                    NLS_SERVICE(NLS::Core::ResourceLifetimeRegistry),
                    ownerToken,
                    path));
            return handle->IsValid() ? handle : nullptr;
        }

        std::shared_ptr<SceneProxyResourceBinding::MaterialHandle> AcquireMaterialHandle(
            const std::string& ownerToken,
            const std::string& path)
        {
            if (path.empty() ||
                !NLS::Core::ServiceLocator::Contains<NLS::Core::MaterialManager>() ||
                !NLS::Core::ServiceLocator::Contains<NLS::Core::ResourceLifetimeRegistry>())
            {
                return {};
            }

            auto handle = std::make_shared<SceneProxyResourceBinding::MaterialHandle>(
                NLS_SERVICE(NLS::Core::MaterialManager).AcquireRegisteredMaterialHandle(
                    NLS_SERVICE(NLS::Core::ResourceLifetimeRegistry),
                    ownerToken,
                    path));
            return handle->IsValid() ? handle : nullptr;
        }

        SceneProxyResourceBinding BuildMeshResourceBinding(
            const std::string& ownerToken,
            NLS::Render::Mesh* mesh,
            NLS::Render::Material* material,
            const std::string& meshPath)
        {
            SceneProxyResourceBinding binding;
            binding.mesh = mesh;
            binding.material = material;
            binding.meshPath = meshPath;
            binding.meshHandle = AcquireMeshHandle(ownerToken, meshPath);
            binding.materialPath = material != nullptr ? material->path : std::string {};
            binding.materialHandle = AcquireMaterialHandle(ownerToken, binding.materialPath);
            binding.meshContentRevision = mesh != nullptr ? mesh->GetContentRevision() : 0u;
            CaptureMaterialRevisions(binding, material);
            binding.valid = mesh != nullptr && material != nullptr &&
                material->IsValid();
            return binding;
        }

        SceneProxyResourceBinding BuildSkyBoxResourceBinding(
            const std::string& ownerToken,
            NLS::Render::Mesh* mesh,
            NLS::Render::Material* material)
        {
            SceneProxyResourceBinding binding;
            binding.mesh = mesh;
            binding.material = material;
            binding.materialPath = material != nullptr ? material->path : std::string {};
            binding.materialHandle = AcquireMaterialHandle(ownerToken, binding.materialPath);
            binding.meshContentRevision = mesh != nullptr ? mesh->GetContentRevision() : 0u;
            CaptureMaterialRevisions(binding, material);
            binding.valid = mesh != nullptr && material != nullptr && material->IsValid();
            return binding;
        }

        struct HLODScopeSource
        {
            uint64_t rootInstanceId = 0u;
            std::string metadata;
        };

        HLODScopeSource ResolveHLODScope(const GameObject& owner)
        {
            for (const GameObject* candidate = &owner;
                 candidate != nullptr;
                 candidate = candidate->GetParent())
            {
                if (!candidate->GetLargeSceneHLODMetadata().empty())
                {
                    return {
                        static_cast<uint64_t>(candidate->GetInstanceID()),
                        candidate->GetLargeSceneHLODMetadata()
                    };
                }
            }
            return {};
        }

        void PopulatePrimitivePayload(
            SceneProxyPayload& payload,
            const PrimitiveStamp& stamp,
            const MeshRenderer& meshRenderer,
            const MeshFilter* meshFilter,
            const std::shared_ptr<NLS::Render::Mesh>& sectionView,
            size_t section,
            const std::string& ownerToken)
        {
            payload.kind = SceneProxyKind::Primitive;
            payload.ownerInstanceId = stamp.ownerInstanceId;
            payload.parentInstanceId = stamp.parentInstanceId;
            payload.sourceObjectKey = stamp.sourceObjectKey;
            payload.distanceFieldNode = meshRenderer.gameobject()->GetSourceObjectKey();
            payload.sortingGroups=stamp.sortingGroups;
            payload.hlodScopeRootInstanceId = stamp.hlodScopeRootInstanceId;
            payload.hlodScopeMetadata = stamp.hlodScopeMetadata;
            payload.resources = BuildMeshResourceBinding(
                ownerToken,
                stamp.mesh,
                stamp.material,
                meshFilter != nullptr ? meshFilter->GetModelPath() : std::string {});
            payload.resources.hasExplicitMaterialPath = stamp.hasExplicitMaterialPath;
            if (sectionView)
                payload.resources.transientMeshOwner = sectionView;
            else if (meshFilter)
                payload.resources.transientMeshOwner = meshFilter->GetResolvedTransientMesh();
            payload.resources.materialResolved = stamp.materialResolved;
            payload.resources.requestedMaterialPath = stamp.requestedMaterialPath;
            payload.resources.requestedMaterialInstanceId = stamp.requestedMaterialInstanceId;
            payload.modelBoundingSphere = stamp.mesh != nullptr
                ? stamp.mesh->GetBoundingSphere()
                : NLS::Render::BoundingSphere {};
            payload.customBoundingSphere = meshRenderer.GetCustomBoundingSphere();
            payload.modelBounds = stamp.mesh != nullptr
                ? stamp.mesh->GetBounds()
                : NLS::Render::Bounds {};
            payload.userMatrix = meshRenderer.GetUserMatrix();
            payload.affectDistanceField = meshRenderer.GetAffectDistanceField() && section == 0;
            payload.distanceFieldMostlyStatic = meshRenderer.GetDistanceFieldMostlyStatic();
            payload.layer = stamp.layer;
            payload.ownerRenderRevision = stamp.ownerRenderRevision;
            payload.meshRendererRenderRevision = stamp.meshRendererRevision;
            payload.ownerAlive = stamp.ownerAlive;
            payload.ownerActive = stamp.ownerActive;
            payload.transientRenderingSuppressed = stamp.transientRenderingSuppressed;
            payload.frustumBehaviour = stamp.frustumBehaviour;
        }
    }

    struct SceneProxySourceRegistry::Impl final
    {
        struct CollectionStamp final
        {
            uint64_t sceneId = 0u;
            uint64_t sceneRevision = 0u;
            uint64_t fastAccessRevision = 0u;
            uint64_t physicsRevision3D = 0u, physicsRevision2D = 0u;
            uint64_t meshMutationEpoch = 0u;
            uint64_t materialMutationEpoch = 0u;
            const NLS::Render::Material* defaultMaterial = nullptr;
            const NLS::Render::Material* overrideMaterial = nullptr;
            const LargeSceneSettings* largeSceneSettings = nullptr;
            bool requireExplicitMaterialTextures = false;
            std::shared_ptr<const Core::SpriteSortingLayers> sortingLayers;
            bool allowDefaultMaterialForUnresolvedExplicitMaterials = false;

            [[nodiscard]] bool operator==(const CollectionStamp& other) const noexcept = default;
        };

        struct PrimitiveKey
        {
            const MeshRenderer* renderer;
            size_t section;

            bool operator==(const PrimitiveKey&) const = default;
        };

        struct PrimitiveHash
        {
            size_t operator()(const PrimitiveKey& key) const noexcept
            {
                return std::hash<const void*>{}(key.renderer) ^ (key.section * 0x9e3779b9u);
            }
        };

        struct PrimitiveEntry
        {
            SceneProxyHandle handle;
            TransformStamp transform;
            PrimitiveStamp stamp;
        };

        struct LightEntry
        {
            SceneProxyHandle handle;
            TransformStamp transform;
            LightStamp stamp;
        };

        struct SkyBoxEntry
        {
            SceneProxyHandle handle;
            TransformStamp transform;
            SkyBoxStamp stamp;
        };

        uint64_t sceneId = 0u;
        uint32_t nextProxyIndex = 0u;
        std::unordered_map<PrimitiveKey, PrimitiveEntry, PrimitiveHash> primitives;
        std::unordered_map<const void*, LightEntry> lights;
        std::unordered_map<const void*, SkyBoxEntry> skyboxes;
        std::unordered_map<const void*, std::shared_ptr<const SpriteRenderProxy>> sprites;
        struct NativeEntry
        {
            SceneProxyHandle handle;
            SceneProxyPayload payload;
            SceneProxyTransformState transform;
        };
        std::map<std::tuple<uint64_t,uint32_t,uint32_t>, NativeEntry> nativePrimitives;
        CollectionStamp lastCollectionStamp;
        uint64_t collectionScanCount = 0u;
        bool hasLastCollectionStamp = false;

        SceneProxyHandle AllocateHandle()
        {
            SceneProxyHandle handle;
            handle.sceneId = sceneId;
            handle.index = nextProxyIndex++;
            handle.generation = 1u;
            return handle;
        }

        void ResetForScene(const uint64_t newSceneId)
        {
            if (sceneId != newSceneId)
            {
                primitives.clear();
                lights.clear();
                skyboxes.clear();
                sprites.clear();
                nativePrimitives.clear();
                nextProxyIndex = 0u;
                sceneId = newSceneId;
                hasLastCollectionStamp = false;
            }
        }
    };

    SceneProxySourceRegistry::SceneProxySourceRegistry()
        : m_impl(std::make_unique<Impl>())
    {
    }

    SceneProxySourceRegistry::~SceneProxySourceRegistry() = default;

    void SceneProxySourceRegistry::Reset()
    {
        m_impl->primitives.clear();
        m_impl->lights.clear();
        m_impl->skyboxes.clear();
        m_impl->sprites.clear();
        m_impl->nativePrimitives.clear();
        m_impl->nextProxyIndex = 0u;
        m_impl->sceneId = 0u;
        m_impl->lastCollectionStamp = {};
        m_impl->collectionScanCount = 0u;
        m_impl->hasLastCollectionStamp = false;
    }

    std::vector<std::shared_ptr<const SpriteRenderProxy>> SceneProxySourceRegistry::CaptureSprites(Scene& scene)
    {
        NLS_PROFILE_NAMED_SCOPE("Sprite2D::CaptureSceneProxies");
        m_impl->ResetForScene(scene.GetInstanceID());
        std::vector<std::shared_ptr<const SpriteRenderProxy>> result;
        std::unordered_set<const void*> live;
        const auto& components=scene.GetFastAccessComponents().sprites;
        const auto capturedSprites=CaptureSpriteRenderProxies(components);
        result.reserve(components.size());live.reserve(components.size());
        for(size_t index=0;index<components.size();++index)
        {
            auto* component=components[index];
            if(!component||!component->IsActiveAndEnabled())continue;
            auto captured=capturedSprites[index];if(!captured)continue;
            live.insert(component);auto& previous=m_impl->sprites[component];
            if(!previous||previous->sprite!=captured->sprite||previous->program!=captured->program||previous->texture!=captured->texture||
                previous->ownerId!=captured->ownerId||previous->color!=captured->color||previous->flipX!=captured->flipX||previous->flipY!=captured->flipY||
                previous->layerOrder!=captured->layerOrder||previous->orderInLayer!=captured->orderInLayer||previous->visibilityLayer!=captured->visibilityLayer||
                previous->sortFromPivot!=captured->sortFromPivot||!Render::SpriteSortingScopesEqual(previous->sortingGroups,captured->sortingGroups)||
                previous->sliced!=captured->sliced||previous->tiled!=captured->tiled||previous->size!=captured->size||
                previous->sampler.minFilter!=captured->sampler.minFilter||previous->sampler.magFilter!=captured->sampler.magFilter||
                !ValueEquals(previous->world,captured->world))previous=std::move(captured);
            result.push_back(previous);
        }
        std::erase_if(m_impl->sprites,[&](const auto& entry){return !live.contains(entry.first);});
        for (const auto& frame : CaptureSceneRenderSnapshots(scene))
            result.insert(result.end(), frame->sprites.begin(), frame->sprites.end());
        return result;
    }

    SceneProxyUpdateBatch SceneProxySourceRegistry::Collect(
        Scene& scene,
        const SceneProxyExtractionOptions& options,
        const uint64_t frameId)
    {
        m_impl->ResetForScene(scene.GetInstanceID());

        SceneProxyUpdateBatch batch;
        batch.frameId = frameId;
        batch.sceneId = m_impl->sceneId;
        batch.sceneRevision = scene.GetRenderContentRevision();

        Impl::CollectionStamp collectionStamp;
        collectionStamp.sceneId = batch.sceneId;
        collectionStamp.sceneRevision = batch.sceneRevision;
        collectionStamp.fastAccessRevision = scene.GetFastAccessComponentsRevision();
        if (scene.IsPlaying() && scene.GetPhysicsSettings().interpolate)
        {
            if (const auto world = scene.PeekPhysicsWorld()) collectionStamp.physicsRevision3D = world->GetRevision();
            if (const auto world = scene.PeekPhysicsWorld2D()) collectionStamp.physicsRevision2D = world->GetRevision();
        }
        collectionStamp.meshMutationEpoch = NLS::Render::Mesh::GetGlobalMutationEpoch();
        collectionStamp.materialMutationEpoch = NLS::Render::Material::GetGlobalMutationEpoch();
        collectionStamp.sortingLayers=CaptureSpriteSortingLayers();
        collectionStamp.defaultMaterial = options.defaultMaterial;
        collectionStamp.overrideMaterial = options.overrideMaterial;
        collectionStamp.largeSceneSettings = options.largeSceneSettings;
        collectionStamp.requireExplicitMaterialTextures = options.requireExplicitMaterialTextures;
        collectionStamp.allowDefaultMaterialForUnresolvedExplicitMaterials =
            options.allowDefaultMaterialForUnresolvedExplicitMaterials;
        if (m_impl->hasLastCollectionStamp &&
            m_impl->lastCollectionStamp == collectionStamp)
        {
            return batch;
        }
        ++m_impl->collectionScanCount;

        const auto& fastAccess = scene.GetFastAccessComponents();
        SortingGroupCaptureContext sortingGroups(collectionStamp.sortingLayers);
        std::unordered_set<Impl::PrimitiveKey, Impl::PrimitiveHash> livePrimitives;
        std::unordered_set<const void*> liveLights;
        std::unordered_set<const void*> liveSkyBoxes;
        livePrimitives.reserve(fastAccess.modelRenderers.size());
        liveLights.reserve(fastAccess.lights.size());
        liveSkyBoxes.reserve(fastAccess.skyboxs.size());

        const auto makeOwnerToken = [this](const SceneProxyHandle handle)
        {
            return std::string("SceneProxy:") + std::to_string(handle.sceneId) + ":" +
                std::to_string(handle.index);
        };

        for (auto* meshRenderer : fastAccess.modelRenderers)
        {
            if (meshRenderer == nullptr)
                continue;

            auto* owner = meshRenderer->gameobject();
            if (owner == nullptr || !owner->IsAlive() || meshRenderer->IsTransientRenderingSuppressed())
                continue;

            auto* meshFilter = owner->GetComponent<MeshFilter>();
            auto* model = meshFilter != nullptr ? meshFilter->ResolveMesh() : nullptr;
            const auto materialPaths = meshRenderer->GetMaterialPaths();
            const auto hlodScope = ResolveHLODScope(*owner);
            const auto sectionCount = model ? model->GetSubMeshCount() : 1u;
            for (size_t section = 0; section < sectionCount; ++section)
            {
                const Impl::PrimitiveKey key{meshRenderer, section};
                livePrimitives.insert(key);
                auto sectionView = model ? model->GetSubMeshView(section) : nullptr;
                auto* mesh = sectionView ? sectionView.get() : model;
                const size_t materialIndex = mesh != nullptr ? mesh->GetMaterialIndex() : 0u;
                const bool hasExplicitMaterialPath = materialIndex < materialPaths.size() && !materialPaths[materialIndex].empty();
                const std::string requestedMaterialPath = hasExplicitMaterialPath ? materialPaths[materialIndex] : std::string{};
                auto* material = options.overrideMaterial;
                if (material == nullptr && mesh != nullptr)
                    material = meshRenderer->ResolveMaterialAtIndex(mesh->GetMaterialIndex());
                const uint64_t requestedMaterialInstanceId = material != nullptr ? material->GetInstanceId() : 0u;
                const bool materialResolved = material != nullptr && material->IsValid();
                if (!materialResolved && hasExplicitMaterialPath && !options.allowDefaultMaterialForUnresolvedExplicitMaterials)
                {
                    material = nullptr;
                }
                else if (!materialResolved)
                    material = options.defaultMaterial;

                PrimitiveStamp stamp;
                stamp.ownerInstanceId = static_cast<uint64_t>(owner->GetInstanceID());
                stamp.parentInstanceId = owner->GetParent() != nullptr ? static_cast<uint64_t>(owner->GetParent()->GetInstanceID()) : 0u;
                stamp.ownerRenderRevision = owner->GetRenderStateRevision();
                stamp.meshFilterRevision = meshFilter != nullptr ? meshFilter->GetRenderRevision() : 0u;
                stamp.meshRendererRevision = meshRenderer->GetRenderRevision();
                stamp.meshContentRevision = model != nullptr ? model->GetContentRevision() : 0u;
                CaptureMaterialRevisions(stamp, material);
                stamp.mesh = mesh;
                stamp.material = material;
                stamp.hasExplicitMaterialPath = hasExplicitMaterialPath;
                stamp.materialResolved = materialResolved;
                stamp.requestedMaterialPath = requestedMaterialPath;
                stamp.requestedMaterialInstanceId = requestedMaterialInstanceId;
                stamp.sourceObjectKey = owner->GetSourceObjectKey();
                if (sectionView && !stamp.sourceObjectKey.empty() && !hlodScope.metadata.empty())
                    stamp.sourceObjectKey += ":primitive:" + std::to_string(section);
                stamp.sortingGroups = sortingGroups.Capture(*owner);
                stamp.hlodScopeRootInstanceId = hlodScope.rootInstanceId;
                stamp.hlodScopeMetadata = hlodScope.metadata;
                stamp.layer = static_cast<uint32_t>(std::clamp(owner->GetLayer(), 0, 31));
                stamp.frustumBehaviour = static_cast<uint8_t>(meshRenderer->GetFrustumBehaviour());
                stamp.ownerAlive = owner->IsAlive();
                stamp.ownerActive = owner->IsActive();
                stamp.transientRenderingSuppressed = meshRenderer->IsTransientRenderingSuppressed();

                const auto found = m_impl->primitives.find(key);
                if (found == m_impl->primitives.end())
                {
                    const auto handle = m_impl->AllocateHandle();
                    const auto ownerToken = makeOwnerToken(handle);
                    SceneProxyPayload payload;
                    PopulatePrimitivePayload(
                        payload,
                        stamp,
                        *meshRenderer,
                        meshFilter,
                        sectionView,
                        section,
                        ownerToken);

                    const auto transform = BuildTransformStamp(*owner);
                    batch.commands.push_back({SceneProxyCommandKind::Add, handle, std::move(payload), ToProxyTransform(transform)});
                    m_impl->primitives.emplace(key, Impl::PrimitiveEntry{handle, transform, stamp});
                    continue;
                }

                const auto transform = BuildTransformStamp(*owner, &found->second.transform);
                if (found->second.stamp.PayloadEquals(stamp))
                {
                    if (!(found->second.transform == transform))
                    {
                        batch.commands.push_back({SceneProxyCommandKind::UpdateTransform, found->second.handle, {}, ToProxyTransform(transform)});
                        found->second.transform = transform;
                    }
                    continue;
                }

                const auto ownerToken = makeOwnerToken(found->second.handle);
                SceneProxyPayload payload;
                PopulatePrimitivePayload(
                    payload,
                    stamp,
                    *meshRenderer,
                    meshFilter,
                    sectionView,
                    section,
                    ownerToken);
                batch.commands.push_back({SceneProxyCommandKind::UpdatePayload, found->second.handle, std::move(payload), ToProxyTransform(transform)});
                found->second.stamp = stamp;
                found->second.transform = transform;
            }
        }

        for (auto* light : fastAccess.lights)
        {
            if (light == nullptr)
                continue;

            liveLights.insert(light);
            auto* owner = light->gameobject();
            if (owner == nullptr || !owner->IsAlive())
            {
                const auto found = m_impl->lights.find(light);
                if (found != m_impl->lights.end())
                {
                    batch.commands.push_back({ SceneProxyCommandKind::Remove, found->second.handle });
                    m_impl->lights.erase(found);
                }
                continue;
            }

            LightStamp stamp;
            stamp.ownerInstanceId = static_cast<uint64_t>(owner->GetInstanceID());
            stamp.parentInstanceId = owner->GetParent() != nullptr
                ? static_cast<uint64_t>(owner->GetParent()->GetInstanceID())
                : 0u;
            stamp.type = light->GetLightType();
            stamp.color = light->GetColor();
            stamp.intensity = light->GetIntensity();
            stamp.range = light->GetRange();
            stamp.cutoff = light->GetCutoff();
            stamp.outerCutoff = light->GetOuterCutoff();
            stamp.size = light->GetSize();
            stamp.ownerAlive = owner->IsAlive();
            stamp.ownerActive = owner->IsActive();

            const auto found = m_impl->lights.find(light);
            if (found == m_impl->lights.end())
            {
                const auto handle = m_impl->AllocateHandle();
                SceneProxyPayload payload;
                payload.kind = SceneProxyKind::Light;
                payload.ownerInstanceId = stamp.ownerInstanceId;
                payload.parentInstanceId = stamp.parentInstanceId;
                payload.ownerAlive = stamp.ownerAlive;
                payload.ownerActive = stamp.ownerActive;
                payload.light = SceneProxyLightData {
                    stamp.type,
                    stamp.color,
                    stamp.intensity,
                    stamp.range,
                    stamp.cutoff,
                    stamp.outerCutoff,
                    stamp.size };
                const auto transform = BuildTransformStamp(*owner);
                batch.commands.push_back({ SceneProxyCommandKind::Add, handle, std::move(payload), ToProxyTransform(transform) });
                m_impl->lights.emplace(light, Impl::LightEntry { handle, transform, stamp });
                continue;
            }

            const auto transform = BuildTransformStamp(*owner, &found->second.transform);
            if (found->second.stamp.PayloadEquals(stamp))
            {
                if (!(found->second.transform == transform))
                {
                    batch.commands.push_back({ SceneProxyCommandKind::UpdateTransform, found->second.handle, {}, ToProxyTransform(transform) });
                    found->second.transform = transform;
                }
                continue;
            }

            SceneProxyPayload payload;
            payload.kind = SceneProxyKind::Light;
            payload.ownerInstanceId = stamp.ownerInstanceId;
            payload.parentInstanceId = stamp.parentInstanceId;
            payload.ownerAlive = stamp.ownerAlive;
            payload.ownerActive = stamp.ownerActive;
            payload.light = SceneProxyLightData {
                stamp.type,
                stamp.color,
                stamp.intensity,
                stamp.range,
                stamp.cutoff,
                stamp.outerCutoff,
                stamp.size };
            batch.commands.push_back({ SceneProxyCommandKind::UpdatePayload, found->second.handle, std::move(payload), ToProxyTransform(transform) });
            found->second.stamp = stamp;
            found->second.transform = transform;
        }

        for (auto* skybox : fastAccess.skyboxs)
        {
            if (skybox == nullptr)
                continue;

            liveSkyBoxes.insert(skybox);
            auto* owner = skybox->gameobject();
            if (owner == nullptr || !owner->IsAlive())
            {
                const auto found = m_impl->skyboxes.find(skybox);
                if (found != m_impl->skyboxes.end())
                {
                    batch.commands.push_back({ SceneProxyCommandKind::Remove, found->second.handle });
                    m_impl->skyboxes.erase(found);
                }
                continue;
            }

            SkyBoxStamp stamp;
            stamp.ownerInstanceId = static_cast<uint64_t>(owner->GetInstanceID());
            stamp.mesh = skybox->GetMesh();
            CaptureMaterialRevisions(stamp, skybox->GetMaterial());
            stamp.ownerAlive = owner->IsAlive();
            stamp.ownerActive = owner->IsActive();

            const auto found = m_impl->skyboxes.find(skybox);
            if (found == m_impl->skyboxes.end())
            {
                const auto handle = m_impl->AllocateHandle();
                const auto ownerToken = makeOwnerToken(handle);
                SceneProxyPayload payload;
                payload.kind = SceneProxyKind::SkyBox;
                payload.ownerInstanceId = stamp.ownerInstanceId;
                payload.ownerAlive = stamp.ownerAlive;
                payload.ownerActive = stamp.ownerActive;
                payload.resources = BuildSkyBoxResourceBinding(ownerToken, skybox->GetMesh(), skybox->GetMaterial());
                const auto transform = BuildTransformStamp(*owner);
                batch.commands.push_back({ SceneProxyCommandKind::Add, handle, std::move(payload), ToProxyTransform(transform) });
                m_impl->skyboxes.emplace(skybox, Impl::SkyBoxEntry { handle, transform, stamp });
                continue;
            }

            const auto transform = BuildTransformStamp(*owner, &found->second.transform);
            if (found->second.stamp.PayloadEquals(stamp))
            {
                if (!(found->second.transform == transform))
                {
                    batch.commands.push_back({ SceneProxyCommandKind::UpdateTransform, found->second.handle, {}, ToProxyTransform(transform) });
                    found->second.transform = transform;
                }
                continue;
            }

            const auto ownerToken = makeOwnerToken(found->second.handle);
            SceneProxyPayload payload;
            payload.kind = SceneProxyKind::SkyBox;
            payload.ownerInstanceId = stamp.ownerInstanceId;
            payload.ownerAlive = stamp.ownerAlive;
            payload.ownerActive = stamp.ownerActive;
            payload.resources = BuildSkyBoxResourceBinding(ownerToken, skybox->GetMesh(), skybox->GetMaterial());
            batch.commands.push_back({ SceneProxyCommandKind::UpdatePayload, found->second.handle, std::move(payload), ToProxyTransform(transform) });
            found->second.stamp = stamp;
            found->second.transform = transform;
        }

        for (auto iterator = m_impl->primitives.begin(); iterator != m_impl->primitives.end();)
        {
            if (livePrimitives.find(iterator->first) == livePrimitives.end())
            {
                batch.commands.push_back({ SceneProxyCommandKind::Remove, iterator->second.handle });
                iterator = m_impl->primitives.erase(iterator);
            }
            else
            {
                ++iterator;
            }
        }
        for (auto iterator = m_impl->lights.begin(); iterator != m_impl->lights.end();)
        {
            if (liveLights.find(iterator->first) == liveLights.end())
            {
                batch.commands.push_back({ SceneProxyCommandKind::Remove, iterator->second.handle });
                iterator = m_impl->lights.erase(iterator);
            }
            else
            {
                ++iterator;
            }
        }
        for (auto iterator = m_impl->skyboxes.begin(); iterator != m_impl->skyboxes.end();)
        {
            if (liveSkyBoxes.find(iterator->first) == liveSkyBoxes.end())
            {
                batch.commands.push_back({ SceneProxyCommandKind::Remove, iterator->second.handle });
                iterator = m_impl->skyboxes.erase(iterator);
            }
            else
            {
                ++iterator;
            }
        }

        std::set<std::tuple<uint64_t,uint32_t,uint32_t>> liveNative;
        for (const auto& frame : CaptureSceneRenderSnapshots(scene)) for (const auto& record : frame->meshes)
        {
            const auto key = std::make_tuple(record.entity.world, record.entity.index, record.entity.generation);
            liveNative.insert(key);
            auto payload = record.payload;
            if (options.overrideMaterial || (!payload.resources.hasExplicitMaterialPath && options.defaultMaterial))
            {
                auto* material = options.overrideMaterial ? options.overrideMaterial : options.defaultMaterial;
                auto resources = BuildMeshResourceBinding("ECSOverride:" + std::to_string(payload.ownerInstanceId),
                    payload.resources.mesh, material, payload.resources.meshPath);
                resources.meshHandle = payload.resources.meshHandle;
                resources.transientMeshOwner = payload.resources.transientMeshOwner;
                payload.resources = std::move(resources);
            }
            CaptureMaterialRevisions(payload.resources, payload.resources.material);
            auto found = m_impl->nativePrimitives.find(key);
            if (found == m_impl->nativePrimitives.end())
            {
                const auto handle = m_impl->AllocateHandle();
                batch.commands.push_back({SceneProxyCommandKind::Add, handle, payload, record.transform});
                m_impl->nativePrimitives.emplace(key, Impl::NativeEntry{handle,std::move(payload),record.transform});
                continue;
            }
            auto& previous = found->second;
            const bool samePayload = previous.payload.resources == payload.resources && previous.payload.layer == payload.layer &&
                Render::SpriteSortingScopesEqual(previous.payload.sortingGroups,payload.sortingGroups) &&
                previous.payload.frustumBehaviour == payload.frustumBehaviour && previous.payload.customBoundingSphere.position == payload.customBoundingSphere.position &&
                previous.payload.customBoundingSphere.radius == payload.customBoundingSphere.radius &&
                previous.payload.affectDistanceField == payload.affectDistanceField && previous.payload.distanceFieldMostlyStatic == payload.distanceFieldMostlyStatic &&
                ValueEquals(previous.payload.userMatrix,payload.userMatrix);
            if (!samePayload)
                batch.commands.push_back({SceneProxyCommandKind::UpdatePayload,previous.handle,payload,record.transform});
            else if (!ValueEquals(previous.transform.worldMatrix,record.transform.worldMatrix))
                batch.commands.push_back({SceneProxyCommandKind::UpdateTransform,previous.handle,{},record.transform});
            previous.payload = std::move(payload); previous.transform = record.transform;
        }
        for (auto entry = m_impl->nativePrimitives.begin(); entry != m_impl->nativePrimitives.end();)
        {
            if (liveNative.contains(entry->first)) { ++entry; continue; }
            batch.commands.push_back({SceneProxyCommandKind::Remove,entry->second.handle});
            entry = m_impl->nativePrimitives.erase(entry);
        }
        // Keep source identities in the change stamps. Only the published commands cross threads.
        for (auto& command : batch.commands)
        {
            auto& resources = command.payload.resources;
            if (resources.material == nullptr)
                continue;
            resources.materialSnapshot = resources.material->CaptureRenderSnapshot();
            resources.material = resources.materialSnapshot.get();
        }
        m_impl->lastCollectionStamp = collectionStamp;
        m_impl->hasLastCollectionStamp = true;
        return batch;
    }

    size_t SceneProxySourceRegistry::GetTrackedPrimitiveProxyCount() const
    {
        return m_impl->primitives.size() + m_impl->nativePrimitives.size();
    }

    size_t SceneProxySourceRegistry::GetTrackedLightProxyCount() const
    {
        return m_impl->lights.size();
    }

    size_t SceneProxySourceRegistry::GetTrackedSkyBoxProxyCount() const
    {
        return m_impl->skyboxes.size();
    }

    uint64_t SceneProxySourceRegistry::GetCollectionScanCountForTesting() const
    {
        return m_impl->collectionScanCount;
    }
}
