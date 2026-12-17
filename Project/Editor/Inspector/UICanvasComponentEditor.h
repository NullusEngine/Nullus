#pragma once

#include "Inspector/ComponentEditor.h"
#include "Inspector/EditorExtensionMetadata.h"
#include "Reflection/Macros.h"
#include "Project/Editor/Inspector/UICanvasComponentEditor.generated.h"

namespace NLS::Editor
{
// The component editor only determines which normal serialized fields belong
// to the current mode and contributes actions such as Open Designer.
CLASS(UICanvasComponentEditor) final : public ComponentEditor
{
public:
    GENERATED_BODY()
    void OnInspectorGUI() override;
    /** @brief Allows reuse of the controls selected by the serialized canvas modes.
     * @return True for the canvas property layout.
     */
    [[nodiscard]] bool CanRetainControls() const override
    {
        return true;
    }
};

NLS_EDITOR_CUSTOM_EDITOR(
    NLS::Engine::UICanvasComponent,
    NLS::Editor::UICanvasComponentEditor)
} // namespace NLS::Editor
