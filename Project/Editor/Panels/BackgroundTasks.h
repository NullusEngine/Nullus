#pragma once

#include <UI/Panels/Panel.h>
#include "Core/EditorTaskProgressService.h"

namespace NLS::Editor
{
class BackgroundTasks : public NLS::UI::Panel
{
public:
    BackgroundTasks(const std::string& title, bool opened, EditorTaskProgressService& tasks);

    /// @brief Observe the visible task state published by the editor service.
    void PrepareContent() override;

    /**
     * @brief Build task rows and the clear action.
     * @param width Surface width in points.
     * @param height Surface height in points.
     * @return Panel content for the current task snapshot.
     */
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

private:
    EditorTaskProgressService& m_tasks;
    std::vector<EditorTaskSnapshot> m_snapshot;
};
}
