#pragma once
#include <UI/Panels/Panel.h>
#include "ECS/SceneBakingService.h"
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace NLS::Editor
{
class ECSBakingPanel final : public NLS::UI::Panel
{
public:
    ECSBakingPanel(const std::string& name, bool opened,
        SceneBakingService& service, std::filesystem::path assetsRoot,
        std::function<bool(const std::filesystem::path&)> import);

    /// @brief Track changes to the published bake and the preview.
    void PrepareContent() override;

    /**
     * @brief Build the controls and results for the active scene.
     * @param width Surface width in points.
     * @param height Surface height in points.
     * @return The baking inspector root.
     */
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

private:
    void ExportScene();

    SceneBakingService& m_service;
    std::filesystem::path m_assetsRoot;
    std::function<bool(const std::filesystem::path&)> m_import;
    std::string m_output = "BakedScene.ecsscene";
    std::string m_exportMessage;
    std::string m_selected;

    std::set<std::string> m_expandedComponents;
};
}
