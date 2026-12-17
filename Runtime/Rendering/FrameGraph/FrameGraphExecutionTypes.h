#pragma once

#include <algorithm>
#include <cstdint>
#include <fg/FrameGraphResource.hpp>
#include <functional>
#include <limits>
#include <Math/Vector4.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Rendering/Context/RenderScenePackage.h"
#include "Rendering/Core/RenderClearValues.h"
#include "Rendering/Data/FrameDescriptor.h"

namespace NLS::Render
{
	inline constexpr uint64_t kThreadedPlanUsePassDrawCount = (std::numeric_limits<uint64_t>::max)();
	inline constexpr const char* kUIOverlayFrameGraphPassName = kUIOverlayRenderPassDebugName;

	struct RenderPassExecutionMetadata
	{
		bool useFrameClearState = false;
		bool clearColor = false;
		bool clearDepth = false;
		bool clearStencil = false;
		Maths::Vector4 clearValue = DefaultOpaqueClearColor();
	};

	enum class ThreadedRenderScenePassRole : uint8_t
	{
		Opaque = 0,
		Transparent,
		Skybox,
		Helper,
		Auxiliary,
		Decal,
		UIOverlay
	};

	enum class ThreadedRenderScenePassExecutionMode : uint8_t
	{
		Output = 0,
		Recorded
	};

	struct ThreadedRenderScenePassMetadata
	{
		RenderPassCommandKind commandKind = RenderPassCommandKind::Opaque;
		ThreadedRenderScenePassRole role = ThreadedRenderScenePassRole::Auxiliary;
		ThreadedRenderScenePassExecutionMode executionMode = ThreadedRenderScenePassExecutionMode::Output;
		QueueType queueType = QueueType::Graphics;
		QueueDependencyPolicy queueDependencyPolicy = QueueDependencyPolicy::Previous;
		const char* graphPassName = "";
		uint64_t visibleDrawCountContribution = kThreadedPlanUsePassDrawCount;
		bool propagatesColorOutput = true;
		bool propagatesDepthOutput = true;
		RenderPassExecutionMetadata execution;
		std::shared_ptr<std::string> ownedGraphPassName;
	};

	struct ScenePassOutputChain
	{
		FrameGraphResource color = -1;
		FrameGraphResource depth = -1;
		bool requiresSideEffect = false;
	};

	struct ScenePassOutputResourceState
	{
		FrameGraphResource color = -1;
		FrameGraphResource depth = -1;
	};

	struct OutputRenderPassExecutionDesc
	{
		uint16_t renderWidth = 0u;
		uint16_t renderHeight = 0u;
		bool clearColor = false;
		bool clearDepth = false;
		bool clearStencil = false;
		Maths::Vector4 clearValue = DefaultOpaqueClearColor();
	};

	struct RecordedRenderPassExecutionDesc
	{
		uint16_t renderWidth = 0u;
		uint16_t renderHeight = 0u;
		bool clearColor = false;
		bool clearDepth = false;
		bool clearStencil = false;
		Maths::Vector4 clearValue = DefaultOpaqueClearColor();
	};

	inline void SetThreadedRenderScenePassGraphPassName(
		ThreadedRenderScenePassMetadata& metadata,
		std::string graphPassName)
	{
		metadata.ownedGraphPassName = std::make_shared<std::string>(std::move(graphPassName));
		metadata.graphPassName = metadata.ownedGraphPassName->c_str();
	}

	inline ThreadedRenderScenePassMetadata MakeUIOverlayFrameGraphPassMetadata()
	{
		ThreadedRenderScenePassMetadata metadata;
		metadata.commandKind = RenderPassCommandKind::UIOverlay;
		metadata.role = ThreadedRenderScenePassRole::UIOverlay;
		metadata.executionMode = ThreadedRenderScenePassExecutionMode::Recorded;
		metadata.queueType = QueueType::Graphics;
		metadata.queueDependencyPolicy = QueueDependencyPolicy::Previous;
		metadata.graphPassName = kUIOverlayFrameGraphPassName;
		metadata.visibleDrawCountContribution = kThreadedPlanUsePassDrawCount;
		metadata.propagatesColorOutput = false;
		metadata.propagatesDepthOutput = false;
		return metadata;
	}

	template<typename TPassData = void>
	struct ThreadedRenderSceneGraphPassDescriptor
	{
		ThreadedRenderScenePassMetadata metadata;
	};

	/**
	 * One pass in a compiled execution plan.
	 *
	 * Holds `metadata` rather than copying its fields: the plan and the compiled
	 * graph pass must never disagree about a pass's role, queue or name, and a
	 * duplicated copy would let them drift. It also keeps the metadata's
	 * `ownedGraphPassName` alive, so `metadata.graphPassName` cannot dangle even
	 * when the metadata range that produced this plan was a temporary.
	 */
	struct ThreadedRenderScenePassPlan
	{
		RenderPassCommandInput commandInput;
		ThreadedRenderScenePassMetadata metadata;
		std::optional<size_t> dependencySourcePassIndex;
		bool requiresDependencyVisibility = false;
		// Draw contribution resolved against the real pass input: a metadata
		// sentinel means "use the pass's draw count", so this cannot be read
		// straight off `metadata`.
		uint64_t visibleDrawCountContribution = 0u;

		[[nodiscard]] ThreadedRenderScenePassRole Role() const { return metadata.role; }
		[[nodiscard]] NLS::Render::QueueType QueueType() const { return metadata.queueType; }
		[[nodiscard]] NLS::Render::QueueDependencyPolicy QueueDependencyPolicy() const
		{
			return metadata.queueDependencyPolicy;
		}

		/**
		 * Pass name that stays valid for the plan's lifetime.
		 *
		 * `metadata.graphPassName` is a raw pointer into `ownedGraphPassName`. A
		 * copied metadata shares that owner but keeps the *original* pointer, so
		 * reading the pointer directly would dangle as soon as the metadata
		 * range that produced this plan goes away — which is the common case,
		 * since callers build the range as a temporary. Resolve through the
		 * shared owner instead so the name lives exactly as long as the plan.
		 */
		[[nodiscard]] std::string_view GraphPassName() const
		{
			if (metadata.ownedGraphPassName != nullptr)
				return *metadata.ownedGraphPassName;
			return metadata.graphPassName != nullptr ? metadata.graphPassName : std::string_view{};
		}
	};

	using ThreadedRenderSceneDependencyKind = ThreadedDependencyKind;
	using ThreadedRenderSceneDependencyResourceKind = ThreadedDependencyResourceKind;

	struct ThreadedRenderSceneDependencyEdge
	{
		size_t sourcePassIndex = 0u;
		size_t targetPassIndex = 0u;
		ThreadedRenderSceneDependencyKind kind = ThreadedRenderSceneDependencyKind::ResourceVisibility;
		ThreadedRenderSceneDependencyResourceKind resourceKind = ThreadedRenderSceneDependencyResourceKind::None;
		std::optional<BufferResourceAccess> sourceBufferAccess;
		std::optional<BufferResourceAccess> targetBufferAccess;
		std::optional<TextureResourceAccess> sourceTextureAccess;
		std::optional<TextureResourceAccess> targetTextureAccess;
	};

	struct ThreadedRenderSceneExecutionPlan
	{
		std::vector<ThreadedRenderScenePassPlan> passes;
		std::vector<ThreadedRenderSceneDependencyEdge> dependencies;
	};

	struct CompiledThreadedRenderSceneGraphPass
	{
		ThreadedRenderScenePassMetadata metadata;
		ScenePassOutputChain outputChain;
		OutputRenderPassExecutionDesc outputExecution;
		RecordedRenderPassExecutionDesc recordedExecution;
	};

	struct CompiledThreadedRenderSceneExecution
	{
		std::vector<CompiledThreadedRenderSceneGraphPass> graphPasses;
		ThreadedRenderSceneExecutionPlan threadedPlan;
	};

	struct PreparedComputeDispatchPassData
	{
	};

	struct PreparedComputeDispatchSource
	{
		std::vector<RecordedComputeDispatchInput> dispatchInputs;
		std::vector<ThreadedRenderScenePassMetadata> metadata;
	};

	struct PreparedComputeCompilationInput
	{
		PreparedComputeDispatchSource source;
		std::function<void(RenderScenePackage&)> applyToPackage;
	};

	enum class FrameGraphCompileDiagnosticSeverity : uint8_t
	{
		Info = 0,
		Warning,
		Error
	};

	enum class FrameGraphCompileDiagnosticCode : uint8_t
	{
		EmptyGraphPassName = 0,
		MissingPassMetadata,
		NullBufferResourceAccess,
		NullTextureResourceAccess,
		NullBufferVisibilityTransition,
		NullTextureVisibilityTransition,
		RecordedPassPropagatesOutput,
		ComputePassUsesNonComputeQueue,
		ComputePassPropagatesOutput,
		MissingQueueDependencySource,
		ConflictingBufferResourceAccess,
		ConflictingTextureResourceAccess,
		InvalidQueueDependency,
		UndeclaredRDGResourceUse
	};

	struct FrameGraphCompileDiagnostic
	{
		FrameGraphCompileDiagnosticSeverity severity = FrameGraphCompileDiagnosticSeverity::Error;
		FrameGraphCompileDiagnosticCode code = FrameGraphCompileDiagnosticCode::EmptyGraphPassName;
		size_t passIndex = 0u;
		RenderPassCommandKind passKind = RenderPassCommandKind::Opaque;
		std::string message;
	};

	struct FrameGraphCompileValidationResult
	{
		std::vector<FrameGraphCompileDiagnostic> diagnostics;

		bool HasErrors() const
		{
			return std::any_of(
				diagnostics.begin(),
				diagnostics.end(),
				[](const FrameGraphCompileDiagnostic& diagnostic)
				{
					return diagnostic.severity == FrameGraphCompileDiagnosticSeverity::Error;
				});
		}

		bool ContainsError(const FrameGraphCompileDiagnosticCode code) const
		{
			return std::any_of(
				diagnostics.begin(),
				diagnostics.end(),
				[code](const FrameGraphCompileDiagnostic& diagnostic)
				{
					return diagnostic.severity == FrameGraphCompileDiagnosticSeverity::Error &&
						diagnostic.code == code;
				});
		}
	};

	struct ThreadedRenderSceneExecutionPlanBuildResult
	{
		bool succeeded = false;
		ThreadedRenderSceneExecutionPlan plan;
		FrameGraphCompileValidationResult validation;
	};

	struct ThreadedRenderSceneExecutionCompileResult
	{
		bool succeeded = false;
		CompiledThreadedRenderSceneExecution execution;
		FrameGraphCompileValidationResult validation;
	};

	struct RDGPassContract
	{
		std::string name;
		QueueType queueType = QueueType::Graphics;
		bool hasSideEffect = false;
		std::vector<std::string> declaredResourceNames;
		std::vector<std::string> usedResourceNames;
	};
}
