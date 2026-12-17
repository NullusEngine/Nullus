#pragma once

#include <UI/Controls/NodeCanvas.h>
#include <UI/Core/UIElement.h>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace NLS::Editor
{
class SourcePropertyDocument;

class MaterialGraphView final
{
public:
    /// @brief Reports which node supplies the property pane.
    /// @return Selected node ID or zero for the graph output.
    [[nodiscard]] uint64_t SelectedNode() const { return m_selected; }

    /// @brief Reports graph editing diagnostics.
    /// @return Latest parse or edit error.
    [[nodiscard]] const std::string& Error() const { return m_error; }

    std::unique_ptr<UI::UIElement> Build(const std::shared_ptr<SourcePropertyDocument>& document, float width, float height);

private:
    uint64_t m_selected = 0;
    std::string m_newOperation = "Constant";
    std::string m_error;
    UI::NodeCanvas m_canvas;
    bool m_canvasInitialized = false;
    // Which destination pin each canvas link addresses, in the order the canvas was given them. Deletion arrives as an
    // index, and the pin it means is a fact about the graph rather than about the canvas.
    std::vector<std::pair<std::string, std::string>> m_linkPins;
};
}
