#pragma once

#include <UI/Panels/Panel.h>

#include <filesystem>
#include <memory>
#include <string>

namespace NLS::Editor
{
class VfxEditor final : public UI::Panel
{
public:
    VfxEditor(const std::string& title, bool opened, std::filesystem::path cacheRoot = {});
    ~VfxEditor() override;

    bool OpenDocument(const std::filesystem::path& path);
    // The panel owns the keyboard while it has focus; the shortcut dispatcher reads this to yield.
    bool OwnsShortcuts() const { return IsOpened() && IsFocused(); }
    bool CanUseShortcuts() const { return OwnsShortcuts(); }
    bool HasCurrentKeyboardFocus() const { return OwnsShortcuts(); }

    size_t DocumentCount() const;
    size_t ActiveEmitterCount() const;

    bool ExecuteCommand(const std::string& id, const std::string& targetId = {});
    bool IsCommandEnabled(const std::string& id, const std::string& targetId = {}) const;
    bool IsCommandChecked(const std::string& id) const;

    bool SetWorkspacePanel(const std::string& label, bool visible);
    bool IsWorkspacePanelVisible(const std::string& label) const;

    // Advances the active document's simulation and publishes its preview frame. Called from the editor frame loop.
    void Update(float deltaTime);

    /// @brief Tracks active system edits, workspace changes and preview texture replacement.
    void PrepareContent() override;

    /**
     * @brief Updates the playback clock on the existing toolbar.
     * @param root Active editor content.
     * @param width Available width in panel points.
     * @param height Available height in panel points.
     */
    void UpdateContent(UI::UIElement& root, float width, float height) override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

private:
    struct Document;
    struct State;

    Document* ActiveDocument();
    const Document* ActiveDocument() const;
    Document* ResolveDocument(const std::string& targetId);

    void NewDocument();
    void OpenDocumentDialog();
    void Save(Document& document);
    void Publish(Document& document);
    void AddEmitter(Document& document);
    void AddModule(Document& document, const std::string& script);
    void EnsureLibraryLoaded();
    void RefreshLibrary();
    bool FocusPreview(Document& document, bool selectedOnly);

    std::unique_ptr<UI::UIElement> BuildToolbar(Document& document, float width);
    std::unique_ptr<UI::UIElement> BuildOverview(Document& document, float width, float height);
    std::unique_ptr<UI::UIElement> BuildDetails(Document& document, float width, float height);
    std::unique_ptr<UI::UIElement> BuildPreview(Document& document, float width, float height);
    std::unique_ptr<UI::UIElement> BuildDiagnostics(Document& document, float width, float height);
    void TickPreview(Document& document, uint32_t width, uint32_t height);

    std::unique_ptr<State> m_state;
};
}
