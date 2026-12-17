#include "UI/Core/UIModalState.h"

namespace NLS::UI
{
namespace
{
uint32_t g_modalDepth = 0u;
}

void UIModalState::Push()
{
    ++g_modalDepth;
}

void UIModalState::Pop()
{
    if (g_modalDepth > 0u)
        --g_modalDepth;
}

bool UIModalState::IsModal()
{
    return g_modalDepth > 0u;
}

uint32_t UIModalState::GetDepth()
{
    return g_modalDepth;
}
} // namespace NLS::UI
