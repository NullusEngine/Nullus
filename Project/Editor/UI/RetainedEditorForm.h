#pragma once

#include "Assets/EditorAssetDragPayload.h"
#include "Inspector/InspectorValueField.h"
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ScrollView.h>

namespace NLS::Editor
{
// Absolute rows within a clipped scroll surface for editor document forms.
class RetainedEditorForm
{
public:
    explicit RetainedEditorForm(std::string name, float width, float height)
        : m_root(std::make_unique<UI::ScrollView>(std::move(name))), m_width(width)
    {
        UI::ScrollViewOptions options;
        options.region.size = {width, height};
        options.region.border = false;
        m_root->Synchronize(options);
    }

    static void Place(UI::UIElement& element, Maths::Rect rect)
    {
        UI::UILayoutParams layout;
        layout.offsetMin = {rect.x, rect.y};
        layout.size = {(std::max)(0.0f, rect.width), (std::max)(0.0f, rect.height)};
        layout.clipChildren = true;
        element.SetLayout(layout);
    }

    void Label(std::string id, std::string text)
    {
        auto element = std::make_unique<UI::Label>(std::move(id));
        element->SetText(std::move(text));
        Add(std::move(element), 24.0f);
    }

    void Button(std::string id, std::string text, std::function<void()> action, bool selected = false)
    {
        auto element = std::make_unique<UI::Button>(std::move(id));
        element->SetText(std::move(text));
        element->SetSelected(selected);
        element->SetEnabled(static_cast<bool>(action));
        element->AddClass("editor-control");
        if (selected)
            element->AddClass("editor-control--selected");
        if (action) element->AddEventListener(UI::UIEventType::Click,
            [action = std::move(action)](UI::UIEvent&) { action(); });
        Add(std::move(element), 25.0f);
    }

    // A reference field's drop zone, in scroll-content coordinates. The owning
    // panel copies these out of the form after building and hit-tests them in
    // HandleExternalAssetDrag, mirroring the Inspector's external asset zones.
    struct DropZone
    {
        Maths::Rect rect{};
        std::string id;
        std::function<bool(const EditorAssetDragPayload&)> accepts;
        std::function<void(const EditorAssetDragPayload&)> assign;
    };

    void FieldWithDrop(PropertyNode property, const meta::Variant& value, PropertyValueCommit commit,
        std::function<bool(const EditorAssetDragPayload&)> accepts,
        std::function<void(const EditorAssetDragPayload&)> assign)
    {
        const float height = property.metadata.multiline ? 140.0f : 25.0f;
        if (accepts && assign)
        {
            m_dropZones.push_back(
                { { m_width * 0.39f, m_y, m_width * 0.61f - margin, height },
                    property.path.ToString(), std::move(accepts), std::move(assign) });
        }
        Field(std::move(property), value, std::move(commit));
    }

    [[nodiscard]] const std::vector<DropZone>& DropZones() const { return m_dropZones; }

    void Field(PropertyNode property, const meta::Variant& value, PropertyValueCommit commit)
    {
        auto label = std::make_unique<UI::Label>("label/" + property.path.ToString());
        label->SetText(property.displayName);
        Place(*label, {margin, m_y, m_width * 0.37f, 25});
        m_root->AddChild(std::move(label));
        const float height = property.metadata.multiline ? 140.0f : 25.0f;
        auto element = BuildInspectorValueField(property, value, false, std::move(commit));
        Place(*element, {m_width * 0.39f, m_y, m_width * 0.61f - margin, height});
        m_root->AddChild(std::move(element));
        m_y += height + margin;
    }

    /// @brief Locate the next row in scroll-content coordinates.
    /// @return Top edge of the next row in points.
    [[nodiscard]] float NextRowTop() const { return m_y; }

    void Add(std::unique_ptr<UI::UIElement> element, float height)
    {
        Place(*element, {margin, m_y, m_width - 2 * margin, height});
        m_root->AddChild(std::move(element));
        m_y += height + margin;
    }

    std::unique_ptr<UI::UIElement> Finish(std::string hoveredDropId = {})
    {
        m_root->SetContentExtent({m_width, m_y});
        if (!hoveredDropId.empty())
        {
            for (const auto& zone : m_dropZones)
            {
                if (zone.id != hoveredDropId)
                    continue;
                auto highlight = std::make_unique<UI::UIElement>(
                    UI::UIElementType::Panel, "reference-drop-highlight/" + zone.id);
                highlight->SetInteractive(false);
                UI::UIStyle style = highlight->GetStyle();
                style.borderWidth = 1.0f;
                style.borderColor = { 0.36f, 0.62f, 0.96f, 1.0f };
                style.backgroundColor = { 0.28f, 0.52f, 0.86f, 0.14f };
                highlight->SetStyle(style);
                Place(*highlight, zone.rect);
                m_root->AddChild(std::move(highlight));
                break;
            }
        }
        return std::move(m_root);
    }

private:
    static constexpr float margin = 4.0f;
    std::unique_ptr<UI::ScrollView> m_root;
    float m_width;
    float m_y = margin;
    std::vector<DropZone> m_dropZones;
};

inline PropertyNode FormProperty(std::string id, std::string title, InspectorPropertyKind kind)
{
    PropertyNode node;
    node.path = PropertyPath(std::move(id));
    node.displayName = std::move(title);
    node.kind = kind;
    return node;
}

inline PropertyNode FormChoice(std::string id, std::string title, std::initializer_list<const char*> items)
{
    auto property = FormProperty(std::move(id), std::move(title), InspectorPropertyKind::Choice);
    int32_t index = 0;
    for (const char* item : items) property.choices.push_back({{}, item, {}, true, meta::Variant(index++)});
    return property;
}
}
