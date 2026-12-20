#include "Panels/MenuBar.h"
#include "Core/EditorStyle.h"
#include "UI/EditorWindowRoot.h"

#include <UI/Controls/GenericMenuElement.h>
#include <UI/Core/IdentityScope.h>
#include <Debug/Logger.h>

#include <algorithm>
#include <utility>

namespace NLS::Editor
{
namespace
{
constexpr float kMenuHorizontalMargin = 2.0f;

void Place(UI::UIElement& element, float x, float y, float width, float height)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {width, height};
    layout.clipChildren = true;
    element.SetLayout(layout);
}
}

MenuBar::MenuBar(EditorWindowRoot* windowRoot)
    : UI::Panel({.name = "Editor Menu", .identity = "editor-menu", .dock = UI::EPanelDock::Floating,
        .opened = false, .persistLayout = false, .showTitleStrip = false}),
      m_windowRoot(windowRoot)
{
}

void MenuBar::Show(std::vector<Entry> entries, Maths::Vector2 anchor, Maths::Vector2 surface)
{
    if (IsContextMenu())
        SetOpened(false);
    m_contextMenu.reset();
    const auto& metrics = GetEditorMetrics();
    m_menu.Clear();
    m_menu.SetFontSize(static_cast<uint16_t>((std::max)(1.0f, metrics.popupFontSize)));
    m_menu.SetMetrics(metrics.popupRowHeight, metrics.popupSeparatorHeight, metrics.popupPadding);
    m_menu.SetHighlightColors(GetEditorMenuHighlightColor(), GetEditorMenuTextHoverColor());
    m_pendingAction = {};
    m_closeAfterInput = false;

    for (auto& entry : entries)
    {
        if (entry.separator)
        {
            m_menu.AddSeparator();
            continue;
        }
        if (!entry.submenu.empty())
        {
            std::function<bool(const std::vector<Entry>&)> hasAction =
                [&hasAction](const std::vector<Entry>& source) -> bool
            {
                for (const auto& child : source)
                {
                    if (child.separator)
                        continue;
                    if (!child.submenu.empty())
                    {
                        if (hasAction(child.submenu))
                            return true;
                        continue;
                    }
                    if (child.enabled && child.execute)
                        return true;
                }
                return false;
            };
            std::function<UI::GenericMenuItem(const Entry&)> convert =
                [this, &convert](const Entry& source) -> UI::GenericMenuItem
            {
                UI::GenericMenuItem item;
                item.label = source.label;
                item.shortcut = source.shortcut;
                item.separator = source.separator;
                item.enabled = source.enabled;
                item.checked = source.selected;
                if (source.separator)
                {
                    item.enabled = false;
                    return item;
                }
                if (!source.submenu.empty())
                {
                    for (const auto& child : source.submenu)
                        item.submenu.push_back(convert(child));
                    item.enabled = source.enabled && !item.submenu.empty();
                    return item;
                }
                if (source.enabled && source.execute)
                {
                    auto execute = source.execute;
                    item.action = [this, execute = std::move(execute)]
                    {
                        m_pendingAction = execute;
                        m_closeAfterInput = true;
                    };
                }
                else
                {
                    item.enabled = false;
                }
                return item;
            };

            std::vector<UI::GenericMenuItem> children;
            children.reserve(entry.submenu.size());
            for (const auto& child : entry.submenu)
                children.push_back(convert(child));
            m_menu.AddSubmenu(entry.label, std::move(children),
                entry.enabled && hasAction(entry.submenu));
            continue;
        }

        auto execute = entry.execute;
        const bool selectable = entry.enabled && static_cast<bool>(execute);
        std::function<void()> action;
        if (execute)
        {
            action = [this, execute = std::move(execute)]
            {
                m_pendingAction = execute;
                m_closeAfterInput = true;
            };
        }
        m_menu.AddItem(entry.label, std::move(action), entry.selected, selectable, entry.shortcut);
    }

    if (entries.empty())
    {
        SetOpened(false);
        return;
    }

    const float top = (std::clamp)(anchor.y, 0.0f, (std::max)(0.0f, surface.y - 1.0f));
    const float width = (std::max)(1.0f, surface.x - kMenuHorizontalMargin * 2.0f);
    const float height = (std::max)(1.0f, surface.y - top);
    m_menu.ShowAt(anchor, {kMenuHorizontalMargin, top, width, height});
    OpenMenu();
}

void MenuBar::ShowContextMenu(std::shared_ptr<UI::GenericMenu> menu)
{
    if (!menu || !menu->IsOpen() || (IsContextMenu() && m_contextMenu == menu))
        return;
    if (IsOpened())
        SetOpened(false);
    m_pendingAction = {};
    m_closeAfterInput = false;
    m_contextMenu = std::move(menu);
    // The row metrics stay with the owning panel; the hover fill is the menu's own state, so the
    // shared editor tokens apply here too.
    m_contextMenu->SetHighlightColors(GetEditorMenuHighlightColor(), GetEditorMenuTextHoverColor());
    OpenMenu();
}

void MenuBar::OpenMenu()
{
    MarkContentDirty();
    UpdatePopupBounds(true);
    // A native popup host that refuses the window must not leave the menu logically open with
    // nothing on screen to paint it: the panel would then never retry, and the menu would look
    // frozen. Fall back to drawing the menu inside the docked panel instead.
    bool presented = true;
    if (m_popupPresenter)
    {
        presented = m_popupPresenter(*this, GetRect(), [this]
        {
            SetOpened(false);
            if (m_windowRoot != nullptr)
                m_windowRoot->DismissPopup("editor-menu");
        });
        if (!presented)
            NLS_LOG_WARNING("MenuBar: native popup host refused the window; drawing the menu in the docked panel.");
    }
    m_hostedNatively = presented;
    Open();
    Focus();
    // Keyboard navigation needs a content target, not only the panel. The menu element takes it so
    // the arrow keys reach the shared GenericMenu.
    {
        UI::IdentityScopeGuard identity(GetContentIdentity());
        RequestContentFocus(UI::IdentityScope::CombineName("menu-list"));
    }
}

void MenuBar::UpdatePopupBounds(const bool opening)
{
    m_popupRects = ActiveMenu().GetLevelRects();
    // The native popup clips the surface to the open levels. Resizing its HWND during
    // navigation would stretch the last presented image until the next GPU present.
    auto bounds = m_popupRects.front();
    if (m_popupPresenter)
        bounds = opening ? ActiveMenu().MeasurePopupBounds() : GetRect();
    for (const auto& rect : m_popupRects)
    {
        const float right = (std::max)(bounds.x + bounds.width, rect.x + rect.width);
        const float bottom = (std::max)(bounds.y + bounds.height, rect.y + rect.height);
        bounds.x = (std::min)(bounds.x, rect.x);
        bounds.y = (std::min)(bounds.y, rect.y);
        bounds.width = right - bounds.x;
        bounds.height = bottom - bounds.y;
    }
    const auto& current = GetRect();
    if (!opening && current.x == bounds.x && current.y == bounds.y
        && current.width == bounds.width && current.height == bounds.height)
        return;
    SetRect(bounds);
    if (m_windowRoot != nullptr)
        m_windowRoot->OpenPopup("editor-menu", bounds, true, [this]
                                { SetOpened(false); });
}

void MenuBar::DrainActions()
{
    if (IsContextMenu() && !ActiveMenu().IsOpen())
        m_closeAfterInput = true;
    if (!std::exchange(m_closeAfterInput, false))
    {
        if (IsOpened() && ActiveMenu().IsOpen())
        {
            // Resolve hover before the native popup synchronizes and paints this frame.
            auto& menu = ActiveMenu();
            const auto depth = menu.GetOpenSubmenuCount();
            menu.Tick();
            UpdatePopupBounds(false);
            if (auto* surface = GetVisualPanel())
            {
                if (auto* element = dynamic_cast<UI::GenericMenuElement*>(surface->GetRoot()))
                {
                    element->SetSurfaceOrigin({GetRect().x, GetRect().y});
                    if (menu.GetOpenSubmenuCount() != depth)
                        element->MarkPaintDirty();
                }
            }
        }
        return;
    }
    auto execute = std::exchange(m_pendingAction, {});
    SetOpened(false);
    if (m_windowRoot != nullptr)
        m_windowRoot->DismissPopup("editor-menu");
    if (execute) execute();
}

void MenuBar::OnOpenChanged(const bool opened)
{
    if (!opened && m_contextMenu)
        m_contextMenu->Close();
}

void MenuBar::OnFocusChanged(bool focused)
{
    if (!focused)
    {
        SetOpened(false);
        if (m_windowRoot != nullptr)
            m_windowRoot->DismissPopup("editor-menu");
    }
}

std::unique_ptr<UI::UIElement> MenuBar::BuildContent(float width, float height)
{
    UI::IdentityScopeGuard identity(GetContentIdentity());
    auto element = std::make_unique<UI::GenericMenuElement>(ActiveMenu(), "menu-list");
    Place(*element, 0.0f, 0.0f, width, height);
    element->SetClosedHandler([this] { m_closeAfterInput = true; });
    element->SetSurfaceOrigin({GetRect().x, GetRect().y});
    return element;
}
} // namespace NLS::Editor
