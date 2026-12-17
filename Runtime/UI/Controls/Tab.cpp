#include "UI/Controls/Tab.h"
#include "UI/Controls/Button.h"

namespace NLS::UI
{
Tab::Tab(std::string name, const NLS::Guid nodeGuid)
    : Button(std::move(name), nodeGuid)
{
    AddClass("tab");
    AddClass("ui-tab");
}

void Tab::SetSelected(const bool selected)
{
    if (m_selected == selected)
        return;
    m_selected = selected;
    if (selected)
        AddClass("tab--selected");
    else
        RemoveClass("tab--selected");
    MarkPaintDirty();
}

void Tab::SetCloseable(const bool closeable)
{
    if (m_closeable == closeable)
        return;
    m_closeable = closeable;
    if (!closeable)
    {
        if (m_closeButton != nullptr)
        {
            auto* parent = m_closeButton->GetParent();
            if (parent != nullptr)
                parent->RemoveChild(*m_closeButton);
            m_closeButton = nullptr;
        }
        return;
    }
    auto close = std::make_unique<Button>("x");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.size = { 18.0f, 18.0f };
    // Pinned to the tab's right edge: the close glyph belongs at the end of the title, not over
    // its start. The right-edge position (mask bit 2) keeps it there at any tab width, and the
    // top edge (bit 1) centres it in the 22px tab -- via the edge mask, not offsetMin, whose
    // non-zero y would also pin the left edge at 0 and defeat the right pin.
    layout.positionEdgeMask = (1u << 1u) | (1u << 2u);
    layout.positionEdges.y = 2.0f;
    layout.positionEdges.z = 2.0f;
    close->SetLayout(layout);
    close->AddClass("tab__close");
    close->AddEventListener(UIEventType::Click, [this](UIEvent& event)
    {
        if (OnClose)
            OnClose(*this);
        event.consumed = true;
    });
    m_closeButton = &AddChild(std::move(close));
    m_closeButton->SetName("tab-close");
}
}
