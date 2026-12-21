#pragma once

#include "UI/UIDef.h"

#include <memory>
#include <string>
#include <string_view>
#include <functional>
#include <utility>

namespace NLS::Windowing
{
class Window;
}

namespace NLS::UI
{
    class UIClipboard
    {
    public:
        virtual ~UIClipboard() = default;
        [[nodiscard]] virtual std::string GetText() const = 0;
        virtual void SetText(std::string_view text) = 0;
        /** @brief Checks that copying succeeded before a cut removes its source.
         * @param text UTF-8 selection to store.
         * @return Whether the clipboard accepted the selection.
         */
        virtual bool TrySetText(std::string_view text)
        {
            SetText(text);
            return true;
        }
    };

    // Clipboard backed by host callbacks. A platform host wires these to its window/native clipboard without making
    // the UI module depend on a windowing backend.
    class NLS_UI_API UIFunctionalClipboard final : public UIClipboard
    {
    public:
        using Getter = std::function<std::string()>;
        using Setter = std::function<void(std::string_view)>;

        UIFunctionalClipboard(Getter getter, Setter setter)
            : m_getter(std::move(getter))
            , m_setter(std::move(setter))
        {
        }

        [[nodiscard]] std::string GetText() const override { return m_getter ? m_getter() : std::string(); }
        void SetText(std::string_view text) override { if (m_setter) m_setter(text); }

    private:
        Getter m_getter;
        Setter m_setter;
    };

    // Process-wide clipboard the UI uses when a field is created without an explicit one. The host installs a
    // UIFunctionalClipboard backed by its window; tests can leave it null.
    class NLS_UI_API UIClipboardSystem final
    {
    public:
        /** @brief Supplies the system clipboard for the lifetime of a host window.
         * @param window Native window that owns clipboard operations.
         * @return Binding to destroy before the window.
         */
        [[nodiscard]] static std::unique_ptr<UIClipboard> BindWindow(Windowing::Window& window);
        static void Set(UIClipboard* clipboard);
        [[nodiscard]] static UIClipboard* Get();
    };

    // Clipboard for a headless host and for tests. A platform host replaces it with its native clipboard.
    class NLS_UI_API UIInMemoryClipboard final : public UIClipboard
    {
    public:
        [[nodiscard]] std::string GetText() const override { return m_text; }
        void SetText(std::string_view text) override { m_text = std::string(text); }

    private:
        std::string m_text;
    };
}
