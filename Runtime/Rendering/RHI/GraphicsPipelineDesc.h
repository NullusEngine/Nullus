#pragma once

#include "Rendering/RHI/RHITypes.h"
#include "Rendering/ShaderCompiler/ShaderCompilationTypes.h"
#include "Rendering/Settings/EPrimitiveMode.h"
#include "Rendering/Settings/ECullFace.h"
#include "Rendering/Settings/EComparaisonAlgorithm.h"
#include "RenderDef.h"

#include <memory>
#include <vector>

namespace NLS::Render
{
	struct ShaderReflection;
}

namespace NLS::Render
{
	struct NLS_RENDER_API DepthStencilStateDesc
	{
		bool depthTest = true;
		bool depthWrite = true;
		NLS::Render::EComparaisonAlgorithm depthCompare = NLS::Render::EComparaisonAlgorithm::LESS;
	};

	struct NLS_RENDER_API RasterStateDesc
	{
		bool culling = true;
		NLS::Render::ECullFace cullFace = NLS::Render::ECullFace::BACK;
	};

	struct NLS_RENDER_API BlendStateDesc
	{
		bool enabled = false;
		bool colorWrite = true;
	};

	struct NLS_RENDER_API ShaderStageDesc
	{
		ShaderCompilationStage stage = ShaderCompilationStage::Vertex;
		ShaderTargetPlatform targetPlatform = ShaderTargetPlatform::Unknown;
		std::string entryPoint = "main";
		std::vector<uint8_t> bytecode;
	};

	struct NLS_RENDER_API PipelineLayoutDesc
	{
		uint32_t uniformBufferBindingCount = 0;
		uint32_t sampledTextureBindingCount = 0;
		uint32_t samplerBindingCount = 0;
		uint32_t storageBufferBindingCount = 0;
	};

	struct NLS_RENDER_API AttachmentLayoutDesc
	{
		std::vector<TextureFormat> colorAttachmentFormats;
		TextureFormat depthAttachmentFormat = TextureFormat::Depth24Stencil8;
		uint32_t sampleCount = 1;
		bool hasDepthAttachment = true;
	};

	struct NLS_RENDER_API GraphicsPipelineDesc
	{
		std::vector<ShaderStageDesc> shaderStages;
		std::shared_ptr<const NLS::Render::ShaderReflection> reflection;
		PipelineLayoutDesc layout;
		AttachmentLayoutDesc attachmentLayout;
		RasterStateDesc rasterState;
		DepthStencilStateDesc depthStencilState;
		BlendStateDesc blendState;
		NLS::Render::EPrimitiveMode primitiveMode = NLS::Render::EPrimitiveMode::TRIANGLES;
		int gpuInstances = 1;
	};
}
