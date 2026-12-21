#include "UI/Panels/Panel.h"

#include <algorithm>

#include "UI/Controls/TextField.h"
#include "UI/Core/IdentityScope.h"
#include "UI/Core/PanelStylePool.h"
#include "UI/Core/VisualPanel.h"
#include "UI/Events/UIInputRouter.h"

#include <utility>

namespace NLS::UI
{
struct Panel::ContentSurface
{
    VisualPanel panel;
    UIInputRouter input;
    PanelStylePool::Storage spareStyles;
    bool pendingFocusLoss = false;
};

Panel::Panel(PanelSpec spec)
    : m_spec(std::move(spec))
{
    // An unnamed panel still needs an identity: focus and the host's layout are keyed by it, and two panels
    // that both answered to "" would fight over focus. The name is the natural fallback.
    if (m_spec.identity.empty())
        m_spec.identity = m_spec.name;

    m_contentIdentity = IdentityScope::CombineName(m_spec.identity);
}

Panel::~Panel() = default;

void Panel::MarkContentDirty()
{
    ++m_contentRevision;
}

uint64_t Panel::SynchronizeContent()
{
    if (m_synchronizing)
        return m_contentRevision;

    m_synchronizing = true;
    m_nextDependency = 0;
    try
    {
        PrepareContent();
    }
    catch (...)
    {
        m_synchronizing = false;
        throw;
    }
    m_synchronizing = false;
    if (m_nextDependency != m_dependencies.size())
    {
        m_dependencies.resize(m_nextDependency);
        MarkContentDirty();
    }
    return m_contentRevision;
}

void Panel::SetName(std::string name)
{
    // Only the visible name changes. The identity is what focus and layout are keyed by, so a rename must not
    // lose either -- the old panel type rebuilt its ImGui label from the name and had exactly that problem.
    if (m_spec.name == name)
        return;
    m_spec.name = std::move(name);
    MarkContentDirty();
}

void Panel::SetDock(const EPanelDock dock)
{
    if (m_spec.dock == dock)
        return;
    m_spec.dock = dock;
    if (dock != EPanelDock::Floating)
        m_floatingGroup.clear();
    MarkContentDirty();
}

void Panel::Open()
{
    SetOpened(true);
}

void Panel::Close()
{
    // The user closing a panel, which runs the close handlers: from the user's side the panel is gone.
    CloseInternal(true, false);
}

void Panel::SetOpened(const bool opened)
{
    // A host changing visibility, which does NOT run the close handlers. The distinction is the point of having
    // both entries: a host hiding a panel while it computes something must not look to a handler like the user
    // discarded what the panel was holding. Before this split, SetOpened(false) and Close() were the same call
    // and the contract in the header was a comment the implementation did not honour.
    CloseInternal(false, opened);
}

void Panel::CloseInternal(const bool runCloseHandlers, const bool opened)
{
    if (m_spec.opened == opened)
        return;

    if (!opened) CancelLocalInput();
    m_spec.opened = opened;
    MarkContentDirty();
    OnOpenChanged(opened);

    // The handler runs after the state is updated, so a handler that reads the panel sees the new value.
    if (opened)
    {
        if (m_onOpened)
            m_onOpened();
        return;
    }

    // Closing a focused panel leaves focus on a hidden panel, which then swallows keyboard input. The panel
    // cannot move focus itself -- it does not know the others -- but it can stop claiming it. This happens
    // whether the close came from the user or the host: a hidden panel must not hold focus either way.
    if (m_focused)
        SetFocused(false);

    if (runCloseHandlers && m_onClosed)
        m_onClosed();
}

void Panel::Focus()
{
    if (!IsOpened()) return;
    if (m_registry) m_registry->SetFocused(GetIdentity());
    else SetFocused(true);
}

void Panel::SetFocused(const bool focused)
{
    if (m_focused == focused)
        return;

    m_focused = focused;
    if (m_surface)
        m_surface->pendingFocusLoss = !focused;
    MarkContentDirty();
    OnFocusChanged(focused);
}

void Panel::SetRect(NLS::Maths::Rect rect)
{
    m_rect = rect;
}

bool Panel::WantsTextInput() const
{
    const auto* focused = m_surface ? m_surface->input.GetFocusedElement() : nullptr;
    return IsOpened() && IsFocused() && focused && focused->AcceptsTextInput();
}

Maths::Rect Panel::GetTextInputRect() const
{
    const auto* focused = IsOpened() && m_surface ? m_surface->input.GetFocusedElement() : nullptr;
    const auto* field = dynamic_cast<const TextField*>(focused);
    return field ? field->GetCaretRect() : Maths::Rect{};
}

bool Panel::HasPointerCapture() const
{
    return IsOpened() && m_surface && m_surface->input.HasPointerCapture();
}

bool Panel::WantsPointerWrap() const
{
    return IsOpened() && m_surface && m_surface->input.WantsPointerWrap();
}

bool Panel::HasPointerCapture(const uint32_t pointerId) const
{
    return IsOpened() && m_surface && m_surface->input.HasPointerCapture(pointerId);
}

bool Panel::HasActivePointerInteraction() const
{
    return IsOpened() && m_surface &&
        (m_surface->input.HasPointerCapture() || m_surface->input.HasPointerDown());
}

bool Panel::HasActivePointerInteraction(const uint32_t pointerId) const
{
    return IsOpened() && m_surface &&
        (m_surface->input.HasPointerCapture(pointerId) || m_surface->input.HasPointerDown(pointerId));
}

void Panel::SetHovered(const bool hovered)
{
    m_hovered = hovered;
}

std::unique_ptr<UIElement> Panel::BuildContent(float, float)
{
    return nullptr;
}

bool Panel::BuildFrameAt(const float width, const float height, const uint64_t frameId,
    NLS::UI::UIDrawSnapshot& output)
{
    return RepaintAt(width, height, frameId, output);
}

bool Panel::RepaintAt(const float width, const float height, const uint64_t frameId,
    NLS::UI::UIDrawSnapshot& output)
{
    return BuildLocalFrame(width, height, frameId, output);
}

bool Panel::RepaintExistingContentAt(const float width, const float height, const uint64_t frameId,
    NLS::UI::UIDrawSnapshot& output)
{
    if (!IsOpened() || !m_surface || width <= 0.0f || height <= 0.0f)
        return false;

    m_surface->panel.SetSettings({ width, height, 1.0f, frameId });
    return m_surface->panel.BuildFrame(output);
}

void Panel::Render(const std::function<void(const NLS::UI::UIRenderCommand&)>& visitor)
{
    if (m_surface)
        m_surface->panel.GetRenderTree().Render(visitor);
}

VisualPanel* Panel::GetVisualPanel()
{
    return m_surface ? &m_surface->panel : nullptr;
}

void Panel::SetStyleSheet(std::shared_ptr<const UIStyleSheet> styleSheet)
{
    m_styleSheet = std::move(styleSheet);
    MarkContentDirty();
    if (m_surface)
        m_surface->panel.SetStyleSheet(m_styleSheet);
}

bool Panel::DispatchAt(const UIInputEvent& input)
{
    return DispatchLocal(input);
}

bool Panel::WasLastKeyConsumed() const
{
    return m_surface != nullptr && m_surface->input.WasLastKeyConsumed();
}

void Panel::SetCursorChangedCallback(std::function<void(UICursor)> callback)
{
    m_cursorChangedCallback = std::move(callback);
    if (m_surface)
        m_surface->input.SetCursorChangedCallback(m_cursorChangedCallback);
}

UICursor Panel::GetHoveredCursor() const
{
    return m_surface ? m_surface->input.GetHoveredCursor() : UICursor::Default;
}

UICursor Panel::GetCursorAt(const NLS::Maths::Vector2 position) const
{
    if (!m_surface || !IsOpened())
        return UICursor::Default;
    // A captured control decides the pointer wherever it is. Reading the hovered element instead
    // made the cursor revert the moment the pointer left the control that owns the gesture, which
    // is exactly when the user needs the drag cursor to stay.
    if (const auto* capture = m_surface->input.GetPointerCaptureElement())
        return capture->GetStyle().cursor;
    const auto* target = m_surface->input.HitTest(position);
    return target ? target->GetStyle().cursor : UICursor::Default;
}

UIElement* Panel::GetHoveredElement() const
{
    return m_surface ? m_surface->input.GetHoveredElement() : nullptr;
}

void Panel::CancelInputAt()
{
    CancelLocalInput();
}

bool Panel::BuildLocalFrame(float width, float height, uint64_t frameId, UIDrawSnapshot& output)
{
    if (!IsOpened() || width <= 0.0f || height <= 0.0f)
        return false;

    // A sibling window can gain focus before this window drains its earlier IME commits.
    if (m_surface && std::exchange(m_surface->pendingFocusLoss, false))
        m_surface->input.ClearFocus();

    const auto revision = SynchronizeContent();
    auto* root = m_surface ? m_surface->panel.GetRoot() : nullptr;
    const bool sameSize = m_builtContentWidth == width && m_builtContentHeight == height;
    PanelStylePool styles(m_surface ? &m_surface->spareStyles : nullptr);
    if (root && sameSize && revision == m_builtContentRevision)
        UpdateContent(*root, width, height);

    if (!root || !sameSize || m_contentRevision != m_builtContentRevision)
    {
        // A request raised during construction must survive until the next pass.
        const auto buildingRevision = m_contentRevision;
        auto content = BuildContent(width, height);
        if (!content)
        {
            m_surface.reset();
            return false;
        }
        if (!m_surface)
        {
            m_surface = std::make_unique<ContentSurface>();
            m_surface->panel.SetStyleSheet(m_styleSheet);
            m_surface->input.SetCursorChangedCallback(m_cursorChangedCallback);
        }
        m_surface->panel.SetFrameRoot(std::move(content), true);
        m_surface->input.SetRoot(m_surface->panel.GetRoot());
        m_builtContentRevision = buildingRevision;
        m_builtContentWidth = width;
        m_builtContentHeight = height;
    }
    else if (root->IsLayoutDirty())
    {
        m_surface->panel.GetTree().RefreshRegistry();
        m_surface->input.SetRoot(root);
    }

    m_surface->panel.SetSettings({width, height, 1.0f, frameId});
    if (const auto identity = std::exchange(m_requestedContentFocus, 0u))
        if (auto* element = m_surface->panel.GetTree().FindByIdentity(identity))
            m_surface->input.Focus(element);

    const bool built = m_surface->panel.BuildFrame(output);
    m_surface->spareStyles = styles.TakeSpare();
    return built;
}

bool Panel::DispatchLocal(const UIInputEvent& input)
{
    return IsOpened() && m_surface && m_surface->input.Dispatch(input);
}

void Panel::CancelLocalInput()
{
    if (m_surface) m_surface->input.CancelInput();
}

void Panel::OnOpenChanged(const bool)
{
}

void Panel::OnFocusChanged(const bool)
{
}

PanelRegistry::PanelRegistry() = default;
PanelRegistry::~PanelRegistry() = default;

Panel& PanelRegistry::Add(std::unique_ptr<Panel> panel)
{
    Panel& reference = *panel;
    panel->m_registry = this;
    m_panels.push_back(std::move(panel));
    return reference;
}

Panel* PanelRegistry::Find(const std::string_view identity)
{
    for (const auto& panel : m_panels)
    {
        if (panel->GetIdentity() == identity)
            return panel.get();
    }
    return nullptr;
}

const Panel* PanelRegistry::Find(const std::string_view identity) const
{
    for (const auto& panel : m_panels)
    {
        if (panel->GetIdentity() == identity)
            return panel.get();
    }
    return nullptr;
}

Panel* PanelRegistry::GetFocused()
{
    if (m_focusedIdentity.empty())
        return nullptr;
    auto* panel = Find(m_focusedIdentity);
    return panel && panel->IsOpened() && panel->IsFocused() ? panel : nullptr;
}

Panel* PanelRegistry::GetPointerCapture(const uint32_t pointerId) const
{
    for (const auto& panel : m_panels)
        if (panel->HasPointerCapture(pointerId))
            return panel.get();
    return nullptr;
}

void PanelRegistry::SetFocused(const std::string_view identity)
{
    // Only one panel holds focus. Clearing the previous one first keeps a host that assigns focus every frame
    // from leaving two panels believing they are focused.
    if (Panel* current = GetFocused(); current != nullptr && current->GetIdentity() == identity)
        return;

    if (Panel* previous = GetFocused(); previous != nullptr)
        previous->SetFocused(false);

    m_focusedIdentity.clear();
    if (Panel* next = Find(identity); next != nullptr && next->IsOpened())
    {
        m_focusedIdentity = next->GetIdentity();
        next->SetFocused(true);
    }
}

void PanelRegistry::ClearFocus()
{
    if (Panel* previous = GetFocused(); previous != nullptr)
        previous->SetFocused(false);

    m_focusedIdentity.clear();
}

void PanelRegistry::ForEachOpen(const std::function<void(Panel&)>& visit)
{
    if (!visit)
        return;

    for (const auto& panel : m_panels)
    {
        if (panel->IsOpened())
            visit(*panel);
    }
}

bool PanelRegistry::Remove(const std::string_view identity)
{
    const auto found = std::find_if(
        m_panels.begin(), m_panels.end(),
        [identity](const std::unique_ptr<Panel>& panel)
        {
            return panel && panel->GetIdentity() == identity;
        });

    if (found == m_panels.end())
        return false;

    // Focus is dropped rather than moved. Which panel the user expects next is a host decision; inventing one here
    // would make a docked editor and a floating one behave differently for a reason neither asked for.
    if (!m_focusedIdentity.empty() && m_focusedIdentity == identity)
        m_focusedIdentity.clear();

    m_panels.erase(found);
    return true;
}

void PanelRegistry::Clear()
{
    m_focusedIdentity.clear();
    m_panels.clear();
}
} // namespace NLS::UI
