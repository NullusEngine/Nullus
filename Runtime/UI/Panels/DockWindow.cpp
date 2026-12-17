#include "UI/Panels/DockWindow.h"

#include "UI/Panels/DockArea.h"
#include "UI/Panels/GUIView.h"
#include "UI/Panels/SplitView.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace NLS::UI
{
DockWindow::DockWindow(std::string identity, const bool mainWindow)
    : m_identity(std::move(identity))
    , m_mainWindow(mainWindow)
{
}

void DockWindow::SetRoot(std::unique_ptr<DockView> root)
{
    if (m_root != nullptr && m_root->IsSplitView())
        static_cast<SplitView*>(m_root.get())->ClearSplitterCursorRecursive();
    m_maximizedArea.reset();
    m_root = std::move(root);
    if (m_root != nullptr)
    {
        m_root->SetParent(nullptr);
        m_root->SetWindow(this);
        SetRect(m_rect);
    }
}

std::unique_ptr<DockView> DockWindow::TakeRoot()
{
    if (m_root != nullptr && m_root->IsSplitView())
        static_cast<SplitView*>(m_root.get())->ClearSplitterCursorRecursive();
    m_maximizedArea.reset();
    std::unique_ptr<DockView> root = std::move(m_root);
    if (root != nullptr)
    {
        root->SetParent(nullptr);
        root->SetWindow(nullptr);
    }
    return root;
}

void DockWindow::SetRect(const NLS::Maths::Rect& rect)
{
    m_rect = rect;
    // DockArea reserves its borders inside the window only for a floating window pane:
    // 2px on the floating top edge and on the outer sides and bottom. A standalone or embedded
    // window lays its root out over the whole rectangle.
    NLS::Maths::Rect content = rect;
    if (m_floatingBorder)
    {
        constexpr float kBorder = 2.0f;
        content.x += kBorder;
        content.y += kBorder;
        content.width = (std::max)(0.0f, content.width - kBorder * 2.0f);
        content.height = (std::max)(0.0f, content.height - kBorder * 2.0f);
    }
    if (m_root != nullptr)
        m_root->SetRect(content);
    UpdateMaximizedArea();
}

void DockWindow::SetDPI(const float pixelsPerPoint)
{
    if (m_root != nullptr)
        m_root->SetDPI(pixelsPerPoint);
    if (m_maximizedArea)
        m_maximizedArea->SetDPI(pixelsPerPoint);
}

bool DockWindow::BuildFrame(NLS::UI::UIDrawSnapshot& snapshot, const uint64_t frameId)
{
    if (auto maximized = m_maximizedArea)
    {
        UpdateMaximizedArea();
        const auto& areaRect = maximized->GetRect();
        bool painted = false;
        if (m_mainWindow && m_root != nullptr)
        {
            if (m_workspaceView != nullptr)
                m_workspaceView->SetVisible(false);
            painted = m_root->BuildFrame(snapshot, frameId);
            if (m_workspaceView != nullptr)
                m_workspaceView->SetVisible(true);
        }
        snapshot.AddQuad(areaRect.x, areaRect.y, areaRect.x + areaRect.width, areaRect.y + areaRect.height, {0.145f, 0.15f, 0.17f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 0u);
        return maximized->BuildFrame(snapshot, frameId) || painted;
    }
    return m_root != nullptr && m_root->BuildFrame(snapshot, frameId);
}

bool DockWindow::Dispatch(const UIInputEvent& input)
{
    // A tab drag, a splitter drag and a captured pointer keep receiving events after the pointer
    // leaves the area that owns them. The split tree only routes points inside its children, so
    // those continuations have to go back to the source view directly.
    if (auto* splitter = FindActiveSplitterView(); splitter != nullptr)
        return splitter->Dispatch(input);
    if (auto* dragArea = FindActiveTabDragArea(); dragArea != nullptr)
        return dragArea->Dispatch(input);
    if (auto maximized = m_maximizedArea)
    {
        UpdateMaximizedArea();
        if (maximized->IsTabMenuOpen() || maximized->HasActivePointerInteraction(input.pointerId)
            || maximized->GetSelectedAt(input.position) != nullptr)
            return maximized->Dispatch(input);
    }
    if (auto* captureArea = FindPointerInteractionArea(input.pointerId); captureArea != nullptr)
        return captureArea->Dispatch(input);
    return m_root != nullptr && m_root->Dispatch(input);
}

void DockWindow::CollectAreas(std::vector<DockArea*>& areas) const
{
    if (m_root == nullptr)
        return;
    if (m_root->IsDockArea())
        areas.push_back(static_cast<DockArea*>(m_root.get()));
    else if (m_root->IsSplitView())
        static_cast<SplitView*>(m_root.get())->CollectAreas(areas);
}

DockArea* DockWindow::GetFirstArea() const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    return areas.empty() ? nullptr : areas.front();
}

DockArea* DockWindow::FindAreaAt(const NLS::Maths::Vector2 point) const
{
    if (m_root == nullptr)
        return nullptr;
    if (m_root->IsDockArea())
    {
        auto* area = static_cast<DockArea*>(m_root.get());
        const auto& rect = area->GetRect();
        const bool inside = point.x >= rect.x && point.x <= rect.x + rect.width && point.y >= rect.y && point.y <= rect.y + rect.height;
        return inside ? area : nullptr;
    }
    return m_root->IsSplitView() ? static_cast<SplitView*>(m_root.get())->FindAreaAt(point) : nullptr;
}

DockArea* DockWindow::FindAreaContaining(const GUIView& view) const
{
    if (m_root == nullptr)
        return nullptr;
    if (m_root->IsDockArea())
    {
        auto* area = static_cast<DockArea*>(m_root.get());
        return area->ContainsPane(view) ? area : nullptr;
    }
    return m_root->IsSplitView() ? static_cast<SplitView*>(m_root.get())->FindAreaContaining(view) : nullptr;
}

bool DockWindow::ContainsPane(const GUIView& view) const
{
    return FindAreaContaining(view) != nullptr;
}

GUIView* DockWindow::GetSelectedAt(const NLS::Maths::Vector2 point) const
{
    if (m_maximizedArea && m_maximizedArea->GetSelectedAt(point))
        return GetMaximizedView();
    auto* area = FindAreaAt(point);
    return area != nullptr ? area->GetSelectedAt(point) : nullptr;
}

std::size_t DockWindow::GetPaneCount() const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    std::size_t count = 0u;
    for (const auto* area : areas)
        count += area != nullptr ? area->GetPaneCount() : 0u;
    return count;
}

GUIView* DockWindow::GetPane(const std::size_t index) const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    std::size_t remaining = index;
    for (auto* area : areas)
    {
        if (area == nullptr)
            continue;
        const std::size_t count = area->GetPaneCount();
        if (remaining < count)
            return area->GetPane(remaining);
        remaining -= count;
    }
    return nullptr;
}

bool DockWindow::DockPane(GUIView& view, const DockDropZone zone, DockArea* target)
{
    if (zone == DockDropZone::None)
        return false;
    if (target == nullptr)
        target = GetFirstArea();
    if (target == nullptr)
    {
        auto area = std::make_unique<DockArea>(m_identity + "/root");
        if (m_root != nullptr && m_root->IsSplitView())
        {
            // The window already owns a tree (the main window's chrome). Add a workspace leaf
            // instead of replacing the root, or the editor would lose its fixed panes.
            auto* root = static_cast<SplitView*>(m_root.get());
            auto& reference = root->AddChild(std::move(area), static_cast<std::size_t>(-1), 1.0f);
            target = static_cast<DockArea*>(&reference);
        }
        else
        {
            target = area.get();
            target->AddPane(view);
            target->Select(target->GetPaneCount() - 1u);
            SetRoot(std::move(area));
            return true;
        }
    }

    DockArea* source = FindAreaContaining(view);
    auto movePane = [&view](DockArea* from) -> std::unique_ptr<GUIView>
    {
        if (from == nullptr)
            return nullptr;
        auto owned = from->TakePane(view);
        if (owned == nullptr)
            (void)from->DetachPane(view);
        return owned;
    };

    if (target->GetPaneCount() == 0u)
    {
        auto owned = movePane(source);
        if (owned != nullptr)
            target->AddPane(std::move(owned));
        else
            target->AddPane(view);
        (void)target->Select(target->GetPaneCount() - 1u);
        if (source != nullptr)
            PruneEmptyAreas(*source);
        return true;
    }

    if (zone == DockDropZone::Center)
    {
        if (source == target)
        {
            (void)target->Select(target->IndexOfPane(view));
            return true;
        }
        auto owned = movePane(source);
        if (owned != nullptr)
            target->AddPane(std::move(owned));
        else
            target->AddPane(view);
        (void)target->Select(target->GetPaneCount() - 1u);
        if (source != nullptr)
            PruneEmptyAreas(*source);
        return true;
    }

    // A single-pane area cannot be split by its own tab: ignores that drop, and releasing
    // there floats the pane instead.
    if (source == target && target->GetPaneCount() <= 1u)
        return false;

    const bool before = zone == DockDropZone::Left || zone == DockDropZone::Top;
    const bool wantsVertical = zone == DockDropZone::Top || zone == DockDropZone::Bottom;
    const DockSplitOrientation wanted = wantsVertical ? DockSplitOrientation::Vertical : DockSplitOrientation::Horizontal;

    auto ownedPane = movePane(source);
    auto newArea = std::make_unique<DockArea>(m_identity + "/drop-" + std::to_string(GetPaneCount()));
    if (ownedPane != nullptr)
        newArea->AddPane(std::move(ownedPane));
    else
        newArea->AddPane(view);
    newArea->Select(0u);

    const auto preview = target->GetPaneDropPreviewRect(zone);
    const float axis = wantsVertical ? target->GetRect().height : target->GetRect().width;
    const float wantedSize = wantsVertical ? preview.height : preview.width;
    const float share = axis > 0.0f ? (std::min)(wantedSize / axis, 1.0f) : 0.5f;

    SplitView* parent = target->GetParent();
    if (parent == nullptr)
    {
        auto oldRoot = TakeRoot();
        auto split = std::make_unique<SplitView>(wanted);
        if (before)
        {
            split->AddChild(std::move(newArea), static_cast<std::size_t>(-1), share);
            split->AddChild(std::move(oldRoot), static_cast<std::size_t>(-1), 1.0f - share);
        }
        else
        {
            split->AddChild(std::move(oldRoot), static_cast<std::size_t>(-1), 1.0f - share);
            split->AddChild(std::move(newArea), static_cast<std::size_t>(-1), share);
        }
        SetRoot(std::move(split));
    }
    else
    {
        parent->SplitChild(*target, std::move(newArea), wanted, before, share);
    }

    if (source != nullptr)
        PruneEmptyAreas(*source);
    return true;
}

bool DockWindow::RemovePane(GUIView& view)
{
    auto* area = FindAreaContaining(view);
    if (area == nullptr)
        return false;
    area->DetachPane(view);
    PruneEmptyAreas(*area);
    return true;
}

void DockWindow::PruneEmptyAreas(DockArea& area)
{
    if (area.GetPaneCount() != 0u)
        return;
    SplitView* parent = area.GetParent();
    if (parent == nullptr)
    {
        if (m_root.get() == &area)
            m_root.reset();
        return;
    }
    (void)parent->RemoveChild(area);
    while (parent != nullptr && parent->GetChildCount() == 0u)
    {
        // The workspace split view is the host's layout container: pruning it away leaves the
        // host dereferencing a destroyed tree on the next Sync. Empty leaves prune; the
        // container the window was told to treat as workspace stays even when it is empty.
        if (parent == m_workspaceView)
            break;
        SplitView* grandParent = parent->GetParent();
        if (grandParent == nullptr)
        {
            if (m_root.get() == parent)
                m_root.reset();
            break;
        }
        (void)grandParent->RemoveChild(*parent);
        parent = grandParent;
    }
}

void DockWindow::ToggleMaximize(GUIView& view)
{
    if (!ContainsPane(view))
        return;
    m_maximizeChanged = true;
    if (GetMaximizedView() == &view)
    {
        m_maximizedArea.reset();
        if (auto* area = FindAreaContaining(view))
            area->SetRect(area->GetRect());
        return;
    }

    auto maximized = std::make_shared<DockArea>(m_identity + "/maximized");
    maximized->SetWindow(this);
    if (m_root)
        maximized->SetDPI(m_root->GetDPI());
    maximized->SetTabStripVisible(true);
    maximized->SetShowWindowMenuButton(IsMainWindow());
    maximized->SetTabActionAllowed([]
                                   { return false; });
    maximized->SetPaneClosableProvider([](const GUIView&)
                                       { return false; });
    if (!IsMainWindow())
    {
        maximized->SetWindowControlsVisible(true);
        maximized->SetWindowControlHandler([this](DockArea::WindowControl control)
                                           {
            if (m_windowControl)
                m_windowControl(static_cast<DockWindowControl>(control)); });
    }
    maximized->AddPane(view);
    m_maximizedArea = std::move(maximized);
    UpdateMaximizedArea();
}

GUIView* DockWindow::GetMaximizedView() const
{
    return m_maximizedArea ? m_maximizedArea->GetSelected() : nullptr;
}

void DockWindow::UpdateMaximizedArea()
{
    if (!m_maximizedArea)
        return;
    m_maximizedArea->SetTabHeight(m_tabHeight);
    m_maximizedArea->SetTabFontSize(m_tabFontSize);
    m_maximizedArea->SetRect(m_maximizeArea.width > 0.0f && m_maximizeArea.height > 0.0f ? m_maximizeArea : m_rect);
}

bool DockWindow::ConsumeMaximizeChange()
{
    const bool changed = m_maximizeChanged;
    m_maximizeChanged = false;
    return changed;
}

DockArea* DockWindow::FindActiveTabDragArea() const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    for (auto* area : areas)
        if (area != nullptr && area->IsTabDragActive())
            return area;
    return nullptr;
}

DockArea* DockWindow::FindPointerInteractionArea(const uint32_t pointerId) const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    for (auto* area : areas)
        if (area != nullptr && area->HasActivePointerInteraction(pointerId))
            return area;
    return nullptr;
}

bool DockWindow::IsTabDragActive() const
{
    return FindActiveTabDragArea() != nullptr;
}

bool DockWindow::IsDraggingTab() const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    for (auto* area : areas)
        if (area != nullptr && area->IsDraggingTab())
            return true;
    return false;
}

bool DockWindow::IsSplitterDragging() const
{
    return const_cast<DockWindow*>(this)->FindActiveSplitterView() != nullptr;
}

bool DockWindow::UpdateSplitterCursorHover(const NLS::Maths::Vector2 point, const bool pointerOverWindow)
{
    if (m_root == nullptr || !m_root->IsSplitView())
        return false;
    auto* root = static_cast<SplitView*>(m_root.get());
    auto* owner = FindActiveSplitterView();
    if (!owner && pointerOverWindow && !IsMaximized() && !IsTabDragActive())
        owner = root->FindSplitterHoverOwner(point);
    if (owner)
        owner->UpdateSplitterCursor();
    else
        root->ClearSplitterCursorRecursive();
    return owner != nullptr;
}

SplitView* DockWindow::FindActiveSplitterView()
{
    if (m_root == nullptr || !m_root->IsSplitView())
        return nullptr;
    return static_cast<SplitView*>(m_root.get())->FindActiveSplitterView();
}

void DockWindow::CancelSplitterDrag()
{
    if (m_root != nullptr && m_root->IsSplitView())
        static_cast<SplitView*>(m_root.get())->CancelSplitterDrag();
}

DockDropZone DockWindow::GetDragPreviewZone() const
{
    if (auto* area = FindActiveTabDragArea())
        return area->GetDragPreviewZone();
    return DockDropZone::None;
}

NLS::Maths::Rect DockWindow::GetDragPreviewRect() const
{
    if (auto* area = FindActiveTabDragArea())
        return area->GetDragPreviewRect();
    return {};
}

void DockWindow::CancelTabDrag()
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    for (auto* area : areas)
        if (area != nullptr)
            area->CancelTabDrag();
}
} // namespace NLS::UI
