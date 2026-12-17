#pragma once

#include <UI/Events/FocusManager.h>
#include <UI/Events/KeyboardRouter.h>
#include <UI/Events/PointerRouter.h>
#include <UI/Core/VisualPanel.h>

#include <UI/Rendering/UIDrawSnapshot.h>

#include <cstdint>
#include <memory>

namespace NLS::Editor
{
    // A core surface hosted in an ImGui panel window.
    //
    // A migrated panel needs the same four steps every frame: measure the window's content region, size the
    // panel from it, hand the panel this frame's tree, and draw the snapshot it produces. Repeating those in
    // each panel means each panel has to get them right -- and the first version of the third panel did not,
    // which is exactly the failure this exists to remove.
    //
    // The host owns the panel, so a panel that only wants to show a tree holds one member and one call. It
    // does not draw the tree: the caller builds the tree from its own data, because only the caller knows
    // what that data is.
    class CorePanelHost final
    {
    public:
        CorePanelHost();
        ~CorePanelHost();

        CorePanelHost(const CorePanelHost&) = delete;
        CorePanelHost& operator=(const CorePanelHost&) = delete;

        // The display scale this host lays out against: physical pixels per logical unit.
        //
        // PanelSettings documents width/height as logical size and dpiScale as that ratio, and
        // the layout engine multiplies the surface by it. A host that left the scale at 1 while
        // handing the panel framebuffer pixels would size its elements for a 1x display.
        //
        // The default stays 1 so callers that drive SetSurface directly keep their behaviour;
        // an editor that knows the window's scale calls SetDPI once.
        void SetDPI(float pixelsPerPoint)
        {
            m_dpi = pixelsPerPoint > 0.0f ? pixelsPerPoint : 1.0f;
        }
        [[nodiscard]] float GetDPI() const { return m_dpi; }
        // Size the panel from the current window's content region.
        //
        // Returns false when the window has no usable extent yet -- a window reports a few pixels on the frame
        // it opens, and laying a tree out in that sliver paints something nobody can see. A caller that gets
        // false should return without drawing.
        bool Measure();

        // Size the panel from an explicit surface instead of the current window.
        //
        // A host with no window -- a check driving this directly -- has to be able to state the surface it is
        // testing. The measured path and this one differ only in where the numbers come from, so the plumbing
        // under test is the same plumbing a panel uses.
        bool SetSurface(float width, float height, uint64_t frameId = 0u);

        // The extent Measure() resolved, for a tree builder that needs to lay itself out.
        float Width() const { return m_width; }
        float Height() const { return m_height; }
        // Where the panel sits in window space, which the overlay needs to place geometry the core laid out in its own
        // space. A panel's tree is arranged from its own origin, so geometry handed to the window without this offset
        // would land at the top-left of the window instead of inside the panel.
        float OriginX() const { return m_originX; }
        float OriginY() const { return m_originY; }
        // Install this frame's tree. A null tree leaves the previous one in place, which keeps a panel that
        // has nothing to show this frame from blanking.
        void SetRoot(std::unique_ptr<::NLS::UI::UIElement> root);

        // Build the frame without drawing it.
        //
        // The drawing step needs a window's draw list, which a check has none of; the frame it would draw is
        // the part worth asserting on -- node counts, glyph counts, geometry. Splitting them keeps the check
        // able to exercise everything except the final copy into ImGui.
        bool BuildFrame(::NLS::UI::UIDrawSnapshot& snapshot);

        // Route the mouse into the surface for this frame.
        //
        // The core handles hit testing, press capture and click detection; what it cannot know is where the
        // pointer is, so the host converts the window-space position into the tree's own logical space and
        // hands that over. Call it after SetRoot and before Draw, so the frame that shows the result is the
        // frame that acted on the click.
        //
        // The outcome names the element under the pointer and whether a press and its release completed on
        // the same one. A caller compares `hovered` against the elements it built to learn what was clicked;
        // the alternative, having a panel re-implement hit testing, is how a second input path starts
        // disagreeing with the core about which row is under the mouse.
        ::NLS::UI::PointerOutcome RoutePointer(bool pointerDown);

        // Route the pointer using this window's own hover and button state.
        //
        // Same routing as RoutePointer, but the press sample is suppressed unless the
        // pointer is actually over this window. A press that began elsewhere -- a drag
        // started in the scene view and released here -- must not count as a click on a
        // row of this panel, and every panel that wired this itself got the guard subtly
        // different.
        //
        // Returns the same outcome as RoutePointer so a caller compares `hovered` and
        // `clicked` exactly as before.
        ::NLS::UI::PointerOutcome RoutePointerInWindow();


        // Route a pointer sample at an explicit position, in the panel's own logical space.
        //
        // This is what makes the pointer path testable: the version above reads the mouse from the host, which a
        // check that has no window cannot supply. Everything else -- the press/release state machine, the
        // conversion against the measured origin, focus and click detection -- is the same code.
        ::NLS::UI::PointerOutcome RoutePointerAt(bool pointerDown, float x, float y);

        // Where the pointer currently is, in the panel's own logical space.
        //
        // A panel that opens something at the pointer -- a context menu, a tooltip -- needs the position on the frame
        // it opens, and the routed outcome does not carry it. This converts the same window-space mouse the routing
        // uses through the same origin, so a menu opened here sits where the click that opened it landed.
        [[nodiscard]] ::NLS::Maths::Vector2 GetPointerLocalPosition() const;

        // The gesture the last release completed: whether it was a click, a drop onto another element, or a drag.
        //
        // A panel that reorders or re-parents needs this distinction and cannot derive it from a click alone: a
        // press that travelled and ended on a different element is a drop, and treating it as a click would
        // reorder nothing while firing the source's click action.
        //
        // Valid until the next press, so a caller reads it on the frame its release returned.
        [[nodiscard]] const ::NLS::UI::PointerGesture& GetGesture() const
        {
            return m_pointerRouter.GetGesture();
        }

        // Route one key press or release into the surface.
        //
        // Keys go to the focused element, not to whatever is under the pointer: there is no pointer to aim at,
        // which is the whole reason focus is tracked. Call it only for the frame's key transitions, not for keys
        // that are held down, or a repeat becomes a stream of presses.
        //
        // Returns the delivery outcome. `consumed` tells a host not to also treat the key as an editor shortcut.
        ::NLS::UI::KeyboardOutcome RouteKey(::NLS::UI::UIEventType type,
            uint32_t keyCode, uint32_t modifiers, bool isRepeat = false);

        // Route committed text into the focused element. Separate from RouteKey because a text field treats
        // content differently from an intent: text is inserted, a key moves or deletes.
        ::NLS::UI::KeyboardOutcome RouteTextInput(std::string text);

        // Feed this window's typed characters and Backspace into the focused field.
        //
        // The platform queues a frame's characters in the host's input state, and that
        // queue is the only public way to read them -- the host's own widgets consume it
        // internally. A panel that wants the core's field to own the edit still has to
        // hand the characters over, and doing that per panel is the same block of code
        // repeated. Returns the number of characters delivered, so a caller can tell
        // whether this frame typed anything at all.
        //
        // Does nothing unless this window has focus: typing into a panel that is not the
        // active window is how a background panel steals a keystroke.
        uint32_t RouteWindowTextInput();

        // Whether this panel window is the active one. Every panel that reads a command
        // key has to ask this first, or a panel behind another would act on a keystroke
        // meant for the front one.
        [[nodiscard]] bool IsWindowFocused() const;

        // Whether the Shift modifier is held. Modifier state is not part of the key event
        // the router delivers, so a panel reading a key has to combine the two itself.
        [[nodiscard]] bool IsShiftHeld() const;

        // Whether the Ctrl modifier is held. The pair exists because a click plus a
        // modifier is how a selection decides between replace, toggle and extend.
        [[nodiscard]] bool IsCtrlHeld() const;

        // A command key pressed this frame in this window, ignoring repeats.
        //
        // Command keys are the ones the router does not deliver: it routes a key to the
        // focused element, which is right for typing and wrong for a shortcut that acts on
        // the panel as a whole. Returns false when this window is not focused, so a caller
        // does not have to test that separately -- the reason every old call site wrote the
        // two checks together.
        [[nodiscard]] bool IsCommandKeyPressed(::NLS::UI::ECommandKey key) const;

        // Whether the pointer is over this panel window and the right button was released.
        //
        // The core router tracks the left button only -- a press, a release and the click
        // between them. A panel opening a context menu needs the right button, and reading it
        // per panel repeats the window guard.
        [[nodiscard]] bool IsRightClickReleasedInWindow() const;

        // Whether the pointer is over this panel window. The router hit tests a position, not a
        // window, so a panel that needs to know whether the pointer is over its surface at all has
        // to ask the window manager.
        [[nodiscard]] bool IsPointerOverWindow() const;

        // Whether the left button was double-clicked this frame over this window.
        [[nodiscard]] bool IsLeftDoubleClickedInWindow() const;



        // True when the focused element wants text, so a host can decide whether printable characters belong to
        // the surface or to an editor shortcut.
        [[nodiscard]] bool WantsTextInput() const
        {
            return ::NLS::UI::KeyboardRouter::WantsTextInput(m_focus);
        }

        // Moves focus to the next or previous focusable element, wrapping at the ends.
        bool FocusNext();
        bool FocusPrevious();

        [[nodiscard]] ::NLS::UI::UIElement* GetFocused() const { return m_focus.GetFocused(); }

        // Finds the element carrying `identity` in the tree this frame built, or null when there is none.
        //
        // A panel that needs to read a control back -- a search field's text, say -- cannot hold the pointer across
        // frames: SetRoot replaces the whole tree, so a pointer kept from the previous frame names freed memory.
        // Looking it up again after the frame is built is what keeps the reference valid for exactly as long as the
        // tree lives, and it costs one walk of a tree the panel already built.
        [[nodiscard]] ::NLS::UI::UIElement* FindByIdentity(uint64_t identity) const;

        // The root of the tree this frame holds, or null before one was set.
        //
        // A panel that builds most of its tree in one call and then attaches something on top -- a context menu, an
        // overlay -- needs the root to add to. Reaching it through FindByIdentity would mean giving the root an
        // identity it does not have.
        [[nodiscard]] ::NLS::UI::UIElement* GetRoot() const;

    private:
        std::unique_ptr<::NLS::UI::VisualPanel> m_panel;
        ::NLS::UI::PointerRouter m_pointerRouter;
        ::NLS::UI::FocusManager m_focus;
        ::NLS::UI::KeyboardRouter m_keyboard;
        float m_width = 0.0f;
        float m_height = 0.0f;
        // Where the surface landed when it was measured. Kept from Measure() rather than read again at draw
        // time: the layout a tree is built against and the rect it is painted into have to be the same rect.
        float m_originX = 0.0f;
        float m_originY = 0.0f;
        ::NLS::UI::PanelSettings m_settings;
        // Physical pixels per logical unit, applied to every surface this host states.
        float m_dpi = 1.0f;
    };
}
