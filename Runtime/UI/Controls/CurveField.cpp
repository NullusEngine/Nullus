#include "UI/Controls/CurveField.h"

#include "UI/Controls/CurveEditor.h"

namespace NLS::UI
{
namespace
{
    void FillLayout(UIElement& element)
    {
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 1.0f, 1.0f };
        element.SetLayout(layout);
    }
}

CurveField::CurveField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::CurveField, std::move(name), nodeGuid)
{
    AddClass("curve-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
}

void CurveField::ResolvePreview()
{
    // The reconciler may have replaced the preview child, leaving the cached pointer at a
    // destroyed element; re-resolving keeps Synchronize talking to the child in the tree.
    m_preview = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* preview = dynamic_cast<CurveEditor*>(child.get()))
            m_preview = preview;
    }
}

void CurveField::Synchronize(const CurveFieldOptions& options)
{
    ResolvePreview();
    m_options = options;
    if (m_preview == nullptr)
        RebuildPreview();
    if (m_preview != nullptr)
    {
        CurveEditorOptions previewOptions;
        previewOptions.curve = m_options.curve;
        previewOptions.interactive = false;
        previewOptions.showGrid = false;
        previewOptions.showKeys = false;
        previewOptions.control = m_options.control;
        m_preview->Synchronize(previewOptions);
    }
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void CurveField::RebuildPreview()
{
    auto preview = std::make_unique<CurveEditor>(GetName() + "/curve-preview");
    FillLayout(*preview);
    // Resolved through the preview's live parent at fire time, never a captured CurveField: the
    // reconciler copies this declaration's listener onto the retained preview, and a captured
    // field would be the destroyed declaration, not the element in the tree.
    preview->AddEventListener(UIEventType::Click,
        [](UIEvent& event)
        {
            auto* field = dynamic_cast<CurveField*>(
                event.currentTarget != nullptr ? event.currentTarget->GetParent() : nullptr);
            if (field != nullptr && field->OnOpenEditor && field->GetStyle().enabled)
                field->OnOpenEditor();
        });
    m_preview = &static_cast<CurveEditor&>(AddChild(std::move(preview)));
}
}
