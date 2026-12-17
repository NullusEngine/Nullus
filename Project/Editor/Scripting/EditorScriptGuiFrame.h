#pragma once

#include <Reflection/Variant.h>
#include <UI/Core/UIElement.h>

#include "Scripting/EditorScriptAbi.h"

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace NLS::Editor
{
struct ScriptGuiEvents
{
    std::unordered_map<std::string, meta::Variant> edits;
};

// Collects a managed OnGUI call in one retained tree. A committed edit is
// returned to the managed caller the next time it declares the same control.
class EditorScriptGuiFrame final
{
public:
    EditorScriptGuiFrame(EditorScriptHandle handle, UI::UIElement& root, std::shared_ptr<ScriptGuiEvents> events);
    ~EditorScriptGuiFrame();
    EditorScriptGuiFrame(const EditorScriptGuiFrame&) = delete;
    EditorScriptGuiFrame& operator=(const EditorScriptGuiFrame&) = delete;

    static EditorScriptGuiFrame* For(EditorScriptHandle handle);
    void Label(std::string text, Maths::Color color = {1, 1, 1, 1});
    void Space(float height);
    void BeginGroup(bool horizontal);
    void EndGroup();
    bool Button(std::string label, bool enabled);
    meta::Variant Field(std::string label, meta::Variant value, uint8_t kind,
        std::optional<float> minimum = {}, std::optional<float> maximum = {});

private:
    std::string NextId(std::string_view kind, std::string_view label);
    meta::Variant TakeChange(const std::string& id);
    void Add(std::unique_ptr<UI::UIElement> control, float height);

    EditorScriptGuiFrame* m_previous = nullptr;
    EditorScriptHandle m_handle;
    std::shared_ptr<ScriptGuiEvents> m_events;
    std::vector<UI::UIElement*> m_groups;
    std::unordered_map<std::string, size_t> m_occurrences;
};
}
