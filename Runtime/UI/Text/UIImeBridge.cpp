#include "UI/Text/UIImeBridge.h"

namespace NLS::UI
{
namespace
{
    UIImeBridge* g_bridge = nullptr;
}

void UIImeBridgeSystem::Set(UIImeBridge* bridge)
{
    g_bridge = bridge;
}

UIImeBridge* UIImeBridgeSystem::Get()
{
    return g_bridge;
}
}
