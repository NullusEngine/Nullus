#include "IMGUI/GUILayout.h"

#include "IMGUI/Event.h"
#include "IMGUI/GUIClip.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace NLS::IMGUI
{
namespace
{
    struct LayoutEntry
    {
        NLS::Maths::Rect rect{};
        float width = 0.0f;
        float height = 0.0f;
        bool group = false;
        int groupIndex = -1;
        bool expandWidth = false;
        bool expandHeight = false;
    };

    struct LayoutGroup
    {
        bool vertical = true;
        float spacing = 2.0f;
        float width = 0.0f;
        float height = 0.0f;
        bool expandWidth = false;
        bool expandHeight = false;
        NLS::Maths::Rect rect{};
        std::vector<LayoutEntry> entries;
    };

    struct LayoutState
    {
        uint32_t instanceId = 0u;
        NLS::Maths::Vector2 surface{ 0.0f, 0.0f };
        std::vector<LayoutGroup> groups;
        std::vector<NLS::Maths::Rect> cachedRects;
        std::vector<int> groupStack;
        std::vector<NLS::Maths::Vector2> scrollOffsets;
        uint32_t repaintCursor = 0u;
        uint32_t lastEntryCount = 0u;
        bool hasCache = false;
    };

    LayoutState& State()
    {
        static thread_local LayoutState state;
        return state;
    }

    bool IsLayoutEvent()
    {
        const Event* event = Event::CurrentOrNull();
        return event == nullptr || event->type == EventType::Layout;
    }

    float OptionValue(const std::span<const GUILayoutOption> options, const GUILayoutOptionType type, const float fallback)
    {
        for (const auto& option : options)
        {
            if (option.type == type)
                return option.value;
        }
        return fallback;
    }

    bool OptionFlag(const std::span<const GUILayoutOption> options, const GUILayoutOptionType type)
    {
        for (const auto& option : options)
        {
            if (option.type == type)
                return option.value > 0.0f;
        }
        return false;
    }

    NLS::Maths::Vector2 MeasureGroup(const LayoutState& state, const int groupIndex)
    {
        const auto& group = state.groups[static_cast<size_t>(groupIndex)];
        float main = 0.0f;
        float cross = 0.0f;
        bool first = true;
        for (const auto& entry : group.entries)
        {
            float entryMain = 0.0f;
            float entryCross = 0.0f;
            if (entry.group)
            {
                const auto nested = MeasureGroup(state, entry.groupIndex);
                entryMain = group.vertical ? nested.y : nested.x;
                entryCross = group.vertical ? nested.x : nested.y;
            }
            else
            {
                entryMain = group.vertical ? entry.height : entry.width;
                entryCross = group.vertical ? entry.width : entry.height;
            }

            if (!first)
                main += group.spacing;
            first = false;
            main += entryMain;
            cross = (std::max)(cross, entryCross);
        }

        float width = group.vertical ? cross : main;
        float height = group.vertical ? main : cross;
        width = (std::max)(width, group.width);
        height = (std::max)(height, group.height);
        return { width, height };
    }

    void PlaceGroup(LayoutState& state, const int groupIndex, const NLS::Maths::Rect& area,
        std::vector<NLS::Maths::Rect>* leafOutput)
    {
        auto& group = state.groups[static_cast<size_t>(groupIndex)];
        float cursor = group.vertical ? area.y : area.x;
        bool first = true;
        for (auto& entry : group.entries)
        {
            if (!first)
                cursor += group.spacing;
            first = false;

            float width = entry.width;
            float height = entry.height;
            if (entry.group)
            {
                const auto measured = MeasureGroup(state, entry.groupIndex);
                width = measured.x;
                height = measured.y;
            }
            if (group.vertical)
            {
                if (entry.expandWidth || width <= 0.0f)
                    width = area.width;
            }

            if (group.vertical)
            {
                if (height <= 0.0f)
                    height = static_cast<float>(0);
                entry.rect = { area.x, cursor, width, height };
                if (entry.group)
                    PlaceGroup(state, entry.groupIndex, entry.rect, leafOutput);
                else if (leafOutput != nullptr)
                    leafOutput->push_back(entry.rect);
                cursor += height;
            }
            else
            {
                if (entry.expandHeight || height <= 0.0f)
                    height = area.height;
                entry.rect = { cursor, area.y, width, height };
                if (entry.group)
                    PlaceGroup(state, entry.groupIndex, entry.rect, leafOutput);
                else if (leafOutput != nullptr)
                    leafOutput->push_back(entry.rect);
                cursor += width;
            }
        }
    }

    void Flatten(const LayoutState& state, const int groupIndex, std::vector<NLS::Maths::Rect>& output)
    {
        for (const auto& entry : state.groups[static_cast<size_t>(groupIndex)].entries)
        {
            if (entry.group)
                Flatten(state, entry.groupIndex, output);
            else
                output.push_back(entry.rect);
        }
    }
}

void GUILayoutUtility::Begin(const uint32_t instanceId, const NLS::Maths::Vector2 surfaceSize)
{
    auto& state = State();
    state.instanceId = instanceId;
    state.surface = surfaceSize;
    state.repaintCursor = 0u;

    if (!IsLayoutEvent())
        return;

    state.groups.clear();
    state.groupStack.clear();
    state.scrollOffsets.clear();
    state.cachedRects.clear();
    state.lastEntryCount = 0u;
    state.hasCache = false;

    LayoutGroup root;
    root.vertical = true;
    root.width = surfaceSize.x;
    root.height = surfaceSize.y;
    root.expandWidth = true;
    root.expandHeight = true;
    state.groups.push_back(std::move(root));
    state.groupStack.push_back(0);
}

void GUILayoutUtility::End(const uint32_t instanceId)
{
    auto& state = State();
    if (state.instanceId != instanceId)
        return;

    if (!IsLayoutEvent())
        return;

    if (state.groupStack.size() != 1u || state.groups.empty())
        return;

    // The root group is laid out against the whole surface. Nested groups get their rect from this pass.
    state.groups[0].rect = { 0.0f, 0.0f, state.surface.x, state.surface.y };
    std::vector<NLS::Maths::Rect> leaves;
    PlaceGroup(state, 0, state.groups[0].rect, &leaves);
    state.cachedRects = std::move(leaves);
    state.lastEntryCount = static_cast<uint32_t>(state.cachedRects.size());
    state.hasCache = true;
    state.groupStack.clear();
}

void GUILayoutUtility::BeginGroup(const bool vertical, const std::span<const GUILayoutOption> options)
{
    if (!IsLayoutEvent())
        return;

    auto& state = State();
    LayoutGroup group;
    group.vertical = vertical;
    group.width = OptionValue(options, GUILayoutOptionType::Width, 0.0f);
    group.height = OptionValue(options, GUILayoutOptionType::Height, 0.0f);
    group.expandWidth = OptionFlag(options, GUILayoutOptionType::ExpandWidth);
    group.expandHeight = OptionFlag(options, GUILayoutOptionType::ExpandHeight);

    const int index = static_cast<int>(state.groups.size());
    state.groups.push_back(std::move(group));

    LayoutEntry entry;
    entry.group = true;
    entry.groupIndex = index;
    entry.expandWidth = state.groups[static_cast<size_t>(index)].expandWidth;
    entry.expandHeight = state.groups[static_cast<size_t>(index)].expandHeight;
    state.groups[static_cast<size_t>(state.groupStack.back())].entries.push_back(entry);
    state.groupStack.push_back(index);
}

void GUILayoutUtility::EndGroup()
{
    if (!IsLayoutEvent())
        return;

    auto& state = State();
    if (state.groupStack.size() <= 1u)
        return;
    state.groupStack.pop_back();
}

NLS::Maths::Rect GUILayoutUtility::GetRect(const float width, const float height,
    const std::span<const GUILayoutOption> options)
{
    auto& state = State();
    if (!IsLayoutEvent())
    {
        if (!state.hasCache || state.repaintCursor >= state.cachedRects.size())
            return { 0.0f, 0.0f, width, height };
        auto rect = state.cachedRects[state.repaintCursor++];
        for (const auto& offset : state.scrollOffsets)
        {
            rect.x += offset.x;
            rect.y += offset.y;
        }
        return rect;
    }

    LayoutEntry entry;
    entry.width = OptionValue(options, GUILayoutOptionType::Width, width);
    entry.height = OptionValue(options, GUILayoutOptionType::Height, height);
    entry.expandWidth = OptionFlag(options, GUILayoutOptionType::ExpandWidth);
    entry.expandHeight = OptionFlag(options, GUILayoutOptionType::ExpandHeight);
    if (!state.groupStack.empty())
        state.groups[static_cast<size_t>(state.groupStack.back())].entries.push_back(entry);

    return { 0.0f, 0.0f, entry.width, entry.height };
}

void GUILayoutUtility::SetSurfaceSize(const NLS::Maths::Vector2 surfaceSize)
{
    State().surface = surfaceSize;
}

uint32_t GUILayoutUtility::GetLastLayoutEntryCount()
{
    return State().lastEntryCount;
}

bool GUILayoutUtility::HasCachedLayout()
{
    return State().hasCache;
}

void GUILayoutUtility::Reset()
{
    auto& state = State();
    state.groups.clear();
    state.groupStack.clear();
    state.cachedRects.clear();
    state.repaintCursor = 0u;
    state.lastEntryCount = 0u;
    state.hasCache = false;
}

void GUILayout::BeginVertical(const std::span<const GUILayoutOption> options)
{
    GUILayoutUtility::BeginGroup(true, options);
}

void GUILayout::EndVertical()
{
    GUILayoutUtility::EndGroup();
}

void GUILayout::BeginHorizontal(const std::span<const GUILayoutOption> options)
{
    GUILayoutUtility::BeginGroup(false, options);
}

void GUILayout::EndHorizontal()
{
    GUILayoutUtility::EndGroup();
}

void GUILayout::Space(const float pixels)
{
    GUILayoutUtility::GetRect(0.0f, pixels);
}

void GUILayout::Label(const GUIContent& content, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot,
    const std::span<const GUILayoutOption> options)
{
    const float height = static_cast<float>(style.fontSize) * 1.25f + style.padding[2] + style.padding[3];
    const auto rect = GUILayoutUtility::GetRect(0.0f, height, options);
    GUI::Label(rect, content, style, snapshot);
}

bool GUILayout::Button(const GUIContent& content, const GUIStyle& style, const bool on,
    NLS::UI::UIDrawSnapshot& snapshot, const std::span<const GUILayoutOption> options)
{
    const float height = static_cast<float>(style.fontSize) * 1.25f + style.padding[2] + style.padding[3];
    const auto rect = GUILayoutUtility::GetRect(0.0f, height, options);
    return GUI::Button(rect, content, style, on, snapshot);
}
bool GUILayout::PasswordField(TextEditor& editor, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot,
    const std::span<const GUILayoutOption> options)
{
    const float height = static_cast<float>(style.fontSize) * 1.25f + style.padding[2] + style.padding[3];
    const auto rect = GUILayoutUtility::GetRect(0.0f, height, options);
    return GUI::PasswordField(rect, editor, style, snapshot);
}

bool GUILayout::TextArea(TextEditor& editor, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot,
    const std::span<const GUILayoutOption> options)
{
    const auto rect = GUILayoutUtility::GetRect(0.0f, 60.0f, options);
    return GUI::TextArea(rect, editor, style, snapshot);
}

bool GUILayout::Toggle(const bool value, const GUIContent& content, const GUIStyle& style,
    NLS::UI::UIDrawSnapshot& snapshot, const std::span<const GUILayoutOption> options)
{
    const float height = static_cast<float>(style.fontSize) * 1.25f + style.padding[2] + style.padding[3];
    const auto rect = GUILayoutUtility::GetRect(0.0f, height, options);
    return GUI::Toggle(rect, value, content, style, snapshot);
}

float GUILayout::HorizontalSlider(const float value, const float leftValue, const float rightValue,
    const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot, const std::span<const GUILayoutOption> options)
{
    const float height = static_cast<float>(style.fontSize) * 1.25f + style.padding[2] + style.padding[3];
    const auto rect = GUILayoutUtility::GetRect(0.0f, height, options);
    return GUI::HorizontalSlider(rect, value, leftValue, rightValue, style, snapshot);
}

float GUILayout::VerticalSlider(const float value, const float bottomValue, const float topValue,
    const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot, const std::span<const GUILayoutOption> options)
{
    const float width = static_cast<float>(style.fontSize) * 1.25f + style.padding[0] + style.padding[1];
    const auto rect = GUILayoutUtility::GetRect(width, 100.0f, options);
    return GUI::VerticalSlider(rect, value, bottomValue, topValue, style, snapshot);
}

int GUILayout::SelectionGrid(const int selected, const std::vector<GUIContent>& texts, const int xCount,
    const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot, const std::span<const GUILayoutOption> options)
{
    const int columns = xCount > 0 ? xCount : static_cast<int>(texts.size());
    const int rows = columns > 0 ? (static_cast<int>(texts.size()) + columns - 1) / columns : 0;
    const float height = static_cast<float>(rows) *
        (static_cast<float>(style.fontSize) * 1.25f + style.padding[2] + style.padding[3]);
    const auto rect = GUILayoutUtility::GetRect(0.0f, height, options);
    return GUI::SelectionGrid(rect, selected, texts, xCount, style, snapshot);
}

int GUILayout::Toolbar(const int selected, const std::vector<GUIContent>& texts, const GUIStyle& style,
    NLS::UI::UIDrawSnapshot& snapshot, const std::span<const GUILayoutOption> options)
{
    const float height = static_cast<float>(style.fontSize) * 1.25f + style.padding[2] + style.padding[3];
    const auto rect = GUILayoutUtility::GetRect(0.0f, height, options);
    return GUI::Toolbar(rect, selected, texts, style, snapshot);
}

void GUILayout::ProgressBar(const float value, const GUIContent& content, const GUIStyle& style,
    NLS::UI::UIDrawSnapshot& snapshot, const std::span<const GUILayoutOption> options)
{
    const float height = static_cast<float>(style.fontSize) * 1.25f + style.padding[2] + style.padding[3];
    const auto rect = GUILayoutUtility::GetRect(0.0f, height, options);
    GUI::ProgressBar(rect, value, content, style, snapshot);
}

void GUILayout::FlexibleSpace()
{
    GUILayoutUtility::GetRect(0.0f, 0.0f,
        std::array{ GUILayoutOption::ExpandWidth(true), GUILayoutOption::ExpandHeight(true) });
}

NLS::Maths::Vector2 GUILayout::BeginScrollView(NLS::Maths::Vector2 scrollPosition,
    const NLS::Maths::Rect& position, const NLS::Maths::Rect& contentRect)
{
    const float maxX = (std::max)(0.0f, contentRect.width - position.width);
    const float maxY = (std::max)(0.0f, contentRect.height - position.height);
    scrollPosition.x = (std::clamp)(scrollPosition.x, 0.0f, maxX);
    scrollPosition.y = (std::clamp)(scrollPosition.y, 0.0f, maxY);

    if (Event* event = Event::CurrentOrNull(); event != nullptr && event->type == EventType::ScrollWheel)
    {
        const bool inside = event->mousePosition.x >= position.x &&
            event->mousePosition.x <= position.x + position.width &&
            event->mousePosition.y >= position.y &&
            event->mousePosition.y <= position.y + position.height;
        if (inside)
        {
            scrollPosition.y = (std::clamp)(scrollPosition.y - event->scrollDelta * 40.0f, 0.0f, maxY);
            event->Use();
        }
    }

    GUIClip::Current().Push(position);
    State().scrollOffsets.push_back({ -scrollPosition.x, -scrollPosition.y });
    return scrollPosition;
}

void GUILayout::EndScrollView()
{
    if (!State().scrollOffsets.empty())
        State().scrollOffsets.pop_back();
    GUIClip::Current().Pop();
}

}
