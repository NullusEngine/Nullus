#pragma once

#include <UI/Panels/Panel.h>
#include "Materials/MaterialEditingService.h"
#include "UI/EditorDragAndDrop.h"
#include "UI/RetainedEditorForm.h"

namespace NLS::Editor
{
class MaterialGraphView;

class MaterialEditor final : public UI::Panel
{
public:
    MaterialEditor(const std::string& title, bool opened, std::filesystem::path projectRoot,
        std::filesystem::path engineRoot);
    ~MaterialEditor() override;
    bool OpenDocument(const std::filesystem::path& path);
    DragVisualMode HandleExternalAssetDrag(const EditorAssetDragPayload* payload,
        Maths::Vector2 localPosition, bool delivered);
    /// @brief Schedules delayed previews and tracks document, compile and publish changes.
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

private:
    MaterialEditingService m_service;
    std::string m_active;
    std::string m_error;
    std::string m_filter;
    std::string m_keyword;
    std::map<std::string, uint64_t> m_revisions;
    std::map<std::string, double> m_lastChange;
    std::map<std::string, std::unique_ptr<MaterialGraphView>> m_graphViews;
    bool m_showGraph = true;
    std::vector<RetainedEditorForm::DropZone> m_dropZones;
    std::string m_dropHoverId;
};
}
