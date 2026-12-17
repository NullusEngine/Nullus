#include "Panels/EditorStatusBar.h"
#include "Core/EditorStyle.h"

#include "Core/EditorTaskProgressService.h"
#include <Reflection/ReflectionDiagnostics.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/StatusBarContent.h>
#include <UI/Text/UITextMeasure.h>

#include <algorithm>
#include <chrono>
#include <utility>

namespace NLS::Editor
{
namespace
{
UI::EStatusLevel ToStatusLevel(Debug::ELogLevel level)
{
    switch (level)
    {
    case Debug::ELogLevel::LOG_ERROR: return UI::EStatusLevel::Error;
    case Debug::ELogLevel::LOG_WARNING: return UI::EStatusLevel::Warning;
    case Debug::ELogLevel::LOG_DEFAULT: return UI::EStatusLevel::Quiet;
    default: return UI::EStatusLevel::Info;
    }
}

Maths::Color LevelColor(UI::EStatusLevel level)
{
    // The same severity colours the help-box tokens carry, so a warning reads as one warning
    // colour across the editor; ordinary status text stays neutral grey.
    if (level == UI::EStatusLevel::Error) return {0.88f, 0.32f, 0.32f, 1.0f};
    if (level == UI::EStatusLevel::Warning) return {0.91f, 0.64f, 0.24f, 1.0f};
    return {0.706f, 0.706f, 0.706f, 1.0f};
}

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

EditorStatusBar::EditorStatusBar()
    : UI::Panel({.name = "Editor Status Bar", .identity = "editor-status-bar", .dock = UI::EPanelDock::Bottom,
        .closable = false, .fixedHeight = GetEditorMetrics().statusHeight})
{
}

void EditorStatusBar::SetSources(std::function<ConsoleStatusSnapshot()> console, EditorTaskProgressService& tasks,
    std::function<void()> openConsole, std::function<void()> openTasks, std::function<float()> frameRate)
{
    m_console = std::move(console);
    m_tasks = &tasks;
    m_openConsole = std::move(openConsole);
    m_openTasks = std::move(openTasks);
    m_frameRate = std::move(frameRate);
    MarkContentDirty();
}

std::string EditorStatusBar::SingleLine(const std::string& text)
{
    return UI::ToSingleLine(text);
}

std::string EditorStatusBar::Elide(const std::string& text, float width)
{
    if (width <= 0.0f) return {};
    if (UI::MeasureTextWidth(text, 14u) <= 0.0f) return text;
    return UI::ElideToWidth(text, width, 14u);
}

UI::StatusBarContent EditorStatusBar::ReadContent() const
{
    const auto log = m_console ? m_console() : ConsoleStatusSnapshot{};
    const auto diagnostics = meta::ReflectionDiagnostics::Count();
    UI::StatusBarInput input;
    input.hasMessage = log.hasMessage;
    input.level = ToStatusLevel(log.level);
    input.message = log.message;
    input.reflectionErrors = diagnostics.errors;
    input.reflectionWarnings = diagnostics.warnings;
    input.frameRate = m_frameRate ? m_frameRate() : 0.0f;
    if (m_tasks)
    {
        const auto tasks = m_tasks->GetSnapshot();
        for (const auto& task : tasks)
        {
            if (task.state != EditorTaskState::Running) continue;
            if (++input.runningTaskCount != 1u) continue;
            input.singleTaskTitle = task.title;
            input.singleTaskCancellationRequested = task.cancellationRequested;
            input.hasSingleTaskProgress = task.progress.has_value();
            input.singleTaskProgress = task.progress.value_or(0.0f);
        }
    }
    return UI::BuildStatusBarContent(input);
}

void EditorStatusBar::UpdateContent(UI::UIElement& root, const float width, const float height)
{
    const auto content = ReadContent();
    const bool hasDiagnostics = width >= 640.0f && !content.reflectionText.empty();
    const bool hasProgress = content.hasTaskProgress && content.taskProgress > 0.0f;
    auto* tasks = root.FindByName("tasks");
    auto* progress = root.FindByName("task-progress");
    auto* reflection = root.FindByName("reflection");
    const float taskWidth = (std::min)(content.runningTaskCount ? 220.0f : 140.0f, width * 0.4f);
    if (!tasks || tasks->GetAuthoredLayout().size.x != taskWidth || (progress != nullptr) != hasProgress || (reflection != nullptr) != hasDiagnostics)
    {
        MarkContentDirty();
        return;
    }
    const auto update = [](UI::UIElement* field, const std::string& text, Maths::Color color)
    {
        if (!field)
            return;
        if (field->GetText() != text)
            field->SetText(Elide(text, field->GetAuthoredLayout().size.x - 8.0f));
        field->SetColor(color);
    };
    update(root.FindByName("message"), content.message.empty() ? "Console" : content.message, LevelColor(content.level));
    update(tasks, content.taskText, LevelColor(UI::EStatusLevel::Info));
    update(reflection, content.reflectionText, LevelColor(content.reflectionErrors ? UI::EStatusLevel::Error : UI::EStatusLevel::Warning));
    if (auto* fps = root.FindByName("fps"); fps && fps->GetText() != content.frameRateText)
        fps->SetText(content.frameRateText);
    if (progress && progress->GetAuthoredLayout().size.x != taskWidth * content.taskProgress)
        Place(*progress, tasks->GetAuthoredLayout().offsetMin.x, (std::max)(0.0f, height - 2), taskWidth * content.taskProgress, 2);
}

std::unique_ptr<UI::UIElement> EditorStatusBar::BuildContent(float width, float height)
{
    const auto content = ReadContent();

    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "status-bar");
    root->AddClass("editor-surface");
    Place(*root, 0, 0, width, height);
    constexpr float gap = 4.0f;
    float x = gap;
    auto column = [&](const char* identity, const std::string& text, float columnWidth,
                      Maths::Color color, const std::function<void()>& action = {}) {
        if (columnWidth <= 0.0f) return;
        std::unique_ptr<UI::UIElement> element;
        if (action)
        {
            auto button = std::make_unique<UI::Button>(identity);
            button->AddEventListener(UI::UIEventType::Click, [action](UI::UIEvent&) { action(); });
            element = std::move(button);
        }
        else
        {
            element = std::make_unique<UI::Label>(identity);
        }
        auto style = element->GetStyle();
        style.color = color;
        style.backgroundColor = {0, 0, 0, 0};
        element->SetStyle(style);
        element->SetFont(element->GetFontAssetId(), 14);
        element->SetText(std::string_view(identity) == "fps" ? text : Elide(text, columnWidth - 8.0f));
        Place(*element, x, 1, columnWidth, (std::max)(0.0f, height - 2));
        root->AddChild(std::move(element));
        x += columnWidth + gap;
    };

    const float fpsWidth = width >= 400.0f ? 98.0f : 0.0f;
    const float diagnosticWidth = width >= 640.0f && !content.reflectionText.empty() ? 180.0f : 0.0f;
    const float taskWidth = (std::min)(content.runningTaskCount ? 220.0f : 140.0f, width * 0.4f);
    const float messageWidth = (std::max)(0.0f, width - taskWidth - fpsWidth - diagnosticWidth - gap * 5);
    column("message", content.message.empty() ? "Console" : content.message, messageWidth,
        LevelColor(content.level), m_openConsole);
    const float taskStart = x;
    column("tasks", content.taskText, taskWidth, LevelColor(UI::EStatusLevel::Info), m_openTasks);
    column("reflection", content.reflectionText, diagnosticWidth,
        LevelColor(content.reflectionErrors ? UI::EStatusLevel::Error : UI::EStatusLevel::Warning), m_openConsole);
    column("fps", content.frameRateText, fpsWidth, LevelColor(UI::EStatusLevel::Info));

    if (content.hasTaskProgress && content.taskProgress > 0.0f)
    {
        auto progress = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "task-progress");
        progress->SetInteractive(false);
        progress->SetBackgroundColor(GetEditorStatusProgressColor());
        Place(*progress, taskStart, (std::max)(0.0f, height - 2), taskWidth * content.taskProgress, 2);
        root->AddChild(std::move(progress));
    }
    return root;
}
}
