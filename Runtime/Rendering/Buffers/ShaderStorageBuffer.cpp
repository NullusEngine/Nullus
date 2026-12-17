#include "Rendering/Buffers/ShaderStorageBuffer.h"

NLS::Render::ShaderStorageBuffer::ShaderStorageBuffer()
{
}

NLS::Render::ShaderStorageBuffer::~ShaderStorageBuffer()
{
	m_explicitBuffer.reset();
}
