#include "UI/Controls/TreeNode.h"

#include "UI/Text/UITextPaint.h"

namespace NLS::UI
{
TreeNode::TreeNode(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::TreeNode, std::move(name), nodeGuid)
{
    SetInteractive(true);
}

void TreeNode::SetText(std::string text)
{
    if (m_label == text)
        return;
    m_label = std::move(text);
    MarkLayoutDirty();
    MarkPaintDirtyForElement();
}

bool TreeNode::ShouldRevealChildren() const
{
    return IsExpanded();
}

void TreeNode::OnPaint(UiPaintContext& context) const
{
    PaintTextRun(context, *this, m_label);
}

void TreeNode::OnDefaultAction(UIEvent& event)
{
    if (event.type != UIEventType::Click)
        return;

    // A leaf has nothing to reveal, so it does nothing to its expansion either; toggling it would flip a flag that can
    // never show anything. That is why the rule is "has children" rather than "is a tree node": the tag said the second
    // thing and the behaviour needed the first.
    if (GetChildren().empty())
        return;

    SetExpanded(!IsExpanded());
    NotifyValueChanged(event);
    event.consumed = true;
}

void TreeNode::NotifyValueChanged(UIEvent& source)
{
    UIEvent changed = source;
    changed.type = UIEventType::ValueChanged;
    changed.target = this;
    changed.currentTarget = this;
    changed.phase = UIEventPhase::Target;
    changed.consumed = false;
    changed.defaultPrevented = false;
    changed.propagationStopped = false;
    InvokeEventListeners(changed, true);
    InvokeEventListeners(changed, false);
}
} // namespace NLS::UI
