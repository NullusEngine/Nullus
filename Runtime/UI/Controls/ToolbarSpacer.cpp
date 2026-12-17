#include "UI/Controls/ToolbarSpacer.h"

namespace NLS::UI
{
ToolbarSpacer::ToolbarSpacer(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::ToolbarSpacer, std::move(name), nodeGuid)
{
    AddClass("toolbar-spacer");
    SetInteractive(false);
    SetFocusable(false);
}

Maths::Vector2 ToolbarSpacer::MeasureContent(const Maths::Vector2 availableContentSize) const
{
    return { m_width, availableContentSize.y };
}
}
