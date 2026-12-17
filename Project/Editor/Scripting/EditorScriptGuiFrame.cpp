#include "Scripting/EditorScriptGuiFrame.h"

#include "Inspector/InspectorValueField.h"
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>

#include <algorithm>
#include <utility>

namespace NLS::Editor
{
namespace
{
thread_local EditorScriptGuiFrame* activeFrame = nullptr;

UI::UILayoutParams Stack(UI::UIStackDirection direction)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Stack;
    layout.direction = direction;
    layout.spacing = 4;
    layout.align = UI::UIAlign::Stretch;
    return layout;
}
}

EditorScriptGuiFrame::EditorScriptGuiFrame(EditorScriptHandle handle, UI::UIElement& root,
    std::shared_ptr<ScriptGuiEvents> events)
    : m_previous(std::exchange(activeFrame, this)), m_handle(handle), m_events(std::move(events)), m_groups{&root}
{
    auto layout = Stack(UI::UIStackDirection::Vertical);
    layout.size = root.GetLayout().size;
    layout.padding = {5, 5};
    layout.clipChildren = true;
    root.SetLayout(layout);
}

EditorScriptGuiFrame::~EditorScriptGuiFrame()
{
    m_events->edits.clear();
    activeFrame = m_previous;
}

EditorScriptGuiFrame* EditorScriptGuiFrame::For(EditorScriptHandle handle)
{
    return activeFrame && activeFrame->m_handle == handle ? activeFrame : nullptr;
}

std::string EditorScriptGuiFrame::NextId(std::string_view kind, std::string_view label)
{
    std::string key(kind);
    key += '/';
    key += label;
    return key + '/' + std::to_string(m_occurrences[key]++);
}

meta::Variant EditorScriptGuiFrame::TakeChange(const std::string& id)
{
    const auto found = m_events->edits.find(id);
    if (found == m_events->edits.end()) return {};
    auto value = std::move(found->second);
    m_events->edits.erase(found);
    return value;
}

void EditorScriptGuiFrame::Add(std::unique_ptr<UI::UIElement> control, float height)
{
    auto layout = control->GetLayout();
    layout.size.y = height;
    if (m_groups.back()->GetLayout().direction == UI::UIStackDirection::Horizontal)
        layout.flexGrow = 1;
    control->SetLayout(layout);
    m_groups.back()->AddChild(std::move(control));
}

void EditorScriptGuiFrame::Label(std::string text, Maths::Color color)
{
    auto label = std::make_unique<UI::Label>(NextId("label", text));
    auto style = label->GetStyle();
    style.color = color;
    label->SetStyle(style);
    label->SetText(std::move(text));
    Add(std::move(label), 22);
}

void EditorScriptGuiFrame::Space(float height)
{
    Add(std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NextId("space", {})),
        (std::clamp)(height, 0.0f, 1000.0f));
}

void EditorScriptGuiFrame::BeginGroup(bool horizontal)
{
    auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NextId("group", horizontal ? "row" : "column"));
    group->SetLayout(Stack(horizontal ? UI::UIStackDirection::Horizontal : UI::UIStackDirection::Vertical));
    auto& groupRoot = m_groups.back()->AddChild(std::move(group));
    m_groups.push_back(&groupRoot);
}

void EditorScriptGuiFrame::EndGroup()
{
    if (m_groups.size() > 1) m_groups.pop_back();
}

bool EditorScriptGuiFrame::Button(std::string label, bool enabled)
{
    const auto id = NextId("button", label);
    const bool clicked = enabled && TakeChange(id).IsValid();
    auto control = std::make_unique<UI::Button>(id);
    control->SetText(std::move(label));
    control->SetEnabled(enabled);
    control->SetBackgroundColor({0.19f, 0.22f, 0.27f, 1});
    if (enabled)
        control->AddEventListener(UI::UIEventType::Click, [events = std::weak_ptr(m_events), id](UI::UIEvent&) {
            if (auto pending = events.lock()) pending->edits.insert_or_assign(id, meta::Variant(true));
        });
    Add(std::move(control), 25);
    return clicked;
}

meta::Variant EditorScriptGuiFrame::Field(std::string label, meta::Variant value, uint8_t kind,
    std::optional<float> minimum, std::optional<float> maximum)
{
    const auto id = NextId("field/" + std::to_string(kind), label);
    auto change = TakeChange(id);
    if (!label.empty()) Label(label);
    PropertyNode property;
    property.path = PropertyPath(id);
    property.kind = static_cast<InspectorPropertyKind>(kind);
    property.metadata.min = minimum;
    property.metadata.max = maximum;
    if (change.IsValid() && change.GetType() == value.GetType()) value = change;
    else change = {};
    auto control = BuildInspectorValueField(property, value, false,
        [events = std::weak_ptr(m_events), id](meta::Variant edited, uint64_t) {
            if (auto pending = events.lock()) pending->edits.insert_or_assign(id, std::move(edited));
        });
    Add(std::move(control), 25);
    return change;
}
}
