#include "UI/Controls/ToolbarToggle.h"

#include "UI/Controls/Buttons/ButtonAppearance.h"
#include "UI/Controls/ControlGeometry.h"

#include <algorithm>
#include <array>

namespace NLS::UI
{
ToolbarToggle::ToolbarToggle(std::string name, const NLS::Guid nodeGuid)
    : ToolbarButton(std::move(name), nodeGuid)
{
    ButtonOptions options;
    options.mode = EButtonMode::Toggle;
    SynchronizeBehaviour(options);
}

void ToolbarToggle::SetToggled(const bool toggled)
{
    if (IsToggled() == toggled)
        return;
    auto options = GetController().GetOptions();
    options.toggledOn = toggled;
    SynchronizeBehaviour(options);
    MarkPaintDirtyForElement();
}

bool ToolbarToggle::IsToggled() const
{
    return GetController().IsToggledOn();
}

void ToolbarToggle::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;

    const auto rect = context.ToSurface(GetLayoutRect());
    const auto appearance = ResolveButtonAppearance(
        GetController(), IsHovered(), GetStyle().enabled, GetAppearanceOptions());
    if ((appearance.toggled || appearance.held) && rect.width > 0.0f && rect.height > 0.0f)
    {
        const float opacity = (std::clamp)(GetStyle().opacity, 0.0f, 1.0f);
        const std::array<float, 4> surface{
            appearance.background.r, appearance.background.g, appearance.background.b,
            appearance.background.a * opacity };
        AddRoundedRect(
            context.Snapshot(),
            rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
            (std::min)(3.0f, (std::min)(rect.width, rect.height) * 0.5f),
            surface, context.GetClipIndex(), static_cast<uint64_t>(context.GetDepth()));
    }

    ToolbarButton::OnPaint(context);
}
}
