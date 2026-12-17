#pragma once

#include "UI/Overlay/OverlayStack.h"
#include "UI/Overlay/PopupManager.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace NLS::UI
{
// Identifies what kind of content a caller is about to open. Used only for the
// builder signature; the kind itself lives on OverlayRequest.
using OverlayContentBuilder = std::function<std::unique_ptr<UIElement>()>;

// The shapes a panel actually needs, in one place.
//
// Why a thin wrapper over PopupManager instead of letting panels call the host
// directly: every call site would otherwise repeat the same four decisions --
// which kind, which anchor placement, which owner token, and what to do with the
// focus return -- and they would drift. A tooltip opened as a popup is exactly
// the kind of mistake that only shows up as a missing hit target much later.
//
// The declarator owns no state. It is a set of functions over a host the caller
// owns, so a host can be swapped (editor surface vs runtime canvas) without the
// call sites knowing.
class NLS_UI_API PopupDeclarator final
{
public:
    explicit PopupDeclarator(PopupManager& host);

    // A dropdown-style popup anchored to a widget: opens below when it fits, above
    // when it does not.
    //
    // `ownerToken` identifies the surface that owns the popup, so closing that
    // surface closes it. `focusReturn` is the widget focus should move back to
    // when the popup closes; pass null to leave focus alone.
    [[nodiscard]] uint64_t OpenPopup(UIElement& anchorElement, OverlayContentBuilder build,
        uint64_t ownerToken, UIElement* focusReturn = nullptr);

    // A popup that prefers to appear at the pointer rather than against a widget.
    // Used by context menus, where the anchor is the element the user right-clicked
    // but the placement is the click point.
    [[nodiscard]] uint64_t OpenContextMenu(UIElement& anchorElement, OverlayContentBuilder build,
        uint64_t ownerToken, NLS::Maths::Vector2 anchorPoint);

    // Presentation only: never takes a hit, never blocks, never moves focus.
    [[nodiscard]] uint64_t OpenTooltip(UIElement& anchorElement, OverlayContentBuilder build,
        uint64_t ownerToken);

    // Blocks everything beneath until closed. Only one modal may be open at a
    // time; opening a second closes the first, because a stack of modals is a
    // state the user cannot get out of with one click.
    [[nodiscard]] uint64_t OpenModal(OverlayContentBuilder build, uint64_t ownerToken,
        UIElement* focusReturn = nullptr);

    // The two things a host does with Escape and a click outside.
    bool DismissTopmost(EOverlayCloseReason reason);
    void DismissAll();

    [[nodiscard]] bool IsAnyOpen() const;
    [[nodiscard]] bool IsOpen(uint64_t overlayId) const;
    [[nodiscard]] uint64_t GetTopmostId() const;

    [[nodiscard]] PopupManager& GetHost() { return m_host; }
    [[nodiscard]] const PopupManager& GetHost() const { return m_host; }

private:
    PopupManager& m_host;
};
} // namespace NLS::UI
