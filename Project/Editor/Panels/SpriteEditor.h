#pragma once

#include "UI/EditorDragAndDrop.h"
#include <UI/Panels/Panel.h>
#include <filesystem>
#include <string_view>

namespace NLS::Editor
{
struct EditorAssetDragPayload;

class SpriteEditor final : public UI::Panel
{
public:
    SpriteEditor(const std::string& title, bool opened, std::filesystem::path projectRoot);
    ~SpriteEditor() override;
    bool OpenDocument(const std::filesystem::path& path);
    DragVisualMode HandleExternalAssetDrag(const EditorAssetDragPayload* payload,
        Maths::Vector2 localPosition, bool delivered);
    bool OwnsShortcuts() const;
    bool ExecuteCommand(std::string_view command);
    /// @brief Keeps importer changes, texture uploads and active canvas gestures visible.
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
protected:
    void OnOpenChanged(bool opened) override;
private:
    struct State;
    std::unique_ptr<State> m;
};
}
