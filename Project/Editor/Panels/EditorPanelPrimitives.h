#pragma once

#include "Core/EditorStyle.h"
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/UIElement.h>

#include <memory>
#include <string>

namespace NLS::Editor
{
inline void ApplyPanelSurface(UI::UIElement& element)
{
    element.AddClass("editor-surface");
    element.SetAccessibilityRole(UI::UIAccessibilityRole::Panel);
}

inline void ApplyPanelControl(UI::Button& button, const bool selected = false)
{
    button.AddClass("editor-control");
    if (selected) button.AddClass("editor-control--selected");
    else button.RemoveClass("editor-control--selected");
    button.SetSelected(selected);
}

inline void ApplyPanelSearchField(UI::TextField& field)
{
    field.AddClass("editor-search");
}

inline void ApplyPanelRow(UI::UIElement& row, const bool selected, const bool dropTarget = false)
{
    row.AddClass("editor-row");
    if (selected) row.AddClass("editor-row--selected");
    else row.RemoveClass("editor-row--selected");
    if (dropTarget) row.AddClass("editor-row--drop-target");
    else row.RemoveClass("editor-row--drop-target");
}

inline UI::Label& AddPanelMessage(UI::UIElement& parent, std::string id, std::string text,
    float x, float y, float width, bool error = false)
{
    auto label = std::make_unique<UI::Label>(std::move(id));
    label->SetText(std::move(text));
    label->AddClass(error ? "editor-error-state" : "editor-empty-state");
    label->SetAccessibilityRole(UI::UIAccessibilityRole::Label);
    label->SetAccessibilityLabel(label->GetText());
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {width, GetEditorMetrics().controlHeight};
    label->SetLayout(layout);
    return static_cast<UI::Label&>(parent.AddChild(std::move(label)));
}

inline UI::Label& AddPanelHeader(UI::UIElement& parent, std::string id, std::string text,
    float x, float y, float width)
{
    auto header = std::make_unique<UI::Label>(std::move(id));
    header->SetText(std::move(text));
    header->AddClass("editor-panel-header");
    header->SetAccessibilityRole(UI::UIAccessibilityRole::Label);
    header->SetAccessibilityLabel(header->GetText());
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {width, GetEditorMetrics().panelHeaderHeight};
    header->SetLayout(layout);
    return static_cast<UI::Label&>(parent.AddChild(std::move(header)));
}

inline UI::UIElement& AddPanelToolbar(UI::UIElement& parent, std::string id,
    float x, float y, float width, float height)
{
    auto toolbar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, std::move(id));
    toolbar->AddClass("editor-panel-toolbar");
    toolbar->SetAccessibilityRole(UI::UIAccessibilityRole::Group);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {width, height};
    layout.clipChildren = true;
    toolbar->SetLayout(layout);
    return parent.AddChild(std::move(toolbar));
}

inline UI::UIElement& AddPanelSplitter(UI::UIElement& parent, std::string id,
    float x, float y, float width, float height)
{
    auto splitter = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, std::move(id));
    splitter->AddClass("editor-splitter");
    splitter->SetInteractive(true);
    splitter->SetAccessibilityRole(UI::UIAccessibilityRole::Group);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {width, height};
    splitter->SetLayout(layout);
    return parent.AddChild(std::move(splitter));
}

inline UI::UIElement& AddPanelPropertyRow(UI::UIElement& parent, std::string id, std::string label,
    float x, float y, float width, float labelWidth)
{
    auto row = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, std::move(id));
    row->AddClass("editor-property-row");
    row->SetAccessibilityRole(UI::UIAccessibilityRole::Group);
    UI::UILayoutParams rowLayout;
    rowLayout.mode = UI::UILayoutMode::Absolute;
    rowLayout.offsetMin = {x, y};
    rowLayout.size = {width, GetEditorMetrics().controlHeight};
    row->SetLayout(rowLayout);
    auto labelElement = std::make_unique<UI::Label>("label");
    labelElement->SetText(std::move(label));
    labelElement->AddClass("editor-property-label");
    labelElement->SetAccessibilityRole(UI::UIAccessibilityRole::Label);
    labelElement->SetAccessibilityLabel(labelElement->GetText());
    UI::UILayoutParams labelLayout;
    labelLayout.mode = UI::UILayoutMode::Absolute;
    labelLayout.offsetMin = {4.0f, 0.0f};
    labelLayout.size = {labelWidth, GetEditorMetrics().controlHeight};
    labelElement->SetLayout(labelLayout);
    row->AddChild(std::move(labelElement));
    return parent.AddChild(std::move(row));
}

inline UI::UIElement& AddPanelTabStrip(UI::UIElement& parent, std::string id,
    float x, float y, float width)
{
    auto strip = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, std::move(id));
    strip->AddClass("editor-tab-strip");
    strip->SetAccessibilityRole(UI::UIAccessibilityRole::Group);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {width, GetEditorMetrics().tabHeight};
    layout.clipChildren = true;
    strip->SetLayout(layout);
    return parent.AddChild(std::move(strip));
}

inline UI::Label& AddPanelEmptyState(UI::UIElement& parent, std::string id, std::string text,
    float x, float y, float width)
{
    return AddPanelMessage(parent, std::move(id), std::move(text), x, y, width, false);
}

inline UI::Label& AddPanelErrorState(UI::UIElement& parent, std::string id, std::string text,
    float x, float y, float width)
{
    return AddPanelMessage(parent, std::move(id), std::move(text), x, y, width, true);
}
}
