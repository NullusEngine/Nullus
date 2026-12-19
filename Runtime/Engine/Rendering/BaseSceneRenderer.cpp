#include "Rendering/SortingGroupCapture.h"
#include "Containers/Map.h"
#include <Rendering/Data/LightingDescriptor.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <exception>
#include <filesystem>
#include <functional>
#include <fstream>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "Math/Vector2.h"
#include "Math/Vector4.h"
#include "Debug/Logger.h"
#include "Rendering/BaseSceneRenderer.h"
#include "Rendering/FrameGraph/RdgParityCheck.h"

#include <Rendering/Context/TransparentSubmission.h>
#include <cmath>
#include "Assets/SpriteProjectSettings.h"
#include "Rendering/SceneRenderStoreRegistry.h"
#include "Rendering/SceneProxySourceRegistry.h"
#include "Rendering/Assets/DistanceFieldArtifact.h"
#include "Rendering/Assets/DistanceFieldSourceAccess.h"
#include "Rendering/EngineDrawableDescriptor.h"
#include "Rendering/EngineFrameObjectBindingProvider.h"
#include "Rendering/LargeSceneSettings.h"
#include "Rendering/LightGridPrepass.h"
#include "Rendering/SceneLightingProvider.h"
#include "Rendering/SceneOcclusion.h"
#include "Rendering/ParticleSpriteMaterial.h"
#include "Rendering/SceneVisibilityPipeline.h"
#include "Rendering/SceneObjectIndexAllocator.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ResourceManagement/TextureManager.h"
#include "Core/ServiceLocator.h"
#include "Assets/ImportedAssetDB.h"
#include "Serialize/PathNamePersistentManager.h"
#include "Assets/ArtifactManifest.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Context/RenderScenePackageBuilder.h"
#include "Rendering/Context/RenderScenePackage.h"
#include "Rendering/Context/RenderCommandPipe.h"
#include "Rendering/Context/RenderingThreadSystem.h"
#include "Rendering/FrameGraph/ExternalResourceBridge.h"
#include "Rendering/FrameGraph/SceneRenderGraphBuilderDeferred.h"
#include "Rendering/Data/ObjectDataLimits.h"
#include "Rendering/Settings/EngineDiagnosticsSettings.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Assets/MaterialAsset.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Resources/Shader.h"
#include "Profiling/Profiler.h"
#include "Components/MeshRenderer.h"
#include "Components/TransformComponent.h"
#include "SceneSystem/Scene.h"

namespace NLS::Engine
{
namespace
{
		template <typename Compare>
		void SortSceneDrawables(BaseSceneRenderer::SceneDrawables& drawables, Compare compare)
		{
		std::stable_sort(
			drawables.begin(),
			drawables.end(),
			[compare](const auto& lhs, const auto& rhs)
			{
				return compare(lhs.first, rhs.first);
			});
	}

		struct LoadedSceneFallbackShader
		{
			NLS::Render::Shader* shader = nullptr;
			std::string resourcePath;
		};

		struct VisibleMaterialTexturePumpState
		{
			size_t opaqueCursor = 0u;
			size_t decalCursor = 0u;
			size_t transparentCursor = 0u;
			size_t opaqueScannedSinceLastRequest = 0u;
			size_t decalScannedSinceLastRequest = 0u;
			size_t transparentScannedSinceLastRequest = 0u;
			size_t opaqueLastCount = 0u;
			size_t decalLastCount = 0u;
			size_t transparentLastCount = 0u;
			bool lastPumpCompletedFullScan = false;
		};

		std::mutex& VisibleMaterialTexturePumpStatesMutex()
		{
			static std::mutex mutex;
			return mutex;
		}

		NLS::Map<const BaseSceneRenderer*, VisibleMaterialTexturePumpState, NLS::Base::AllocationCategory::Rendering>& VisibleMaterialTexturePumpStates()
		{
			static NLS::Map<const BaseSceneRenderer*, VisibleMaterialTexturePumpState, NLS::Base::AllocationCategory::Rendering> states;
			return states;
		}

		VisibleMaterialTexturePumpState GetVisibleMaterialTexturePumpState(const BaseSceneRenderer& renderer)
		{
			std::lock_guard lock(VisibleMaterialTexturePumpStatesMutex());
			return VisibleMaterialTexturePumpStates()[&renderer];
		}

		void StoreVisibleMaterialTexturePumpState(
			const BaseSceneRenderer& renderer,
			const VisibleMaterialTexturePumpState& state)
		{
			std::lock_guard lock(VisibleMaterialTexturePumpStatesMutex());
			VisibleMaterialTexturePumpStates()[&renderer] = state;
		}

		void ForgetVisibleMaterialTexturePumpState(const BaseSceneRenderer& renderer)
		{
			std::lock_guard lock(VisibleMaterialTexturePumpStatesMutex());
			VisibleMaterialTexturePumpStates().erase(&renderer);
		}

		std::string ToLowerGenericPath(std::string path)
	{
		path = std::filesystem::path(path).generic_string();
		std::transform(path.begin(), path.end(), path.begin(), [](const unsigned char character)
		{
			return static_cast<char>(std::tolower(character));
		});
		return path;
	}

	std::string ToLowerAscii(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](const unsigned char character)
		{
			return static_cast<char>(std::tolower(character));
		});
		return value;
	}

	bool IsStandardPbrSourcePath(const std::string& path)
	{
		const auto sourcePath = ToLowerGenericPath(path);
		return sourcePath == "app/assets/engine/shaders/shaderlab/standardpbr.shader" ||
			sourcePath.ends_with("/app/assets/engine/shaders/shaderlab/standardpbr.shader") ||
			sourcePath == "assets/engine/shaders/shaderlab/standardpbr.shader" ||
			sourcePath.ends_with("/assets/engine/shaders/shaderlab/standardpbr.shader");
	}

	bool IsStandardPbrForwardSubAssetKey(const std::string& subAssetKey)
	{
		const auto key = ToLowerAscii(subAssetKey);
		return key == "shader:standardpbr" ||
			key == "shader:standardpbr/forward" ||
			key.rfind("shader:standardpbr/forward#", 0u) == 0u;
	}

	bool IsDefaultSceneFallbackShader(const NLS::Render::Shader& shader)
	{
		if (!shader.GetShaderLabPassState().has_value())
			return false;
		if (!IsStandardPbrSourcePath(shader.GetImportedArtifactSourcePath()))
			return false;
		if (!IsStandardPbrForwardSubAssetKey(shader.GetImportedArtifactSubAssetKey()))
			return false;
		return shader.GetShaderLabLightMode() == "Forward";
	}

	LoadedSceneFallbackShader ResolveLoadedSceneFallbackShader()
	{
		if (!NLS::Core::ServiceLocator::Contains<NLS::Core::ShaderManager>())
			return {};

		auto& shaderManager = NLS_SERVICE(NLS::Core::ShaderManager);
		for (const auto& [resourcePath, shader] : shaderManager.GetResources())
		{
			if (shader != nullptr && IsDefaultSceneFallbackShader(*shader))
				return { shader, resourcePath };
		}

		return {};
	}

		bool IsStandardPbrForwardArtifactRecord(const NLS::Core::ArtifactDatabaseRecord& record)
		{
			if (record.status != NLS::Core::ArtifactRecordStatus::UpToDate ||
				record.artifactType != NLS::Core::ArtifactType::Shader ||
				record.targetPlatform != "editor" ||
				record.artifactPath.empty())
			{
				return false;
		}

		if (!IsStandardPbrSourcePath(record.sourcePath))
			return false;

		return IsStandardPbrForwardSubAssetKey(record.subAssetKey);
	}

	std::filesystem::path ResolveProjectRootFromShaderManager(
		const NLS::Core::ShaderManager& shaderManager)
	{
		const auto& projectAssetsPath = shaderManager.ProjectAssetsRoot();
		if (projectAssetsPath.empty())
			return {};

		auto projectAssetsRoot = std::filesystem::path(projectAssetsPath).lexically_normal();
		if (projectAssetsRoot.filename().generic_string().empty())
			projectAssetsRoot = projectAssetsRoot.parent_path();
		if (ToLowerGenericPath(projectAssetsRoot.filename().generic_string()) == "assets")
			return projectAssetsRoot.parent_path();
		return {};
	}

	bool TryLoadDefaultSceneFallbackShader(
		NLS::Core::ShaderManager& shaderManager)
	{
		std::vector<std::string> candidateArtifactPaths;
        const auto* player = PathNamePersistentManager::Active();
        bool allowDevelopmentArtifactDatabaseFallback = !player;
        if (player || NLS::Core::ServiceLocator::Contains<AssetLoadService>())
        {
            const auto snapshot = player ? player->CurrentManifestSnapshot() :
                                           NLS::Core::ServiceLocator::Get<AssetLoadService>().CurrentManifestSnapshot();
            if (snapshot)
            {
                allowDevelopmentArtifactDatabaseFallback = !player && snapshot->GetManifest().targetPlatform == "editor";
                for (const auto& entry : snapshot->GetManifest().entries)
                {
                    if (entry.artifactType == NLS::Core::ArtifactType::Shader && IsStandardPbrSourcePath(entry.sourcePath) && IsStandardPbrForwardSubAssetKey(entry.subAssetKey) && !entry.artifactPath.empty())
                    {
                        candidateArtifactPaths.push_back(
                            std::filesystem::path(entry.artifactPath).lexically_normal().generic_string());
                    }
                }
            }
        }

		// The ArtifactDB scan only supplies a development fallback when the active
		// runtime manifest does not publish the engine fallback shader. Resource
		// creation still goes through the bound manager loader when a session exists.
		if (candidateArtifactPaths.empty() && allowDevelopmentArtifactDatabaseFallback)
		{
			const auto projectRoot = ResolveProjectRootFromShaderManager(shaderManager);
			if (projectRoot.empty())
				return false;

            NLS::Core::ImportedAssetDB database;
            if (!database.Load(projectRoot / "Library" / "ArtifactDB"))
				return false;

			database.VisitRecords([&](const NLS::Core::ArtifactDatabaseRecord& record)
			{
				if (IsStandardPbrForwardArtifactRecord(record))
					candidateArtifactPaths.push_back(
						std::filesystem::path(record.artifactPath).lexically_normal().generic_string());
			});
		}

		for (const auto& artifactPath : candidateArtifactPaths)
		{
			if (auto* shader = shaderManager.GetResource(artifactPath, true);
				shader != nullptr && IsDefaultSceneFallbackShader(*shader))
			{
					// Startup can preload the old artifact before reimport updates the
					// database. Refresh live fallbacks in place so existing materials
					// keep valid pointers and observe the new shader generation.
					const auto dependencySnapshot = shader->GetDependencySnapshotId();
					for (const auto& [loadedPath, loadedShader] : shaderManager.GetResources())
					{
						if (loadedShader != nullptr && loadedShader != shader &&
							IsDefaultSceneFallbackShader(*loadedShader) &&
							(dependencySnapshot.empty() || loadedShader->GetDependencySnapshotId() != dependencySnapshot))
						{
							shaderManager.ReloadResource(loadedShader, artifactPath);
						}
					}
				return true;
			}
		}

		return false;
	}

	uint64_t ElapsedNanoseconds(const std::chrono::steady_clock::time_point start)
	{
		const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now() - start).count();
		return static_cast<uint64_t>(std::max<int64_t>(elapsed, 1));
	}

	Render::LargeSceneCullReasonDebugSnapshot ToFrameCullReasonDebugSnapshot(
		const SceneCullReasonDebugSnapshot& source)
	{
		Render::LargeSceneCullReasonDebugSnapshot target;
		target.frameSerial = source.frameSerial;
		target.sceneId = source.sceneId;
		target.primitiveCount = source.primitiveCount;
		target.visiblePrimitiveCount = source.visiblePrimitiveCount;
		target.reasonCounts = source.reasonCounts;
		target.entries.reserve(source.entries.size());
		for (const auto& sourceEntry : source.entries)
		{
			target.entries.push_back({
				sourceEntry.handle.sceneId,
				sourceEntry.handle.index,
				sourceEntry.handle.generation,
				static_cast<uint8_t>(sourceEntry.reason),
				sourceEntry.selectedLOD,
				sourceEntry.commandOffsetBegin,
				sourceEntry.commandOffsetEnd,
				sourceEntry.visible
			});
		}
		return target;
	}

    class PreparedPassBindingPlaceholder final : public NLS::Render::RHIBindingSet
    {
    public:
        std::string_view GetDebugName() const override { return "PreparedPassBindingPlaceholder"; }
        const NLS::Render::RHIBindingSetDesc& GetDesc() const override { return m_desc; }

    private:
        NLS::Render::RHIBindingSetDesc m_desc{};
    };

    const std::shared_ptr<NLS::Render::RHIBindingSet>& GetPreparedPassBindingPlaceholderInstance()
    {
        static const std::shared_ptr<NLS::Render::RHIBindingSet> kPlaceholder =
            std::make_shared<PreparedPassBindingPlaceholder>();
        return kPlaceholder;
    }

    bool IsPreparedPassBindingPlaceholder(
        const std::shared_ptr<NLS::Render::RHIBindingSet>& bindingSet)
    {
        return bindingSet == GetPreparedPassBindingPlaceholderInstance();
    }

    void ResolvePreparedPassBindingPlaceholders(
        std::vector<NLS::Render::RecordedDrawCommandInput>& drawCommands,
        const std::shared_ptr<NLS::Render::RHIBindingSet>& resolvedBindingSet)
    {
        for (auto& drawCommand : drawCommands)
        {
            if (IsPreparedPassBindingPlaceholder(drawCommand.passBindingSet))
                drawCommand.passBindingSet = resolvedBindingSet;
        }
    }

	void ResolvePreparedPassBindingPlaceholders(
		std::vector<NLS::Render::RecordedDrawCommandInput>& drawCommands,
		const std::shared_ptr<NLS::Render::RHIBindingSet>& resolvedBindingSet,
		const size_t firstDrawIndex,
        const size_t lastDrawIndex)
    {
        const auto resolvedLastDrawIndex = std::min(lastDrawIndex, drawCommands.size());
        if (firstDrawIndex >= resolvedLastDrawIndex)
            return;

        for (size_t drawIndex = firstDrawIndex; drawIndex < resolvedLastDrawIndex; ++drawIndex)
        {
            auto& drawCommand = drawCommands[drawIndex];
            if (IsPreparedPassBindingPlaceholder(drawCommand.passBindingSet))
                drawCommand.passBindingSet = resolvedBindingSet;
        }
    }

    void ClearPreparedPassBindingPlaceholders(
        std::vector<NLS::Render::RecordedDrawCommandInput>& drawCommands)
    {
        for (auto& drawCommand : drawCommands)
        {
			if (IsPreparedPassBindingPlaceholder(drawCommand.passBindingSet))
				drawCommand.passBindingSet.reset();
		}
	}

		struct VisibleMaterialTexturePumpBudget
		{
			std::chrono::steady_clock::time_point deadline;
			size_t inspectedMaterials = 0u;
			size_t maxInspectedMaterials = 0u;
		};

		struct VisibleMaterialTexturePumpStepResult
		{
			bool requestedTexture = false;
			bool completedFullScan = false;
			size_t inspectedMaterials = 0u;
		};

		bool VisibleMaterialTexturePumpBudgetExpired(const VisibleMaterialTexturePumpBudget& budget)
		{
			return budget.inspectedMaterials >= budget.maxInspectedMaterials ||
				std::chrono::steady_clock::now() >= budget.deadline;
		}

		VisibleMaterialTexturePumpStepResult PumpOneVisibleMaterialTexture(
			BaseSceneRenderer::SceneDrawables& drawables,
			size_t& cursor,
			VisibleMaterialTexturePumpBudget& budget,
			const std::function<bool(NLS::Render::Material&)>& tryLoadTexture)
		{
			if (drawables.empty() || VisibleMaterialTexturePumpBudgetExpired(budget))
				return { false, drawables.empty(), 0u };

			cursor %= drawables.size();
			const size_t startingCursor = cursor;
            size_t inspectedThisStep = 0u;
            const NLS::Render::Material* lastInspected = nullptr;
            do
			{
				if (VisibleMaterialTexturePumpBudgetExpired(budget))
					return { false, false, inspectedThisStep };

				auto& drawable = drawables[cursor].second;
				cursor = (cursor + 1u) % drawables.size();
				++budget.inspectedMaterials;
				++inspectedThisStep;
                if (drawable.material && drawable.material != lastInspected)
                {
                    lastInspected = drawable.material;
                    if (tryLoadTexture(*drawable.material))
                        return {true, false, inspectedThisStep};
                }
            } while (cursor != startingCursor);

			return { false, true, inspectedThisStep };
		}

		void AccumulateVisibleMaterialTexturePumpScan(
			const size_t drawableCount,
			const VisibleMaterialTexturePumpStepResult& result,
			size_t& scannedSinceLastRequest,
			size_t& lastCount)
		{
			if (lastCount != drawableCount)
			{
				scannedSinceLastRequest = 0u;
				lastCount = drawableCount;
			}
			if (drawableCount == 0u)
			{
				scannedSinceLastRequest = 0u;
				return;
			}
			if (result.requestedTexture)
			{
				scannedSinceLastRequest = 0u;
				return;
			}
			if (result.completedFullScan)
			{
				scannedSinceLastRequest = drawableCount;
				return;
			}
			scannedSinceLastRequest = std::min(
				drawableCount,
				scannedSinceLastRequest + result.inspectedMaterials);
		}

	void HashCombine(size_t& seed, const size_t value)
	{
		seed ^= value + 0x9e3779b9u + (seed << 6u) + (seed >> 2u);
	}

	void HashFloat(size_t& seed, const float value)
	{
		uint32_t bits = 0u;
		std::memcpy(&bits, &value, sizeof(bits));
		HashCombine(seed, static_cast<size_t>(bits));
	}

	uint64_t HashMatrix(const Maths::Matrix4& matrix)
	{
		size_t seed = 0u;
		for (const float value : matrix.data)
			HashFloat(seed, value);
		const auto hash = static_cast<uint64_t>(seed);
		return hash != 0u ? hash : 1u;
	}

	uint64_t HashCameraViewCompatibility(const NLS::Render::Camera& camera)
	{
		size_t seed = 0u;
		HashFloat(seed, camera.GetNear());
		HashFloat(seed, camera.GetFar());
		HashCombine(seed, static_cast<size_t>(camera.GetProjectionMode()));
		for (const float value : camera.GetViewMatrix().data)
			HashFloat(seed, value);
		const auto hash = static_cast<uint64_t>(seed);
		return hash != 0u ? hash : 1u;
	}

	uint64_t ResolveDepthFormatKey(const NLS::Render::FrameDescriptor& frameDescriptor)
	{
		if (frameDescriptor.outputDepthStencilTexture != nullptr)
			return static_cast<uint64_t>(frameDescriptor.outputDepthStencilTexture->GetDesc().format);
		return static_cast<uint64_t>(NLS::Render::kDeferredGBufferDepthFormat);
	}

	uint64_t BuildHZBViewKey(const NLS::Render::FrameDescriptor& frameDescriptor)
	{
		size_t seed = 0u;
		HashCombine(seed, static_cast<size_t>(frameDescriptor.renderWidth));
		HashCombine(seed, static_cast<size_t>(frameDescriptor.renderHeight));
		HashCombine(seed, static_cast<size_t>(ResolveDepthFormatKey(frameDescriptor)));
		const auto hash = static_cast<uint64_t>(seed);
		return hash != 0u ? hash : 1u;
	}


	uint64_t BuildRuntimeStreamingDependencyId(const ScenePrimitiveHandle handle)
	{
		size_t seed = 0x4e554c4c55535f53ull;
		HashCombine(seed, static_cast<size_t>(handle.sceneId));
		HashCombine(seed, static_cast<size_t>(handle.index));
		HashCombine(seed, static_cast<size_t>(handle.generation));
		const auto dependencyId = static_cast<uint64_t>(seed);
		return dependencyId != 0u ? dependencyId : 1u;
	}

	void AddUniqueRuntimeStreamingDependencyPin(
		std::vector<uint64_t>& pins,
		std::unordered_set<uint64_t>& seenDependencyIds,
		const ScenePrimitiveHandle handle)
	{
		if (!handle.IsValid())
			return;

		const auto dependencyId = BuildRuntimeStreamingDependencyId(handle);
		if (seenDependencyIds.insert(dependencyId).second)
			pins.push_back(dependencyId);
	}

	// Appends the pin ids straight from the primitive handles into the frame pin
	// list. The previous shape built an intermediate vector plus an intermediate
	// dedupe set on every frame only to merge them into these same containers.
	void AppendRuntimeStreamingDependencyPins(
		std::vector<uint64_t>& target,
		std::unordered_set<uint64_t>& seenDependencyIds,
		const std::vector<ScenePrimitiveHandle>& visiblePrimitiveHandles,
		const std::vector<ScenePrimitiveHandle>& representationStreamingInterest)
	{
		target.reserve(target.size() + visiblePrimitiveHandles.size() + representationStreamingInterest.size());
		for (const auto handle : representationStreamingInterest)
			AddUniqueRuntimeStreamingDependencyPin(target, seenDependencyIds, handle);
		for (const auto handle : visiblePrimitiveHandles)
			AddUniqueRuntimeStreamingDependencyPin(target, seenDependencyIds, handle);
	}

	void RegisterRuntimeStreamingDependencies(
		SceneStreamingResidency& residency,
		const std::vector<ScenePrimitiveHandle>& visiblePrimitiveHandles,
		const std::vector<ScenePrimitiveHandle>& representationStreamingInterest)
	{
		auto registerPrimitive = [&residency](const ScenePrimitiveHandle handle, const StreamingDependencySource source)
		{
			if (!handle.IsValid())
				return;

			const auto dependencyId = BuildRuntimeStreamingDependencyId(handle);
			const bool requiredForVisibleRepresentation =
				source == StreamingDependencySource::Visibility;
			if (const auto* existing = residency.TryGetDependency(dependencyId);
				existing != nullptr)
			{
				// Re-registering the same payload is a no-op, which keeps the cached
				// dependency closure and the residency byte counters untouched.
				if (existing->source == source &&
					existing->requiredForVisibleRepresentation == requiredForVisibleRepresentation)
				{
					return;
				}

				// Visibility wins for a primitive that is in both interest lists:
				// downgrading it back to HLOD would let the primitive be tracked as
				// an HLOD proxy instead of a visible representation and culled as
				// not-ready. The visibility pass runs first, so this only guards the
				// HLOD pass from undoing it.
				if (!requiredForVisibleRepresentation &&
					existing->requiredForVisibleRepresentation)
				{
					return;
				}
			}

			StreamingResourceDependency dependency;
			dependency.dependencyId = dependencyId;
			dependency.source = source;
			dependency.resourceType = StreamingResourceType::Placeholder;
			dependency.artifactId =
				"runtime-primitive:" +
				std::to_string(handle.sceneId) + ":" +
				std::to_string(handle.index) + ":" +
				std::to_string(handle.generation);
			dependency.cpuBytes = 64u;
			dependency.gpuBytes = 128u;
			dependency.ioBytes = 64u;
			dependency.gpuUploadBytes = 128u;
			dependency.cpuCommitUs = 1u;
			dependency.priority = source == StreamingDependencySource::Visibility ? 100u : 50u;
			dependency.requiredForVisibleRepresentation = requiredForVisibleRepresentation;
			residency.RegisterDependency(dependency);
			residency.RegisterPrimitiveDependency(handle, dependency.dependencyId);
		};

		// Visibility first so a primitive in both lists is stored once, as its
		// visible representation, without a per-frame HLOD/visibility rewrite.
		for (const auto handle : visiblePrimitiveHandles)
			registerPrimitive(handle, StreamingDependencySource::Visibility);
		for (const auto handle : representationStreamingInterest)
			registerPrimitive(handle, StreamingDependencySource::HLOD);
	}

	void MergeStreamingTelemetry(
		NLS::Render::LargeSceneTelemetry& target,
		const StreamingResidencyPlan& plan,
		const StreamingCommitResult& commit)
	{
		target.streamingDependencyCount += plan.telemetry.streamingDependencyCount;
		target.streamingRequestCount += plan.telemetry.streamingRequestCount;
		target.streamingCommitCount += commit.telemetry.streamingCommitCount;
		target.streamingEvictCount += commit.telemetry.streamingEvictCount;
		target.residencyTicketCount = commit.telemetry.residencyTicketCount;
		target.requestedCpuBytes = commit.telemetry.requestedCpuBytes;
		target.requestedGpuBytes = commit.telemetry.requestedGpuBytes;
		target.residentCpuBytes = commit.telemetry.residentCpuBytes;
		target.residentGpuBytes = commit.telemetry.residentGpuBytes;
	}


}

using RenderMaterial = Render::Material;
using RenderMesh = Render::Mesh;
using LightingDescriptor = Render::LightingDescriptor;

BaseSceneRenderer::BaseSceneRenderer(Render::Driver& p_driver)
	: Render::CompositeRenderer(p_driver)
{
	SetFrameObjectBindingProvider(std::make_unique<EngineFrameObjectBindingProvider>(*this));
	m_lightGridPrepass = std::make_shared<LightGridPrepass>(p_driver);
	m_sceneLightingProvider = std::make_unique<SceneLightingProvider>();
	m_renderSceneLightingProvider = std::make_unique<SceneLightingProvider>();

	// Opt-in RDG execution ownership, driven by NLS_RDG_EXECUTION_AUTHORITATIVE.
	// Called here because every scene renderer derives from this base, so both the
	// deferred and forward paths see the same switch without duplicating it. An
	// unset variable leaves the legacy plan in full control, which is the default.
	Render::ApplyRdgExecutionAuthoritativeFromEnvironment();
}

BaseSceneRenderer::~BaseSceneRenderer()
{
	// First statement, before this class or any subclass member is released: a
	// published frame's builder still references both this renderer and the
	// frame-object binding provider it owns.
	DrainPublishedFramesBeforeTeardown();
	// The drain above may have discarded builders while the scene state was still
	// alive. From here on nothing may call back into this renderer: an un-run
	// builder retained by the driver outlives it, and its dropper would otherwise
	// lock a mutex inside freed memory.
	m_sceneParseCaptureLifetime.reset();
	ForgetVisibleMaterialTexturePumpState(*this);
	if (Core::ServiceLocator::Contains<AssetLoadService>())
	{
		auto& assets = Core::ServiceLocator::Get<AssetLoadService>();
		for (auto& [key, pending] : m_pendingMaterialTextureLoads)
		{
			(void)key;
			assets.CancelAsync(pending.request);
		}
	}
	m_pendingMaterialTextureLoads.clear();
}

bool BaseSceneRenderer::TryLoadOneMissingMaterialTexture(Material& material)
{
	for (const auto& [uniformName, texturePath] : material.GetTextureResourcePaths())
	{
		if (texturePath.empty() || texturePath == "white" || texturePath == "black" || texturePath == "bump")
			continue;
		const auto* parameter = material.GetParameterBlock().TryGet(uniformName);
		if (parameter == nullptr || parameter->type() != typeid(Render::Texture2D*))
			continue;
		if (std::any_cast<Render::Texture2D*>(*parameter) != nullptr)
			continue;

        if (!Core::ServiceLocator::Contains<Core::TextureManager>())
            return false;
        auto& textureManager = Core::ServiceLocator::Get<Core::TextureManager>();
        if (auto pin = textureManager.PinArtifactResource(texturePath))
        {
			material.SetOwnedTexture2D(uniformName, pin.Share());
			return true;
		}

        std::string key = material.GetAssetData() ? material.GetAssetData()->identity.Key() : std::to_string(reinterpret_cast<uintptr_t>(&material));
        key += "#" + uniformName + "=" + texturePath;
        // Keep polling our own request, but never race a pending texture manager upload.
        const auto existing = m_pendingMaterialTextureLoads.find(key);
        if ((existing == m_pendingMaterialTextureLoads.end() || !existing->second.request) && textureManager.IsAsyncArtifactLoadPending(texturePath))
            return false;

        if (!Core::ServiceLocator::Contains<AssetLoadService>())
            return false;
        auto* assets = &Core::ServiceLocator::Get<AssetLoadService>();
        const auto snapshot = assets->CurrentManifestSnapshot();
		if (!snapshot)
			return false;

		Core::AssetReference reference;
		if (const auto& definition = material.GetAssetData())
		{
			const auto found = std::find_if(definition->parameters.begin(), definition->parameters.end(),
				[&](const auto& candidate) { return candidate.name == uniformName; });
			if (found != definition->parameters.end())
				reference = found->textureReference;
		}
		if (reference.Empty())
			reference = Core::AssetReference::Parse(texturePath);

		auto& pending = m_pendingMaterialTextureLoads[key];
		if (pending.snapshot != snapshot)
		{
			assets->CancelAsync(pending.request);
			pending = {};
			pending.snapshot = snapshot;
		}
		if (pending.failed)
			return false;

		if (!pending.request)
		{
			const RuntimeAssetManifestEntry* entry = nullptr;
			if (!reference.guid.empty())
			{
				if (const auto guid = Guid::TryParse(reference.guid); guid && guid->IsValid())
				{
					const Core::AssetId id(*guid);
					entry = reference.subAssetKey.empty()
						? snapshot->ResolvePrimary(id)
						: snapshot->Resolve({id, reference.subAssetKey});
				}
			}
			else if (!reference.path.empty())
			{
				entry = snapshot->ResolveSourcePath(reference.path, Core::ArtifactType::Texture);
				if (!entry && reference.path.starts_with("Assets/"))
					entry = snapshot->ResolveSourcePath(std::string_view(reference.path).substr(7u), Core::ArtifactType::Texture);
				if (!entry)
					entry = snapshot->ResolveArtifactPath(reference.path);
			}
			else
			{
				entry = snapshot->ResolveSourcePath(texturePath, Core::ArtifactType::Texture);
				if (!entry && texturePath.starts_with("Assets/"))
					entry = snapshot->ResolveSourcePath(std::string_view(texturePath).substr(7u), Core::ArtifactType::Texture);
				if (!entry)
					entry = snapshot->ResolveArtifactPath(texturePath);
			}
			if (!entry || entry->artifactType != Core::ArtifactType::Texture)
			{
				pending.failed = true;
				return false;
			}

			AssetLoadError error;
			pending.request = assets->LoadAsync<Render::Texture2D>({entry->assetId, entry->subAssetKey}, error,
				"scene-material-texture:" + key, snapshot);
			if (!pending.request)
			{
				pending.failed = error.code != AssetLoadErrorCode::AsyncUnavailable;
				return false;
			}
		}

		Core::ResourceHandle<Render::Texture2D> texture;
		AssetLoadError error;
		const auto status = assets->PollAsync(pending.request, texture, error);
		if (status == AssetAsyncStatus::Failed)
		{
			if (error.code == AssetLoadErrorCode::SnapshotChanged ||
				error.code == AssetLoadErrorCode::AsyncUnavailable)
				m_pendingMaterialTextureLoads.erase(key);
			else
				pending.failed = true;
			return false;
		}
		if (status != AssetAsyncStatus::Ready)
			return false;

		auto pin = texture.Pin();
		if (!pin)
			return false;
		material.SetOwnedTexture2D(uniformName, pin.Share());
		m_pendingMaterialTextureLoads.erase(key);
		return true;
	}
	return false;
}

BaseSceneRenderer::SceneParseCaptureDropper BaseSceneRenderer::MakeSceneParseCaptureDropper(
	std::shared_ptr<SceneParseInput> input)
{
	SceneParseCaptureDropper dropper;
	dropper.state = std::make_shared<SceneParseCaptureDropper::State>();
	dropper.state->ownerLifetime = m_sceneParseCaptureLifetime;
	dropper.state->owner = this;
	dropper.state->input = std::move(input);
	return dropper;
}

bool BaseSceneRenderer::PreloadSceneFallbackShader(
	NLS::Core::ShaderManager& shaderManager,
	const bool logWarningOnFailure)
{
	if (TryLoadDefaultSceneFallbackShader(shaderManager))
		return true;
	for (const auto& [resourcePath, shader] : shaderManager.GetResources())
	{
		if (shader != nullptr && IsDefaultSceneFallbackShader(*shader))
			return true;
	}

	if (logWarningOnFailure)
		NLS_LOG_WARNING("BaseSceneRenderer has no loaded StandardPBR Forward ShaderLab artifact fallback shader; scene objects without explicit materials may be skipped until a default material or imported shader artifact is loaded.");
	return false;
}

void BaseSceneRenderer::BeginFrame(const Render::FrameDescriptor& p_frameDescriptor)
{
	NLS_PROFILE_SCOPE();
	NLS_ASSERT(HasDescriptor<SceneDescriptor>(), "Cannot find SceneDescriptor attached to this renderer");
	InvalidateLightGridCompileContextCache();

	auto& sceneDescriptor = GetDescriptor<SceneDescriptor>();
    if (sceneDescriptor.viewOptions.previewLighting && p_frameDescriptor.camera)
    {
        m_sceneLightingProvider->CollectPreview(*p_frameDescriptor.camera);
        SetSceneLightingDescriptor();
    }
    else if (!sceneDescriptor.viewOptions.hiddenObjectIds.empty())
    {
        m_sceneLightingProvider->Collect(sceneDescriptor.scene, sceneDescriptor.viewOptions.hiddenObjectIds);
        SetSceneLightingDescriptor();
    }
    else
        RefreshSceneLightingDescriptor(sceneDescriptor.scene);
	ConfigureRenderSceneSynchronizationDepth();

	auto viewFrame = p_frameDescriptor;
    viewFrame.applyToneMapping = sceneDescriptor.viewOptions.postProcessing;
	Render::CompositeRenderer::BeginFrame(viewFrame);
	if (!IsFrameActive())
		return;

	if (const auto packet = BuildRenderFramePacket(viewFrame); packet.has_value())
		SetPendingRenderFramePacket(packet.value());
}

void BaseSceneRenderer::BeginFrameForBackgroundPreview(const Render::FrameDescriptor& p_frameDescriptor)
{
	NLS_PROFILE_SCOPE();
	NLS_ASSERT(HasDescriptor<SceneDescriptor>(), "Cannot find SceneDescriptor attached to this renderer");
	InvalidateLightGridCompileContextCache();

	auto& sceneDescriptor = GetDescriptor<SceneDescriptor>();
	RefreshSceneLightingDescriptor(sceneDescriptor.scene);
	ConfigureRenderSceneSynchronizationDepth();

	auto viewFrame = p_frameDescriptor;
    viewFrame.applyToneMapping = sceneDescriptor.viewOptions.postProcessing;
	Render::CompositeRenderer::BeginFrameForBackgroundPreview(viewFrame);
	if (!IsFrameActive())
		return;

	if (const auto packet = BuildRenderFramePacket(viewFrame); packet.has_value())
		SetPendingRenderFramePacket(packet.value());
}

void BaseSceneRenderer::RefreshFrameBuildMetadata(Render::RenderSceneBuildData& scene) const
{
	if (!NLS::Render::RenderingThreadSystem::IsInRenderingThread())
		throw std::logic_error("Scene build metadata requires the Render Thread");
	scene.sceneGameObjectCount = m_renderSceneGameObjectCount;
	const auto lighting = m_renderSceneLightingProvider->ReadPublishedLightingDescriptor();
	scene.sceneLightCount = lighting != nullptr ? static_cast<uint64_t>(lighting->lights.size()) : 0u;
	std::lock_guard lock(m_lastParseResultMutex);
	if (m_publishedCullReasonDebugSnapshot != nullptr)
		scene.largeSceneCullReasonSnapshot = *m_publishedCullReasonDebugSnapshot;
	if (m_publishedStreamingDependencyPins != nullptr)
		scene.streamingDependencyPins = *m_publishedStreamingDependencyPins;
}

void BaseSceneRenderer::RefreshSceneBuildVisibility(
	Render::RenderSceneBuildData& snapshot,
	const AllDrawables& drawables)
{
	snapshot.visibleOpaqueDrawCount = static_cast<uint64_t>(drawables.opaques.size());
	snapshot.visibleDecalDrawCount = static_cast<uint64_t>(drawables.decals.size());
	snapshot.visibleTransparentDrawCount = static_cast<uint64_t>(drawables.transparents.size());
	snapshot.visibleSkyboxDrawCount = static_cast<uint64_t>(drawables.skyboxes.size());
}

void BaseSceneRenderer::SetLastCullReasonDebugSnapshot(
	const std::shared_ptr<const SceneCullReasonDebugSnapshot>& snapshot) const
{
	if (snapshot == nullptr)
		return;

	auto converted = ToFrameCullReasonDebugSnapshot(*snapshot);
	if (m_lastCullReasonDebugSnapshot.entries.empty())
	{
		m_lastCullReasonDebugSnapshot = std::move(converted);
		return;
	}

	m_lastCullReasonDebugSnapshot.sceneId = 0u;
	m_lastCullReasonDebugSnapshot.primitiveCount += converted.primitiveCount;
	m_lastCullReasonDebugSnapshot.visiblePrimitiveCount += converted.visiblePrimitiveCount;
	for (size_t reasonIndex = 0u; reasonIndex < m_lastCullReasonDebugSnapshot.reasonCounts.size(); ++reasonIndex)
		m_lastCullReasonDebugSnapshot.reasonCounts[reasonIndex] += converted.reasonCounts[reasonIndex];
	m_lastCullReasonDebugSnapshot.entries.insert(
		m_lastCullReasonDebugSnapshot.entries.end(),
		std::make_move_iterator(converted.entries.begin()),
		std::make_move_iterator(converted.entries.end()));
}

bool BaseSceneRenderer::ShouldPublishCullReasonDebugSnapshots() const
{
	return false;
}

uint64_t BaseSceneRenderer::GetCullReasonDebugSnapshotMaxEntries() const
{
	return 0u;
}

std::vector<NLS::InstanceID> BaseSceneRenderer::GetEditorInspectionRoots() const
{
	return {};
}

const std::shared_ptr<NLS::Render::RHIBindingSet>& BaseSceneRenderer::GetLightGridGraphicsPassBindingSet() const
{
	static const std::shared_ptr<NLS::Render::RHIBindingSet> kNullBindingSet{};
	return m_lightGridPrepass != nullptr
		? m_lightGridPrepass->GetGraphicsPassBindingSet()
		: kNullBindingSet;
}

NLS::Render::LightGridCompileContext BaseSceneRenderer::BuildLightGridCompileContext(
	const bool hasSkyboxTexture) const
{
	return BuildLightGridCompileContext(hasSkyboxTexture, false);
}

NLS::Render::LightGridCompileContext BaseSceneRenderer::BuildLightGridCompileContext(
	const bool hasSkyboxTexture,
	const bool suppressCompute) const
{
	NLS_PROFILE_SCOPE();
	// Live path: the caller runs on the game thread, so m_frameDescriptor is stable
	// for the duration of this copy.
	const auto frameSnapshot =
		NLS::Render::CaptureExternalSceneOutputSnapshot(GetFrameDescriptor());
	return BuildLightGridCompileContextFromFrame(
		frameSnapshot,
		CaptureLightGridFrameInputs(hasSkyboxTexture),
		suppressCompute,
		true);
}

NLS::Render::LightGridCompileContext BaseSceneRenderer::BuildLightGridCompileContext(
	const NLS::Render::FrozenFrameDescriptor& frozenFrame,
	const bool hasSkyboxTexture,
	const bool suppressCompute) const
{
	// Game-thread overload: the lighting descriptor is read here, where it is
	// owned, and only the captured values cross to the render thread.
	return BuildLightGridCompileContext(
		frozenFrame,
		CaptureLightGridFrameInputs(hasSkyboxTexture),
		suppressCompute);
}

NLS::Render::LightGridCompileContext BaseSceneRenderer::BuildLightGridCompileContext(
	const NLS::Render::FrozenFrameDescriptor& frozenFrame,
	const LightGridFrameCapture& capture,
	const bool suppressCompute) const
{
	NLS_PROFILE_SCOPE();
	auto context = BuildLightGridCompileContextFromFrame(
		frozenFrame.descriptor,
		capture,
		suppressCompute,
		false);

	// A cache hit returns the context an earlier frame built. Re-point it at this
	// frame's frozen camera before it leaves the caller's scope: the camera that
	// produced the cached entry is already gone, and the pass compiler dereferences
	// this pointer for the frame's clear state.
	context.frameDescriptor.renderWidth = frozenFrame.descriptor.renderWidth;
	context.frameDescriptor.renderHeight = frozenFrame.descriptor.renderHeight;
	context.frameDescriptor.camera = frozenFrame.descriptor.camera;
	context.frameDescriptor.clearColorOverride = frozenFrame.descriptor.clearColorOverride;
	return context;
}

NLS::Render::LightGridCompileContext BaseSceneRenderer::BuildLightGridCompileContextFromFrame(
	const NLS::Render::FrameDescriptor& frameSnapshot,
	const LightGridFrameCapture& capture,
	const bool suppressCompute,
	const bool keyedByLiveCamera) const
{
	const bool hasSkyboxTexture = capture.hasSkyboxTexture;
	LightGridPrepass::PreparedFrameInputs fallbackInputs;
	fallbackInputs.hasSkyboxTexture = hasSkyboxTexture;
	const auto& lightInputs = capture.frameInputs.has_value() ? *capture.frameInputs : fallbackInputs;
	if (!NLS::Render::DriverRendererAccess::IsLightGridEnabled(m_driver) || suppressCompute ||
		!LightGridPrepass::ShouldUseClusteredLighting(frameSnapshot, lightInputs))
	{
		if (m_lightGridPrepass != nullptr)
			m_lightGridPrepass->EnsureFallbackGraphicsPassBindingSet(frameSnapshot, lightInputs);
		return NLS::Render::BuildLightGridCompileContext(
			frameSnapshot,
			{},
			GetLightGridGraphicsPassBindingSet());
	}

	std::lock_guard lock(m_lightGridCompileContextCacheMutex);
	if (IsLightGridCompileContextCacheHit(frameSnapshot, hasSkyboxTexture, keyedByLiveCamera))
		return m_lightGridCompileContextCache.context;

	NLS::Render::PreparedComputeDispatchSource preparedComputeSource;
	try
	{
		const auto preparedComputeRequest = LightGridPrepass::BuildPreparedComputeRequest(
			frameSnapshot,
			GetLightGridPrepass(),
			capture.frameInputs);
		preparedComputeSource = LightGridPrepass::BuildPreparedComputeDispatchSource(preparedComputeRequest);
	}
	catch (const std::exception& exception)
	{
		if (NLS::Render::DriverRendererAccess::GetDiagnosticsSettings(m_driver).logRenderDrawPath)
		{
			NLS_LOG_WARNING(
				std::string("[BaseSceneRenderer] Light grid compile context falling back after exception: ") +
				exception.what());
		}
	}
	catch (...)
	{
		if (NLS::Render::DriverRendererAccess::GetDiagnosticsSettings(m_driver).logRenderDrawPath)
			NLS_LOG_WARNING("[BaseSceneRenderer] Light grid compile context falling back after unknown exception.");
	}
	if (GetLightGridGraphicsPassBindingSet() == nullptr && m_lightGridPrepass != nullptr)
		m_lightGridPrepass->EnsureFallbackGraphicsPassBindingSet(frameSnapshot, lightInputs);
	auto graphicsPassBindingSet = GetLightGridGraphicsPassBindingSet();
	auto context = NLS::Render::BuildLightGridCompileContext(
		frameSnapshot,
		std::move(preparedComputeSource),
		std::move(graphicsPassBindingSet));

	m_lightGridCompileContextCache.valid = true;
	m_lightGridCompileContextCache.hasSkyboxTexture = hasSkyboxTexture;
	m_lightGridCompileContextCache.keyedByLiveCamera = keyedByLiveCamera;
	m_lightGridCompileContextCache.frameDescriptor = frameSnapshot;
	if (frameSnapshot.camera != nullptr)
	{
		m_lightGridCompileContextCache.cameraPosition = frameSnapshot.camera->GetPosition();
		m_lightGridCompileContextCache.cameraRotation = frameSnapshot.camera->GetRotation();
	}
	else
	{
		m_lightGridCompileContextCache.cameraPosition = {};
		m_lightGridCompileContextCache.cameraRotation = {};
	}
	m_lightGridCompileContextCache.context = context;
	return context;
}

std::optional<LightGridPrepass::PreparedFrameInputs> BaseSceneRenderer::BuildLightGridFrameInputs(
	const bool hasSkyboxTexture) const
{
	NLS_PROFILE_SCOPE();
	if (m_lightGridPrepass == nullptr || m_sceneLightingProvider == nullptr)
		return std::nullopt;

	// Each lane owns its provider; the render lane sees only resolved proxy lights.
	const auto lighting = GetSceneLightingProvider().ReadPublishedLightingDescriptor();
	if (lighting == nullptr)
		return std::nullopt;

	return LightGridPrepass::CaptureFrameInputs(*lighting, hasSkyboxTexture);
}

BaseSceneRenderer::LightGridFrameCapture BaseSceneRenderer::CaptureLightGridFrameInputs(
	const bool hasSkyboxTexture) const
{
	NLS_PROFILE_SCOPE();
	LightGridFrameCapture capture;
	capture.hasSkyboxTexture = hasSkyboxTexture;
	capture.frameInputs = BuildLightGridFrameInputs(hasSkyboxTexture);
	return capture;
}

const std::shared_ptr<LightGridPrepass>& BaseSceneRenderer::GetLightGridPrepass() const
{
	return m_lightGridPrepass;
}

uint64_t BaseSceneRenderer::GetSceneRenderContentRevision() const
{
	return m_sceneRenderContentRevision.load(std::memory_order_relaxed);
}

size_t BaseSceneRenderer::GetRenderScenePrimitiveCount() const
{
	return m_renderScene.GetPrimitiveCount();
}

BaseSceneRenderer::Material* BaseSceneRenderer::ResolveDefaultSceneMaterial()
{
	const auto fallbackShader = ResolveLoadedSceneFallbackShader();
	if (fallbackShader.shader == nullptr)
	{
		m_sceneFallbackMaterial.reset();
		m_sceneFallbackShader = nullptr;
		m_sceneFallbackShaderInstanceId = 0u;
		m_sceneFallbackShaderGeneration = 0u;
		m_sceneFallbackShaderResourcePath.clear();
		return nullptr;
	}

	const auto shaderInstanceId = fallbackShader.shader->GetInstanceId();
	const auto shaderGeneration = fallbackShader.shader->GetGeneration();
	if (!m_sceneFallbackMaterial ||
		m_sceneFallbackShader != fallbackShader.shader ||
		m_sceneFallbackShaderInstanceId != shaderInstanceId ||
		m_sceneFallbackShaderGeneration != shaderGeneration ||
		m_sceneFallbackShaderResourcePath != fallbackShader.resourcePath)
		{
			m_sceneFallbackMaterial = std::make_unique<Render::Material>();
			m_sceneFallbackMaterial->SetShaderLabSourcePath(fallbackShader.shader->GetImportedArtifactSourcePath());
			m_sceneFallbackMaterial->RegisterShaderLabPassShader(fallbackShader.shader);
			const_cast<std::string&>(m_sceneFallbackMaterial->path) = ":Generated/SceneFallbackMaterial";
			m_sceneFallbackMaterial->SetRawParameter("_BaseColor", Maths::Vector4(0.72f, 0.74f, 0.78f, 1.0f));
			m_sceneFallbackMaterial->SetRawParameter("_Metallic", 0.0f);
			m_sceneFallbackMaterial->SetRawParameter("_Roughness", 0.72f);
			m_sceneFallbackMaterial->SetRawParameter("_AmbientOcclusion", 1.0f);
			m_sceneFallbackMaterial->SetRawParameter("_NormalScale", 1.0f);
			m_sceneFallbackMaterial->SetRawParameter("_MetallicMapChannel", Maths::Vector4(1.0f, 0.0f, 0.0f, 0.0f));
			m_sceneFallbackMaterial->SetRawParameter("_RoughnessMapChannel", Maths::Vector4(1.0f, 0.0f, 0.0f, 0.0f));
			m_sceneFallbackMaterial->SetRawParameter("_EmissiveColor", Maths::Vector4(0.0f, 0.0f, 0.0f, 1.0f));
			m_sceneFallbackMaterial->SetRawParameter("_SpecularColor", Maths::Vector4(0.0f, 0.0f, 0.0f, 1.0f));
			m_sceneFallbackMaterial->SetRawParameter("_Cutoff", 0.5f);
			m_sceneFallbackMaterial->SetRawParameter("u_Albedo", Maths::Vector4(0.72f, 0.74f, 0.78f, 1.0f));
			m_sceneFallbackMaterial->SetRawParameter("u_Metallic", 0.0f);
			m_sceneFallbackMaterial->SetRawParameter("u_Roughness", 0.72f);
			m_sceneFallbackMaterial->SetRawParameter("u_AmbientOcclusion", 1.0f);
			m_sceneFallbackMaterial->SetRawParameter("u_EnableNormalMapping", 0.0f);
			m_sceneFallbackMaterial->SetRawParameter("u_Emissive", Maths::Vector4(0.0f, 0.0f, 0.0f, 1.0f));
			m_sceneFallbackMaterial->SetRawParameter("u_Specular", Maths::Vector4(0.0f, 0.0f, 0.0f, 1.0f));
			m_sceneFallbackMaterial->SetBlendable(false);
		m_sceneFallbackMaterial->SetBackfaceCulling(false);
		m_sceneFallbackMaterial->SetFrontfaceCulling(false);
		m_sceneFallbackMaterial->SetDepthTest(true);
		m_sceneFallbackMaterial->SetDepthWriting(true);
		m_sceneFallbackMaterial->SetColorWriting(true);
		m_sceneFallbackShader = fallbackShader.shader;
		m_sceneFallbackShaderInstanceId = shaderInstanceId;
		m_sceneFallbackShaderGeneration = shaderGeneration;
		m_sceneFallbackShaderResourcePath = fallbackShader.resourcePath;
	}

	return m_sceneFallbackMaterial->IsValid() ? m_sceneFallbackMaterial.get() : nullptr;
}

void BaseSceneRenderer::InvalidateLightGridCompileContextCache() const
{
	std::lock_guard lock(m_lightGridCompileContextCacheMutex);
	m_lightGridCompileContextCache.valid = false;
	m_lightGridCompileContextCache.context = {};
}

bool BaseSceneRenderer::IsLightGridCompileContextCacheHit(
	const NLS::Render::FrameDescriptor& frameDescriptor,
	const bool hasSkyboxTexture,
	const bool keyedByLiveCamera) const
{
	// A frozen key cannot be compared against a live one: the live entry proves a
	// stable camera address that a frozen entry does not have, and a frozen entry
	// leaves a released camera pointer behind.
	return m_lightGridCompileContextCache.valid &&
		m_lightGridCompileContextCache.keyedByLiveCamera == keyedByLiveCamera &&
		m_lightGridCompileContextCache.hasSkyboxTexture == hasSkyboxTexture &&
		AreSameLightGridFrameInputs(
			m_lightGridCompileContextCache,
			frameDescriptor,
			keyedByLiveCamera);
}

bool BaseSceneRenderer::AreSameLightGridFrameInputs(
	const LightGridCompileContextCache& cached,
	const NLS::Render::FrameDescriptor& current,
	const bool requireSameCameraAddress) const
{
	const auto& cachedFrame = cached.frameDescriptor;
	const bool sameCameraAddress =
		!requireSameCameraAddress || cachedFrame.camera == current.camera;
	const bool sameCameraTransform =
		current.camera == nullptr ||
		(Maths::Vector3::Distance(cached.cameraPosition, current.camera->GetPosition()) <= 1e-5f &&
			std::fabs(cached.cameraRotation.x - current.camera->GetRotation().x) <= 1e-5f &&
			std::fabs(cached.cameraRotation.y - current.camera->GetRotation().y) <= 1e-5f &&
			std::fabs(cached.cameraRotation.z - current.camera->GetRotation().z) <= 1e-5f &&
			std::fabs(cached.cameraRotation.w - current.camera->GetRotation().w) <= 1e-5f);

	return cachedFrame.renderWidth == current.renderWidth &&
		cachedFrame.renderHeight == current.renderHeight &&
		sameCameraAddress &&
		sameCameraTransform &&
		cachedFrame.outputBuffer == current.outputBuffer &&
		cachedFrame.outputColorTexture == current.outputColorTexture &&
		cachedFrame.outputDepthStencilTexture == current.outputDepthStencilTexture &&
		cachedFrame.outputColorView == current.outputColorView &&
		cachedFrame.outputDepthStencilView == current.outputDepthStencilView;
}

const std::shared_ptr<NLS::Render::RHIBindingSet>& BaseSceneRenderer::GetPreparedPassBindingSetPlaceholder()
{
	return GetPreparedPassBindingPlaceholderInstance();
}

void BaseSceneRenderer::ResolvePreparedPassBindingSetPlaceholders(
	Render::RenderScenePackage& package,
	const std::shared_ptr<NLS::Render::RHIBindingSet>& resolvedBindingSet)
{
	ResolvePreparedPassBindingPlaceholders(package.recordedDrawCommands, resolvedBindingSet);
	for (auto& passInput : package.passCommandInputs)
		ResolvePreparedPassBindingPlaceholders(passInput.recordedDrawCommands, resolvedBindingSet);
}

void BaseSceneRenderer::ResolvePreparedScenePassBindingSetPlaceholders(
	Render::RenderScenePackage& package,
	const std::shared_ptr<NLS::Render::RHIBindingSet>& resolvedBindingSet,
	const uint64_t sceneDrawCount)
{
	const auto sceneDrawEnd = static_cast<size_t>(
		std::min<uint64_t>(
			sceneDrawCount,
			static_cast<uint64_t>(package.recordedDrawCommands.size())));
	ResolvePreparedPassBindingPlaceholders(package.recordedDrawCommands, resolvedBindingSet, 0u, sceneDrawEnd);
	for (size_t drawIndex = sceneDrawEnd; drawIndex < package.recordedDrawCommands.size(); ++drawIndex)
	{
		auto& drawCommand = package.recordedDrawCommands[drawIndex];
		if (IsPreparedPassBindingPlaceholder(drawCommand.passBindingSet))
			drawCommand.passBindingSet.reset();
	}

	for (auto& passInput : package.passCommandInputs)
	{
		switch (passInput.kind)
		{
		case NLS::Render::RenderPassCommandKind::Opaque:
		case NLS::Render::RenderPassCommandKind::Decal:
		case NLS::Render::RenderPassCommandKind::Skybox:
		case NLS::Render::RenderPassCommandKind::Transparent:
		case NLS::Render::RenderPassCommandKind::GBuffer:
		case NLS::Render::RenderPassCommandKind::Lighting:
			ResolvePreparedPassBindingPlaceholders(passInput.recordedDrawCommands, resolvedBindingSet);
			break;
		default:
			ClearPreparedPassBindingPlaceholders(passInput.recordedDrawCommands);
			break;
		}
	}
}

struct BaseSceneRenderer::BackgroundPreviewDrawList : AllDrawables
{
    struct Key
    {
        const BaseSceneRenderer* renderer;
        const Scene* scene;
        uint64_t sceneRevision;
        uint64_t componentsRevision;
        uint64_t meshEpoch;
        uint64_t view;
        uint64_t projection;
        uint32_t visibleLayers;
        uint16_t width;
        uint16_t height;
        bool cullGeometry;
        bool explicitTextures;
        bool allowFallback;
        bool suppressTextureRequests;

        bool operator==(const Key&) const = default;
    };

    Key key{};
    uint64_t materialEpoch = 0u;
    std::unordered_set<const Material*> materials;

    bool MaterialsUnchanged()
    {
        const auto current = Material::GetGlobalMutationEpoch();
        if (materialEpoch == current)
            return true;

        // Other editor views mutate materials between batches. A journal gap
        // or a change to any borrowed material requires a new capture.
        std::array<Render::MaterialMutationRecord, 256> changes;
        size_t count = 0u;
        if (!Material::GetMutationsSince(materialEpoch, changes.data(), changes.size(), count))
            return false;
        for (size_t i = 0; i < count; ++i)
        {
            if (materials.contains(changes[i].material))
                return false;
        }
        materialEpoch = current;
        return true;
    }
};

std::shared_ptr<const BaseSceneRenderer::AllDrawables> BaseSceneRenderer::ResolveBackgroundPreviewDraws(
    BackgroundPreviewDrawCache* cache)
{
    const auto& descriptor = GetDescriptor<SceneDescriptor>();
    const auto& frame = GetFrameDescriptor();
    NLS_PROFILE_NAMED_SCOPE("BackgroundPreview.ResolveDraws");
    const bool staticPrefab = descriptor.viewOptions.previewKind == ScenePreviewKind::Prefab && !descriptor.viewOptions.includeParticles && descriptor.lodTransitionDeltaSeconds == 0.0f;
    const bool singleView = descriptor.additiveScenes.empty() && !descriptor.frustumOverride && !descriptor.overrideMaterial;
    const bool reusable = cache && frame.camera && staticPrefab && singleView && !descriptor.includeSkyboxes && !descriptor.skipSceneDrawables && descriptor.suppressHZBOcclusion;
    if (!reusable)
    {
        if (cache)
            cache->reset();
        return std::make_shared<AllDrawables>(ParseScene(Render::FreezeFrameDescriptor(frame)));
    }

    const auto& camera = *frame.camera;
    const BackgroundPreviewDrawList::Key key{
        this,
        &descriptor.scene,
        descriptor.scene.GetRenderContentRevision(),
        descriptor.scene.GetFastAccessComponentsRevision(),
        Mesh::GetGlobalMutationEpoch(),
        HashCameraViewCompatibility(camera),
        HashMatrix(camera.GetProjectionMatrix()),
        camera.GetVisibleLayerMask(),
        frame.renderWidth,
        frame.renderHeight,
        camera.GetGeometryFrustum() != nullptr,
        descriptor.requireExplicitMaterialTextures,
        descriptor.allowDefaultMaterialForUnresolvedExplicitMaterials,
        descriptor.suppressVisibleMaterialTextureRequests};
    if (*cache && (*cache)->key == key && (*cache)->viewOptions == descriptor.viewOptions && (*cache)->MaterialsUnchanged())
        return *cache;

    auto list = std::make_shared<BackgroundPreviewDrawList>();
    list->key = key;
    list->materialEpoch = Material::GetGlobalMutationEpoch();
    {
        NLS_PROFILE_NAMED_SCOPE("BackgroundPreview.CaptureDraws");
        static_cast<AllDrawables&>(*list) = ParseScene(Render::FreezeFrameDescriptor(frame));
    }
    for (const auto* group : {&list->opaques, &list->decals, &list->transparents, &list->skyboxes})
    {
        for (const auto& entry : *group)
            list->materials.insert(entry.second.material);
    }
    *cache = list;
    return list;
}

BaseSceneRenderer::BackgroundPreviewDrawPrewarmResult
BaseSceneRenderer::PrewarmBackgroundPreviewDraws(
    const Render::FrameDescriptor&,
    const size_t,
    const size_t,
    const std::chrono::microseconds,
    BackgroundPreviewDrawCache*)
{
	return {0u, 0u, false, true};
}

bool BaseSceneRenderer::CaptureThreadedPreparedDraw(
	PipelineState pso,
	const Drawable& drawable,
	PreparedRecordedDraw& outDraw)
{
	auto* bindingProvider = GetFrameObjectBindingProvider();
	if (bindingProvider != nullptr)
	{
		auto* material = drawable.material;
		auto* effectiveShader = material != nullptr ? material->ResolveShaderForLightMode("Forward") : nullptr;
		const bool prepared = effectiveShader != nullptr
			? bindingProvider->PrepareDraw(pso, drawable, *material, *effectiveShader)
			: material != nullptr
				? bindingProvider->PrepareDraw(pso, drawable, *material)
				: bindingProvider->PrepareDraw(pso, drawable);
		if (!prepared)
		{
			return false;
		}
	}

	if (!PrepareRecordedDraw(pso, drawable, outDraw))
		return false;

	if (outDraw.commandBuffer == nullptr && bindingProvider != nullptr)
	{
		Render::FrameObjectBindingProvider::PreparedBindingSets bindingSets;
		if (!bindingProvider->CapturePreparedBindingSets(pso, drawable, bindingSets))
		{
			if (!bindingProvider->IsFramePrepared() ||
				!bindingProvider->CapturePreparedObjectBindingSet(pso, drawable, bindingSets))
			{
				return false;
			}
		}

		// The provider owns the capture slot; a renderer cache would race BeginFrame.
		if (bindingSets.frameBindingSet == nullptr && bindingProvider->IsFramePrepared())
			(void)bindingProvider->CaptureFrameBindingSet(bindingSets.frameBindingSet);
		outDraw.frameBindingSet = std::move(bindingSets.frameBindingSet);
		outDraw.objectBindingSet = std::move(bindingSets.objectBindingSet);
		outDraw.objectConstants = bindingSets.objectConstants;
		outDraw.usesObjectIndex = bindingSets.usesObjectIndex;
	}

	outDraw.commandBuffer.reset();
	return outDraw.pipeline != nullptr &&
		outDraw.materialBindingSet != nullptr &&
		outDraw.mesh != nullptr &&
		outDraw.instanceCount > 0u;
}

bool BaseSceneRenderer::CaptureThreadedPreparedDraw(
	const Drawable& drawable,
	Render::MaterialPipelineStateOverrides pipelineOverrides,
	Render::EComparaisonAlgorithm depthCompareOverride,
	std::string_view lightMode,
	PreparedRecordedDraw& outDraw)
{
	if (drawable.material == nullptr)
		return false;

	return CaptureThreadedPreparedDraw(
		drawable,
		*drawable.material,
		std::move(pipelineOverrides),
		depthCompareOverride,
		lightMode,
		outDraw);
}

bool BaseSceneRenderer::CaptureThreadedPreparedDraw(
	const Drawable& drawable,
	Material& effectiveMaterial,
	Render::MaterialPipelineStateOverrides pipelineOverrides,
	Render::EComparaisonAlgorithm depthCompareOverride,
	std::string_view lightMode,
	PreparedRecordedDraw& outDraw)
{
	return CaptureThreadedPreparedDraw(
		drawable,
		effectiveMaterial,
		std::move(pipelineOverrides),
		depthCompareOverride,
		lightMode,
		outDraw,
		nullptr);
}

bool BaseSceneRenderer::CaptureThreadedPreparedDraw(
	const Drawable& drawable,
	Material& effectiveMaterial,
	Render::MaterialPipelineStateOverrides pipelineOverrides,
	Render::EComparaisonAlgorithm depthCompareOverride,
	std::string_view lightMode,
	PreparedRecordedDraw& outDraw,
	CaptureDrawPhaseTimings* outTimings,
	const PreparedRecordedDraw* preparedTemplate,
	Render::Shader* preparedShader)
{
	if (preparedTemplate != nullptr && (preparedTemplate->commandBuffer != nullptr ||
		preparedTemplate->frameBindingSet != nullptr || preparedTemplate->objectBindingSet != nullptr ||
		preparedTemplate->objectBindingImmutable))
        return false;
    const bool measurePhases = outTimings != nullptr;
	if (measurePhases)
		*outTimings = {};
	const auto elapsedNsSince = [](const std::chrono::steady_clock::time_point start)
	{
		return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now() - start).count());
	};

	auto effectivePso = CreatePipelineState();
	auto* bindingProvider = GetFrameObjectBindingProvider();
	const auto prepareDrawStart = measurePhases ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point {};
	if (bindingProvider != nullptr)
	{
		auto* effectiveShader = preparedShader != nullptr ? preparedShader : lightMode.empty()
			? effectiveMaterial.GetShader()
			: effectiveMaterial.ResolveShaderForLightMode(lightMode);
		const bool prepared = effectiveShader != nullptr
			? bindingProvider->PrepareDraw(effectivePso, drawable, effectiveMaterial, *effectiveShader)
			: bindingProvider->PrepareDraw(effectivePso, drawable, effectiveMaterial);
		if (!prepared)
		{
            return false;
        }
	}
	if (measurePhases)
		outTimings->prepareDrawNs += elapsedNsSince(prepareDrawStart);

	const auto snapshotBufferCreationCountBefore =
		GetExplicitUniformSnapshotBufferCreationCount();
	const auto prepareRecordedDrawStart =
		measurePhases ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point {};
	if (preparedTemplate != nullptr)
	{
		outDraw = *preparedTemplate;
		outDraw.objectConstants = {};
		outDraw.usesObjectIndex = false;
	}
	else if (!PrepareRecordedDraw(
		drawable,
		effectiveMaterial,
		pipelineOverrides,
		depthCompareOverride,
		lightMode,
		outDraw))
        return false;
    if (measurePhases)
		outTimings->prepareRecordedDrawNs += elapsedNsSince(prepareRecordedDrawStart);
	const auto snapshotBufferCreationCountAfter =
		GetExplicitUniformSnapshotBufferCreationCount();
	if (snapshotBufferCreationCountAfter > snapshotBufferCreationCountBefore)
	{
		if (auto* stats = GetMutableRendererStats(); stats != nullptr)
		{
			stats->RecordRenderSnapshotBufferCreation(
				snapshotBufferCreationCountAfter - snapshotBufferCreationCountBefore);
		}
	}

	if (outDraw.commandBuffer == nullptr && bindingProvider != nullptr)
	{
		const auto captureBindingSetsStart =
			measurePhases ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point {};
		Render::FrameObjectBindingProvider::PreparedBindingSets bindingSets;
		{
			if (!bindingProvider->CapturePreparedBindingSets(effectivePso, drawable, bindingSets))
			{
				if (!bindingProvider->IsFramePrepared() ||
					!bindingProvider->CapturePreparedObjectBindingSet(effectivePso, drawable, bindingSets))
				{
                    return false;
                }
			}
		}

		if (bindingSets.frameBindingSet == nullptr && bindingProvider->IsFramePrepared())
		{
			(void)bindingProvider->CaptureFrameBindingSet(bindingSets.frameBindingSet);
		}
		outDraw.frameBindingSet = std::move(bindingSets.frameBindingSet);
		outDraw.objectBindingSet = std::move(bindingSets.objectBindingSet);
		outDraw.objectConstants = bindingSets.objectConstants;
		outDraw.usesObjectIndex = bindingSets.usesObjectIndex;
		if (measurePhases)
			outTimings->captureBindingSetsNs += elapsedNsSince(captureBindingSetsStart);
	}

	outDraw.commandBuffer.reset();
	return outDraw.pipeline != nullptr &&
		outDraw.materialBindingSet != nullptr &&
		outDraw.mesh != nullptr &&
		outDraw.instanceCount > 0u;
}

SceneLightingProvider& BaseSceneRenderer::GetSceneLightingProvider()
{
    return NLS::Render::RenderingThreadSystem::IsInRenderingThread()
        ? *m_renderSceneLightingProvider : *m_sceneLightingProvider;
}

const SceneLightingProvider& BaseSceneRenderer::GetSceneLightingProvider() const
{
    return NLS::Render::RenderingThreadSystem::IsInRenderingThread()
        ? *m_renderSceneLightingProvider : *m_sceneLightingProvider;
}

std::shared_ptr<const SceneOcclusionPrimitivePacketBuildResult>
BaseSceneRenderer::GetLastHZBOcclusionPrimitivePacketBuildResult() const
{
	std::lock_guard lock(m_lastParseResultMutex);
	return m_publishedHZBOcclusionPrimitivePacketBuildResult;
}

const SceneOcclusionHistory& BaseSceneRenderer::GetHZBOcclusionHistoryForTesting() const
{
	return m_hzbOcclusionHistory;
}

void BaseSceneRenderer::SetLargeSceneSettings(const LargeSceneSettings& settings)
{
	m_largeSceneSettings = settings;
}

const LargeSceneSettings& BaseSceneRenderer::GetLargeSceneSettings() const
{
	return m_largeSceneSettings;
}

bool BaseSceneRenderer::HasLastVisiblePickablePrimitiveDrawSources() const
{
	std::lock_guard lock(m_lastParseResultMutex);
	return m_publishedHasVisiblePickablePrimitiveDrawSources;
}

std::shared_ptr<const std::vector<ScenePickablePrimitiveDrawSource>>
BaseSceneRenderer::GetLastVisiblePickablePrimitiveDrawSources() const
{
	std::lock_guard lock(m_lastParseResultMutex);
	return m_publishedVisiblePickablePrimitiveDrawSources;
}

bool BaseSceneRenderer::HasCompletedVisibleMaterialTexturePumpForReadback() const
{
	const auto texturePumpState = GetVisibleMaterialTexturePumpState(*this);
	if (!texturePumpState.lastPumpCompletedFullScan)
		return false;

	if (!NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
		return true;

	const auto diagnostics =
		NLS::Core::TextureManager::GetAsyncArtifactRequestDiagnostics();
	return diagnostics.totalRequests == 0u &&
		diagnostics.activeRequests == 0u &&
		diagnostics.readyRequests == 0u &&
		diagnostics.queuedRequests == 0u;
}

const Render::DrawCallOptimizationStats& BaseSceneRenderer::GetLastDrawCallOptimizationStats() const
{
	return m_renderScene.GetLastDrawCallOptimizationStats();
}

#if defined(NLS_ENABLE_TEST_HOOKS)
const Render::DrawCallOptimizationStats& BaseSceneRenderer::GetLastDrawCallOptimizationStatsForTesting() const
{
	return GetLastDrawCallOptimizationStats();
}
#endif

SceneOcclusionFrameInput BaseSceneRenderer::GetLastHZBOcclusionFrameInput() const
{
	std::lock_guard lock(m_lastParseResultMutex);
	return m_publishedHZBOcclusionFrameInput;
}

bool BaseSceneRenderer::HasPendingHZBOcclusionObservationFrame() const
{
	return !m_hzbPendingOcclusionObservationBatch.primitiveInputs.empty();
}

void BaseSceneRenderer::DiscardPendingHZBOcclusionObservationFrame()
{
	m_hzbPendingOcclusionObservationBatch = {};
}

void BaseSceneRenderer::BeginHZBOcclusionObservationFrame(
	const SceneOcclusionFrameInput& frame,
	std::span<const SceneOcclusionPrimitiveInput> primitiveInputs)
{
	std::vector<SceneOcclusionPrimitiveInput> inputs(
		primitiveInputs.begin(),
		primitiveInputs.end());
	m_hzbPendingOcclusionObservationBatch =
		SceneOcclusionSystem::CreatePendingObservationBatch(frame, inputs);
}

SceneOcclusionObservationStats BaseSceneRenderer::CompleteHZBOcclusionObservationFrame(
	std::span<const uint32_t> primitiveResultFlags)
{
	if (m_hzbPendingOcclusionObservationBatch.primitiveInputs.empty())
		return {};

	std::vector<uint32_t> flags(primitiveResultFlags.begin(), primitiveResultFlags.end());
	auto readyBatch = SceneOcclusionSystem::CompleteObservationBatchWithPrimitiveResultFlags(
		m_hzbPendingOcclusionObservationBatch,
		flags);
	const auto stats = SceneOcclusionSystem::ApplyReadyObservationBatch(
		m_hzbOcclusionHistory,
		readyBatch.frame,
		readyBatch);
	if (stats.discardedPrimitiveCount == 0u && stats.observedPrimitiveCount == readyBatch.primitiveInputs.size())
		m_hzbQueryState.CompleteObservation(readyBatch.frame,
			std::any_of(readyBatch.observations.begin(), readyBatch.observations.end(),
				[](const auto& observation) { return observation.occluded; }));

	if (NLS::Render::DriverRendererAccess::GetDiagnosticsSettings(m_driver).logRenderDrawPath)
	{
		const auto flaggedOccludedCount = static_cast<uint64_t>(std::count_if(
			flags.begin(),
			flags.end(),
			[](const uint32_t flag)
			{
				return flag != 0u;
			}));
		NLS_LOG_INFO(
			"[BaseSceneRenderer][HZBObservation] readbackFlags=" +
			std::to_string(flags.size()) +
			" gpuOccludedFlags=" +
			std::to_string(flaggedOccludedCount) +
			" observed=" +
			std::to_string(stats.observedPrimitiveCount) +
			" appliedOccluded=" +
			std::to_string(stats.occludedPrimitiveCount) +
			" appliedVisible=" +
			std::to_string(stats.visiblePrimitiveCount) +
			" discarded=" +
			std::to_string(stats.discardedPrimitiveCount) +
			" stale=" +
			std::to_string(stats.staleFrameCount) +
			" incompatibleView=" +
			std::to_string(stats.incompatibleViewCount));
	}
	m_hzbPendingOcclusionObservationBatch = {};
	return stats;
}

void BaseSceneRenderer::RefreshSceneLightingDescriptor(Scene& scene)
{
	NLS_PROFILE_SCOPE();
	m_sceneLightingProvider->Collect(scene);
	SetSceneLightingDescriptor();
}

void BaseSceneRenderer::SetSceneLightingDescriptor()
{
		// The descriptor map and scene-component lights belong to the Game Thread.
	const auto published = GetSceneLightingProvider().ReadPublishedLightingDescriptor();
	const std::vector<std::reference_wrapper<const NLS::Render::Light>> lights =
		published != nullptr
			? published->lights
			: std::vector<std::reference_wrapper<const NLS::Render::Light>> {};

	if (HasDescriptor<LightingDescriptor>())
		RemoveDescriptor<LightingDescriptor>();
	AddDescriptor<LightingDescriptor>(LightingDescriptor{ lights });
}

void BaseSceneRenderer::ConfigureRenderSceneSynchronizationDepth()
{
	std::lock_guard additiveScenesLock(m_additiveRenderScenesMutex);
	if (!NLS::Render::DriverRendererAccess::IsThreadedRenderingEnabled(m_driver))
	{
		// Inline path: capture and resolve still alternate, so one is correct and
		// keeps the "unresolved capture is refused" guard meaningful.
		m_renderScene.SetMaxOutstandingSynchronizations(1u);
		for (auto& entry : m_additiveRenderScenes)
			entry.second->SetMaxOutstandingSynchronizations(1u);
		return;
	}

	// The game thread runs ahead by however many frames the pipeline can hold, so
	// the depth has to match or the next capture is refused and that frame is
	// dropped. Two is the floor: with the game thread strictly ahead of the render
	// thread, one outstanding capture is already occupied by the frame being
	// resolved.
	size_t depth = NLS::Render::DriverRendererAccess::GetFrameResourceSlotCount(m_driver);
	depth = (std::max)(size_t { 2u }, depth);

	if (m_renderScene.GetMaxOutstandingSynchronizations() != depth)
		m_renderScene.SetMaxOutstandingSynchronizations(depth);
	for (auto& entry : m_additiveRenderScenes)
	{
		if (entry.second->GetMaxOutstandingSynchronizations() != depth)
			entry.second->SetMaxOutstandingSynchronizations(depth);
	}
}

void BaseSceneRenderer::DrawModelWithSingleMaterial(
	Render::PipelineState p_pso,
	RenderMesh& p_mesh,
	RenderMaterial& p_material,
	const Maths::Matrix4& p_modelMatrix
)
{
	auto stateMask = p_material.GenerateStateMask();
	auto userMatrix = Maths::Matrix4::Identity;

	auto engineDrawableDescriptor = EngineDrawableDescriptor{
		p_modelMatrix,
		userMatrix
	};

	Render::Drawable element;
	element.mesh = &p_mesh;
	element.material = &p_material;
	element.stateMask = stateMask;
	element.AddDescriptor(engineDrawableDescriptor);

	DrawEntity(element);
}

void BaseSceneRenderer::ReleaseUnresolvedSceneParseCapture(SceneParseInput& input)
{
	for (auto& capture : input.scenes)
	{
		// Queued updates own the capture independently of the view frame. Dropping
		// the view must neither discard them nor mutate the proxy store on Game.
		if (capture.synchronizationResult != nullptr)
			continue;
		if (capture.renderScene == nullptr)
			continue;

		// Skip anything the resolve already consumed: applying one batch twice would
		// duplicate proxy updates, so release only what is still claimed.
		if (!capture.renderScene->HasOutstandingSynchronization(capture.syncRequest.captureSerial))
			continue;

		NLS::Render::EnqueueRenderCommand<struct DroppedSceneProxyUpdateCommand>(
			[lifetime = std::weak_ptr(m_sceneParseCaptureLifetime),
			 renderScene = capture.renderScene, request = capture.syncRequest,
			 owner = capture.renderSceneOwner]
			{
				if (!lifetime.expired())
					renderScene->ApplyDroppedSynchronizeCapture(request);
				else if (request.proxyStore != nullptr && !request.proxyBatch.commands.empty())
					(void)request.proxyStore->Apply(request.proxyBatch);
			});
	}
}

BaseSceneRenderer::AllDrawables BaseSceneRenderer::ResolveSceneParse(
	SceneParseInput& input,
	const NLS::Render::FrozenFrameDescriptor& frame)
	{
		NLS_PROFILE_SCOPE();
		m_renderSceneGameObjectCount = 0u;
		for (const auto& capture : input.scenes)
			if (capture.isMainScene)
				m_renderSceneGameObjectCount = capture.syncRequest.sceneGameObjectCount;
		const bool logStartupParseSceneStages = []()
		{
			static bool shouldLog = true;
			const bool result = shouldLog;
			shouldLog = false;
			return result;
		}();
		auto startupParseSceneStageBegin = std::chrono::steady_clock::now();
		auto logStartupParseSceneStage =
			[&startupParseSceneStageBegin, logStartupParseSceneStages](const char* stage)
			{
				if (!logStartupParseSceneStages)
					return;

				const auto now = std::chrono::steady_clock::now();
				NLS_LOG_INFO(
					std::string("[Startup] BaseSceneRenderer::ParseScene stage ") +
					stage +
					" elapsedMs=" +
					std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
						now - startupParseSceneStageBegin).count()));
				startupParseSceneStageBegin = now;
			};

		if (NLS::Core::ServiceLocator::Contains<AssetLoadService>())
		{
			auto& assets = NLS::Core::ServiceLocator::Get<AssetLoadService>();
			const auto snapshot = assets.CurrentManifestSnapshot();
			for (auto iterator = m_pendingMaterialTextureLoads.begin(); iterator != m_pendingMaterialTextureLoads.end();)
			{
				if (iterator->second.snapshot == snapshot)
				{
					++iterator;
					continue;
				}
				assets.CancelAsync(iterator->second.request);
				iterator = m_pendingMaterialTextureLoads.erase(iterator);
			}
			assets.PumpAsyncLoads(1u);
		}
		logStartupParseSceneStage("PumpAsyncTextureLoads");

		m_lastCullReasonDebugSnapshot = {};
	// Publication moves the working result into an immutable snapshot. Retain
	// that owner while this frame consumes its inputs; the working vector is
	// empty after publication and cannot carry temporal visibility to this frame.
	const auto previousHZBOcclusionPackets = GetLastHZBOcclusionPrimitivePacketBuildResult();
	const std::vector<SceneOcclusionPrimitiveInput> emptyPreviousHZBOcclusionPrimitiveInputs;
	const auto& previousHZBOcclusionPrimitiveInputs = previousHZBOcclusionPackets != nullptr
		? previousHZBOcclusionPackets->primitiveInputs : emptyPreviousHZBOcclusionPrimitiveInputs;
	m_lastHZBOcclusionPrimitivePacketBuildResult = {};

	OpaqueDrawables opaques;
	DecalDrawables decals;
	TransparentDrawables transparents;
	SkyboxDrawables skyboxes;

	auto& camera = *frame.descriptor.camera;
	// Every descriptor read the resolve half needs was frozen by BeginSceneParse:
	// the descriptor itself is game-thread state.
	const auto overrideMaterial = input.overrideMaterial;
	std::optional<Render::Frustum> frustum = std::nullopt;

	if (camera.HasFrustumGeometryCulling())
	{
		auto& frustumOverride = input.frustumOverride;
		frustum = frustumOverride ? frustumOverride : camera.GetFrustum();
	}

	// Resolved once by BeginSceneParse so both halves agree on the same settings.
	auto occlusionSettings = input.occlusionSettings;
	// Resolve all scenes before culling: an additive occluder can reveal
	// targets in the primary scene without changing those targets themselves.
	std::vector<RenderSceneSyncStats> resolvedSyncStats;
	std::vector<uint64_t> depthSceneIds;
	resolvedSyncStats.reserve(input.scenes.size());
	depthSceneIds.reserve(input.scenes.size());
	bool depthChanged = false;
	uint64_t depthPrimitiveCount = 0u;
	for (const auto& capture : input.scenes)
	{
		auto& renderScene = *capture.renderScene;
		RenderSceneSyncStats syncStats;
			{
				NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::SynchronizeRenderScene");
				// The proxy batch was collected during BeginSceneParse; this half
				// only applies it and rebuilds, which needs no scene dereference.
				if (capture.synchronizationResult != nullptr)
				{
					if (!capture.synchronizationResult->completed)
						throw std::logic_error("Scene proxy update did not precede its render frame");
					syncStats = capture.synchronizationResult->stats;
				}
					else
					syncStats = renderScene.CompleteSynchronize(
					capture.syncRequest,
					{
						input.defaultMaterial,
						input.overrideMaterial,
						capture.requireExplicitMaterialTextures,
						capture.allowDefaultMaterialForUnresolvedExplicitMaterials,
						&input.occlusionSettings,
						capture.trustSceneRenderContentRevision
					});
			}

		resolvedSyncStats.push_back(syncStats);
		depthSceneIds.push_back(renderScene.GetSceneId());
		depthPrimitiveCount += renderScene.GetPrimitiveCount();
		depthChanged = depthChanged || !renderScene.GetLastDirtyPrimitiveHandles().empty() ||
			!renderScene.GetLastRemovedPrimitiveHandles().empty() || syncStats.rebuiltCachedCommandCount != 0u;
		if (syncStats.detectedRenderContentChange)
			m_sceneRenderContentRevision.fetch_add(1u, std::memory_order_relaxed);
	}
	if (depthSceneIds != m_hzbDepthSceneIds)
	{
		depthChanged = true;
		m_hzbDepthSceneIds = std::move(depthSceneIds);
	}
	if (depthChanged)
		m_hzbStaticGeometry = std::all_of(input.scenes.begin(), input.scenes.end(),
			[](const auto& capture) { return capture.renderScene->HasStaticOcclusionGeometry(); });

	SceneOcclusionFrameInput occlusionFrameInput;
	occlusionFrameInput.enabled = occlusionSettings.enableHZBOcclusion;
	occlusionFrameInput.backendSupported = occlusionSettings.enableHZBOcclusion;
	occlusionFrameInput.historyTextureValid = occlusionSettings.enableHZBOcclusion;
	occlusionFrameInput.frameSerial = ++m_hzbOcclusionFrameSerial;
	occlusionFrameInput.maxHistoryAge = occlusionSettings.maxOcclusionHistoryAge;
	occlusionFrameInput.viewKey = BuildHZBViewKey(frame.descriptor);
	occlusionFrameInput.viewCompatibilityHash = HashCameraViewCompatibility(camera);
	occlusionFrameInput.projectionHash = HashMatrix(camera.GetProjectionMatrix());
	occlusionFrameInput.jitterHash = 0u;
	occlusionFrameInput.depthFormatKey = ResolveDepthFormatKey(frame.descriptor);
	occlusionFrameInput.viewportWidth = static_cast<uint32_t>(frame.descriptor.renderWidth);
	occlusionFrameInput.viewportHeight = static_cast<uint32_t>(frame.descriptor.renderHeight);
	size_t visibilityHash = static_cast<size_t>(occlusionFrameInput.viewCompatibilityHash);
	HashCombine(visibilityHash, static_cast<size_t>(camera.GetVisibleLayerMask()));
	HashCombine(visibilityHash, static_cast<size_t>(input.viewOptions.geometryMode));
	for (const auto id : input.viewOptions.hiddenObjectIds)
		HashCombine(visibilityHash, static_cast<size_t>(id));
	for (const auto id : input.viewOptions.selectionWireIds)
		HashCombine(visibilityHash, static_cast<size_t>(id));
	occlusionFrameInput.viewCompatibilityHash = visibilityHash != 0u ? visibilityHash : 1u;
	const bool staticDepth = m_hzbStaticGeometry && depthPrimitiveCount != 0u &&
		!occlusionSettings.enableLOD && !occlusionSettings.enableHLOD &&
		input.particles.empty() && input.sprites.empty() && !input.frustumOverride.has_value() &&
		input.overrideMaterial == nullptr && input.viewOptions.geometryMode == SceneGeometryDrawMode::Shaded;
	if (m_hzbQueryState.BeginFrame(occlusionFrameInput, depthChanged, staticDepth,
		HasPendingHZBOcclusionObservationFrame()))
		m_hzbOcclusionHistory.Clear();
	const bool rebuildHZBPackets = occlusionFrameInput.requestObservation;
	occlusionSettings.enableHZBOcclusion = occlusionFrameInput.enabled;
	m_lastHZBOcclusionFrameInput = occlusionFrameInput;
		logStartupParseSceneStage("BuildOcclusionFrameInput");

	if (occlusionSettings.enableHZBOcclusion && previousHZBOcclusionPackets != m_hzbPartitionedPackets)
	{
		NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::PartitionPreviousHZBInputs");
		m_hzbInputsByScene.clear();
		for (const auto& primitive : previousHZBOcclusionPrimitiveInputs)
			m_hzbInputsByScene[primitive.handle.sceneId].push_back(primitive);
		m_hzbPartitionedPackets = previousHZBOcclusionPackets;
	}
	const auto& previousHZBOcclusionPrimitiveInputsByScene = m_hzbInputsByScene;

	uint64_t rebuiltCachedCommandCount = 0u;
	uint64_t rawVisibleObjectCount = 0u;
	uint64_t submittedSceneDrawCount = 0u;
	uint64_t dynamicInstanceGroupCount = 0u;
	uint64_t largestInstanceGroupSize = 0u;
	uint64_t opaqueSortTokenHitCount = 0u;
	uint64_t opaqueSortTokenRebuildCount = 0u;
	uint64_t objectDataOverflowDroppedObjectCount = 0u;
	const uint64_t streamingFrameSerial = ++m_streamingResidencyFrameSerial;
	std::vector<uint64_t> currentFrameStreamingDependencyPins;
	std::unordered_set<uint64_t> currentFrameStreamingDependencyPinSet;
	StreamingResidencyPlanInput allSceneStreamingInput;
	allSceneStreamingInput.frameSerial = streamingFrameSerial;
	NLS::Render::LargeSceneTelemetry occlusionPruneTelemetry;

	auto recordOcclusionPrune = [&occlusionPruneTelemetry](
		const SceneOcclusionHistoryPruneStats& stats,
		const uint64_t elapsedNs)
	{
		occlusionPruneTelemetry.hzbHistoryPruneTouchedHandleCount += stats.touchedHandleCount;
		occlusionPruneTelemetry.hzbHistoryPruneRemovedHandleCount += stats.removedHandleCount;
		occlusionPruneTelemetry.hzbHistoryPruneRemovedKeyCount += stats.removedKeyCount;
		occlusionPruneTelemetry.hzbHistoryPruneTimeNs += elapsedNs;
	};

		auto appendSceneDrawables = [&](
			const SceneSynchronizeCapture& capture, const RenderSceneSyncStats& syncStats)
		{
			RenderScene& renderScene = *capture.renderScene;
			if (&renderScene == &m_renderScene)
			{
				// Hold the handle for the whole read: the store may be replaced by a
				// later synchronization, and this walk must see one consistent store.
				if (const auto proxyStore = renderScene.GetProxyStoreHandle())
				{
					if (input.viewOptions.previewLighting)
						m_renderSceneLightingProvider->CollectPreview(camera);
					else
						m_renderSceneLightingProvider->CollectFromStore(*proxyStore, input.viewOptions.hiddenObjectIds);
				}
			}
			logStartupParseSceneStage("SynchronizeRenderScene");
			rebuiltCachedCommandCount += syncStats.rebuiltCachedCommandCount;
		const auto previousInputsIt = previousHZBOcclusionPrimitiveInputsByScene.find(renderScene.GetSceneId());
		const auto& previousSceneHZBOcclusionPrimitiveInputs =
			previousInputsIt != previousHZBOcclusionPrimitiveInputsByScene.end()
				? previousInputsIt->second
				: emptyPreviousHZBOcclusionPrimitiveInputs;
		SceneOcclusionState occlusionState;
		occlusionState.frameInput = occlusionFrameInput;
		occlusionState.history = &m_hzbOcclusionHistory;
		if (occlusionSettings.enableHZBOcclusion && !previousSceneHZBOcclusionPrimitiveInputs.empty())
			occlusionState.primitiveInputs = &previousSceneHZBOcclusionPrimitiveInputs;
		uint64_t hzbBuildTimeNs = 0u;
		RenderSceneVisibleQueues retainedDrawables;
		{
			NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::GatherVisibleCommands");
			RenderSceneVisibilityOptions visibilityOptions;
			visibilityOptions.frustum = frustum ? &frustum.value() : nullptr;
			visibilityOptions.cameraPosition = camera.GetPosition();
			visibilityOptions.visibleLayerMask = camera.GetVisibleLayerMask();
                visibilityOptions.hiddenObjectIds = input.viewOptions.hiddenObjectIds;
                visibilityOptions.selectionWireIds = input.viewOptions.selectionWireIds;
                if (!visibilityOptions.hiddenObjectIds.empty()) visibilityOptions.allowHLOD = false;
			visibilityOptions.largeSceneSettings = &occlusionSettings;
			visibilityOptions.lodBias = occlusionSettings.lodBias;
			visibilityOptions.verticalFovRadians = Maths::DegreesToRadians(camera.GetFov());
			visibilityOptions.lodHistoryViewKey = 0u;
			// Each view gathers once per frame, so advance the LOD fade clock here.
			visibilityOptions.enableLODTransitionClock = true;
			visibilityOptions.lodTransitionDeltaSeconds = input.lodTransitionDeltaSeconds;
			visibilityOptions.allowHLOD = input.viewOptions.hiddenObjectIds.empty();
			// Frozen by BeginSceneParse: the editor override reads the game-thread
			// descriptor map, which this half must not touch.
			visibilityOptions.inspectionRootInstanceIds = input.inspectionRootInstanceIds;
			visibilityOptions.editorInspectionView = !visibilityOptions.inspectionRootInstanceIds.empty();
			visibilityOptions.enableCullReasonDebugSnapshot = input.publishCullReasonDebugSnapshots;
			visibilityOptions.maxCullReasonDebugSnapshotEntries = input.cullReasonDebugSnapshotMaxEntries;
			visibilityOptions.occlusion = occlusionState.primitiveInputs != nullptr ? &occlusionState : nullptr;
				visibilityOptions.representationResidency = &m_lastRepresentationResidency;
				retainedDrawables = renderScene.GatherVisibleCommands(visibilityOptions);
			}
			logStartupParseSceneStage("GatherVisibleCommands");
			const auto sceneStats = renderScene.GetLastDrawCallOptimizationStats();
			// Publish the pickable snapshot only once it is complete. Sticky
			// across frames so a picking request that lands on a frame without a
			// scene parse still uses the visible-source path instead of rescanning
			// every renderer.
			m_lastVisiblePickablePrimitiveDrawSources.clear();
			renderScene.AppendPickablePrimitiveDrawSourcesForHandles(
				renderScene.GetLastVisiblePrimitiveHandles(),
				m_lastVisiblePickablePrimitiveDrawSources);
			m_hasLastVisiblePickablePrimitiveDrawSources = true;
			logStartupParseSceneStage("AppendPickablePrimitiveDrawSources");
		dynamicInstanceGroupCount += sceneStats.dynamicInstanceGroupCount;
		largestInstanceGroupSize = std::max(largestInstanceGroupSize, sceneStats.largestInstanceGroupSize);
		opaqueSortTokenHitCount += sceneStats.opaqueSortTokenHitCount;
		opaqueSortTokenRebuildCount += sceneStats.opaqueSortTokenRebuildCount;
		objectDataOverflowDroppedObjectCount += sceneStats.objectDataOverflowDroppedObjectCount;
		auto largeSceneTelemetry = renderScene.GetLastLargeSceneTelemetry();
		SetLastCullReasonDebugSnapshot(renderScene.GetLastCullReasonDebugSnapshot());
		if (rebuildHZBPackets)
		{
			NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::BuildHZBObservationPackets");
			const auto candidateStart = std::chrono::steady_clock::now();
			const auto hzbObservationCandidateHandles = SceneOcclusionSystem::BuildHZBObservationCandidateHandles(
				renderScene.GetLastVisiblePrimitiveHandles(),
				previousSceneHZBOcclusionPrimitiveInputs,
				renderScene.GetSceneId());
			hzbBuildTimeNs += ElapsedNanoseconds(candidateStart);
			const auto snapshotStart = std::chrono::steady_clock::now();
			const auto hzbPrimitiveSnapshot = renderScene.CreatePrimitiveSnapshotForHandles(
				hzbObservationCandidateHandles,
				{});
			hzbBuildTimeNs += ElapsedNanoseconds(snapshotStart);

			const auto packetSourceStart = std::chrono::steady_clock::now();
			const auto packetSources = SceneOcclusionSystem::BuildHZBPrimitivePacketSources(
				hzbPrimitiveSnapshot,
				hzbObservationCandidateHandles);
			hzbBuildTimeNs += ElapsedNanoseconds(packetSourceStart);
			SceneOcclusionPrimitivePacketBuildInput packetInput;
			packetInput.viewProjection = camera.GetGpuProjectionMatrix() * camera.GetViewMatrix();
			packetInput.viewportWidth = static_cast<uint32_t>(frame.descriptor.renderWidth);
			packetInput.viewportHeight = static_cast<uint32_t>(frame.descriptor.renderHeight);
			const auto packetBuildStart = std::chrono::steady_clock::now();
			const auto packetBuild = SceneOcclusionSystem::BuildHZBPrimitivePackets(
				packetInput,
				packetSources.sources);
			hzbBuildTimeNs += ElapsedNanoseconds(packetBuildStart);
			m_lastHZBOcclusionPrimitivePacketBuildResult.rejectedPrimitiveCount +=
				packetSources.rejectedPrimitiveCount + packetBuild.rejectedPrimitiveCount;
			m_lastHZBOcclusionPrimitivePacketBuildResult.primitiveInputs.insert(
				m_lastHZBOcclusionPrimitivePacketBuildResult.primitiveInputs.end(),
				packetBuild.primitiveInputs.begin(),
				packetBuild.primitiveInputs.end());
				m_lastHZBOcclusionPrimitivePacketBuildResult.primitivePackets.insert(
					m_lastHZBOcclusionPrimitivePacketBuildResult.primitivePackets.end(),
					packetBuild.primitivePackets.begin(),
					packetBuild.primitivePackets.end());
			}
			logStartupParseSceneStage("BuildHZBObservationPackets");
			{
				NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::RegisterStreamingDependencies");
			RegisterRuntimeStreamingDependencies(
				m_streamingResidency,
				renderScene.GetLastVisiblePrimitiveHandles(),
				renderScene.GetLastRepresentationStreamingInterest());
			AppendRuntimeStreamingDependencyPins(
				currentFrameStreamingDependencyPins,
				currentFrameStreamingDependencyPinSet,
				renderScene.GetLastVisiblePrimitiveHandles(),
				renderScene.GetLastRepresentationStreamingInterest());
			allSceneStreamingInput.visiblePrimitiveHandles.insert(
				allSceneStreamingInput.visiblePrimitiveHandles.end(),
				renderScene.GetLastVisiblePrimitiveHandles().begin(),
				renderScene.GetLastVisiblePrimitiveHandles().end());
				allSceneStreamingInput.representationStreamingInterest.insert(
					allSceneStreamingInput.representationStreamingInterest.end(),
					renderScene.GetLastRepresentationStreamingInterest().begin(),
					renderScene.GetLastRepresentationStreamingInterest().end());
			}
			logStartupParseSceneStage("RegisterStreamingDependencies");
			largeSceneTelemetry.hzbBuildTimeNs += hzbBuildTimeNs;
		m_rendererStats.RecordLargeSceneTelemetry(largeSceneTelemetry);
		// Publish pooled-transient counters next to the existing renderer
		// telemetry so editors read one frame-info snapshot instead of querying
		// the driver separately.
		{
			const auto poolDiagnostics =
				NLS::Render::DriverResourceAccess::GetTransientPoolDiagnostics(m_driver);
			NLS::Render::FrameInfo::TransientPoolTelemetry poolTelemetry;
			poolTelemetry.availableTextureCount = poolDiagnostics.stats.availableTextureCount;
			poolTelemetry.pendingRetirementTextureCount = poolDiagnostics.stats.pendingRetirementTextureCount;
			poolTelemetry.availableBufferCount = poolDiagnostics.stats.availableBufferCount;
			poolTelemetry.pendingRetirementBufferCount = poolDiagnostics.stats.pendingRetirementBufferCount;
			poolTelemetry.quarantinedCount = poolDiagnostics.stats.quarantinedCount;
			poolTelemetry.cachedTextureBytes = poolDiagnostics.stats.cachedTextureBytes;
			poolTelemetry.cachedBufferBytes = poolDiagnostics.stats.cachedBufferBytes;
			poolTelemetry.createdTextureCount = poolDiagnostics.stats.createdTextureCount;
			poolTelemetry.createdBufferCount = poolDiagnostics.stats.createdBufferCount;
			poolTelemetry.reuseTextureCount = poolDiagnostics.stats.reuseTextureCount;
			poolTelemetry.reuseBufferCount = poolDiagnostics.stats.reuseBufferCount;
			poolTelemetry.retiredTextureCount = poolDiagnostics.stats.retiredTextureCount;
			poolTelemetry.retiredBufferCount = poolDiagnostics.stats.retiredBufferCount;
			poolTelemetry.quarantined = poolDiagnostics.quarantined;
			poolTelemetry.quarantineDiagnostic = poolDiagnostics.quarantineDiagnostic;
			// RDG selection health: a rejection means the frame silently fell
			// back to the legacy plan, which draws correctly but hides a divergence.
			{
				const auto rdgDiagnostics = NLS::Render::GetRdgSelectionDiagnostics();
				NLS::Render::FrameInfo::RdgSelectionTelemetry rdgTelemetry;
				rdgTelemetry.authoritative = rdgDiagnostics.authoritative;
				rdgTelemetry.rejectedSelectionCount = rdgDiagnostics.rejectedSelectionCount;
				rdgTelemetry.lastRejectionReason = rdgDiagnostics.lastRejectionReason;
				rdgTelemetry.submittedPassCount = rdgDiagnostics.submittedPassCount;
				rdgTelemetry.rdgSelectedPassCount = rdgDiagnostics.rdgSelectedPassCount;
				m_rendererStats.RecordRdgSelectionTelemetry(rdgTelemetry);
			}
			m_rendererStats.RecordTransientPoolTelemetry(poolTelemetry);
		}
		if (NLS::Render::DriverRendererAccess::GetDiagnosticsSettings(m_driver).logRenderDrawPath)
		{
			NLS_LOG_INFO(
				"[BaseSceneRenderer][LargeScene] registered=" +
				std::to_string(largeSceneTelemetry.registeredPrimitiveCount) +
				" visible=" +
				std::to_string(largeSceneTelemetry.visiblePrimitiveCount) +
				" rawDraws=" +
				std::to_string(largeSceneTelemetry.rawVisibleDrawCount) +
				" submittedDraws=" +
				std::to_string(largeSceneTelemetry.submittedDrawCount) +
				" occlusionTests=" +
				std::to_string(largeSceneTelemetry.occlusionTestCount) +
				" occlusionCulled=" +
				std::to_string(largeSceneTelemetry.occlusionCulledCount) +
				" hzbPackets=" +
				std::to_string(m_lastHZBOcclusionPrimitivePacketBuildResult.primitivePackets.size()) +
				" hzbRejected=" +
				std::to_string(m_lastHZBOcclusionPrimitivePacketBuildResult.rejectedPrimitiveCount));
		}

		rawVisibleObjectCount += sceneStats.rawVisibleObjectCount;
		submittedSceneDrawCount += sceneStats.submittedSceneDrawCount;
		{
			NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::AppendVisibleDrawables");
			opaques.insert(
				opaques.end(),
				std::make_move_iterator(retainedDrawables.opaques.begin()),
				std::make_move_iterator(retainedDrawables.opaques.end()));
			decals.insert(
				decals.end(),
				std::make_move_iterator(retainedDrawables.decals.begin()),
				std::make_move_iterator(retainedDrawables.decals.end()));
			transparents.insert(
				transparents.end(),
				std::make_move_iterator(retainedDrawables.transparents.begin()),
				std::make_move_iterator(retainedDrawables.transparents.end()));
		}

		if (!capture.includeSkyboxes)
			return;

	const std::shared_ptr<SceneRenderStore> skyboxStore = renderScene.GetProxyStoreHandle();
	if (skyboxStore == nullptr)
		return;
	skyboxStore->ForEachSkyBox(
			[&skyboxes, &input](
				const SceneProxyHandle&,
				const SceneProxyPayload& payload,
				const SceneProxyTransformState& transform)
			{
				if (!payload.ownerAlive || !payload.ownerActive || input.viewOptions.IsObjectHidden(static_cast<int32_t>(payload.ownerInstanceId)) ||
					payload.resources.mesh == nullptr || payload.resources.material == nullptr)
				{
					return;
				}

				Render::Drawable drawable;
				drawable.mesh = payload.resources.mesh;
				drawable.material = payload.resources.material;
				drawable.stateMask = payload.resources.material->GenerateStateMask();
                EngineDrawableDescriptor descriptor{transform.worldMatrix};
                descriptor.materialSnapshot = payload.resources.materialSnapshot;
                drawable.AddDescriptor<EngineDrawableDescriptor>(std::move(descriptor));
                skyboxes.emplace_back(0.0f, std::move(drawable));
			});
		};

		if (input.skipSceneDrawables)
		{
			NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::SkipSceneDrawables");
			m_lastStreamingDependencyPins.clear();
            m_lastRepresentationResidency = {};
            m_lastRepresentationRevision = 0u;
			m_rendererStats.RecordSceneParse(0u, 0u, 0u);
			m_rendererStats.RecordDrawCallOptimizationStats({});
			logStartupParseSceneStage("SkipSceneDrawables");
			return {};
		}

	// The captures arrive in main-scene-first order from BeginSceneParse, so the
	// main-scene-only lighting refresh below keeps its meaning.
	for (size_t sceneIndex = 0u; sceneIndex < input.scenes.size(); ++sceneIndex)
		appendSceneDrawables(input.scenes[sceneIndex], resolvedSyncStats[sceneIndex]);
	if (rebuildHZBPackets && m_lastHZBOcclusionPrimitivePacketBuildResult.primitiveInputs.empty())
	{
		m_hzbQueryState.CompleteObservation(occlusionFrameInput, false);
		occlusionFrameInput.requestObservation = false;
		m_lastHZBOcclusionFrameInput = occlusionFrameInput;
	}

	{
	std::lock_guard additiveScenesLock(m_additiveRenderScenesMutex);
	for (auto it = m_additiveRenderScenes.begin(); it != m_additiveRenderScenes.end();)
	{
		const auto* cachedScene = it->first;
		const auto isStillActive = std::find(
			input.activeAdditiveSceneIdentities.begin(),
			input.activeAdditiveSceneIdentities.end(),
			cachedScene) != input.activeAdditiveSceneIdentities.end();
		if (isStillActive || it->second.use_count() > 1u)
			++it;
		else
		{
			if (occlusionSettings.enableHZBOcclusion)
			{
				const auto droppedSceneHandles = it->second->GetLivePrimitiveHandles();
				const auto pruneStart = std::chrono::steady_clock::now();
				const auto pruneStats = m_hzbOcclusionHistory.PruneHandles(droppedSceneHandles);
				recordOcclusionPrune(pruneStats, ElapsedNanoseconds(pruneStart));
			}

			it = m_additiveRenderScenes.erase(it);
		}
	}
	}
	if (occlusionPruneTelemetry.hzbHistoryPruneTouchedHandleCount > 0u ||
		occlusionPruneTelemetry.hzbHistoryPruneRemovedHandleCount > 0u ||
		occlusionPruneTelemetry.hzbHistoryPruneRemovedKeyCount > 0u ||
		occlusionPruneTelemetry.hzbHistoryPruneTimeNs > 0u)
	{
		m_rendererStats.RecordLargeSceneTelemetry(occlusionPruneTelemetry);
	}
		const auto streamingCommitStart = std::chrono::steady_clock::now();
		// Plan and Commit keep their results in the residency object; holding
		// references avoids re-copying the dependency closure and ticket lists
		// (which carry artifact id / cancel-reason strings) every frame.
		const StreamingResidencyPlan* allSceneStreamingPlanPtr = nullptr;
		{
			NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::StreamingResidencyPlan");
			allSceneStreamingPlanPtr = &m_streamingResidency.Plan(allSceneStreamingInput, occlusionSettings);
		}
		const StreamingResidencyPlan& allSceneStreamingPlan = *allSceneStreamingPlanPtr;
		StreamingResidencyFramePins framePins;
		{
			NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::CollectStreamingDependencyPins");
			framePins.pinnedDependencyIds =
				NLS::Render::DriverRendererAccess::CollectStreamingDependencyPins(m_driver);
		}
		const StreamingCommitResult* allSceneStreamingCommitPtr = nullptr;
		{
			NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::StreamingResidencyCommit");
			allSceneStreamingCommitPtr = &m_streamingResidency.Commit(
				allSceneStreamingPlan,
				occlusionSettings,
				framePins);
		}
		const StreamingCommitResult& allSceneStreamingCommit = *allSceneStreamingCommitPtr;
        const auto representationRevision = m_streamingResidency.GetRepresentationRevision();
        if (m_lastRepresentationRevision != representationRevision)
        {
            NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::BuildRepresentationResidencySnapshot");
            m_lastRepresentationResidency = m_streamingResidency.BuildRepresentationSnapshot();
            m_lastRepresentationRevision = representationRevision;
        }
		NLS::Render::LargeSceneTelemetry streamingTelemetry;
		{
			NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::MergeStreamingTelemetry");
			MergeStreamingTelemetry(streamingTelemetry, allSceneStreamingPlan, allSceneStreamingCommit);
		}
		streamingTelemetry.streamingCommitTimeNs += ElapsedNanoseconds(streamingCommitStart);
		m_rendererStats.RecordLargeSceneTelemetry(streamingTelemetry);
			m_lastStreamingDependencyPins = std::move(currentFrameStreamingDependencyPins);
			logStartupParseSceneStage("StreamingResidencyCommit");

			{
				NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::SortSceneDrawables");
				SortSceneDrawables(decals, std::greater<float>{});
				SortSceneDrawables(transparents, std::greater<float>{});
			}
			logStartupParseSceneStage("SortSceneDrawables");

	const auto resolveStableObjectIndex = [](const EngineDrawableDescriptor& descriptor)
	{
		return descriptor.stableObjectIndex != EngineDrawableDescriptor::kInvalidStableObjectIndex
			? descriptor.stableObjectIndex
			: descriptor.stableSceneIdentity.primitiveIndex;
	};
	const auto hasTrustedStableSingleObjectIdentity = [](const EngineDrawableDescriptor& descriptor)
	{
		return descriptor.hasTrustedStaticDrawRevision &&
			descriptor.allowsSingleObjectDataReuse &&
			descriptor.stableSceneIdentity.IsValid() &&
			descriptor.transformRevision != 0u &&
			descriptor.groupIdentity == EngineDrawableDescriptor::kInvalidStaticDrawGroupIdentity &&
			descriptor.objectCount == 1u;
	};
    SceneObjectIndexAllocator objectIndices(opaques.size() + decals.size() + skyboxes.size() + transparents.size());
    for (const auto* queue : { &opaques, &decals, &skyboxes, &transparents })
	{
		for (const auto& entry : *queue)
		{
			const auto* descriptor = entry.second.template TryGetDescriptor<EngineDrawableDescriptor>();
			if (descriptor == nullptr || !hasTrustedStableSingleObjectIdentity(*descriptor))
			{
				continue;
			}

            objectIndices.Reserve(resolveStableObjectIndex(*descriptor));
        }
	}

    auto reassignObjectIndices = [&objectIndices,
                                  &resolveStableObjectIndex,
		&hasTrustedStableSingleObjectIdentity,
		&objectDataOverflowDroppedObjectCount](auto& queue)
	{
		for (auto& entry : queue)
		{
			auto* descriptorPointer = entry.second.template TryGetDescriptor<EngineDrawableDescriptor>();
			if (descriptorPointer == nullptr)
				continue;
			auto& descriptor = *descriptorPointer;

			const uint32_t objectCount = std::max<uint32_t>(1u, descriptor.objectCount);
			const auto stableObjectIndex = resolveStableObjectIndex(descriptor);
            const bool preservesStableObjectIndex = hasTrustedStableSingleObjectIdentity(descriptor) && objectIndices.TryClaim(stableObjectIndex);
            uint32_t objectIndex = stableObjectIndex;
			if (preservesStableObjectIndex)
			{
				descriptor.objectIndex = objectIndex;
			}
            else if (!objectIndices.TryAllocate(objectCount, objectIndex))
            {
				descriptor.objectIndex = EngineDrawableDescriptor::kInvalidObjectIndex;
				descriptor.allowsSingleObjectDataReuse = false;
				objectDataOverflowDroppedObjectCount += objectCount;
			}
			else
			{
				descriptor.objectIndex = objectIndex;
				descriptor.allowsSingleObjectDataReuse = false;
			}
		}
	};
		{
			NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::ReassignObjectIndices");
			reassignObjectIndices(opaques);
			reassignObjectIndices(decals);
			reassignObjectIndices(skyboxes);
			reassignObjectIndices(transparents);
		}
			logStartupParseSceneStage("ReassignObjectIndices");

					if (!input.suppressVisibleMaterialTextureRequests)
					{
						NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::PumpVisibleMaterialTextures");
						VisibleMaterialTexturePumpBudget texturePumpBudget {
							std::chrono::steady_clock::now() + std::chrono::milliseconds(2),
							0u,
							256u
						};
						auto texturePumpState = GetVisibleMaterialTexturePumpState(*this);
						VisibleMaterialTexturePumpStepResult decalPump { false, decals.empty(), 0u };
						VisibleMaterialTexturePumpStepResult transparentPump { false, transparents.empty(), 0u };
						const auto tryLoadMaterialTexture = [this](NLS::Render::Material& material)
						{ return TryLoadOneMissingMaterialTexture(material); };
						while (!VisibleMaterialTexturePumpBudgetExpired(texturePumpBudget))
						{
							const auto opaquePump = PumpOneVisibleMaterialTexture(
								opaques,
								texturePumpState.opaqueCursor,
								texturePumpBudget,
								tryLoadMaterialTexture);
							decalPump = PumpOneVisibleMaterialTexture(
								decals,
								texturePumpState.decalCursor,
								texturePumpBudget,
								tryLoadMaterialTexture);
							transparentPump = PumpOneVisibleMaterialTexture(
								transparents,
								texturePumpState.transparentCursor,
								texturePumpBudget,
								tryLoadMaterialTexture);
							AccumulateVisibleMaterialTexturePumpScan(
								opaques.size(),
								opaquePump,
								texturePumpState.opaqueScannedSinceLastRequest,
								texturePumpState.opaqueLastCount);
							AccumulateVisibleMaterialTexturePumpScan(
								decals.size(),
								decalPump,
								texturePumpState.decalScannedSinceLastRequest,
								texturePumpState.decalLastCount);
							AccumulateVisibleMaterialTexturePumpScan(
								transparents.size(),
								transparentPump,
								texturePumpState.transparentScannedSinceLastRequest,
								texturePumpState.transparentLastCount);
							if (!opaquePump.requestedTexture &&
								!decalPump.requestedTexture &&
								!transparentPump.requestedTexture)
							{
								break;
							}
						}
						texturePumpState.lastPumpCompletedFullScan =
							texturePumpState.opaqueScannedSinceLastRequest >= opaques.size() &&
							texturePumpState.decalScannedSinceLastRequest >= decals.size() &&
							texturePumpState.transparentScannedSinceLastRequest >= transparents.size();
						StoreVisibleMaterialTexturePumpState(*this, texturePumpState);
					}
			logStartupParseSceneStage("PumpVisibleMaterialTextures");

			{
				NLS_PROFILE_NAMED_SCOPE("BaseSceneRenderer::ParseScene::SortSkyboxes");
				SortSceneDrawables(skyboxes, std::less<float>{});
			}
		logStartupParseSceneStage("SortSkyboxes");
	m_rendererStats.RecordSceneParse(
		static_cast<uint64_t>(opaques.size()),
		static_cast<uint64_t>(decals.size() + transparents.size()),
		static_cast<uint64_t>(skyboxes.size()));
	auto optimizationStats = m_renderScene.GetLastDrawCallOptimizationStats();
	optimizationStats.cachedCommandRebuildCount = rebuiltCachedCommandCount;
	optimizationStats.rawVisibleObjectCount = rawVisibleObjectCount + static_cast<uint64_t>(skyboxes.size());
	optimizationStats.submittedSceneDrawCount = submittedSceneDrawCount + static_cast<uint64_t>(skyboxes.size());
	optimizationStats.dynamicInstanceGroupCount = dynamicInstanceGroupCount;
	optimizationStats.largestInstanceGroupSize = largestInstanceGroupSize;
	optimizationStats.opaqueSortTokenHitCount = opaqueSortTokenHitCount;
	optimizationStats.opaqueSortTokenRebuildCount = opaqueSortTokenRebuildCount;
	optimizationStats.objectDataOverflowDroppedObjectCount = objectDataOverflowDroppedObjectCount;
	m_rendererStats.RecordDrawCallOptimizationStats(optimizationStats);

	// Publish this parse's results for cross-thread readers. The parse owns the
	// accumulators; moving them into immutable snapshots under the lock means a
	// reader either sees the previous publication or this one, never a half-written
	// parse, and holding a snapshot keeps it valid across the next parse.
	{
		std::lock_guard lock(m_lastParseResultMutex);
		m_publishedVisiblePickablePrimitiveDrawSources =
			std::make_shared<const std::vector<ScenePickablePrimitiveDrawSource>>(
				std::move(m_lastVisiblePickablePrimitiveDrawSources));
		m_publishedStreamingDependencyPins =
			std::make_shared<const std::vector<uint64_t>>(
				std::move(m_lastStreamingDependencyPins));
		m_publishedCullReasonDebugSnapshot =
			std::make_shared<const NLS::Render::LargeSceneCullReasonDebugSnapshot>(
				std::move(m_lastCullReasonDebugSnapshot));
		if (rebuildHZBPackets || previousHZBOcclusionPackets == nullptr)
			m_publishedHZBOcclusionPrimitivePacketBuildResult =
				std::make_shared<const SceneOcclusionPrimitivePacketBuildResult>(
					std::move(m_lastHZBOcclusionPrimitivePacketBuildResult));
		else
			m_publishedHZBOcclusionPrimitivePacketBuildResult = previousHZBOcclusionPackets;
		m_publishedHZBOcclusionFrameInput = m_lastHZBOcclusionFrameInput;
		m_publishedHasVisiblePickablePrimitiveDrawSources =
			m_hasLastVisiblePickablePrimitiveDrawSources;
	}
	    return { std::move(opaques), std::move(decals), std::move(transparents), std::move(skyboxes),
	        input.particles, input.viewOptions, input.sprites, input.defaultSortingLayerRank };
}

void BaseSceneRenderer::AppendDistanceFieldScenePass(Render::RenderScenePackage& package,
    const Render::FrozenFrameDescriptor& frame,
    const Render::DistanceFieldDebugSettings& settings, uint64_t frameId, bool samplingRequired)
{
    namespace df = NLS::Render;
    namespace context = NLS::Render;
#if defined(NLS_ENABLE_TEST_HOOKS)
    static const bool forceSampling = []
    {
        const auto* force = std::getenv("NLS_FORCE_DF_SAMPLING_DEMAND");
        return force != nullptr && std::strcmp(force, "1") == 0;
    }();
    samplingRequired = samplingRequired || forceSampling;
#endif
    const bool needed = samplingRequired || settings.visualization != df::DistanceFieldVisualization::Off || settings.forceRebuild;
    if (!needed)
    {
        NLS_PROFILE_NAMED_SCOPE("DistanceFieldScene::Inactive");
        if (m_distanceFieldViewLifetime != nullptr)
        {
            // Old frame owners retain their lifetime until GPU consumers retire.
            // Shared resident caches remain available for a subsequent request.
            m_distanceFieldViewLifetime.reset();
            std::atomic_store(&m_distanceFieldGpuResources, std::shared_ptr<const df::DistanceFieldGpuResources>{});
            auto paused = GetDistanceFieldStats();
            paused.maintenanceActive = false;
            paused.uploadedBytes = paused.dirtyPages = 0u;
            paused.updateCpuMs = 0.0;
            std::atomic_store(&m_distanceFieldStats, std::make_shared<const df::DistanceFieldStats>(std::move(paused)));
            m_distanceFieldGroupedObjects.reset();
            m_distanceFieldObjectSources.clear();
            m_renderScene.ClearDistanceFieldObjectCache();
            std::lock_guard lock(m_additiveRenderScenesMutex);
            for (const auto& [scene, renderScene] : m_additiveRenderScenes)
                if (renderScene) renderScene->ClearDistanceFieldObjectCache();
        }
        return;
    }
    NLS_PROFILE_NAMED_SCOPE("DistanceFieldScene::Prepare");
    const auto device = context::DriverRendererAccess::GetExplicitDevice(m_driver);
    if (!device || !device->GetCapabilities().SupportsFeature(Render::RHIDeviceFeature::DistanceFields))
    {
        m_distanceFieldViewLifetime.reset();
        std::atomic_store(&m_distanceFieldGpuResources, std::shared_ptr<const df::DistanceFieldGpuResources>{});
        auto inactive = GetDistanceFieldStats();
        inactive.maintenanceActive = false;
        inactive.uploadedBytes = inactive.dirtyPages = 0u;
        inactive.updateCpuMs = 0.0;
        std::atomic_store(&m_distanceFieldStats, std::make_shared<const df::DistanceFieldStats>(std::move(inactive)));
        return;
    }
    auto system = df::DistanceFieldSystem::Get(device);
    std::atomic_store(&m_distanceFieldSystem, system);
    if (m_distanceFieldViewLifetime == nullptr)
        m_distanceFieldViewLifetime = df::DistanceFieldSystem::CreateViewLifetime();
    if (!samplingRequired)
        std::atomic_store(&m_distanceFieldGpuResources, std::shared_ptr<const df::DistanceFieldGpuResources>{});
    df::DistanceFieldFrameInput input;
    input.viewId = *m_distanceFieldViewLifetime;
    input.viewLifetime = m_distanceFieldViewLifetime;
    input.frameSerial = frameId;
    input.debug = settings;
    input.width = frame.descriptor.renderWidth;
    input.height = frame.descriptor.renderHeight;
    if (frame.camera)
    {
        input.cameraPosition = frame.camera->GetPosition();
        input.inverseViewProjection = Maths::Matrix4::Inverse(
            frame.camera->GetGpuProjectionMatrix() * frame.camera->GetViewMatrix());
        input.traceDistance = frame.camera->GetFar();
    }
    input.outputTexture = frame.descriptor.outputColorTexture;
    if (!input.outputTexture && frame.descriptor.outputColorView)
        input.outputTexture = frame.descriptor.outputColorView->GetTexture();
    if (!input.outputTexture)
    {
        const auto attachments = Render::ResolveExternalSceneOutputAttachments(
            frame.descriptor, "DistanceFieldOutputColor", "DistanceFieldOutputDepth");
        if (attachments.colorView) input.outputTexture = attachments.colorView->GetTexture();
    }
    if (!input.outputTexture)
        for (auto it = package.passCommandInputs.rbegin(); it != package.passCommandInputs.rend(); ++it)
            if ((it->kind == context::RenderPassCommandKind::Lighting || it->kind == context::RenderPassCommandKind::ForwardOpaqueColor ||
                it->kind == context::RenderPassCommandKind::Transparent) && !it->colorAttachmentViews.empty() && it->colorAttachmentViews.front())
            { input.outputTexture = it->colorAttachmentViews.front()->GetTexture(); break; }

    {
        NLS_PROFILE_NAMED_SCOPE("DistanceFieldScene::CollectObjects");
        {
            std::vector<RenderScene::DistanceFieldObjectSnapshot> sources;
            sources.push_back(m_renderScene.GetDistanceFieldObjectSnapshot());
            {
                std::lock_guard lock(m_additiveRenderScenesMutex);
                for (const auto& [scene, renderScene] : m_additiveRenderScenes)
                    if (renderScene) sources.push_back(renderScene->GetDistanceFieldObjectSnapshot());
            }
            if (m_distanceFieldGroupedObjects == nullptr || sources != m_distanceFieldObjectSources)
            {
                std::vector<df::DistanceFieldObjectInput> objects;
                size_t count = 0u;
                for (const auto& source : sources) count += source->size();
                objects.reserve(count);
                for (const auto& source : sources) objects.insert(objects.end(), source->begin(), source->end());
                m_distanceFieldGroupedObjects = std::make_shared<const std::vector<df::DistanceFieldObjectInput>>(
                    df::GroupDistanceFieldObjects(std::move(objects)));
                m_distanceFieldObjectSources = std::move(sources);
            }
            input.objectSnapshot = m_distanceFieldGroupedObjects;
        }
    }
    auto built = system->BuildFrame(std::move(input));
    NLS_PROFILE_NAMED_SCOPE("DistanceFieldScene::IntegratePasses");
    std::atomic_store(&m_distanceFieldStats, std::make_shared<const df::DistanceFieldStats>(built.stats));
    if (samplingRequired)
        std::atomic_store(&m_distanceFieldGpuResources, built.gpuResources);
    if (built.timingReadback) package.postSubmitBufferReadbacks.push_back(*built.timingReadback);
    for (auto& pass : built.passes)
    {
        const auto passIndex = package.passCommandInputs.size();
        const auto unitBase = package.parallelCommandWorkUnits.size();
        auto units = context::BuildRecordedDrawCommandWorkUnitsForPass(pass, passIndex, unitBase);
        if (units.empty()) continue;
        if (!package.parallelCommandWorkUnits.empty())
        {
            context::WorkUnitDependencyEdge edge;
            edge.sourceWorkUnitIndex = package.parallelCommandWorkUnits.back().workUnitIndex;
            edge.targetWorkUnitIndex = units.front().workUnitIndex;
            units.front().incomingDependencyEdges.push_back(edge);
            package.workUnitDependencyEdges.push_back(std::move(edge));
        }
        // Declare the producer of each shared buffer/texture as an explicit
        // visibility edge, including the final visualization copy to the view.
        for (const auto& target : pass.textureResourceAccesses)
        {
            for (auto previous = package.parallelCommandWorkUnits.rbegin(); previous != package.parallelCommandWorkUnits.rend(); ++previous)
            {
                const auto& accesses = previous->commandInput.textureResourceAccesses;
                const auto source = std::find_if(accesses.begin(), accesses.end(), [&](const auto& access)
                { return access.texture == target.texture && access.mode == context::ResourceAccessMode::Write; });
                if (source == accesses.end()) continue;
                context::WorkUnitDependencyEdge edge;
                edge.sourceWorkUnitIndex = previous->workUnitIndex;
                edge.targetWorkUnitIndex = units.front().workUnitIndex;
                edge.resourceKind = context::ThreadedDependencyResourceKind::Texture;
                edge.sourceTextureAccess = *source; edge.targetTextureAccess = target;
                units.front().incomingDependencyEdges.push_back(edge); package.workUnitDependencyEdges.push_back(std::move(edge));
                break;
            }
        }
        for (const auto& target : pass.bufferResourceAccesses)
        {
            for (auto previous = package.parallelCommandWorkUnits.rbegin(); previous != package.parallelCommandWorkUnits.rend(); ++previous)
            {
                const auto& accesses = previous->commandInput.bufferResourceAccesses;
                const auto source = std::find_if(accesses.begin(), accesses.end(), [&](const auto& access)
                { return access.buffer == target.buffer && access.mode == context::ResourceAccessMode::Write; });
                if (source == accesses.end()) continue;
                context::WorkUnitDependencyEdge edge;
                edge.sourceWorkUnitIndex = previous->workUnitIndex; edge.targetWorkUnitIndex = units.front().workUnitIndex;
                edge.resourceKind = context::ThreadedDependencyResourceKind::Buffer;
                edge.sourceBufferAccess = *source; edge.targetBufferAccess = target;
                units.front().incomingDependencyEdges.push_back(edge); package.workUnitDependencyEdges.push_back(std::move(edge));
                break;
            }
        }
        package.parallelCommandWorkUnits.insert(package.parallelCommandWorkUnits.end(),
            std::make_move_iterator(units.begin()), std::make_move_iterator(units.end()));
        package.passCommandInputs.push_back(std::move(pass));
    }
    package.containsParallelCommandWorkUnits = !package.parallelCommandWorkUnits.empty();
    package.parallelCommandWorkUnitCount = package.parallelCommandWorkUnits.size();
    package.parallelDrawCommandBatches = context::BuildParallelDrawCommandBatchMetadata(package.parallelCommandWorkUnits);
    package.passPlanCount = package.passCommandInputs.size();
    package.containsComputeDispatchInputs = package.containsComputeDispatchInputs || !built.passes.empty();
}

void BaseSceneRenderer::AppendParticleScenePass(Render::RenderScenePackage& package,
    const Render::FrozenFrameDescriptor& frame, const std::vector<ParticleViewInput>& particles, const SceneRenderOptions& options)
{
    std::string error;
    if (!m_particleRenderer.AppendPass(Render::DriverRendererAccess::GetExplicitDevice(m_driver),package,frame,particles,error,options))
        throw std::runtime_error("Particle scene pass: "+error);
}

void BaseSceneRenderer::AppendSpriteScenePass(Render::RenderScenePackage& package,
    const Render::FrozenFrameDescriptor& frame,
    const std::vector<std::shared_ptr<const SpriteRenderProxy>>& sprites)
{
    std::string error;
    if (!m_spriteRenderer.AppendPass(Render::DriverRendererAccess::GetExplicitDevice(m_driver), package, frame, sprites, error,m_spriteCpuExpanded.load()))
        NLS_LOG_ERROR("Sprite rendering: " + error);
    Render::FinalizeTransparentSubmission(package);
}

Render::SpriteSortKey BaseSceneRenderer::CaptureTransparentSortKey(const Drawable& drawable,
    const Render::FrozenFrameDescriptor& frame, int32_t sortingLayerRank)
{
    const auto* object = drawable.TryGetDescriptor<EngineDrawableDescriptor>();
    if (!object || !frame.descriptor.camera) return {};
    const auto position = object->modelMatrix * Maths::Vector4(0,0,0,1);
    const auto depth=frame.descriptor.camera->GetTransparencySortDistance({position.x,position.y,position.z});
    return Render::BuildSpriteSortKey({sortingLayerRank,0,
        std::isfinite(depth)?depth:0.f,object->stableSortKey},object->sortingGroups,*frame.descriptor.camera);
}

BaseSceneRenderer::SceneParseInput BaseSceneRenderer::BeginSceneParse(
	const NLS::Render::FrozenFrameDescriptor& frame)
{
	NLS_PROFILE_SCOPE();
	SceneParseInput input;
	input.defaultSortingLayerRank = CaptureSpriteSortingLayers()->ResolveRank(Core::SpriteSortingLayers::DefaultId);

	auto& sceneDescriptor = GetDescriptor<SceneDescriptor>();
	input.overrideMaterial = sceneDescriptor.overrideMaterial;
	input.viewOptions = sceneDescriptor.viewOptions;
	input.lodTransitionDeltaSeconds = sceneDescriptor.lodTransitionDeltaSeconds;
	input.frustumOverride = sceneDescriptor.frustumOverride;
	input.skipSceneDrawables = sceneDescriptor.skipSceneDrawables;
		input.suppressVisibleMaterialTextureRequests =
			sceneDescriptor.suppressVisibleMaterialTextureRequests;
	input.defaultMaterial = ResolveDefaultSceneMaterial();

	// Resolved here because both halves need identical settings, and the resolve
	// half must not read the live renderer configuration itself.
	input.occlusionSettings = [&]()
	{
		auto settings = m_largeSceneSettings;
		const auto diagnostics =
			NLS::Render::DriverRendererAccess::GetDiagnosticsSettings(m_driver);
		if (diagnostics.editorValidationOcclusionStackCount != 0u)
			settings.enableHZBOcclusion = true;
		SceneOcclusionCapabilityRequest capabilityRequest;
		capabilityRequest.opaqueDepthFormat =
			static_cast<NLS::Render::TextureFormat>(ResolveDepthFormatKey(frame.descriptor));
		const auto device =
			NLS::Render::DriverRendererAccess::GetExplicitDevice(m_driver);
		const auto support = device != nullptr
			? SceneOcclusionSystem::ResolveCapabilities(*device, capabilityRequest)
			: SceneOcclusionCapabilitySupport{};
		settings.enableHZBOcclusion = settings.enableHZBOcclusion && support.backendSupported;
		if (diagnostics.editorValidationDisableHZBOcclusion)
		{
			settings.enableHZBOcclusion = false;
			if (diagnostics.logRenderDrawPath)
				NLS_LOG_INFO("[BaseSceneRenderer][HZB] disabled by editor validation override");
		}
		if (sceneDescriptor.suppressHZBOcclusion)
			settings.enableHZBOcclusion = false;
		return settings;
	}();

	// The editor overrides of these hooks read the renderer's descriptor map, which
	// the game thread owns and rebuilds every frame. Answer them here, while this
	// half still runs on the game thread, so the render-thread half never touches
	// that map.
	input.inspectionRootInstanceIds = GetEditorInspectionRoots();
	input.publishCullReasonDebugSnapshots = ShouldPublishCullReasonDebugSnapshots();
	input.cullReasonDebugSnapshotMaxEntries = GetCullReasonDebugSnapshotMaxEntries();

		const auto makeCapture = [this, &input, &frame](
		Scene& scene,
		RenderScene& renderScene,
		const bool includeSkyboxes,
		const bool requireExplicitMaterialTextures,
		const bool allowDefaultMaterialForUnresolvedExplicitMaterials,
		const bool trustSceneRenderContentRevision,
		const bool isMainScene,
		std::shared_ptr<RenderScene> renderSceneOwner = {})
	{
		SceneSynchronizeCapture capture;
            SortingGroupCaptureContext sortingGroups;
		capture.sceneIdentity = &scene;
		capture.renderScene = &renderScene;
		capture.renderSceneOwner = renderSceneOwner;
		capture.includeSkyboxes = includeSkyboxes;
		capture.requireExplicitMaterialTextures = requireExplicitMaterialTextures;
		capture.allowDefaultMaterialForUnresolvedExplicitMaterials =
			allowDefaultMaterialForUnresolvedExplicitMaterials;
		capture.trustSceneRenderContentRevision = trustSceneRenderContentRevision;
		capture.isMainScene = isMainScene;
        if (!input.skipSceneDrawables)
            for (auto* component : scene.GetFastAccessComponents().particleSystems)
            {
                if (!component || !component->IsActiveAndEnabled()) continue;
                auto* owner = component->gameobject();
                if (!owner || !owner->IsAlive() || input.viewOptions.IsObjectHidden(owner->GetInstanceID()) || !frame.descriptor.camera || !frame.descriptor.camera->IsLayerVisible(owner->GetLayer())) continue;
                component->PrepareForRendering();
                const auto particleFrame = component->CaptureFrame(); const auto proxy = component->RenderProxy();
                if (particleFrame && proxy)
                {
                    ParticleViewInput particle{proxy,particleFrame,owner->GetTransform()->GetWorldMatrix()};
                    if (scene.IsPlaying() && scene.GetPhysicsSettings().interpolate)
                        particle.localToWorld = scene.CapturePhysicsPresentationTransform(*owner).worldMatrix;
                    particle.ownerId = uint64_t(owner->GetInstanceID());
                    particle.sortingLayerRank = input.defaultSortingLayerRank;
                    particle.sortingGroups=sortingGroups.Capture(*owner);
                    for (const auto& emitter : particleFrame->system->asset.emitters)
                    {
                        std::vector<VFX::SpriteMaterial> materials;
                        std::vector<std::shared_ptr<const VFX::MeshRenderGeometry>> meshes;
                        if (emitter.renderer == VFX::RendererType::Mesh)
                        {
                            if (!CaptureParticleMesh(emitter.mesh,meshes,particle.materialError)) break;
                            materials.reserve(meshes.size());
                            for (std::size_t slot = 0; slot < meshes.size(); ++slot)
                            {
                                VFX::SpriteMaterial material;
                                const auto settings = VFX::ResolveMeshSlotMaterialSettings(emitter.sprite,emitter.mesh,slot);
                                if (!CaptureParticleSpriteMaterial(settings,material,particle.materialError,{},particleFrame->parameters)) break;
                                materials.push_back(std::move(material));
                            }
                            if (materials.size() != meshes.size()) break;
                        }
                        else
                        {
                            VFX::SpriteMaterial material;
                            if (!CaptureParticleSpriteMaterial(emitter.sprite,material,particle.materialError,{},particleFrame->parameters)) break;
                            materials.push_back(std::move(material));
                        }
                        particle.materials.push_back(std::move(materials));
                        particle.meshes.push_back(std::move(meshes));
                    }
                    input.particles.push_back(std::move(particle));
                }
            }

        if (!input.skipSceneDrawables)
            if (auto registry = SceneRenderStoreRegistry::Acquire(uint64_t(scene.GetInstanceID()), &scene).sourceRegistry)
                for (auto& proxy : registry->CaptureSprites(scene))
                    if (!input.viewOptions.IsObjectHidden(InstanceID(proxy->ownerId))) input.sprites.push_back(std::move(proxy));

			const RenderSceneSyncOptions options {
			input.defaultMaterial,
			input.overrideMaterial,
			requireExplicitMaterialTextures,
			allowDefaultMaterialForUnresolvedExplicitMaterials,
			&input.occlusionSettings,
			trustSceneRenderContentRevision
		};
		capture.syncRequest = renderScene.BeginSynchronize(scene, options);
		// A refused claim means this scene contributes nothing to the frame. The
		// refusal is recorded instead of ignored so the frame can be dropped:
		// resolving an empty capture would silently publish a scene-less frame.
		if (capture.syncRequest.captureSerial == 0u)
			input.captureRefused = true;
			else
		{
			capture.synchronizationResult =
				std::make_shared<SceneSynchronizeCapture::SynchronizationResult>();
				auto apply =
				[lifetime = std::weak_ptr(m_sceneParseCaptureLifetime),
				 renderScenePtr = &renderScene, request = capture.syncRequest,
				 result = capture.synchronizationResult, syncOptions = options,
				 renderSceneOwner = std::move(renderSceneOwner),
				 settings = input.occlusionSettings]() mutable
				{
						if (lifetime.expired())
						{
							if (request.proxyStore != nullptr && !request.proxyBatch.commands.empty())
								(void)request.proxyStore->Apply(request.proxyBatch);
							return;
						}
					syncOptions.largeSceneSettings = &settings;
					result->stats = renderScenePtr->CompleteSynchronize(std::move(request), syncOptions);
						result->completed = true;
					};
				if (NLS::Render::RenderingThreadSystem::IsInRenderingThread())
					apply();
				else
					NLS::Render::EnqueueRenderCommand<struct SceneProxyUpdateCommand>(std::move(apply));
		}
		return capture;
	};

	input.scenes.push_back(makeCapture(
		sceneDescriptor.scene,
		m_renderScene,
		sceneDescriptor.includeSkyboxes,
		sceneDescriptor.requireExplicitMaterialTextures,
		sceneDescriptor.allowDefaultMaterialForUnresolvedExplicitMaterials,
		sceneDescriptor.trustSceneRenderContentRevision,
		true));

	for (auto* additiveScene : sceneDescriptor.additiveScenes)
	{
		if (additiveScene == nullptr)
			continue;

		// A descriptor may list the same scene twice; collecting it twice would be
		// refused by the capture guard and would double-count drawables.
		if (std::find(
				input.activeAdditiveSceneIdentities.begin(),
				input.activeAdditiveSceneIdentities.end(),
				additiveScene) != input.activeAdditiveSceneIdentities.end())
		{
			continue;
		}
		input.activeAdditiveSceneIdentities.push_back(additiveScene);

		std::shared_ptr<RenderScene> additiveRenderScene;
		{
			std::lock_guard additiveScenesLock(m_additiveRenderScenesMutex);
			auto& cached = m_additiveRenderScenes[additiveScene];
			if (cached == nullptr)
			{
				cached = std::make_shared<RenderScene>();
				cached->SetMaxOutstandingSynchronizations(m_renderScene.GetMaxOutstandingSynchronizations());
			}
			additiveRenderScene = cached;
		}
		auto capture = makeCapture(
			*additiveScene,
			*additiveRenderScene,
			false,
			true,
			sceneDescriptor.allowDefaultMaterialForUnresolvedExplicitMaterials,
			false,
			false,
				additiveRenderScene);
		input.scenes.push_back(std::move(capture));
	}

	return input;
}

BaseSceneRenderer::AllDrawables BaseSceneRenderer::ParseScene(
	const NLS::Render::FrozenFrameDescriptor& frame)
{
	auto input = BeginSceneParse(frame);
	if (!NLS::Render::RenderingThreadSystem::IsInRenderingThread())
	{
		auto drawables = std::make_shared<AllDrawables>();
		const auto completion = NLS::Render::EnqueueRenderCommand<struct ResolveSceneViewCommand>(
			[this, input = std::move(input), frame, drawables]() mutable
			{
				*drawables = ResolveSceneParse(input, frame);
			});
#if defined(NLS_ENABLE_TEST_HOOKS)
		if (!NLS::Render::RenderingThreadSystem::HasActiveRenderThread())
			(void)NLS::Render::RenderCommandDispatcher::Dispatch();
#endif
		completion.Wait();
		if (!completion.Succeeded())
			throw std::runtime_error(completion.GetDiagnostic());
		if (NLS::Render::HasRenderFatalError())
			throw std::runtime_error(NLS::Render::GetRenderFatalError());
		return std::move(*drawables);
	}
	return ResolveSceneParse(input, frame);
}
}
