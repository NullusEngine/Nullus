#include "UI/Text/UIClipboard.h"

#include <Windowing/Window.h>
#include <algorithm>
#include <vector>

namespace NLS::UI
{
namespace
{
UIClipboard* g_clipboard = nullptr;
std::vector<UIClipboard*> g_windows;

class WindowClipboard final : public UIClipboard
{
public:
    explicit WindowClipboard(Windowing::Window& window)
        : m_window(window)
    {
        g_windows.push_back(this);
    }

    ~WindowClipboard() override
    {
        if (g_clipboard == this)
            g_clipboard = nullptr;
        std::erase(g_windows, this);
    }

    std::string GetText() const override { return m_window.GetClipboardText(); }
    void SetText(std::string_view text) override { TrySetText(text); }
    bool TrySetText(std::string_view text) override { return m_window.SetClipboardText(text); }

private:
    Windowing::Window& m_window;
};
} // namespace

std::unique_ptr<UIClipboard> UIClipboardSystem::BindWindow(Windowing::Window& window)
{
    return std::make_unique<WindowClipboard>(window);
}

void UIClipboardSystem::Set(UIClipboard* clipboard)
{
    g_clipboard = clipboard;
}

UIClipboard* UIClipboardSystem::Get()
{
    return g_clipboard || g_windows.empty() ? g_clipboard : g_windows.back();
}
}
