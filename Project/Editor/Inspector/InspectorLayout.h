#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "Inspector/InspectorTypes.h"

namespace NLS::Editor
{
inline constexpr float kInspectorMinimumLabelLogicalWidth = 80.0f;
inline constexpr float kInspectorMaximumLabelLogicalWidth = 220.0f;
inline constexpr float kInspectorCompactLogicalWidth = 260.0f;
inline constexpr float kInspectorMinimumActionLogicalWidth = 48.0f;
inline constexpr float kInspectorMinimumComponentInputLogicalWidth = 48.0f;

struct InspectorLayoutRect
{
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};

struct InspectorPropertiesLayout
{
    bool compact = false;
    float labelLogicalWidth = 0.0f;
    float valueLogicalWidth = 0.0f;
};

struct InspectorActionLayout
{
    bool stacked = false;
    std::vector<InspectorLayoutRect> buttons;
};

struct InspectorMultiFieldLayout
{
    bool stacked = false;
    float groupWidth = 0.0f;
    float inputWidth = 0.0f;
};

// One Inspector section produced from reflected Category/Advanced metadata.
// `title` is empty for ungrouped rows that render without a heading.
struct InspectorPropertySection
{
    std::string title;
    std::vector<PropertyNode> properties;
    bool advanced = false;
};

// Partitions projected properties into ordered sections. Consecutive rows sharing
// a Category keep their relative order; every Advanced field collapses into one
// trailing "Advanced" section so the common surface stays short.
//
// `declaredOrder` lets an importer type choose its section order (the per-importer editor
// override). Categories listed there come first in that order; any remaining category keeps
// the reflected order and is appended.
[[nodiscard]] std::vector<InspectorPropertySection> BuildInspectorPropertySections(
    const std::vector<PropertyNode>& properties,
    const std::vector<std::string>& declaredOrder = {});

[[nodiscard]] InspectorPropertiesLayout BuildInspectorPropertiesLayout(
    float availableWidthPixels,
    float uiScale,
    float requestedLabelLogicalWidth = 0.0f);

[[nodiscard]] InspectorActionLayout BuildInspectorActionLayout(
    float availableWidthPixels,
    float uiScale,
    const std::vector<float>& labelWidthsPixels,
    float itemSpacingPixels,
    float horizontalPaddingPixels);

[[nodiscard]] InspectorMultiFieldLayout BuildInspectorMultiFieldLayout(
    float availableWidthPixels,
    float uiScale,
    size_t componentCount,
    float itemSpacingPixels,
    float componentLabelWidthPixels);
} // namespace NLS::Editor
