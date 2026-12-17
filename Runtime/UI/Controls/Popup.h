#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Overlay/PopupManager.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <functional>
#include <memory>

namespace NLS::UI
{
class UIElement;

// What a popup is told to show, separate from what it is doing.
struct PopupOptions
{
    // The element the popup points at. Null means a popup that has nothing to anchor to -- a modal, or one the
    // caller positions itself -- which the manager treats as placing it at the surface instead.
    UIElement* anchor = nullptr;
    OverlayPlacement placement{};
    // How the popup is dismissed. A popup a host closes on any click and one it keeps until the user picks are the
    // same overlay with, literally, a different answer here.
    bool closeOnOutsideClick = true;
    bool closeOnEscape = true;
    // Whether the popup takes focus when it opens. A tooltip does not; a menu does.
    bool takeFocus = true;
};

// A popup: the overlay a Control opens, held as a control rather than as a manager call.
//
// PopupManager owns the stack, the placement flipping and the geometry merge -- it is the host every overlay goes
// through. What it does not do is hold a popup's own lifecycle: whether this popup is open, which element it is
// anchored to, what content it currently shows, and when a click outside it should close it. A host that called
// the manager directly would keep that state itself, and every host would keep it slightly differently.
//
// So this owns the lifecycle and delegates the mechanics. It never paints and never routes input: the manager
// answers which overlay owns a point, and the surface host decides when to ask -- this answers whether the popup
// should still be up.
class NLS_UI_API Popup final
{
public:
    Popup();
    ~Popup();

    Popup(const Popup&) = delete;
    Popup& operator=(const Popup&) = delete;

    // Takes the host's current options. Does not close an open popup: a model reload that arrives while the user
    // is choosing must not take the popup away from under the pointer.
    void Synchronize(const PopupOptions& options);

    [[nodiscard]] const PopupOptions& GetOptions() const { return m_options; }
    [[nodiscard]] bool IsOpen() const { return m_open; }

    // The id the manager gave this popup when it opened, or zero. Reported so a host that also keeps overlays
    // opened by others can tell which one this is.
    [[nodiscard]] uint64_t GetOverlayId() const { return m_overlayId; }

    // Opens the popup with `content`. The content is moved into the overlay tree; the popup keeps no reference to
    // it, because the tree's lifetime is the manager's once it has taken it.
    //
    // Returns what it meant. A popup already open with the same anchor reports nothing changed -- opening twice
    // must not produce two overlays.
    [[nodiscard]] ControlResult Open(std::unique_ptr<UIElement> content, PopupManager& manager,
        uint64_t ownerToken = 0u);

    // Replaces the content of an open popup. What a caller does when its data changed but the popup should stay up
    // -- editing an item in a dropdown's list must not close the list.
    [[nodiscard]] ControlResult ReplaceContent(std::unique_ptr<UIElement> content, PopupManager& manager);

    // Closes the popup. Returns what it meant; closing one that is already closed reports nothing.
    [[nodiscard]] ControlResult Close(PopupManager& manager, EOverlayCloseReason reason = EOverlayCloseReason::Programmatic);

    // The user pressed outside the popup. Closes it when the options say to, and does nothing otherwise, so a
    // caller that routes every click cannot close a popup the host marked as sticky.
    [[nodiscard]] ControlResult OnOutsideClick(PopupManager& manager);

    // Escape arrived while the popup was up.
    [[nodiscard]] ControlResult OnEscape(PopupManager& manager);

    // The manager no longer holds this popup -- it was closed by something else, or its owner was destroyed.
    // Called by the host so the popup's own state does not claim to be open after the overlay is gone.
    void OnOverlayClosed();

private:
    PopupOptions m_options{};
    bool m_open = false;
    uint64_t m_overlayId = 0u;
};
} // namespace NLS::UI
