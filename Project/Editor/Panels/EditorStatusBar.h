#pragma once

#include "Panels/ConsoleLogModel.h"
#include <UI/Controls/StatusBarContent.h>
#include <UI/Panels/Panel.h>

#include <functional>
#include <string>

namespace NLS::Editor
{
class EditorTaskProgressService;

class EditorStatusBar final : public UI::Panel
{
public:
    EditorStatusBar();
    void SetSources(std::function<ConsoleStatusSnapshot()> console, EditorTaskProgressService& tasks,
        std::function<void()> openConsole, std::function<void()> openTasks, std::function<float()> frameRate);
    static std::string SingleLine(const std::string& text);
    static std::string Elide(const std::string& text, float width);

    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

private:
    /// @brief Reads current console, diagnostics, task and presentation data once.
    /// @return The text and progress visible in the bar.
    [[nodiscard]] UI::StatusBarContent ReadContent() const;

    /// @brief Updates visible status fields and requests a rebuild when columns appear or disappear.
    /// @param root Current bar.
    /// @param width Panel width in points.
    /// @param height Panel height in points.
    void UpdateContent(UI::UIElement& root, float width, float height) override;

    std::function<ConsoleStatusSnapshot()> m_console;
    EditorTaskProgressService* m_tasks = nullptr;
    std::function<void()> m_openConsole;
    std::function<void()> m_openTasks;
    std::function<float()> m_frameRate;
};
}
