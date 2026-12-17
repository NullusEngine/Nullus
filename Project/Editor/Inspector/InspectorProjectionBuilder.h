#pragma once

#include <string_view>
#include <unordered_set>
#include <vector>

#include "Inspector/InspectorTypes.h"

namespace NLS::Editor
{
class SerializedObject;
class SerializedProperty;
}

namespace NLS::Editor
{
// Builds the Inspector's disposable display projection from canonical
// SerializedProperty cursors. PropertyNode intentionally receives no binding,
// target pointer, or write callback: all reads and mutations continue through
// the owning SerializedObject.
class InspectorProjectionBuilder final
{
public:
    // The control kind a serialized property maps to. Presentation builder code and component
    // editors share this table so a field drawn outside the projection still picks the same control.
    [[nodiscard]] static InspectorPropertyKind GetPropertyKind(const SerializedProperty& property);

    // Builds a hierarchy that mirrors the visible SerializedProperty cursor
    // tree. PropertyNode remains presentation-only; the nodes hold paths and
    // display state, while every value is still resolved from SerializedObject.
    [[nodiscard]] static std::vector<PropertyNode> BuildPropertyProjection(
        SerializedObject& serializedObject,
        const InspectorTargetSet& targets,
        std::string_view searchText,
        const std::unordered_set<std::string>* collapsedPaths = nullptr);
};
} // namespace NLS::Editor
