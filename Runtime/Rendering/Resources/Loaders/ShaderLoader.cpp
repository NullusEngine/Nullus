#include <algorithm>
#include <cctype>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <vector>
#include <set>

#include <Debug/Logger.h>

#include "Assets/SerializedFile.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Resources/Loaders/ShaderLoader.h"
#include "Rendering/Resources/SpirvShaderReflection.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/ShaderReflectionMerge.h"
#include "Rendering/RHI/RHITypes.h"
#include "Rendering/Resources/ShaderType.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Rendering/ShaderCompiler/ShaderAsset.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"
#include "Rendering/ShaderCompiler/ShaderIncludeDirective.h"
#include "Rendering/ShaderLab/ShaderLabParser.h"
#include "Core/Filesystem/FileSystemQuery.h"

namespace
{
	using ShaderAsset = NLS::Render::ShaderAsset;
	using ShaderCompileOptions = NLS::Render::ShaderCompileOptions;
	using ShaderCompilationOutput = NLS::Render::ShaderCompilationOutput;
	using ShaderCompilationStatus = NLS::Render::ShaderCompilationStatus;
	using ShaderCompilationInput = NLS::Render::ShaderCompilationInput;
	using ShaderReflectionInput = NLS::Render::ShaderReflectionInput;
	using ShaderSourceLanguage = NLS::Render::ShaderSourceLanguage;
	using ShaderCompilationStage = NLS::Render::ShaderCompilationStage;
	using ShaderTargetPlatform = NLS::Render::ShaderTargetPlatform;
	using ShaderReflection = NLS::Render::ShaderReflection;
	using ShaderPropertyDesc = NLS::Render::ShaderPropertyDesc;
	using ShaderConstantBufferDesc = NLS::Render::ShaderConstantBufferDesc;

	constexpr const char* kAppDirectoryName = "App";
	constexpr const char* kAssetsDirectoryName = "Assets";
	constexpr const char* kEngineDirectoryName = "Engine";
	constexpr const char* kEditorDirectoryName = "Editor";
	constexpr const char* kLibraryDirectoryName = "Library";
	constexpr const char* kShaderCacheDirectoryName = "ShaderCache";
	constexpr const char* kShaderCacheDatabaseFileName = "ShaderCache.tsv";
	std::string g_defaultProjectAssetsPath;
	std::vector<std::filesystem::path> g_trustedBuiltInShaderEngineAssetsPaths;

	struct PreparedShaderSource
	{
		std::string compileFilePath;
		std::string sourceText;
		std::string vertexEntry = "VSMain";
		std::string pixelEntry = "PSMain";
		std::string computeEntry = "CSMain";
		std::optional<NLS::Render::ShaderLabPassState> shaderLabPassState;
		std::vector<std::string> includeDirectories;
	};

	std::string ToLowerAscii(std::string value)
	{
		std::transform(
			value.begin(),
			value.end(),
			value.begin(),
			[](const unsigned char character)
			{
				return static_cast<char>(std::tolower(character));
			});
		return value;
	}

	bool PathNameEquals(const std::filesystem::path& path, const char* expected)
	{
		return ToLowerAscii(path.filename().string()) == ToLowerAscii(expected);
	}

	bool PathEndsWithSegmentSuffix(std::string_view path, std::string_view suffix)
	{
		if (!path.ends_with(suffix))
			return false;

		const size_t suffixOffset = path.size() - suffix.size();
		return suffixOffset == 0u || path[suffixOffset - 1u] == '/';
	}

	std::string InferBuiltInHlslLightMode(const std::string& sourcePath)
	{
		const auto normalized = ToLowerAscii(std::filesystem::path(sourcePath).lexically_normal().generic_string());
		if (PathEndsWithSegmentSuffix(normalized, "app/assets/engine/shaders/deferredgbuffer.hlsl") ||
			PathEndsWithSegmentSuffix(normalized, "assets/engine/shaders/deferredgbuffer.hlsl"))
		{
			return "GBuffer";
		}
		if (PathEndsWithSegmentSuffix(normalized, "app/assets/engine/shaders/deferreddecal.hlsl") ||
			PathEndsWithSegmentSuffix(normalized, "assets/engine/shaders/deferreddecal.hlsl"))
		{
			return "DeferredDecal";
		}

		return {};
	}

	uint64_t StableFnv1a64(std::string_view value)
	{
		uint64_t hash = 14695981039346656037ull;
		for (const unsigned char character : value)
		{
			hash ^= static_cast<uint64_t>(character);
			hash *= 1099511628211ull;
		}
		return hash;
	}

	std::string ToFixedHex16(const uint64_t value)
	{
		std::ostringstream output;
		output << std::hex << std::nouppercase;
		output.width(16);
		output.fill('0');
		output << value;
		return output.str();
	}

	std::string MakeShaderCacheDatabasePath(const std::filesystem::path& projectRoot)
	{
		return (projectRoot /
			kLibraryDirectoryName /
			kShaderCacheDirectoryName /
			kShaderCacheDatabaseFileName).string();
	}

	bool IsBuiltInAppAssetsPath(
		const std::filesystem::path& assetsRoot,
		const std::filesystem::path& sourcePath)
	{
		if (!PathNameEquals(assetsRoot.parent_path(), kAppDirectoryName))
			return false;

		const auto relativeSourcePath = sourcePath.lexically_relative(assetsRoot);
		if (relativeSourcePath.empty())
			return false;

		const auto firstAssetSegment = relativeSourcePath.begin();
		return firstAssetSegment != relativeSourcePath.end() &&
			(PathNameEquals(*firstAssetSegment, kEngineDirectoryName) ||
			 PathNameEquals(*firstAssetSegment, kEditorDirectoryName));
	}

	std::string GetShaderCacheDatabasePath(const std::string& sourcePath)
	{
		std::filesystem::path path(sourcePath);
		if (path.is_relative())
			path = std::filesystem::absolute(path);

		std::error_code error;
		path = std::filesystem::weakly_canonical(path, error);
		if (error)
			path = std::filesystem::absolute(std::filesystem::path(sourcePath));
		path = path.lexically_normal();

		for (auto probe = path.parent_path(); !probe.empty(); probe = probe.parent_path())
		{
			if (PathNameEquals(probe, kAssetsDirectoryName))
			{
				const auto assetRoot = probe.parent_path();
				if (IsBuiltInAppAssetsPath(probe, path))
					return {};

				return MakeShaderCacheDatabasePath(assetRoot);
			}

			if (probe == probe.parent_path())
				break;
		}
		return {};
	}

	std::string GetConfiguredProjectShaderCacheDatabasePath(const std::string& projectAssetsPath)
	{
		if (projectAssetsPath.empty())
			return {};

		std::filesystem::path assetsPath(projectAssetsPath);
		if (assetsPath.is_relative())
			assetsPath = std::filesystem::absolute(assetsPath);

		std::error_code error;
		assetsPath = std::filesystem::weakly_canonical(assetsPath, error);
		if (error)
			assetsPath = std::filesystem::absolute(std::filesystem::path(projectAssetsPath));
		assetsPath = assetsPath.lexically_normal();
		while (!assetsPath.empty() && assetsPath.filename().empty())
		{
			const auto parent = assetsPath.parent_path();
			if (parent == assetsPath)
				break;
			assetsPath = parent;
		}

		const auto projectRoot = PathNameEquals(assetsPath, kAssetsDirectoryName) ? assetsPath.parent_path() : assetsPath;
		return MakeShaderCacheDatabasePath(projectRoot);
	}

	std::vector<uint8_t> ReadBinaryFile(const std::string& path)
	{
		std::ifstream stream(path, std::ios::binary);
		if (!stream)
			return {};

		return std::vector<uint8_t>(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
	}

	std::string ReadTextFile(const std::string& path)
	{
		std::ifstream stream(path, std::ios::binary);
		if (!stream)
			return {};

		return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
	}

	bool IsNativeShaderArtifactFile(const std::string& path)
	{
		return NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
			path,
			NLS::Core::ArtifactType::Shader,
			1u,
			0u,
			16u * 1024u).has_value();
	}

	void AddTrustedBuiltInShaderRoots(std::vector<std::filesystem::path>& roots)
	{
		for (auto engineAssetsPath : g_trustedBuiltInShaderEngineAssetsPaths)
		{
			while (!engineAssetsPath.empty() && engineAssetsPath.filename().empty())
				engineAssetsPath = engineAssetsPath.parent_path();
			if (engineAssetsPath.empty())
				continue;
			roots.emplace_back(engineAssetsPath / "Shaders");
			if (PathNameEquals(engineAssetsPath, kEngineDirectoryName))
				roots.emplace_back(engineAssetsPath.parent_path() / kEditorDirectoryName / "Shaders");
		}
	}

	bool IsAllowedBuiltInHlslSourcePath(
		const std::string& path,
		const std::string& = {})
	{
		const auto normalizedRequest = ToLowerAscii(std::filesystem::path(path).generic_string());
		if (normalizedRequest.rfind(":shaders/", 0u) == 0u)
			return true;

		auto canonicalPath = [](std::filesystem::path value)
		{
			std::error_code error;
			value = std::filesystem::weakly_canonical(value, error);
			if (error)
				value = std::filesystem::absolute(value).lexically_normal();
			return ToLowerAscii(value.generic_string());
		};
		auto isInsideOrEqual = [](const std::string& candidate, const std::string& root)
		{
			return candidate == root ||
				(candidate.size() > root.size() &&
					candidate.rfind(root, 0u) == 0u &&
					(candidate[root.size()] == '/' || candidate[root.size()] == '\\'));
		};

		const auto normalized = canonicalPath(path);
		std::vector<std::filesystem::path> roots;
		AddTrustedBuiltInShaderRoots(roots);
		for (auto root : roots)
		{
			if (root.is_relative())
				root = std::filesystem::absolute(root);
			if (isInsideOrEqual(normalized, canonicalPath(root)))
				return true;
		}
		return false;
	}

	bool HasEntryPointToken(const std::string& source, std::string_view entryPoint)
	{
		return !source.empty() && source.find(std::string(entryPoint)) != std::string::npos;
	}

	PreparedShaderSource PrepareShaderSource(
		const std::string& filePath,
		const std::string& projectAssetsPath)
	{
		PreparedShaderSource prepared;
		prepared.compileFilePath = filePath;
		prepared.sourceText = ReadTextFile(filePath);

		const auto sourcePath = std::filesystem::path(filePath);
		const auto sourceParent = sourcePath.parent_path();
		if (!sourceParent.empty())
		{
			prepared.includeDirectories.push_back(sourceParent.string());
			if (!sourceParent.parent_path().empty())
				prepared.includeDirectories.push_back(sourceParent.parent_path().string());
		}

		return prepared;
	}

	void NormalizeCompilationResult(ShaderCompilationOutput& output)
	{
		if (output.artifactPath.empty() || !NLS::Core::FilesystemQuery::Exists(output.artifactPath).value)
			return;

		if (output.bytecode.empty())
			output.bytecode = ReadBinaryFile(output.artifactPath);

		if (!output.bytecode.empty())
		{
			const bool wasRecovered = output.status != ShaderCompilationStatus::Succeeded;
			output.status = ShaderCompilationStatus::Succeeded;
			if (wasRecovered && output.diagnostics.empty())
				output.diagnostics = "Recovered shader compilation result from generated artifact.";
		}
	}

	bool HasUsableCompilationResult(const ShaderCompilationOutput& output)
	{
		return !output.bytecode.empty() &&
			!output.artifactPath.empty() &&
			NLS::Core::FilesystemQuery::Exists(output.artifactPath).value;
	}

	std::optional<NLS::Render::EGraphicsBackend> ResolveActiveGraphicsBackend()
	{
		if (const auto backend = NLS::Render::TryGetLocatedActiveGraphicsBackend();
			backend.has_value() && backend.value() != NLS::Render::EGraphicsBackend::NONE)
		{
			return backend.value();
		}

		return std::nullopt;
	}

	std::vector<NLS::Render::ShaderParameterStruct> BuildRegisteredShaderParameterStructs(const std::string& shaderPath)
	{
		const auto shaderTypes = NLS::Render::GetShaderTypeRegistry().FindBySourcePath(shaderPath);
		const auto materialStageType = std::find_if(
			shaderTypes.begin(),
			shaderTypes.end(),
			[](const NLS::Render::ShaderType* shaderType)
			{
				return shaderType != nullptr &&
					shaderType->GetKind() == NLS::Render::ShaderTypeKind::Material &&
					shaderType->GetStage() == NLS::Render::ShaderCompilationStage::Pixel;
			});
		if (materialStageType != shaderTypes.end())
			return (*materialStageType)->GetRootParameterStructs();

		if (!shaderTypes.empty())
			return shaderTypes.front()->GetRootParameterStructs();

		return {};
	}

	NLS::Render::ShaderArtifactStage MakeSpirvArtifactStage(
		const ShaderCompilationInput& input,
		ShaderCompilationOutput output)
	{
		NLS::Render::ShaderArtifactStage stage;
		stage.stage = input.stage;
		stage.targetPlatform = ShaderTargetPlatform::SPIRV;
		stage.entryPoint = input.options.entryPoint;
		stage.targetProfile = input.options.targetProfile;
		stage.output = std::move(output);
		return stage;
	}

	NLS::Render::ShaderArtifact BuildGlslRuntimeFallbackArtifact(
		const std::string& sourcePath,
		const ShaderCompilationInput& vertexSpirvInput,
		const ShaderCompilationOutput& vertexSpirvResult,
		const ShaderCompilationInput& pixelSpirvInput,
		const ShaderCompilationOutput& pixelSpirvResult,
		const ShaderCompilationInput& computeSpirvInput,
		const ShaderCompilationOutput& computeSpirvResult)
	{
		NLS::Render::ShaderArtifact artifact;
		artifact.sourcePath = sourcePath;
		artifact.subAssetKey = "runtime:" + std::filesystem::path(sourcePath).stem().generic_string();
		artifact.targetPlatform = "runtime";

		if (HasUsableCompilationResult(vertexSpirvResult))
			artifact.stages.push_back(MakeSpirvArtifactStage(vertexSpirvInput, vertexSpirvResult));
		if (HasUsableCompilationResult(pixelSpirvResult))
			artifact.stages.push_back(MakeSpirvArtifactStage(pixelSpirvInput, pixelSpirvResult));
		if (HasUsableCompilationResult(computeSpirvResult))
			artifact.stages.push_back(MakeSpirvArtifactStage(computeSpirvInput, computeSpirvResult));

		NLS::Render::AppendGlslShaderArtifactStages(artifact);
		return artifact;
	}

	bool HasGlslArtifactStage(
		const NLS::Render::ShaderArtifact& artifact,
		ShaderCompilationStage stage)
	{
		return std::any_of(
			artifact.stages.begin(),
			artifact.stages.end(),
			[stage](const NLS::Render::ShaderArtifactStage& candidate)
			{
				return candidate.stage == stage &&
					candidate.targetPlatform == ShaderTargetPlatform::GLSL &&
					candidate.output.status == ShaderCompilationStatus::Succeeded &&
					!candidate.output.bytecode.empty();
			});
	}

    bool MatchesBuiltInShaderStages(
        const std::vector<ShaderCompilationInput>& inputs,
        const std::vector<NLS::Render::ShaderCompiledArtifact>& artifacts)
    {
        if (inputs.empty() || artifacts.size() < inputs.size())
            return false;

        // All built-in stages use the same source and include search order.
        const auto fingerprint = NLS::Render::ReadShaderSourceDependencyFingerprint(
            inputs.front().assetPath, inputs.front().options.includeDirectories);
        if (!fingerprint)
            return false;

        const auto toolchain = NLS::Render::GetCurrentShaderCompilerToolchainIdentity();
        for (size_t index = 0u; index < inputs.size(); ++index)
        {
            const auto& output = artifacts[index].output;
            const auto key = NLS::Render::BuildShaderCompilationCacheKey(inputs[index], *fingerprint, toolchain);
            if (output.cacheKey != key || ReadBinaryFile(output.artifactPath) != output.bytecode)
            {
                return false;
            }
        }
        return true;
    }
}

namespace NLS::Render
{
Shader* ShaderLoader::Create(const std::string& p_filePath)
{
	if (IsNativeShaderArtifactFile(p_filePath))
		return CreateImportedShaderArtifact(p_filePath);
	const auto extension = ToLowerAscii(std::filesystem::path(p_filePath).extension().generic_string());
	if (extension == ".shader" || extension == ".hlsl")
	{
		NLS_LOG_ERROR("[SHADER] \"" + p_filePath + "\": runtime source loading is disabled; load the imported artifact listed in ArtifactDB/manifest.");
		return nullptr;
	}
	NLS_LOG_ERROR("[SHADER] \"" + p_filePath + "\": unsupported runtime shader payload; expected a native imported shader artifact.");
	return nullptr;
}

Shader* ShaderLoader::Create(const std::string& p_filePath, const std::string& p_projectAssetsPath)
{
	if (IsNativeShaderArtifactFile(p_filePath))
		return CreateImportedShaderArtifact(p_filePath);
	const auto extension = ToLowerAscii(std::filesystem::path(p_filePath).extension().generic_string());
	if (extension == ".shader" || extension == ".hlsl")
	{
		NLS_LOG_ERROR("[SHADER] \"" + p_filePath + "\": runtime source loading is disabled; load the imported artifact listed in ArtifactDB/manifest.");
		return nullptr;
	}
	NLS_LOG_ERROR("[SHADER] \"" + p_filePath + "\": unsupported runtime shader payload; expected a native imported shader artifact.");
	return nullptr;
}

bool ShaderLoader::IsBuiltInHlslSourcePath(const std::string& p_filePath, const std::string& p_projectAssetsPath)
{
	return IsAllowedBuiltInHlslSourcePath(p_filePath, ResolveProjectAssetsPath(p_projectAssetsPath));
}

Shader* ShaderLoader::CreateBuiltInHlsl(const std::string& p_filePath)
{
	if (!IsBuiltInHlslSourcePath(p_filePath))
	{
		NLS_LOG_ERROR("[SHADER] \"" + p_filePath + "\": built-in HLSL loading only accepts engine/editor shader library paths; project shader sources must be imported artifacts.");
		return nullptr;
	}
	return CreateHLSLShaderAsset(p_filePath, ResolveProjectAssetsPath({}));
}

Shader* ShaderLoader::CreateBuiltInHlsl(const std::string& p_filePath, const std::string& p_projectAssetsPath)
{
	const auto resolvedProjectAssetsPath = ResolveProjectAssetsPath(p_projectAssetsPath);
	if (!IsBuiltInHlslSourcePath(p_filePath, resolvedProjectAssetsPath))
	{
		NLS_LOG_ERROR("[SHADER] \"" + p_filePath + "\": built-in HLSL loading only accepts engine/editor shader library paths; project shader sources must be imported artifacts.");
		return nullptr;
	}
	return CreateHLSLShaderAsset(p_filePath, resolvedProjectAssetsPath);
}

bool ShaderLoader::EnsureBuiltInHlslVariant(
	Shader& shader,
	const std::string& filePath,
	const std::string& projectAssetsPath,
	const ShaderTargetPlatform targetPlatform,
	const uint64_t keywordHash,
	const std::vector<NLS::Render::ShaderMacroDefinition>& macros)
{
	if (keywordHash == 0u ||
		(targetPlatform != ShaderTargetPlatform::DXIL && targetPlatform != ShaderTargetPlatform::SPIRV) ||
		!IsBuiltInHlslSourcePath(filePath, projectAssetsPath))
	{
		return false;
	}

	const auto hasArtifact = [&](const ShaderCompilationStage stage)
	{
		const auto artifacts = shader.GetCompiledArtifacts();
		return std::any_of(artifacts.begin(), artifacts.end(), [&](const ShaderCompiledArtifact& artifact)
		{
			return artifact.stage == stage &&
				artifact.targetPlatform == targetPlatform &&
				artifact.keywordHash == keywordHash &&
				HasUsableCompilationResult(artifact.output);
		});
	};

	const bool needsVertex = !hasArtifact(ShaderCompilationStage::Vertex);
	const bool needsPixel = !hasArtifact(ShaderCompilationStage::Pixel);
	if (!needsVertex && !needsPixel)
		return true;

	const auto prepared = PrepareShaderSource(filePath, projectAssetsPath);
	if (prepared.sourceText.empty())
	{
		NLS_LOG_ERROR("[HLSL VARIANT] \"" + filePath + "\": shader source could not be read or is empty.");
		return false;
	}

	ShaderCompileOptions vertexOptions;
	vertexOptions.sourceLanguage = ShaderSourceLanguage::HLSL;
	vertexOptions.targetPlatform = targetPlatform;
	vertexOptions.entryPoint = prepared.vertexEntry;
	vertexOptions.targetProfile = "vs_6_0";
	vertexOptions.includeDirectories = prepared.includeDirectories;
	vertexOptions.macros = macros;

	ShaderCompileOptions pixelOptions = vertexOptions;
	pixelOptions.entryPoint = prepared.pixelEntry;
	pixelOptions.targetProfile = "ps_6_0";

	std::vector<ShaderCompilationInput> inputs;
	if (needsVertex && HasEntryPointToken(prepared.sourceText, prepared.vertexEntry))
		inputs.push_back({prepared.compileFilePath, ShaderCompilationStage::Vertex, vertexOptions});
	if (needsPixel && HasEntryPointToken(prepared.sourceText, prepared.pixelEntry))
		inputs.push_back({prepared.compileFilePath, ShaderCompilationStage::Pixel, pixelOptions});
	if (inputs.empty())
		return false;

	NLS::Render::ShaderCompiler compiler;
	compiler.SetCacheDatabasePath(GetCacheDatabasePath(filePath, projectAssetsPath));
	auto outputs = compiler.CompileBatch(inputs);
	if (outputs.size() != inputs.size())
		return false;

	for (auto& output : outputs)
		NormalizeCompilationResult(output);
	for (size_t index = 0u; index < outputs.size(); ++index)
	{
		if (!HasUsableCompilationResult(outputs[index]))
		{
			NLS_LOG_ERROR(
				"[HLSL VARIANT] \"" + filePath + "\" stage=" +
				std::to_string(static_cast<uint32_t>(inputs[index].stage)) +
				" keywordHash=" + std::to_string(keywordHash) + ":\n" + outputs[index].diagnostics);
			return false;
		}
	}

	auto snapshot = shader.GetRuntimeDataSnapshot();
	if(snapshot.variantReflections.empty())
	{
		std::set<ShaderTargetPlatform> targets;
		for(const auto& artifact:snapshot.compiledArtifacts)targets.insert(artifact.targetPlatform);
		for(auto target:targets)snapshot.variantReflections.push_back({target,0,snapshot.reflection});
	}
	std::vector<ShaderReflectionInput> reflectionInputs;
	for(size_t i=0;i<inputs.size();++i)reflectionInputs.push_back({inputs[i],outputs[i]});
	ShaderReflection variantReflection;
    if(targetPlatform==ShaderTargetPlatform::SPIRV)
    {
        for(size_t i=0;i<inputs.size();++i)
        {ShaderReflection reflected;std::string error;if(!NLS::Render::ReflectSpirvShader(outputs[i].bytecode,inputs[i].stage,reflected,error)){NLS_LOG_ERROR(error);return false;}NLS::Render::MergeShaderReflection(variantReflection,reflected);}
    }
    else for(const auto& reflected:compiler.ReflectBatch(reflectionInputs))
        NLS::Render::MergeShaderReflection(variantReflection,reflected);
	std::erase_if(snapshot.variantReflections,[&](const auto& v){return v.targetPlatform==targetPlatform&&v.keywordHash==keywordHash;});
	snapshot.variantReflections.push_back({targetPlatform,keywordHash,std::move(variantReflection)});
	for (size_t index = 0u; index < outputs.size(); ++index)
	{
		ShaderCompiledArtifact artifact{
			inputs[index].stage,
			targetPlatform,
			inputs[index].options.entryPoint,
			inputs[index].options.targetProfile,
			std::move(outputs[index]),
			keywordHash};
		const auto found = std::find_if(
			snapshot.compiledArtifacts.begin(),
			snapshot.compiledArtifacts.end(),
			[&](const ShaderCompiledArtifact& existing)
			{
				return existing.stage == artifact.stage &&
					existing.targetPlatform == artifact.targetPlatform &&
					existing.keywordHash == artifact.keywordHash;
			});
		if (found == snapshot.compiledArtifacts.end())
			snapshot.compiledArtifacts.push_back(std::move(artifact));
		else
			*found = std::move(artifact);
	}
	shader.ReplaceRuntimeData(std::move(snapshot));
	return true;
}

std::string ShaderLoader::GetCacheDatabasePath(
	const std::string& p_filePath,
	const std::string& p_projectAssetsPath)
{
	const auto configuredProjectPath = GetConfiguredProjectShaderCacheDatabasePath(
		ResolveProjectAssetsPath(p_projectAssetsPath));
	if (!configuredProjectPath.empty())
		return configuredProjectPath;
	return GetShaderCacheDatabasePath(p_filePath);
}

void ShaderLoader::CopyRuntimeData(Shader& p_destination, const Shader& p_source)
{
	p_destination.ReplaceRuntimeData(p_source.GetRuntimeDataSnapshot());
}

void ShaderLoader::Recompile(Shader& p_shader, const std::string& p_filePath)
{
	if (Shader* refreshed = Create(p_filePath, ResolveProjectAssetsPath({})); refreshed != nullptr)
	{
		CopyRuntimeData(p_shader, *refreshed);
		delete refreshed;
        NLS_LOG_INFO("[COMPILE] \"" + p_filePath + "\": shader refreshed.");
	}
	else
	{
        NLS_LOG_ERROR("[COMPILE] \"" + p_filePath + "\": Failed to refresh shader.");
	}
}

void ShaderLoader::Recompile(Shader& p_shader, const std::string& p_filePath, const std::string& p_projectAssetsPath)
{
	if (Shader* refreshed = Create(p_filePath, ResolveProjectAssetsPath(p_projectAssetsPath)); refreshed != nullptr)
	{
		CopyRuntimeData(p_shader, *refreshed);
		delete refreshed;
        NLS_LOG_INFO("[COMPILE] \"" + p_filePath + "\": shader refreshed.");
	}
	else
	{
        NLS_LOG_ERROR("[COMPILE] \"" + p_filePath + "\": Failed to refresh shader.");
	}
}

void ShaderLoader::RecompileBuiltInHlsl(Shader& p_shader, const std::string& p_filePath)
{
	if (Shader* refreshed = CreateBuiltInHlsl(p_filePath, ResolveProjectAssetsPath({})); refreshed != nullptr)
	{
		CopyRuntimeData(p_shader, *refreshed);
		delete refreshed;
        NLS_LOG_INFO("[COMPILE] \"" + p_filePath + "\": built-in shader refreshed.");
	}
	else
	{
        NLS_LOG_ERROR("[COMPILE] \"" + p_filePath + "\": Failed to refresh built-in shader.");
	}
}

void ShaderLoader::RecompileBuiltInHlsl(Shader& p_shader, const std::string& p_filePath, const std::string& p_projectAssetsPath)
{
	if (Shader* refreshed = CreateBuiltInHlsl(p_filePath, ResolveProjectAssetsPath(p_projectAssetsPath)); refreshed != nullptr)
	{
		CopyRuntimeData(p_shader, *refreshed);
		delete refreshed;
        NLS_LOG_INFO("[COMPILE] \"" + p_filePath + "\": built-in shader refreshed.");
	}
	else
	{
        NLS_LOG_ERROR("[COMPILE] \"" + p_filePath + "\": Failed to refresh built-in shader.");
	}
}

void ShaderLoader::SetDefaultProjectAssetsPath(const std::string& p_projectAssetsPath)
{
	g_defaultProjectAssetsPath = p_projectAssetsPath;
}

void ShaderLoader::SetTrustedBuiltInShaderEngineAssetsPath(const std::string& p_engineAssetsPath)
{
	g_trustedBuiltInShaderEngineAssetsPaths.clear();
#if defined(NLS_DEVELOPMENT_ENGINE_ASSETS_ROOT)
	g_trustedBuiltInShaderEngineAssetsPaths.emplace_back(NLS_DEVELOPMENT_ENGINE_ASSETS_ROOT);
#endif
	if (!p_engineAssetsPath.empty())
		g_trustedBuiltInShaderEngineAssetsPaths.emplace_back(p_engineAssetsPath);
}

std::string ShaderLoader::ResolveTrustedBuiltInEngineShaderPath(const std::string& p_fileName)
{
	const std::filesystem::path fileName(p_fileName);
	if (fileName.empty() || fileName.is_absolute() || fileName.has_parent_path() ||
		fileName.filename() != fileName)
	{
		return {};
	}

	for (const auto& engineAssetsPath : g_trustedBuiltInShaderEngineAssetsPaths)
	{
		const auto candidate = engineAssetsPath / "Shaders" / fileName;
		std::error_code error;
		if (std::filesystem::is_regular_file(candidate, error))
			return std::filesystem::weakly_canonical(candidate, error).string();
	}
	return {};
}

const std::string& ShaderLoader::ResolveProjectAssetsPath(const std::string& p_projectAssetsPath)
{
	return p_projectAssetsPath.empty() ? g_defaultProjectAssetsPath : p_projectAssetsPath;
}

bool ShaderLoader::Destroy(Shader*& p_shader)
{
	if (p_shader)
	{
		NLS::Render::Material::ClearShaderReferencesFromLiveMaterials(p_shader);
		delete p_shader;
		p_shader = nullptr;
		return true;
	}

	return false;
}

Shader* ShaderLoader::CreateImportedShaderArtifact(const std::string& p_filePath)
{
	const auto artifact = NLS::Render::LoadShaderArtifact(p_filePath,
#if defined(NLS_ENABLE_TEST_HOOKS)
        false
#else
        true
#endif
    );
	if (!artifact.has_value())
	{
		NLS_LOG_ERROR("[SHADER ARTIFACT] \"" + p_filePath + "\": imported shader artifact could not be read.");
		return nullptr;
	}

	return CreateFromArtifact(*artifact, p_filePath);
}

Shader* ShaderLoader::CreateFromArtifact(const ShaderArtifact& artifact, const std::string& path)
{
	std::vector<ShaderCompiledArtifact> compiledArtifacts;
	compiledArtifacts.reserve(artifact.stages.size());
	for (const auto& stage : artifact.stages)
	{
		if (stage.output.status != ShaderCompilationStatus::Succeeded || stage.output.bytecode.empty())
			continue;

		compiledArtifacts.push_back({
			stage.stage,
			stage.targetPlatform,
			stage.entryPoint,
			stage.targetProfile,
			stage.output,
			stage.keywordHash
		});
	}

	auto* shader = new Shader(path, ShaderSourceLanguage::HLSL);
	shader->SetRuntimeData(
		artifact.reflection,
		BuildRegisteredShaderParameterStructs(artifact.sourcePath),
		std::move(compiledArtifacts),
		artifact.sourcePath,
		artifact.subAssetKey,
		artifact.shaderLabLightMode.empty()
			? InferBuiltInHlslLightMode(artifact.sourcePath)
			: artifact.shaderLabLightMode,
		artifact.shaderLabPassState,
		artifact.variantReflections,
		artifact.parameterSchema,artifact.materialInterface,artifact.dependencySnapshotId);
	return shader;
}

Shader* ShaderLoader::CreateHLSLShaderAsset(
	const std::string& p_filePath,
	const std::string& p_projectAssetsPath)
{
    const auto databasePath = GetCacheDatabasePath(p_filePath, p_projectAssetsPath);
    const auto prepared = PrepareShaderSource(p_filePath, p_projectAssetsPath);
	const auto& sourceText = prepared.sourceText;
	if (sourceText.empty())
	{
		NLS_LOG_ERROR("[HLSL] \"" + p_filePath + "\": shader source could not be read or is empty.");
	}
	const bool hasVertexEntryPoint = !prepared.vertexEntry.empty() && HasEntryPointToken(sourceText, prepared.vertexEntry);
	const bool hasPixelEntryPoint = !prepared.pixelEntry.empty() && HasEntryPointToken(sourceText, prepared.pixelEntry);
	const bool hasComputeEntryPoint = !prepared.computeEntry.empty() && HasEntryPointToken(sourceText, prepared.computeEntry);
        const auto activeBackend = ResolveActiveGraphicsBackend();
        const bool compileDxil = true;
        const bool compileSpirv =
            !activeBackend.has_value() ||
            activeBackend.value() == NLS::Render::EGraphicsBackend::METAL ||
            activeBackend.value() == NLS::Render::EGraphicsBackend::VULKAN ||
            activeBackend.value() == NLS::Render::EGraphicsBackend::OPENGL;
        const bool compileGlsl =
            activeBackend.has_value() &&
            activeBackend.value() == NLS::Render::EGraphicsBackend::OPENGL;
	ShaderCompileOptions vertexDxilOptions;
	vertexDxilOptions.sourceLanguage = ShaderSourceLanguage::HLSL;
	vertexDxilOptions.targetPlatform = ShaderTargetPlatform::DXIL;
	vertexDxilOptions.entryPoint = prepared.vertexEntry;
	vertexDxilOptions.targetProfile = "vs_6_0";
	vertexDxilOptions.includeDirectories = prepared.includeDirectories;

	ShaderCompileOptions pixelDxilOptions;
	pixelDxilOptions.sourceLanguage = ShaderSourceLanguage::HLSL;
	pixelDxilOptions.targetPlatform = ShaderTargetPlatform::DXIL;
	pixelDxilOptions.entryPoint = prepared.pixelEntry;
	pixelDxilOptions.targetProfile = "ps_6_0";
	pixelDxilOptions.includeDirectories = vertexDxilOptions.includeDirectories;

	ShaderCompileOptions vertexSpirvOptions = vertexDxilOptions;
	vertexSpirvOptions.targetPlatform = ShaderTargetPlatform::SPIRV;

	ShaderCompileOptions pixelSpirvOptions = pixelDxilOptions;
	pixelSpirvOptions.targetPlatform = ShaderTargetPlatform::SPIRV;

	ShaderCompileOptions computeDxilOptions = pixelDxilOptions;
	computeDxilOptions.entryPoint = prepared.computeEntry;
	computeDxilOptions.targetProfile = "cs_6_0";

	ShaderCompileOptions computeSpirvOptions = computeDxilOptions;
	computeSpirvOptions.targetPlatform = ShaderTargetPlatform::SPIRV;

	const ShaderCompilationInput vertexDxilInput{ prepared.compileFilePath, ShaderCompilationStage::Vertex, vertexDxilOptions };
	const ShaderCompilationInput pixelDxilInput{ prepared.compileFilePath, ShaderCompilationStage::Pixel, pixelDxilOptions };
	const ShaderCompilationInput computeDxilInput{ prepared.compileFilePath, ShaderCompilationStage::Compute, computeDxilOptions };
	const ShaderCompilationInput vertexSpirvInput{ prepared.compileFilePath, ShaderCompilationStage::Vertex, vertexSpirvOptions };
	const ShaderCompilationInput pixelSpirvInput{ prepared.compileFilePath, ShaderCompilationStage::Pixel, pixelSpirvOptions };
	const ShaderCompilationInput computeSpirvInput{ prepared.compileFilePath, ShaderCompilationStage::Compute, computeSpirvOptions };

    ShaderCompilationOutput vertexDxilResult;
    ShaderCompilationOutput pixelDxilResult;
    ShaderCompilationOutput computeDxilResult;
    ShaderCompilationOutput vertexSpirvResult;
    ShaderCompilationOutput pixelSpirvResult;
    ShaderCompilationOutput computeSpirvResult;
	std::vector<ShaderCompilationInput> compileInputs;
	std::vector<ShaderCompilationOutput*> compileOutputs;
	auto queueCompile = [&](const bool shouldCompile, const ShaderCompilationInput& input, ShaderCompilationOutput& output)
	{
		if (!shouldCompile)
			return;

		compileInputs.push_back(input);
		compileOutputs.push_back(&output);
	};
	queueCompile(compileDxil && hasVertexEntryPoint, vertexDxilInput, vertexDxilResult);
	queueCompile(compileDxil && hasPixelEntryPoint, pixelDxilInput, pixelDxilResult);
	queueCompile(compileDxil && hasComputeEntryPoint, computeDxilInput, computeDxilResult);
	queueCompile(compileSpirv && hasVertexEntryPoint, vertexSpirvInput, vertexSpirvResult);
	queueCompile(compileSpirv && hasPixelEntryPoint, pixelSpirvInput, pixelSpirvResult);
	queueCompile(compileSpirv && hasComputeEntryPoint, computeSpirvInput, computeSpirvResult);

    // Only immutable data is shared. Shader identity, reloads and device modules remain per instance.
    using CacheKey = std::tuple<std::string, std::string, std::optional<EGraphicsBackend>>;
    static std::mutex cacheMutex;
    static std::map<CacheKey, std::weak_ptr<const Shader::RuntimeData>> liveShaders;
    const CacheKey cacheKey{p_filePath, databasePath, activeBackend};
    std::shared_ptr<const Shader::RuntimeData> cached;
    {
        std::lock_guard lock(cacheMutex);
        if (const auto found = liveShaders.find(cacheKey); found != liveShaders.end())
            cached = found->second.lock();
    }
    const bool canReuse = cached && (databasePath.empty() || NLS::Core::FilesystemQuery::Exists(databasePath).value);
    if (canReuse && MatchesBuiltInShaderStages(compileInputs, cached->compiledArtifacts))
    {
        auto* shader = new Shader(p_filePath, ShaderSourceLanguage::HLSL);
        shader->m_runtimeData = std::move(cached);
        return shader;
    }

    ShaderCompiler compiler;
    compiler.SetCacheDatabasePath(databasePath);
    const auto compileResults = compiler.CompileBatch(compileInputs);
	for (size_t index = 0u; index < compileResults.size() && index < compileOutputs.size(); ++index)
		*compileOutputs[index] = compileResults[index];

	NormalizeCompilationResult(vertexDxilResult);
	NormalizeCompilationResult(pixelDxilResult);
	NormalizeCompilationResult(computeDxilResult);
	NormalizeCompilationResult(vertexSpirvResult);
	NormalizeCompilationResult(pixelSpirvResult);
	NormalizeCompilationResult(computeSpirvResult);
	std::vector<ShaderReflectionInput> dxilReflectionInputs;
	if (HasUsableCompilationResult(vertexDxilResult))
		dxilReflectionInputs.push_back({ vertexDxilInput, vertexDxilResult });
	if (HasUsableCompilationResult(pixelDxilResult))
		dxilReflectionInputs.push_back({ pixelDxilInput, pixelDxilResult });
	if (HasUsableCompilationResult(computeDxilResult))
		dxilReflectionInputs.push_back({ computeDxilInput, computeDxilResult });

	std::vector<ShaderReflectionInput> spirvReflectionInputs;
	if (HasUsableCompilationResult(vertexSpirvResult))
		spirvReflectionInputs.push_back({ vertexSpirvInput, vertexSpirvResult });
	if (HasUsableCompilationResult(pixelSpirvResult))
		spirvReflectionInputs.push_back({ pixelSpirvInput, pixelSpirvResult });
	if (HasUsableCompilationResult(computeSpirvResult))
		spirvReflectionInputs.push_back({ computeSpirvInput, computeSpirvResult });

	ShaderReflection reflection;
	const auto dxilReflections = compiler.ReflectBatch(dxilReflectionInputs);
        std::vector<ShaderReflection> spirvReflections;
        for(const auto& input:spirvReflectionInputs)
        {
            ShaderReflection reflected;std::string error;
            if(NLS::Render::ReflectSpirvShader(input.compiledOutput.bytecode,input.input.stage,reflected,error))spirvReflections.push_back(std::move(reflected));
            else NLS_LOG_ERROR("[SPIR-V REFLECTION] "+error);
        }
	std::string reflectionDiagnostic;
    const bool reflected = NLS::Render::TryMergePreferredShaderReflectionOrFallback(
        dxilReflections, spirvReflections, reflection, &reflectionDiagnostic);
    if (!reflected)
    {
        NLS_LOG_ERROR("[SHADER REFLECTION] \"" + p_filePath + "\": " + reflectionDiagnostic);
        reflection = {};
    }

    const bool hasAnySpirvResult =
		HasUsableCompilationResult(vertexSpirvResult) ||
		HasUsableCompilationResult(pixelSpirvResult) ||
		HasUsableCompilationResult(computeSpirvResult);
	const auto glslFallbackArtifact = compileGlsl && hasAnySpirvResult
		? BuildGlslRuntimeFallbackArtifact(
			p_filePath,
			vertexSpirvInput,
			vertexSpirvResult,
			pixelSpirvInput,
			pixelSpirvResult,
			computeSpirvInput,
			computeSpirvResult)
		: NLS::Render::ShaderArtifact {};

	std::vector<ShaderCompiledArtifact> compiledArtifacts;
	compiledArtifacts.reserve(9u);
	if (HasUsableCompilationResult(vertexDxilResult))
		compiledArtifacts.push_back({ ShaderCompilationStage::Vertex, ShaderTargetPlatform::DXIL, vertexDxilOptions.entryPoint, vertexDxilOptions.targetProfile, vertexDxilResult, 0u });
	if (HasUsableCompilationResult(pixelDxilResult))
		compiledArtifacts.push_back({ ShaderCompilationStage::Pixel, ShaderTargetPlatform::DXIL, pixelDxilOptions.entryPoint, pixelDxilOptions.targetProfile, pixelDxilResult, 0u });
	if (HasUsableCompilationResult(computeDxilResult))
		compiledArtifacts.push_back({ ShaderCompilationStage::Compute, ShaderTargetPlatform::DXIL, computeDxilOptions.entryPoint, computeDxilOptions.targetProfile, computeDxilResult, 0u });
	if (HasUsableCompilationResult(vertexSpirvResult))
		compiledArtifacts.push_back({ ShaderCompilationStage::Vertex, ShaderTargetPlatform::SPIRV, vertexSpirvOptions.entryPoint, vertexSpirvOptions.targetProfile, vertexSpirvResult, 0u });
	if (HasUsableCompilationResult(pixelSpirvResult))
		compiledArtifacts.push_back({ ShaderCompilationStage::Pixel, ShaderTargetPlatform::SPIRV, pixelSpirvOptions.entryPoint, pixelSpirvOptions.targetProfile, pixelSpirvResult, 0u });
	if (HasUsableCompilationResult(computeSpirvResult))
		compiledArtifacts.push_back({ ShaderCompilationStage::Compute, ShaderTargetPlatform::SPIRV, computeSpirvOptions.entryPoint, computeSpirvOptions.targetProfile, computeSpirvResult, 0u });
	for (const auto& stage : glslFallbackArtifact.stages)
	{
		if (stage.targetPlatform != ShaderTargetPlatform::GLSL ||
			stage.output.status != ShaderCompilationStatus::Succeeded ||
			stage.output.bytecode.empty())
		{
			continue;
		}

		compiledArtifacts.push_back({
			stage.stage,
			stage.targetPlatform,
			stage.entryPoint,
			stage.targetProfile,
			stage.output,
			0u
		});
	}
	auto* shader = new Shader(p_filePath, ShaderSourceLanguage::HLSL);
	shader->SetRuntimeData(
		std::move(reflection),
		BuildRegisteredShaderParameterStructs(p_filePath),
		std::move(compiledArtifacts),
		{},
		{},
		InferBuiltInHlslLightMode(p_filePath),
		prepared.shaderLabPassState);

	if (compileDxil && hasVertexEntryPoint && !HasUsableCompilationResult(vertexDxilResult))
        NLS_LOG_ERROR("[HLSL][DXIL][VS] \"" + p_filePath + "\" status=" + std::to_string(static_cast<int>(vertexDxilResult.status)) + " artifact=\"" + vertexDxilResult.artifactPath + "\":\n" + vertexDxilResult.diagnostics);
	if (compileDxil && hasPixelEntryPoint && !HasUsableCompilationResult(pixelDxilResult))
        NLS_LOG_ERROR("[HLSL][DXIL][PS] \"" + p_filePath + "\" status=" + std::to_string(static_cast<int>(pixelDxilResult.status)) + " artifact=\"" + pixelDxilResult.artifactPath + "\":\n" + pixelDxilResult.diagnostics);
	if (compileDxil && hasComputeEntryPoint && !HasUsableCompilationResult(computeDxilResult))
        NLS_LOG_ERROR("[HLSL][DXIL][CS] \"" + p_filePath + "\" status=" + std::to_string(static_cast<int>(computeDxilResult.status)) + " artifact=\"" + computeDxilResult.artifactPath + "\":\n" + computeDxilResult.diagnostics);
	if (compileSpirv && hasVertexEntryPoint && !HasUsableCompilationResult(vertexSpirvResult))
        NLS_LOG_ERROR("[HLSL][SPIR-V][VS] \"" + p_filePath + "\" status=" + std::to_string(static_cast<int>(vertexSpirvResult.status)) + " artifact=\"" + vertexSpirvResult.artifactPath + "\":\n" + vertexSpirvResult.diagnostics);
	if (compileSpirv && hasPixelEntryPoint && !HasUsableCompilationResult(pixelSpirvResult))
        NLS_LOG_ERROR("[HLSL][SPIR-V][PS] \"" + p_filePath + "\" status=" + std::to_string(static_cast<int>(pixelSpirvResult.status)) + " artifact=\"" + pixelSpirvResult.artifactPath + "\":\n" + pixelSpirvResult.diagnostics);
	if (compileSpirv && hasComputeEntryPoint && !HasUsableCompilationResult(computeSpirvResult))
        NLS_LOG_ERROR("[HLSL][SPIR-V][CS] \"" + p_filePath + "\" status=" + std::to_string(static_cast<int>(computeSpirvResult.status)) + " artifact=\"" + computeSpirvResult.artifactPath + "\":\n" + computeSpirvResult.diagnostics);
    const auto lacksGlsl = [&](const ShaderReflectionInput& stage)
    {
        return !HasGlslArtifactStage(glslFallbackArtifact, stage.input.stage);
    };
    const bool missingGlsl = compileGlsl && std::any_of(spirvReflectionInputs.begin(), spirvReflectionInputs.end(), lacksGlsl);
    if (missingGlsl)
    {
        NLS_LOG_ERROR("[HLSL][OpenGL] \"" + p_filePath + "\": Failed to generate GLSL artifacts from SPIR-V.");
    }

    const auto succeeded = [](const ShaderCompilationOutput& output)
    {
        return output.status == ShaderCompilationStatus::Succeeded && !output.cacheKey.empty() && !output.bytecode.empty();
    };
    const auto expectedStages = compileInputs.size();
    const bool compiled = !compileInputs.empty() && std::all_of(compileResults.begin(), compileResults.end(), succeeded);
    const bool allStagesPresent = dxilReflectionInputs.size() + spirvReflectionInputs.size() == expectedStages;
    const bool reflectionsComplete = spirvReflections.size() == spirvReflectionInputs.size();
    if (compiled && allStagesPresent && reflectionsComplete && reflected && !missingGlsl)
    {
        std::lock_guard lock(cacheMutex);
        std::erase_if(liveShaders, [](const auto& entry)
                      { return entry.second.expired(); });
        liveShaders.insert_or_assign(cacheKey, shader->m_runtimeData);
    }
    return shader;
}
}
