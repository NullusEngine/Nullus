#include "Rendering/RHI/Core/RHIResource.h"

namespace NLS::Render
{
    bool RHITexture::RequiresExternalClearValueMessageFilter() const
    {
        return false;
    }
}
