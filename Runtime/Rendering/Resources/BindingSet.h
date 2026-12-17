#pragma once

#include <memory>
#include <string>
#include <vector>

#include "Rendering/Resources/ResourceBinding.h"
#include "RenderDef.h"

namespace NLS::Render
{
	class NLS_RENDER_API BindingSet
	{
	public:
		void Clear();
		void SetLayout(const ResourceBindingLayout& layout);
		void SetSampler(const std::string& name, const SamplerDesc& sampler);
		void SetTexture(const std::string& name, const std::shared_ptr<RHITexture>& texture);
		void SetBuffer(const std::string& name, const std::shared_ptr<RHIBuffer>& buffer);
		const SamplerDesc* GetSampler(const std::string& name) const;

	private:
		std::vector<ResourceBindingEntry> m_entries;
	};
}
