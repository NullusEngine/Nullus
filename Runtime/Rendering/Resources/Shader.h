
#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <vector>

#include "Object/Object.h"
#include "Reflection/Macros.h"
#include "Rendering/RHI/RHITypes.h"
#include "Rendering/Resources/UniformInfo.h"
#include "Rendering/Resources/ShaderReflection.h"
#include "Rendering/Resources/MaterialParameterSchema.h"
#include "Rendering/Resources/ShaderParameterStruct.h"
#include "Rendering/ShaderCompiler/ShaderCompilationTypes.h"
#include "Rendering/ShaderLab/ShaderLabTypes.h"
#include "Resources/Shader.generated.h"
#include "RenderDef.h"

namespace NLS::Render
{
	class RHIDevice;
	class RHIShaderModule;
}

namespace NLS::Render
{
	namespace Loaders { class ShaderLoader; }

	struct NLS_RENDER_API ShaderCompiledArtifact
	{
		ShaderCompilationStage stage = ShaderCompilationStage::Vertex;
		ShaderTargetPlatform targetPlatform = ShaderTargetPlatform::Unknown;
		std::string entryPoint;
		std::string targetProfile;
		ShaderCompilationOutput output;
		uint64_t keywordHash = 0u;
	};

	NLS_RENDER_API std::string BuildShaderArtifactToolchainFingerprint(
		ShaderTargetPlatform targetPlatform,
		std::string_view targetProfile,
		std::string_view entryPoint,
		const ShaderCompilationOutput& output);

	CLASS(NLS_RENDER_API Shader) : public NLS::NamedObject
	{
		friend class ShaderLoader;

	public:
		GENERATED_BODY()

		std::optional<UniformInfo> GetUniformInfo(const std::string& p_name) const;
		ShaderReflection GetReflection() const;
		std::vector<ShaderParameterStruct> GetParameterStructs() const;
		std::shared_ptr<const ShaderReflection> GetReflectionSnapshot() const;
		std::shared_ptr<const ShaderReflection> GetReflectionSnapshot(
            ShaderTargetPlatform target, uint64_t keywordHash) const;
		bool HasVariantReflections() const;
        std::shared_ptr<const MaterialParameterSchema> GetMaterialParameterSchema() const;
        std::shared_ptr<const MaterialShaderInterface> GetMaterialInterface() const;
        std::string GetDependencySnapshotId() const;
		bool HasParameterStructs() const;
		ShaderSourceLanguage GetSourceLanguage() const;
		std::optional<NLS::Render::ShaderLabPassState> GetShaderLabPassState() const;
			const std::string& GetShaderLabLightMode() const;
		std::string GetImportedArtifactSourcePath() const;
		std::string GetImportedArtifactSubAssetKey() const;
		std::vector<ShaderCompiledArtifact> GetCompiledArtifacts() const;
		uint64_t GetInstanceId() const;
		uint64_t GetGeneration() const;
		std::shared_ptr<RHIShaderModule> GetOrCreateExplicitShaderModule(
			const std::shared_ptr<RHIDevice>& device,
			ShaderCompilationStage stage,
			uint64_t keywordHash = 0u) const;
#if defined(NLS_ENABLE_TEST_HOOKS)
		static Shader* CreateForTesting(
			const std::string& path,
			ShaderSourceLanguage sourceLanguage = ShaderSourceLanguage::HLSL);
		static void DestroyForTesting(Shader*& shader);
		void SetShaderLabPassStateForTesting(ShaderLabPassState state);
		void SetImportedShaderLabPassForTesting(
			std::string sourcePath,
			std::string subAssetKey,
			std::string lightMode,
			ShaderLabPassState state);
		void SetReflectionForTesting(ShaderReflection reflection);
		void SetParameterStructsForTesting(std::vector<ShaderParameterStruct> parameterStructs);
		void ReplaceRuntimeDataForTesting(const Shader& source);
		const ShaderCompiledArtifact* FindCompiledArtifact(
			ShaderCompilationStage stage,
			ShaderTargetPlatform targetPlatform,
			uint64_t keywordHash = 0u) const;
		size_t GetRetiredRuntimeDataCountForTesting() const;
#endif

	private:
		struct RuntimeDataSnapshot
		{
			ShaderReflection reflection;
			std::vector<ShaderParameterStruct> parameterStructs;
			std::vector<ShaderCompiledArtifact> compiledArtifacts;
			std::string importedArtifactSourcePath;
			std::string importedArtifactSubAssetKey;
			std::string shaderLabLightMode;
			std::optional<ShaderLabPassState> shaderLabPassState;
			std::vector<ShaderVariantReflection> variantReflections;
            MaterialParameterSchema parameterSchema;
            MaterialShaderInterface materialInterface;
            std::string dependencySnapshotId;
		};
		struct RuntimeData
		{
			std::vector<UniformInfo> uniforms;
			ShaderReflection reflection;
			std::vector<ShaderParameterStruct> parameterStructs;
			std::vector<ShaderCompiledArtifact> compiledArtifacts;
			std::string importedArtifactSourcePath;
			std::string importedArtifactSubAssetKey;
			std::string shaderLabLightMode;
			std::optional<ShaderLabPassState> shaderLabPassState;
			uint64_t generation = 0u;
			std::vector<ShaderVariantReflection> variantReflections;
            MaterialParameterSchema parameterSchema;
            MaterialShaderInterface materialInterface;
            std::string dependencySnapshotId;
		};

		Shader(const std::string p_path, ShaderSourceLanguage p_sourceLanguage = ShaderSourceLanguage::HLSL);
		~Shader();
		static std::vector<UniformInfo> BuildUniformInfosFromReflection(const ShaderReflection& reflection);
		std::shared_ptr<const RuntimeData> GetRuntimeData() const;
		RuntimeDataSnapshot GetRuntimeDataSnapshot() const;
		void ReplaceRuntimeData(RuntimeDataSnapshot snapshot);
		void SetRuntimeData(
			ShaderReflection reflection,
			std::vector<ShaderParameterStruct> parameterStructs,
			std::vector<ShaderCompiledArtifact> compiledArtifacts,
			std::string importedArtifactSourcePath = {},
			std::string importedArtifactSubAssetKey = {},
			std::string shaderLabLightMode = {},
			std::optional<ShaderLabPassState> shaderLabPassState = std::nullopt,
            std::vector<ShaderVariantReflection> variantReflections = {},
            MaterialParameterSchema parameterSchema = {},MaterialShaderInterface materialInterface = {},std::string dependencySnapshotId = {});
		void SetReflection(ShaderReflection reflection);
		void SetParameterStructs(std::vector<ShaderParameterStruct> parameterStructs);
		void SetCompiledArtifact(ShaderCompiledArtifact artifact);
		void ClearCompiledArtifacts();
		void SetImportedArtifactIdentity(std::string sourcePath, std::string subAssetKey);
		void SetShaderLabPassState(ShaderLabPassState state);
		void ClearShaderLabPassState();

	public:
		std::string path;

	private:
		ShaderSourceLanguage m_sourceLanguage;
		uint64_t m_instanceId = 0u;
		std::shared_ptr<const RuntimeData> m_runtimeData;
		mutable std::recursive_mutex m_runtimeMutex;
		mutable std::map<
			std::tuple<uint64_t, NativeBackendType, ShaderCompilationStage, uint64_t, uint64_t>,
			std::shared_ptr<RHIShaderModule>> m_explicitShaderModules;
	};
}
