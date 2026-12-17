#pragma once

#include <type_traits>

#include <Debug/Logger.h>

#include "Rendering/Resources/Material.h"

namespace NLS::Render
{
	template<typename T>
	inline void Material::Set(const std::string& p_key, const T& p_value)
	{
        std::lock_guard lock(m_runtimeMutex);
        if (HasShader())
		{
			if (m_parameterBlock.Contains(p_key) || EnsureMaterialParameterExists(p_key))
			{
				if (const auto* currentValue = m_parameterBlock.TryGet(p_key);
					currentValue != nullptr && currentValue->type() == typeid(T))
				{
					if constexpr (std::is_pointer_v<T> ||
						std::is_arithmetic_v<T> ||
						std::is_enum_v<T>)
					{
						if (std::any_cast<T>(*currentValue) == p_value)
							return;
					}
				}
				m_parameterBlock.Set(p_key, std::any(p_value));
				InvalidateExplicitBindingSetCache();
			}
		}
		else
		{
			NLS_LOG_ERROR("Material Set failed: No attached shader");
		}
	}

	template<typename T>
	inline const T& Material::Get(const std::string p_key) const
	{
		return std::any_cast<const T&>(m_parameterBlock.Data().at(p_key));
	}
}
