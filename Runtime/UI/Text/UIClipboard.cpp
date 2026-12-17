#include "UI/Text/UIClipboard.h"

namespace NLS::UI
{
namespace
{
    UIClipboard* g_clipboard = nullptr;
}

void UIClipboardSystem::Set(UIClipboard* clipboard)
{
    g_clipboard = clipboard;
}

UIClipboard* UIClipboardSystem::Get()
{
    return g_clipboard;
}
}
