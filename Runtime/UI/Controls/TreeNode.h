#pragma once

#include "Reflection/Macros.h"

#include "UI/Core/UIElement.h"

// After UIElement.h, deliberately: that header includes its own generated header, which defines CURRENT_FILE_ID and
// leaves it defined. A GENERATED_BODY() reached before this include expands to UIElement's body instead of
// this class's, and the compiler reports it as an unknown override specifier at the constructor.
#include "Controls/TreeNode.generated.h"

namespace NLS::UI
{
// A row in a hierarchy: it holds children and shows them only while expanded.
//
// The expansion flag lives on UIElement because a document restores it from serialized state and a panel reads it
// through the element it was handed, but the RULE -- that a collapsed row keeps its children and hides them -- is this
// class's. It used to be a check on the type tag inside UIElement::ShouldRevealChildren, which meant a subclass could
// not be a tree row and a tree row could not be anything else.
CLASS(NLS_UI_API TreeNode final, ElementType("TreeNode")) : public UIElement
{
public:
    // Metaparser registration; expands to nothing in a normal build.
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new TreeNode(std::move(name), nodeGuid);
    }

    explicit TreeNode(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

    void SetText(std::string text) override;
    [[nodiscard]] const std::string& GetText() const override { return m_label; }


    // Reveals its children only while expanded. A leaf is never expanded -- there is nothing under it to show -- so a
    // row gains its disclosure mark from having children rather than from a flag it sets for itself.
    [[nodiscard]] bool ShouldRevealChildren() const override;

    // A click on a row expands or collapses it. Selection is deliberately not touched: which row is selected is a
    // panel-wide property, and a row that flipped its own flag could not know whether another row is still selected.
    void OnDefaultAction(UIEvent& event) override;

protected:
    void OnPaint(UiPaintContext& context) const override;

private:
    // Tells listeners the row's expansion changed.
    //
    // A copy of the same small routine Toggle and Slider carry. It duplicates a lambda inside
    // UIElement::PerformDefaultAction, which is reachable only from the base's own type branches -- the ones this
    // migration is deleting -- so a control that needs to notify cannot call it. Lifting it to a protected member is
    // the right fix and belongs with the deletion of those branches, not here.
    void NotifyValueChanged(UIEvent& source);
    std::string m_label;
};
} // namespace NLS::UI
