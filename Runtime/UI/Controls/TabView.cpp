#include "UI/Controls/TabView.h"

#include "UI/Controls/Tab.h"
#include "UI/Controls/Button.h"
#include <cmath>

namespace NLS::UI
{
TabView::TabView(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::TabView, std::move(name), nodeGuid)
{
    AddClass("tab-view");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Vertical;
    layout.align = UIAlign::Stretch;
    SetLayout(layout);

    auto tabBar = std::make_unique<UIElement>(UIElementType::Panel, "tab-bar");
    UILayoutParams tabLayout;
    tabLayout.mode = UILayoutMode::Stack;
    tabLayout.direction = UIStackDirection::Horizontal;
    // tab strip is a single 17px texture row; 22px leaves the glyph line its room
    // without the loose 26px the bar had.
    tabLayout.size = { 0.0f, 22.0f };
    tabBar->SetLayout(tabLayout);
    tabBar->AddClass("tab-view__bar");
    m_tabBar = &AddChild(std::move(tabBar));

    auto pageHost = std::make_unique<UIElement>(UIElementType::Panel, "tab-pages");
    UILayoutParams pageLayout;
    pageLayout.mode = UILayoutMode::Stack;
    pageLayout.direction = UIStackDirection::Vertical;
    pageLayout.align = UIAlign::Stretch;
    pageHost->SetLayout(pageLayout);
    pageHost->AddClass("tab-view__pages");
    m_pageHost = &AddChild(std::move(pageHost));
}

void TabView::SetTabBarOverflow(const bool enabled)
{
    m_overflowEnabled = enabled;
    RefreshOverflow();
}

void TabView::SetMaxVisibleTabs(const uint32_t count)
{
    m_maxVisibleTabs = count;
    RefreshOverflow();
}

void TabView::SetOverflowMenuOpen(const bool open)
{
    if (m_overflowMenu != nullptr)
        m_overflowMenu->SetVisible(open);
}

void TabView::RefreshOverflow()
{
    if (m_overflowMenu == nullptr)
    {
        auto menu = std::make_unique<UIElement>(UIElementType::Panel, "tab-overflow-menu");
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.offsetMin = { 0.0f, 24.0f };
        layout.size = { 180.0f, 24.0f };
        layout.clipChildren = true;
        menu->SetLayout(layout);
        menu->AddClass("tab-view__overflow-menu");
        m_overflowMenu = &AddChild(std::move(menu));
        m_overflowMenu->SetVisible(false);
    }
    m_overflowItems.clear();
    m_overflowMenu->ClearChildren();
    const bool overflow = m_overflowEnabled && m_maxVisibleTabs > 0u && m_tabs.size() > m_maxVisibleTabs;
    for (uint32_t index = 0u; index < m_tabs.size(); ++index)
        m_tabs[index]->SetVisible(!overflow || index < m_maxVisibleTabs);
    if (overflow)
    {
        if (m_overflowTabButton == nullptr)
        {
            auto more = std::make_unique<Button>("more");
            UILayoutParams layout;
            layout.size = { 40.0f, 22.0f };
            more->SetLayout(layout);
            more->AddClass("tab-view__overflow");
            more->AddEventListener(UIEventType::Click, [this](UIEvent& event)
            {
                SetOverflowMenuOpen(!m_overflowMenu->GetStyle().visible);
                event.consumed = true;
            });
            m_overflowTabButton = &static_cast<Button&>(m_tabBar->AddChild(std::move(more)));
        }
        m_overflowTabButton->SetVisible(true);
        const uint32_t hidden = static_cast<uint32_t>(m_tabs.size() - m_maxVisibleTabs);
        UILayoutParams menuLayout = m_overflowMenu->GetLayout();
        menuLayout.size.y = static_cast<float>(hidden) * 18.0f;
        m_overflowMenu->SetLayout(menuLayout);
        for (uint32_t index = m_maxVisibleTabs; index < m_tabs.size(); ++index)
        {
            auto item = std::make_unique<Button>(m_tabs[index]->GetButtonText());
            UILayoutParams layout;
            layout.mode = UILayoutMode::Absolute;
            layout.size = { 180.0f, 18.0f };
            layout.offsetMin = { 0.0f, static_cast<float>(index - m_maxVisibleTabs) * 18.0f };
            item->SetLayout(layout);
            item->AddEventListener(UIEventType::Click, [this, index](UIEvent& event)
            {
                SelectTab(index);
                SetOverflowMenuOpen(false);
                event.consumed = true;
            });
            m_overflowItems.push_back(&static_cast<Button&>(m_overflowMenu->AddChild(std::move(item))));
        }
    }
    else if (m_overflowTabButton != nullptr)
    {
        m_overflowTabButton->SetVisible(false);
        SetOverflowMenuOpen(false);
    }
}

uint32_t TabView::AddTab(std::string title, std::unique_ptr<UIElement> page)
{
    auto tab = std::make_unique<Tab>(std::move(title));
    UILayoutParams tabLayout;
    tabLayout.size = { 96.0f, 22.0f };
    tab->SetLayout(tabLayout);
    const uint32_t index = static_cast<uint32_t>(m_tabs.size());
    tab->AddEventListener(UIEventType::Click, [this, index](UIEvent&)
    {
        if (m_suppressClick)
        {
            m_suppressClick = false;
            return;
        }
        SelectTab(index);
    });
    tab->AddEventListener(UIEventType::PointerDown, [this, index](UIEvent& event)
    {
        m_dragFrom = static_cast<int32_t>(index);
        m_dragStartX = event.position.x;
        m_dragActive = false;
        event.requestPointerCapture = true;
    });
    tab->AddEventListener(UIEventType::PointerMove, [this](UIEvent& event)
    {
        if (m_dragFrom < 0)
            return;
        const float delta = event.position.x - m_dragStartX;
        if (std::abs(delta) > 24.0f)
            m_dragActive = true;
    });
    tab->AddEventListener(UIEventType::PointerUp, [this](UIEvent& event)
    {
        if (m_dragFrom < 0)
            return;
        const float delta = event.position.x - m_dragStartX;
        if (m_dragActive && std::abs(delta) > 24.0f)
        {
            const int32_t steps = static_cast<int32_t>(std::round(delta / 96.0f));
            const int32_t target = m_dragFrom + steps;
            if (target >= 0 && target < static_cast<int32_t>(m_tabs.size()))
                MoveTab(static_cast<uint32_t>(m_dragFrom), static_cast<uint32_t>(target));
            m_suppressClick = true;
        }
        m_dragFrom = -1;
        m_dragActive = false;
    });
    tab->SetCloseable(m_closeable);
    tab->OnClose = [this](Tab& closing)
    {
        for (uint32_t index = 0u; index < m_tabs.size(); ++index)
        {
            if (m_tabs[index] == &closing)
            {
                RemoveTab(index);
                break;
            }
        }
    };
    m_tabs.push_back(&static_cast<Tab&>(m_tabBar->AddChild(std::move(tab))));
    m_pages.push_back(&m_pageHost->AddChild(std::move(page)));
    if (m_tabs.size() == 1u)
        SelectTab(0u);
    else if (m_pages.back())
        m_pages.back()->SetVisible(false);
    RefreshOverflow();
    return index;
}

void TabView::MoveTab(const uint32_t from, const uint32_t to)
{
    if (from >= m_tabs.size() || to >= m_tabs.size() || from == to)
        return;
    Tab* selected = m_tabs[m_selected];
    std::vector<std::unique_ptr<UIElement>> tabs;
    std::vector<std::unique_ptr<UIElement>> pages;
    for (uint32_t index = 0u; index < m_tabs.size(); ++index)
    {
        tabs.push_back(m_tabBar->RemoveChild(*m_tabs[index]));
        pages.push_back(m_pageHost->RemoveChild(*m_pages[index]));
    }
    std::unique_ptr<UIElement> movingTab = std::move(tabs[from]);
    tabs.erase(tabs.begin() + static_cast<std::ptrdiff_t>(from));
    tabs.insert(tabs.begin() + static_cast<std::ptrdiff_t>(to), std::move(movingTab));
    std::unique_ptr<UIElement> movingPage = std::move(pages[from]);
    pages.erase(pages.begin() + static_cast<std::ptrdiff_t>(from));
    pages.insert(pages.begin() + static_cast<std::ptrdiff_t>(to), std::move(movingPage));

    m_tabs.clear();
    m_pages.clear();
    for (uint32_t index = 0u; index < tabs.size(); ++index)
    {
        m_tabs.push_back(&static_cast<Tab&>(m_tabBar->AddChild(std::move(tabs[index]))));
        m_pages.push_back(&m_pageHost->AddChild(std::move(pages[index])));
    }
    for (uint32_t index = 0u; index < m_tabs.size(); ++index)
        if (m_tabs[index] == selected)
            m_selected = index;
    SelectTab(m_selected);
    RefreshOverflow();
}

void TabView::RemoveTab(const uint32_t index)
{
    if (index >= m_tabs.size())
        return;
    Tab* tab = m_tabs[index];
    UIElement* page = m_pages[index];
    if (m_tabBar != nullptr && tab != nullptr)
        (void)m_tabBar->RemoveChild(*tab);
    if (m_pageHost != nullptr && page != nullptr)
        (void)m_pageHost->RemoveChild(*page);
    m_tabs.erase(m_tabs.begin() + static_cast<std::ptrdiff_t>(index));
    m_pages.erase(m_pages.begin() + static_cast<std::ptrdiff_t>(index));
    if (m_tabs.empty())
    {
        m_selected = 0u;
        RefreshOverflow();
        MarkLayoutDirty();
        MarkPaintDirty();
        return;
    }
    if (m_selected >= m_tabs.size())
        m_selected = static_cast<uint32_t>(m_tabs.size() - 1u);
    else if (m_selected > index)
        --m_selected;
    SelectTab(m_selected);
    RefreshOverflow();
}

void TabView::SelectTab(const uint32_t index)
{
    if (index >= m_tabs.size())
        return;
    m_selected = index;
    for (uint32_t tab = 0u; tab < m_tabs.size(); ++tab)
        m_tabs[tab]->SetSelected(tab == index);
    for (uint32_t page = 0u; page < m_pages.size(); ++page)
        if (m_pages[page])
            m_pages[page]->SetVisible(page == index);
    MarkLayoutDirty();
    MarkPaintDirty();
}
}
