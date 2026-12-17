#include "Core/ResourceManagement/ShaderManager.h"

#include "Assets/ArtifactManifest.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include <Profiling/AllocationTracker.h>
#include "Core/ServiceLocator.h"
#include "Rendering/Resources/Material.h"

#include <algorithm>
#include <filesystem>
#include <vector>

namespace NLS::Core
{
using Shader = Render::Shader;
using ShaderLoader = Render::ShaderLoader;

namespace
{
	std::string ToLowerGenericPath(const std::string& path)
	{
		auto value = std::filesystem::path(path).generic_string();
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

	bool IsBuiltInHlslShaderPath(
		const std::string& requestedPath,
		const std::string& resolvedPath,
		const std::string& engineAssetsPath,
		const std::string& projectAssetsPath)
	{
		if (ToLowerGenericPath(requestedPath).rfind(":shaders/", 0u) == 0u)
			return true;
		if (NLS::Render::ShaderLoader::IsBuiltInHlslSourcePath(resolvedPath, projectAssetsPath))
			return true;

		auto canonicalPath = [](std::filesystem::path path)
		{
			std::error_code error;
			path = std::filesystem::weakly_canonical(path, error);
			if (error)
				path = std::filesystem::absolute(path).lexically_normal();
			return ToLowerGenericPath(path.generic_string());
		};
		auto isInsideOrEqual = [](const std::string& path, const std::string& root)
		{
			return path == root ||
				(path.size() > root.size() &&
					path.rfind(root, 0u) == 0u &&
					(path[root.size()] == '/' || path[root.size()] == '\\'));
		};

		const auto resolved = canonicalPath(resolvedPath);
		std::vector<std::filesystem::path> allowedRoots;
		if (!engineAssetsPath.empty())
			allowedRoots.emplace_back(engineAssetsPath);

		for (const auto& root : allowedRoots)
		{
			auto rootPath = root;
			if (rootPath.is_relative())
				rootPath = std::filesystem::absolute(rootPath);
			const auto canonicalRoot = canonicalPath(rootPath);
			if (isInsideOrEqual(resolved, canonicalRoot))
				return true;
		}

		return false;
	}
}

Shader* ShaderManager::CreateResource(const std::string& path)
{
	const auto portablePath = std::filesystem::path(path).generic_string();
	const auto portableArtifactPath = NLS::Core::TryMakePortableContentArtifactPath(portablePath);
	if (!portableArtifactPath.empty() &&
		!NLS::Core::IsRuntimeArtifactPathAuthorized(portableArtifactPath))
	{
		return nullptr;
	}

	std::string realPath = GetRealPath(path);
	const auto extension = ToLowerGenericPath(std::filesystem::path(realPath).extension().generic_string());
	Shader* shader = extension == ".hlsl" && IsBuiltInHlslShaderPath(path, realPath, GetEngineAssetsPath(), GetProjectAssetsPath())
		? NLS::Render::ShaderLoader::CreateBuiltInHlsl(realPath, GetProjectAssetsPath())
		: NLS::Render::ShaderLoader::Create(realPath, GetProjectAssetsPath());

	// Do NOT rewrite const members with offsetof/reinterpret_cast (UB on non-standard-layout types).
	// Keep loader path as-is to avoid corrupting shader object state.
	if (shader != nullptr)
	{
		// Explicit tracking registration for the load path; the
		// OnResourceRegistered override registers again (replace) when the
		// vtable dispatch reaches it.
		NLS::Base::AllocationTracker::RegisterTrackedObject(
			shader,
			"Shader",
			path,
			sizeof(Shader),
			NLS::Base::AllocationCategory::Rendering);
	}
	return shader;
}

void ShaderManager::DestroyResource(Shader* resource)
{
	if (resource != nullptr)
		NLS::Base::AllocationTracker::UnregisterTrackedObject(resource);
	NLS::Render::ShaderLoader::Destroy(resource);
}

void ShaderManager::OnResourceRegistered(const std::string& path, Shader* resource)
{
	if (resource != nullptr)
	{
		NLS::Base::AllocationTracker::RegisterTrackedObject(
			resource,
			"Shader",
			path,
			sizeof(Shader),
			NLS::Base::AllocationCategory::Rendering);
	}
}

void ShaderManager::OnResourceMoved(const std::string& previousPath, const std::string& newPath, Shader* resource)
{
	(void)previousPath;
	OnResourceRegistered(newPath, resource);
}

void ShaderManager::OnResourceUnregistered(const std::string& path, Shader* resource)
{
	if (resource != nullptr)
		NLS::Base::AllocationTracker::UnregisterTrackedObject(resource);

	// A published shader may still be pinned by a material or another path.
	// ShaderLoader clears its material references when the last owner releases it.
	if (resource == nullptr || !TryMakePortableContentArtifactPath(path).empty())
		return;

	NLS::Render::Material::ClearShaderReferencesFromLiveMaterials(resource);
}

void ShaderManager::ReloadResource(Shader* resource, const std::string& path)
{
	const auto realPath = GetRealPath(path);
	const auto extension = ToLowerGenericPath(std::filesystem::path(realPath).extension().generic_string());
	if (extension == ".hlsl" && IsBuiltInHlslShaderPath(path, realPath, GetEngineAssetsPath(), GetProjectAssetsPath()))
	{
		NLS::Render::ShaderLoader::RecompileBuiltInHlsl(*resource, realPath, GetProjectAssetsPath());
		return;
	}

	NLS::Render::ShaderLoader::Recompile(*resource, realPath, GetProjectAssetsPath());
}

void ShaderManager::ProvideAssetPaths(const std::string& p_projectAssetsPath, const std::string& p_engineAssetsPath)
{
	AResourceManager<Shader>::ProvideAssetPaths(p_projectAssetsPath, p_engineAssetsPath);
	NLS::Render::ShaderLoader::SetDefaultProjectAssetsPath(p_projectAssetsPath);
	NLS::Render::ShaderLoader::SetTrustedBuiltInShaderEngineAssetsPath(p_engineAssetsPath);
}

const std::string& ShaderManager::ProjectAssetsRoot()
{
	return GetProjectAssetsPath();
}

}
