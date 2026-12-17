#include "Rendering/Resources/ShaderBindingLayoutUtils.h"
#include "Rendering/Data/DrawableObjectDescriptor.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <tuple>

#include "Rendering/RHI/BindingPointMap.h"

namespace
{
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

	NLS::Render::BindingType ToBindingType(const NLS::Render::ShaderResourceKind kind)
	{
		switch (kind)
		{
		case NLS::Render::ShaderResourceKind::UniformBuffer: return NLS::Render::BindingType::UniformBuffer;
		case NLS::Render::ShaderResourceKind::StructuredBuffer: return NLS::Render::BindingType::StructuredBuffer;
		case NLS::Render::ShaderResourceKind::StorageBuffer: return NLS::Render::BindingType::StorageBuffer;
        case NLS::Render::ShaderResourceKind::StorageTexture: return NLS::Render::BindingType::RWTexture;
		case NLS::Render::ShaderResourceKind::SampledTexture: return NLS::Render::BindingType::Texture;
		case NLS::Render::ShaderResourceKind::Sampler:
		default:
			return NLS::Render::BindingType::Sampler;
		}
	}

	void UpsertBindingLayoutEntry(
		NLS::Render::RHIBindingLayoutDesc& layoutDesc,
		const std::string& name,
		const NLS::Render::BindingType bindingType,
		const uint32_t setIndex,
		const uint32_t registerSpace,
		const uint32_t bindingIndex,
		const uint32_t count,
		const NLS::Render::ShaderStageMask stageMask,
		const uint32_t elementStride = 0u)
	{
		// Vulkan requires binding numbers to be unique within a descriptor set.
		// Reflection can report the same register from multiple stages with
		// different source names; merge those records by their binding coordinate.
		auto existingEntry = std::find_if(
			layoutDesc.entries.begin(),
			layoutDesc.entries.end(),
			[setIndex, registerSpace, bindingIndex, bindingType](const NLS::Render::RHIBindingLayoutEntry& entry)
			{
				return entry.set == setIndex &&
					entry.registerSpace == registerSpace &&
					entry.binding == bindingIndex &&
					entry.type == bindingType;
			});

		if (existingEntry != layoutDesc.entries.end())
		{
			existingEntry->count = std::max(existingEntry->count, count);
			existingEntry->elementStride = std::max(existingEntry->elementStride, elementStride);
			existingEntry->stageMask = static_cast<NLS::Render::ShaderStageMask>(
				static_cast<uint32_t>(existingEntry->stageMask) | static_cast<uint32_t>(stageMask));
			return;
		}

		layoutDesc.entries.push_back({
			name,
			bindingType,
			setIndex,
			bindingIndex,
			count,
			stageMask,
			registerSpace,
			elementStride
		});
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

	std::string BindingCoordinate(
		const uint32_t registerSpace,
		const uint32_t bindingIndex)
	{
		return "space" + std::to_string(registerSpace) + "/binding" + std::to_string(bindingIndex);
	}

	void AddValidationError(
		NLS::Render::ShaderBindingValidationResult& result,
		std::string message)
	{
		result.diagnostics.push_back({
			NLS::Render::ShaderBindingValidationSeverity::Error,
			std::move(message)
		});
	}

	NLS::Render::ShaderParameterGroupKind ToShaderParameterGroupKind(const uint32_t registerSpace)
	{
		switch (registerSpace)
		{
		case NLS::Render::BindingPointMap::kFrameBindingSpace:
			return NLS::Render::ShaderParameterGroupKind::Frame;
		case NLS::Render::BindingPointMap::kMaterialBindingSpace:
			return NLS::Render::ShaderParameterGroupKind::Material;
		case NLS::Render::BindingPointMap::kObjectBindingSpace:
			return NLS::Render::ShaderParameterGroupKind::Object;
		case NLS::Render::BindingPointMap::kPassBindingSpace:
		default:
			return NLS::Render::ShaderParameterGroupKind::Pass;
		}
	}

	uint32_t GetShaderParameterGroupRegisterSpace(const NLS::Render::ShaderParameterGroupKind groupKind)
	{
		switch (groupKind)
		{
		case NLS::Render::ShaderParameterGroupKind::Frame:
			return NLS::Render::BindingPointMap::kFrameBindingSpace;
		case NLS::Render::ShaderParameterGroupKind::Material:
			return NLS::Render::BindingPointMap::kMaterialBindingSpace;
		case NLS::Render::ShaderParameterGroupKind::Object:
			return NLS::Render::BindingPointMap::kObjectBindingSpace;
		case NLS::Render::ShaderParameterGroupKind::Pass:
		default:
			return NLS::Render::BindingPointMap::kPassBindingSpace;
		}
	}

	const char* GetShaderParameterGroupName(const NLS::Render::ShaderParameterGroupKind groupKind)
	{
		switch (groupKind)
		{
		case NLS::Render::ShaderParameterGroupKind::Frame: return "Frame";
		case NLS::Render::ShaderParameterGroupKind::Material: return "Material";
		case NLS::Render::ShaderParameterGroupKind::Object: return "Object";
		case NLS::Render::ShaderParameterGroupKind::Pass:
		default:
			return "Pass";
		}
	}

	NLS::Render::ShaderParameterBindingContract MakeShaderParameterBindingContract(
		const std::string& name,
		const NLS::Render::BindingType bindingType,
		const uint32_t registerSpace,
		const uint32_t bindingIndex,
		const uint32_t count,
		const NLS::Render::ShaderStageMask stageMask,
		const uint32_t elementStride = 0u)
	{
		return {
			name,
			bindingType,
			NLS::Render::BindingPointMap::GetDescriptorSetIndex(registerSpace),
			registerSpace,
			bindingIndex,
			count,
			elementStride,
			stageMask,
			true
		};
	}

	bool IsRendererOwnedObjectIndexConstantBuffer(
		const NLS::Render::ShaderConstantBufferDesc& constantBuffer)
	{
		return constantBuffer.name == "ObjectIndexConstants" &&
			constantBuffer.bindingSpace == NLS::Render::BindingPointMap::kObjectBindingSpace &&
			constantBuffer.bindingIndex == 1u &&
			constantBuffer.byteSize == sizeof(NLS::Render::ObjectDrawConstants);
	}
}

namespace NLS::Render
{
	ShaderBindingValidationResult ValidateShaderBindingReflection(
		const ShaderReflection& reflection)
	{
		ShaderBindingValidationResult result;
		struct SeenBinding
		{
			std::string name;
			BindingType type = BindingType::UniformBuffer;
		};
		std::map<std::tuple<uint32_t, uint32_t, uint32_t, BindingType>, SeenBinding> seenBindings;

		auto validateBinding = [&result, &seenBindings](
			const std::string& name,
			const BindingType bindingType,
			const uint32_t registerSpace,
			const uint32_t bindingIndex,
			const int32_t arraySize)
		{
			if (name.empty())
			{
				AddValidationError(
					result,
					"Shader binding reflection contains an unnamed resource at " +
					BindingCoordinate(registerSpace, bindingIndex) + ".");
			}

			if (arraySize <= 0)
			{
				AddValidationError(
					result,
					"Shader binding \"" + name + "\" has invalid arraySize " +
					std::to_string(arraySize) + " at " +
					BindingCoordinate(registerSpace, bindingIndex) + ".");
			}

			const uint32_t setIndex = BindingPointMap::GetDescriptorSetIndex(registerSpace);
			const auto key = std::make_tuple(setIndex, registerSpace, bindingIndex, bindingType);
			if (const auto found = seenBindings.find(key); found != seenBindings.end())
			{
				if (found->second.name != name)
				{
					AddValidationError(
						result,
						"Shader binding reflection conflict at " +
						BindingCoordinate(registerSpace, bindingIndex) +
						": \"" + found->second.name + "\" and \"" + name +
						"\" map to the same descriptor slot.");
				}
				return;
			}

			seenBindings.emplace(key, SeenBinding{ name, bindingType });
		};

		for (const auto& constantBuffer : reflection.constantBuffers)
		{
			if (constantBuffer.byteSize == 0)
			{
				AddValidationError(
					result,
					"Shader constant buffer \"" + constantBuffer.name +
					"\" has zero byteSize at " +
					BindingCoordinate(constantBuffer.bindingSpace, constantBuffer.bindingIndex) + ".");
			}

			validateBinding(
				constantBuffer.name,
				BindingType::UniformBuffer,
				constantBuffer.bindingSpace,
				constantBuffer.bindingIndex,
				1);
		}

		for (const auto& property : reflection.properties)
		{
			if (property.kind == ShaderResourceKind::Value)
				continue;

			validateBinding(
				property.name,
				ToBindingType(property.kind),
				property.bindingSpace,
				property.bindingIndex,
				property.arraySize);
		}

		return result;
	}

	std::vector<RHIBindingLayoutDesc> BuildExplicitBindingLayoutDescsBySet(
		const ShaderReflection& reflection,
		std::string_view debugNamePrefix)
	{
		if (ValidateShaderBindingReflection(reflection).HasErrors())
			return {};

		uint32_t maxSetIndex = 0u;
		bool hasAnyBinding = false;

		for (const auto& constantBuffer : reflection.constantBuffers)
		{
			if (IsRendererOwnedObjectIndexConstantBuffer(constantBuffer))
				continue;

			maxSetIndex = std::max(maxSetIndex, BindingPointMap::GetDescriptorSetIndex(constantBuffer.bindingSpace));
			hasAnyBinding = true;
		}

		for (const auto& property : reflection.properties)
		{
			if (property.kind == ShaderResourceKind::Value)
				continue;

			maxSetIndex = std::max(maxSetIndex, BindingPointMap::GetDescriptorSetIndex(property.bindingSpace));
			hasAnyBinding = true;
		}

		if (!hasAnyBinding)
			return {};

		std::vector<RHIBindingLayoutDesc> layoutDescs(maxSetIndex + 1u);
		for (uint32_t setIndex = 0u; setIndex < layoutDescs.size(); ++setIndex)
		{
			layoutDescs[setIndex].debugName = debugNamePrefix.empty()
				? "ExplicitSet" + std::to_string(setIndex) + "BindingLayout"
				: std::string(debugNamePrefix) + ":Set" + std::to_string(setIndex) + "BindingLayout";
		}

		for (const auto& constantBuffer : reflection.constantBuffers)
		{
			if (IsRendererOwnedObjectIndexConstantBuffer(constantBuffer))
				continue;

			const uint32_t setIndex = BindingPointMap::GetDescriptorSetIndex(constantBuffer.bindingSpace);
			UpsertBindingLayoutEntry(
				layoutDescs[setIndex],
				constantBuffer.name,
				BindingType::UniformBuffer,
				setIndex,
				constantBuffer.bindingSpace,
				constantBuffer.bindingIndex,
				1u,
				constantBuffer.stageMask,
				0u);
		}

		for (const auto& property : reflection.properties)
		{
			if (property.kind == ShaderResourceKind::Value)
				continue;

			const uint32_t setIndex = BindingPointMap::GetDescriptorSetIndex(property.bindingSpace);
			const auto bindingType = ToBindingType(property.kind);
			UpsertBindingLayoutEntry(
				layoutDescs[setIndex],
				property.name,
				bindingType,
				setIndex,
				property.bindingSpace,
				property.bindingIndex,
				property.arraySize > 0 ? static_cast<uint32_t>(property.arraySize) : 1u,
				property.stageMask,
				ResolveResourceElementStride(bindingType, property.byteSize));
		}

		return layoutDescs;
	}

	std::vector<ShaderParameterGroupContract> BuildShaderParameterGroupContracts(
		const ShaderReflection& reflection,
		std::string_view debugNamePrefix)
	{
		if (ValidateShaderBindingReflection(reflection).HasErrors())
			return {};

		std::vector<ShaderParameterGroupContract> groups;
		groups.reserve(4u);
		for (const auto groupKind : {
			ShaderParameterGroupKind::Frame,
			ShaderParameterGroupKind::Material,
			ShaderParameterGroupKind::Object,
			ShaderParameterGroupKind::Pass })
		{
			const uint32_t registerSpace = GetShaderParameterGroupRegisterSpace(groupKind);
			const uint32_t descriptorSet = BindingPointMap::GetDescriptorSetIndex(registerSpace);
			groups.push_back({
				debugNamePrefix.empty()
					? std::string(GetShaderParameterGroupName(groupKind)) + "ShaderParameters"
					: std::string(debugNamePrefix) + ":" + GetShaderParameterGroupName(groupKind) + "ShaderParameters",
				groupKind,
				descriptorSet,
				registerSpace,
				true,
				{}
			});
		}

		auto findGroup = [&groups](const ShaderParameterGroupKind groupKind) -> ShaderParameterGroupContract&
		{
			auto found = std::find_if(
				groups.begin(),
				groups.end(),
				[groupKind](const ShaderParameterGroupContract& group)
				{
					return group.groupKind == groupKind;
				});
			return *found;
		};

		for (const auto& constantBuffer : reflection.constantBuffers)
		{
			if (IsRendererOwnedObjectIndexConstantBuffer(constantBuffer))
				continue;

			auto& group = findGroup(ToShaderParameterGroupKind(constantBuffer.bindingSpace));
			group.parameters.push_back(MakeShaderParameterBindingContract(
				constantBuffer.name,
				BindingType::UniformBuffer,
				constantBuffer.bindingSpace,
				constantBuffer.bindingIndex,
				1u,
				constantBuffer.stageMask,
				0u));
		}

		for (const auto& property : reflection.properties)
		{
			if (property.kind == ShaderResourceKind::Value)
				continue;

			auto& group = findGroup(ToShaderParameterGroupKind(property.bindingSpace));
			const auto bindingType = ToBindingType(property.kind);
			group.parameters.push_back(MakeShaderParameterBindingContract(
				property.name,
				bindingType,
				property.bindingSpace,
				property.bindingIndex,
				property.arraySize > 0 ? static_cast<uint32_t>(property.arraySize) : 1u,
				property.stageMask,
				ResolveResourceElementStride(bindingType, property.byteSize)));
		}

		return groups;
	}

	ShaderBindingValidationResult ValidateShaderParameterGroupResources(
		const std::vector<ShaderParameterGroupContract>& groups,
		const std::vector<ShaderParameterBindingResourceState>& resources)
	{
		ShaderBindingValidationResult result;

		auto findResource = [&resources](const ShaderParameterGroupKind groupKind, const ShaderParameterBindingContract& parameter)
			-> std::optional<ShaderParameterBindingResourceState>
		{
			const auto found = std::find_if(
				resources.begin(),
				resources.end(),
				[groupKind, &parameter](const ShaderParameterBindingResourceState& resource)
				{
					return resource.groupKind == groupKind &&
						resource.descriptorSet == parameter.descriptorSet &&
						resource.binding == parameter.binding &&
						resource.type == parameter.type &&
						resource.name == parameter.name;
				});

			if (found == resources.end())
				return std::nullopt;

			return *found;
		};

		for (const auto& group : groups)
		{
			for (const auto& parameter : group.parameters)
			{
				if (!group.required || !parameter.required)
					continue;

				const auto resource = findResource(group.groupKind, parameter);
				if (!resource.has_value() || !resource->hasResource)
				{
					AddValidationError(
						result,
						"Shader parameter binding missing required resource \"" +
						parameter.name + "\" in " + GetShaderParameterGroupName(group.groupKind) + " group.");
					continue;
				}

				if (resource->resourceVersion < resource->requiredVersion)
				{
					AddValidationError(
						result,
						"Shader parameter binding stale resource \"" +
						parameter.name + "\" in " + GetShaderParameterGroupName(group.groupKind) +
						" group: resourceVersion " + std::to_string(resource->resourceVersion) +
						" is older than requiredVersion " + std::to_string(resource->requiredVersion) + ".");
				}
			}
		}

		return result;
	}
}
