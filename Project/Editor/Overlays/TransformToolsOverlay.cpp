#include "Overlays/TransformToolsOverlay.h"

#include "Panels/SceneView.h"

#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"

#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>

#include <array>
#include <functional>
#include <string>

namespace
{
using namespace NLS;
using namespace NLS::Editor;

UI::UILayoutParams ItemLayout(const Maths::Vector2 size)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {0.0f, 0.0f};
    layout.size = size;
    layout.clipChildren = true;
    return layout;
}
} // namespace

bool NLS::Editor::TransformToolsOverlay::Initialize(UI::Panel& panel,
                                                    const NLS::meta::OverlayAttribute& attribute)
{
    auto* view = dynamic_cast<SceneView*>(&panel);
    if (view == nullptr)
        return false;
    m_view = view;
    SetDescriptor(MakeOverlayDescriptor(&attribute, {.collapsedLabel = "Tools", .headerHeight = 21.0f, .drawFrame = true, .icon = std::string(ToolbarTransform.value)}));
    return true;
}

std::unique_ptr<NLS::UI::UIElement> NLS::Editor::TransformToolsOverlay::CreatePanelContent(const OverlayFrame& frame)
{
    auto tools = BuildToolbar(frame, OverlayToolbarAxis::Horizontal);
    if (!tools)
        return {};
    auto row = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "transform-tool-row");
    row->SetInteractive(false);
    auto layout = tools->GetLayout();
    const float start = (std::max)(0.0f, frame.content.width - layout.size.x - 2);
    if (start >= 94)
    {
        auto label = std::make_unique<UI::Label>("transform-tool-context");
        label->SetText("Game Object");
        label->SetInteractive(false);
        auto text = ItemLayout({start - 24, frame.content.height});
        text.offsetMin.x = 24;
        label->SetLayout(text);
        row->AddChild(std::move(label));
        if (auto* icons = SceneView::ResolveToolbarIcons())
        {
            if (auto icon = icons->MakeIconElement("transform-object-icon", ToolbarWireframe, {16, 16}, IconState::Normal))
            {
                auto shape = ItemLayout({16, 16});
                shape.offsetMin = {4, 3};
                icon->SetLayout(shape);
                icon->SetInteractive(false);
                row->AddChild(std::move(icon));
            }
        }
    }
    layout.offsetMin = {start, 0};
    tools->SetLayout(layout);
    row->AddChild(std::move(tools));
    return row;
}

std::vector<std::unique_ptr<NLS::UI::UIElement>> NLS::Editor::TransformToolsOverlay::CreateToolbarItems(
    const OverlayFrame&)
{
    std::vector<std::unique_ptr<UI::UIElement>> items;
    if (m_view == nullptr)
        return items;

    constexpr float kButtonWidth = 29.0f;
    constexpr float kButtonHeight = 20.0f;
    const auto state = m_view->GetToolbarState();
    IconPainter* icons = SceneView::ResolveToolbarIcons();

    const auto addButton = [&](const std::string& id, const std::string& text, std::function<void()> action, const bool selected, const std::string_view iconId)
    {
        auto button = std::make_unique<UI::Button>(id);
        button->SetText(text);
        button->SetSelected(selected);
        button->SetTooltip(text);
        button->SetEnabled(static_cast<bool>(action));
        button->AddClass("editor-control");
        button->SetLayout(ItemLayout({kButtonWidth, kButtonHeight}));
        if (icons != nullptr && !iconId.empty())
        {
            auto icon = icons->MakeIconElement(id + "/icon", IconId{iconId}, {16.0f, 16.0f}, selected ? IconState::Selected : action ? IconState::Normal :
                                                                                                                                       IconState::Disabled);
            if (icon)
            {
                UI::UILayoutParams iconLayout;
                iconLayout.mode = UI::UILayoutMode::Absolute;
                iconLayout.offsetMin = {(kButtonWidth - 16.0f) * 0.5f, (kButtonHeight - 16.0f) * 0.5f};
                iconLayout.size = {16.0f, 16.0f};
                icon->SetLayout(iconLayout);
                button->SetText(std::string{});
                button->AddChild(std::move(icon));
            }
        }
        if (action)
            button->AddEventListener(UI::UIEventType::Click,
                                     [action = std::move(action)](UI::UIEvent&)
                                     { action(); });
        items.push_back(std::move(button));
    };

    struct Tool
    {
        const char* id;
        const char* label;
        EGizmoOperation operation;
    };
    constexpr std::array tools{
        Tool{"tool-view", "View", EGizmoOperation::VIEW},
        Tool{"tool-move", "Move", EGizmoOperation::TRANSLATE},
        Tool{"tool-rotate", "Rotate", EGizmoOperation::ROTATE},
        Tool{"tool-scale", "Scale", EGizmoOperation::SCALE},
        Tool{"tool-rect", "Rect", EGizmoOperation::RECT},
        Tool{"tool-transform", "Transform", EGizmoOperation::TRANSFORM}};
    const auto iconFor = [](const EGizmoOperation operation) -> std::string_view
    {
        switch (operation)
        {
            case EGizmoOperation::VIEW:
                return ToolbarView.value;
            case EGizmoOperation::TRANSLATE:
                return ToolbarMove.value;
            case EGizmoOperation::ROTATE:
                return ToolbarRotate.value;
            case EGizmoOperation::SCALE:
                return ToolbarScale.value;
            case EGizmoOperation::RECT:
                return ToolbarRect.value;
            case EGizmoOperation::TRANSFORM:
                return ToolbarTransform.value;
            default:
                return {};
        }
    };
    for (const auto& tool : tools)
        addButton(tool.id, tool.label, [view = m_view, operation = tool.operation]
                  { view->SetCurrentGizmoOperation(operation); },
                  state.operation == tool.operation,
                  iconFor(tool.operation));

    return items;
}
