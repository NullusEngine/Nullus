#pragma once

#include <UI/Core/UIElement.h>

#include <string>

namespace NLS::Editor
{
// The overlay canvas is built from containers, not loose overlay frames. This element is the
// editor-side container chrome: it owns the continuous background, border and (later)
// container header/scroll behaviour, while the overlay frames are laid on top as siblings.
enum class OverlayContainerKind : uint8_t
{
    Toolbar,
    Column,
    DynamicPanel,
    Floating
};

class OverlayContainerElement final : public UI::UIElement
{
public:
    OverlayContainerElement(OverlayContainerKind kind, std::string name, bool horizontal = false);
    ~OverlayContainerElement() override = default;

    OverlayContainerElement(const OverlayContainerElement&) = delete;
    OverlayContainerElement& operator=(const OverlayContainerElement&) = delete;

    [[nodiscard]] OverlayContainerKind GetKind() const { return m_kind; }
    [[nodiscard]] bool IsHorizontal() const { return m_horizontal; }

private:
    OverlayContainerKind m_kind = OverlayContainerKind::Toolbar;
    bool m_horizontal = false;
};
} // namespace NLS::Editor
