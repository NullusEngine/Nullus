#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/MaterialRuntimeResource.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Base/Image.h"
#include "Debug/Logger.h"
#include "Containers/Set.h"
#include "Profiling/Profiler.h"
#include "Math/Vector2.h"
#include "Math/Vector3.h"
#include "Math/Vector4.h"
#include "Math/Matrix4.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Buffers/UniformBuffer.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Geometry/Vertex.h"
#include "Rendering/RHI/BindingPointMap.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIPipeline.h"
#include "Rendering/RHI/Core/RHIPipelineStateUtils.h"
#include "Rendering/RHI/Utils/PipelineCache/PipelineCache.h"
#include "Rendering/Resources/Loaders/TextureLoader.h"
#include "Rendering/Resources/MaterialResourceSet.h"
#include "Rendering/Resources/ShaderBindingLayoutUtils.h"
#include "Rendering/Resources/Shader.h"
#include "Rendering/Resources/IndexedObjectDataShaderSupport.h"
#include "Rendering/Resources/ShaderParameterStruct.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Rendering/Resources/Texture2D.h"
#include "Rendering/Resources/TextureCube.h"

namespace
{
	using ShaderSourceLanguage = NLS::Render::ShaderSourceLanguage;
	using ShaderResourceKind = NLS::Render::ShaderResourceKind;
	using UniformType = NLS::Render::UniformType;
	constexpr std::string_view kIndexedObjectDataDiagnosticBindingName = "ObjectIndexConstants";

        template<class T>
        bool SameScalarMaterialValue(const std::any& before, const std::any& after)
        {
            const auto* value = std::any_cast<T>(&before);
            return value && std::memcmp(value, std::any_cast<T>(&after), sizeof(T)) == 0;
        }

        bool SameMaterialValue(const std::any& before, const std::any& after)
        {
            if (before.type() != after.type()) return false;
            if (SameScalarMaterialValue<bool>(before, after) ||
                SameScalarMaterialValue<int>(before, after) ||
                SameScalarMaterialValue<unsigned int>(before, after) ||
                SameScalarMaterialValue<float>(before, after) ||
                SameScalarMaterialValue<double>(before, after) ||
                SameScalarMaterialValue<NLS::Render::Texture2D*>(before, after) ||
                SameScalarMaterialValue<NLS::Render::TextureCube*>(before, after)) return true;
            if (const auto* value = std::any_cast<NLS::Maths::Vector2>(&before))
                return std::memcmp(value->array, std::any_cast<const NLS::Maths::Vector2&>(after).array, sizeof(value->array)) == 0;
            if (const auto* value = std::any_cast<NLS::Maths::Vector3>(&before))
                return std::memcmp(value->array, std::any_cast<const NLS::Maths::Vector3&>(after).array, sizeof(value->array)) == 0;
            if (const auto* value = std::any_cast<NLS::Maths::Vector4>(&before))
                return std::memcmp(value->array, std::any_cast<const NLS::Maths::Vector4&>(after).array, sizeof(value->array)) == 0;
            if (const auto* value = std::any_cast<NLS::Maths::Matrix4>(&before))
                return std::memcmp(value->data, std::any_cast<const NLS::Maths::Matrix4&>(after).data, sizeof(value->data)) == 0;
            // Unknown payloads retain the existing explicit invalidation behavior.
            return false;
        }

	void ClearNonIndexedObjectDataBindingDiagnostics(
		std::vector<NLS::Render::MaterialBindingDiagnostic>& diagnostics)
	{
		diagnostics.erase(
			std::remove_if(
				diagnostics.begin(),
				diagnostics.end(),
				[](const NLS::Render::MaterialBindingDiagnostic& diagnostic)
				{
					return diagnostic.bindingName != kIndexedObjectDataDiagnosticBindingName;
				}),
			diagnostics.end());
	}

	struct ExplicitShaderCacheKey
	{
		uint64_t deviceIdentity = 0u;
		NLS::Render::NativeBackendType backend = NLS::Render::NativeBackendType::None;
		uint64_t shaderInstanceId = 0u;
		uint64_t shaderGeneration = 0u;
		uint64_t keywordHash = 0u;

		bool operator==(const ExplicitShaderCacheKey& rhs) const = default;
	};

	struct ExplicitShaderCacheKeyHash
	{
		size_t operator()(const ExplicitShaderCacheKey& key) const
		{
			size_t hash = std::hash<uint64_t>{}(key.deviceIdentity);
			auto combine = [&hash](const size_t value)
			{
				hash ^= value + 0x9e3779b9u + (hash << 6u) + (hash >> 2u);
			};
			combine(std::hash<uint32_t>{}(static_cast<uint32_t>(key.backend)));
			combine(std::hash<uint64_t>{}(key.shaderInstanceId));
			combine(std::hash<uint64_t>{}(key.shaderGeneration));
            combine(std::hash<uint64_t>{}(key.keywordHash));
			return hash;
		}
	};

	struct IndexedObjectDataBindingDiagnosticSource
	{
		uint64_t shaderInstanceId = 0u;
		uint64_t shaderGeneration = 0u;
		std::string message;
	};

	void RefreshIndexedObjectDataBindingDiagnostics(
		std::vector<NLS::Render::MaterialBindingDiagnostic>& diagnostics,
		const std::vector<IndexedObjectDataBindingDiagnosticSource>& sources)
	{
		diagnostics.erase(
			std::remove_if(
				diagnostics.begin(),
				diagnostics.end(),
				[](const NLS::Render::MaterialBindingDiagnostic& diagnostic)
				{
					return diagnostic.bindingName == kIndexedObjectDataDiagnosticBindingName;
				}),
			diagnostics.end());
		for (const auto& source : sources)
		{
			diagnostics.push_back({
				NLS::Render::MaterialBindingDiagnosticSeverity::Error,
				std::string(kIndexedObjectDataDiagnosticBindingName),
				source.message
			});
		}
	}

	ExplicitShaderCacheKey BuildExplicitShaderCacheKey(
		const std::shared_ptr<NLS::Render::RHIDevice>& device,
		const NLS::Render::Shader* shader, uint64_t keywordHash)
	{
		return {
			device != nullptr ? device->GetCacheIdentity() : 0u,
			device != nullptr ? device->GetNativeDeviceInfo().backend : NLS::Render::NativeBackendType::None,
			shader != nullptr ? shader->GetInstanceId() : 0u,
			shader != nullptr ? shader->GetGeneration() : 0u,
            keywordHash
		};
	}

	uint64_t NextMaterialInstanceId()
	{
		static std::atomic<uint64_t> nextInstanceId { 1u };
		auto instanceId = nextInstanceId.fetch_add(1u, std::memory_order_relaxed);
		if (instanceId == 0u)
			instanceId = nextInstanceId.fetch_add(1u, std::memory_order_relaxed);
		return instanceId;
	}

	std::atomic<uint64_t>& MaterialMutationEpoch()
	{
		static std::atomic<uint64_t> epoch { 1u };
		return epoch;
	}

	std::atomic<uint64_t>& MaterialLiveRegistryGeneration()
	{
		static std::atomic<uint64_t> generation { 1u };
		return generation;
	}

	constexpr size_t kMaterialMutationJournalCapacity = 4096u;

	struct MaterialMutationJournalEntry
	{
		std::atomic<uint64_t> epoch { 0u };
		std::atomic<uint64_t> instanceId { 0u };
		std::atomic<const NLS::Render::Material*> material { nullptr };
	};

	std::array<MaterialMutationJournalEntry, kMaterialMutationJournalCapacity>& MaterialMutationJournal()
	{
		static std::array<MaterialMutationJournalEntry, kMaterialMutationJournalCapacity> journal;
		return journal;
	}

	void TouchMaterialMutationEpoch(NLS::Render::Material* material)
	{
		const auto epoch = MaterialMutationEpoch().fetch_add(1u, std::memory_order_relaxed) + 1u;
		auto& entry = MaterialMutationJournal()[epoch % kMaterialMutationJournalCapacity];
		entry.material.store(material, std::memory_order_relaxed);
		entry.instanceId.store(material != nullptr ? material->GetInstanceId() : 0u, std::memory_order_relaxed);
		entry.epoch.store(epoch, std::memory_order_release);
	}

	std::mutex& LiveMaterialRegistryMutex()
	{
		static std::mutex mutex;
		return mutex;
	}

	NLS::Set<NLS::Render::Material*, NLS::Base::AllocationCategory::Rendering>& LiveMaterialRegistry()
	{
		static NLS::Set<NLS::Render::Material*, NLS::Base::AllocationCategory::Rendering> materials;
		return materials;
	}

	void RegisterLiveMaterial(NLS::Render::Material* material)
	{
		if (material == nullptr)
			return;

		std::lock_guard lock(LiveMaterialRegistryMutex());
		LiveMaterialRegistry().insert(material);
		MaterialLiveRegistryGeneration().fetch_add(1u, std::memory_order_relaxed);
	}

	void UnregisterLiveMaterial(NLS::Render::Material* material)
	{
		if (material == nullptr)
			return;

		std::lock_guard lock(LiveMaterialRegistryMutex());
		LiveMaterialRegistry().erase(material);
		MaterialLiveRegistryGeneration().fetch_add(1u, std::memory_order_relaxed);
	}

	NLS::Render::SamplerDesc BuildDefaultSamplerDesc(const std::string& bindingName)
	{
		auto toLower = bindingName;
		std::transform(toLower.begin(), toLower.end(), toLower.begin(), [](unsigned char value)
		{
			return static_cast<char>(std::tolower(value));
		});

		NLS::Render::SamplerDesc desc{};
		desc.minFilter = toLower.find("point") != std::string::npos
			? NLS::Render::TextureFilter::Nearest
			: NLS::Render::TextureFilter::Linear;
		desc.magFilter = desc.minFilter;

		const auto wrapMode = toLower.find("clamp") != std::string::npos
			? NLS::Render::TextureWrap::ClampToEdge
			: NLS::Render::TextureWrap::Repeat;
		desc.wrapU = wrapMode;
		desc.wrapV = wrapMode;
		desc.wrapW = wrapMode;
		return desc;
	}

	std::shared_ptr<NLS::Render::RHIDevice> TryGetLocatedExplicitDevice()
	{
		auto* driver = NLS::Render::TryGetLocatedDriver();
		return driver != nullptr
			? NLS::Render::DriverRendererAccess::GetExplicitDevice(*driver)
			: nullptr;
	}

	NLS::Render::NativeBackendType ResolveDeviceBackend(
		const std::shared_ptr<NLS::Render::RHIDevice>& device)
	{
		if (device == nullptr || device->GetAdapter() == nullptr)
			return NLS::Render::NativeBackendType::None;
		return device->GetAdapter()->GetBackendType();
	}

	NLS::Render::Texture2D* CreateDefaultWhiteTexture2D()
	{
		NLS::Render::TextureArtifactData artifact;
		artifact.width = 1u;
		artifact.height = 1u;
		artifact.format = NLS::Render::TextureFormat::RGBA8;
		artifact.colorSpace = NLS::Render::TextureArtifactColorSpace::Linear;
		artifact.mips.push_back({
			0u,
			1u,
			1u,
			NLS::Render::CalculateTextureRowPitch(NLS::Render::TextureFormat::RGBA8, 1u),
			NLS::Render::CalculateTextureSlicePitch(NLS::Render::TextureFormat::RGBA8, 1u, 1u, 1u),
			std::vector<uint8_t> {255u, 255u, 255u, 255u}
		});

		auto* created = NLS::Render::TextureLoader::CreateFromArtifact(
			artifact,
			NLS::Render::ETextureFilteringMode::NEAREST,
			NLS::Render::ETextureFilteringMode::NEAREST,
			false);
		if (created != nullptr)
			created->path = ":Generated/DefaultWhiteTexture";
		return created;
	}

	template<typename TextureType>
	struct DefaultMaterialTextureCache
	{
		TextureType* texture = nullptr;
		uint64_t deviceIdentity = 0u;
		NLS::Render::NativeBackendType backend = NLS::Render::NativeBackendType::None;
	};

	template<typename TextureType>
	DefaultMaterialTextureCache<TextureType>& GetDefaultMaterialTextureCache()
	{
		// GPU-unsafe shutdown must preserve these resources instead of destroying
		// them during static teardown. The driver releases them after fence drain.
		static DefaultMaterialTextureCache<TextureType> cache;
		return cache;
	}

	NLS::Render::Texture2D* GetDefaultWhiteTexture2D()
	{
		auto& cache = GetDefaultMaterialTextureCache<NLS::Render::Texture2D>();

		const auto device = TryGetLocatedExplicitDevice();
		const auto deviceIdentity = device != nullptr ? device->GetCacheIdentity() : 0u;
		const auto backend = ResolveDeviceBackend(device);
		const bool needsRefresh =
			cache.texture == nullptr ||
			cache.deviceIdentity != deviceIdentity ||
			cache.backend != backend ||
			(device != nullptr && cache.texture->GetTextureHandle() == nullptr) ||
			(device == nullptr && cache.texture->GetTextureHandle() != nullptr);
		if (needsRefresh)
		{
			NLS::Render::TextureLoader::Destroy(cache.texture);
			cache.texture = CreateDefaultWhiteTexture2D();
			cache.deviceIdentity = cache.texture != nullptr ? deviceIdentity : 0u;
			cache.backend = cache.texture != nullptr ? backend : NLS::Render::NativeBackendType::None;
		}
		return cache.texture;
	}

	NLS::Render::TextureCube* CreateDefaultWhiteTextureCube()
	{
		auto* cubeMap = new NLS::Render::TextureCube();
		std::vector<uint8_t> whitePixel(4, 255);
		std::vector<NLS::Image> images;
		images.reserve(6);
		for (int i = 0; i < 6; ++i)
		{
			images.emplace_back(1, 1, 4);
			images.back().SetData(whitePixel.data());
		}
		std::vector<const NLS::Image*> imagePtrs;
		imagePtrs.reserve(6);
		for (auto& img : images)
			imagePtrs.push_back(&img);
		if (!cubeMap->SetTextureResource(imagePtrs))
		{
			delete cubeMap;
			return nullptr;
		}
		return cubeMap;
	}

	NLS::Render::TextureCube* GetDefaultWhiteTextureCube()
	{
		auto& cache = GetDefaultMaterialTextureCache<NLS::Render::TextureCube>();

		const auto device = TryGetLocatedExplicitDevice();
		const auto deviceIdentity = device != nullptr ? device->GetCacheIdentity() : 0u;
		const auto backend = ResolveDeviceBackend(device);
		const bool needsRefresh =
			cache.texture == nullptr ||
			cache.deviceIdentity != deviceIdentity ||
			cache.backend != backend ||
			(device != nullptr && cache.texture->GetTextureHandle() == nullptr) ||
			(device == nullptr && cache.texture->GetTextureHandle() != nullptr);
		if (needsRefresh)
		{
			delete cache.texture;
			cache.texture = CreateDefaultWhiteTextureCube();
			cache.deviceIdentity = cache.texture != nullptr ? deviceIdentity : 0u;
			cache.backend = cache.texture != nullptr ? backend : NLS::Render::NativeBackendType::None;
		}
		return cache.texture;
	}

	std::any CreateDefaultMaterialValue(UniformType type)
	{
		switch (type)
		{
		case UniformType::UNIFORM_BOOL: return std::make_any<bool>(false);
		case UniformType::UNIFORM_INT: return std::make_any<int>(0);
		case UniformType::UNIFORM_FLOAT: return std::make_any<float>(0.0f);
		case UniformType::UNIFORM_FLOAT_VEC2: return std::make_any<NLS::Maths::Vector2>(NLS::Maths::Vector2::Zero);
		case UniformType::UNIFORM_FLOAT_VEC3: return std::make_any<NLS::Maths::Vector3>(NLS::Maths::Vector3::Zero);
		case UniformType::UNIFORM_FLOAT_VEC4: return std::make_any<NLS::Maths::Vector4>(NLS::Maths::Vector4::Zero);
		case UniformType::UNIFORM_FLOAT_MAT4: return std::make_any<NLS::Maths::Matrix4>(NLS::Maths::Matrix4::Identity);
		case UniformType::UNIFORM_SAMPLER_2D: return std::make_any<NLS::Render::Texture2D*>(nullptr);
		case UniformType::UNIFORM_SAMPLER_CUBE: return std::make_any<NLS::Render::TextureCube*>(nullptr);
		default: return {};
		}
	}

	bool ShouldExposeToMaterial(const NLS::Render::ShaderPropertyDesc& property)
	{
		return property.bindingSpace == NLS::Render::BindingPointMap::kMaterialBindingSpace &&
			(property.kind == ShaderResourceKind::Value ||
			 property.kind == ShaderResourceKind::SampledTexture ||
			 property.kind == ShaderResourceKind::Sampler);
	}

	bool IsMaterialTextureBindingName(const std::string& name)
	{
		return name.size() >= 3u && name.rfind("Map") == name.size() - 3u;
	}

	std::string NormalizeShaderLabSourceIdentity(std::string sourcePath)
	{
		std::replace(sourcePath.begin(), sourcePath.end(), '\\', '/');
		return std::filesystem::path(sourcePath).lexically_normal().generic_string();
	}

	bool ShaderLabSourceIdentityMatches(const std::string& lhs, const std::string& rhs)
	{
		const auto normalizedLhs = NormalizeShaderLabSourceIdentity(lhs);
		const auto normalizedRhs = NormalizeShaderLabSourceIdentity(rhs);
		if (normalizedLhs == normalizedRhs)
			return true;

		// Engine shaders load through a physical engine-assets path such as
		// "../App/Win64_Debug_Runtime_Shared/Assets/...", while materials record
		// the logical "Assets/..." path. Bridge only that physical/logical pair
		// so unrelated paths containing an "Assets" segment never alias.
		const auto isLogical = [](const std::string& path)
		{
			return path.rfind("Assets/", 0u) == 0u;
		};
		const auto physicalSuffix = [](const std::string& path) -> std::string
		{
			const auto marker = path.find("/Assets/");
			return marker == std::string::npos ? std::string {} : path.substr(marker + 1u);
		};
		if (isLogical(normalizedLhs) && !isLogical(normalizedRhs))
			return normalizedLhs == physicalSuffix(normalizedRhs);
		if (isLogical(normalizedRhs) && !isLogical(normalizedLhs))
			return normalizedRhs == physicalSuffix(normalizedLhs);
		return false;
	}

    std::shared_ptr<const NLS::Render::ShaderReflection> SelectMaterialReflection(
        const NLS::Render::Shader* shader, uint64_t keywords,
        const std::shared_ptr<NLS::Render::RHIDevice>& requestedDevice = {})
    {
        if (!shader) return {};
        const auto device = requestedDevice ? requestedDevice : TryGetLocatedExplicitDevice();
        using Target = NLS::Render::ShaderTargetPlatform;
        auto target = Target::DXIL;
        if (device)
        {
            switch (device->GetNativeDeviceInfo().backend)
            {
            case NLS::Render::NativeBackendType::Vulkan:
            case NLS::Render::NativeBackendType::Metal: target = Target::SPIRV; break;
            case NLS::Render::NativeBackendType::OpenGL: target = Target::GLSL; break;
            default: break;
            }
        }
        return shader->GetReflectionSnapshot(target, keywords);
    }

	NLS::Render::ResourceBindingLayout BuildMaterialBindingLayoutForShader(
		const NLS::Render::Shader* shader,
        std::shared_ptr<const NLS::Render::ShaderReflection> reflection = {})
	{
		NLS::Render::ResourceBindingLayout layout;
		if (shader == nullptr)
			return layout;

		if (!reflection) reflection = shader->GetReflectionSnapshot();
		for (const auto& constantBuffer : reflection->constantBuffers)
		{
			if (constantBuffer.bindingSpace != NLS::Render::BindingPointMap::kMaterialBindingSpace)
				continue;

			layout.bindings.push_back({
				constantBuffer.name,
				NLS::Render::ShaderResourceKind::UniformBuffer,
				NLS::Render::UniformType::UNIFORM_FLOAT,
				constantBuffer.bindingSpace,
				constantBuffer.bindingIndex
			});
		}

		for (const auto& property : reflection->properties)
		{
			if (!ShouldExposeToMaterial(property) ||
				(property.kind != NLS::Render::ShaderResourceKind::SampledTexture &&
				 property.kind != NLS::Render::ShaderResourceKind::Sampler))
			{
				continue;
			}

			layout.bindings.push_back({
				property.name,
				property.kind,
				property.type,
				property.bindingSpace,
				property.bindingIndex
			});
		}

		return layout;
	}

	void FillMissingMaterialDefaultsFromShader(
		NLS::Render::MaterialParameterBlock& parameterBlock,
		const NLS::Render::Shader* shader)
	{
		if (shader == nullptr)
			return;

        for (const auto& parameter : shader->GetMaterialParameterSchema()->parameters)
            if (!parameterBlock.Contains(parameter.name))
                if (const auto info = shader->GetUniformInfo(parameter.name))
                    parameterBlock.Set(parameter.name, info->defaultValue);

		const auto reflection = shader->GetReflectionSnapshot();
		for (const auto& property : reflection->properties)
		{
			if (!ShouldExposeToMaterial(property) || parameterBlock.Contains(property.name))
				continue;

			if (const auto uniformInfo = shader->GetUniformInfo(property.name); uniformInfo.has_value())
			{
				parameterBlock.Set(property.name, uniformInfo->defaultValue);
				continue;
			}

			if (const auto defaultValue = CreateDefaultMaterialValue(property.type); defaultValue.has_value())
				parameterBlock.Set(property.name, defaultValue);
		}
	}

	size_t ResolveRenderTargetCount(const NLS::Render::RHIGraphicsPipelineDesc& desc)
	{
		return std::max<size_t>(1u, desc.renderTargetLayout.colorFormats.size());
	}

	NLS::Render::RHIRenderTargetBlendStateDesc MakeNoWriteRenderTargetBlendState()
	{
		NLS::Render::RHIRenderTargetBlendStateDesc target;
		target.blendEnable = false;
		target.colorWriteMask = NLS::Render::RHIColorWriteMask::None;
		return target;
	}

	void NormalizeRenderTargetBlendStateCount(
		NLS::Render::RHIGraphicsPipelineDesc& desc,
		const NLS::Render::RHIRenderTargetBlendStateDesc& fillTarget)
	{
		const auto renderTargetCount = ResolveRenderTargetCount(desc);
		if (desc.blendState.renderTargets.size() > renderTargetCount)
		{
			desc.blendState.renderTargets.resize(renderTargetCount);
			return;
		}

		while (desc.blendState.renderTargets.size() < renderTargetCount)
			desc.blendState.renderTargets.push_back(fillTarget);
	}

	void ApplyPipelineStateOverrides(
		NLS::Render::RHIGraphicsPipelineDesc& desc,
		const NLS::Render::MaterialPipelineStateOverrides& overrides)
	{
		const auto colorFormats = overrides.GetColorFormats();
			if (overrides.HasColorFormatsOverride())
			{
				desc.renderTargetLayout.colorFormats.assign(
					colorFormats.begin(),
					colorFormats.end());
				if (!overrides.HasColorSpacesOverride())
					desc.renderTargetLayout.colorSpaces.clear();
			const auto templateTarget = desc.blendState.renderTargets.empty()
				? NLS::Render::RHIRenderTargetBlendStateDesc{}
				: desc.blendState.renderTargets.front();
				desc.blendState.renderTargets.assign(ResolveRenderTargetCount(desc), templateTarget);
			}
			const auto colorSpaces = overrides.GetColorSpaces();
			if (overrides.HasColorSpacesOverride())
			{
				desc.renderTargetLayout.colorSpaces.assign(
					colorSpaces.begin(),
					colorSpaces.end());
			}
		if (overrides.colorWrite.has_value())
		{
			desc.blendState.colorWrite = *overrides.colorWrite;
			const auto writeMask = *overrides.colorWrite
				? NLS::Render::RHIColorWriteMask::All
				: NLS::Render::RHIColorWriteMask::None;
			if (desc.blendState.renderTargets.empty())
				desc.blendState.renderTargets.resize(ResolveRenderTargetCount(desc));
			for (auto& target : desc.blendState.renderTargets)
				target.colorWriteMask = writeMask;
		}
		if (overrides.blending.has_value())
		{
			desc.blendState.enabled = *overrides.blending;
			if (desc.blendState.renderTargets.empty())
				desc.blendState.renderTargets.resize(ResolveRenderTargetCount(desc));
			for (auto& target : desc.blendState.renderTargets)
				target.blendEnable = *overrides.blending;
		}
		if (overrides.HasRenderTargetBlendStatesOverride())
		{
			const auto renderTargetBlendStates = overrides.GetRenderTargetBlendStates();
			desc.blendState.independentBlendEnable = true;
			desc.blendState.renderTargets.assign(
				renderTargetBlendStates.begin(),
				renderTargetBlendStates.end());
			NormalizeRenderTargetBlendStateCount(desc, MakeNoWriteRenderTargetBlendState());
			desc.blendState.enabled = std::any_of(
				desc.blendState.renderTargets.begin(),
				desc.blendState.renderTargets.end(),
				[](const NLS::Render::RHIRenderTargetBlendStateDesc& target)
				{
					return target.blendEnable;
				});
			desc.blendState.colorWrite = std::any_of(
				desc.blendState.renderTargets.begin(),
				desc.blendState.renderTargets.end(),
				[](const NLS::Render::RHIRenderTargetBlendStateDesc& target)
				{
					return target.colorWriteMask != NLS::Render::RHIColorWriteMask::None;
				});
		}
		if (overrides.alphaToCoverage.has_value())
			desc.blendState.alphaToCoverageEnable = *overrides.alphaToCoverage;
		if (overrides.independentBlend.has_value())
			desc.blendState.independentBlendEnable = *overrides.independentBlend;
		if (overrides.depthWrite.has_value())
			desc.depthStencilState.depthWrite = *overrides.depthWrite;
		if (overrides.depthTest.has_value())
			desc.depthStencilState.depthTest = *overrides.depthTest;
		if (overrides.depthCompare.has_value())
			desc.depthStencilState.depthCompare = *overrides.depthCompare;
		if (overrides.stencilTest.has_value())
			desc.depthStencilState.stencilTest = *overrides.stencilTest;
		if (overrides.stencilWriteMask.has_value())
			desc.depthStencilState.stencilWriteMask = *overrides.stencilWriteMask;
        if(overrides.stencilReadMask)desc.depthStencilState.stencilReadMask=*overrides.stencilReadMask;
        if(overrides.stencilReference)desc.depthStencilState.stencilReference=*overrides.stencilReference;
        if(overrides.stencilCompare)desc.depthStencilState.stencilCompare=*overrides.stencilCompare;
        if(overrides.stencilPassOp)desc.depthStencilState.stencilPassOp=*overrides.stencilPassOp;
		if (overrides.hasDepthAttachment.has_value())
			desc.renderTargetLayout.hasDepth = *overrides.hasDepthAttachment;
		if (overrides.depthFormat.has_value())
			desc.renderTargetLayout.depthFormat = *overrides.depthFormat;
		if (overrides.sampleCount.has_value())
			desc.renderTargetLayout.sampleCount = std::max(1u, *overrides.sampleCount);
		if (overrides.culling.has_value())
			desc.rasterState.cullEnabled = *overrides.culling;
		if (overrides.cullFace.has_value())
			desc.rasterState.cullFace = *overrides.cullFace;
		if (overrides.wireframe.has_value())
			desc.rasterState.wireframe = *overrides.wireframe;
	}

    bool ShouldLogMaterialBindingDiagnostics()
    {
        return NLS::Render::GetThreadDiagnosticsSettings().logMaterialBindings;
    }

    NLS::Render::NativeBackendType ResolveDeviceBackendType(
        const std::shared_ptr<NLS::Render::RHIDevice>& device)
    {
        if (device == nullptr)
            return NLS::Render::NativeBackendType::None;

        const auto& adapter = device->GetAdapter();
        return adapter != nullptr
            ? adapter->GetBackendType()
            : NLS::Render::NativeBackendType::None;
    }

    uint64_t ResolveDeviceCacheIdentity(
        const std::shared_ptr<NLS::Render::RHIDevice>& device)
    {
        return device != nullptr ? device->GetCacheIdentity() : 0u;
    }

	template<typename T>
	void CopyValueBytes(uint8_t* destination, uint32_t destinationSize, const T& value)
	{
		const auto bytesToCopy = std::min<uint32_t>(destinationSize, static_cast<uint32_t>(sizeof(T)));
		std::memcpy(destination, &value, bytesToCopy);
	}

	bool CopyParameterValueToBuffer(const std::any& value, UniformType type, uint8_t* destination, uint32_t destinationSize)
	{
		switch (type)
		{
		case UniformType::UNIFORM_BOOL:
		case UniformType::UNIFORM_INT:
		{
			int32_t encodedValue = 0;
			if (value.type() == typeid(bool))
				encodedValue = std::any_cast<bool>(value) ? 1 : 0;
			else if (value.type() == typeid(int))
				encodedValue = std::any_cast<int>(value);
			else
				return false;

			CopyValueBytes(destination, destinationSize, encodedValue);
			return true;
		}
		case UniformType::UNIFORM_FLOAT:
			if (value.type() == typeid(float))
			{
				CopyValueBytes(destination, destinationSize, std::any_cast<float>(value));
				return true;
			}
			return false;
		case UniformType::UNIFORM_FLOAT_VEC2:
			if (value.type() == typeid(NLS::Maths::Vector2))
			{
				CopyValueBytes(destination, destinationSize, std::any_cast<NLS::Maths::Vector2>(value));
				return true;
			}
			return false;
		case UniformType::UNIFORM_FLOAT_VEC3:
			if (value.type() == typeid(NLS::Maths::Vector3))
			{
				CopyValueBytes(destination, destinationSize, std::any_cast<NLS::Maths::Vector3>(value));
				return true;
			}
			return false;
		case UniformType::UNIFORM_FLOAT_VEC4:
			if (value.type() == typeid(NLS::Maths::Vector4))
			{
				CopyValueBytes(destination, destinationSize, std::any_cast<NLS::Maths::Vector4>(value));
				return true;
			}
			return false;
		case UniformType::UNIFORM_FLOAT_MAT4:
			if (value.type() == typeid(NLS::Maths::Matrix4))
			{
				CopyValueBytes(destination, destinationSize, std::any_cast<NLS::Maths::Matrix4>(value));
				return true;
			}
			return false;
		default:
			return false;
		}
	}

	struct MaterialConstantBufferBuildResult
	{
		std::vector<uint8_t> data;
		std::vector<NLS::Render::MaterialBindingDiagnostic> diagnostics;
		bool success = true;
	};

	MaterialConstantBufferBuildResult BuildMaterialConstantBufferData(
		const NLS::Render::ShaderConstantBufferDesc& constantBuffer,
		const NLS::Render::MaterialParameterBlock& parameterBlock)
	{
		MaterialConstantBufferBuildResult result;
		result.data.resize(constantBuffer.byteSize, 0u);

		auto addError = [&result, &constantBuffer](const std::string& memberName, std::string message)
		{
			result.success = false;
			result.diagnostics.push_back({
				NLS::Render::MaterialBindingDiagnosticSeverity::Error,
				constantBuffer.name,
				std::move(message)
			});
			if (!memberName.empty() &&
				result.diagnostics.back().message.find(memberName) == std::string::npos)
			{
				result.diagnostics.back().message += " Member: \"" + memberName + "\".";
			}
		};

		for (const auto& member : constantBuffer.members)
		{
            if (member.arraySize != 1)
            {
                addError(member.name, "Material constant arrays require reflected array strides and an array encoder.");
                continue;
            }
			if (member.byteOffset > result.data.size() ||
				member.byteSize > result.data.size() - member.byteOffset)
			{
				addError(
					member.name,
					"Material constant buffer \"" + constantBuffer.name +
					"\" member \"" + member.name +
					"\" is outside the reflected buffer size.");
				continue;
			}

			const auto* parameter = parameterBlock.TryGet(member.name);
			if (parameter == nullptr)
			{
				addError(
					member.name,
					"Material constant buffer \"" + constantBuffer.name +
					"\" is missing value for member \"" + member.name + "\".");
				continue;
			}

			if (!CopyParameterValueToBuffer(
				*parameter,
				member.type,
				result.data.data() + member.byteOffset,
				member.byteSize))
			{
				addError(
					member.name,
					"Material constant buffer \"" + constantBuffer.name +
					"\" cannot copy value for member \"" + member.name +
					"\" because the material parameter type does not match reflection.");
			}
		}

		return result;
	}

	NLS::Render::ShaderStageMask ToShaderStageMask(const NLS::Render::ShaderCompilationStage stage)
	{
		switch (stage)
		{
		case NLS::Render::ShaderCompilationStage::Vertex: return NLS::Render::ShaderStageMask::Vertex;
		case NLS::Render::ShaderCompilationStage::Compute: return NLS::Render::ShaderStageMask::Compute;
		case NLS::Render::ShaderCompilationStage::Pixel:
		default:
			return NLS::Render::ShaderStageMask::Fragment;
		}
	}

	NLS::Render::BindingType ToBindingType(const ShaderResourceKind kind)
	{
		switch (kind)
		{
		case ShaderResourceKind::UniformBuffer: return NLS::Render::BindingType::UniformBuffer;
		case ShaderResourceKind::StructuredBuffer: return NLS::Render::BindingType::StructuredBuffer;
		case ShaderResourceKind::StorageBuffer: return NLS::Render::BindingType::StorageBuffer;
		case ShaderResourceKind::SampledTexture: return NLS::Render::BindingType::Texture;
		case ShaderResourceKind::Sampler:
		default:
			return NLS::Render::BindingType::Sampler;
		}
	}

	void UpsertBindingLayoutEntry(
		NLS::Render::RHIBindingLayoutDesc& layoutDesc,
		const std::string& name,
		const NLS::Render::BindingType bindingType,
		const uint32_t setIndex,
		const uint32_t bindingIndex,
		const uint32_t count,
		const NLS::Render::ShaderStageMask stageMask,
		const uint32_t elementStride = 0u)
	{
		auto existingEntry = std::find_if(
			layoutDesc.entries.begin(),
			layoutDesc.entries.end(),
			[&](const NLS::Render::RHIBindingLayoutEntry& candidate)
			{
				return candidate.set == setIndex &&
					candidate.binding == bindingIndex &&
					candidate.type == bindingType;
			});
		if (existingEntry != layoutDesc.entries.end())
		{
			existingEntry->stageMask = existingEntry->stageMask | stageMask;
			existingEntry->count = std::max(existingEntry->count, count);
			existingEntry->elementStride = std::max(existingEntry->elementStride, elementStride);
			if (existingEntry->name.empty())
				existingEntry->name = name;
			return;
		}

		NLS::Render::RHIBindingLayoutEntry entry;
		entry.name = name;
		entry.type = bindingType;
		entry.set = setIndex;
		entry.binding = bindingIndex;
		entry.count = std::max(1u, count);
		entry.stageMask = stageMask;
		entry.elementStride = elementStride;
		layoutDesc.entries.push_back(std::move(entry));
	}

	uint32_t ResolveResourceElementStride(
		const NLS::Render::BindingType bindingType,
		const uint32_t reflectedByteSize)
	{
		if (bindingType != NLS::Render::BindingType::StructuredBuffer &&
			bindingType != NLS::Render::BindingType::StorageBuffer)
		{
			return 0u;
		}

		return reflectedByteSize != 0u ? reflectedByteSize : sizeof(uint32_t);
	}

	std::vector<NLS::Render::RHIBindingLayoutDesc> BuildExplicitBindingLayoutDescs(
		const NLS::Render::Shader& shader,
		std::string_view debugNamePrefix,
        std::shared_ptr<const NLS::Render::ShaderReflection> reflection = {})
	{
		// The C++ ShaderParameterStruct declarations are the authoritative layout, matching how UE
		// treats BEGIN_SHADER_PARAMETER_STRUCT: permutations change code, never the binding layout.
		//
		// The previous condition only honoured them when the shader had NO variant reflections. A
		// shader with variants therefore fell back to HLSL reflection, and DXC strips resources a
		// given permutation does not read -- so the same pass produced a different layout per
		// variant. DeferredLighting hit exactly that: its SPIRV permutation reads only
		// u_ForwardLocalLightBuffer, so the pass set got 2 entries while LightGridGraphicsParameters
		// (the C++ declaration) provides 3 structured buffers plus the uniform, i.e. 4. The bind was
		// refused and the draws failed.
		//
		// Now the declarations win whenever they exist, and reflection only fills in what the
		// declarations do not describe. That keeps one stable layout across permutations, which is
		// what lets a single pass binding set serve them all.
		if (shader.HasParameterStructs())
		{
			auto declared = NLS::Render::BuildBindingLayoutDescsFromShaderParameters(
				shader.GetParameterStructs(),
				debugNamePrefix);

			if (!reflection) reflection = shader.GetReflectionSnapshot();
			if (reflection != nullptr)
			{
				// Reflection may still contribute sets the declarations omit (for example a
				// generated set that has no parameter struct). Only merge sets that are missing or
				// empty on the declared side, so a declared set is never overwritten by a stripped
				// per-variant view. An empty declared set stays a canonical empty slot: it must not
				// silently absorb bindings the permutation does not declare, because binding a set
				// with descriptors to an empty layout is illegal in Vulkan.
				const auto reflected = NLS::Render::BuildExplicitBindingLayoutDescsBySet(
					*reflection,
					debugNamePrefix);
				if (declared.size() < reflected.size())
					declared.resize(reflected.size());
				for (size_t setIndex = 0u; setIndex < reflected.size(); ++setIndex)
				{
					if (setIndex >= declared.size())
						continue;
					if (declared[setIndex].entries.empty() && !reflected[setIndex].entries.empty())
						declared[setIndex] = reflected[setIndex];
				}
			}
			return declared;
		}

        if (!reflection) reflection = shader.GetReflectionSnapshot();
		return NLS::Render::BuildExplicitBindingLayoutDescsBySet(
			*reflection,
			debugNamePrefix);
	}

}

namespace NLS::Render
{
    bool CaptureMaterialConstantBuffer(const ShaderConstantBufferDesc& layout, const MaterialParameterBlock& parameters,
        std::vector<uint8_t>& bytes, std::string& error)
    {
        auto captured = BuildMaterialConstantBufferData(layout,parameters);
        if (!captured.success)
        { error = captured.diagnostics.empty() ? "Material constant capture failed" : captured.diagnostics.front().message; return false; }
        bytes = std::move(captured.data); error.clear(); return true;
    }
	bool MaterialIdentitySuggestsDecal(
		const std::string_view displayName,
		const std::string_view sourceSubAsset)
	{
		const auto hasDecalToken = [](const std::string_view value)
		{
			constexpr std::string_view kDecal = "decal";
			const auto isAlpha = [](const char character)
			{
				return std::isalpha(static_cast<unsigned char>(character)) != 0;
			};
			const auto isLower = [](const char character)
			{
				return std::islower(static_cast<unsigned char>(character)) != 0;
			};
			const auto isUpper = [](const char character)
			{
				return std::isupper(static_cast<unsigned char>(character)) != 0;
			};
			const auto matchesDecalAt = [kDecal](const std::string_view candidate, const size_t position)
			{
				if (position + kDecal.size() > candidate.size())
					return false;
				for (size_t index = 0u; index < kDecal.size(); ++index)
				{
					const auto character = static_cast<unsigned char>(candidate[position + index]);
					if (static_cast<char>(std::tolower(character)) != kDecal[index])
						return false;
				}
				return true;
			};

			size_t searchFrom = 0u;
			while (searchFrom < value.size())
			{
				size_t position = std::string_view::npos;
				for (size_t index = searchFrom; index + kDecal.size() <= value.size(); ++index)
				{
					if (matchesDecalAt(value, index))
					{
						position = index;
						break;
					}
				}
				if (position == std::string_view::npos)
					break;

				const size_t after = position + kDecal.size();
				const bool beginsToken = position == 0u ||
					!isAlpha(value[position - 1u]) ||
					(isLower(value[position - 1u]) && isUpper(value[position])) ||
					(isUpper(value[position]) && position + 1u < value.size() && isLower(value[position + 1u]));
				const bool endsToken = after == value.size() ||
					!isAlpha(value[after]) ||
					(isLower(value[after - 1u]) && isUpper(value[after]));
				if (beginsToken && endsToken)
					return true;

				searchFrom = position + 1u;
			}
			return false;
		};

		return !displayName.empty()
			? hasDecalToken(displayName)
			: hasDecalToken(sourceSubAsset);
	}

	const char* MaterialSurfaceModeName(const MaterialSurfaceMode mode)
	{
		switch (mode)
		{
		case MaterialSurfaceMode::Transparent: return "Transparent";
		case MaterialSurfaceMode::Decal: return "Decal";
		case MaterialSurfaceMode::Opaque:
		default: return "Opaque";
		}
	}

	std::optional<MaterialSurfaceMode> ParseMaterialSurfaceMode(const std::string& value)
	{
		std::string lowered = value;
		std::transform(
			lowered.begin(),
			lowered.end(),
			lowered.begin(),
			[](const unsigned char character)
			{
				return static_cast<char>(std::tolower(character));
			});
		if (lowered == "opaque")
			return MaterialSurfaceMode::Opaque;
		if (lowered == "transparent" || lowered == "blend")
			return MaterialSurfaceMode::Transparent;
		if (lowered == "decal")
			return MaterialSurfaceMode::Decal;
		return std::nullopt;
	}

	size_t MaterialPipelineStateOverrides::GetHash() const
	{
		auto hashCombine = [](size_t& seed, const auto& value)
		{
			seed ^= std::hash<std::decay_t<decltype(value)>>{}(value) +
				0x9e3779b97f4a7c15ull +
				(seed << 6) +
				(seed >> 2);
		};

		auto hashOptionalBool = [&hashCombine](size_t& seed, const std::optional<bool>& value)
		{
			hashCombine(seed, value.has_value());
			if (value.has_value())
				hashCombine(seed, *value);
		};

		auto hashOptionalUInt = [&hashCombine](size_t& seed, const std::optional<uint32_t>& value)
		{
			hashCombine(seed, value.has_value());
			if (value.has_value())
				hashCombine(seed, *value);
		};

		auto hashRenderTarget = [&hashCombine](size_t& seed, const RHIRenderTargetBlendStateDesc& target)
		{
			hashCombine(seed, target.blendEnable);
			hashCombine(seed, static_cast<uint32_t>(target.srcColor));
			hashCombine(seed, static_cast<uint32_t>(target.dstColor));
			hashCombine(seed, static_cast<uint32_t>(target.colorOp));
			hashCombine(seed, static_cast<uint32_t>(target.srcAlpha));
			hashCombine(seed, static_cast<uint32_t>(target.dstAlpha));
			hashCombine(seed, static_cast<uint32_t>(target.alphaOp));
			hashCombine(seed, static_cast<uint32_t>(target.colorWriteMask));
		};

		size_t seed = 0u;
		hashOptionalBool(seed, depthWrite);
		hashOptionalBool(seed, colorWrite);
		hashOptionalBool(seed, blending);
		hashOptionalBool(seed, depthTest);
		hashOptionalBool(seed, hasDepthAttachment);
		hashOptionalBool(seed, culling);
		hashOptionalBool(seed, stencilTest);
		hashOptionalBool(seed, alphaToCoverage);
		hashOptionalBool(seed, independentBlend);
		hashOptionalBool(seed, wireframe);
		hashOptionalUInt(seed, stencilWriteMask);
        hashOptionalUInt(seed,stencilReadMask);hashOptionalUInt(seed,stencilReference);
        hashCombine(seed,stencilCompare.has_value());if(stencilCompare)hashCombine(seed,static_cast<uint32_t>(*stencilCompare));
        hashCombine(seed,stencilPassOp.has_value());if(stencilPassOp)hashCombine(seed,static_cast<uint32_t>(*stencilPassOp));
		hashOptionalUInt(seed, sampleCount);
		hashCombine(seed, depthCompare.has_value());
		if (depthCompare.has_value())
			hashCombine(seed, static_cast<uint32_t>(*depthCompare));
		hashCombine(seed, cullFace.has_value());
		if (cullFace.has_value())
			hashCombine(seed, static_cast<uint32_t>(*cullFace));
		hashCombine(seed, depthFormat.has_value());
		if (depthFormat.has_value())
			hashCombine(seed, static_cast<uint32_t>(*depthFormat));
			hashCombine(seed, HasColorFormatsOverride());
		const auto formats = GetColorFormats();
		hashCombine(seed, formats.size());
			for (const auto format : formats)
				hashCombine(seed, static_cast<uint32_t>(format));
			hashCombine(seed, HasColorSpacesOverride());
			const auto spaces = GetColorSpaces();
			hashCombine(seed, spaces.size());
			for (const auto space : spaces)
				hashCombine(seed, static_cast<uint32_t>(space));
		hashCombine(seed, HasRenderTargetBlendStatesOverride());
		const auto renderTargetBlendStates = GetRenderTargetBlendStates();
		hashCombine(seed, renderTargetBlendStates.size());
		for (const auto& target : renderTargetBlendStates)
			hashRenderTarget(seed, target);
		return seed;
	}

	MaterialPipelineStateOverrides BuildMaterialPipelineStateOverrides(
		const NLS::Render::ShaderLabPassState& state)
	{
		MaterialPipelineStateOverrides overrides;
		overrides.depthWrite = state.depthWrite;
		overrides.depthTest = state.depthCompare != EComparaisonAlgorithm::ALWAYS || state.depthWrite;
		overrides.depthCompare = state.depthCompare;
		const auto rasterState = NLS::Render::ToRhiRasterState(state.cullMode);
		overrides.culling = rasterState.cullEnabled;
		overrides.cullFace = rasterState.cullFace;
		overrides.blending = state.blend.enabled;
		overrides.colorWrite = state.blend.colorWrite;
		overrides.alphaToCoverage = state.blend.alphaToCoverageEnable;
		overrides.independentBlend = state.blend.independentBlendEnable;
		if (!state.blend.renderTargets.empty())
			overrides.SetRenderTargetBlendStates(state.blend.renderTargets);
		return overrides;
	}

	struct Material::MaterialRuntimeState
	{
		struct MaterialConstantBufferState
		{
			std::unique_ptr<NLS::Render::UniformBuffer> buffer;
			uint32_t size = 0;
		};

		MaterialResourceSet bindingSet;
		std::map<std::string, MaterialConstantBufferState> materialConstantBuffers;
		std::shared_ptr<RHIBindingLayout> explicitBindingLayout;
		std::shared_ptr<RHIBindingSet> explicitBindingSet;
		std::shared_ptr<RHIPipelineLayout> explicitPipelineLayout;
		std::unordered_map<ExplicitShaderCacheKey, std::shared_ptr<RHIBindingLayout>, ExplicitShaderCacheKeyHash>
			explicitBindingLayoutsByShaderKey;
		std::unordered_map<ExplicitShaderCacheKey, std::shared_ptr<RHIBindingSet>, ExplicitShaderCacheKeyHash>
			explicitBindingSetsByShaderKey;
		std::unordered_map<ExplicitShaderCacheKey, std::shared_ptr<RHIPipelineLayout>, ExplicitShaderCacheKeyHash>
			explicitPipelineLayoutsByShaderKey;
		std::unordered_map<uint64_t, std::pair<uint64_t, bool>> passDescriptorSetRequirementsByShader;
		std::vector<MaterialBindingDiagnostic> explicitBindingDiagnostics;
		std::vector<IndexedObjectDataBindingDiagnosticSource> indexedObjectDataBindingDiagnosticSources;
		std::vector<MaterialBindingDiagnostic> materialConstantBufferDiagnostics;
        uint64_t explicitBindingLayoutDeviceIdentity = 0u;
        uint64_t explicitBindingSetDeviceIdentity = 0u;
        uint64_t explicitPipelineLayoutDeviceIdentity = 0u;
		NativeBackendType explicitBindingLayoutBackend = NativeBackendType::None;
		NativeBackendType explicitBindingSetBackend = NativeBackendType::None;
		NativeBackendType explicitPipelineLayoutBackend = NativeBackendType::None;
		uint64_t explicitBindingLayoutShaderInstanceId = 0u;
		uint64_t explicitBindingLayoutShaderGeneration = 0u;
        uint64_t explicitBindingLayoutKeywordHash = 0u;
		uint64_t explicitBindingSetShaderInstanceId = 0u;
		uint64_t explicitBindingSetShaderGeneration = 0u;
        uint64_t explicitBindingSetKeywordHash = 0u;
		uint64_t explicitPipelineLayoutShaderInstanceId = 0u;
		uint64_t explicitPipelineLayoutShaderGeneration = 0u;
        uint64_t explicitPipelineLayoutKeywordHash = 0u;
		uint64_t shaderGeneration = 0u;
		uint64_t explicitBindingSetCreationCount = 0u;
		uint64_t explicitSnapshotBufferCreationCount = 0u;
#if defined(NLS_ENABLE_TEST_HOOKS)
		uint64_t indexedObjectDataShaderValidationCount = 0u;
#endif
        std::weak_ptr<Material> renderSnapshot;
        bool explicitBindingLayoutDirty = true;
		bool explicitBindingSetDirty = true;
	};

	void Material::ResetRuntimeState() const
	{
        std::lock_guard lock(m_runtimeMutex);
        auto& state = *m_runtimeState;
        state.renderSnapshot.reset();
        state.bindingSet.Clear();
		state.materialConstantBuffers.clear();
		state.explicitBindingLayout.reset();
		state.explicitBindingSet.reset();
		state.explicitPipelineLayout.reset();
		state.explicitBindingLayoutsByShaderKey.clear();
		state.explicitBindingSetsByShaderKey.clear();
		state.explicitPipelineLayoutsByShaderKey.clear();
		state.passDescriptorSetRequirementsByShader.clear();
		state.explicitBindingDiagnostics.clear();
		state.indexedObjectDataBindingDiagnosticSources.clear();
		state.materialConstantBufferDiagnostics.clear();
        state.explicitBindingLayoutDeviceIdentity = 0u;
        state.explicitBindingSetDeviceIdentity = 0u;
        state.explicitPipelineLayoutDeviceIdentity = 0u;
		state.explicitBindingLayoutBackend = NativeBackendType::None;
		state.explicitBindingSetBackend = NativeBackendType::None;
		state.explicitPipelineLayoutBackend = NativeBackendType::None;
		state.explicitBindingLayoutShaderInstanceId = 0u;
		state.explicitBindingLayoutShaderGeneration = 0u;
		state.explicitBindingSetShaderInstanceId = 0u;
		state.explicitBindingSetShaderGeneration = 0u;
		state.explicitPipelineLayoutShaderInstanceId = 0u;
		state.explicitPipelineLayoutShaderGeneration = 0u;
		state.shaderGeneration = m_shader != nullptr ? m_shader->GetGeneration() : 0u;
		state.explicitBindingLayoutDirty = true;
		state.explicitBindingSetDirty = true;
	}

	void Material::ReleaseDefaultTexturesForDevice(const uint64_t deviceIdentity)
	{
		if (deviceIdentity == 0u)
			return;

		auto& texture2D = GetDefaultMaterialTextureCache<Texture2D>();
		if (texture2D.deviceIdentity == deviceIdentity)
		{
			NLS::Render::TextureLoader::Destroy(texture2D.texture);
			texture2D = {};
		}
		auto& textureCube = GetDefaultMaterialTextureCache<TextureCube>();
		if (textureCube.deviceIdentity == deviceIdentity)
		{
			delete textureCube.texture;
			textureCube = {};
		}
	}

	void Material::EnsureShaderGenerationCacheCurrent() const
	{
        std::lock_guard lock(m_runtimeMutex);
        auto& state = *m_runtimeState;
        const auto currentGeneration = m_shader != nullptr ? m_shader->GetGeneration() : 0u;
		if (state.shaderGeneration == currentGeneration)
			return;

		const auto bindingSetCreationCount = state.explicitBindingSetCreationCount;
		const auto snapshotBufferCreationCount = state.explicitSnapshotBufferCreationCount;
		auto* material = const_cast<Material*>(this);
		const auto previousParameters = material->m_parameterBlock.Data();
		const auto previousTextureResourcePaths = material->m_textureResourcePaths;
		const auto previousSamplerOverrides = material->m_samplerOverrides;

		material->FillUniform();
        m_runtimeState->explicitBindingSetCreationCount = bindingSetCreationCount;
        m_runtimeState->explicitSnapshotBufferCreationCount = snapshotBufferCreationCount;
        for (const auto& [name, value] : previousParameters)
		{
			if (material->m_parameterBlock.Contains(name))
				material->m_parameterBlock.Set(name, value);
		}
		material->m_textureResourcePaths = previousTextureResourcePaths;
		material->m_samplerOverrides = previousSamplerOverrides;
        // Record the generation before the rebuild: RebuildBindingSet re-enters this function,
        // and without the early-out that re-entry copies a parameter block the outer FillUniform
        // is still rewriting, which corrupted the map. ResetRuntimeState writes the same value,
        // so the nested pass only clears caches it is about to rebuild anyway.
        m_runtimeState->shaderGeneration = currentGeneration;
		material->RebuildBindingSet();
    }

	void Material::PruneStaleExplicitShaderGenerationEntries(
		const uint64_t shaderInstanceId,
		const uint64_t shaderGeneration) const
	{
		if (shaderInstanceId == 0u)
			return;

        auto& state = *m_runtimeState;
        const auto isStaleGeneration = [shaderInstanceId, shaderGeneration](const ExplicitShaderCacheKey& key)
		{
			return key.shaderInstanceId == shaderInstanceId &&
				key.shaderGeneration != shaderGeneration;
		};
		auto eraseStaleEntries = [&isStaleGeneration](auto& entries)
		{
			for (auto entry = entries.begin(); entry != entries.end();)
			{
				if (isStaleGeneration(entry->first))
					entry = entries.erase(entry);
				else
					++entry;
			}
		};

		if (state.explicitBindingSetShaderInstanceId == shaderInstanceId &&
			state.explicitBindingSetShaderGeneration != shaderGeneration)
		{
			state.explicitBindingSet.reset();
			state.explicitBindingSetDeviceIdentity = 0u;
			state.explicitBindingSetBackend = NativeBackendType::None;
			state.explicitBindingSetShaderInstanceId = 0u;
			state.explicitBindingSetShaderGeneration = 0u;
			state.explicitBindingSetDirty = true;
		}

		if (state.explicitPipelineLayoutShaderInstanceId == shaderInstanceId &&
			state.explicitPipelineLayoutShaderGeneration != shaderGeneration)
		{
			state.explicitPipelineLayout.reset();
			state.explicitPipelineLayoutDeviceIdentity = 0u;
			state.explicitPipelineLayoutBackend = NativeBackendType::None;
			state.explicitPipelineLayoutShaderInstanceId = 0u;
			state.explicitPipelineLayoutShaderGeneration = 0u;
		}
		if (state.explicitBindingLayoutShaderInstanceId == shaderInstanceId &&
			state.explicitBindingLayoutShaderGeneration != shaderGeneration)
		{
			state.explicitBindingLayout.reset();
			state.explicitBindingLayoutDeviceIdentity = 0u;
			state.explicitBindingLayoutBackend = NativeBackendType::None;
			state.explicitBindingLayoutShaderInstanceId = 0u;
			state.explicitBindingLayoutShaderGeneration = 0u;
			state.explicitBindingLayoutDirty = true;
		}

		eraseStaleEntries(state.explicitBindingSetsByShaderKey);
		eraseStaleEntries(state.explicitPipelineLayoutsByShaderKey);
		eraseStaleEntries(state.explicitBindingLayoutsByShaderKey);
		state.indexedObjectDataBindingDiagnosticSources.erase(
			std::remove_if(
				state.indexedObjectDataBindingDiagnosticSources.begin(),
				state.indexedObjectDataBindingDiagnosticSources.end(),
				[shaderInstanceId, shaderGeneration](const IndexedObjectDataBindingDiagnosticSource& source)
				{
					return source.shaderInstanceId == shaderInstanceId &&
						source.shaderGeneration != shaderGeneration;
				}),
			state.indexedObjectDataBindingDiagnosticSources.end());
		RefreshIndexedObjectDataBindingDiagnostics(
			state.explicitBindingDiagnostics,
			state.indexedObjectDataBindingDiagnosticSources);
	}

	void Material::InvalidateExplicitBindingSetCache() const
	{
        std::lock_guard lock(m_runtimeMutex);
        auto& state = *m_runtimeState;
        state.renderSnapshot.reset();
        ++m_bindingRevision;
		TouchMaterialMutationEpoch(const_cast<Material*>(this));
			// Parameter values change resources, not the shader's descriptor or root layout.
		state.explicitBindingSet.reset();
		state.explicitBindingSetsByShaderKey.clear();
			ClearNonIndexedObjectDataBindingDiagnostics(state.explicitBindingDiagnostics);
        state.explicitBindingSetDeviceIdentity = 0u;
		state.explicitBindingSetBackend = NativeBackendType::None;
		state.explicitBindingSetShaderInstanceId = 0u;
		state.explicitBindingSetShaderGeneration = 0u;
		state.explicitBindingSetDirty = true;
	}

    Material::Material(Shader* p_shader)
        : m_surfaceMode(MaterialSurfaceMode::Opaque)
        , m_instanceId(NextMaterialInstanceId())
        , m_runtimeState(std::make_unique<MaterialRuntimeState>())
    {
        if (p_shader != nullptr)
            SetShader(p_shader);
        RegisterLiveMaterial(this);
    }

	Material::~Material()
	{
		UnregisterLiveMaterial(this);
		TouchMaterialMutationEpoch(this);
	}

	void Material::TouchRenderStateRevision()
	{
        m_runtimeState->renderSnapshot.reset();
        ++m_renderStateRevision;
		if (m_renderStateRevision == 0u)
			m_renderStateRevision = 1u;
		TouchMaterialMutationEpoch(this);
	}

    void Material::CopyRuntimeFrom(const Material& source)
    {
        if (&source == this)
            return;
        std::scoped_lock lock(m_runtimeMutex, source.m_runtimeMutex);
        CopyInputsFrom(source);
        m_parameterBlock.MarkDirty();
        RebuildBindingLayout();
        TouchRenderStateRevision();
    }

    void Material::CopyInputsFrom(const Material& source)
    {
        m_shader = source.m_shader;
        m_shaderLabSourcePath = source.m_shaderLabSourcePath;
        m_shaderLabSourcePathExplicit = source.m_shaderLabSourcePathExplicit;
        m_shaderReferencePath = source.m_shaderReferencePath;
        m_shaderLabPassShadersByLightMode = source.m_shaderLabPassShadersByLightMode;
        m_parameterBlock = source.m_parameterBlock;
        m_assetData = source.m_assetData;
        m_assetBaseline = source.m_assetBaseline;
        m_ownedCubeTextures=source.m_ownedCubeTextures;
        m_ownedTextures2D=source.m_ownedTextures2D;
        m_textureResourcePaths = source.m_textureResourcePaths;
        m_samplerOverrides = source.m_samplerOverrides;
        m_externalBuffers = source.m_externalBuffers;
        m_shaderLabKeywords = source.m_shaderLabKeywords;
        m_blendable = source.m_blendable; m_surfaceMode = source.m_surfaceMode;
        m_backfaceCulling = source.m_backfaceCulling; m_frontfaceCulling = source.m_frontfaceCulling;
        m_depthTest = source.m_depthTest; m_depthWriting = source.m_depthWriting;
        m_colorWriting = source.m_colorWriting; m_gpuInstances = source.m_gpuInstances;
    }

    std::shared_ptr<Material> Material::CaptureRenderSnapshot() const
    {
        {
            std::lock_guard lock(m_runtimeMutex);
            if (auto current = m_runtimeState->renderSnapshot.lock())
                return current;
        }

        // Registration takes the live registry lock, which precedes the material lock during shader disposal.
        auto snapshot = std::make_shared<Material>();
        std::scoped_lock lock(m_runtimeMutex, snapshot->m_runtimeMutex);
        if (auto current = m_runtimeState->renderSnapshot.lock())
            return current;

        snapshot->CopyInputsFrom(*this);
        snapshot->path = path;
        snapshot->m_dynamicInstance = m_dynamicInstance;
        snapshot->m_renderStateRevision = m_renderStateRevision;
        snapshot->m_bindingRevision = m_bindingRevision;
        snapshot->m_bindingLayout = m_bindingLayout;
        snapshot->m_materialLayout = m_materialLayout;
        snapshot->m_runtimeState->shaderGeneration = m_runtimeState->shaderGeneration;
        m_runtimeState->renderSnapshot = snapshot;
        return snapshot;
    }

    std::unique_ptr<Material> Material::CreateDynamicCopy() const
    {
        auto material = std::make_unique<Material>();
        material->CopyRuntimeFrom(*this);
        material->m_dynamicInstance = true;
        return material;
    }

	void Material::SetShader(Shader* p_shader)
	{
        std::lock_guard lock(m_runtimeMutex);
        m_shader = p_shader;
		if (m_shader != nullptr && !m_shaderLabSourcePathExplicit && !m_shader->GetImportedArtifactSourcePath().empty())
			m_shaderLabSourcePath = m_shader->GetImportedArtifactSourcePath();
		if (m_shader == nullptr && !m_shaderLabSourcePathExplicit)
			m_shaderLabSourcePath.clear();
		if (m_shader == nullptr)
			m_shaderReferencePath.clear();
		TouchRenderStateRevision();
		ResetRuntimeState();

		if (m_shader)
			FillUniform();
		else
		{
			m_parameterBlock.Clear();
			m_textureResourcePaths.clear();
			m_samplerOverrides.clear();
			m_bindingLayout.bindings.clear();
		}
	}

	void Material::FillUniform()
	{
        std::lock_guard lock(m_runtimeMutex);
        TouchMaterialMutationEpoch(this);
		m_parameterBlock.Clear();
		m_textureResourcePaths.clear();
		m_samplerOverrides.clear();
		m_bindingLayout.bindings.clear();
		ResetRuntimeState();

		if (!m_shader)
			return;

		FillMissingMaterialDefaultsFromShader(m_parameterBlock, m_shader);

		RebuildBindingLayout();
		RebuildBindingSet();
	}

	std::optional<ShaderPropertyDesc> Material::FindMaterialProperty(const std::string& key) const
	{
		if (m_shader == nullptr)
			return std::nullopt;

		const auto reflection = m_shader->GetReflectionSnapshot();
		const auto& properties = reflection->properties;
		const auto found = std::find_if(
			properties.begin(),
			properties.end(),
			[&key](const ShaderPropertyDesc& property)
			{
				return property.name == key && ShouldExposeToMaterial(property);
			});
		return found != properties.end() ? std::optional<ShaderPropertyDesc>(*found) : std::nullopt;
	}

	bool Material::EnsureMaterialParameterExists(const std::string& key)
	{
		if (m_parameterBlock.Contains(key))
			return true;

		const auto property = FindMaterialProperty(key);
		if (!property.has_value())
			return false;

		if (const auto uniformInfo = m_shader->GetUniformInfo(property->name); uniformInfo.has_value())
			m_parameterBlock.Set(property->name, uniformInfo->defaultValue);
		else if (const auto defaultValue = CreateDefaultMaterialValue(property->type); defaultValue.has_value())
			m_parameterBlock.Set(property->name, defaultValue);
		else
			return false;

		InvalidateExplicitBindingSetCache();
		return true;
	}

	void Material::SyncParameterLayout()
	{
		FillUniform();
	}

	void Material::RebuildBindingLayout()
	{
        std::lock_guard lock(m_runtimeMutex);
        ResetRuntimeState();

		m_bindingLayout = BuildMaterialBindingLayoutForShader(m_shader);
		m_materialLayout.bindings = m_bindingLayout;
	}

	void Material::RebuildBindingSet() const
	{
        RebuildBindingSet(nullptr);
    }

	void Material::RebuildBindingSet(const Shader* effectiveShader, const std::shared_ptr<RHIDevice>& device) const
	{
        std::lock_guard lock(m_runtimeMutex);
        auto& state = *m_runtimeState;
        EnsureShaderGenerationCacheCurrent();
		state.materialConstantBufferDiagnostics.clear();
		const auto* shader = effectiveShader != nullptr ? effectiveShader : m_shader;
		FillMissingMaterialDefaultsFromShader(const_cast<Material*>(this)->m_parameterBlock, shader);
        const auto selectedReflection = SelectMaterialReflection(shader, m_shaderLabKeywords.Hash(), device);
        if (!selectedReflection) { state.bindingSet.Clear(); return; }
		const auto bindingLayout = BuildMaterialBindingLayoutForShader(shader, selectedReflection);
		state.bindingSet.SetLayout(bindingLayout);

		for (const auto& binding : bindingLayout.bindings)
		{
			if (binding.kind == ShaderResourceKind::Sampler)
			{
				const auto override = m_samplerOverrides.find(binding.name);
				state.bindingSet.SetSampler(
					binding.name,
					override != m_samplerOverrides.end()
						? override->second
						: BuildDefaultSamplerDesc(binding.name));
				continue;
			}

			const auto* parameter = m_parameterBlock.TryGet(binding.name);
			if (!parameter &&
				!(binding.type == UniformType::UNIFORM_SAMPLER_2D && IsMaterialTextureBindingName(binding.name)) &&
				binding.type != UniformType::UNIFORM_SAMPLER_CUBE)
				continue;

			switch (binding.type)
			{
			case UniformType::UNIFORM_SAMPLER_2D:
				if (parameter && parameter->type() == typeid(Texture2D*))
				{
					auto* texture = std::any_cast<Texture2D*>(*parameter);
					const auto resolvedTexture = texture != nullptr ? texture : GetDefaultWhiteTexture2D();
					state.bindingSet.SetTexture(
						binding.name,
						resolvedTexture != nullptr ? resolvedTexture->GetTextureHandle() : nullptr);
				}
				else if (IsMaterialTextureBindingName(binding.name))
				{
					auto* texture = GetDefaultWhiteTexture2D();
					state.bindingSet.SetTexture(
						binding.name,
						texture != nullptr ? texture->GetTextureHandle() : nullptr);
				}
				break;
			case UniformType::UNIFORM_SAMPLER_CUBE:
				if (parameter != nullptr && parameter->type() == typeid(TextureCube*))
				{
					const auto* texture = std::any_cast<TextureCube*>(*parameter);
					const auto* resolvedTexture = texture != nullptr ? texture : GetDefaultWhiteTextureCube();
					state.bindingSet.SetTexture(
						binding.name,
						resolvedTexture != nullptr ? resolvedTexture->GetTextureHandle() : nullptr);
				}
				else if (parameter == nullptr)
				{
					const auto* texture = GetDefaultWhiteTextureCube();
					state.bindingSet.SetTexture(
						binding.name,
						texture != nullptr ? texture->GetTextureHandle() : nullptr);
				}
				break;
			default:
				break;
			}
		}

		if (!shader)
			return;

		if (ShouldLogMaterialBindingDiagnostics() && shader->path.find("Skybox") != std::string::npos)
		{
			const auto reflection = shader->GetReflectionSnapshot();
			NLS_LOG_INFO("[SkyboxMaterial] Reflection constant buffer count = " + std::to_string(reflection->constantBuffers.size()));
			for (const auto& constantBuffer : reflection->constantBuffers)
			{
				NLS_LOG_INFO(
					"[SkyboxMaterial] CBuffer name=" + constantBuffer.name +
					" space=" + std::to_string(constantBuffer.bindingSpace) +
					" binding=" + std::to_string(constantBuffer.bindingIndex) +
					" size=" + std::to_string(constantBuffer.byteSize));
				if (constantBuffer.name == "MaterialConstants")
				{
					for (const auto& member : constantBuffer.members)
					{
						NLS_LOG_INFO(
							"[SkyboxMaterial]   member name=" + member.name +
							" type=" + std::to_string(static_cast<int>(member.type)) +
							" offset=" + std::to_string(member.byteOffset) +
							" size=" + std::to_string(member.byteSize));
					}
				}
			}

			if (const auto* useProceduralSky = m_parameterBlock.TryGet("u_UseProceduralSky"); useProceduralSky != nullptr && useProceduralSky->type() == typeid(bool))
				NLS_LOG_INFO(std::string("[SkyboxMaterial] Parameter u_UseProceduralSky=") + (std::any_cast<bool>(*useProceduralSky) ? "true" : "false"));
			else
				NLS_LOG_INFO("[SkyboxMaterial] Parameter u_UseProceduralSky is missing");
		}

		const auto reflection = selectedReflection;
		for (const auto& constantBuffer : reflection->constantBuffers)
		{
			if (constantBuffer.bindingSpace != NLS::Render::BindingPointMap::kMaterialBindingSpace ||
				constantBuffer.byteSize == 0)
			{
				continue;
			}

			const auto bindingPoint = NLS::Render::BindingPointMap::GetUniformBufferBindingPoint(
				constantBuffer.bindingSpace,
				constantBuffer.bindingIndex);

			auto& bufferState = state.materialConstantBuffers[constantBuffer.name];
			if (!bufferState.buffer || bufferState.size != constantBuffer.byteSize)
			{
				bufferState.buffer = std::make_unique<NLS::Render::UniformBuffer>(
					constantBuffer.byteSize,
					bindingPoint,
					0,
					EAccessSpecifier::STREAM_DRAW);
				bufferState.size = constantBuffer.byteSize;
			}

			auto bufferData = BuildMaterialConstantBufferData(constantBuffer, m_parameterBlock);
			if (!bufferData.success)
			{
				state.materialConstantBufferDiagnostics.insert(
					state.materialConstantBufferDiagnostics.end(),
					bufferData.diagnostics.begin(),
					bufferData.diagnostics.end());
				state.materialConstantBuffers.erase(constantBuffer.name);
				continue;
			}
			if (ShouldLogMaterialBindingDiagnostics() && shader->path.find("Skybox") != std::string::npos)
			{
				NLS_LOG_INFO(
					"[SkyboxMaterial] Buffer \"" + constantBuffer.name +
					"\" members=" + std::to_string(constantBuffer.members.size()) +
					" bytes=" + std::to_string(bufferData.data.size()) +
					" firstInt=" + std::to_string(bufferData.data.size() >= sizeof(int32_t) ? *reinterpret_cast<const int32_t*>(bufferData.data.data()) : -1));
			}
			if (!bufferData.data.empty())
				bufferState.buffer->SetRawData(bufferData.data.data(), static_cast<uint32_t>(bufferData.data.size()));

			state.bindingSet.SetBuffer(
				constantBuffer.name,
				bufferState.buffer->GetBufferHandle());
		}
	}

	Shader* Material::GetShader()
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_shader;
	}

	const Shader* Material::GetShader() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_shader;
	}

	Shader* Material::ResolveShaderForLightMode(std::string_view lightMode) const
	{
        std::lock_guard lock(m_runtimeMutex);
        if (lightMode.empty())
			return m_shader;

			if (!m_shaderLabSourcePathExplicit && m_shaderLabPassShadersByLightMode.empty())
			{
				if (m_shader != nullptr)
				{
					const auto& shaderLightMode = m_shader->GetShaderLabLightMode();
					if (!shaderLightMode.empty())
						return shaderLightMode == lightMode ? m_shader : nullptr;
				}
				return lightMode == "Forward" ? m_shader : nullptr;
			}

			// This lookup runs for every prepared scene draw. Keep it allocation-free:
			// constructing std::string(lightMode) for find() creates a heap allocation
			// even on a cache hit in Debug builds.
			for (const auto& [key, shader] : m_shaderLabPassShadersByLightMode)
			{
				if (key == lightMode && shader != nullptr &&
					shader->GetShaderLabLightMode() == lightMode)
				{
					return shader;
				}
			}

			for (const auto& [_, shader] : m_shaderLabPassShadersByLightMode)
		{
			if (shader != nullptr && shader->GetShaderLabLightMode() == lightMode)
				return shader;
		}

		return nullptr;
	}

	void Material::SetShaderLabSourcePath(std::string sourcePath)
	{
        std::lock_guard lock(m_runtimeMutex);
        const auto sourcePathExplicit = !sourcePath.empty();
		if (m_shaderLabSourcePath == sourcePath && m_shaderLabSourcePathExplicit == sourcePathExplicit)
			return;

		m_shaderLabSourcePath = std::move(sourcePath);
		m_shaderLabSourcePathExplicit = sourcePathExplicit;
		m_shaderLabPassShadersByLightMode.clear();
		TouchRenderStateRevision();
		ResetRuntimeState();
	}

	const std::string& Material::GetShaderLabSourcePath() const
	{
		return m_shaderLabSourcePath;
	}

	bool Material::HasExplicitShaderLabSourcePath() const
	{
		return m_shaderLabSourcePathExplicit;
	}

	void Material::SetShaderReferencePath(std::string shaderPath)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_shaderReferencePath == shaderPath)
			return;

		m_shaderReferencePath = std::move(shaderPath);
		TouchRenderStateRevision();
		ResetRuntimeState();
	}

	const std::string& Material::GetShaderReferencePath() const
	{
		return m_shaderReferencePath;
	}

	void Material::RegisterShaderLabPassShader(Shader* shader)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (shader == nullptr)
			return;

		const auto sourcePath = shader->GetImportedArtifactSourcePath();
			const auto& lightMode = shader->GetShaderLabLightMode();
		if (sourcePath.empty() || lightMode.empty())
			return;
		if (!m_shaderLabSourcePath.empty() && !ShaderLabSourceIdentityMatches(sourcePath, m_shaderLabSourcePath))
			return;

		if (m_shaderLabSourcePath.empty())
			m_shaderLabSourcePath = sourcePath;

		const auto [registered, inserted] = m_shaderLabPassShadersByLightMode.try_emplace(lightMode, shader);
		const bool becomesPrimaryShader = m_shader == nullptr || lightMode == "Forward";
		const bool primaryShaderChanged = becomesPrimaryShader && m_shader != registered->second;
		if (!inserted && !primaryShaderChanged)
			return;
		if (becomesPrimaryShader)
			m_shader = registered->second;

		if (primaryShaderChanged)
		{
			FillMissingMaterialDefaultsFromShader(m_parameterBlock, m_shader);
			m_bindingLayout = BuildMaterialBindingLayoutForShader(m_shader);
			m_materialLayout.bindings = m_bindingLayout;
		}

		TouchRenderStateRevision();
		ResetRuntimeState();
	}

	void Material::ClearShaderReferencesFromLiveMaterials(const Shader* shader)
	{
		if (shader == nullptr)
			return;

			std::lock_guard lock(LiveMaterialRegistryMutex());
            for (auto* material : LiveMaterialRegistry())
                material->ClearShaderReferences(shader);
	}

	void Material::ClearShaderReferences(const Shader* shader)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (shader == nullptr)
			return;

		bool changed = false;
		if (m_shader == shader)
		{
			m_shader = nullptr;
			m_shaderReferencePath.clear();
			changed = true;
		}

		for (auto it = m_shaderLabPassShadersByLightMode.begin(); it != m_shaderLabPassShadersByLightMode.end();)
		{
			if (it->second == shader)
			{
				it = m_shaderLabPassShadersByLightMode.erase(it);
				changed = true;
			}
			else
			{
				++it;
			}
		}

		if (!changed)
			return;

		if (m_shader == nullptr)
		{
			if (const auto found = m_shaderLabPassShadersByLightMode.find("Forward");
				found != m_shaderLabPassShadersByLightMode.end())
			{
				m_shader = found->second;
			}
			else if (!m_shaderLabPassShadersByLightMode.empty())
			{
				m_shader = m_shaderLabPassShadersByLightMode.begin()->second;
			}
		}

		TouchRenderStateRevision();
		ResetRuntimeState();
	}

	bool Material::HasShader() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_shader != nullptr;
	}

	bool Material::IsValid() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return HasShader();
	}

	void Material::SetBlendable(bool p_transparent)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_surfaceMode == MaterialSurfaceMode::Decal)
		{
			if (!m_blendable)
			{
				m_blendable = true;
				TouchRenderStateRevision();
			}
			return;
		}

		if (m_blendable == p_transparent)
		{
			if (m_surfaceMode == MaterialSurfaceMode::Opaque && p_transparent)
			{
				m_surfaceMode = MaterialSurfaceMode::Transparent;
				TouchRenderStateRevision();
			}
			else if (m_surfaceMode == MaterialSurfaceMode::Transparent && !p_transparent)
			{
				m_surfaceMode = MaterialSurfaceMode::Opaque;
				TouchRenderStateRevision();
			}
			return;
		}
		m_blendable = p_transparent;
		if (m_surfaceMode == MaterialSurfaceMode::Opaque && p_transparent)
			m_surfaceMode = MaterialSurfaceMode::Transparent;
		else if (m_surfaceMode == MaterialSurfaceMode::Transparent && !p_transparent)
			m_surfaceMode = MaterialSurfaceMode::Opaque;
		TouchRenderStateRevision();
	}

	void Material::SetSurfaceMode(const MaterialSurfaceMode surfaceMode)
	{
        std::lock_guard lock(m_runtimeMutex);
        const bool blendable = surfaceMode == MaterialSurfaceMode::Transparent || surfaceMode == MaterialSurfaceMode::Decal;
        if (m_surfaceMode == surfaceMode && m_blendable == blendable)
			return;

		m_surfaceMode = surfaceMode;
		m_blendable = blendable;
		TouchRenderStateRevision();
	}

	void Material::SetBackfaceCulling(bool p_backfaceCulling)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_backfaceCulling == p_backfaceCulling)
			return;
		m_backfaceCulling = p_backfaceCulling;
		TouchRenderStateRevision();
	}

	void Material::SetFrontfaceCulling(bool p_frontfaceCulling)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_frontfaceCulling == p_frontfaceCulling)
			return;
		m_frontfaceCulling = p_frontfaceCulling;
		TouchRenderStateRevision();
	}

	void Material::SetDepthTest(bool p_depthTest)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_depthTest == p_depthTest)
			return;
		m_depthTest = p_depthTest;
		TouchRenderStateRevision();
	}

	void Material::SetDepthWriting(bool p_depthWriting)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_depthWriting == p_depthWriting)
			return;
		m_depthWriting = p_depthWriting;
		TouchRenderStateRevision();
	}

	void Material::SetColorWriting(bool p_colorWriting)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_colorWriting == p_colorWriting)
			return;
		m_colorWriting = p_colorWriting;
		TouchRenderStateRevision();
	}

	void Material::SetGPUInstances(int p_instances)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_gpuInstances == p_instances)
			return;
		m_gpuInstances = p_instances;
		TouchRenderStateRevision();
	}

	void Material::EnableKeyword(std::string keyword)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (keyword.empty() || m_shaderLabKeywords.Contains(keyword))
			return;
		m_shaderLabKeywords.Enable(std::move(keyword));
		TouchRenderStateRevision();
		ResetRuntimeState();
	}

	void Material::DisableKeyword(std::string_view keyword)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (!m_shaderLabKeywords.Contains(keyword))
			return;
		m_shaderLabKeywords.Disable(keyword);
		TouchRenderStateRevision();
		ResetRuntimeState();
	}

	bool Material::IsKeywordEnabled(std::string_view keyword) const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_shaderLabKeywords.Contains(keyword);
	}

	std::vector<std::string> Material::GetShaderLabKeywordNames() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_shaderLabKeywords.ToVector();
	}

    NLS::Render::ShaderLabKeywordSet Material::GetShaderLabKeywords() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_shaderLabKeywords;
	}

    bool Material::IsBlendable() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_blendable;
    }
    MaterialSurfaceMode Material::GetSurfaceMode() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_surfaceMode;
    }
    bool Material::IsDecal() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_surfaceMode == MaterialSurfaceMode::Decal;
    }
    bool Material::IsTransparentSurface() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_surfaceMode == MaterialSurfaceMode::Transparent;
    }
    bool Material::HasBackfaceCulling() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_backfaceCulling;
    }
    bool Material::HasFrontfaceCulling() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_frontfaceCulling;
    }
    bool Material::HasDepthTest() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_depthTest;
    }
    bool Material::HasDepthWriting() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_depthWriting;
    }
    bool Material::HasColorWriting() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_colorWriting;
    }
    int Material::GetGPUInstances() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_gpuInstances;
    }

    const StateMask Material::GenerateStateMask() const
	{
        std::lock_guard lock(m_runtimeMutex);
        StateMask stateMask{};
		stateMask.depthWriting = m_depthWriting;
		stateMask.colorWriting = m_colorWriting;
		stateMask.blendable = m_blendable;
		stateMask.depthTest = m_depthTest;
		stateMask.frontfaceCulling = m_frontfaceCulling;
		stateMask.backfaceCulling = m_backfaceCulling;
		return stateMask;
	}

	std::shared_ptr<RHIGraphicsPipeline> Material::BuildRecordedGraphicsPipeline(
		const std::shared_ptr<RHIDevice>& device,
        const std::shared_ptr<PipelineCache>& pipelineCache,
		EPrimitiveMode primitiveMode,
		const PipelineState& pipelineState,
		MaterialPipelineStateOverrides overrides,
		bool* hasPipelineLayout,
		bool* hasVertexShader,
		bool* hasFragmentShader,
		const Shader* effectiveShader) const
	{
        std::lock_guard lock(m_runtimeMutex);
        const auto* shader = effectiveShader != nullptr ? effectiveShader : m_shader;
		const auto pipelineLayout = GetExplicitPipelineLayout(device, shader);
		const auto shaderLabKeywordHash = m_shaderLabKeywords.Hash();
		const auto vertexShader = device != nullptr && shader != nullptr
			? shader->GetOrCreateExplicitShaderModule(device, NLS::Render::ShaderCompilationStage::Vertex, shaderLabKeywordHash)
			: nullptr;
		const auto fragmentShader = device != nullptr && shader != nullptr
			? shader->GetOrCreateExplicitShaderModule(device, NLS::Render::ShaderCompilationStage::Pixel, shaderLabKeywordHash)
			: nullptr;

		if (hasPipelineLayout != nullptr)
			*hasPipelineLayout = pipelineLayout != nullptr;
		if (hasVertexShader != nullptr)
			*hasVertexShader = vertexShader != nullptr;
		if (hasFragmentShader != nullptr)
			*hasFragmentShader = fragmentShader != nullptr;

		if (device != nullptr &&
			pipelineLayout != nullptr &&
			vertexShader != nullptr &&
			fragmentShader != nullptr)
		{
			RHIGraphicsPipelineDesc desc;
			desc.pipelineLayout = pipelineLayout;
			desc.vertexShader = vertexShader;
			desc.fragmentShader = fragmentShader;
			desc.reflection = SelectMaterialReflection(shader, shaderLabKeywordHash, device);
			desc.rasterState.cullEnabled = m_backfaceCulling || m_frontfaceCulling;
			desc.rasterState.cullFace = m_backfaceCulling && m_frontfaceCulling
				? ECullFace::FRONT_AND_BACK
				: m_frontfaceCulling ? ECullFace::FRONT : ECullFace::BACK;
			desc.blendState.enabled = m_blendable;
			desc.blendState.colorWrite = m_colorWriting;
			desc.blendState.renderTargets = { RHIRenderTargetBlendStateDesc{} };
			desc.blendState.renderTargets[0].blendEnable = m_blendable;
			desc.blendState.renderTargets[0].colorWriteMask = m_colorWriting
				? RHIColorWriteMask::All
				: RHIColorWriteMask::None;
			desc.depthStencilState.depthTest = m_depthTest;
			desc.depthStencilState.depthWrite = m_depthWriting;
			switch (primitiveMode)
			{
			case EPrimitiveMode::LINES:
				desc.primitiveTopology = PrimitiveTopology::LineList;
				break;
			case EPrimitiveMode::POINTS:
				desc.primitiveTopology = PrimitiveTopology::PointList;
				break;
			case EPrimitiveMode::TRIANGLES:
			default:
				desc.primitiveTopology = PrimitiveTopology::TriangleList;
				break;
			}
			desc.renderTargetLayout.colorFormats = { TextureFormat::RGBA8 };
			desc.renderTargetLayout.depthFormat = TextureFormat::Depth24Stencil8;
			desc.renderTargetLayout.hasDepth = true;
			desc.renderTargetLayout.sampleCount = 1;
			desc.debugName = "RecordedGraphicsPipeline";
			desc.vertexBuffers.push_back({ 0u, static_cast<uint32_t>(sizeof(NLS::Render::Vertex)), false });
			desc.vertexAttributes = {
				{ 0u, 0u, 0u, 12u },
				{ 1u, 0u, 12u, 8u },
				{ 2u, 0u, 20u, 12u },
				{ 3u, 0u, 32u, 12u },
				{ 4u, 0u, 44u, 12u }
			};
			if(IsKeywordEnabled("NLS_SKINNED"))
			{
				desc.vertexBuffers[0].stride=72;
				desc.vertexAttributes.push_back({5,0,56,8,RHIVertexSemantic::BlendIndices,0,RHIVertexFormat::UInt16x4});
				desc.vertexAttributes.push_back({6,0,64,8,RHIVertexSemantic::BlendWeights,0,RHIVertexFormat::UNorm16x4});
			}
			ApplyPipelineStateToGraphicsPipelineDesc(pipelineState, desc);
			if (shader != nullptr && shader->GetShaderLabPassState().has_value())
				ApplyPipelineStateOverrides(
					desc,
					BuildMaterialPipelineStateOverrides(*shader->GetShaderLabPassState()));
			ApplyPipelineStateOverrides(desc, overrides);
			if (!desc.renderTargetLayout.hasDepth)
			{
				desc.depthStencilState.depthTest = false;
				desc.depthStencilState.depthWrite = false;
				desc.depthStencilState.stencilTest = false;
			}
			if (pipelineCache == nullptr)
				return nullptr;

			const auto cacheKey = BuildGraphicsPipelineCacheKey(desc);
			return pipelineCache->GetOrCreateGraphicsPipeline(
				cacheKey,
				[device, desc]()
				{
					return device->CreateGraphicsPipeline(desc);
				},
				PipelineCacheRequestMode::Runtime);
		}

		return nullptr;
	}

	std::shared_ptr<RHIBindingSet> Material::GetRecordedBindingSet(const std::shared_ptr<RHIDevice>& device) const
	{
        return GetRecordedBindingSet(device, nullptr);
    }

	std::shared_ptr<RHIBindingSet> Material::GetRecordedBindingSet(
		const std::shared_ptr<RHIDevice>& device,
		const Shader* effectiveShader) const
	{
		return GetExplicitBindingSet(device, effectiveShader);
	}

	const MaterialParameterBlock& Material::GetParameterBlock() const
	{
		return m_parameterBlock;
	}

    std::shared_ptr<const MaterialRuntimeResource> Material::CaptureRuntimeResource(
        const std::shared_ptr<RHIDevice>& device,const Shader* effectiveShader) const
    {
        std::lock_guard lock(m_runtimeMutex);
        const auto* shader=effectiveShader?effectiveShader:m_shader;
        if(!shader)return {};
        auto resource=std::make_shared<MaterialRuntimeResource>();
        resource->materialBindings=GetRecordedBindingSet(device,shader);
        if(!resource->materialBindings)return {};
        resource->materialLayout=GetExplicitBindingLayout(device,shader);
        resource->pipelineLayout=GetExplicitPipelineLayout(device,shader);
        resource->materialInstanceId=GetInstanceId();resource->parameterRevision=GetParameterRevision();
        resource->renderStateRevision=GetRenderStateRevision();resource->shaderInstanceId=shader->GetInstanceId();
        resource->shaderGeneration=shader->GetGeneration();resource->schema=shader->GetMaterialParameterSchema();
        resource->layout.keywordHash=m_shaderLabKeywords.Hash();
        resource->layout.reflection=SelectMaterialReflection(shader,m_shaderLabKeywords.Hash(),device);
        if(!resource->layout.reflection)return {};
        resource->layout.sets=BuildExplicitBindingLayoutDescsBySet(*resource->layout.reflection,"MaterialSnapshot");
        resource->layout.groups=BuildShaderParameterGroupContracts(*resource->layout.reflection,"MaterialSnapshot");
        const auto backend=ResolveDeviceBackendType(device);
        resource->layout.target=backend==NativeBackendType::DX12?ShaderTargetPlatform::DXIL:
            backend==NativeBackendType::OpenGL?ShaderTargetPlatform::GLSL:ShaderTargetPlatform::SPIRV;
        return resource;
    }

    MaterialResourceSet Material::GetBindingSet() const
    {
        std::lock_guard lock(m_runtimeMutex);
        RebuildBindingSet();
        return m_runtimeState->bindingSet;
    }

    std::shared_ptr<RHIBindingLayout> Material::GetExplicitBindingLayout(const std::shared_ptr<RHIDevice>& device) const
    {
        return GetExplicitBindingLayout(device, nullptr);
    }

    std::shared_ptr<RHIBindingLayout> Material::GetExplicitBindingLayout(
        const std::shared_ptr<RHIDevice>& device,
        const Shader* effectiveShader) const
    {
        std::lock_guard lock(m_runtimeMutex);
        EnsureShaderGenerationCacheCurrent();
        auto& state = *m_runtimeState;
        const auto* shader = effectiveShader != nullptr ? effectiveShader : m_shader;
		const auto shaderInstanceId = shader != nullptr ? shader->GetInstanceId() : 0u;
		const auto shaderGeneration = shader != nullptr ? shader->GetGeneration() : 0u;
		const auto backend = ResolveDeviceBackendType(device);
        const auto deviceIdentity = ResolveDeviceCacheIdentity(device);
		const auto cacheKey = BuildExplicitShaderCacheKey(device, shader, m_shaderLabKeywords.Hash());
		if (const auto cached = state.explicitBindingLayoutsByShaderKey.find(cacheKey);
			cached != state.explicitBindingLayoutsByShaderKey.end())
		{
			state.explicitBindingLayout = cached->second;
			state.explicitBindingLayoutDeviceIdentity = deviceIdentity;
			state.explicitBindingLayoutBackend = backend;
			state.explicitBindingLayoutShaderInstanceId = shaderInstanceId;
			state.explicitBindingLayoutShaderGeneration = shaderGeneration;
        state.explicitBindingLayoutKeywordHash = m_shaderLabKeywords.Hash();
			state.explicitBindingLayoutDirty = false;
			return state.explicitBindingLayout;
		}
		PruneStaleExplicitShaderGenerationEntries(shaderInstanceId, shaderGeneration);
		if (!state.explicitBindingLayoutDirty &&
			state.explicitBindingLayout != nullptr &&
            state.explicitBindingLayoutDeviceIdentity == deviceIdentity &&
			state.explicitBindingLayoutBackend == backend &&
			state.explicitBindingLayoutShaderInstanceId == shaderInstanceId &&
			state.explicitBindingLayoutShaderGeneration == shaderGeneration && state.explicitBindingLayoutKeywordHash == m_shaderLabKeywords.Hash())
		{
			return state.explicitBindingLayout;
		}

		state.explicitBindingLayout.reset();
		ClearNonIndexedObjectDataBindingDiagnostics(state.explicitBindingDiagnostics);
        state.explicitBindingLayoutDeviceIdentity = deviceIdentity;
		state.explicitBindingLayoutBackend = backend;
		state.explicitBindingLayoutShaderInstanceId = shaderInstanceId;
		state.explicitBindingLayoutShaderGeneration = shaderGeneration;
        state.explicitBindingLayoutKeywordHash = m_shaderLabKeywords.Hash();
		if (!shader)
		{
			state.explicitBindingLayoutDirty = false;
			return state.explicitBindingLayout;
		}

		const auto reflection = SelectMaterialReflection(shader, m_shaderLabKeywords.Hash(), device);
        if (!reflection) { state.explicitBindingLayoutDirty = false; return state.explicitBindingLayout; }
		if (!shader->HasParameterStructs() || shader->HasVariantReflections())
		{
			const auto validation = ValidateShaderBindingReflection(*reflection);
			if (validation.HasErrors())
			{
				for (const auto& diagnostic : validation.diagnostics)
				{
					if (diagnostic.severity == ShaderBindingValidationSeverity::Error)
					{
						state.explicitBindingDiagnostics.push_back({
							MaterialBindingDiagnosticSeverity::Error,
							{},
							diagnostic.message
						});
					}
				}
				state.explicitBindingLayoutDirty = false;
				return state.explicitBindingLayout;
			}
		}

		const auto layoutDescs = BuildExplicitBindingLayoutDescs(
			*shader,
			path.empty() ? "Material" : path, reflection);
		constexpr uint32_t materialSetIndex = NLS::Render::BindingPointMap::kMaterialDescriptorSet;
		if (device != nullptr &&
			layoutDescs.size() > materialSetIndex)
		{
			auto layoutDesc = layoutDescs[materialSetIndex];
			layoutDesc.debugName = path.empty() ? "MaterialBindingLayout" : path + ":MaterialBindingLayout";
			state.explicitBindingLayout = device->CreateBindingLayout(layoutDesc);
		}
		state.explicitBindingLayoutsByShaderKey[cacheKey] = state.explicitBindingLayout;
		state.explicitBindingLayoutDirty = false;
		return state.explicitBindingLayout;
	}

    std::shared_ptr<RHIBindingSet> Material::GetExplicitBindingSet(const std::shared_ptr<RHIDevice>& device) const
    {
        return GetExplicitBindingSet(device, nullptr);
    }

    std::shared_ptr<RHIBindingSet> Material::GetExplicitBindingSet(
        const std::shared_ptr<RHIDevice>& device,
        const Shader* effectiveShader) const
    {
        std::lock_guard lock(m_runtimeMutex);
        EnsureShaderGenerationCacheCurrent();
        auto& state = *m_runtimeState;
        const auto* shader = effectiveShader != nullptr ? effectiveShader : m_shader;
		const auto shaderInstanceId = shader != nullptr ? shader->GetInstanceId() : 0u;
		const auto shaderGeneration = shader != nullptr ? shader->GetGeneration() : 0u;
		const auto backend = ResolveDeviceBackendType(device);
        const auto deviceIdentity = ResolveDeviceCacheIdentity(device);
		const auto cacheKey = BuildExplicitShaderCacheKey(device, shader, m_shaderLabKeywords.Hash());
        const auto failedPipelineLayout=state.explicitPipelineLayoutsByShaderKey.find(cacheKey);
        if(device && shader && failedPipelineLayout!=state.explicitPipelineLayoutsByShaderKey.end() && !failedPipelineLayout->second &&
            (ValidateObjectDrawConstants(*shader).status==ObjectDrawConstantsStatus::Incompatible ||
                ValidateIndexedObjectDataShader(*shader).status==IndexedObjectDataShaderStatus::Incompatible))
        {
            state.explicitBindingSet.reset();state.explicitBindingSetsByShaderKey[cacheKey]=nullptr;return state.explicitBindingSet;
        }
		if (const auto cached = state.explicitBindingSetsByShaderKey.find(cacheKey);
			cached != state.explicitBindingSetsByShaderKey.end())
		{
			state.explicitBindingSet = cached->second;
			state.explicitBindingSetDeviceIdentity = deviceIdentity;
			state.explicitBindingSetBackend = backend;
			state.explicitBindingSetShaderInstanceId = shaderInstanceId;
			state.explicitBindingSetShaderGeneration = shaderGeneration;
        state.explicitBindingSetKeywordHash = m_shaderLabKeywords.Hash();
			state.explicitBindingSetDirty = false;
			return state.explicitBindingSet;
		}
		PruneStaleExplicitShaderGenerationEntries(shaderInstanceId, shaderGeneration);
		if (!state.explicitBindingSetDirty &&
			state.explicitBindingSet != nullptr &&
            state.explicitBindingSetDeviceIdentity == deviceIdentity &&
			state.explicitBindingSetBackend == backend &&
			state.explicitBindingSetShaderInstanceId == shaderInstanceId &&
			state.explicitBindingSetShaderGeneration == shaderGeneration && state.explicitBindingSetKeywordHash == m_shaderLabKeywords.Hash())
		{
			return state.explicitBindingSet;
		}

			NLS_PROFILE_NAMED_SCOPE("Material::BuildExplicitBindingSet");
			RebuildBindingSet(shader, device);

		const auto& explicitLayout = GetExplicitBindingLayout(device, shader);
		state.explicitBindingSet.reset();
        state.explicitBindingSetDeviceIdentity = deviceIdentity;
		state.explicitBindingSetBackend = backend;
		state.explicitBindingSetShaderInstanceId = shaderInstanceId;
		state.explicitBindingSetShaderGeneration = shaderGeneration;
        state.explicitBindingSetKeywordHash = m_shaderLabKeywords.Hash();
		if (device == nullptr || explicitLayout == nullptr)
		{
			state.explicitBindingSetDirty = false;
			return state.explicitBindingSet;
		}

		RHIBindingSetDesc bindingSetDesc;
		bindingSetDesc.layout = explicitLayout;
		bindingSetDesc.debugName = path.empty() ? "MaterialBindingSet" : path + ":MaterialBindingSet";
		ClearNonIndexedObjectDataBindingDiagnostics(state.explicitBindingDiagnostics);
		state.explicitBindingDiagnostics.insert(
			state.explicitBindingDiagnostics.end(),
			state.materialConstantBufferDiagnostics.begin(),
			state.materialConstantBufferDiagnostics.end());

		auto addBindingDiagnostic = [&state](MaterialBindingDiagnosticSeverity severity, std::string bindingName, std::string message)
		{
			state.explicitBindingDiagnostics.push_back({
				severity,
				std::move(bindingName),
				std::move(message)
			});
		};
		auto hasExistingBindingError = [&state](const std::string& bindingName)
		{
			return std::any_of(
				state.explicitBindingDiagnostics.begin(),
				state.explicitBindingDiagnostics.end(),
				[&bindingName](const MaterialBindingDiagnostic& diagnostic)
				{
					return diagnostic.severity == MaterialBindingDiagnosticSeverity::Error &&
						diagnostic.bindingName == bindingName;
				});
		};

		for (const auto& entry : explicitLayout->GetDesc().entries)
		{
			RHIBindingSetEntry bindingEntry{};
			bindingEntry.binding = entry.binding;
			bindingEntry.type = entry.type;

			switch (entry.type)
			{
			case BindingType::UniformBuffer:
			case BindingType::StructuredBuffer:
			case BindingType::StorageBuffer:
			{
				if(auto external=m_externalBuffers.find(entry.name);external!=m_externalBuffers.end()&&external->second)
				{
					bindingEntry.buffer=external->second;
					bindingEntry.bufferRange=external->second->GetDesc().size;
					bindingEntry.elementStride=entry.elementStride;
					bindingSetDesc.entries.push_back(std::move(bindingEntry));
					continue;
				}
				auto bufferState = state.materialConstantBuffers.find(entry.name);
				if (bufferState == state.materialConstantBuffers.end() || !bufferState->second.buffer)
				{
					if (!hasExistingBindingError(entry.name))
					{
						addBindingDiagnostic(
							MaterialBindingDiagnosticSeverity::Error,
							entry.name,
							"Material binding \"" + entry.name + "\" is missing required buffer resource.");
					}
					if (ShouldLogMaterialBindingDiagnostics() && shader != nullptr && shader->path.find("Skybox") != std::string::npos)
					{
						NLS_LOG_INFO(
							"[SkyboxMaterial] Missing explicit buffer for entry \"" + entry.name +
							"\". known buffers=" + std::to_string(state.materialConstantBuffers.size()));
					}
					continue;
				}

					const auto snapshot = bufferState->second.buffer->CreateExplicitSnapshot(entry.name + "Snapshot");
					bindingEntry.buffer = snapshot.buffer;
					bindingEntry.bufferOffset = snapshot.offset;
					if (snapshot.createdBuffer)
					++state.explicitSnapshotBufferCreationCount;
				if (bindingEntry.buffer == nullptr)
				bindingEntry.buffer = bufferState->second.buffer->GetBufferHandle();
				if (bindingEntry.buffer == nullptr)
				{
					addBindingDiagnostic(
						MaterialBindingDiagnosticSeverity::Error,
						entry.name,
						"Material binding \"" + entry.name + "\" resolved to a null buffer descriptor.");
					continue;
				}
				bindingEntry.bufferRange = (static_cast<uint64_t>(bufferState->second.size) + 15u) & ~uint64_t(15u);
				bindingEntry.elementStride = entry.elementStride;
				break;
			}
			case BindingType::Texture:
			case BindingType::RWTexture:
			{
				const auto* parameter = m_parameterBlock.TryGet(entry.name);
				if (parameter == nullptr)
				{
					const auto reflectedType = shader != nullptr ? shader->GetUniformInfo(entry.name) : std::nullopt;
					const bool isCube = reflectedType.has_value()
						? reflectedType->type == UniformType::UNIFORM_SAMPLER_CUBE
						: entry.name.find("Cube") != std::string::npos || entry.name.find("Sky") != std::string::npos;
					// Sampled textures may safely use the engine's white fallback when a
					// material omits an optional parameter. RWTexture must remain explicit.
					if (entry.type == BindingType::Texture)
					{
						const Texture* texture = isCube ? static_cast<Texture*>(GetDefaultWhiteTextureCube()) : static_cast<Texture*>(GetDefaultWhiteTexture2D());
						if (texture != nullptr && texture->GetTextureHandle())
						{
							bindingEntry.textureView = texture->GetOrCreateExplicitTextureView(entry.name + "View");
							if (bindingEntry.textureView != nullptr)
								break;
						}
					}

					addBindingDiagnostic(
						MaterialBindingDiagnosticSeverity::Error,
						entry.name,
						"Material binding \"" + entry.name + "\" is missing required texture parameter.");
					if (ShouldLogMaterialBindingDiagnostics() && shader != nullptr && shader->path.find("Skybox") != std::string::npos)
						NLS_LOG_INFO("[SkyboxMaterial] Missing texture parameter for entry \"" + entry.name + "\"");
					continue;
				}

				const Texture* texture = nullptr;
				switch (parameter->type() == typeid(Texture2D*) ? UniformType::UNIFORM_SAMPLER_2D :
					parameter->type() == typeid(TextureCube*) ? UniformType::UNIFORM_SAMPLER_CUBE :
					UniformType::UNIFORM_FLOAT)
				{
				case UniformType::UNIFORM_SAMPLER_2D:
				{
					auto* texture2D = std::any_cast<Texture2D*>(*parameter);
					texture = texture2D != nullptr ? texture2D : GetDefaultWhiteTexture2D();
					break;
				}
				case UniformType::UNIFORM_SAMPLER_CUBE:
				{
					auto* textureCube = std::any_cast<TextureCube*>(*parameter);
					texture = textureCube != nullptr ? textureCube : GetDefaultWhiteTextureCube();
					break;
				}
				default:
					break;
				}

				if (texture == nullptr || !texture->GetTextureHandle())
				{
					addBindingDiagnostic(
						MaterialBindingDiagnosticSeverity::Error,
						entry.name,
						"Material binding \"" + entry.name + "\" resolved to a null texture descriptor.");
					if (ShouldLogMaterialBindingDiagnostics() && shader != nullptr && shader->path.find("Skybox") != std::string::npos)
						NLS_LOG_INFO("[SkyboxMaterial] Texture entry \"" + entry.name + "\" resolved to null texture or null handle, skipping");
					continue;
				}

				bindingEntry.textureView = texture->GetOrCreateExplicitTextureView(entry.name + "View");
				if (bindingEntry.textureView == nullptr)
				{
					addBindingDiagnostic(
						MaterialBindingDiagnosticSeverity::Error,
						entry.name,
						"Material binding \"" + entry.name + "\" resolved to a null texture view descriptor.");
					if (ShouldLogMaterialBindingDiagnostics() && shader != nullptr && shader->path.find("Skybox") != std::string::npos)
						NLS_LOG_INFO("[SkyboxMaterial] Texture entry \"" + entry.name + "\" GetOrCreateExplicitTextureView returned null, skipping");
					continue;
				}

				if (ShouldLogMaterialBindingDiagnostics() && shader != nullptr && shader->path.find("Skybox") != std::string::npos)
					NLS_LOG_INFO("[SkyboxMaterial] Texture entry \"" + entry.name + "\" added to binding set");
				break;
			}
			case BindingType::Sampler:
			{
				const auto defaultSampler = BuildDefaultSamplerDesc(entry.name);
				const auto* sampler = state.bindingSet.GetSampler(entry.name);
				bindingEntry.sampler = device->CreateSampler(
					sampler != nullptr ? *sampler : defaultSampler,
					entry.name + "Sampler");
				if (bindingEntry.sampler == nullptr)
				{
					addBindingDiagnostic(
						MaterialBindingDiagnosticSeverity::Error,
						entry.name,
						"Material binding \"" + entry.name + "\" resolved to a null sampler descriptor.");
					continue;
				}
				break;
			}
			default:
				continue;
			}

			bindingSetDesc.entries.push_back(std::move(bindingEntry));
		}

		if (ShouldLogMaterialBindingDiagnostics() && shader != nullptr && shader->path.find("Skybox") != std::string::npos)
			NLS_LOG_INFO("[SkyboxMaterial] Explicit binding set entry count = " + std::to_string(bindingSetDesc.entries.size()));

		state.explicitBindingSet = device->CreateBindingSet(bindingSetDesc);
		if (state.explicitBindingSet != nullptr)
			++state.explicitBindingSetCreationCount;
		state.explicitBindingSetsByShaderKey[cacheKey] = state.explicitBindingSet;
		state.explicitBindingSetDirty = false;
		return state.explicitBindingSet;
	}

    std::shared_ptr<RHIPipelineLayout> Material::GetExplicitPipelineLayout(const std::shared_ptr<RHIDevice>& device) const
    {
        return GetExplicitPipelineLayout(device, nullptr);
    }

    std::shared_ptr<RHIPipelineLayout> Material::GetExplicitPipelineLayout(
        const std::shared_ptr<RHIDevice>& device,
        const Shader* effectiveShader) const
    {
        std::lock_guard lock(m_runtimeMutex);
        EnsureShaderGenerationCacheCurrent();
        auto& state = *m_runtimeState;
        const auto* shader = effectiveShader != nullptr ? effectiveShader : m_shader;
		const auto shaderInstanceId = shader != nullptr ? shader->GetInstanceId() : 0u;
		const auto shaderGeneration = shader != nullptr ? shader->GetGeneration() : 0u;
		auto backend = ResolveDeviceBackendType(device);
        const auto deviceIdentity = ResolveDeviceCacheIdentity(device);
		if (device != nullptr)
		{
			const auto nativeInfo = device->GetNativeDeviceInfo();
			if (nativeInfo.backend != NativeBackendType::None)
				backend = nativeInfo.backend;
		}
		const auto cacheKey = BuildExplicitShaderCacheKey(device, shader, m_shaderLabKeywords.Hash());
		if (const auto cached = state.explicitPipelineLayoutsByShaderKey.find(cacheKey);
			cached != state.explicitPipelineLayoutsByShaderKey.end())
		{
			state.explicitPipelineLayout = cached->second;
			state.explicitPipelineLayoutDeviceIdentity = deviceIdentity;
			state.explicitPipelineLayoutBackend = backend;
			state.explicitPipelineLayoutShaderInstanceId = shaderInstanceId;
			state.explicitPipelineLayoutShaderGeneration = shaderGeneration;
        state.explicitPipelineLayoutKeywordHash = m_shaderLabKeywords.Hash();
			return state.explicitPipelineLayout;
		}
		PruneStaleExplicitShaderGenerationEntries(shaderInstanceId, shaderGeneration);
		if (state.explicitPipelineLayout != nullptr &&
            state.explicitPipelineLayoutDeviceIdentity == deviceIdentity &&
            state.explicitPipelineLayoutBackend == backend &&
			state.explicitPipelineLayoutShaderInstanceId == shaderInstanceId &&
			state.explicitPipelineLayoutShaderGeneration == shaderGeneration && state.explicitPipelineLayoutKeywordHash == m_shaderLabKeywords.Hash())
			return state.explicitPipelineLayout;

		state.explicitPipelineLayout.reset();
        state.explicitPipelineLayoutDeviceIdentity = deviceIdentity;
		state.explicitPipelineLayoutBackend = backend;
		state.explicitPipelineLayoutShaderInstanceId = shaderInstanceId;
		state.explicitPipelineLayoutShaderGeneration = shaderGeneration;
        state.explicitPipelineLayoutKeywordHash = m_shaderLabKeywords.Hash();
		if (device == nullptr)
		{
			state.explicitPipelineLayoutsByShaderKey[cacheKey] = state.explicitPipelineLayout;
			return state.explicitPipelineLayout;
		}

		if (shader == nullptr)
		{
			state.explicitPipelineLayoutsByShaderKey[cacheKey] = state.explicitPipelineLayout;
			return state.explicitPipelineLayout;
		}

#if defined(NLS_ENABLE_TEST_HOOKS)
		++state.indexedObjectDataShaderValidationCount;
#endif
		const auto objectDrawConstantsValidation = ValidateObjectDrawConstants(*shader);
		const auto indexedObjectDataValidation = ValidateIndexedObjectDataShader(*shader);
		const bool hasIncompatibleObjectDrawConstants =
			objectDrawConstantsValidation.status == ObjectDrawConstantsStatus::Incompatible;
		if (hasIncompatibleObjectDrawConstants ||
			indexedObjectDataValidation.status == IndexedObjectDataShaderStatus::Incompatible)
		{
			const auto& diagnostic = hasIncompatibleObjectDrawConstants
				? objectDrawConstantsValidation.diagnostic
				: indexedObjectDataValidation.diagnostic;
			const auto existingDiagnostic = std::find_if(
				state.indexedObjectDataBindingDiagnosticSources.begin(),
				state.indexedObjectDataBindingDiagnosticSources.end(),
				[shaderInstanceId, shaderGeneration](const IndexedObjectDataBindingDiagnosticSource& source)
				{
					return source.shaderInstanceId == shaderInstanceId &&
						source.shaderGeneration == shaderGeneration;
				});
			if (existingDiagnostic == state.indexedObjectDataBindingDiagnosticSources.end())
			{
				state.indexedObjectDataBindingDiagnosticSources.push_back({
					shaderInstanceId,
					shaderGeneration,
					diagnostic
				});
			}
			else
			{
				existingDiagnostic->message = diagnostic;
			}
			RefreshIndexedObjectDataBindingDiagnostics(
				state.explicitBindingDiagnostics,
				state.indexedObjectDataBindingDiagnosticSources);
			state.explicitPipelineLayoutsByShaderKey[cacheKey] = state.explicitPipelineLayout;
			return state.explicitPipelineLayout;
		}

        const auto reflection = SelectMaterialReflection(shader, m_shaderLabKeywords.Hash(), device);
        if (!reflection) return state.explicitPipelineLayout;
		const auto layoutDescs = BuildExplicitBindingLayoutDescs(
			*shader,
			path.empty() ? "Material" : path, reflection);
		if (layoutDescs.empty())
		{
			state.explicitPipelineLayoutsByShaderKey[cacheKey] = state.explicitPipelineLayout;
			return state.explicitPipelineLayout;
		}

		const bool requiresIndexedObjectData = indexedObjectDataValidation.IsCompatible();
		if (requiresIndexedObjectData && !BackendSupportsIndexedObjectDataPushConstants(backend))
		{
			state.explicitPipelineLayoutsByShaderKey[cacheKey] = state.explicitPipelineLayout;
			return state.explicitPipelineLayout;
		}

		RHIPipelineLayoutDesc pipelineLayoutDesc;
		pipelineLayoutDesc.debugName = path.empty() ? "MaterialPipelineLayout" : path + ":MaterialPipelineLayout";
		if (objectDrawConstantsValidation.IsCompatible() &&
			BackendSupportsIndexedObjectDataPushConstants(backend))
		{
			pipelineLayoutDesc.pushConstants.push_back({
				kIndexedObjectDataPushConstantStageMask,
				0u,
				kIndexedObjectDataPushConstantSize,
				1u,
				NLS::Render::BindingPointMap::kObjectBindingSpace
			});
		}
		pipelineLayoutDesc.bindingLayouts.reserve(layoutDescs.size());
		for (const auto& layoutDesc : layoutDescs)
		{
			pipelineLayoutDesc.bindingLayouts.push_back(device->CreateBindingLayout(layoutDesc));
		}
		state.explicitPipelineLayout = device->CreatePipelineLayout(pipelineLayoutDesc);
		state.explicitPipelineLayoutsByShaderKey[cacheKey] = state.explicitPipelineLayout;
		return state.explicitPipelineLayout;
	}

    std::vector<MaterialBindingDiagnostic> Material::GetLastExplicitBindingDiagnostics() const
    {
        std::lock_guard lock(m_runtimeMutex);
        return m_runtimeState->explicitBindingDiagnostics;
    }

	bool Material::HasExplicitBindingErrors() const
	{
        std::lock_guard lock(m_runtimeMutex);
        const auto& diagnostics = m_runtimeState->explicitBindingDiagnostics;
        return std::any_of(
			diagnostics.begin(),
			diagnostics.end(),
			[](const MaterialBindingDiagnostic& diagnostic)
			{
				return diagnostic.severity == MaterialBindingDiagnosticSeverity::Error;
			});
	}

	bool Material::RequiresPassDescriptorSet() const
	{
        return RequiresPassDescriptorSet(nullptr);
    }

	bool Material::RequiresPassDescriptorSet(const Shader* effectiveShader) const
	{
        std::lock_guard lock(m_runtimeMutex);
        EnsureShaderGenerationCacheCurrent();
		const auto* shader = effectiveShader != nullptr ? effectiveShader : m_shader;
		if (shader == nullptr)
			return false;

        auto& state = *m_runtimeState;
        const auto shaderInstanceId = shader->GetInstanceId();
		const auto shaderGeneration = shader->GetGeneration();
		if (const auto cached = state.passDescriptorSetRequirementsByShader.find(shaderInstanceId);
			cached != state.passDescriptorSetRequirementsByShader.end() &&
			cached->second.first == shaderGeneration)
		{
			return cached->second.second;
		}

		bool requiresPassDescriptorSet = false;

		if (shader->HasParameterStructs())
		{
			const auto layoutDescs = BuildExplicitBindingLayoutDescs(
				*shader,
				path.empty() ? "Material" : path);
			constexpr uint32_t passSetIndex = NLS::Render::BindingPointMap::kPassDescriptorSet;
			requiresPassDescriptorSet =
				layoutDescs.size() > passSetIndex && !layoutDescs[passSetIndex].entries.empty();
		}
		else
		{
            const auto reflection = SelectMaterialReflection(shader, m_shaderLabKeywords.Hash());
            if (!reflection) return false;
			for (const auto& constantBuffer : reflection->constantBuffers)
			{
				if (constantBuffer.bindingSpace == NLS::Render::BindingPointMap::kPassBindingSpace)
				{
					requiresPassDescriptorSet = true;
					break;
				}
			}

			if (!requiresPassDescriptorSet)
			{
				for (const auto& property : reflection->properties)
				{
					if (property.bindingSpace == NLS::Render::BindingPointMap::kPassBindingSpace)
					{
						requiresPassDescriptorSet = true;
						break;
					}
				}
			}
		}

		state.passDescriptorSetRequirementsByShader[shaderInstanceId] = {
			shaderGeneration,
			requiresPassDescriptorSet
		};
		return requiresPassDescriptorSet;
	}

	void Material::SetRawParameter(const std::string& name, std::any value)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (const auto* previous = m_parameterBlock.TryGet(name); previous && SameMaterialValue(*previous, value))
            return;
		m_parameterBlock.Set(name, std::move(value));
		InvalidateExplicitBindingSetCache();
	}

	void Material::MarkParametersDirty()
	{
        std::lock_guard lock(m_runtimeMutex);
        m_parameterBlock.MarkDirty();
		InvalidateExplicitBindingSetCache();
	}

#if defined(NLS_ENABLE_TEST_HOOKS)
	uint64_t Material::GetCachedShaderGenerationForTesting() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_runtimeState->shaderGeneration;
    }

	uint64_t Material::GetIndexedObjectDataShaderValidationCountForTesting() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_runtimeState->indexedObjectDataShaderValidationCount;
    }

	Material::ExplicitShaderCacheEntryCountsForTesting Material::GetExplicitShaderCacheEntryCountsForTesting(
		const uint64_t shaderInstanceId,
		const uint64_t shaderGeneration) const
	{
        std::lock_guard lock(m_runtimeMutex);
        const auto& state = *m_runtimeState;
        auto countEntries = [shaderInstanceId, shaderGeneration](const auto& entries)
		{
			return static_cast<size_t>(std::count_if(
				entries.begin(),
				entries.end(),
				[shaderInstanceId, shaderGeneration](const auto& entry)
				{
					return entry.first.shaderInstanceId == shaderInstanceId &&
						entry.first.shaderGeneration == shaderGeneration;
				}));
		};
		return {
			countEntries(state.explicitBindingLayoutsByShaderKey),
			countEntries(state.explicitBindingSetsByShaderKey),
			countEntries(state.explicitPipelineLayoutsByShaderKey)
		};
	}

	size_t Material::GetExplicitBindingDiagnosticCountForTesting(
		const uint64_t shaderInstanceId,
		const uint64_t shaderGeneration) const
	{
        std::lock_guard lock(m_runtimeMutex);
        const auto& diagnostics = m_runtimeState->indexedObjectDataBindingDiagnosticSources;
        return static_cast<size_t>(std::count_if(
			diagnostics.begin(),
			diagnostics.end(),
			[shaderInstanceId, shaderGeneration](const IndexedObjectDataBindingDiagnosticSource& diagnostic)
			{
				return diagnostic.shaderInstanceId == shaderInstanceId &&
					diagnostic.shaderGeneration == shaderGeneration;
			}));
	}
#endif

	void Material::SetTextureResourcePath(const std::string& name, std::string path)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (name.empty())
			return;

		if (path.empty())
		{
			ClearTextureResourcePath(name);
			return;
		}

		if (const auto found = m_textureResourcePaths.find(name);
			found != m_textureResourcePaths.end() &&
			found->second == path)
		{
			return;
		}

		m_textureResourcePaths[name] = std::move(path);
		InvalidateExplicitBindingSetCache();
	}

	void Material::ClearTextureResourcePath(const std::string& name)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_textureResourcePaths.erase(name) > 0u)
			InvalidateExplicitBindingSetCache();
	}

	std::string Material::GetTextureResourcePath(const std::string& name) const
	{
        std::lock_guard lock(m_runtimeMutex);
        const auto found = m_textureResourcePaths.find(name);
		return found != m_textureResourcePaths.end() ? found->second : std::string {};
	}

	const std::map<std::string, std::string>& Material::GetTextureResourcePaths() const
	{
		return m_textureResourcePaths;
	}

	void Material::SetSamplerOverride(const std::string& name, const SamplerDesc& sampler)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (name.empty())
			return;

		m_samplerOverrides[name] = sampler;
		InvalidateExplicitBindingSetCache();
	}

	void Material::ClearSamplerOverride(const std::string& name)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_samplerOverrides.erase(name) > 0u)
			InvalidateExplicitBindingSetCache();
	}

	void Material::ClearSamplerOverrides()
	{
        std::lock_guard lock(m_runtimeMutex);
        if (m_samplerOverrides.empty())
			return;

		m_samplerOverrides.clear();
		InvalidateExplicitBindingSetCache();
	}

	const SamplerDesc* Material::GetSamplerOverride(const std::string& name) const
	{
		const auto found = m_samplerOverrides.find(name);
		return found != m_samplerOverrides.end() ? &found->second : nullptr;
	}

	const std::map<std::string, SamplerDesc>& Material::GetSamplerOverrides() const
	{
		return m_samplerOverrides;
	}

	uint64_t Material::GetInstanceId() const
	{
		return m_instanceId;
	}

	uint64_t Material::GetParameterRevision() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_parameterBlock.GetRevision();
	}

	uint64_t Material::GetRenderStateRevision() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_renderStateRevision;
	}

	uint64_t Material::GetGlobalMutationEpoch() noexcept
	{
		return MaterialMutationEpoch().load(std::memory_order_relaxed);
	}

	bool Material::GetMutationsSince(
		const uint64_t sinceEpoch,
		MaterialMutationRecord* mutations,
		const size_t capacity,
		size_t& mutationCount)
	{
		mutationCount = 0u;
		const auto currentEpoch = GetGlobalMutationEpoch();
		if (sinceEpoch >= currentEpoch)
			return true;

		const auto mutationDelta = currentEpoch - sinceEpoch;
		if (mutationDelta > kMaterialMutationJournalCapacity ||
			mutationDelta > capacity ||
			mutations == nullptr)
			return false;

		for (uint64_t epoch = sinceEpoch + 1u; epoch <= currentEpoch; ++epoch)
		{
			auto& entry = MaterialMutationJournal()[epoch % kMaterialMutationJournalCapacity];
			bool captured = false;
			for (uint32_t attempt = 0u; attempt < 2u && !captured; ++attempt)
			{
				const auto sequenceBefore = entry.epoch.load(std::memory_order_acquire);
				if (sequenceBefore != epoch)
					return false;

				const auto* material = entry.material.load(std::memory_order_relaxed);
				const auto instanceId = entry.instanceId.load(std::memory_order_relaxed);
				const auto sequenceAfter = entry.epoch.load(std::memory_order_acquire);
				if (sequenceAfter != epoch)
					continue;

				mutations[mutationCount++] = {material, instanceId};
				captured = true;
			}
			if (!captured)
				return false;
		}
		return true;
	}

	uint64_t Material::GetLiveRegistryGeneration() noexcept
	{
		return MaterialLiveRegistryGeneration().load(std::memory_order_acquire);
	}

	bool Material::IsLive(const Material* material) noexcept
	{
		if (material == nullptr)
			return false;

		std::lock_guard lock(LiveMaterialRegistryMutex());
		return LiveMaterialRegistry().contains(const_cast<Material*>(material));
	}

	uint64_t Material::GetBindingRevision() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_bindingRevision;
	}

	uint64_t Material::GetExplicitBindingSetCreationCount() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_runtimeState->explicitBindingSetCreationCount;
    }

	uint64_t Material::GetExplicitSnapshotBufferCreationCount() const
	{
        std::lock_guard lock(m_runtimeMutex);
        return m_runtimeState->explicitSnapshotBufferCreationCount;
    }

	const std::map<std::string, std::any>& Material::GetUniformsData() const
	{
		return m_parameterBlock.Data();
	}
}
