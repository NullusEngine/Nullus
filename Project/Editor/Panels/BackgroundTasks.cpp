#include "Panels/BackgroundTasks.h"

#include <UI/Controls/PanelTreeBuilders.h>

namespace NLS::Editor
{
BackgroundTasks::BackgroundTasks(const std::string& title, const bool opened, EditorTaskProgressService& tasks)
    : UI::Panel({.name = title, .identity = "background-tasks", .dock = UI::EPanelDock::Floating, .opened = opened, .minSize = {300.0f, 160.0f}}), m_tasks(tasks)
{
}

void BackgroundTasks::PrepareContent()
{
    m_snapshot = m_tasks.GetSnapshot();
    for (const auto& task : m_snapshot)
        ObserveContent(task.title, task.state, task.cancellationRequested, task.progress);
}

std::unique_ptr<UI::UIElement> BackgroundTasks::BuildContent(float width, float height)
{
    std::vector<NLS::UI::TaskRow> rows;
    for (const auto& task : m_snapshot)
    {
        NLS::UI::TaskRow row;
        row.title = task.title;
        row.state = task.cancellationRequested && task.state == EditorTaskState::Running
            ? "Cancelling..."
            : std::string(EditorTaskStateName(task.state));
        // A task with no reported progress says so instead of drawing an empty bar: zero percent and
        // unknown progress are different states and only one of them is a bar at zero.
        row.progress = task.progress.has_value() ? task.progress.value() : -1.0f;
        row.failed = task.state == EditorTaskState::Failed;
        rows.push_back(std::move(row));
    }

    NLS::UI::PanelTreeSizes sizes;
    sizes.surfaceWidth = width;
    sizes.surfaceHeight = height;
    sizes.inset = 8.0f;
    UI::UIElement* clearButton = nullptr;
    auto root = UI::BuildTaskListPanelTree(sizes, rows, &clearButton);
    if (clearButton)
        clearButton->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                                      { m_tasks.ClearCompleted(); });
    return root;
}
}
