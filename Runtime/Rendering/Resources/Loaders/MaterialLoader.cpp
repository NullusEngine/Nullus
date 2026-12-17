#include "Rendering/Resources/Loaders/MaterialLoader.h"

#include <array>
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

#include <Debug/Logger.h>

#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/ArtifactReader.h"
#include "Assets/ContentSource.h"
#include "Containers/Map.h"
#include "Profiling/PerformanceStageStats.h"
#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/AssetMeta.h"
#include "Assets/SerializedFile.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ResourceManagement/TextureManager.h"
#include "Core/ServiceLocator.h"
#include "Math/Vector2.h"
#include "Math/Vector3.h"
#include "Math/Vector4.h"
#include "Math/Matrix4.h"
#include "Rendering/Resources/TextureCube.h"
#include "Rendering/Resources/MaterialSerialization.h"
#include "Rendering/Resources/MaterialInstance.h"
#include "Rendering/Resources/Loaders/ShaderPassArtifactRegistry.h"
#include "Rendering/Assets/MaterialAsset.h"

namespace
{
    using UniformType = NLS::Render::UniformType;
    using Material = NLS::Render::Material;
    using MaterialSurfaceMode = NLS::Render::MaterialSurfaceMode;
    using UniformInfo = NLS::Render::UniformInfo;
    using Texture2D = NLS::Render::Texture2D;

    bool ParseBool(const std::string& value, bool fallback = false)
    {
        if (value == "true" || value == "1")
            return true;
        if (value == "false" || value == "0")
            return false;
        return fallback;
    }

    std::string ToLower(std::string value)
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

    bool IsForbiddenMaterialShaderSourceReference(const std::string& shaderPath)
    {
        return !NLS::Render::IsMaterialShaderSourcePath(shaderPath);
    }

    bool IsShaderLabSourceReference(const std::string& shaderPath)
    {
        return NLS::Render::IsMaterialShaderSourcePath(shaderPath);
    }

    bool ValidateShaderLabMaterialShaderReference(const std::string& shaderPath)
    {
        if (shaderPath.empty() || shaderPath == "?")
        {
            NLS_LOG_ERROR(
                "Failed to load ShaderLab material: missing authoritative .shader source reference.");
            return false;
        }

        if (IsForbiddenMaterialShaderSourceReference(shaderPath))
        {
            NLS_LOG_ERROR(
                "Failed to load ShaderLab material: shader reference '" + shaderPath +
                "' is not an authoritative ShaderLab .shader source asset.");
            return false;
        }

        return true;
    }

    std::string NormalizePortablePath(std::string path)
    {
        std::replace(path.begin(), path.end(), '\\', '/');
        return std::filesystem::path(path).lexically_normal().generic_string();
    }

    std::optional<std::filesystem::path> TryResolveProjectRootFromMaterialArtifactPath(const std::string& materialPath)
    {
        if (materialPath.empty())
            return std::nullopt;

        std::filesystem::path normalized = std::filesystem::path(materialPath).lexically_normal();
        std::vector<std::filesystem::path> parts;
        for (const auto& part : normalized)
            parts.push_back(part);

        for (size_t index = 0u; index + 1u < parts.size(); ++index)
        {
            if (parts[index].generic_string() != "Library" ||
                parts[index + 1u].generic_string() != "Artifacts")
            {
                continue;
            }

            std::filesystem::path root;
            for (size_t rootIndex = 0u; rootIndex < index; ++rootIndex)
                root /= parts[rootIndex];
            if (!root.empty())
                return root;
            return std::filesystem::current_path();
        }

        return std::nullopt;
    }

    std::optional<std::filesystem::path> TryResolveArtifactDatabasePathFromMaterialArtifactPath(
        const std::string& materialPath)
    {
        if (materialPath.empty())
            return std::nullopt;

        std::filesystem::path normalized = std::filesystem::path(materialPath).lexically_normal();
        std::vector<std::filesystem::path> parts;
        for (const auto& part : normalized)
            parts.push_back(part);

        for (size_t index = 0u; index + 1u < parts.size(); ++index)
        {
            const auto first = parts[index].generic_string();
            const auto second = parts[index + 1u].generic_string();
            if ((first != "Library" && first != "Data") || second != "Artifacts")
                continue;

            std::filesystem::path root;
            for (size_t rootIndex = 0u; rootIndex < index; ++rootIndex)
                root /= parts[rootIndex];
            if (root.empty())
                root = std::filesystem::current_path();
            return root / parts[index] / "ArtifactDB";
        }

        return std::nullopt;
    }

    std::optional<std::filesystem::file_time_type> TryGetArtifactDatabaseWriteTime(
        const std::filesystem::path& databasePath)
    {
        std::error_code error;
        const auto dataFile = databasePath / "data.mdb";
        if (std::filesystem::exists(dataFile, error))
            return std::filesystem::last_write_time(dataFile, error);
        if (!error)
            return std::nullopt;
        return std::nullopt;
    }

    std::shared_ptr<NLS::Core::ImportedAssetDB> LoadCachedArtifactDatabase(
        const std::filesystem::path& databasePath)
    {
        struct CacheEntry
        {
            std::shared_ptr<NLS::Core::ImportedAssetDB> database;
            std::optional<std::filesystem::file_time_type> writeTime;
        };

        static std::mutex cacheMutex;
        static NLS::Map<std::string, CacheEntry, NLS::Base::AllocationCategory::Rendering> cache;

        const auto normalizedPath = databasePath.lexically_normal();
        const auto key = normalizedPath.generic_string();
        const auto writeTime = TryGetArtifactDatabaseWriteTime(normalizedPath);

        std::lock_guard lock(cacheMutex);
        if (const auto found = cache.find(key);
            found != cache.end() &&
            found->second.database != nullptr &&
            found->second.writeTime == writeTime)
        {
            return found->second.database;
        }

        auto database = std::make_shared<NLS::Core::ImportedAssetDB>();
        if (!database->Load(normalizedPath))
            return nullptr;

        cache[key] = { database, writeTime };
        return database;
    }

    std::filesystem::path ResolveArtifactPayloadRootFromDatabasePath(const std::filesystem::path& databasePath)
    {
        const auto databaseRoot = databasePath.lexically_normal().parent_path();
        if (databaseRoot.filename().generic_string() == "Library")
            return databaseRoot.parent_path();
        return databaseRoot;
    }

    std::filesystem::path ResolveSourceAssetRootFromDatabasePath(const std::filesystem::path& databasePath)
    {
        const auto databaseRoot = databasePath.lexically_normal().parent_path();
        if (databaseRoot.filename().generic_string() == "Library")
            return databaseRoot.parent_path();
        if (databaseRoot.filename().generic_string() == "Data" && !databaseRoot.parent_path().empty())
            return databaseRoot.parent_path();
        return databaseRoot;
    }

    std::optional<std::filesystem::path> ResolveArtifactDatabasePath(
        const std::string& materialPath,
        const NLS::Render::MaterialLoader::LoadOptions& options)
    {
        if (!options.artifactDatabasePath.empty())
            return options.artifactDatabasePath.lexically_normal();
        return TryResolveArtifactDatabasePathFromMaterialArtifactPath(materialPath);
    }

    NLS::Core::AssetId ResolveShaderLabSourceAssetId(
        const std::filesystem::path& projectRoot,
        const std::string& shaderSourcePath)
    {
        const auto sourcePath = std::filesystem::path(shaderSourcePath).lexically_normal();
        const auto absoluteSourcePath = sourcePath.is_absolute()
            ? sourcePath
            : (projectRoot / sourcePath).lexically_normal();

        if (const auto meta = NLS::Core::AssetMeta::Load(
                NLS::Core::GetAssetMetaPath(absoluteSourcePath));
            meta.has_value() && meta->id.IsValid())
        {
            return meta->id;
        }

        return NLS::Core::AssetId(
            NLS::Guid::NewDeterministic(NormalizePortablePath(shaderSourcePath)));
    }

    std::vector<std::string> ResolveCachedShaderLabPassArtifactPaths(
        const NLS::Core::ImportedAssetDB& database,
        const std::filesystem::path& artifactDatabasePath,
        const std::string& shaderSourcePath,
        const std::string& targetPlatform)
    {
        struct CacheEntry
        {
            std::optional<std::filesystem::file_time_type> writeTime;
            std::vector<std::string> artifactPaths;
        };

        static std::mutex cacheMutex;
        static NLS::Map<std::string, CacheEntry, NLS::Base::AllocationCategory::Rendering> cache;

        const auto normalizedDatabasePath = artifactDatabasePath.lexically_normal();
        const auto normalizedSource = NormalizePortablePath(shaderSourcePath);
        const auto writeTime = TryGetArtifactDatabaseWriteTime(normalizedDatabasePath);
        const auto key = normalizedDatabasePath.generic_string() + "|" + normalizedSource + "|" + targetPlatform;
        {
            std::lock_guard lock(cacheMutex);
            if (const auto found = cache.find(key);
                found != cache.end() && found->second.writeTime == writeTime)
            {
                return found->second.artifactPaths;
            }
        }

        const auto sourceRoot = ResolveSourceAssetRootFromDatabasePath(normalizedDatabasePath);
        const auto artifactRoot = ResolveArtifactPayloadRootFromDatabasePath(normalizedDatabasePath);
        const auto sourceAssetId = ResolveShaderLabSourceAssetId(sourceRoot, normalizedSource);
        std::vector<std::string> artifactPaths;
        auto collectRecord = [&](const NLS::Core::ArtifactDatabaseRecord* record)
        {
            if (record == nullptr ||
                record->status != NLS::Core::ArtifactRecordStatus::UpToDate ||
                (!targetPlatform.empty() && record->targetPlatform != targetPlatform) ||
                record->artifactType != NLS::Core::ArtifactType::Shader ||
                record->artifactPath.empty())
            {
                return;
            }

            artifactPaths.push_back((artifactRoot / record->artifactPath).lexically_normal().string());
        };

        size_t matchedBySourceIdCount = 0u;
        for (const auto* record : database.FindBySource(sourceAssetId))
        {
            collectRecord(record);
            if (record != nullptr)
                ++matchedBySourceIdCount;
        }
        if (matchedBySourceIdCount == 0u)
        {
            database.VisitRecords([&](const NLS::Core::ArtifactDatabaseRecord& record)
            {
                if (NormalizePortablePath(record.sourcePath) == normalizedSource)
                    collectRecord(&record);
            });
        }

        {
            std::lock_guard lock(cacheMutex);
            cache[key] = { writeTime, artifactPaths };
        }
        return artifactPaths;
    }

    void RegisterShaderLabPassArtifactsFromArtifactDatabase(
        Material& material,
        const std::string& shaderSourcePath,
        const std::string& materialPath,
        const NLS::Render::MaterialLoader::LoadOptions& options)
    {
        if (!options.resolvedShaderPasses.empty())
        {
            for (auto* shader : options.resolvedShaderPasses)
                material.RegisterShaderLabPassShader(shader);
            return;
        }
        if (!options.shaderPassArtifactPaths.empty())
        {
            if (!NLS::Core::ServiceLocator::Contains<NLS::Core::ShaderManager>()) return;
            auto& manager = NLS_SERVICE(NLS::Core::ShaderManager);
            for (const auto& path : options.shaderPassArtifactPaths)
                if (auto* shader = manager.GetResource(path,options.loadMissingShaders)) material.RegisterShaderLabPassShader(shader);
            return;
        }
        if (shaderSourcePath.empty() ||
            !options.loadMissingShaders ||
            !NLS::Core::ServiceLocator::Contains<NLS::Core::ShaderManager>())
        {
            return;
        }

        const auto registeredArtifacts =
            NLS::Render::FindShaderPassArtifacts(shaderSourcePath);
        if (!registeredArtifacts.empty())
        {
            auto& shaderManager = NLS_SERVICE(NLS::Core::ShaderManager);
            for (const auto& artifactResourcePath : registeredArtifacts)
            {
                if (auto* shader = shaderManager.GetResource(artifactResourcePath, true))
                    material.RegisterShaderLabPassShader(shader);
            }
            return;
        }

        const auto artifactDatabasePath = ResolveArtifactDatabasePath(materialPath, options);
        if (!artifactDatabasePath.has_value())
            return;

        const auto database = LoadCachedArtifactDatabase(*artifactDatabasePath);
        if (database == nullptr)
            return;

        const auto passResolveTelemetryBegin = std::chrono::steady_clock::now();
        const auto passArtifactPaths = ResolveCachedShaderLabPassArtifactPaths(
            *database,
            *artifactDatabasePath,
            shaderSourcePath,
            options.targetPlatform);
        NLS::Core::RecordArtifactLoadTelemetry({
            NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewPumpMaterialShaderPassResolve,
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - passResolveTelemetryBegin),
            passArtifactPaths.size(),
            shaderSourcePath
        });

        auto& shaderManager = NLS_SERVICE(NLS::Core::ShaderManager);
        size_t loadedPassCount = 0u;
        NLS::Render::Shader* firstLoadedPass = nullptr;
        for (const auto& artifactResourcePath : passArtifactPaths)
        {
            const auto passLoadTelemetryBegin = std::chrono::steady_clock::now();
            auto* passShader = shaderManager.GetResource(artifactResourcePath, true);
            NLS::Core::RecordArtifactLoadTelemetry({
                options.shaderPassLoadTelemetryStage,
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - passLoadTelemetryBegin),
                1u,
                artifactResourcePath
            });
            if (passShader != nullptr)
            {
                if (firstLoadedPass == nullptr)
                    firstLoadedPass = passShader;
                ++loadedPassCount;
                material.RegisterShaderLabPassShader(passShader);
            }
        }
        if (material.GetShader() == nullptr)
        {
            std::string diagnostic =
                "[MaterialPassResolve] material has no shader after pass registration: material=" +
                materialPath + " source=" + shaderSourcePath + " resolvedPasses=" +
                std::to_string(passArtifactPaths.size()) + " loadedPasses=" +
                std::to_string(loadedPassCount) + " firstPass=" +
                (passArtifactPaths.empty() ? std::string {} : passArtifactPaths.front());
            if (firstLoadedPass != nullptr)
            {
                diagnostic += " firstLoadedSource=" + firstLoadedPass->GetImportedArtifactSourcePath() +
                    " firstLoadedLightMode=" + firstLoadedPass->GetShaderLabLightMode();
            }
            NLS_LOG_WARNING(diagnostic);
        }
    }

    size_t PreloadShaderLabPassArtifactsFromArtifactDatabase(
        const std::string& materialPath,
        const std::string& shaderSourcePath,
        const NLS::Render::MaterialLoader::LoadOptions& options)
    {
        if (shaderSourcePath.empty() ||
            !options.loadMissingShaders ||
            !NLS::Core::ServiceLocator::Contains<NLS::Core::ShaderManager>())
        {
            return 0u;
        }

        const auto artifactDatabasePath = ResolveArtifactDatabasePath(materialPath, options);
        if (!artifactDatabasePath.has_value())
            return 0u;

        const auto database = LoadCachedArtifactDatabase(*artifactDatabasePath);
        if (database == nullptr)
            return 0u;

        const auto passResolveTelemetryBegin = std::chrono::steady_clock::now();
        const auto passArtifactPaths = ResolveCachedShaderLabPassArtifactPaths(
            *database,
            *artifactDatabasePath,
            shaderSourcePath,
            options.targetPlatform);
        NLS::Core::RecordArtifactLoadTelemetry({
            NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewPumpMaterialShaderPassResolve,
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - passResolveTelemetryBegin),
            passArtifactPaths.size(),
            shaderSourcePath
        });

        size_t loadedCount = 0u;
        auto& shaderManager = NLS_SERVICE(NLS::Core::ShaderManager);
        for (const auto& artifactResourcePath : passArtifactPaths)
        {
            const auto passLoadTelemetryBegin = std::chrono::steady_clock::now();
            auto* passShader = shaderManager.GetResource(artifactResourcePath, true);
            NLS::Core::RecordArtifactLoadTelemetry({
                options.shaderPassLoadTelemetryStage,
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - passLoadTelemetryBegin),
                1u,
                artifactResourcePath
            });
            if (passShader != nullptr)
                ++loadedCount;
        }
        return loadedCount;
    }

    std::vector<std::string> ResolveShaderLabPassArtifactPathsFromArtifactDatabase(
        const std::string& materialPath,
        const std::string& shaderSourcePath,
        const NLS::Render::MaterialLoader::LoadOptions& options)
    {
        if (shaderSourcePath.empty() || !options.loadMissingShaders)
            return {};

        const auto artifactDatabasePath = ResolveArtifactDatabasePath(materialPath, options);
        if (!artifactDatabasePath.has_value())
            return {};

        const auto database = LoadCachedArtifactDatabase(*artifactDatabasePath);
        if (database == nullptr)
            return {};

        const auto passResolveTelemetryBegin = std::chrono::steady_clock::now();
        auto passArtifactPaths = ResolveCachedShaderLabPassArtifactPaths(
            *database,
            *artifactDatabasePath,
            shaderSourcePath,
            options.targetPlatform);
        NLS::Core::RecordArtifactLoadTelemetry({
            NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewPumpMaterialShaderPassResolve,
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - passResolveTelemetryBegin),
            passArtifactPaths.size(),
            shaderSourcePath
        });
        return passArtifactPaths;
    }

    std::string ResolveMaterialShaderReferenceForSave(Material& material)
    {
        if (material.HasExplicitShaderLabSourcePath())
            return material.GetShaderLabSourcePath();

        if (!material.GetShaderReferencePath().empty())
            return material.GetShaderReferencePath();

        const auto* shader = material.GetShader();
        if (shader != nullptr && !shader->path.empty() && !IsForbiddenMaterialShaderSourceReference(shader->path))
            return shader->path;

        return "?";
    }

    template <typename T>
    void SetSerializedUniformValue(Material& material, const std::string& name, const T& value)
    {
        if (material.HasExplicitShaderLabSourcePath() && !material.HasShader())
        {
            material.SetRawParameter(name, std::any(value));
            return;
        }

        material.Set<T>(name, value);
    }

    void ApplyMaterialTexture(
        Material& material, const std::string& name, UniformType type,
        const std::string& path, const NLS::Render::MaterialLoader::LoadOptions& options)
    {
        if (type == UniformType::UNIFORM_SAMPLER_CUBE)
        {
            if (const auto found = options.resolvedCubeTextures.find(path); found != options.resolvedCubeTextures.end())
            {
                material.SetTextureResourcePath(name, path);
                material.SetOwnedCubeTexture(name, found->second);
            }
            else if (path.empty() || (!options.loadMissingTextures && path != "white" && path != "black" && path != "bump"))
            {
                material.SetTextureResourcePath(name, path);
                SetSerializedUniformValue<NLS::Render::TextureCube*>(material, name, nullptr);
            }
            else
            {
                std::string error;
                if (!NLS::Render::ApplyMaterialCubeTexture(material, name, path, error))
                    NLS_LOG_ERROR(error);
            }
            return;
        }
        if (type != UniformType::UNIFORM_SAMPLER_2D)
            return;
        if ((path == "white" || path == "black" || path == "bump") &&
            material.GetShader() && material.GetShader()->GetUniformInfo(name))
        {
            std::string error;
            NLS::Render::ApplyMaterialParameter(material, name, path, error);
            return;
        }
        if (path.empty())
            material.ClearTextureResourcePath(name);
        else
            material.SetTextureResourcePath(name, path);

        auto* texture = static_cast<Texture2D*>(nullptr);
        if (const auto found = options.resolvedTextures.find(path); found != options.resolvedTextures.end())
            texture = found->second;
        else if (!path.empty() && options.loadMissingTextures)
        {
            NLS::Base::PerformanceStageScope scope(
                NLS::Base::PerformanceStageDomain::Prefab,
                "PrewarmMaterialTextureDependency",
                NLS::Base::PerformanceStageThread::Main);
            texture = NLS_SERVICE(NLS::Core::TextureManager).GetArtifactResource(path, true);
        }
        if (!path.empty() && options.loadMissingTextures && !texture)
            NLS_LOG_WARNING("Material texture failed to load and will use the default white texture: " + path);
        SetSerializedUniformValue<Texture2D*>(material, name, texture);
    }

    std::optional<UniformType> InferSerializedMaterialPropertyType(const std::string& name, const std::any& value)
    {
        using NLS::Maths::Matrix4;
        using NLS::Maths::Vector2;
        using NLS::Maths::Vector3;
        using NLS::Maths::Vector4;

        if (value.type() == typeid(bool))
            return UniformType::UNIFORM_BOOL;
        if (value.type() == typeid(int))
            return UniformType::UNIFORM_INT;
        if (value.type() == typeid(float))
            return UniformType::UNIFORM_FLOAT;
        if (value.type() == typeid(Vector2))
            return UniformType::UNIFORM_FLOAT_VEC2;
        if (value.type() == typeid(Vector3))
            return UniformType::UNIFORM_FLOAT_VEC3;
        if (value.type() == typeid(Vector4))
            return name.find("Color") != std::string::npos
                ? UniformType::UNIFORM_FLOAT_VEC4
                : UniformType::UNIFORM_FLOAT_VEC4;
        if (value.type() == typeid(Matrix4))
            return UniformType::UNIFORM_FLOAT_MAT4;
        if (value.type() == typeid(Texture2D*))
            return UniformType::UNIFORM_SAMPLER_2D;
        return std::nullopt;
    }

    bool ApplyMaterialAsset(
        Material& material,
        const NLS::Render::ResolvedMaterialAsset& asset,
        const NLS::Render::MaterialLoader::LoadOptions& options)
    {
        const auto& shaderPath = asset.shader.path;
        if (!shaderPath.empty() && IsShaderLabSourceReference(shaderPath))
            material.SetShaderLabSourcePath(shaderPath);
        else if (!options.resolvedShaderPasses.empty())
            material.SetShader(options.resolvedShaderPasses.front());
        else if (!shaderPath.empty() && NLS::Core::ServiceLocator::Contains<NLS::Core::ShaderManager>())
            material.SetShader(NLS_SERVICE(NLS::Core::ShaderManager).GetResource(shaderPath, options.loadMissingShaders));

        RegisterShaderLabPassArtifactsFromArtifactDatabase(material, shaderPath, material.path, options);
        if (const auto* shader = material.GetShader())
        {
            for (const auto& parameter : shader->GetMaterialParameterSchema()->parameters)
                if (parameter.isStatic && std::holds_alternative<bool>(parameter.defaultValue) &&
                    std::get<bool>(parameter.defaultValue))
                    material.EnableKeyword(parameter.name);
            material.SetSurfaceMode(shader->GetMaterialInterface()->blendMode >= NLS::Render::MaterialBlendMode::Alpha
                ? MaterialSurfaceMode::Transparent : MaterialSurfaceMode::Opaque);
        }
        if (const auto mode = asset.renderStateOverrides.find("surfaceMode"); mode != asset.renderStateOverrides.end())
        {
            const auto parsed = NLS::Render::ParseMaterialSurfaceMode(mode->second);
            if (!parsed)
                return false;
            material.SetSurfaceMode(*parsed);
        }
        if (const auto state = asset.renderStateOverrides.find("doubleSided"); state != asset.renderStateOverrides.end())
        {
            material.SetBackfaceCulling(!ParseBool(state->second));
            material.SetFrontfaceCulling(false);
        }
        if (const auto state = asset.renderStateOverrides.find("depthWrite"); state != asset.renderStateOverrides.end())
            material.SetDepthWriting(ParseBool(state->second, material.HasDepthWriting()));

        for (const auto& [name, enabled] : asset.staticParameters)
        {
            if (enabled)
                material.EnableKeyword(name);
            else
                material.DisableKeyword(name);
        }
        for (const auto& [name, parameter] : asset.parameters)
        {
            const auto reflected = material.GetShader() ? material.GetShader()->GetUniformInfo(name) : std::optional<UniformInfo>{};
            const auto type = reflected ? reflected->type : parameter.type;
            std::visit([&](const auto& value)
            {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, int32_t> || std::is_same_v<T, float>)
                    SetSerializedUniformValue(material, name, value);
                else if constexpr (std::is_same_v<T, std::array<float, 4>>)
                {
                    if (type == UniformType::UNIFORM_FLOAT_VEC2)
                        SetSerializedUniformValue(material, name, NLS::Maths::Vector2(value[0], value[1]));
                    else if (type == UniformType::UNIFORM_FLOAT_VEC3)
                        SetSerializedUniformValue(material, name, NLS::Maths::Vector3(value[0], value[1], value[2]));
                    else
                        SetSerializedUniformValue(material, name, NLS::Maths::Vector4(value[0], value[1], value[2], value[3]));
                }
                else if constexpr (std::is_same_v<T, std::array<float, 16>>)
                {
                    NLS::Maths::Matrix4 matrix;
                    std::copy(value.begin(), value.end(), matrix.data);
                    SetSerializedUniformValue(material, name, matrix);
                }
                else if constexpr (std::is_same_v<T, std::string>)
                {
                    ApplyMaterialTexture(material, name, type, value, options);
                }
            }, parameter.GetValue());
        }
        for (const auto& [name, sampler] : asset.samplerOverrides)
            material.SetSamplerOverride(name, sampler);
        return !shaderPath.empty() || !options.resolvedShaderPasses.empty();
    }

    std::optional<NLS::Render::MaterialParameterValue> ReadRuntimeMaterialValue(
        const Material& material, const std::string& name, UniformType type, const std::any& value)
    {
        using namespace NLS::Maths;
        switch (type)
        {
        case UniformType::UNIFORM_BOOL:
            if (const auto* item = std::any_cast<bool>(&value)) return *item;
            break;
        case UniformType::UNIFORM_INT:
            if (const auto* item = std::any_cast<int>(&value)) return static_cast<int32_t>(*item);
            break;
        case UniformType::UNIFORM_FLOAT:
            if (const auto* item = std::any_cast<float>(&value)) return *item;
            break;
        case UniformType::UNIFORM_FLOAT_VEC2:
            if (const auto* item = std::any_cast<Vector2>(&value))
                return std::array<float, 4>{item->x, item->y, 0.0f, 0.0f};
            break;
        case UniformType::UNIFORM_FLOAT_VEC3:
            if (const auto* item = std::any_cast<Vector3>(&value))
                return std::array<float, 4>{item->x, item->y, item->z, 0.0f};
            break;
        case UniformType::UNIFORM_FLOAT_VEC4:
            if (const auto* item = std::any_cast<Vector4>(&value))
                return std::array<float, 4>{item->x, item->y, item->z, item->w};
            break;
        case UniformType::UNIFORM_FLOAT_MAT4:
            if (const auto* item = std::any_cast<Matrix4>(&value))
            {
                std::array<float, 16> matrix;
                std::copy(std::begin(item->data), std::end(item->data), matrix.begin());
                return matrix;
            }
            break;
        case UniformType::UNIFORM_SAMPLER_2D:
        case UniformType::UNIFORM_SAMPLER_CUBE:
        {
            auto path = material.GetTextureResourcePath(name);
            if (path.empty())
                if (const auto* texture = std::any_cast<Texture2D*>(&value); texture && *texture)
                    path = (*texture)->path;
            return path;
        }
        default:
            break;
        }
        return std::nullopt;
    }

    void CaptureMaterialState(Material& material, NLS::Render::MaterialAsset& state)
    {
        state.shader.path = ResolveMaterialShaderReferenceForSave(material);
        state.renderStateOverrides["surfaceMode"] = MaterialSurfaceModeName(material.GetSurfaceMode());
        state.renderStateOverrides["alphaMode"] = material.IsBlendable() ? "Blend" : "Opaque";
        state.renderStateOverrides["doubleSided"] =
            !material.HasBackfaceCulling() && !material.HasFrontfaceCulling() ? "true" : "false";
        state.renderStateOverrides["depthWrite"] = material.HasDepthWriting() ? "true" : "false";
        for (const auto& keyword : material.GetShaderLabKeywordNames())
            state.staticParameters[keyword] = true;
        state.samplerOverrides = material.GetSamplerOverrides();

        const auto* shader = material.GetShader();
        const auto schema = shader ? shader->GetMaterialParameterSchema() : nullptr;
        for (const auto& [name, value] : material.GetUniformsData())
        {
            const auto uniform = shader ? shader->GetUniformInfo(name) : std::optional<UniformInfo>{};
            const auto type = uniform ? std::optional<UniformType>{uniform->type}
                                      : InferSerializedMaterialPropertyType(name, value);
            if (!type)
                continue;
            auto converted = ReadRuntimeMaterialValue(material, name, *type, value);
            if (!converted)
                continue;
            const auto* parameter = schema ? schema->Find(name) : nullptr;
            state.parameters.push_back({parameter ? parameter->id : 0u, name, *type, std::move(*converted)});
        }
        for (const auto& [name, texturePath] : material.GetTextureResourcePaths())
        {
            const auto found = std::find_if(state.parameters.begin(), state.parameters.end(),
                [&](const auto& parameter) { return parameter.name == name; });
            if (found != state.parameters.end())
                continue;
            const auto uniform = shader ? shader->GetUniformInfo(name) : std::optional<UniformInfo>{};
            const auto type = uniform ? uniform->type : UniformType::UNIFORM_SAMPLER_2D;
            if (type == UniformType::UNIFORM_SAMPLER_2D || type == UniformType::UNIFORM_SAMPLER_CUBE)
                state.parameters.push_back({0, name, type, texturePath});
        }
    }

    bool ApplyMaterialChanges(const NLS::Render::MaterialAsset& current,
        const NLS::Render::MaterialAsset& baseline, NLS::Render::MaterialAsset& definition)
    {
        if (current.shader.path != baseline.shader.path)
        {
            if (!definition.parent.Empty() || !ValidateShaderLabMaterialShaderReference(current.shader.path))
                return false;
            definition.shader = current.shader;
        }
        for (const auto& [name, value] : current.renderStateOverrides)
        {
            const auto previous = baseline.renderStateOverrides.find(name);
            if (previous == baseline.renderStateOverrides.end() || previous->second != value)
                definition.renderStateOverrides[name] = value;
        }
        for (const auto& [name, enabled] : current.staticParameters)
            if (!baseline.staticParameters.contains(name))
                definition.staticParameters[name] = enabled;
        for (const auto& [name, enabled] : baseline.staticParameters)
            if (!current.staticParameters.contains(name))
                definition.staticParameters[name] = false;

        for (const auto& parameter : current.parameters)
        {
            const auto previous = std::find_if(baseline.parameters.begin(), baseline.parameters.end(),
                [&](const auto& value) { return value.name == parameter.name; });
            if (previous != baseline.parameters.end() && previous->type == parameter.type && previous->GetValue() == parameter.GetValue())
                continue;
            const auto existing = std::find_if(definition.parameters.begin(), definition.parameters.end(),
                [&](const auto& value)
                { return value.name == parameter.name || (parameter.id && value.id == parameter.id); });
            auto updated = parameter;
            if (!updated.id && previous != baseline.parameters.end())
                updated.id = previous->id;
            if (existing == definition.parameters.end())
                definition.parameters.push_back(std::move(updated));
            else
            {
                const auto oldId = existing->id;
                *existing = std::move(updated);
                if (!existing->id)
                    existing->id = oldId;
            }
        }

        for (const auto& [name, sampler] : current.samplerOverrides)
        {
            const auto previous = baseline.samplerOverrides.find(name);
            if (previous == baseline.samplerOverrides.end() ||
                NLS::Render::SerializeMaterialSampler(previous->second) != NLS::Render::SerializeMaterialSampler(sampler))
                definition.samplerOverrides[name] = sampler;
        }
        for (const auto& [name, sampler] : baseline.samplerOverrides)
        {
            if (current.samplerOverrides.contains(name))
                continue;
            if (!definition.parent.Empty() || !definition.samplerOverrides.erase(name))
                return false; // Clearing an inherited sampler needs an explicit authoring operation.
        }
        return true;
    }

}

namespace NLS::Render
{
Material* MaterialLoader::Create(const std::string& p_path)
{
    return Create(p_path, {});
}

std::shared_ptr<MaterialAsset> MaterialLoader::ReadArtifact(
    const std::string& path, const LoadOptions& options, std::string* error, size_t* payloadBytes)
{
    std::string message;
    Core::RecordArtifactLoadTelemetry({Core::ArtifactLoadTelemetryStage::CpuDeserialize});
    if (options.allowSourceAssetNativeContainer && std::filesystem::path(path).extension() == ".mat")
    {
        auto asset = LoadMaterialAsset(path, message);
        if (error) *error = std::move(message);
        return asset;
    }
    const auto portableArtifactPath = Core::TryMakePortableContentArtifactPath(path);
    const auto container = Core::ReadArtifactFileChunked(path,
        {Core::ArtifactType::Material, "material", Core::SerializedFilePayloadValidation::VerifyHash,
            UINT64_MAX, !portableArtifactPath.empty()}, &message);
    if (!container || container->payload.empty())
    {
        if (error) *error = std::move(message);
        return {};
    }
    if (payloadBytes)
        *payloadBytes = container->payload.size();
    auto asset = std::make_shared<MaterialAsset>();
    if (!DecodeMaterialArtifact(container->payload, container->metadata.sourceAssetId, *asset, message))
    {
        if (error) *error = std::move(message);
        return {};
    }
    if (asset->identity.guid.empty())
        asset->identity.guid = container->metadata.sourceAssetId.ToString();
    if (asset->identity.subAssetKey.empty())
        asset->identity.subAssetKey = container->metadata.subAssetKey;
    if (error) error->clear();
    return asset;
}

Material* MaterialLoader::Create(const std::string& path, const LoadOptions& options)
{
    std::string error;
    auto definition = ReadArtifact(path, options, &error);
    if (!definition)
    {
        NLS_LOG_ERROR("Failed to load material: " + path + " " + error);
        return nullptr;
    }
    return CreateFromDefinition(path, *definition, options);
}

Material* MaterialLoader::CreateFromDefinition(
    const std::string& path, const MaterialAsset& asset, const LoadOptions& options)
{
    const auto provider = [&](const MaterialAssetReference& reference) -> std::shared_ptr<const MaterialAsset>
    {
        const auto databasePath = ResolveArtifactDatabasePath(path, options);
        const auto database = databasePath ? LoadCachedArtifactDatabase(*databasePath) : nullptr;
        if (!database)
            return {};
        const auto guid = Guid::TryParse(reference.guid);
        const auto& records = database->GetRecords();
        const auto found = std::find_if(records.begin(), records.end(), [&](const auto& record)
        {
            const bool identityMatches = guid ? record.sourceAssetId == Core::AssetId(*guid)
                : !reference.path.empty() && NormalizePortablePath(record.sourcePath) == NormalizePortablePath(reference.path);
            return identityMatches && record.artifactType == Core::ArtifactType::Material &&
                record.status == Core::ArtifactRecordStatus::UpToDate &&
                (options.targetPlatform.empty() || record.targetPlatform == options.targetPlatform) &&
                (reference.subAssetKey.empty() ? record.subAssetKey == record.primarySubAssetKey
                                               : record.subAssetKey == reference.subAssetKey);
        });
        if (found == records.end())
            return {};
        auto artifactPath = std::filesystem::path(found->artifactPath);
        if (artifactPath.is_relative())
            artifactPath = ResolveArtifactPayloadRootFromDatabasePath(*databasePath) / artifactPath;
        return ReadArtifact(artifactPath.lexically_normal().string(), options);
    };
    std::string error;
    const auto resolved = MaterialAssetResolver::Resolve(asset, provider, error);
    if (!resolved)
    {
        NLS_LOG_ERROR("Failed to resolve material: " + error);
        return nullptr;
    }
    return CreateFromAsset(path, asset, *resolved, options);
}

Material* MaterialLoader::CreateFromSerializedPayload(
    const std::string& path, const std::string& payload, const LoadOptions& options,
    const Core::SerializedFileMetadata* metadata)
{
    std::string error;
    auto asset = DeserializeMaterialAsset(payload, error);
    if (!asset)
    {
        NLS_LOG_ERROR("Failed to decode material: " + error);
        return nullptr;
    }
    if (metadata && metadata->sourceAssetId.IsValid())
    {
        if (asset->identity.guid.empty())
            asset->identity.guid = metadata->sourceAssetId.ToString();
        if (asset->identity.subAssetKey.empty())
            asset->identity.subAssetKey = metadata->subAssetKey;
    }
    return CreateFromDefinition(path, *asset, options);
}

Material* MaterialLoader::CreateFromAsset(
    const std::string& path, const MaterialAsset& asset, const ResolvedMaterialAsset& resolved,
    const LoadOptions& options, const Core::SerializedFileMetadata* metadata)
{
    auto material = std::make_unique<Material>();
    material->path = path;
    if (!ApplyMaterialAsset(*material, resolved, options))
        return nullptr;
    auto definition = std::make_shared<MaterialAsset>();
    definition->CopyAuthoringStateFrom(asset);
    if (metadata && metadata->sourceAssetId.IsValid())
    {
        if (definition->identity.guid.empty())
            definition->identity.guid = metadata->sourceAssetId.ToString();
        if (definition->identity.subAssetKey.empty())
            definition->identity.subAssetKey = metadata->subAssetKey;
    }
    material->SetAssetData(std::move(definition));
    auto baseline = std::make_shared<MaterialAsset>();
    CaptureMaterialState(*material, *baseline);
    for (auto& parameter : baseline->parameters)
    {
        const auto source = resolved.parameters.find(parameter.name);
        if (!parameter.id && source != resolved.parameters.end())
            parameter.id = source->second.id;
    }
    material->SetAssetBaseline(std::move(baseline));
    return material.release();
}

std::vector<std::string> MaterialLoader::ResolveShaderLabPassArtifactPaths(
    const std::string& materialPath,
    const std::string& shaderSourcePath,
    const LoadOptions& options)
{
    return ResolveShaderLabPassArtifactPathsFromArtifactDatabase(
        materialPath,
        shaderSourcePath,
        options);
}

size_t MaterialLoader::PreloadShaderLabPassArtifacts(
    const std::string& materialPath,
    const std::string& shaderSourcePath,
    const LoadOptions& options)
{
    return PreloadShaderLabPassArtifactsFromArtifactDatabase(
        materialPath,
        shaderSourcePath,
        options);
}

void MaterialLoader::Reload(Material& p_material, const std::string& p_path)
{
    static_cast<void>(TryReload(p_material, p_path));
}

void MaterialLoader::Reload(Material& p_material, const std::string& p_path, const LoadOptions& options)
{
    static_cast<void>(TryReload(p_material, p_path, options));
}

bool MaterialLoader::TryReload(Material& p_material, const std::string& p_path)
{
    return TryReload(p_material, p_path, {});
}

bool MaterialLoader::TryReload(Material& material, const std::string& path, const LoadOptions& options)
{
    std::unique_ptr<Material> replacement(Create(path, options));
    if (!replacement)
        return false;
    material.CopyRuntimeFrom(*replacement);
    material.path = path;
    return true;
}

void MaterialLoader::Save(Material& p_material, const std::string& p_path)
{
    static_cast<void>(TrySave(p_material, p_path));
}

bool MaterialLoader::TrySave(Material& material, const std::string& path)
{
    if (ToLower(std::filesystem::path(path).extension().string()) != ".mat")
    {
        NLS_LOG_ERROR("Material source must be saved to a .mat file: " + path);
        return false;
    }
    if (material.IsDynamicInstance())
    {
        NLS_LOG_ERROR("Dynamic material instances cannot be saved as persistent assets: " + path);
        return false;
    }

    MaterialAsset current;
    CaptureMaterialState(material, current);
    MaterialAsset definition;
    definition.CopyAuthoringStateFrom(current);
    if (material.GetAssetData())
    {
        definition.CopyAuthoringStateFrom(*material.GetAssetData());
        if (const auto& baseline = material.GetAssetBaseline())
        {
            for (auto& parameter : current.parameters)
            {
                const auto previous = std::find_if(baseline->parameters.begin(), baseline->parameters.end(),
                    [&](const auto& value) { return value.name == parameter.name; });
                if (!parameter.id && previous != baseline->parameters.end())
                    parameter.id = previous->id;
            }
        }
        if (!material.GetAssetBaseline() ||
            !ApplyMaterialChanges(current, *material.GetAssetBaseline(), definition))
        {
            NLS_LOG_ERROR("Material changes cannot be saved without losing inheritance; use the material editor: " + path);
            return false;
        }
    }
    else if (!ValidateShaderLabMaterialShaderReference(definition.shader.path))
        return false;

    std::string error;
    if (!SaveMaterialAsset(definition, path, error))
    {
        NLS_LOG_ERROR("Failed to save material: " + error);
        return false;
    }
    if (const auto metadata = Core::AssetMeta::Load(Core::GetAssetMetaPath(path)))
        definition.identity.guid = metadata->id.ToString();
    auto authored = std::make_shared<MaterialAsset>();
    authored->CopyAuthoringStateFrom(definition);
    material.SetAssetData(std::move(authored));
    auto baseline = std::make_shared<MaterialAsset>();
    baseline->CopyAuthoringStateFrom(current);
    material.SetAssetBaseline(std::move(baseline));
    return true;
}

bool MaterialLoader::Destroy(Material*& p_material)
{
    if (!p_material)
        return false;

    delete p_material;
    p_material = nullptr;
    return true;
}
}
