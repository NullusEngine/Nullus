#include "Rendering/Resources/ShaderParameterMetadata.h"

namespace NLS::Render
{
    std::vector<ShaderParameterStruct> ShaderRootParameterMetadata::ToParameterStructs() const
    {
        return groups;
    }
}
