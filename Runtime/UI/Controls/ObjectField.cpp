#include "UI/Controls/ObjectField.h"

#include "UI/Controls/Button.h"

#include <utility>

namespace NLS::UI
{
ObjectField::ObjectField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::ObjectField, std::move(name), nodeGuid)
{
    AddClass("object-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);

    auto display = std::make_unique<Button>(GetName() + "/display");
    UILayoutParams displayLayout;
    displayLayout.mode = UILayoutMode::Absolute;
    displayLayout.anchorMin = { 0.0f, 0.0f };
    displayLayout.anchorMax = { 0.84f, 1.0f };
    displayLayout.offsetMax = { -2.0f, 0.0f };
    display->SetLayout(displayLayout);
    display->AddClass("object-field__display");
    // Owners are resolved from the button's live parent at fire time: listener refresh copies
    // this declaration's listener onto the retained button, and a captured ObjectField would be
    // the destroyed declaration, not the element in the tree.
    display->AddEventListener(UIEventType::Click,
        [](UIEvent& event)
        {
            auto* field = dynamic_cast<ObjectField*>(event.currentTarget != nullptr ? event.currentTarget->GetParent() : nullptr);
            if (field != nullptr && field->OnOpenRequested)
                field->OnOpenRequested();
        });
    m_displayButton = &static_cast<Button&>(AddChild(std::move(display)));

    auto ping = std::make_unique<Button>(GetName() + "/ping");
    ping->SetText("Ping");
    UILayoutParams pingLayout;
    pingLayout.mode = UILayoutMode::Absolute;
    pingLayout.anchorMin = { 0.86f, 0.0f };
    pingLayout.anchorMax = { 1.0f, 1.0f };
    ping->SetLayout(pingLayout);
    ping->AddClass("object-field__ping");
    ping->AddEventListener(UIEventType::Click,
        [](UIEvent& event)
        {
            auto* field = dynamic_cast<ObjectField*>(event.currentTarget != nullptr ? event.currentTarget->GetParent() : nullptr);
            if (field != nullptr && field->OnPingRequested)
                field->OnPingRequested();
        });
    m_pingButton = &static_cast<Button&>(AddChild(std::move(ping)));
}

AnimationClipField::AnimationClipField(std::string name, const NLS::Guid nodeGuid)
    : ObjectField(std::move(name), nodeGuid)
{
    AddClass("animation-clip-field");
    SetElementType(UIElementType::AnimationClipField);
}

void ObjectField::Synchronize(const ObjectFieldOptions& options)
{
    m_options = options;
    const bool disabled = options.control.disabled || options.control.readOnly;
    if (m_displayButton != nullptr)
    {
        m_displayButton->SetText(options.displayText);
        m_displayButton->SetEnabled(!disabled);
    }
    if (m_pingButton != nullptr)
        m_pingButton->SetEnabled(options.pingEnabled && !disabled);
    SetEnabled(!disabled);
}
}
