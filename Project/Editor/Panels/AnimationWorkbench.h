#pragma once

#include <UI/Panels/Panel.h>
#include <filesystem>
#include <memory>
#include <string_view>

namespace NLS::Editor
{
class AnimationPreview;

class AnimationWorkbench final : public UI::Panel
{
public:
    AnimationWorkbench(const std::string& title, bool opened, std::filesystem::path projectRoot, AnimationPreview& preview);
    ~AnimationWorkbench() override;
    bool OpenDocument(const std::filesystem::path& path);
    bool OpenImportedAsset(const std::filesystem::path& path, std::string_view subAssetKey);
    bool OwnsShortcuts() const;
    bool HasCurrentKeyboardFocus() const { return OwnsShortcuts(); }
    /// @brief Tracks document revisions, editor selections and the current animation preview.
    void PrepareContent() override;

    /**
     * @brief Advances the timeline without interrupting an active numeric edit.
     * @param root Current workbench content.
     * @param width Available width in panel points.
     * @param height Available height in panel points.
     */
    void UpdateContent(UI::UIElement& root, float width, float height) override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

private:
    struct State;
    std::unique_ptr<State> m;
};
}
