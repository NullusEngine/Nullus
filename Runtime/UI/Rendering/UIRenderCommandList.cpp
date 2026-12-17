#include "UI/Rendering/UIRenderCommandList.h"

#include <utility>

namespace NLS::UI
{
void UIRenderCommandList::Clear()
{
    m_commands.clear();
}

void UIRenderCommandList::Add(UIRenderCommand command)
{
    m_commands.push_back(std::move(command));
}

std::vector<UIRenderCommand> UIRenderCommandList::TakeCommands()
{
    return std::move(m_commands);
}

void UIRenderCommandList::SetCommands(std::vector<UIRenderCommand> commands)
{
    m_commands = std::move(commands);
}

void UIRenderCommandList::Replay(const std::function<void(const UIRenderCommand&)>& visitor) const
{
    if (!visitor)
        return;
    for (const auto& command : m_commands)
        visitor(command);
}
}
