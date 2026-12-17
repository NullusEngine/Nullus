#pragma once

#include "Shortcuts/EditorShortcutService.h"
#include <UI/Panels/Panel.h>

#include <optional>

namespace NLS::Editor
{
class PanelsManager;

// Runtime binding-conflict resolution: shown instead of executing when one activation matches
// several commands. Perform executes the chosen command once; Rebind clears the same key from
// the other candidates first, then executes; Cancel executes nothing.
class ShortcutConflictWindow final : public UI::Panel
{
public:
    ShortcutConflictWindow(const std::string& title, PanelsManager& panels);
    ~ShortcutConflictWindow() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
    void ShowConflict(const ShortcutRuntimeConflict& conflict);

protected:
    void OnOpenChanged(bool opened) override;

private:
    void Perform(const std::string& commandId, bool rebind);

    PanelsManager& m_panels;
    std::optional<ShortcutRuntimeConflict> m_conflict;
    bool m_closeRequested = false;
};
}
