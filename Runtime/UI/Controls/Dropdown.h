#pragma once

#include "Reflection/Macros.h"

#include "UI/Controls/ControlResult.h"
#include "UI/Core/UIElement.h"

// After UIElement.h, deliberately: that header includes its own generated header, which defines CURRENT_FILE_ID and
// leaves it defined. A GENERATED_BODY() reached before this include expands to UIElement's body instead of
// this class's, and the compiler reports it as an unknown override specifier at the constructor.
#include "Controls/Dropdown.generated.h"
#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

#include <functional>
#include <string>
#include <vector>

namespace NLS::UI
{
class UIElement;

// What a dropdown is told to show, separate from what it is doing.
struct DropdownOptions
{
    // The options, in the order they appear. Indices are positions in this list, so a host that reorders its
    // options reorders the ids too -- which is why the controller reports an index rather than an id.
    std::vector<std::string> items;
    // The chosen option index, or -1 for nothing chosen. Negative rather than zero-as-default because an empty
    // dropdown has to be able to say "nothing selected", and zero would misreport it as the first option.
    int32_t selected = -1;
    ControlOptions control{};
    // How many rows the open list shows before it scrolls. Zero means all of them, which is right for a short
    // list and wrong for a long one -- a list of two hundred options has to be bounded or it covers the surface.
    uint32_t visibleRowCount = 0u;
    /// @brief Text for an unselected field, including a mixed value or a mask summary.
    std::string placeholder;
    /// @brief Checked rows for a mask or other multiple-choice menu.
    std::vector<bool> checkedRows;
};

// A dropdown: a field that shows the chosen option and opens a list of the others.
//
// ---- What this used to be ---------------------------------------------------
//
// A controller with no element, beside a UIElement whose ElementDropdownData payload held the items, the chosen
// index and the open flag. Its own comment described the split exactly: "The behaviour already exists on UIElement
// -- SetDropdownItems, SetDropdownSelected, SetDropdownOpen, the row hit test, and ChooseDropdownRow -- because the
// element is what a document populates. What the element does not do is answer the questions a host asks across a
// frame". Two objects, one of which owned the state and the other of which owned its meaning.
//
// ---- What it is now ---------------------------------------------------------
//
// A UIElement subclass holding both. The list is drawn by the control, and it is the one control whose paint
// deliberately reaches outside its own rectangle: an open dropdown covers what is below it, which is what makes it
// usable. Its rows therefore carry a sort key above everything else rather than the element's own depth, and its hit
// test returns a row for a point below the field -- both of which are the control's business and could not be
// expressed while the behaviour lived in a class that did not draw.
CLASS(NLS_UI_API Dropdown, ElementType("Dropdown")) : public UIElement
{
public:
    // Reflection registration is emitted for this control.
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new Dropdown(std::move(name), nodeGuid);
    }

    Dropdown(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
    ~Dropdown() = default;

    using PopupStateChanged = std::function<void(std::string_view, const NLS::Maths::Rect&, bool)>;
    static void SetGlobalPopupStateChangedCallback(PopupStateChanged callback);

    Dropdown(const Dropdown&) = delete;
    Dropdown& operator=(const Dropdown&) = delete;

    // Takes the host's current options. Does not close an open list: a model reload that arrives while the user is
    // choosing must not take the list away from under the pointer.
    [[nodiscard]] ControlResult Synchronize(const DropdownOptions& options);

    [[nodiscard]] const DropdownOptions& GetOptions() const { return m_options; }
    [[nodiscard]] const std::vector<std::string>& GetItems() const { return m_options.items; }
    [[nodiscard]] int32_t GetSelected() const { return m_options.selected; }
    [[nodiscard]] bool IsOpen() const { return m_open; }

    // Sets the options, the selection and the open state through the same paths a click takes, so a document that
    // populates an element and a user who chooses cannot end up in different states.
    void SetDropdownItems(std::vector<std::string> items);
    void SetDropdownSelected(int32_t index);
    void SetDropdownOpen(bool open);

    // The chosen option's text, or an empty string when nothing is chosen. A host drawing the closed field wants the
    // text, not the index.
    [[nodiscard]] std::string GetSelectedText() const;

    // Opens or closes the list. Reported so a caller can publish a frame even when nothing else changed.
    [[nodiscard]] ControlResult SetOpen(bool open);
    // Opens the list if it is closed and closes it if it is open. What a press on the field does.
    [[nodiscard]] ControlResult ToggleOpen();

    // The press landed on the field itself, so the list toggles. Returns `changed` when the open state flipped.
    [[nodiscard]] ControlResult OnFieldPressed();

    // The pointer was released over the field. Distinct from the press because a dropdown that opened on press and
    // then closed on release would never stay open; a host that got both must be able to tell them apart.
    [[nodiscard]] ControlResult OnFieldReleased();

    // An option row was chosen. Returns `changed` when the selection actually moved -- a click on the row already
    // chosen closes the list and reports no selection change, which is what makes it not count as a commit.
    [[nodiscard]] ControlResult ChooseRow(int32_t index);

    // The list was dismissed by a click elsewhere or by Escape. Reports `changed` only when the list was open.
    [[nodiscard]] ControlResult Dismiss();

    // Whether the item list is longer than the rows the open list shows, so a host knows to scroll it.
    [[nodiscard]] bool NeedsScrolling() const;

    /**
     * @brief Hit test the open list in the field's parent layout space.
     * @param point Position relative to the parent content origin.
     * @return Option index or -1 outside the visible rows.
     */
    [[nodiscard]] int32_t HitTestDropdownRow(NLS::Maths::Vector2 point) const;
    /**
     * @brief Hit test the open list after ancestor scrolling.
     * @param point Position on the owning surface.
     * @return Option index or -1 outside the visible rows.
     */
    [[nodiscard]] int32_t HitTestSurfaceRow(NLS::Maths::Vector2 point) const;

protected:
    // A dropdown's intrinsic height is one row plus the list it may open, so a field dropped into a column without a
    // size still shows one option.
    [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;

    void OnPaint(UiPaintContext& context) const override;

    /**
     * @brief Scroll the open option list without moving the parent viewport.
     * @param delta Signed wheel travel.
     * @return Whether the open list consumed the wheel.
     */
    bool HandleWheel(double delta) override;

    // A click on the field toggles the list; choosing an option is a separate act.
    void OnDefaultAction(UIEvent& event) override;

private:
    friend class UIInputRouter;

    /// @brief Restores an already open popup on a rebuilt field without notifying the host twice.
    /// @param hoveredRow Previously hovered option or -1 if none was hovered.
    void RestorePopup(int32_t hoveredRow);

    // Reports the new selection. Separate from the click because a listener can prevent one.
    void NotifyValueChanged(UIEvent& source);

    // The chosen index, reflected over the options struct the parser does not descend into. SetDropdownSelected already
    // returns void and clamps out-of-range indices, so it is the property's setter as it stands -- no wrapper needed.
    // The open flag beside it is not a property: whether the list is currently showing is interaction state.
    PROPERTY(DisplayName("Selected"), Getter(GetSelected), Setter(SetDropdownSelected))
    DropdownOptions m_options{};

    bool m_open = false;
    int32_t m_hoveredRow = -1;
    int32_t m_firstVisibleRow = 0;
    std::function<void(bool)> m_popupStateChanged;
};
} // namespace NLS::UI
