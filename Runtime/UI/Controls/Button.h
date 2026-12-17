#pragma once

#include "UI/Controls/ButtonController.h"
#include "UI/Controls/Buttons/ButtonAppearance.h"
#include "UI/Core/UIElement.h"

// After UIElement.h, deliberately: that header pulls in its own generated header, which defines CURRENT_FILE_ID
// and leaves it defined. A GENERATED_BODY() reached before this include would expand to UIElement's body
// instead of this class's, and the compiler reports it as an unknown override specifier at the constructor.
#include "Controls/Button.generated.h"
#include "UI/UIDef.h"

#include "Reflection/Macros.h"
// The parser writes its output under Gen/, mirroring the source layout, so the include is rooted at the generated
// tree rather than beside this header. Gen/ is on the include path for the same reason.

#include <memory>
#include <string>

namespace NLS::UI
{
// A button: an element with a label, a gesture and an appearance.
//
// ---- Why this is a UIElement subclass now ------------------------------------
//
// Before, a button was `UIElement(UIElementType::Button, ...)` -- a type tag on a shared element whose behaviour lived
// in UIElement's own switches. Three things that cost:
//
//   Its click handling was one branch of a five-way switch in PerformDefaultAction, so adding a button-like control
//   meant editing that switch, and a control written outside UIElement.cpp could not have behaviour at all.
//
//   Its label was reached through SetText on the shared payload, which every element carried whether or not it drew
//   text.
//
//   Its intrinsic size came from a `textLike` list of five type tags in Measure, so a button that wrapped its label
//   differently could not say so.
//
// Now the three live here: MeasureContent decides the size a label needs, OnDefaultAction decides what a click
// means, and the label is this class's own data.
//
// ---- What is still shared, deliberately --------------------------------------
//
// The background fill, the hover highlight, the clip and the depth are painted by the base traversal before
// OnPaint runs. This control does not reproduce them. That is the division the whole refactor rests on: presentation
// that every element shares stays in the traversal, and only what makes this control itself lives here.
CLASS(NLS_UI_API Button, ElementType("Button")) : public UIElement
{
public:
    // Needed by the Metaparser for any CLASS-registered type. It expands to nothing in a normal build; the parser's
    // pass generates Button.generated.h and the linker finds the registered type through the generated cpp.
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new Button(std::move(name), nodeGuid);
    }

    Button(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
    ~Button() = default;

    Button(const Button&) = delete;
    Button& operator=(const Button&) = delete;

    // The label drawn on the button. Empty is a legitimate button -- an icon-only tool button -- rather than an
    // error, so setting it to nothing is allowed and simply draws no text.
    void SetButtonText(std::string text);
    void SetText(std::string text) override { SetButtonText(std::move(text)); }
    [[nodiscard]] const std::string& GetText() const override { return GetButtonText(); }
    [[nodiscard]] const std::string& GetButtonText() const { return m_text; }

    // What the button looks like in each state. Replaces the shared style's fill for the states this control
    // distinguishes; a caller that wants the plain element background leaves it default.
    void SetAppearanceOptions(const ButtonAppearanceOptions& appearance);
    [[nodiscard]] const ButtonAppearanceOptions& GetAppearanceOptions() const { return m_appearance; }

    // The behaviour: click mode, repeat pacing, what a keyboard activation does.
    //
    // `Synchronize` rather than a setter because the controller already owns this and does not reset a press in
    // progress: an undo arriving mid-press must not cancel the press the user is making.
    void SynchronizeBehaviour(const ButtonOptions& behaviour);
    [[nodiscard]] const ButtonOptions& GetBehaviour() const { return m_controller.GetOptions(); }

    // What the pointer did. Driven by the host or by the router, which is why these are explicit rather than read
    // from a global: a button in a test can be pressed without a window.
    [[nodiscard]] ControlResult OnPointerPress();
    [[nodiscard]] ControlResult OnPointerMove(const bool inside);
    [[nodiscard]] ControlResult OnPointerRelease(const bool inside);
    [[nodiscard]] ControlResult OnPointerAbort();
    // A keyboard activation, or a dialog's default button.
    [[nodiscard]] ControlResult Activate();

    // Advances repeat pacing. A host that does not call it is still correct, just without repeat.
    [[nodiscard]] ControlResult Tick(float deltaSeconds);

    [[nodiscard]] const ButtonController& GetController() const { return m_controller; }

protected:
    // A button's intrinsic size: the label the host set, not the text of a shared payload.
    [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;

    // What a click means to this control, and nothing else's.
    void OnDefaultAction(UIEvent& event) override;
    void OnPaint(UiPaintContext& context) const override;

private:
    // Reports that the button acted, which is the event a host subscribes to. Separate from the click event itself
    // because a click can be prevented by a listener and an activation is the control's own answer to one.
    void NotifyActivated(UIEvent& source);

    // The label, and the only part of a button that a document owns. The controller below is the gesture -- which
    // pointer is down, whether the press became a click -- and that is interaction state, so it is not a property:
    // a document that round-tripped a pressed button would restore a UI that believes the pointer is held down.
    PROPERTY(DisplayName("Label"), Getter(GetButtonText), Setter(SetButtonText))
    std::string m_text;
    ButtonAppearanceOptions m_appearance{};
    ButtonController m_controller{};
};
} // namespace NLS::UI
