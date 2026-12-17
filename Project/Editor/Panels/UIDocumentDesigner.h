#pragma once

#include "UI/UIDocumentDesignerModel.h"
#include <UI/Panels/Panel.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace NLS::Editor
{
class UIDocumentDesigner final : public UI::Panel
{
public:
    UIDocumentDesigner(const std::string& title, bool opened);
    bool OpenDocument(const std::filesystem::path& path);
    [[nodiscard]] const auto& GetDocumentPath() const { return m_model.GetPath(); }
    [[nodiscard]] bool HasDocument() const { return m_model.IsLoaded(); }
    [[nodiscard]] bool HasCurrentKeyboardFocus() const { return IsOpened() && IsFocused(); }
    [[nodiscard]] bool OwnsShortcuts() const { return HasCurrentKeyboardFocus(); }
    bool ExecuteCommand(const std::string& id);
    [[nodiscard]] bool IsCommandEnabled(const std::string& id) const;
    /// @brief Checks external file changes, selection, document edits and command availability.
    void PrepareContent() override;

    /**
     * @brief Refreshes resources and repaints a changed document preview.
     * @param root Current designer content.
     * @param width Available width in panel points.
     * @param height Available height in panel points.
     */
    void UpdateContent(UI::UIElement& root, float width, float height) override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

protected:
    void OnOpenChanged(bool opened) override;

private:
    bool LoadDocument(const std::filesystem::path& path);
    bool SaveDocument();
    void PollExternalChanges();
    void UpdatePreview();
    void CancelGesture();
    std::unique_ptr<UI::UIElement> BuildHierarchy(float width, float height);
    std::unique_ptr<UI::UIElement> BuildLibrary(float width, float height);
    std::unique_ptr<UI::UIElement> BuildSource(float width, float height);
    std::unique_ptr<UI::UIElement> BuildInspector(float width, float height);
    std::unique_ptr<UI::UIElement> BuildPreview(Maths::Rect viewport);

    UIDocumentDesignerModel m_model;
    UI::UIDocument m_previewDocument;
    std::unique_ptr<UI::UIDocumentInstance> m_preview;
    Maths::Vector2 m_referenceSize{1920, 1080};
    Maths::Vector2 m_pan{};
    Maths::Vector2 m_dragStart{};
    Maths::Vector2 m_dragApplied{};
    std::string m_dragNode;
    std::string m_openPath;
    std::string m_filter;
    std::string m_clipboard;
    std::string m_status;
    std::filesystem::path m_pendingPath;
    std::filesystem::file_time_type m_lastWriteTime{};
    std::chrono::steady_clock::time_point m_nextExternalCheck{};
    std::unordered_set<std::string> m_collapsed;
    uint64_t m_previewRevision = 0;
    enum class SourceView
    {
        Closed,
        Nxml,
        Nss
    };
    SourceView m_sourceView = SourceView::Closed;
    SourceView m_cachedSource = SourceView::Closed;
    std::vector<std::string> m_sourceLines;
    Maths::Rect m_viewport{};
    float m_zoom = 1.0f;
    bool m_renaming = false;
    bool m_dragging = false;
    bool m_externalChange = false;
    bool m_hasLastWriteTime = false;
};
}
