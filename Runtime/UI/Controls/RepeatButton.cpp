#include "UI/Controls/RepeatButton.h"

namespace NLS::UI
{
RepeatButton::RepeatButton(std::string name, const NLS::Guid nodeGuid)
    : Button(std::move(name), nodeGuid)
{
    ButtonOptions options = GetBehaviour();
    options.mode = EButtonMode::Repeat;
    SynchronizeBehaviour(options);
    AddClass("repeat-button");
}
}
