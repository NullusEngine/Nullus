#pragma once

#include <UI/Panels/Panel.h>

#include <filesystem>
#include <memory>

namespace NLS::Editor
{
class VfxLibraryEditor final : public UI::Panel
{
public:
    VfxLibraryEditor(const std::string& title, bool opened);
    ~VfxLibraryEditor() override;
    bool OpenDocument(const std::filesystem::path& path);
    bool OwnsShortcuts() const { return IsOpened() && IsFocused(); }
    bool HasCurrentKeyboardFocus() const { return OwnsShortcuts(); }
    bool ExecuteCommand(const std::string& id);
    /// @brief Processes library dialogs and tracks the active asset and graph selection.
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

private:
    struct State;
    std::unique_ptr<State> m_state;
    void Save();
    void Publish();
    void DuplicateToProject();
    void ApplyPending();
};
}
