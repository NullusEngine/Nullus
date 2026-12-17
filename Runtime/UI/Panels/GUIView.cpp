#include "UI/Panels/GUIView.h"

namespace NLS::UI
{
GUIView::GUIView(std::string identity, std::string title)
    : m_identity(std::move(identity))
    , m_title(title.empty() ? m_identity : std::move(title))
    , m_backend(std::make_unique<DefaultWindowBackend>())
{
}

GUIView::~GUIView() = default;

void GUIView::SetBackend(std::unique_ptr<IWindowBackend> backend)
    {
        if (backend)
            m_backend = std::move(backend);
    }

    void GUIView::SetRect(const NLS::Maths::Rect& rect)
{
    m_rect = rect;
}

void GUIView::SetDPI(const float pixelsPerPoint)
{
    m_dpi = pixelsPerPoint > 0.0f ? pixelsPerPoint : 1.0f;
}

void GUIView::SetRoot(std::unique_ptr<UIElement> root)
{
    if (auto* panel = m_backend->GetPanel())
    {
        panel->SetRoot(std::move(root));
        m_input.SetRoot(panel->GetRoot());
    }
}

UIElement* GUIView::GetRoot() const
{
    const auto* panel = m_backend->GetPanel();
    return panel != nullptr ? panel->GetRoot() : nullptr;
}

bool GUIView::BuildFrame(NLS::UI::UIDrawSnapshot& snapshot, const uint64_t frameId, const bool rebuildContent)
{
    m_backend->SetViewport(m_rect.width, m_rect.height, m_dpi, frameId);
    const bool repainted = rebuildContent ? m_backend->Repaint() : m_backend->RepaintCurrentContent();
    if (!repainted)
        return false;
    snapshot = m_backend->GetSnapshot();
    return true;
}

bool GUIView::ProcessEvent(const EntityId entityId, const UIInputEvent& input)
{
    if (entityId != m_backend->GetEntityId())
        return false;
    return Dispatch(input);
}

bool GUIView::Dispatch(const UIInputEvent& input)
{
    if (m_rect.width <= 0.0f || m_rect.height <= 0.0f)
        return false;

    if (input.position.x < m_rect.x || input.position.x > m_rect.x + m_rect.width ||
        input.position.y < m_rect.y || input.position.y > m_rect.y + m_rect.height)
        return false;

    UIInputEvent local = input;
    local.position = { input.position.x - m_rect.x, input.position.y - m_rect.y };
    return m_input.Dispatch(local);
}

void GUIView::CancelInput()
{
    m_input.CancelInput();
}
}
