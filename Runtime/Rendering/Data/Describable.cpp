#include "Rendering/Data/Describable.h"

void NLS::Render::Describable::ClearDescriptors()
{
    m_primary.reset();
    m_additional.reset();
}
