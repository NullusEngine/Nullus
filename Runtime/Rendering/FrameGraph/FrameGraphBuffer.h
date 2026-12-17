#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "RenderDef.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/RHITypes.h"

namespace NLS::Render
{
	struct NLS_RENDER_API FrameGraphBuffer
	{
			static constexpr uint32_t kIndirectRead = 1u;
		// FrameGraph internal buffer descriptor - kept separate from Formal RHI types
		// because FrameGraph needs 'type' and 'usage' fields that map to RHI concepts
		struct Desc
		{
			size_t size = 0;
			NLS::Render::BufferType type = NLS::Render::BufferType::ShaderStorage;
			NLS::Render::BufferUsage usage = NLS::Render::BufferUsage::DynamicDraw;
			std::string debugName;
				NLS::Render::BufferUsageFlags additionalUsage = NLS::Render::BufferUsageFlags::None;
		};

		bool ownsResource = false;
		// True when this transient buffer came from (and returns to) the pool.
		bool pooledTransient = false;
		std::shared_ptr<NLS::Render::RHIBuffer> explicitBuffer;

		FrameGraphBuffer() = default;
		~FrameGraphBuffer() = default;

		static FrameGraphBuffer WrapExternal(std::shared_ptr<NLS::Render::RHIBuffer> externalBuffer)
		{
			FrameGraphBuffer buffer;
			buffer.ownsResource = false;
			buffer.explicitBuffer = std::move(externalBuffer);
			return buffer;
		}

		void create(const Desc& desc, void* allocator);
		void destroy(const Desc& desc, void* allocator);
		void preRead(const Desc& desc, uint32_t flags, void* context);
		void preWrite(const Desc& desc, uint32_t flags, void* context);

		static std::string toString(const Desc& desc);
	};
}
