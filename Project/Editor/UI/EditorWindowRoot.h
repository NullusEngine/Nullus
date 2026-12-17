#pragma once

#include "UI/EditorViewHost.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Core/UIModalState.h"

#include <Math/Rect.h>
#include <UI/Layout/UICommon.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace NLS::Editor
{
// Window-level composition boundary for the editor UI.
//
// The main menu, toolbar, dock workspace, floating windows, popup layer and
// status bar form one window composition. The retained host remains behind
// this object while these layer names provide the stable expansion boundary.
class EditorWindowRoot final
{
public:
    enum class Layer : uint8_t
    {
        MainMenu,
        MainToolbar,
        DockWorkspace,
        FloatingWindows,
        PopupLayer,
        StatusBar
    };

    struct PopupState
    {
        std::string id;
        NLS::Maths::Rect rect{};
        int32_t zIndex = 0;
        bool modal = false;
        bool open = true;
        // Runs once when the popup is dismissed by anyone but its owner. The owner uses it to close
        // the panel that draws the popup, so a click outside or Escape cannot leave it open with no
        // popup state behind it.
        std::function<void()> onDismissed;
    };

    EditorWindowRoot() { InstallDropdownPopupBridge(); }
    ~EditorWindowRoot() { UI::Dropdown::SetGlobalPopupStateChangedCallback({}); }

    EditorWindowRoot(const EditorWindowRoot&) = delete;
    EditorWindowRoot& operator=(const EditorWindowRoot&) = delete;

    void Sync(PanelsManager& panels, Maths::Vector2 surface, uint64_t frameId,
        const std::function<void(UI::UICursor)>& cursorChanged = {})
    {
        m_host.Sync(panels, surface, frameId, cursorChanged);
    }

    bool BuildFrame(UI::UIDrawSnapshot& snapshot, uint64_t frameId = 0u)
    {
        return m_host.BuildFrame(snapshot, frameId);
    }

    bool Dispatch(const UI::UIInputEvent& input)
    {
        if (input.type == UI::UIEventType::Cancel)
        {
            bool hadPopup = false;
            for (const auto& popup : m_popups)
                hadPopup = hadPopup || popup.open;
            DismissAllPopups();
            if (hadPopup)
                return true;
        }
        if (input.type == UI::UIEventType::PointerDown || input.type == UI::UIEventType::ContextMenu)
        {
            const PopupState* top = nullptr;
            for (const auto& popup : m_popups)
                if (popup.open && (top == nullptr || popup.zIndex > top->zIndex))
                    top = &popup;
            if (top != nullptr)
            {
                const auto& rect = top->rect;
                const bool inside = input.position.x >= rect.x && input.position.x <= rect.x + rect.width &&
                    input.position.y >= rect.y && input.position.y <= rect.y + rect.height;
                if (!inside)
                {
                    DismissPopup(top->id);
                    return true;
                }
            }
        }
        return m_host.Dispatch(input);
    }

    void UpdatePointerHover(Maths::Vector2 position) { m_host.UpdatePointerHover(position); }

    void CancelInput() { m_host.CancelInput(); }

    void Clear()
    {
        for (const auto& popup : m_popups)
            if (popup.open && popup.modal)
                UI::UIModalState::Pop();
        m_host.Clear();
        m_popups.clear();
        m_popupSequence = 0;
    }

    void InstallDropdownPopupBridge()
    {
        UI::Dropdown::SetGlobalPopupStateChangedCallback(
            [this](const std::string_view id, const NLS::Maths::Rect& rect, const bool open)
            {
                const std::string popupId = "dropdown/" + std::string(id);
                if (open)
                    OpenPopup(popupId, rect, false);
                else
                    DismissPopup(popupId);
            });
    }

    void OpenPopup(std::string id, NLS::Maths::Rect rect, bool modal = false, std::function<void()> onDismissed = {})
    {
        const auto found = std::find_if(m_popups.begin(), m_popups.end(),
            [&id](const PopupState& popup) { return popup.id == id; });
        if (found != m_popups.end())
        {
            const bool wasModalOpen = found->open && found->modal;
            found->rect = rect;
            found->modal = modal;
            found->open = true;
            found->zIndex = ++m_popupSequence;
            found->onDismissed = std::move(onDismissed);
            if (!wasModalOpen && modal)
                UI::UIModalState::Push();
            else if (wasModalOpen && !modal)
                UI::UIModalState::Pop();
            return;
        }
        m_popups.push_back({std::move(id), rect, ++m_popupSequence, modal, true, std::move(onDismissed)});
        if (modal)
            UI::UIModalState::Push();
    }

    bool DismissPopup(std::string_view id)
    {
        const auto found = std::find_if(m_popups.begin(), m_popups.end(),
            [id](const PopupState& popup) { return popup.id == id && popup.open; });
        if (found == m_popups.end())
            return false;
        if (found->open && found->modal)
            UI::UIModalState::Pop();
        found->open = false;
        // The callback is taken out before it runs, so a handler that dismisses the same popup again
        // reaches the "not open" branch and cannot re-enter this one.
        auto onDismissed = std::exchange(found->onDismissed, {});
        if (onDismissed)
            onDismissed();
        return true;
    }

    void DismissAllPopups()
    {
        // Handlers can dismiss other popups, so the states change first and the callbacks run after:
        // mutating the vector while iterating it would invalidate the visit.
        std::vector<std::function<void()>> dismissals;
        for (auto& popup : m_popups)
        {
            if (!popup.open)
                continue;
            if (popup.modal)
                UI::UIModalState::Pop();
            popup.open = false;
            if (popup.onDismissed)
                dismissals.push_back(std::move(popup.onDismissed));
        }
        for (auto& onDismissed : dismissals)
            onDismissed();
    }

    [[nodiscard]] const std::vector<PopupState>& GetPopups() const { return m_popups; }
    [[nodiscard]] EditorViewHost& GetHost() { return m_host; }
    [[nodiscard]] const EditorViewHost& GetHost() const { return m_host; }

    operator EditorViewHost&() { return m_host; }
    operator const EditorViewHost&() const { return m_host; }

    [[nodiscard]] static constexpr std::string_view LayerName(const Layer layer)
    {
        switch (layer)
        {
        case Layer::MainMenu: return "MainMenu";
        case Layer::MainToolbar: return "MainToolbar";
        case Layer::DockWorkspace: return "DockWorkspace";
        case Layer::FloatingWindows: return "FloatingWindows";
        case Layer::PopupLayer: return "PopupLayer";
        case Layer::StatusBar: return "StatusBar";
        default: return "Unknown";
        }
    }

private:
    EditorViewHost m_host;
    std::vector<PopupState> m_popups;
    int32_t m_popupSequence = 0;
};
}
