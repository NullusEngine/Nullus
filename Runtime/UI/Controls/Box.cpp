#include "UI/Controls/Box.h"

namespace NLS::UI
{
Box::Box(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Box, std::move(name), nodeGuid)
{
    AddClass("box");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
}
}
